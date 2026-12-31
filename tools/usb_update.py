"""Проверка локального комплекта KraxFW и установка по USB без стирания данных."""
import argparse
import base64
from dataclasses import dataclass
import io
import json
from pathlib import Path
import re
import sys
import time
import zipfile
import zlib

from pack_firmware import BOARD, OFFSETS, sha, verify
from usb_link import BoardError, configure_cli_output, connect, unique_fields

SLOTS = {"app0": "app1", "app1": "app0"}
MAX_ARCHIVE = 5 * 1024 * 1024
MAX_SIZES = {"bootloader.bin": 0x8000, "partitions.bin": 0xc00,
             "firmware.bin": 0x300000, "boot_app0.bin": 0x2000, "manifest.json": 16384}


@dataclass(frozen=True)
class Image:
    version: str
    elf: str
    digest: str
    data: bytes


def version_number(value):
    if (not isinstance(value, str) or len(value) > 31
            or not re.fullmatch(r"(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}", value)):
        raise ValueError("Для автоматического обновления нужна стабильная версия вида 0.2.4")
    return tuple(map(int, value.split(".")))


def read_package(path, expected=None):
    """Check all four parts in memory. Never extract or execute archive contents."""
    with path.open("rb") as source:
        data = source.read(MAX_ARCHIVE + 1)
    if len(data) > MAX_ARCHIVE:
        raise ValueError("Архив превышает 5 МиБ")
    if expected is not None and sha(data) != expected.lower():
        raise ValueError("SHA-256 архива не совпадает")
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        names = archive.namelist()
        for name, limit in MAX_SIZES.items():
            if (names.count(name) != 1 or not 0 < archive.getinfo(name).file_size <= limit
                    or archive.getinfo(name).compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED)):
                raise ValueError(f"Некорректный файл {name}")
        meta = json.loads(archive.read("manifest.json"), object_pairs_hook=unique_fields)
        if (not isinstance(meta, dict) or meta.get("name") != "KraxFW"
                or meta.get("board") != BOARD or meta.get("chip") != "esp32s3"):
            raise ValueError("Нужен комплект KraxFW для Cardputer-Adv")
        version, elf = meta.get("version"), meta.get("elf_sha256")
        version_number(version)
        parts = {name: archive.read(name) for name in OFFSETS}
    verify(parts, elf, version)
    rows = meta.get("parts")
    if not isinstance(rows, list) or len(rows) != len(parts):
        raise ValueError("Неполное описание комплекта")
    if any(not isinstance(row, dict) or type(row.get("size")) is not int
           or type(row.get("offset")) is not int for row in rows):
        raise ValueError("Размер и адрес части должны быть целыми числами")
    for name, blob in parts.items():
        row = dict(name=name, offset=OFFSETS[name], size=len(blob), sha256=sha(blob))
        if row not in rows:
            raise ValueError(f"Не совпадают размер, адрес или SHA-256 файла {name}")
    app = parts["firmware.bin"]
    return Image(version, elf, sha(app), app)


def boot_ready(hello):
    return (hello.get("boot_ok") is True and isinstance(hello.get("ota_slot"), str)
            and hello["ota_slot"] in SLOTS
            and hello.get("boot_slot") == hello["ota_slot"] and hello.get("ota_state") in ("valid", "untracked"))


def installed(hello, image, slot=None):
    if not boot_ready(hello):
        return False
    if slot is not None and (hello["ota_slot"] != slot or hello["ota_state"] != "valid"):
        return False
    return hello.get("fw_version") == image.version and hello.get("elf_sha256") == image.elf


def check_preconditions(hello, image):
    if not boot_ready(hello):
        raise BoardError("Проверьте состояние загрузки в System info (I, затем 4)")
    if (type(hello.get("image_format")) is not int or hello["image_format"] != 1 or
            not all(hello.get(k) is True for k in ("supports_usb_ota", "supports_target", "supports_offsets"))):
        raise BoardError("Требуется протокол адресной USB-OTA с проверкой сборки (KraxFW 0.2.3+)")
    if (hello.get("vm_active") is not False or hello.get("vm_paused", False) is not False
            or hello.get("transfer") != "idle"):
        raise BoardError("Остановите аддон кнопкой G0 и дождитесь завершения текущей передачи")
    if (not isinstance(hello.get("elf_sha256"), str) or not re.fullmatch(r"[0-9a-f]{64}", hello["elf_sha256"])
            or type(hello.get("fs_ready")) is not bool):
        raise BoardError("Плата не подтвердила текущую сборку или состояние файловой системы")
    if type(hello.get("ota_capacity")) is not int or len(image.data) > hello["ota_capacity"]:
        raise BoardError("Недостаточно места в слоте обновления")
    if version_number(hello.get("fw_version")) >= version_number(image.version):
        raise BoardError("Для обновления нужна более новая версия. Текущая сборка сохранена")


