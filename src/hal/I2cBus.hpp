#pragma once

#include "core/Types.hpp"
#include <Wire.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace krax {

// Thread-safe wrapper around an ESP32 TwoWire bus.
// Ensures future FreeRTOS module tasks (audio/IMU/sensors) cannot collide with keyboard I/O.
class I2cBus {
public:
    I2cBus() = default;
    ~I2cBus();
    I2cBus(const I2cBus&) = delete;
    I2cBus& operator=(const I2cBus&) = delete;

    bool begin(TwoWire& wire, int8_t sda, int8_t scl, uint32_t freqHz);
    // Retry an initial Wire failure without changing the configured pins or clock.
    bool retryBegin();
    void end();

    bool isReady() const { return ready_.load(); }
    bool probe(uint8_t addr);
    Result<uint8_t> readReg8(uint8_t addr, uint8_t reg);
    size_t readRegs(uint8_t addr, uint8_t reg, uint8_t* out, size_t len);
    Error writeRegs(uint8_t addr, uint8_t reg, const uint8_t* data, size_t len);
    Error writeReg8(uint8_t addr, uint8_t reg, uint8_t value);

    // Cooperative sweep of the usable 7-bit address range. State belongs to
    // the screen so an idle bus needs no permanent scan buffer.
    class Scan {
    public:
        bool done() const { return next_ > kLast; }
        uint8_t count() const { return count_; }
        uint8_t address(uint16_t index) const { return index < count_ ? addresses_[index] : 0; }
        uint8_t progress() const {
            return static_cast<uint8_t>((next_ - kFirst) * 100u / sizeof(addresses_));
        }

    private:
        friend class I2cBus;
        static constexpr uint8_t kFirst = 0x08, kLast = 0x77;
        uint8_t addresses_[kLast - kFirst + 1]{};
        uint8_t next_ = kFirst, count_ = 0;
    };
    Error scanStep(Scan& scan);

private:
    bool startLocked();
    Error read(uint8_t addr, uint8_t reg, uint8_t* out, size_t len);

    TwoWire* wire_ = nullptr;
    uint32_t freqHz_ = 0;
    int8_t sda_ = -1;
    int8_t scl_ = -1;
    std::atomic<bool> ready_{false};
    StaticSemaphore_t mutexBuf_{};
    SemaphoreHandle_t mutex_ = nullptr;
};

} // namespace krax
