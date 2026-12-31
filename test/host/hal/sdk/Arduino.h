#pragma once

#include <cassert>
#include <cstdint>
#include <cstring>

#define IRAM_ATTR
#define PROGMEM
inline constexpr int LOW = 0, HIGH = 1, FALLING = 2, INPUT_PULLUP = 3, INPUT = 4, ADC_11db = 11;

namespace fake {
inline uint32_t now = 0, us = 0, lastDelayStart = 0;
inline bool g0 = false, irq = false;
inline void (*interrupt)(void*) = nullptr;
inline void* handler = nullptr;
inline uint32_t adc[] = {1900, 1900, 1900, 1900};
inline unsigned readings = 0;
}

inline void pinMode(int, int) {}
inline int digitalRead(int pin) {
    assert(pin == 0 || pin == 11);
    return (pin == 0 ? fake::g0 : fake::irq) ? LOW : HIGH;
}
inline int digitalPinToInterrupt(int pin) { return pin; }
inline void attachInterruptArg(int pin, void (*isr)(void*), void* arg, int mode) {
    assert(pin == 11 && mode == FALLING);
    fake::interrupt = isr;
    fake::handler = arg;
}
inline uint32_t micros() { return fake::us; }
inline uint32_t millis() { return fake::now; }
inline void delay(uint32_t ms) { fake::lastDelayStart = fake::now; fake::now += ms; }
inline void delayMicroseconds(uint32_t) {}
inline uint8_t pgm_read_byte(const uint8_t* addr) { return *addr; }
inline void analogReadResolution(int bits) { assert(bits == 12); }
inline void analogSetPinAttenuation(int pin, int att) { assert(pin == 10 && att == ADC_11db); }
inline uint32_t analogReadMilliVolts(int pin) {
    assert(pin == 10);
    return fake::adc[fake::readings++ % 4];
}
