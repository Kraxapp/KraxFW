#pragma once

#include <cstddef>
#include <cstdint>

namespace krax {

// 512 real samples at 16 kHz. Packing even/odd samples into one complex
// transform keeps the entire workspace in the active screen's 4 KiB arena.
class Spectrum {
public:
    static constexpr size_t kWindow = 512;
    static constexpr size_t kBands = 16;
    static constexpr uint32_t kSampleRate = 16000;

    // Each edge is an inclusive bin. The 16 bands cover every bin from
    // 62.5 Hz to Nyquist (exclusive), with no gaps between the labels.
    static constexpr uint16_t kEdges[kBands + 1] = {
        2, 5, 6, 8, 10, 13, 17, 22, 29, 37, 48, 63, 82, 107, 139, 182, 256
    };

    // Return the strongest squared peak amplitude in each band relative
    // to full scale. A bin-centred 16-bit sine at half scale gives 0.25.
    void analyze(const int16_t* samples, float mean, float (&power)[kBands]);

private:
    struct Complex {
        float re, im;
        Complex times(Complex other) const {
            return {re * other.re - im * other.im, re * other.im + im * other.re};
        }
    };
    void transform();
    static constexpr size_t kSize = kWindow / 2;
    static constexpr Complex kStep = {0.99992470184f, -0.01227153829f}; // exp(-2 pi i / 512)
    Complex work_[kSize];
};

} // namespace krax
