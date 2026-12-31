#include "Audio.hpp"
#include "BoardPins.hpp"
#include "core/Logger.hpp"
#include "core/AudioLevel.hpp"
#include <Arduino.h>
#include <driver/i2s.h>

namespace krax {

namespace {
constexpr i2s_port_t kPort = I2S_NUM_0;
} // namespace

uint8_t Audio::volumeToReg(uint8_t pct) {
    if (pct == 0) return 0x00;
    if (pct > 100) pct = 100;
    // ES8311 DAC_VOL: 0x00 = mute, 0xBF = 0 dB, keep inside distortion-free range 0x50..0xBC.
    return static_cast<uint8_t>(0x50u + (static_cast<uint16_t>(pct) * (0xBCu - 0x50u)) / 100u);
}

bool Audio::initCodec() {
    const auto write = [&](uint8_t reg, uint8_t val) {
        return bus_->writeReg8(I2cAddr::kEs8311, reg, val) == Error::None;
    };
    if (!write(0x00, 0x1F)) return false;
    delay(10);

    // BCLK as MCLK, 256*Fs. The speaker uses two 32-bit slots (x4)
    // and the microphone two 16-bit slots (x8). Keep DAC muted in RX.
    struct Setting { uint8_t reg, speaker, mic; };
    static constexpr Setting setup[] = {
        {0x00, 0x00, 0x00}, {0x00, 0x80, 0x80},
        {0x01, 0xBF, 0xBF}, {0x02, 0x10, 0x18},
        {0x03, 0x10, 0x10}, {0x04, 0x10, 0x10},
        {0x05, 0x00, 0x00}, {0x06, 0x03, 0x03},
        {0x07, 0x00, 0x00}, {0x08, 0xFF, 0xFF},
        {0x09, 0x10, 0x0C}, {0x0A, 0x10, 0x0C}, // I2S format
        {0x0D, 0x01, 0x01}, {0x0E, 0x02, 0x02},
        {0x12, 0x00, 0x02}, {0x13, 0x10, 0x00}, // DAC and driver
    };
    for (const auto& reg : setup) {
        if (!write(reg.reg, micReady() ? reg.mic : reg.speaker)) return false;
    }
    if (micReady() && (!write(0x14, 0x1A) || !write(0x15, 0x40) ||
                       !write(0x16, 0x04) || !write(0x17, 0xBF))) return false;
    return write(0x1C, 0x6A) && write(0x32, micReady() ? 0x00 : volumeToReg(volumePct_)) &&
           write(0x37, 0x08) && write(0x44, 0x08);
}

void Audio::shutdownCodec() {
    if (!bus_) return;
    bus_->writeReg8(I2cAddr::kEs8311, 0x32, 0x00);
    if (micReady()) {
        bus_->writeReg8(I2cAddr::kEs8311, 0x14, 0x00);
        bus_->writeReg8(I2cAddr::kEs8311, 0x0E, 0xFF);
    } else {
        bus_->writeReg8(I2cAddr::kEs8311, 0x12, 0x02);
    }
    bus_->writeReg8(I2cAddr::kEs8311, 0x0D, 0xFC);
    bus_->writeReg8(I2cAddr::kEs8311, 0x00, 0x00);
}

bool Audio::begin(I2cBus& bus, uint8_t volumePct) {
    if (ready() && bus_ == &bus) {
        setVolume(volumePct);
        return ready();
    }
    volumePct_ = volumePct > 100 ? 100 : volumePct;
    return start(bus, Mode::Speaker);
}

bool Audio::beginMic(I2cBus& bus) {
    if (micReady() && bus_ == &bus) return true;
    return start(bus, Mode::Mic);
}

bool Audio::start(I2cBus& bus, Mode mode) {
    end();
    if (!bus.probe(I2cAddr::kEs8311)) return false;
    const bool input = mode == Mode::Mic;
    i2s_config_t cfg{};
    cfg.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | (input ? I2S_MODE_RX : I2S_MODE_TX));
    cfg.sample_rate = kSampleRate;
    cfg.bits_per_sample = input ? I2S_BITS_PER_SAMPLE_16BIT : I2S_BITS_PER_SAMPLE_32BIT;
    cfg.channel_format = input ? I2S_CHANNEL_FMT_ONLY_LEFT : I2S_CHANNEL_FMT_RIGHT_LEFT;
    cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    cfg.dma_buf_count = input ? kMicPages : ToneQueue::kPages;
    cfg.dma_buf_len = input ? kMicPage : ToneQueue::kDmaPage;
    cfg.tx_desc_auto_clear = !input;
    if (i2s_driver_install(kPort, &cfg, 0, nullptr) != ESP_OK) return false;

