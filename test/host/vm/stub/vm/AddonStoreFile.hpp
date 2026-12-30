#pragma once

#include <cstring>
#include <string>

namespace krax::vm {

// The real AddonStore still parses, validates and commits these bytes.
struct AddonStoreFile {
    static inline std::string data;
    explicit AddonStoreFile(const char*) {}
    bool read(char* out, size_t cap, size_t& used) const {
        if (data.size() > cap) return false;
        used = data.size();
        memcpy(out, data.c_str(), used);
        return true;
    }
    bool replace(const char* src, size_t n) const {
        data.assign(src, n);
        return true;
    }
};

} // namespace krax::vm
