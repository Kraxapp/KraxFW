#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace krax::vm {

// Use the same 48 bytes for one free-form line or three short labels.
struct AddonFooter {
    static constexpr size_t kPairs = 3;
    static constexpr size_t kLabelBytes = 16;
    static constexpr size_t kKeyBytes = 12;

    char keys[kPairs][kKeyBytes]{};
    char labels[kPairs * kLabelBytes]{};
    uint8_t count = 0;

    const char* label(size_t index) const { return labels + index * kLabelBytes; }

    template<class Format>
    bool update(uint8_t argc, Format format) {
        AddonFooter next{};
        if (argc == 1) {
            format(0, next.labels, sizeof(next.labels));
            next.count = next.labels[0] ? 1 : 0;
        } else {
            for (size_t i = 0; i < kPairs && i * 2 + 1 < argc; ++i) {
                format(i * 2, next.keys[i], kKeyBytes);
                format(i * 2 + 1, next.labels + i * kLabelBytes, kLabelBytes);
                ++next.count;
            }
        }
        if (count == next.count && !memcmp(keys, next.keys, sizeof(keys)) &&
            !memcmp(labels, next.labels, sizeof(labels))) return false;
        *this = next;
        return true;
    }
};

} // namespace krax::vm
