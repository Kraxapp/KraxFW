#pragma once

#include <memory>

namespace krax::vm {
struct KbcFile {
    std::unique_ptr<uint8_t[]> bytes;
    size_t size = 0;
    const char* read(const char*) { return "No file"; }
};
} // namespace krax::vm
