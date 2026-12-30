#include "SmoothFonts.hpp"
#include "core/Utf8.hpp"

namespace krax::ui {

const SmoothGlyph* findSmoothGlyph(const SmoothFont& font, uint16_t codepoint) {
    constexpr uint16_t asciiCount = 0x7f - 0x20;
    constexpr uint16_t alphabetCount = 0x450 - 0x410;
    size_t index = 0;
    if (codepoint >= 0x20 && codepoint < 0x7f) {
        index = codepoint - 0x20;
    } else if (codepoint >= 0x410 && codepoint < 0x450) {
        index = asciiCount + codepoint - 0x410;
    } else {
        size_t lo = 0, hi = kExtraGlyphCount;
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (kExtraGlyphs[mid] < codepoint) lo = mid + 1;
            else hi = mid;
        }
        if (lo == kExtraGlyphCount || kExtraGlyphs[lo] != codepoint) return nullptr;
        index = asciiCount + alphabetCount + lo;
    }
    return font.glyphs && index < font.glyphCount ? &font.glyphs[index] : nullptr;
}

int16_t measureText(const SmoothFont& font, const char* text, int16_t cutoff) {
    if (!text) return 0;
    int32_t width = 0;
    while (*text) {
        const auto* glyph = findSmoothGlyph(font, nextUtf8Codepoint(text));
        if (!glyph) glyph = findSmoothGlyph(font, '?');
        if (glyph) width += glyph->xAdvance;
        if (width > cutoff) break;
    }
    return static_cast<int16_t>(width > INT16_MAX ? INT16_MAX : width);
}

uint16_t nextUtf8Codepoint(const char*& ptr) {
    if (!ptr || !*ptr) return 0;
    const auto* p = reinterpret_cast<const uint8_t*>(ptr);
    if (*p < 0x80) {
        ++ptr;
        return *p;
    }
    const size_t n = utf8::width(ptr);
    ptr += n ? n : 1;
    if (n == 2) return static_cast<uint16_t>(((p[0] & 31u) << 6) | (p[1] & 63u));
    if (n == 3) return static_cast<uint16_t>(((p[0] & 15u) << 12) | ((p[1] & 63u) << 6) | (p[2] & 63u));
    return '?'; // one fallback for a complete unsupported four-byte scalar
}

} // namespace krax::ui
