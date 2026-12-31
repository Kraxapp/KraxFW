"""Exchange real updater/firmware packets through pipes, with no serial device."""
from pathlib import Path
import subprocess
import sys
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "usb"))
from pack_firmware import BUILD, check_application, firmware_version, sha
from check_device import Board, check_uploads, compile_fixtures, temporary_addon
from usb_link import Link
from usb_update import Image, commit, installed, send_image


class Pipe:
    def __init__(self, process):
        self.process = process

    def write(self, data):
        written = self.process.stdin.write(data)
        self.process.stdin.flush()
        return written

    def read_until(self, sep, size):
        assert sep == b"\n"
        data = self.process.stdout.readline(size)
        if not data:
            raise OSError("Firmware process closed the pipe")
        return data


def main():
    if not __debug__:
        raise RuntimeError("Run this test without Python optimization")
    app = (BUILD / "firmware.bin").read_bytes()
    elf = sha((BUILD / "firmware.elf").read_bytes())
    version = firmware_version()
    check_application(app, elf, version)
    image = Image(version, elf, sha(app), app)
    # This exercises the wire protocol below the newer-version policy. The
    # native sender and receiver come from the very same source revision.
    command = [str(Path(sys.argv[1]).resolve()), "--loopback", image.digest]
    with subprocess.Popen(command, cwd=BUILD, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as process:
        port = Pipe(process)
        link = Board(port)
        before = link.identify()
        assert before["image_format"] == 1 and before["max_chunk"] == 1024
        assert before["ota_slot"] == "app0" and not installed(before, image)
        assert before["keyboard_errors"] == 5 and before["settings_temporary"] is True
        expected = {}
        for i in range(11):
            crc = zlib.crc32(bytes([0, i, 255]))
            expected[f"test{i}"] = (3, f"{crc:08x}")
        assert link.catalog() == expected
        link.require_test_mode(before)
        programs = compile_fixtures("programs.mjs")
        with temporary_addon(link, programs) as slug:
            check_uploads(link, programs, slug)
        assert link.catalog() == expected
        progress = []
        send_image(link, image, progress.append)
        assert len(progress) == (len(app) + 1023) // 1024
        assert progress == sorted(progress) and progress[-1] == 99
        assert commit(link, image, "app1")
        fresh = Link(port, link.uid)
        assert installed(fresh.identify(), image, "app1")
        assert fresh.catalog() == expected
        process.stdin.close()
        assert process.wait(timeout=5) == 0
    print(f"USB loopback: {len(progress)} chunks, {len(app)} bytes, upload safeguards, ELF and 11 catalogue CRCs matched")


if __name__ == "__main__":
    main()