    i2s_pin_config_t pins{};
    pins.mck_io_num = I2S_PIN_NO_CHANGE;
    pins.bck_io_num = BoardPins::kI2sBclk;
    pins.ws_io_num = BoardPins::kI2sLrck;
    pins.data_out_num = input ? I2S_PIN_NO_CHANGE : BoardPins::kI2sDout;
    pins.data_in_num = input ? BoardPins::kI2sDin : I2S_PIN_NO_CHANGE;
    if (i2s_set_pin(kPort, &pins) != ESP_OK || i2s_zero_dma_buffer(kPort) != ESP_OK) {
        i2s_driver_uninstall(kPort);
        return false;
    }
    delay(5); // Let clocks stabilize before programming the codec.
    mode_ = mode;
    bus_ = &bus;
    if (!initCodec()) {
        end();
        return false;
    }
    appliedVolume_ = volumePct_;
    lastInputMs_ = millis();
    levelDb_ = audio_level::kFloorDb;
    return true;
}

void Audio::end() {
    if (mode_ == Mode::Off) return;
    shutdownCodec();
    if (ready()) i2s_zero_dma_buffer(kPort);
    i2s_driver_uninstall(kPort);
    mode_ = Mode::Off;
    queue_.clear();
    bus_ = nullptr;
}

size_t Audio::readMic(int16_t* out, size_t capacity) {
    if (!micReady() || !out || !capacity) return 0;
    if (capacity > kMicPages * kMicPage) capacity = kMicPages * kMicPage;
    const size_t bytes = capacity * sizeof(int16_t);
    size_t got = 0;
    const auto err = i2s_read(kPort, out, bytes, &got, 0);
    const auto now = millis();
    if ((err != ESP_OK && err != ESP_ERR_TIMEOUT) || got > bytes || got % sizeof(int16_t) ||
        (!got && now - lastInputMs_ >= 250u)) {
        end();
        return 0;
    }
    if (got) lastInputMs_ = now;
    return got / sizeof(int16_t);
}

float Audio::micLevel() {
    if (!micReady()) return audio_level::kFloorDb;
    int16_t block[kMicPage];
    // Drain at most one DMA ring. The VM gets the newest available
    // measurement, including when it calls mic.level() twice in one frame.
    for (size_t i = 0; i < kMicPages; ++i) {
        const auto count = readMic(block, kMicPage);
        if (!micReady()) return audio_level::kFloorDb;
        if (count >= 16) levelDb_ = audio_level::measure(block, count).db;
        if (count < kMicPage) break;
    }
    return millis() - lastInputMs_ < 50u ? levelDb_ : audio_level::kFloorDb;
}

bool Audio::applyVolume(uint8_t pct) {
    if (appliedVolume_ == pct) return true;
    if (!ready() || !bus_ || bus_->writeReg8(I2cAddr::kEs8311, 0x32, volumeToReg(pct)) != Error::None) return false;
    appliedVolume_ = pct;
    return true;
}

void Audio::setVolume(uint8_t volumePct) {
    volumePct_ = volumePct > 100 ? 100 : volumePct;
    queue_.setVolume(volumePct_);
    if (ready() && !applyVolume(volumePct_)) end();
}

bool Audio::playTone(uint16_t freqHz, uint16_t durationMs, uint8_t volumePct) {
    if (!ready() || !queue_.push(freqHz, durationMs, volumePct)) return false;
    volumePct_ = volumePct;
    return true;
}

void Audio::tick(uint32_t nowMs) {
    if (!ready() || !queue_.size()) return;
    auto volume = [this](uint8_t pct) { return applyVolume(pct); };
    auto write = [](const int32_t* stereo, size_t frames) -> size_t {
        constexpr size_t frameBytes = 2 * sizeof(int32_t);
        size_t written = 0;
        // A busy DMA ring is normal. Continue at the exact sample next tick.
        const auto err = i2s_write(kPort, stereo, frames * frameBytes, &written, 0);
        if ((err != ESP_OK && err != ESP_ERR_TIMEOUT) || written % frameBytes) return frames + 1;
        return written / frameBytes;
    };
    if (!queue_.pump(nowMs, volume, write)) {
        KRAX_LOGW("AUD", "Output stalled");
        end();
    }
}

} // namespace krax
