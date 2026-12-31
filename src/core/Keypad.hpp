#pragma once

#include "Types.hpp"
#include <cstdint>

namespace krax::keypad {

// TCA8418 event codes use a 10-column stride. The board wires only 7 x 8.
// Reject unwired positions instead of mapping them to another physical key.
inline bool position(uint8_t raw, uint8_t& row, uint8_t& col) {
    const uint8_t code = raw & 0x7fu;
    if (!code) return false;
    const uint8_t r = (code - 1u) / 10u;
    const uint8_t c = (code - 1u) % 10u;
    if (r >= 7 || c >= 8) return false;
    row = c % 4;
    col = static_cast<uint8_t>(r * 2u + c / 4u);
    return true;
}

// Inverse mapping for a release synthesized after a lost FIFO event.
constexpr uint8_t releaseCode(uint8_t row, uint8_t col) {
    return static_cast<uint8_t>((col / 2u) * 10u + (col % 2u) * 4u + row + 1u);
}

// The wake key must not type text or move the selection if it stays held.
// Match its physical position even when Fn/Shift changes the logical key.
class WakeFilter {
public:
    bool consume(const KeyEvent& ev, bool sleeping) {
        if (sleeping && ev.isPressOrRepeat()) {
            row_ = ev.row;
            col_ = ev.col;
            held_ = true;
            return true;
        }
        if (held_ && ev.row == row_ && ev.col == col_) {
            if (ev.type != KeyEventType::Repeat) held_ = false;
            if (ev.type != KeyEventType::Press) return true;
        }
        return sleeping;
    }

private:
    uint8_t row_ = 0, col_ = 0;
    bool held_ = false;
};

// The absence of a retry must be explicit. A deadline of zero becomes
// "in the future" for half the 32-bit uptime range.
class Retry {
public:
    void fail(uint32_t now, bool init = false) {
        if (failures_ < 3) ++failures_;
        retryAt_ = now + (init ? 5000u : failures_ == 3 ? 1000u : 100u);
    }
    void reset() { failures_ = 0; }
    bool waiting(uint32_t now) const { return failures_ && static_cast<int32_t>(now - retryAt_) < 0; }
    bool needsInit() const { return failures_ == 3; }
private:
    uint32_t retryAt_ = 0;
    uint8_t failures_ = 0;
};

} // namespace krax::keypad
