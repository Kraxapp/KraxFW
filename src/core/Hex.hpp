#pragma once

#include <cstddef>
#include <cstdint>

namespace krax {

template<size_t N>
inline void formatHex(const uint8_t (&bytes)[N], char (&out)[N * 2 + 1]) {
    constexpr char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < N; ++i) {
        out[i * 2] = digits[bytes[i] >> 4];
        out[i * 2 + 1] = digits[bytes[i] & 15u];
    }
    out[N * 2] = '\0';
}

} // namespace krax
