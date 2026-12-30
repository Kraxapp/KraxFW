#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace krax::vm {

// One bounded cache per running add-on. The backing file implements read()
// and replace(). A failed replacement invalidates the cache so the next
// operation sees the last committed file. No allocation or I/O on cache hits.
class AddonStore {
public:
    static constexpr size_t kMaxBytes = 2048;
    static constexpr size_t kMaxEntries = 64;
    static constexpr size_t kKeyBytes = 47;
    static constexpr size_t kValueBytes = 95;

    template<class File>
    bool get(File& file, const char* key, char (&out)[kValueBytes + 1]) {
        out[0] = '\0';
        char cleanKey[kKeyBytes + 1];
        if (!normalize(cleanKey, key, true) || !*cleanKey || !load(file)) return false;
        const Match m = find(cleanKey);
        if (!m.found) return false;
        const size_t n = m.end - m.value - 1;
        memcpy(out, bytes_ + m.value, n);
        out[n] = '\0';
        return true;
    }

    // A null value deletes the key. An empty string is a stored value.
    template<class File>
    bool set(File& file, const char* key, const char* value) {
        char cleanKey[kKeyBytes + 1], cleanValue[kValueBytes + 1];
        if (!normalize(cleanKey, key, true) || !*cleanKey ||
            (value && !normalize(cleanValue, value, false)) || !load(file)) return false;
        const Match m = find(cleanKey);
        if (!value && !m.found) return true;
        const size_t keyLen = strlen(cleanKey);
        const size_t valLen = value ? strlen(cleanValue) : 0;
        if (value && m.found && valLen == m.end - m.value - 1 &&
            !memcmp(bytes_ + m.value, cleanValue, valLen)) return true;

        const size_t kept = size_ - (m.end - m.start);
        if (value && (kept + keyLen + valLen + 2 > kMaxBytes ||
                      (!m.found && count_ >= kMaxEntries))) return false;
        if (m.found) {
            memmove(bytes_ + m.start, bytes_ + m.end, size_ - m.end);
            --count_;
        }
        size_ = kept;
        if (value) {
            memcpy(bytes_ + size_, cleanKey, keyLen);
            size_ += keyLen;
            bytes_[size_++] = '=';
            memcpy(bytes_ + size_, cleanValue, valLen);
            size_ += valLen;
            bytes_[size_++] = '\n';
            ++count_;
        }
        loaded_ = file.replace(bytes_, size_);
        return loaded_;
    }

private:
    struct Match {
        size_t start = 0, value = 0, end = 0;
        bool found = false;
    };

    template<size_t N>
    static bool normalize(char (&dst)[N], const char* src, bool key) {
        if (!src) return false;
        size_t i = 0;
        for (; src[i]; ++i) {
            if (i + 1 >= N) return false;
            const char c = src[i];
            dst[i] = c == '\r' || c == '\n' ? ' ' : key && c == '=' ? '_' : c;
        }
        dst[i] = '\0';
        return true;
    }

    template<class File>
    bool load(File& file) {
        if (loaded_) return true;
        size_ = 0;
        count_ = 0;
        if (!file.read(bytes_, kMaxBytes, size_) || size_ > kMaxBytes) return false;
        // Never rewrite a partial, malformed or oversized existing document.
        for (size_t pos = 0; pos < size_;) {
            const size_t begin = pos;
            while (pos < size_ && bytes_[pos] != '=' && bytes_[pos] != '\n' && bytes_[pos]) ++pos;
            if (pos == size_ || bytes_[pos] != '=' || pos == begin || pos - begin > kKeyBytes) return false;
            if (count_ >= kMaxEntries) return false;
            const size_t keyLen = pos - begin;
            for (size_t prev = 0; prev < begin;) {
                if (begin - prev > keyLen && bytes_[prev + keyLen] == '=' &&
                    !memcmp(bytes_ + prev, bytes_ + begin, keyLen)) return false;
                while (bytes_[prev++] != '\n') {} // Only previously validated lines.
            }
            const size_t value = ++pos;
            while (pos < size_ && bytes_[pos] != '\n' && bytes_[pos]) ++pos;
            if (pos == size_ || bytes_[pos] != '\n' || pos - value > kValueBytes) return false;
            ++pos;
            ++count_;
        }
        loaded_ = true;
        return true;
    }

    Match find(const char* key) const {
        const size_t len = strlen(key);
        for (size_t pos = 0; pos < size_;) {
            const size_t begin = pos;
            while (bytes_[pos] != '\n') ++pos; // load() validated the terminator
            ++pos;
            if (pos - begin >= len + 2 && bytes_[begin + len] == '=' && !memcmp(bytes_ + begin, key, len)) {
                return {begin, begin + len + 1, pos, true};
            }
        }
        return {};
    }

    char bytes_[kMaxBytes];
    size_t size_ = 0;
    uint16_t count_ = 0;
    bool loaded_ = false;
};

} // namespace krax::vm
