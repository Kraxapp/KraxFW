#pragma once

#include "KbcValidator.hpp"
#include "core/LittleFsMount.hpp"

namespace krax::vm {

// Installer read-back, inspector and VM use identical size and I/O checks.
// The VM takes ownership of the buffer instead of copying a second image.
struct KbcFile {
    std::unique_ptr<uint8_t[]> bytes;
    size_t size = 0;

    const char* read(const char* path) {
        if (!path || !*path) return "Bad path";
        if (!ensureLittleFsMounted()) return "FS error";
        File file = LittleFS.open(path, FILE_READ);
        if (!file || file.isDirectory()) return "Open failed";
        size = file.size();
        if (size < sizeof(KbcHeader)) return "Truncated KBC";
        if (size > kKbcMaxFileSize) return "Too large (>32K)";
        bytes.reset(new (std::nothrow) uint8_t[size]);
        if (!bytes) return "Out of memory";
        if (file.read(bytes.get(), size) != size) return "Read error";
        return nullptr;
    }
};

} // namespace krax::vm
