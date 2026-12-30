#pragma once

#include "BoardConfig.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace krax::firmware {

// The SDK stores its library build version in esp_app_desc_t. Our own
// descriptor follows it at a fixed offset in the first ESP image segment.
struct Descriptor {
    char signature[8];
    char board[16];
    char version[32];
    uint8_t reserved[8];
};
static_assert(sizeof(Descriptor) == 64);

constexpr Descriptor identity() {
    Descriptor result{"KRAXFW\1", "cardputer-adv", {}, {}};
    for (size_t i = 0; FirmwareInfo::kVersion[i]; ++i) result.version[i] = FirmwareInfo::kVersion[i];
    return result;
}
static_assert(identity().version[0] && !identity().version[31], "KraxFW version must fit the image descriptor");
extern const Descriptor descriptor;

constexpr size_t kElfOffset = 176;
constexpr size_t kDescriptorOffset = 288;
constexpr size_t kPrefixBytes = kDescriptorOffset + sizeof(Descriptor);
static_assert(kPrefixBytes % 16 == 0);

struct Expected {
    char version[sizeof(Descriptor::version)]{};
    uint8_t elf[32]{};
    bool bound() const { return version[0]; }
};

inline bool validVersion(const char* version) {
    if (*version < '0' || *version > '9') return false;
    for (size_t i = 0; i < sizeof(Descriptor::version); ++i) {
        const char ch = version[i];
        if (!ch) return true;
        if ((ch < '0' || ch > '9') && (ch < 'a' || ch > 'z') &&
            (ch < 'A' || ch > 'Z') && ch != '.' && ch != '-' && ch != '+') return false;
    }
    return false;
}

// Accumulate only the header, even with one-byte packets. No OTA handle or
// flash erase is needed to reject a mismatched release at this stage.
class Prefix {
public:
    size_t append(const uint8_t* src, size_t n) {
        const size_t left = sizeof(bytes_) - length_;
        if (n > left) n = left;
        if (n) memcpy(bytes_ + length_, src, n);
        length_ += n;
        return n;
    }

    bool ready() const { return length_ == sizeof(bytes_); }
    const uint8_t* data() const { return bytes_; }

    const char* validate(const Expected& expected) const {
        constexpr uint8_t appMagic[] = {0x32, 0x54, 0xcd, 0xab};
        if (!ready() || bytes_[0] != 0xe9 || bytes_[1] == 0 || bytes_[1] > 16 ||
            bytes_[12] != 9 || bytes_[13] != 0 || memcmp(bytes_ + 32, appMagic, sizeof(appMagic))) {
            return "ota_invalid_image";
        }
        const uint8_t* elf = data() + kElfOffset;
        if (expected.bound() && memcmp(elf, expected.elf, sizeof(expected.elf))) return "ota_wrong_build";

        const uint8_t* tag = data() + kDescriptorOffset;
        constexpr Descriptor local = identity();
        // Keep legacy clients that only send size + SHA-256 compatible with
        // older untagged images. A bound upload always requires a descriptor.
        if (memcmp(tag, local.signature, 6)) return expected.bound() ? "ota_missing_descriptor" : nullptr;
        if (memcmp(tag, local.signature, sizeof(local.signature))) return "ota_unknown_format";
        if (memcmp(tag + offsetof(Descriptor, board), local.board, sizeof(local.board))) return "ota_wrong_board";
        const char* version = reinterpret_cast<const char*>(tag + offsetof(Descriptor, version));
        if (!validVersion(version) || (expected.bound() && strcmp(version, expected.version))) return "ota_wrong_version";
        return nullptr;
    }

private:
    uint8_t bytes_[kPrefixBytes]{};
    size_t length_ = 0;
};

} // namespace krax::firmware
