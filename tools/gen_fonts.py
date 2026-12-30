#!/usr/bin/env python3
"""
Generate compact 4-bit grayscale anti-aliased PROGMEM fonts for KraxFW (LovyanGFX strip renderer).
Uses Noto Sans, Rubik and Liberation Mono. See tools/fonts/OFL.txt for notices.

Usage:
    python tools/gen_fonts.py [--font-dir PATH] [--check]
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
from dataclasses import dataclass
from typing import List, Tuple
from PIL import Image, ImageDraw, ImageFont

OUT_CPP = Path(__file__).resolve().parents[1] / "src/ui/SmoothFonts.cpp"
FONT_DIR = os.environ.get("KRAX_FONT_DIR", r"C:\Windows\Fonts")

# All faces use the same order. ASCII and the contiguous Cyrillic alphabet
# have direct indexes. Only the remaining characters need a lookup table.
ASCII = list(range(0x20, 0x7F))
CYRILLIC = list(range(0x410, 0x450))
SYMBOLS = sorted({ord(ch) for ch in "ЁёЄєІіЇїҐґЎў°·×±«»–—•…№←↑→↓"})
CODEPOINTS = ASCII + CYRILLIC + SYMBOLS


@dataclass
class GlyphSpec:
    cp: int
    width: int
    height: int
    x_advance: int
    x_offset: int
    y_offset: int
    offset: int
    packed: bytes


@dataclass
class FontSpec:
    symbol: str
    ttf_file: str
    px_size: int
    gamma: float = 0.85  # Slight boost keeps thin 9-11px strokes crisp on ST7789V2 IPS


SPECS: List[FontSpec] = [
    FontSpec("kFontMicro",   "NotoSans-Regular.ttf",     9, gamma=0.80),
    FontSpec("kFontBody",    "NotoSans-Regular.ttf",    11, gamma=0.82),
    FontSpec("kFontTitle",   "NotoSans-Bold.ttf",       11, gamma=0.86),
    FontSpec("kFontHeading", "Rubik-Bold.ttf",          15, gamma=0.90),
    FontSpec("kFontMono",    "LiberationMono-Regular.ttf", 10, gamma=0.78),
    FontSpec("kFontHero",    "Rubik-Bold.ttf",          22, gamma=0.94),
]


def pack_4bit(alpha_bytes: List[int]) -> bytes:
    out = bytearray()
    for i in range(0, len(alpha_bytes), 2):
        hi = alpha_bytes[i] & 0x0F
        lo = alpha_bytes[i + 1] & 0x0F if i + 1 < len(alpha_bytes) else 0
        out.append((hi << 4) | lo)
    return bytes(out)


def arrow_pixels(cp: int) -> bytes:
    # Some bundled fonts map all four arrows to the same missing-glyph box.
    rows = (0b0001000, 0b0011100, 0b0110110, 0b1100011, 0, 0, 0)
    ink = {(x, y) for y, row in enumerate(rows) for x in range(7) if row & (64 >> x)}
    ink.update((3, y) for y in range(7))
    for _ in range((cp - 0x2191) % 4):
        ink = {(6 - y, x) for x, y in ink}
    return pack_4bit([15 if (x, y) in ink else 0 for y in range(7) for x in range(7)])


def build_font(spec: FontSpec, font_dir: str) -> Tuple[int, int, int, List[GlyphSpec], bytes]:
    font_path = os.path.join(font_dir, spec.ttf_file)
    if not os.path.isfile(font_path):
        raise FileNotFoundError(f"Font not found: {font_path}")

    font = ImageFont.truetype(font_path, spec.px_size, layout_engine=ImageFont.Layout.BASIC)
    ascent, descent = font.getmetrics()
    # Compact optical line height
    line_h = ascent + descent

    # Compute tight optical cap-height from 'H' for consistent middle-alignment
    h_bbox = font.getbbox("H", anchor="ls")
    cap_height = max(1, -h_bbox[1]) if h_bbox else max(1, ascent)

    glyphs: List[GlyphSpec] = []
    blob = bytearray()

    offsets: dict[bytes, int] = {}
    for cp in CODEPOINTS:
        if 0x2190 <= cp <= 0x2193:
            packed = arrow_pixels(cp)
            glyphs.append(GlyphSpec(cp, 7, 7, 8, 0, -4 - cap_height // 2, len(blob), packed))
            blob.extend(packed)
            continue
        ch = chr(cp)
        adv_f = font.getlength(ch)
        x_adv = max(1, int(round(adv_f)))

        # Render onto generously padded grayscale canvas using baseline anchor ("ls")
        pad = 6
        cw = max(spec.px_size * 3, x_adv + pad * 2 + 8)
        ch_px = max(spec.px_size * 3, ascent + descent + pad * 2 + 8)
        origin_x = pad + 4
        origin_y = pad + ascent + 4

        img = Image.new("L", (cw, ch_px), 0)
        d = ImageDraw.Draw(img)
        d.text((origin_x, origin_y), ch, font=font, fill=255, anchor="ls")

        bbox = img.getbbox()
        if bbox is None:
            glyphs.append(
                GlyphSpec(
                    cp=cp,
                    width=0,
                    height=0,
                    x_advance=x_adv,
                    x_offset=0,
                    y_offset=0,
                    offset=len(blob),
                    packed=b"",
                )
            )
            continue

        x0, y0, x1, y1 = bbox
        crop = img.crop(bbox)
        w, h = crop.size
        raw = crop.tobytes()
        q4: List[int] = []
        for a in raw:
            if a <= 4:
                q4.append(0)
            else:
                v = (a / 255.0) ** spec.gamma
                lvl = int(round(v * 15.0))
                if lvl > 15:
                    lvl = 15
                q4.append(lvl)

        packed = pack_4bit(q4)
        if packed not in offsets:
            offsets[packed] = len(blob)
            blob.extend(packed)
        offset = offsets[packed]

        glyphs.append(
            GlyphSpec(
                cp=cp,
                width=w,
                height=h,
                x_advance=x_adv,
                x_offset=x0 - origin_x,
                y_offset=y0 - origin_y,
                offset=offset,
                packed=packed,
            )
        )

    if len(blob) > 65535:
        raise ValueError(f"{spec.symbol} exceeds the 16-bit bitmap offset range")
    if len(glyphs) != len(CODEPOINTS):
        raise ValueError(f"Missing glyphs in {spec.symbol}")
    return line_h, ascent, cap_height, glyphs, bytes(blob)


def format_bytes(data: bytes, indent: str = "    ", per_line: int = 16) -> str:
    lines: List[str] = []
    for i in range(0, len(data), per_line):
        chunk = data[i : i + per_line]
        lines.append(indent + ", ".join(f"0x{b:02X}" for b in chunk) + ",")
    return "\n".join(lines)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--font-dir", default=FONT_DIR)
    parser.add_argument("--check", action="store_true", help="Verify generated tables without writing")
    args = parser.parse_args()
    results = []
    total_flash = 2 * len(SYMBOLS)
    for spec in SPECS:
        line_h, ascent, cap_h, glyphs, blob = build_font(spec, args.font_dir)
        struct_bytes = len(glyphs) * 8 + len(blob)
        total_flash += struct_bytes
        print(
            f"{spec.symbol:11s} ({spec.ttf_file} {spec.px_size}px): "
            f"{len(glyphs):3d} glyphs, lineH={line_h}, asc={ascent}, cap={cap_h}, "
            f"bitmap={len(blob):5d}B, total~={struct_bytes:5d}B"
        )
        results.append((spec, line_h, ascent, cap_h, glyphs, blob))

    print(f"TOTAL estimated Flash: {total_flash} B ({total_flash / 1024:.1f} KB)")

    cpp_parts: List[str] = [
        "// Generated by tools/gen_fonts.py. Font notices in tools/fonts/OFL.txt.",
        '#include "SmoothFonts.hpp"',
        "",
        "namespace krax::ui {",
        "",
        "const uint16_t kExtraGlyphs[] = {" + ", ".join(f"0x{cp:04X}" for cp in SYMBOLS) + "};",
        "const uint16_t kExtraGlyphCount = sizeof(kExtraGlyphs) / sizeof(kExtraGlyphs[0]);",
        "",
        "namespace {",
        "",
    ]

    for spec, line_h, ascent, cap_h, glyphs, blob in results:
        tag = spec.symbol[1:]  # e.g. FontMicro
        cpp_parts.append(f"const uint8_t k{tag}Bitmap[] = {{")
        cpp_parts.append(format_bytes(blob))
        cpp_parts.append("};")
        cpp_parts.append("")
        cpp_parts.append(f"const SmoothGlyph k{tag}Glyphs[] = {{")
        for g in glyphs:
            cpp_parts.append(
                f"    {{{g.width}, {g.height}, {g.x_advance}, "
                f"{g.x_offset}, {g.y_offset}, {g.offset}u}}, // U+{g.cp:04X}"
            )
        cpp_parts.append("};")
        cpp_parts.append("")

    cpp_parts.append("} // namespace")
    cpp_parts.append("")

    for spec, line_h, ascent, cap_h, glyphs, blob in results:
        tag = spec.symbol[1:]
        cpp_parts.append(
            f"const SmoothFont {spec.symbol} = {{"
            f"{line_h}, {ascent}, {cap_h}, "
            f"static_cast<uint16_t>(sizeof(k{tag}Glyphs) / sizeof(k{tag}Glyphs[0])), "
            f"sizeof(k{tag}Bitmap), k{tag}Glyphs, k{tag}Bitmap}};"
        )

    cpp_parts.extend(["", "} // namespace krax::ui", ""])
    generated = "\n".join(cpp_parts)
    if args.check:
        if not OUT_CPP.exists() or OUT_CPP.read_text(encoding="utf-8") != generated:
            raise SystemExit("Font tables differ. Verify font versions and rebuild with tools/gen_fonts.py.")
        print("Font tables are up to date.")
    else:
        OUT_CPP.write_bytes(generated.encode("utf-8"))
        print(f"Wrote {OUT_CPP}")


if __name__ == "__main__":
    main()
