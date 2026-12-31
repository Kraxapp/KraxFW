#pragma once

#include <esp_system.h>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <deque>

using i2s_port_t = int;
using i2s_mode_t = int;
constexpr int I2S_NUM_0 = 0, I2S_MODE_MASTER = 1, I2S_MODE_RX = 2, I2S_MODE_TX = 4;
constexpr int I2S_BITS_PER_SAMPLE_16BIT = 16, I2S_BITS_PER_SAMPLE_32BIT = 32;
constexpr int I2S_CHANNEL_FMT_ONLY_LEFT = 1, I2S_CHANNEL_FMT_RIGHT_LEFT = 2;
constexpr int I2S_COMM_FORMAT_STAND_I2S = 1, ESP_INTR_FLAG_LEVEL1 = 1, I2S_PIN_NO_CHANGE = -1;
constexpr int ESP_ERR_TIMEOUT = 17;

struct i2s_config_t {
    int mode, sample_rate, bits_per_sample, channel_format, communication_format;
    int intr_alloc_flags, dma_buf_count, dma_buf_len;
    bool tx_desc_auto_clear;
};
struct i2s_pin_config_t {
    int mck_io_num, bck_io_num, ws_io_num, data_out_num, data_in_num;
};

namespace fake {
struct AudioDriver {
    bool open = false, rx = false;
    bool installFail = false, pinsFail = false, dmaFail = false;
    bool readFail = false, writeFail = false, misalign = false, blocked = false;
    unsigned installs = 0, closes = 0, reads = 0, writes = 0;
    std::deque<int16_t> input;
};
inline AudioDriver i2s;
}

inline esp_err_t i2s_driver_install(int port, const i2s_config_t* cfg, int n, void* q) {
    auto& d = fake::i2s;
    assert(!d.open && !port && cfg && !n && !q);
    assert(cfg->sample_rate == 16000 && cfg->dma_buf_len == 128 && cfg->dma_buf_count == 6);
    if (d.installFail) return ESP_FAIL;
    d.rx = (cfg->mode & I2S_MODE_RX) != 0;
    assert(cfg->mode == (I2S_MODE_MASTER | (d.rx ? I2S_MODE_RX : I2S_MODE_TX)));
    assert(cfg->bits_per_sample == (d.rx ? 16 : 32) && cfg->channel_format == (d.rx ? 1 : 2));
    assert(cfg->tx_desc_auto_clear != d.rx);
    ++d.installs;
    d.open = true;
    return ESP_OK;
}

inline esp_err_t i2s_driver_uninstall(int port) {
    auto& d = fake::i2s;
    assert(d.open && !port);
    d.input.clear();
    d.open = false;
    ++d.closes;
    return ESP_OK;
}

inline esp_err_t i2s_set_pin(int port, const i2s_pin_config_t* pins) {
    auto& d = fake::i2s;
    assert(!port && d.open && pins->mck_io_num == -1 && pins->bck_io_num == 41 && pins->ws_io_num == 43);
    assert(pins->data_out_num == (d.rx ? -1 : 42) && pins->data_in_num == (d.rx ? 46 : -1));
    return d.pinsFail ? ESP_FAIL : ESP_OK;
}

inline esp_err_t i2s_zero_dma_buffer(int port) {
    assert(!port && fake::i2s.open);
    return fake::i2s.dmaFail ? ESP_FAIL : ESP_OK;
}

inline esp_err_t i2s_read(int port, void* data, size_t bytes, size_t* got, unsigned wait) {
    auto& d = fake::i2s;
    assert(!port && d.open && d.rx && data && bytes && !(bytes % 2) && !wait);
    ++d.reads;
    if (d.readFail) return ESP_FAIL;
    *got = 0;
    auto* out = static_cast<int16_t*>(data);
    while (!d.input.empty() && *got < bytes) {
        *out++ = d.input.front();
        d.input.pop_front();
        *got += 2;
    }
    if (d.misalign) ++*got;
    return ESP_OK;
}

inline esp_err_t i2s_write(int port, const void* data, size_t bytes, size_t* sent, unsigned wait) {
    auto& d = fake::i2s;
    assert(!port && d.open && !d.rx && data && bytes && !(bytes % 8) && !wait);
    ++d.writes;
    if (d.writeFail) return ESP_FAIL;
    *sent = d.blocked ? 0 : d.misalign ? 1 : bytes;
    return d.blocked ? ESP_ERR_TIMEOUT : ESP_OK;
}
