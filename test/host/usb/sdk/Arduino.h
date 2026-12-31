#pragma once
#include "FakeCdc.hpp"
namespace fake {
inline uint32_t now = 0;
inline unsigned reboots = 0;
}
inline uint32_t millis() { return fake::now; }
inline void delay(uint32_t ms) { fake::now += ms; }
inline void esp_restart() { ++fake::reboots; }
