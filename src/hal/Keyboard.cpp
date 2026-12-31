#include "Keyboard.hpp"
#include "BoardPins.hpp"
#include "core/Logger.hpp"
#include <Arduino.h>

namespace krax {

namespace tca {
constexpr uint8_t kRegCfg        = 0x01;
constexpr uint8_t kRegIntStat    = 0x02;
constexpr uint8_t kRegKeyLckEc   = 0x03;
constexpr uint8_t kRegKeyEventA  = 0x04;
constexpr uint8_t kRegKpGpio1    = 0x1D;
constexpr uint8_t kRegKpGpio2    = 0x1E;
constexpr uint8_t kRegKpGpio3    = 0x1F;
constexpr uint8_t kRegGpioDir1   = 0x23;
constexpr uint8_t kRegGpioDir2   = 0x24;
constexpr uint8_t kRegGpioDir3   = 0x25;
constexpr uint8_t kRegDebounceDis1 = 0x29;
constexpr uint8_t kRegDebounceDis2 = 0x2A;
constexpr uint8_t kRegDebounceDis3 = 0x2B;

constexpr uint8_t kCfgKeIen      = 0x01;
// TI TCA8418 section 8.6.4 requires both OVF_M and OVR_FLOW_IEN.
constexpr uint8_t kCfgOverflow   = (1u << 5) | (1u << 3);
constexpr uint8_t kIntKeyEvent   = 0x01;
constexpr uint8_t kIntOverflow   = 0x08;
} // namespace tca

// Key cell encoding matching physical M5Stack Cardputer-Adv 4x14 QWERTY layout
struct KeyDef {
    char base;
    char shifted;
    uint8_t fnCode; // 0 = none, 0x01 = Esc, 0x02 = Del, 0x03..0x06 = Arrows, 0xF1..0xFC = F1..F12
};

namespace fn_id {
constexpr uint8_t kNone  = 0;
constexpr uint8_t kEsc   = 0x1B;
constexpr uint8_t kDel   = 0x7F;
constexpr uint8_t kUp    = 0x81;
constexpr uint8_t kDown  = 0x82;
constexpr uint8_t kLeft  = 0x83;
constexpr uint8_t kRight = 0x84;
constexpr uint8_t kF1    = 0x91;
} // namespace fn_id

// Special tokens stored in KeyDef::base
constexpr char kKeyBs    = '\b';
constexpr char kKeyTab   = '\t';
constexpr char kKeyEnter = '\n';
constexpr char kKeyFn    = 0x01;
constexpr char kKeyShift = 0x02;
constexpr char kKeyCtrl  = 0x03;
constexpr char kKeyOpt   = 0x04;
constexpr char kKeyAlt   = 0x05;

constexpr KeyDef kKeyMap[Keyboard::kRows][Keyboard::kCols] = {
    // Row 0
    {
        {'`', '~', fn_id::kEsc},
        {'1', '!', fn_id::kF1 + 0},
        {'2', '@', fn_id::kF1 + 1},
        {'3', '#', fn_id::kF1 + 2},
        {'4', '$', fn_id::kF1 + 3},
        {'5', '%', fn_id::kF1 + 4},
        {'6', '^', fn_id::kF1 + 5},
        {'7', '&', fn_id::kF1 + 6},
        {'8', '*', fn_id::kF1 + 7},
        {'9', '(', fn_id::kF1 + 8},
        {'0', ')', fn_id::kF1 + 9},
        {'-', '_', fn_id::kF1 + 10},
        {'=', '+', fn_id::kF1 + 11},
        {kKeyBs, kKeyBs, fn_id::kDel},
    },
    // Row 1
    {
        {kKeyTab, kKeyTab, 0},
        {'q', 'Q', 0}, {'w', 'W', 0}, {'e', 'E', 0}, {'r', 'R', 0},
        {'t', 'T', 0}, {'y', 'Y', 0}, {'u', 'U', 0}, {'i', 'I', 0},
        {'o', 'O', 0}, {'p', 'P', 0}, {'[', '{', 0}, {']', '}', 0},
        {'\\', '|', 0},
    },
    // Row 2
    {
        {kKeyFn, kKeyFn, 0},
        {kKeyShift, kKeyShift, 0},
        {'a', 'A', 0}, {'s', 'S', 0}, {'d', 'D', 0}, {'f', 'F', 0},
        {'g', 'G', 0}, {'h', 'H', 0}, {'j', 'J', 0}, {'k', 'K', 0},
        {'l', 'L', 0},
        {';', ':', fn_id::kUp},
        {'\'', '"', 0},
        {kKeyEnter, kKeyEnter, 0},
    },
    // Row 3
    {
        {kKeyCtrl, kKeyCtrl, 0},
        {kKeyOpt, kKeyOpt, 0},
        {kKeyAlt, kKeyAlt, 0},
        {'z', 'Z', 0}, {'x', 'X', 0}, {'c', 'C', 0}, {'v', 'V', 0},
        {'b', 'B', 0}, {'n', 'N', 0}, {'m', 'M', 0},
        {',', '<', fn_id::kLeft},
        {'.', '>', fn_id::kDown},
        {'/', '?', fn_id::kRight},
        {' ', ' ', 0},
    },
};

static bool isModifierCell(uint8_t row, uint8_t col) {
    const char b = kKeyMap[row][col].base;
    return b >= 0x01 && b <= 0x05;
}

static bool isAlpha(char c) {
    return c >= 'a' && c <= 'z';
}

void IRAM_ATTR Keyboard::isrHandler(void* arg) {
    auto* self = static_cast<Keyboard*>(arg);
    self->irqFlag_ = true;
}

bool Keyboard::configureTca() {
    if (!bus_ || !bus_->probe(I2cAddr::kTca8418)) return false;
    // Unused GPIOs are inputs. Enable debounce and the board's 7 x 8 matrix.
    static constexpr struct { uint8_t reg; uint8_t value; } setup[] = {
        {tca::kRegGpioDir1, 0}, {tca::kRegGpioDir2, 0}, {tca::kRegGpioDir3, 0},
        {tca::kRegKpGpio1, 0x7F}, {tca::kRegKpGpio2, 0xFF}, {tca::kRegKpGpio3, 0},
        {tca::kRegDebounceDis1, 0}, {tca::kRegDebounceDis2, 0}, {tca::kRegDebounceDis3, 0},
    };
    for (const auto& reg : setup) {
        if (bus_->writeReg8(I2cAddr::kTca8418, reg.reg, reg.value) != Error::None) return false;
    }

    // Drain stale FIFO events (at most 16 reads to prevent spin on bus fault)
    for (uint8_t i = 0; i < 16; ++i) {
        const auto ev = bus_->readReg8(I2cAddr::kTca8418, tca::kRegKeyEventA);
        if (!ev.ok()) return false;
        if (!ev.value) break;
    }

    // Clear stale interrupts and enable key events and overflow.
    if (bus_->writeReg8(I2cAddr::kTca8418, tca::kRegIntStat, 0xFF) != Error::None) return false;
    return bus_->writeReg8(I2cAddr::kTca8418, tca::kRegCfg, tca::kCfgKeIen | tca::kCfgOverflow) == Error::None;
}

bool Keyboard::begin(I2cBus& bus) {
    bus_ = &bus;
    retry_.reset();
    queue_ = {};
    irqFlag_ = discardFifo_ = false;
    overflowCount_ = busErrorCount_ = 0;
    memset(held_, 0, sizeof(held_));
    heldCount_ = mods_ = 0;
    repeatActive_ = capsLock_ = false;

    pinMode(BoardPins::kBtnG0, INPUT_PULLUP);
    g0StablePressed_ = (digitalRead(BoardPins::kBtnG0) == LOW);
    g0LastSample_ = g0StablePressed_;
    g0ChangeMs_ = millis();

    pinMode(BoardPins::kKbInt, INPUT_PULLUP);
    attachInterruptArg(digitalPinToInterrupt(BoardPins::kKbInt), isrHandler, this, FALLING);
    ready_ = configureTca();
    if (ready_) irqFlag_ = true;
    if (!ready_) {
        retry_.fail(millis(), true);
        KRAX_LOGW("KB", "Keyboard unavailable, retrying");
    }
    return ready_;
}

void Keyboard::releaseMatrix() {
    repeatActive_ = false;
    // Keep Fn/Shift active while releasing their keys, then release modifiers.
    // Otherwise a lost Fn+Esc release could still trigger a long-press action.
    for (unsigned modifiers = 0; modifiers < 2 && heldCount_; ++modifiers) {
        for (uint8_t row = 0; row < kRows; ++row) {
            for (uint8_t col = 0; col < kCols; ++col) {
                if (held_[row][col] && isModifierCell(row, col) == (modifiers != 0)) {
                    handleMatrixEdge(row, col, false, keypad::releaseCode(row, col), 0);
                }
            }
        }
    }
}

void Keyboard::busFault(uint32_t nowMs) {
    ++busErrorCount_;
    // A read can consume a hardware FIFO entry even if its reply never arrives.
    releaseMatrix();
    discardFifo_ = true;
    irqFlag_ = true;
    retry_.fail(nowMs);
    if (retry_.needsInit()) ready_ = false;
}

void Keyboard::poll(uint32_t nowMs) {
    pollBtnG0(nowMs);
    if (!bus_ || retry_.waiting(nowMs)) return;
    if (!ready_) {
        ready_ = bus_->retryBegin() && configureTca();
        if (!ready_) {
            ++busErrorCount_;
            retry_.fail(nowMs, true);
            return;
        }
        retry_.reset();
        discardFifo_ = false;
        irqFlag_ = true;
        KRAX_LOGI("KB", "Keyboard recovered");
    }

    if (irqFlag_ || digitalRead(BoardPins::kKbInt) == LOW) drainFifo(nowMs);
    if (!queue_.full()) pollRepeat(nowMs);
}

void Keyboard::drainFifo(uint32_t nowMs) {
    irqFlag_ = false;
    const auto status = bus_->readReg8(I2cAddr::kTca8418, tca::kRegIntStat);
    if (!status.ok()) return busFault(nowMs);

    // Stage at most one FIFO. Do not send partial or overwritten chords to the UI.
    uint8_t events[10];
    uint8_t count = 0;
    while (count < sizeof(events)) {
        const auto ev = bus_->readReg8(I2cAddr::kTca8418, tca::kRegKeyEventA);
        if (!ev.ok()) return busFault(nowMs);
        if (!ev.value) break;
        events[count++] = ev.value;
    }

    const uint8_t ack = tca::kIntKeyEvent | (status.value & tca::kIntOverflow);
    if (bus_->writeReg8(I2cAddr::kTca8418, tca::kRegIntStat, ack) != Error::None) {
        return busFault(nowMs);
    }
    const auto verify = bus_->readReg8(I2cAddr::kTca8418, tca::kRegIntStat);
    if (!verify.ok()) return busFault(nowMs);
    // An event may have arrived after the empty FIFO read but before the
    // write-one-to-clear. INT_STAT alone can no longer tell us about it.
    const auto pending = bus_->readReg8(I2cAddr::kTca8418, tca::kRegKeyLckEc);
    if (!pending.ok()) return busFault(nowMs);
    if ((verify.value & tca::kIntKeyEvent) || (pending.value & 0x0F)) irqFlag_ = true;

    retry_.reset();
    if ((status.value | verify.value) & tca::kIntOverflow) {
        ++overflowCount_;
        releaseMatrix();
        // Reinitialization clears any remaining events from the corrupt batch.
        ready_ = false;
        return;
    }
    if (!discardFifo_) {
        for (uint8_t i = 0; i < count; ++i) processFifoByte(events[i], nowMs);
    }
    discardFifo_ = false;
}

void Keyboard::processFifoByte(uint8_t raw, uint32_t nowMs) {
    uint8_t row, col;
    if (!keypad::position(raw, row, col)) return;
    const bool pressed = (raw & 0x80u) != 0;
    handleMatrixEdge(row, col, pressed, raw, nowMs);
}

void Keyboard::handleMatrixEdge(uint8_t row, uint8_t col, bool pressed, uint8_t rawByte, uint32_t nowMs) {
    if (held_[row][col] == pressed) {
        return;
    }
    held_[row][col] = pressed;
    if (pressed) {
        ++heldCount_;
    } else if (heldCount_ > 0) {
        --heldCount_;
    }

    updateModifiers();

    if (isModifierCell(row, col)) {
        const char base = kKeyMap[row][col].base;
        if (pressed && (base == kKeyShift || base == kKeyFn)) {
            if ((mods_ & (KeyMod::Fn | KeyMod::Shift)) == (KeyMod::Fn | KeyMod::Shift)) {
                capsLock_ = !capsLock_;
                updateModifiers();
            }
        }
        KeyEvent ev{};
        ev.code = KeyCode::RawOnly;
        ev.type = pressed ? KeyEventType::Press : KeyEventType::Release;
        ev.mods = mods_;
        ev.row = row;
        ev.col = col;
        ev.rawByte = rawByte;
        queue_.pushOverwrite(ev);
        return;
    }

    if (pressed) {
        emitTranslated(row, col, KeyEventType::Press, rawByte);
        repeatActive_ = true;
        repeatRow_ = row;
        repeatCol_ = col;
        repeatRaw_ = rawByte;
        repeatNextMs_ = nowMs + 420u;
    } else {
        if (repeatActive_ && repeatRow_ == row && repeatCol_ == col) {
            repeatActive_ = false;
        }
        emitTranslated(row, col, KeyEventType::Release, rawByte);
    }
}

void Keyboard::updateModifiers() {
    uint8_t m = 0;
    if (held_[2][0]) m |= KeyMod::Fn;
    if (held_[2][1]) m |= KeyMod::Shift;
    if (held_[3][0]) m |= KeyMod::Ctrl;
    if (held_[3][1]) m |= KeyMod::Opt;
    if (held_[3][2]) m |= KeyMod::Alt;
    if (capsLock_)   m |= KeyMod::Caps;
    mods_ = m;
}

void Keyboard::emitTranslated(uint8_t row, uint8_t col, KeyEventType type, uint8_t rawByte) {
    const KeyDef& def = kKeyMap[row][col];
    KeyEvent ev{};
    ev.type = type;
    ev.mods = mods_;
    ev.row = row;
    ev.col = col;
    ev.rawByte = rawByte;

    const bool fnHeld = (mods_ & KeyMod::Fn) != 0;
    const bool shiftHeld = (mods_ & KeyMod::Shift) != 0;
    const bool caps = (mods_ & KeyMod::Caps) != 0;

    if (fnHeld && def.fnCode != 0) {
        switch (def.fnCode) {
            case fn_id::kEsc:   ev.code = KeyCode::Back;   break;
            case fn_id::kDel:   ev.code = KeyCode::Delete; break;
            case fn_id::kUp:    ev.code = KeyCode::Up;     break;
            case fn_id::kDown:  ev.code = KeyCode::Down;   break;
            case fn_id::kLeft:  ev.code = KeyCode::Left;   break;
            case fn_id::kRight: ev.code = KeyCode::Right;  break;
            default:
                if (def.fnCode >= fn_id::kF1 && def.fnCode < fn_id::kF1 + 12) {
                    ev.code = KeyCode::Function;
                    ev.extra = static_cast<uint8_t>(def.fnCode - fn_id::kF1 + 1u);
                } else {
                    ev.code = KeyCode::RawOnly;
                }
                break;
        }
        queue_.pushOverwrite(ev);
        return;
    }

    switch (def.base) {
        case kKeyBs:
            ev.code = KeyCode::Back; // Allows smooth Back in menus; rawByte distinguishes BS vs Esc
            break;
        case kKeyTab:
            ev.code = KeyCode::Tab;
            break;
        case kKeyEnter:
            ev.code = KeyCode::Enter;
            break;
        case ' ':
            ev.code = KeyCode::Space;
            ev.ch = ' ';
            break;
        default: {
            const bool upper = isAlpha(def.base) ? (shiftHeld ^ caps) : shiftHeld;
            ev.code = KeyCode::Char;
            ev.ch = upper ? def.shifted : def.base;
            break;
        }
    }
    queue_.pushOverwrite(ev);
}

void Keyboard::pollRepeat(uint32_t nowMs) {
    if (!repeatActive_) return;
    if (!held_[repeatRow_][repeatCol_]) {
        repeatActive_ = false;
        return;
    }
    if (static_cast<int32_t>(nowMs - repeatNextMs_) >= 0) {
        repeatNextMs_ = nowMs + 75u;
        emitTranslated(repeatRow_, repeatCol_, KeyEventType::Repeat, repeatRaw_);
    }
}

void Keyboard::pollBtnG0(uint32_t nowMs) {
    const bool sample = (digitalRead(BoardPins::kBtnG0) == LOW);
    if (sample != g0LastSample_) {
        g0LastSample_ = sample;
        g0ChangeMs_ = nowMs;
    }
    if (sample != g0StablePressed_ && (nowMs - g0ChangeMs_) >= 25u) {
        g0StablePressed_ = sample;
        KeyEvent ev{};
        ev.code = KeyCode::Back;
        ev.type = sample ? KeyEventType::Press : KeyEventType::Release;
        ev.mods = mods_;
        ev.row = 0xFF;
        ev.col = 0xFF;
        ev.rawByte = 0xFE;
        queue_.pushOverwrite(ev);
    }
}

bool Keyboard::nextEvent(KeyEvent& out) {
    return queue_.pop(out);
}

} // namespace krax
