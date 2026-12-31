"""Build a local Cardputer-Adv archive from a verified PlatformIO build.

Reads only the four flash artifacts, the ELF, version header and notices.
No device access, credentials, publication or network calls.
"""
import argparse
from functools import reduce
import hashlib
import io
import json
from operator import xor
import os
from pathlib import Path
import re
import struct
import zipfile


ROOT = Path(__file__).resolve().parents[1]
BOARD = "cardputer-adv"
BUILD = ROOT / ".pio" / "build" / BOARD
OFFSETS = {"bootloader.bin": 0, "partitions.bin": 0x8000, "firmware.bin": 0x10000, "boot_app0.bin": 0xe000}
# The two slots have to agree with the firmware, partition binary and boot data.
LAYOUT = (
    (1, 2, 0x9000, 0x5000, b"nvs"),
    (1, 0, 0xe000, 0x2000, b"otadata"),
    (0, 16, 0x10000, 0x300000, b"app0"),
    (0, 17, 0x310000, 0x300000, b"app1"),
    (1, 130, 0x610000, 0x1e0000, b"littlefs"),
    (1, 3, 0x7f0000, 0x10000, b"coredump"),
)
# Stock ESP32-S3 boot data from the pinned SDK. Never use otadata read
# from a running device, which might select an older image in app1.
APP0_DIGEST = "f94c5d786a7a8fab06ac5d10e33bf37711a6697636dc037559ea19cc410a17f0"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def firmware_version():
    header = (ROOT / "include" / "BoardConfig.hpp").read_bytes()
    version = re.search(rb'kVersion\s*=\s*"([0-9][0-9A-Za-z.+-]{0,30})"', header)
    if not version:
        raise ValueError("Invalid KraxFW version")
    return version[1].decode("ascii")


