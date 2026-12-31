"""Verify the actual PlatformIO build, package, and rejection of damaged parts."""
import hashlib
import io
import json
from pathlib import Path
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from pack_firmware import BUILD, OFFSETS, make_archive, read_build, sha, verify


def expect_failure(parts, elf_sha, version):
    try:
        verify(parts, elf_sha, version)
    except ValueError:
        return
    raise AssertionError("Corrupt or mismatched package accepted")


def check_image(build):
    parts, elf_sha, version = read_build(build)
    data = make_archive(parts, elf_sha, version)
    assert data == make_archive(dict(reversed(list(parts.items()))), elf_sha, version)
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        manifest = json.loads(archive.read("manifest.json"))
        assert manifest["elf_sha256"] == elf_sha and manifest["version"] == version
        assert {p["name"]: p["offset"] for p in manifest["parts"]} == OFFSETS
        for part in manifest["parts"]:
            name = part["name"]
            assert sha(archive.read(name)) == part["sha256"]
            assert len(parts[name]) == part["size"]
    expect_failure(parts, "0" * 64, version)
    expect_failure(parts, elf_sha, version + "x")
    for name in parts:
        missing = dict(parts)
        del missing[name]
        expect_failure(missing, elf_sha, version)
        damaged = bytearray(parts[name])
        damaged[len(damaged) // 2] ^= 0x80
        expect_failure({**parts, name: bytes(damaged)}, elf_sha, version)
    # A consistent outer SHA alone cannot establish that a packer emitted
    # a bootable segment layout. Exercise the inner image checks too.
    for name in ("firmware.bin", "bootloader.bin"):
        payload = parts[name][:-32]
        for offset, value in ((1, b"\x10"), (28, b"\xff" * 4),
                              (28, b"\x01\0\0\0"), (len(payload) - 1, bytes([payload[-1] ^ 1])),
                              (len(payload) - 2, b"\x5a"), (len(payload), b"\0" * 16)):
            changed = payload[:offset] + value + payload[offset + len(value):]
            damaged = changed + hashlib.sha256(changed).digest()
            expect_failure({**parts, name: damaged}, elf_sha, version)
    print("Verified ESP32-S3, ELF digest, descriptor, partition map and package for KraxFW",
          version, "in", len(parts["firmware.bin"]), "application bytes")


if __name__ == "__main__":
    check_image(Path(sys.argv[1]) if len(sys.argv) > 1 else BUILD)
