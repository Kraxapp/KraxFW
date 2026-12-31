#pragma once

#include "hal/Power.hpp"
#include "hal/SettingsStore.hpp"

namespace krax {
struct Hal {
    struct {
        unsigned sleeps = 0;
        uint8_t brightness = 0;
        void sleep() { ++sleeps; }
        void setBrightness(uint8_t value) { brightness = value; }
    } display;
    Power power;
    SettingsStore settings;
};
} // namespace krax
