#pragma once

#include "I2cBus.hpp"
#include <cstddef>
#include <cstdint>

namespace krax {

struct ImuSample {
    float ax = 0.0f;       // Acceleration X (g)
    float ay = 0.0f;       // Acceleration Y (g)
    float az = 0.0f;       // Acceleration Z (g)
    float gx = 0.0f;       // Angular rate X (deg/s)
    float gy = 0.0f;       // Angular rate Y (deg/s)
    float gz = 0.0f;       // Angular rate Z (deg/s)
    float pitchDeg = 0.0f; // Tilt pitch (degrees)
    float rollDeg = 0.0f;  // Tilt roll (degrees)
};

// Lazy Bosch BMI270 6-axis IMU driver on Cardputer-Adv internal I2C (0x69).
// Not stored inside Hal so idle firmware pays 0 B static BSS.
class Imu {
public:
    bool begin(I2cBus& bus);
    void end();

    bool isReady() const { return ready_; }
    bool read(ImuSample& out);

private:
    I2cBus* bus_ = nullptr;
    bool ready_ = false;
};

// Shares one synchronous reading across the VM's separate axis queries.
// An unavailable sensor is retried lazily, without blocking every request.
class ImuSampler {
public:
    const ImuSample* get(I2cBus& bus);
    void end();

private:
    Imu sensor_;
    ImuSample sample_{};
    uint32_t lastMs_ = 0;
    uint16_t intervalMs_ = 0;
    uint8_t failures_ = 0;
    bool valid_ = false;
};

} // namespace krax
