#include "core/AudioLevel.hpp"
#include "core/Spectrum.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>

int main() {
    using namespace krax;
    constexpr double tau = 6.283185307179586;
    constexpr size_t n = Spectrum::kWindow;
    Spectrum spectrum;
    int16_t samples[n]{};
    float power[Spectrum::kBands];
    const auto measure = [&] {
        const auto level = audio_level::measure(samples, n);
        spectrum.analyze(samples, level.mean, power);
        return level.db;
    };
    for (auto& sample : samples) sample = 32767;
    assert(measure() == -60);
    for (auto x : power) assert(x == 0);
    for (size_t i = 0; i < n; ++i) samples[i] = i & 1 ? -32768 : 32767;
    assert(std::fabs(measure()) < 0.001f);
    assert(audio_level::measure(nullptr, n).db == -60);
    assert(audio_level::measure(samples, 0).db == -60);
    float maxError = 0;
    for (size_t bin = 2; bin < n / 2; ++bin) {
        for (size_t i = 0; i < n; ++i)
            samples[i] = static_cast<int16_t>(std::lround(900 + 16384 * std::sin(i * bin * tau / n + 0.7)));
        assert(std::fabs(measure() + 9.0309f) < 0.001f);
        const auto band = static_cast<size_t>(std::max_element(power, power + Spectrum::kBands) - power);
        assert(Spectrum::kEdges[band] <= bin && bin < Spectrum::kEdges[band + 1]);
        maxError = std::max(maxError, std::fabs(power[band] - 0.25f));
    }
    assert(maxError < 0.00005f);
    // Compare every band with a direct double-precision DFT on broadband data.
    uint32_t rng = 42;
    for (auto& sample : samples) {
        rng = rng * 1664525u + 1013904223u;
        sample = static_cast<int16_t>(static_cast<int>(rng >> 16) - 32768);
    }
    measure();
    for (size_t band = 0; band < Spectrum::kBands; ++band) {
        double largest = 0;
        for (unsigned k = Spectrum::kEdges[band]; k < Spectrum::kEdges[band + 1]; ++k) {
            double re = 0, im = 0;
            for (size_t i = 0; i < n; ++i) {
                const double phase = i * tau / n;
                const double sample = samples[i] * (1 - std::cos(phase)) * 2 / (n * 32768.0);
                re += sample * std::cos(k * phase);
                im -= sample * std::sin(k * phase);
            }
            largest = std::max(largest, re * re + im * im);
        }
        assert(std::fabs(power[band] - largest) < 1e-6);
    }
    std::printf("Spectrum: 254 bins, 16 reference bands, worst absolute power error %.8f\n", maxError);
}
