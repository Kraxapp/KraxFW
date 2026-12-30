"""Verify the actual PlatformIO application, including linker section placement."""
import hashlib
from pathlib import Path
import re
import struct
import sys


def check_image(build):
    image = (build / "firmware.bin").read_bytes()
    elf = (build / "firmware.elf").read_bytes()
    if not (65536 <= len(image) <= 0x300000):
        raise ValueError("Invalid application size for the 3 MiB slot")
    if image[0] != 0xE9 or struct.unpack_from("<H", image, 12)[0] != 9:
        raise ValueError("Not an ESP32-S3 image")
    if struct.unpack_from("<I", image, 32)[0] != 0xABCD5432:
        raise ValueError("Missing ESP application descriptor")
    if image[176:208] != hashlib.sha256(elf).digest():
        raise ValueError("ELF differs from the application build")
    header = Path(__file__).resolve().parents[2] / "include" / "BoardConfig.hpp"
    version = re.search(rb'kVersion\s*=\s*"([^"]+)"', header.read_bytes())[1]
    expected = struct.pack("<8s16s32s8x", b"KRAXFW\x01", b"cardputer-adv", version)
    if image[288:352] != expected:
        raise ValueError("Missing or stale KraxFW descriptor at offset 288")
    print("Verified ESP32-S3, ELF digest and KraxFW", version.decode(), "descriptor in", len(image), "bytes")


if __name__ == "__main__":
    check_image(Path(sys.argv[1]) if len(sys.argv) > 1 else Path(".pio/build/cardputer-adv"))
