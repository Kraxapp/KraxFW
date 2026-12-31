#pragma once

#include "I2cBus.hpp"
#include "ToneQueue.hpp"
#include <cstddef>
#include <cstdint>

namespace krax {

// ES8311 and I2S0 are shared by playback and the microphone. Only one
// stream may own the peripheral and its DMA buffers at a time.
class Audio {
public:
    bool begin(I2cBus& bus, uint8_t volumePct = 65);
    bool beginMic(I2cBus& bus);
    void end();

    bool ready() const { return mode_ == Mode::Speaker; }
    bool micReady() const { return mode_ == Mode::Mic; }
    void setVolume(uint8_t volumePct);
    uint8_t volume() const { return volumePct_; }

    bool playTone(uint16_t freqHz, uint16_t durationMs, uint8_t volumePct);
    bool playTone(uint16_t freqHz, uint16_t durationMs) { return playTone(freqHz, durationMs, volumePct_); }
    void tick(uint32_t nowMs);

    // Nonblocking. A short read is normal. A stalled or broken stream
    // releases the codec and reports micReady() == false.
    size_t readMic(int16_t* out, size_t capacity);
    float micLevel();
    static constexpr uint32_t kSampleRate = ToneQueue::kRate;
    static constexpr size_t kMicPage = 128;
    static constexpr size_t kMicPages = 6;

private:
    enum class Mode : uint8_t { Off, Speaker, Mic };
    bool start(I2cBus& bus, Mode mode);
    bool initCodec();
    void shutdownCodec();
    bool applyVolume(uint8_t pct);
    static uint8_t volumeToReg(uint8_t pct);

    I2cBus* bus_ = nullptr;
    Mode mode_ = Mode::Off;
    ToneQueue queue_;
    uint8_t volumePct_ = 65;
    uint8_t appliedVolume_ = 0;
    uint32_t lastInputMs_ = 0;
    float levelDb_ = -60.0f;
};

} // namespace krax
