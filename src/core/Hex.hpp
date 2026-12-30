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

template<size_t N>
inline bool parseHex(const char* text, uint8_t (&out)[N]) {
    const auto digit = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        return -1;
    };
    if (!text) return false;
    for (size_t i = 0; i < N; ++i) {
        const int hi = digit(*text++);
        if (hi < 0) return false;
        const int lo = digit(*text++);
        if (lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return !*text;
}

} // namespace krax