def check_esp(data, name):
    if (len(data) < 64 or data[0] != 0xe9 or not 1 <= data[1] <= 16 or
            data[12:14] != b"\x09\x00" or data[23] != 1):
        raise ValueError(f"{name} is not a hashed ESP32-S3 image")
    # This project emits the ESP-IDF image header, aligned load segments,
    # zero padding through byte 14 of a 16-byte row, XOR, then SHA-256.
    payload = memoryview(data)[:-32]
    if hashlib.sha256(payload).digest() != data[-32:]:
        raise ValueError(f"{name} has a corrupt image digest")
    cursor, checksum = 24, 0xef
    for index in range(data[1]):
        if cursor + 8 > len(payload):
            raise ValueError(f"{name} has a truncated segment header")
        length = struct.unpack_from("<I", payload, cursor + 4)[0]
        cursor += 8
        end = cursor + length
        if length % 4 or end >= len(payload):
            raise ValueError(f"{name} has an invalid segment length")
        if index == 0 and name == "firmware.bin" and end < 352:
            raise ValueError("KraxFW descriptor is outside the first segment")
        checksum = reduce(xor, payload[cursor:end], checksum)
        cursor = end
    if len(payload) != (cursor // 16 + 1) * 16 or any(payload[cursor:-1]):
        raise ValueError(f"{name} has invalid image padding")
    if checksum != payload[-1]:
        raise ValueError(f"{name} has a corrupt ESP checksum")


def check_partitions(data):
    rows = b"".join(struct.pack("<HBBII16sI", 0x50aa, *entry, 0) for entry in LAYOUT)
    md5 = hashlib.md5(rows, usedforsecurity=False).digest()  # ESP-IDF table checksum
    marker = b"\xeb\xeb" + b"\xff" * 14 + md5
    if data != (rows + marker).ljust(0xc00, b"\xff"):
        raise ValueError("Expected the checked 8 MiB Cardputer-Adv partition map")


def check_application(image, elf_sha, version):
    if not 65536 <= len(image) <= LAYOUT[2][3]:
        raise ValueError("Invalid application size for the 3 MiB slot")
    check_esp(image, "firmware.bin")
    if struct.unpack_from("<I", image, 32)[0] != 0xabcd5432:
        raise ValueError("Missing ESP application descriptor")
    if not any(image[176:208]) or image[176:208].hex() != elf_sha:
        raise ValueError("ELF differs from the application build")
    if not isinstance(version, str) or not re.fullmatch(r"[0-9][0-9A-Za-z.+-]{0,30}", version):
        raise ValueError("Invalid KraxFW version")
    expected = struct.pack("<8s16s32s8x", b"KRAXFW\x01", BOARD.encode(), version.encode())
    if image[288:352] != expected:
        raise ValueError("Missing or stale KraxFW descriptor at offset 288")


def verify(parts, elf_sha, version):
    if set(parts) != set(OFFSETS):
        raise ValueError("A full package needs all four binaries")
    if len(parts["bootloader.bin"]) > OFFSETS["partitions.bin"]:
        raise ValueError("Bootloader overlaps partition table")
    check_esp(parts["bootloader.bin"], "bootloader.bin")
    if struct.unpack_from("<I", parts["bootloader.bin"], 32)[0] == 0xabcd5432:
        raise ValueError("Application supplied instead of a bootloader")
    check_partitions(parts["partitions.bin"])
    if sha(parts["boot_app0.bin"]) != APP0_DIGEST:
        raise ValueError("Expected original boot_app0.bin for app0")
    check_application(parts["firmware.bin"], elf_sha, version)


def read_build(build, boot_data=None):
    if boot_data is None:
        boot_data = build / "boot_app0.bin"
        if not boot_data.is_file():
            core = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
            packages = Path(os.environ.get("PLATFORMIO_PACKAGES_DIR", core / "packages"))
            boot_data = packages / "framework-arduinoespressif32/tools/partitions/boot_app0.bin"
    parts = {name: (boot_data if name == "boot_app0.bin" else build / name).read_bytes() for name in OFFSETS}
    elf_sha = sha((build / "firmware.elf").read_bytes())
    version = firmware_version()
    verify(parts, elf_sha, version)
    return parts, elf_sha, version


def make_archive(parts, elf_sha, version):
    verify(parts, elf_sha, version)
    manifest = {
        "name": "KraxFW", "board": BOARD, "chip": "esp32s3", "version": version,
        "elf_sha256": elf_sha,
        "parts": [{"name": name, "offset": offset, "size": len(parts[name]), "sha256": sha(parts[name])}
                  for name, offset in OFFSETS.items()],
    }
    instructions = f"""KraxFW {version} · M5Stack Cardputer-Adv · ESP32-S3 · 8 MiB

Для обновления KraxFW через USB-OTA нужен только firmware.bin.
Проверьте размер и SHA-256 по manifest.json до записи. После перезагрузки
сверьте версию, elf_sha256 и состояние загрузки через USB hello.
В меню I → 4 видны активный слот и причина последней перезагрузки.
В репозитории есть tools/usb_update.py для плат с KraxFW 0.2.3 и выше.
Скрипт принимает этот ZIP и порт. Запись включается отдельно флагом
--apply и доступна только при переходе на более новую версию.

Полная установка через G0 меняет загрузчик и выбор слота. Используйте
только файлы из этого архива и сохраните нужные данные до установки.
Не стирайте весь чип. Сначала запишите и проверьте приложение, затем
запишите boot_app0.bin для выбора app0 до перезагрузки.

0x00000  bootloader.bin
0x08000  partitions.bin
0x10000  firmware.bin
0x0E000  boot_app0.bin

Исходный код и инструкции
https://github.com/Kraxapp/KraxFW
https://github.com/Kraxapp/krax-lang
"""
    entries = {name: parts[name] for name in OFFSETS}
    entries["manifest.json"] = (json.dumps(manifest, indent=2) + "\n").encode()
    entries["README.txt"] = instructions.encode()
    notices = {
        "LICENSE": ROOT / "LICENSE",
        "licenses/fonts-OFL.txt": ROOT / "tools/fonts/OFL.txt",
        "licenses/LovyanGFX.txt": ROOT / ".pio/libdeps" / BOARD / "LovyanGFX/license.txt",
        "licenses/NimBLE-Arduino.txt": ROOT / ".pio/libdeps" / BOARD / "NimBLE-Arduino/LICENSE",
    }
    for name, path in notices.items():
        entries[name] = path.read_bytes()
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as archive:
        for name, content in entries.items():
            entry = zipfile.ZipInfo(name)
            entry.create_system = 3
            entry.external_attr = 0o100644 << 16
            archive.writestr(entry, content, compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(buf) as archive:
        if archive.testzip() or any(archive.read(k) != v for k, v in entries.items()):
            raise ValueError("Archive verification failed")
    return buf.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=BUILD)
    parser.add_argument("--boot-data", type=Path, help="Override the SDK boot_app0.bin path")
    parser.add_argument("--out", type=Path, default=ROOT / "output" / "firmware", help="Archive directory")
    parser.add_argument("--check", action="store_true", help="Verify without writing any files")
    args = parser.parse_args()
    parts, elf_sha, version = read_build(args.build, args.boot_data)
    data = make_archive(parts, elf_sha, version)
    print(f"Verified KraxFW {version} for {BOARD}, ELF {elf_sha}")
    for name, offset in OFFSETS.items():
        print(f"{offset:#07x} {name:16s} {len(parts[name]):8d} {sha(parts[name])}")
    if not args.check:
        args.out.mkdir(exist_ok=True, parents=True)
        path = args.out / f"KraxFW-{version}-{sha(data)[:12]}.zip"
        if path.exists():
            if path.read_bytes() != data:
                raise ValueError("Archive name collision")
        else:
            with path.open("xb") as file:
                file.write(data)
        print(path, sha(data))


if __name__ == "__main__":
    main()
