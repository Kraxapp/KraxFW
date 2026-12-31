#pragma once
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <string>

namespace fake {
struct Cdc {
    std::string input, output;
    size_t cursor = 0;
    unsigned flushes = 0;
    int available() const { return static_cast<int>(input.size() - cursor); }
    int read() {
        if (!available()) return -1;
        const auto c = static_cast<unsigned char>(input[cursor++]);
        if (cursor == input.size()) {
            cursor = 0;
            input.clear();
        }
        return c;
    }
    void print(const char* text) { output += text; }
    void println(const char* line) { output += line; output += '\n'; }
    void print(char c) { output += c; }
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    void printf(const char* pattern, ...) {
        char buf[2048];
        va_list args;
        va_start(args, pattern);
        const int length = std::vsnprintf(buf, sizeof(buf), pattern, args);
        va_end(args);
        assert(length >= 0 && static_cast<size_t>(length) < sizeof(buf));
        output += buf;
    }
    void flush() { ++flushes; }
};
} // namespace fake
inline fake::Cdc Serial;
