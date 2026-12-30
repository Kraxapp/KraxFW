#pragma once

#include "I2cBus.hpp"
#include "ToneQueue.hpp"
#include <cstdint>

namespace krax {

// Lazy ES8311 + I2S_NUM_0 TX-only speaker driver for proximity Geiger tones.
// Uses zero DMA RAM and zero idle power until begin() is called.
class Audio {
public:
    bool begin(I2cBus& bus, uint8_t volumePct = 65);
    void end();

    bool ready() const { return active_; }
    void setVolume(uint8_t volumePct);
    uint8_t volume() const { return volumePct_; }

    // Returns false if the device is unavailable or the four slots are full.
    bool playTone(uint16_t freqHz, uint16_t durationMs, uint8_t volumePct);
    bool playTone(uint16_t freqHz, uint16_t durationMs) { return playTone(freqHz, durationMs, volumePct_); }
    void tick(uint32_t nowMs);

private:
    bool initCodec();
    bool applyVolume(uint8_t volumePct);
    static uint8_t volumeToReg(uint8_t pct);

    I2cBus* bus_ = nullptr;
    bool active_ = false;
    ToneQueue queue_;
    uint8_t volumePct_ = 65;
    uint8_t appliedVolume_ = 0;
};

} // namespace krax
