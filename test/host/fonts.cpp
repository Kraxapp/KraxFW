#include "ui/SmoothFonts.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace krax::ui;

static void checkFont(const SmoothFont& font) {
    std::vector<bool> used(font.glyphCount);
    for (uint32_t cp = 0; cp <= 0xffffu; ++cp) {
        const auto* glyph = findSmoothGlyph(font, static_cast<uint16_t>(cp));
        if (!glyph) continue;
        const size_t index = glyph - font.glyphs;
        assert(index < font.glyphCount && !used[index]);
        used[index] = true;
        const auto bytes = (glyph->width * glyph->height + 1u) / 2u;
        assert(glyph->bitmapOffset + bytes <= font.bitmapBytes);
        assert(glyph->xAdvance && (cp == ' ' || bytes));
    }
    for (auto bit : used) assert(bit);
    for (uint16_t cp = 0x20; cp <= 0x7e; ++cp) assert(findSmoothGlyph(font, cp));
    for (uint16_t cp = 0x410; cp < 0x450; ++cp) assert(findSmoothGlyph(font, cp));
    const char* text = "Ёё…←↑→↓«»№±";
    while (*text) {
        const auto* glyph = findSmoothGlyph(font, nextUtf8Codepoint(text));
        assert(glyph && glyph->bitmapOffset != findSmoothGlyph(font, '?')->bitmapOffset);
    }
    assert(!findSmoothGlyph(font, 0) && !findSmoothGlyph(font, 0xffff));
    assert(!nextUtf8Codepoint(text) && !*text);
    const std::string longText(32000, 'W');
    assert(measureText(font, longText.c_str()) == INT16_MAX);
    const int pixels = measureText(font, longText.c_str(), 240);
    assert(pixels > 240 && pixels <= 240 + findSmoothGlyph(font, 'W')->xAdvance);
}

int main() {
    for (const auto* font : {&kFontMicro, &kFontBody, &kFontTitle, &kFontMono, &kFontHeading, &kFontHero}) {
        checkFont(*font);
    }
    assert(measureText(kFontMono, "Старт 12:34") == 11 * 6);
    assert(measureText(kFontMono, nullptr) == 0);
    const char* p = "AЯЁ…🚀!";
    for (auto cp : {65, 0x42f, 0x401, 0x2026, 63, 33, 0}) assert(nextUtf8Codepoint(p) == cp);
    for (const char* bad : {"\xc0\x80", "\xe0\xae", "\xf1", "\x80", "\xed\xa0\x80"}) {
        while (*bad) assert(nextUtf8Codepoint(bad) == '?');
    }
    printf("Six font tables, glyph bounds, UTF-8 decoding and pixel limits passed.\n");
}
