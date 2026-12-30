#pragma once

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
