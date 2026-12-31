#include "Spectrum.hpp"

namespace krax {
namespace {

unsigned reverse8(unsigned x) {
    x = ((x & 0x55u) << 1) | ((x & 0xaau) >> 1);
    x = ((x & 0x33u) << 2) | ((x & 0xccu) >> 2);
    return ((x & 0x0fu) << 4) | ((x & 0xf0u) >> 4);
}

} // namespace

void Spectrum::transform() {
    // Radix-2 butterflies, starting on the bit-reversed input. Use one
    // rotation per column. No trig calls or heap allocations per frame.
    static constexpr Complex rotations[] = {
        {-1.0f, 0.0f}, {0.0f, -1.0f},
        {0.70710678119f, -0.70710678119f}, {0.92387953251f, -0.38268343237f},
        {0.98078528040f, -0.19509032202f}, {0.99518472667f, -0.09801714033f},
        {0.99879545621f, -0.04906767433f}, {0.99969881870f, -0.02454122852f}
    };
    size_t half = 1;
    for (const auto& step : rotations) {
        Complex phase{1, 0};
        for (size_t j = 0; j < half; ++j) {
            for (size_t i = j; i < kSize; i += half * 2) {
                const auto top = work_[i];
                const auto bottom = work_[i + half].times(phase);
                work_[i] = {top.re + bottom.re, top.im + bottom.im};
                work_[i + half] = {top.re - bottom.re, top.im - bottom.im};
            }
            phase = phase.times(step);
        }
        half *= 2;
    }
}

void Spectrum::analyze(const int16_t* samples, float mean, float (&power)[kBands]) {
    // Periodic Hann window, summed weight N/2. Apply it once per sample.
    Complex phase{1, 0};
    for (unsigned i = 0; i < kSize; ++i) {
        const float even = (samples[2 * i] - mean) * (0.5f - 0.5f * phase.re);
        phase = phase.times(kStep);
        const float odd = (samples[2 * i + 1] - mean) * (0.5f - 0.5f * phase.re);
        phase = phase.times(kStep);
        work_[reverse8(i)] = {even, odd};
    }
    transform();

    // Split FFT(even + i*odd) into the even and odd spectra, then form
    // X[k] = E[k] + exp(-2 pi i k/N) * O[k]. Only positive bins are needed.
    for (auto& value : power) value = 0;
    constexpr float scale = 4.0f / (kWindow * 32768.0f);
    phase = kStep;
    size_t band = 0;
    for (size_t k = 1; k < kSize; ++k) {
        if (k >= kEdges[0]) {
            if (k >= kEdges[band + 1]) ++band;
            const auto a = work_[k];
            const auto b = work_[kSize - k];
            const Complex odd{a.im + b.im, b.re - a.re};
            const auto term = odd.times(phase);
            const float re = (a.re + b.re + term.re) * (0.5f * scale);
            const float im = (a.im - b.im + term.im) * (0.5f * scale);
            const float squared = re * re + im * im;
            if (squared > power[band]) power[band] = squared;
        }
        phase = phase.times(kStep);
    }
}

} // namespace krax
