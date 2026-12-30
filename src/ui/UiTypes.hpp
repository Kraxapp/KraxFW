#pragma once

#include <cstdint>

namespace krax::ui {

enum class FontRole : uint8_t {
    Micro   = 0, // NotoSans 9px AA (labels, hints, badges)
    Body    = 1, // NotoSans 11px AA (menu rows, card copy)
    Title   = 2, // NotoSans-Bold 11px AA (status bar, tiles, focused rows)
    Mono    = 3, // Liberation Mono 10px AA (dBm, MAC, hex, mV)
    Hero    = 4, // Rubik-Bold 22px AA (battery %, RSSI, key glyph)
    Heading = 5, // Rubik-Bold 15px AA (section titles, deck headers)
};

struct KeyHint {
    const char* key;
    const char* label;
};

} // namespace krax::ui
