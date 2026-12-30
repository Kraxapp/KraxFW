#pragma once

#include <cstddef>
#include <cstdint>

namespace krax::ui {

// Packed 4-bit grayscale anti-aliased glyph stored in Flash (zero heap allocation).
struct SmoothGlyph {
    uint8_t width;
    uint8_t height;
    uint8_t xAdvance;
    int8_t xOffset;
    int8_t yOffset;
    uint16_t bitmapOffset;
};
static_assert(sizeof(SmoothGlyph) == 8);

struct SmoothFont {
    uint8_t lineHeight;
    uint8_t ascent;
    uint8_t capHeight;
    uint16_t glyphCount;
    uint16_t bitmapBytes;
    const SmoothGlyph* glyphs;
    const uint8_t* bitmap;
};

// All six faces share one index. See tools/gen_fonts.py.
extern const uint16_t kExtraGlyphs[];
extern const uint16_t kExtraGlyphCount;

extern const SmoothFont kFontMicro;
extern const SmoothFont kFontBody;
extern const SmoothFont kFontTitle;
extern const SmoothFont kFontHeading;
extern const SmoothFont kFontMono;
extern const SmoothFont kFontHero;

const SmoothGlyph* findSmoothGlyph(const SmoothFont& font, uint16_t codepoint);

// Returns a saturated pixel width. With a cutoff, stop scanning as soon as
// the line no longer fits, even when the source has thousands of bytes.
int16_t measureText(const SmoothFont& font, const char* text, int16_t cutoff = INT16_MAX);

// Decodes one UTF-8 codepoint from *ptr, advancing *ptr past it.
uint16_t nextUtf8Codepoint(const char*& ptr);

} // namespace krax::ui
