#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace krax::audio_level {

constexpr float kFloorDb = -60.0f;

struct Reading {
    float mean = 0;
    float db = kFloorDb;
};

// Root mean square relative to signed 16-bit full scale, excluding DC.
// The longest input is one DMA ring (768 samples).
inline Reading measure(const int16_t* samples, size_t count, float gain = 1.0f) {
    if (!samples || !count || gain <= 0.0f) return {};
    int32_t sum = 0;
    for (size_t i = 0; i < count; ++i) sum += samples[i];
    const float mean = static_cast<float>(sum) / count;
    float energy = 0;
    for (size_t i = 0; i < count; ++i) {
        const float delta = static_cast<float>(samples[i]) - mean;
        energy += delta * delta;
    }
    const float ratio = energy / count * (gain * gain / (32768.0f * 32768.0f));
    return {mean, ratio <= 1e-6f ? kFloorDb : ratio >= 1.0f ? 0.0f : 10.0f * log10f(ratio)};
}

} // namespace krax::audio_level
