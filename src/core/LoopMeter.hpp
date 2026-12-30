#pragma once

#include "MemoryStats.hpp"

namespace krax {

// A sample runs from the preceding tick's end to this tick's end. Both
// the idle time and the work belong to this interval, even when a short
// idle poll is followed by a slow display update. Modular microseconds
// handle the low 32 bits of the ESP timer wrapping during a sample.
class LoopMeter {
public:
    void record(uint32_t start, uint32_t end, LoadStats& out) {
        const uint32_t period = end - previousEnd_;
        const uint32_t busy = end - start;
        previousEnd_ = end;
        if (!primed_) { primed_ = true; return; }
        if (!period || busy > period) return;
        busyUs_ += busy;
        periodUs_ += period;
        ++samples_;
        if (periodUs_ < 250000u) return;

        // Smooth before rounding to a whole percentage. Otherwise a steady
        // small load can disappear and a large one never reaches 100%.
        const uint32_t raw = static_cast<uint32_t>((busyUs_ * 10000u + periodUs_ / 2u) / periodUs_);
        smooth_ = smooth_ == kEmpty ? raw : (2u * smooth_ + raw + 1u) / 3u;
        out.cpuPct = static_cast<uint8_t>((smooth_ + 50u) / 100u);
        out.loopBusyUs = static_cast<uint32_t>(busyUs_ / samples_);
        out.loopPeriodUs = static_cast<uint32_t>(periodUs_ / samples_);
        busyUs_ = periodUs_ = 0;
        samples_ = 0;
    }

private:
    static constexpr uint32_t kEmpty = UINT32_MAX;
    uint64_t busyUs_ = 0, periodUs_ = 0;
    uint32_t previousEnd_ = 0, samples_ = 0, smooth_ = kEmpty;
    bool primed_ = false;
};

} // namespace krax
