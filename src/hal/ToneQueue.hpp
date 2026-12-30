#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace krax {

// Keep only four descriptors, never a full second of PCM in RAM. The sink
// consumes complete stereo frames, returning zero when DMA has no room.
class ToneQueue {
public:
    static constexpr uint32_t kRate = 16000;
    static constexpr uint16_t kDmaPage = 128;
    static constexpr uint16_t kPages = 6;
    static constexpr uint8_t kCapacity = 4;
    static constexpr uint16_t kMaxMs = 500;
    static constexpr uint16_t kChunk = 32;

    bool push(uint16_t hz, uint16_t ms, uint8_t volume) {
        if (count_ >= kCapacity || hz < 120 || hz > 12000 || !ms || ms > kMaxMs || volume > 100) return false;
        tones_[(first_ + count_) % kCapacity] = {hz, ms, volume};
        ++count_;
        return true;
    }

    void clear() { first_ = count_ = 0; started_ = false; }
    uint8_t size() const { return count_; }
    void setVolume(uint8_t volume) {
        for (auto& tone : tones_) tone.volume = volume;
    }

    template<class SetVolume, class Write>
    bool pump(uint32_t nowMs, SetVolume setVolume, Write write) {
        if (!count_) return true;
        if (started_ && sent_ == padded_ && nowMs - startMs_ >= tones_[first_].ms) {
            first_ = (first_ + 1) % kCapacity;
            started_ = false;
            if (--count_ == 0) return true;
        }
        const auto tone = tones_[first_];
        if (!started_) {
            if (!setVolume(tone.volume)) return false;
            frames_ = static_cast<uint16_t>(kRate * tone.ms / 1000u);
            // Finish the final DMA page with silence, even on a short tone.
            padded_ = static_cast<uint16_t>(((frames_ + kDmaPage - 1) / kDmaPage) * kDmaPage);
            sent_ = 0;
            lastWriteMs_ = startMs_ = nowMs;
            started_ = true;
        }
        if (sent_ == padded_) return true;
        if (nowMs - lastWriteMs_ >= 250u) return false;

        int32_t stereo[kChunk * 2];
        constexpr uint16_t budget = kDmaPage * kPages;
        const uint16_t stop = sent_ + budget < padded_ ? sent_ + budget : padded_;
        while (sent_ < stop) {
            const uint16_t n = stop - sent_ < kChunk ? stop - sent_ : kChunk;
            fill(stereo, n, tone.hz, tone.volume != 0);
            const size_t written = write(stereo, n);
            if (written > n) return false;
            if (written) {
                if (!sent_) startMs_ = nowMs;
                sent_ = static_cast<uint16_t>(sent_ + written);
                lastWriteMs_ = nowMs;
            }
            if (written < n) break;
        }
        return true;
    }

private:
    struct Tone {
        uint16_t hz;
        uint16_t ms;
        uint8_t volume;
    };
    void fill(int32_t* stereo, uint16_t n, uint16_t hz, bool audible) const {
        constexpr float step = 6.28318530718f / kRate;
        const uint16_t fade = frames_ > 160 ? 64 : frames_ / 3;
        // Derive phase from the count actually accepted by the sink. A
        // partial write cannot skip samples or change the following chunk.
        uint32_t phase = (static_cast<uint32_t>(sent_) * hz) % kRate;
        for (uint16_t i = 0; i < n; ++i) {
            const uint16_t index = sent_ + i;
            int32_t sample = 0;
            if (audible && index < frames_) {
                const uint16_t tail = frames_ - index - 1;
                const uint16_t edge = index < tail ? index : tail;
                const float env = edge < fade ? static_cast<float>(edge) / fade : 1.0f;
                sample = static_cast<int32_t>(sinf(phase * step) * env * 22000.0f) * 65536;
            }
            stereo[i * 2] = stereo[i * 2 + 1] = sample;
            phase += hz;
            if (phase >= kRate) phase -= kRate;
        }
    }

    Tone tones_[kCapacity]{};
    uint16_t frames_ = 0, padded_ = 0, sent_ = 0;
    uint8_t first_ = 0, count_ = 0;
    bool started_ = false;
    uint32_t startMs_ = 0, lastWriteMs_ = 0;
};

} // namespace krax