def send_image(link, image, progress):
    """Each chunk is sent once. A failed transfer cannot reach commit."""
    size = len(image.data)
    begin = link.request("ota_begin", size=size, sha256=image.digest,
                         fw_version=image.version, elf_sha256=image.elf)
    try:
        chunk = begin.get("max_chunk")
        if (begin.get("op") != "ota_begin" or begin.get("bound") is not True
                or type(begin.get("size")) is not int or begin["size"] != size
                or type(chunk) is not int or not 1 <= chunk <= 1024):
            raise BoardError("Плата не подтвердила параметры образа")
        for offset in range(0, size, chunk):
            block = image.data[offset:offset + chunk]
            reply = link.request("ota_chunk", offset=offset, data=base64.b64encode(block).decode("ascii"))
            if (reply.get("op") != "ota_chunk" or type(reply.get("bytes")) is not int
                    or reply["bytes"] != offset + len(block)):
                raise BoardError("Смещение записи не совпадает с отправленным блоком")
            progress((offset + len(block)) * 99 // size)
    except (Exception, KeyboardInterrupt):
        try:
            link.request("ota_abort", timeout=1)
        except (BoardError, OSError):
            pass  # The device has its own idle timeout if the cable is gone.
        raise


def commit(link, image, slot):
    try:
        reply = link.request("ota_commit", sha256=image.digest, timeout=12)
    except OSError:
        # USB may disappear between selecting a new boot slot and the reply.
        # Reconnect to verify the running image without repeating the commit.
        return False
    if (reply.get("op") != "ota_commit" or reply.get("rebooting") is not True
            or type(reply.get("bytes")) is not int or reply["bytes"] != len(image.data)
            or reply.get("sha256") != image.digest
            or reply.get("boot_slot") != slot):
        raise BoardError("Неожиданный ответ ota_commit. Сверьте результат с помощью --verify")
    return True


def wait_for_boot(port, uid, image, slot, before, connector, timeout=25):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        time.sleep(0.5)
        try:
            with connector(port, uid) as link:
                hello = link.identify(timeout=2)
                if not installed(hello, image, slot):
                    version = hello.get("fw_version")
                    version_number(version)
                    raise BoardError(f"Запуск не подтверждён. Ожидалась {image.version} в {slot}, "
                                     f"ответила {version}. Проверьте I, затем 4")
                if before is not None and (hello.get("fs_ready") is not True or link.catalog() != before):
                    raise BoardError("Новая сборка запустилась, но каталог аддонов не совпал")
                return hello
        except OSError:
            continue
    raise BoardError("Нет ответа после перезагрузки. Проверьте порт и используйте --verify")


def run(image, port, apply=False, verify_only=False, connector=connect, log=print):
    with connector(port) as link:
        hello = link.identify()
        version = hello.get("fw_version")
        version_number(version)
        log(f"Cardputer-Adv, KraxFW {version}")
        if installed(hello, image):
            log(f"Совпали версия, ELF и слот {hello['ota_slot']}. Запись не требуется")
            return
        if verify_only:
            raise BoardError(f"Образ {image.version} и состояние загрузки не подтверждены")
        check_preconditions(hello, image)
        slot = SLOTS[hello["ota_slot"]]
        uid = link.uid
        catalog = link.catalog() if hello.get("fs_ready") is True else None
        if catalog is None:
            log("Каталог недоступен. Сверка аддонов пропущена")
        else:
            log(f"Аддонов до обновления: {len(catalog)}")
        log(f"Цель: KraxFW {image.version}, {len(image.data)} байт, {slot}")
        if not apply:
            log("Проверка пройдена. Для записи добавьте --apply")
            return
        last = -1

        def progress(pct):
            nonlocal last
            if pct != last and (pct % 10 == 0 or pct == 99):
                log(f"{pct}%")
                last = pct

        # Large catalogues may take several round trips. Do not send an
        # image if the active slot or session changed during inspection.
        fresh = link.identify()
        check_preconditions(fresh, image)
        if any(fresh[k] != hello[k] for k in ("fw_version", "elf_sha256", "ota_slot", "fs_ready")):
            raise BoardError("Состояние платы изменилось. Повторите проверку")
        send_image(link, image, progress)
        if not commit(link, image, slot):
            log("Порт закрылся до ответа. Проверяю загруженную сборку")
    log("Ожидаю перезагрузку. Оставьте USB подключённым")
    wait_for_boot(port, uid, image, slot, catalog, connector)
    log(f"100%  KraxFW {image.version}, {slot}, valid. Версия и ELF совпадают")
    if catalog is not None:
        log(f"Размеры и CRC32 аддонов совпали ({len(catalog)})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, help="Доверенный ZIP, созданный pack_firmware.py")
    parser.add_argument("--sha256", help="Ожидаемый SHA-256 всего ZIP из доверенного источника")
    parser.add_argument("--port", help="Порт Cardputer-Adv, например COM4")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--apply", action="store_true", help="Установить более новую версию и проверить запуск")
    mode.add_argument("--verify", action="store_true", help="Только сверить архив с работающей сборкой")
    args = parser.parse_args()
    if (args.apply or args.verify) and not args.port:
        parser.error("Укажите порт через --port")
    try:
        image = read_package(args.archive, args.sha256)
        print(f"Проверен архив KraxFW {image.version}. SHA-256 firmware.bin {image.digest}", flush=True)
        if args.port:
            run(image, args.port, args.apply, args.verify, log=lambda text: print(text, flush=True))
    except (OSError, RuntimeError, ValueError, TypeError, zipfile.BadZipFile, zlib.error, EOFError) as exc:
        print(f"Ошибка. {exc}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("Остановлено. Если запись завершалась, проверьте результат через --verify", file=sys.stderr)
        return 130
    return 0


if __name__ == "__main__":
    configure_cli_output()
    sys.exit(main())
