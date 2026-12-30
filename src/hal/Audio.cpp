#include "Audio.hpp"
#include "BoardPins.hpp"
#include "core/Logger.hpp"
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
    if (!bus_) return false;
    auto wr = [&](uint8_t reg, uint8_t val) {
        return bus_->writeReg8(I2cAddr::kEs8311, reg, val) == Error::None;
    };

    // Assert digital/CSM reset, wait briefly, release, then power up CSM.
    if (!wr(0x00, 0x1F)) return false;
    delay(10);
    bool ok = true;
    ok &= wr(0x00, 0x00);
    ok &= wr(0x00, 0x80);

    // BCLK-as-MCLK mode: 16 kHz * 32-bit stereo = 64*Fs BCLK -> x4 = 256*Fs internal clock.
    ok &= wr(0x01, 0xBF);
    ok &= wr(0x02, 0x10); // PRE_DIV=0 (/1), PRE_MULTI=2 (x4)
    ok &= wr(0x03, 0x10); // ADC OSR
    ok &= wr(0x04, 0x10); // DAC OSR
    ok &= wr(0x05, 0x00); // ADC/DAC MCLK dividers = /1
    ok &= wr(0x06, 0x03); // BCLK divider (slave ignores)
    ok &= wr(0x07, 0x00); // LRCK div H
    ok &= wr(0x08, 0xFF); // LRCK div L (= 256)

    // 32-bit standard I2S frame matches ESP32 slot width cleanly.
    ok &= wr(0x09, 0x10);
    ok &= wr(0x0A, 0x10);

    // Power up analog references, DAC core, and speaker/headphone driver.
    ok &= wr(0x0D, 0x01);
    ok &= wr(0x0E, 0x02);
    ok &= wr(0x12, 0x00);
    ok &= wr(0x13, 0x10);
    ok &= wr(0x1C, 0x6A);
    ok &= wr(0x32, volumeToReg(volumePct_));
    ok &= wr(0x37, 0x08);
    ok &= wr(0x44, 0x08);
    return ok;
}

bool Audio::begin(I2cBus& bus, uint8_t volumePct) {
    if (active_) {
        setVolume(volumePct);
        return active_;
    }
    bus_ = &bus;
    volumePct_ = volumePct > 100 ? 100 : volumePct;

    i2s_config_t cfg{};
    cfg.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
    cfg.sample_rate = ToneQueue::kRate;
    cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
    cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
    cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    cfg.dma_buf_count = ToneQueue::kPages;
    cfg.dma_buf_len = ToneQueue::kDmaPage;
    cfg.use_apll = false;
    cfg.tx_desc_auto_clear = true;
    cfg.fixed_mclk = 0;

    if (i2s_driver_install(kPort, &cfg, 0, nullptr) != ESP_OK) {
        KRAX_LOGW("AUD", "i2s_driver_install failed");
        return false;
    }

    i2s_pin_config_t pins{};
    pins.mck_io_num = I2S_PIN_NO_CHANGE;
    pins.bck_io_num = BoardPins::kI2sBclk;
    pins.ws_io_num = BoardPins::kI2sLrck;
    pins.data_out_num = BoardPins::kI2sDout;
    pins.data_in_num = I2S_PIN_NO_CHANGE;

    if (i2s_set_pin(kPort, &pins) != ESP_OK) {
        KRAX_LOGW("AUD", "i2s_set_pin failed");
        i2s_driver_uninstall(kPort);
        return false;
    }

    i2s_zero_dma_buffer(kPort);
    delay(5); // Let BCLK/LRCK run before configuring ES8311 shadow registers

    if (!initCodec()) {
        KRAX_LOGW("AUD", "ES8311 I2C init failed");
        i2s_driver_uninstall(kPort);
        return false;
    }

    active_ = true;
    queue_.clear();
    appliedVolume_ = volumePct_;
    KRAX_LOGI("AUD", "ES8311 ready (vol=%u%%)", static_cast<unsigned>(volumePct_));
    return true;
}

void Audio::end() {
    if (!active_) return;
    if (bus_) {
        bus_->writeReg8(I2cAddr::kEs8311, 0x32, 0x00); // Mute DAC
        bus_->writeReg8(I2cAddr::kEs8311, 0x12, 0x02); // Power down DAC
        bus_->writeReg8(I2cAddr::kEs8311, 0x0D, 0xFC); // Power down analog
        bus_->writeReg8(I2cAddr::kEs8311, 0x00, 0x00); // Power down CSM
    }
    i2s_zero_dma_buffer(kPort);
    i2s_driver_uninstall(kPort);
    active_ = false;
    queue_.clear();
    bus_ = nullptr;
    KRAX_LOGI("AUD", "ES8311 stopped");
}

bool Audio::applyVolume(uint8_t pct) {
    if (appliedVolume_ == pct) return true;
    if (!active_ || !bus_ || bus_->writeReg8(I2cAddr::kEs8311, 0x32, volumeToReg(pct)) != Error::None) return false;
    appliedVolume_ = pct;
    return true;
}

void Audio::setVolume(uint8_t volumePct) {
    volumePct_ = volumePct > 100 ? 100 : volumePct;
    queue_.setVolume(volumePct_);
    if (active_ && !applyVolume(volumePct_)) end();
}

bool Audio::playTone(uint16_t freqHz, uint16_t durationMs, uint8_t volumePct) {
    if (!active_ || !queue_.push(freqHz, durationMs, volumePct)) return false;
    volumePct_ = volumePct;
    return true;
}

void Audio::tick(uint32_t nowMs) {
    if (!active_ || !queue_.size()) return;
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
