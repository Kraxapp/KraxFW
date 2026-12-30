#pragma once

#include "JsonMini.hpp"

namespace krax::usb {

constexpr size_t kMaxChunkBytes = 1024;
constexpr size_t kLineBytes = 2048;
constexpr uint32_t kIdleMs = 30000;
static_assert(4 * ((kMaxChunkBytes + 2) / 3) + 180 < kLineBytes, "CDC chunk won't fit");

// Keep a partial command across polls. Discard the whole frame on overflow
// or a binary NUL. A stalled producer must not block a future session.
class Receiver {
public:
    enum class Event : uint8_t { None, Complete, Overflow, Invalid };
    Event feed(char c, uint32_t now) {
        lastRx_ = now;
        if (c == '\n') {
            if (error_ != Event::None) return error_;
            if (length_ && bytes_[length_ - 1] == '\r') --length_;
            bytes_[length_] = '\0';
            return length_ ? Event::Complete : Event::None;
        }
        if (!c) error_ = Event::Invalid;
        if (error_ != Event::None) return Event::None;
        if (length_ + 1 == kLineBytes) error_ = Event::Overflow;
        else bytes_[length_++] = c;
        return Event::None;
    }
    void reset() {
        memset(bytes_, 0, length_);
        length_ = 0;
        error_ = Event::None;
    }
    void expire(uint32_t now) {
        if ((length_ || error_ != Event::None) && now - lastRx_ >= 3000u) reset();
    }
    char* line() { return bytes_; }

    // Only borrow this after parsing the last command field. Reset wipes
    // both the original request and any bytes filled from the file.
    uint8_t* borrowChunkBuffer() {
        if (length_ < kMaxChunkBytes) length_ = kMaxChunkBytes;
        return reinterpret_cast<uint8_t*>(bytes_);
    }
private:
    char bytes_[kLineBytes]{};
    size_t length_ = 0;
    uint32_t lastRx_ = 0;
    Event error_ = Event::None;
};

// Read all other fields before this call. Decode into the already consumed
// part of the command, leaving the loop stack free for the flash driver.
inline const char* readChunk(char* line, size_t received, size_t& n) {
    n = 0;
    if (json_mini::findKeyValue(line, "offset")) {
        size_t offset = 0;
        if (!json_mini::extractUInt(line, "offset", offset)) return "invalid_offset";
        if (offset != received) return "offset_mismatch";
    }
    const char* data = json_mini::findKeyValue(line, "data");
    if (!json_mini::detail::readString(data, line, kLineBytes) || !*line) return "invalid_chunk";
    n = json_mini::decodeBase64(line, reinterpret_cast<uint8_t*>(line), kMaxChunkBytes);
    return n ? nullptr : "bad_base64";
}

} // namespace krax::usb
