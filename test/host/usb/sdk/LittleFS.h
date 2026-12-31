#pragma once
#include <FS.h>
#include <esp_ota_ops.h>

namespace fake {
struct Flash {
    esp_partition_t volume{"littlefs", 1537};
    Bytes raw = Bytes(volume.size, 0xff);
    bool mounted = false, readable = true, formatted = false;
    unsigned formats = 0;
};
inline Flash flash;
} // namespace fake

struct Volume {
    bool begin(bool formatIfFailed, const char*, int, const char*) {
        assert(!formatIfFailed);
        return fake::flash.mounted = fake::flash.formatted;
    }
    bool format() {
        fake::flash.formats++;
        fake::fs = {};
        return fake::flash.formatted = true;
    }
    size_t totalBytes() const { return fake::flash.volume.size; }
    size_t usedBytes() const { return 0; }
    bool exists(const char* path) {
        return !std::strcmp(path, "/addons") ? fake::fs.directory : fake::fs.files.count(path) != 0;
    }
    bool mkdir(const char* path) {
        assert(!std::strcmp(path, "/addons"));
        return fake::fs.directory = true;
    }
    File open(const char* path, const char* mode = FILE_READ) {
        ++fake::fs.opens;
        if (!fake::flash.mounted || fake::fs.openError) return {};
        if (std::strcmp(mode, FILE_WRITE) == 0) fake::fs.files[path].clear();
        if (!exists(path)) return {};
        return {path, std::strcmp(path, "/addons") == 0};
    }
    bool remove(const char* path) {
        return !fake::fs.removeError && fake::fs.files.erase(path) == 1;
    }
    bool rename(const char* from, const char* to) {
        auto& fs = fake::fs;
        if (fs.renameError || !exists(from)) return false;
        fs.files[to] = std::move(fs.files.at(from));
        fs.files.erase(from);
        ++fs.renames;
        return true;
    }
};
inline Volume LittleFS;
