#pragma once

#include "core/LittleFsMount.hpp"
#include <cerrno>
#include <cstdio>

namespace krax::vm {

// Use the mounted VFS directly: unlike File::close(), fclose reports a
// deferred flush failure. Both names are on the same LittleFS volume.
class AddonStoreFile {
public:
    explicit AddonStoreFile(const char* slug) {
        snprintf(path_, sizeof(path_), "%s/addons/%.40s.kv", kLittleFsRoot, slug);
    }

    bool read(char* out, size_t capacity, size_t& size) const {
        size = 0;
        if (!ensureLittleFsMounted()) return false;
        FILE* file = fopen(path_, "rb");
        if (!file) return errno == ENOENT;
        size = fread(out, 1, capacity, file);
        const bool ok = fgetc(file) == EOF && feof(file) && !ferror(file);
        return fclose(file) == 0 && ok;
    }

    bool replace(const char* data, size_t size) const {
        char tmp[80]{};
        snprintf(tmp, sizeof(tmp), "%s.tmp", path_);
        FILE* file = fopen(tmp, "wb");
        if (!file) return false;
        const bool complete = fwrite(data, 1, size, file) == size && fflush(file) == 0 && !ferror(file);
        const bool closed = fclose(file) == 0;
        if (complete && closed && rename(tmp, path_) == 0) return true;
        remove(tmp);
        return false;
    }

private:
    char path_[72]{};
};

} // namespace krax::vm
