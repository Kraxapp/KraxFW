#pragma once
#include <Arduino.h>
#include <algorithm>
#include <map>
#include <vector>
#include <cstring>

inline constexpr char FILE_READ[] = "r", FILE_WRITE[] = "w";

namespace fake {
using Bytes = std::vector<uint8_t>;
struct Files {
    std::map<std::string, Bytes> files;
    bool directory = false;
    bool openError = false, writeError = false, renameError = false, removeError = false;
    bool readError = false, corruptRead = false;
    unsigned renames = 0, opens = 0;
};
inline Files fs;
} // namespace fake

struct File {
    std::string path{};
    bool directory = false;
    size_t cursor = 0;
    explicit operator bool() const { return !path.empty(); }
    bool isDirectory() const { return directory; }
    void close() { path.clear(); }
    size_t size() const { return fake::fs.files.at(path).size(); }
    size_t read(uint8_t* dst, size_t count) {
        const auto& file = fake::fs.files.at(path);
        if (fake::fs.readError || cursor >= file.size()) return 0;
        count = std::min(count, file.size() - cursor);
        std::memcpy(dst, file.data() + cursor, count);
        if (count && fake::fs.corruptRead) dst[0] ^= 1;
        cursor += count;
        return count;
    }
    size_t write(const uint8_t* data, size_t count) {
        auto& file = fake::fs.files.at(path);
        if (fake::fs.writeError && count) --count;
        file.insert(file.end(), data, data + count);
        return count;
    }
};
