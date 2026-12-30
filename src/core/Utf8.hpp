#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace krax::utf8 {

// Width of a complete scalar, or zero at the end or on an invalid sequence.
// Every continuation check stops before reading past a terminating zero.
inline size_t width(const char* s) {
    if (!s || !*s) return 0;
    const auto* p = reinterpret_cast<const uint8_t*>(s);
    const uint8_t lead = p[0];
    if (lead < 0x80) return 1;
    if (lead < 0xc2 || lead > 0xf4) return 0;
    if ((p[1] & 0xc0) != 0x80) return 0;
    if (lead < 0xe0) return 2;
    if ((lead == 0xe0 && p[1] < 0xa0) || (lead == 0xed && p[1] >= 0xa0)) return 0;
    if ((p[2] & 0xc0) != 0x80) return 0;
    if (lead < 0xf0) return 3;
    if ((lead == 0xf0 && p[1] < 0x90) || (lead == 0xf4 && p[1] >= 0x90)) return 0;
    return (p[3] & 0xc0) == 0x80 ? 4 : 0;
}

inline size_t offset(const char* s, size_t count) {
    size_t i = 0;
    while (s && s[i] && count--) {
        const size_t n = width(s + i);
        i += n ? n : 1;
    }
    return i;
}

inline size_t prefix(const char* s, size_t limit) {
    size_t i = 0;
    while (s && i < limit && s[i]) {
        const size_t n = width(s + i);
        if (!n || n > limit - i) break;
        i += n;
    }
    return i;
}

inline size_t copy(char* dst, size_t capacity, const char* text) {
    if (!dst || !capacity) return 0;
    const size_t n = prefix(text, capacity - 1);
    if (n) memmove(dst, text, n);
    dst[n] = '\0';
    return n;
}

} // namespace krax::utf8
