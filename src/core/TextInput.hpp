#pragma once

#include "Types.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace krax {

enum class TextEditAction : uint8_t {
    None = 0,
    Changed,
    Submit,
    Cancel,
};

// Reusable zero-heap single-line ASCII editor with consistent Cardputer-Adv
// Esc (Fn+` / G0) vs Backspace (row 0, col 13) handling.
template <size_t MaxLen>
class TextInput {
    static_assert(MaxLen <= 255, "TextInput stores length in uint8_t; MaxLen must be <= 255");
public:
    void clear() {
        cursor_ = len_ = 0;
        buf_[0] = '\0';
    }

    void set(const char* initial) {
        clear();
        if (!initial) return;
        const size_t n = strlen(initial);
        len_ = n < MaxLen ? static_cast<uint8_t>(n) : static_cast<uint8_t>(MaxLen);
        cursor_ = len_;
        memcpy(buf_, initial, len_);
        buf_[len_] = '\0';
    }

    const char* c_str() const { return buf_; }
    uint8_t length() const { return len_; }
    uint8_t cursor() const { return cursor_; }
    bool empty() const { return len_ == 0; }

    TextEditAction handleKey(const KeyEvent& ev, bool allowSpaces = true, bool moveCursor = false) {
        if (!ev.isPressOrRepeat()) return TextEditAction::None;
        if (moveCursor && (ev.isLeft() || ev.isRight() || ev.isUp() || ev.isDown())) {
            const uint8_t old = cursor_;
            if (ev.isUp()) cursor_ = 0;
            if (ev.isDown()) cursor_ = len_;
            if (ev.isLeft() && cursor_) --cursor_;
            if (ev.isRight() && cursor_ < len_) ++cursor_;
            return old == cursor_ ? TextEditAction::None : TextEditAction::Changed;
        }
        if (ev.code == KeyCode::Back) {
            const bool isG0 = (ev.rawByte == 0xFE);
            const bool isEsc = (ev.row == 0 && ev.col == 0);
            if (isG0 || isEsc) {
                return (ev.type == KeyEventType::Press) ? TextEditAction::Cancel : TextEditAction::None;
            }
            return backspace();
        }
        if (ev.code == KeyCode::Enter) {
            return ev.type == KeyEventType::Press ? TextEditAction::Submit : TextEditAction::None;
        }
        if (ev.code == KeyCode::Delete) {
            if (!moveCursor) return backspace();
            if (cursor_ == len_) return TextEditAction::None;
            memmove(buf_ + cursor_, buf_ + cursor_ + 1, len_ - cursor_);
            --len_;
            return TextEditAction::Changed;
        }
        if ((ev.code == KeyCode::Char || ev.code == KeyCode::Space) && len_ < MaxLen) {
            const char c = (ev.code == KeyCode::Space) ? ' ' : ev.ch;
            const char minCh = allowSpaces ? 32 : 33;
            if (c >= minCh && c <= 126) {
                memmove(buf_ + cursor_ + 1, buf_ + cursor_, len_ - cursor_ + 1);
                ++len_;
                buf_[cursor_++] = c;
                return TextEditAction::Changed;
            }
        }
        return TextEditAction::None;
    }

private:
    char buf_[MaxLen + 1]{};
    uint8_t len_ = 0;
    uint8_t cursor_ = 0;

    TextEditAction backspace() {
        if (!cursor_) return TextEditAction::None;
        memmove(buf_ + cursor_ - 1, buf_ + cursor_, len_ - cursor_ + 1);
        --len_;
        --cursor_;
        return TextEditAction::Changed;
    }
};

} // namespace krax
