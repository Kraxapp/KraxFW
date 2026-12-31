#pragma once

#include <LovyanGFX.hpp>

namespace krax {
struct Display {
    lgfx::Screen board;
    uint8_t brightness = 0;
    bool dimmed = false, sleeping = false;

    bool begin(uint8_t value) { brightness = value; return true; }
    void setBrightness(uint8_t value) { brightness = value; }
    void sleep() { sleeping = true; }
    void wakeup() { sleeping = dimmed = false; }
    void setDimmed(bool value) { dimmed = value; }
    bool isDimmed() const { return dimmed; }
    auto& gfx() { return board; }
};
} // namespace krax
