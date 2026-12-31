#pragma once

#include "core/JsonMini.hpp"
#include <cassert>
#include <string>
#include <vector>

namespace packets {
using Buffer = std::vector<uint8_t>;

inline std::string encode(const Buffer& bytes, size_t offset, size_t length) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    assert(offset + length <= bytes.size());
    std::string b64;
    for (size_t i = 0; i < length; i += 3) {
        const auto* p = &bytes[offset + i];
        const size_t n = length - i;
        const unsigned u = (p[0] << 16) | (n > 1 ? p[1] << 8 : 0) | (n > 2 ? p[2] : 0);
        b64 += alphabet[u >> 18];
        b64 += alphabet[(u >> 12) & 63];
        b64 += n > 1 ? alphabet[(u >> 6) & 63] : '=';
        b64 += n > 2 ? alphabet[u & 63] : '=';
    }
    return "\"offset\":" + std::to_string(offset) + ",\"data\":\"" + b64 + "\"";
}

inline std::string crc(const Buffer& app) {
    char value[9];
    json_mini::crc32Hex(json_mini::crc32Update(0, app.data(), app.size()), value);
    return std::string("\"crc32\":\"") + value + "\"";
}

} // namespace packets
