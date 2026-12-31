#include "KraxVm.hpp"
#include "KbcValidator.hpp"
#include "AddonPaths.hpp"
#include "core/Utf8.hpp"
#include "core/Logger.hpp"
#include "core/MemoryStats.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace krax::vm {

namespace {

inline uint16_t readU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline int16_t readI16(const uint8_t* p) {
    return static_cast<int16_t>(readU16(p));
}

inline uint32_t readU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline int32_t readI32(const uint8_t* p) {
    return static_cast<int32_t>(readU32(p));
}

inline float readF32(const uint8_t* p) {
    const uint32_t u = readU32(p);
    float f = 0.0f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

inline uint32_t fnvMix(uint32_t h, const void* data, size_t len) {
    const auto* b = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= b[i];
        h *= 16777619u;
    }
    return h;
}

} // namespace

// =============================================================================
// DisplayList
// =============================================================================

void DisplayList::clear() {
    count = 0;
    textUsed = 0;
    qrMask = 0;
    overflow = false;
}

uint16_t DisplayList::internText(const char* s) {
    if (!s) s = "";
    const size_t avail = kTextPoolBytes - textUsed;
    const size_t len = strlen(s);
    if (len >= avail) {
        overflow = true;
        return 0xFFFFu;
    }
    const uint16_t off = textUsed;
    memcpy(textPool + off, s, len);
    textPool[off + len] = '\0';
    textUsed = static_cast<uint16_t>(off + len + 1u);
    return off;
}

bool DisplayList::push(const DrawCmd& cmd) {
    if (count >= kMaxCmds) {
        overflow = true;
        return false;
    }
    cmds[count++] = cmd;
    return true;
}

uint32_t DisplayList::digest() const {
    uint32_t h = 2166136261u;
    h = fnvMix(h, &count, sizeof(count));
    if (count > 0) h = fnvMix(h, cmds, count * sizeof(DrawCmd));
    if (textUsed > 0) h = fnvMix(h, textPool, textUsed);
    for (size_t i = 0; i < kKbcMaxDrawQrCodes; ++i) {
        if (qrMask & (1u << i)) h = fnvMix(h, qr[i].modules, sizeof(qr[i].modules));
    }
    return h;
}

// =============================================================================
// KraxVm Lifecycle & Validation
// =============================================================================

KraxVm::~KraxVm() {
    unload();
}

void KraxVm::unload() {
    // Cleanup must run to completion even if the last hook was paused.
    debug = {};
    if (mountedHost_) unmount(*mountedHost_);
    store_.reset();
    bin_.reset();
    clearVmLoad();
    strOffsets_ = nullptr;
    funcs_ = nullptr;
    strPool_ = nullptr;
    code_ = nullptr;
    header_ = {};
    lastActionKind_ = 0;
    lastActionCh_ = 0;
    lastActionRepeat_ = false;
    halted_ = false;
    stopRequested_ = false;
    keepAwake_ = false;
    dirty_ = false;
    footer_.count = 0;
    dl_.clear();
    for (auto& qr : dl_.qr) qr = {};
}

bool KraxVm::matchesImage(const uint8_t* bytes, size_t size) const {
    // The verified code segment always ends at the end of the KBC file.
    if (!bytes || !bin_ || !code_) return false;
    const auto loadedSize = static_cast<size_t>(code_ - bin_.get()) + header_.codeBytes;
    return loadedSize == size && memcmp(bin_.get(), bytes, size) == 0;
}

bool KraxVm::load(const uint8_t* bytes, size_t size, const char* slug) {
    if (isMounted()) return false;
    unload();
    if (!bytes || size < sizeof(KbcHeader) || size > kKbcMaxFileSize) {
        setError("Bad size");
        return false;
    }
    std::unique_ptr<uint8_t[]> copy(new (std::nothrow) uint8_t[size]);
    if (!copy) {
        setError("Out of memory");
        return false;
    }
    memcpy(copy.get(), bytes, size);
    return install(std::move(copy), size, slug);
}

bool KraxVm::install(std::unique_ptr<uint8_t[]> bytes, size_t size, const char* slug) {
    error_[0] = '\0';
    KbcLayout layout;
    if (const char* reason = validateKbc(bytes.get(), size, layout)) {
        setError(reason);
        return false;
    }
    if (!validSlug(slug)) {
        setError("Bad app name");
        return false;
    }
    bin_ = std::move(bytes);
    if (slug != slug_) strcpy(slug_, slug);
    memcpy(&header_, bin_.get(), sizeof(header_));
    strOffsets_ = reinterpret_cast<const uint16_t*>(bin_.get() + sizeof(header_));
    funcs_ = reinterpret_cast<const KbcFuncDesc*>(bin_.get() + layout.functions);
    strPool_ = bin_.get() + layout.strings;
    code_ = bin_.get() + layout.code;

    for (auto& g : globals_) g = Value::nil();
    for (auto& s : stack_) s = Value::nil();
    for (auto& l : locals_) l = Value::nil();
    for (auto& off : dynStrOffsets_) off = 0xFFFFu;
    for (auto& a : arrays_) {
        a.len = 0;
        a.used = false;
    }
    dynStrUsed_ = 0;
    sp_ = 0;
    localTop_ = 0;
    frameDepth_ = 0;
    halted_ = false;
    stopRequested_ = false;
    keepAwake_ = false;
    dirty_ = false;
    footer_.count = 0;
    lastGasUsed_ = 0;
    peakGas_ = 0;
    lastFrameUs_ = 0;
    vmLoadPct_ = 0;
    clearVmLoad();
    dl_.clear();
    lastDlDigest_ = dl_.digest();
    return true;
}

const char* KraxVm::title() const {
    if (header_.strCount > 0 && strOffsets_ && strPool_) {
        const char* s = reinterpret_cast<const char*>(strPool_ + strOffsets_[0]);
        if (s && s[0]) return s;
    }
    return slug_[0] ? slug_ : "Add-on";
}

const char* KraxVm::description() const {
    if (header_.strCount > 1 && strOffsets_ && strPool_) {
        const char* s = reinterpret_cast<const char*>(strPool_ + strOffsets_[1]);
        if (s && s[0]) return s;
    }
    return "";
}

bool KraxVm::consumeDirty() {
    const bool d = dirty_;
    dirty_ = false;
    return d;
}

const ui::KeyHint* KraxVm::customFooterHints(size_t& outCount) const {
    outCount = footer_.count;
    return footer_.count ? footerHints_ : nullptr;
}

// =============================================================================
// Value / Dynamic String / Array Pools
// =============================================================================

void KraxVm::setError(const char* msg) {
    snprintf(error_, sizeof(error_), "%s", msg ? msg : "VM error");
    halted_ = true;
    KRAX_LOGW("VM", "%s: %s", slug_, error_);
}

const char* KraxVm::resolveStr(const Value& v) const {
    if (v.type != Value::StrRef) return "";
    if (v.u < 0x8000u) {
        if (v.u < header_.strCount && strOffsets_ && strPool_) {
            return reinterpret_cast<const char*>(strPool_ + strOffsets_[v.u]);
        }
        return "";
    }
    const uint32_t slot = v.u - 0x8000u;
    if (slot < kMaxDynStrs && dynStrOffsets_[slot] != 0xFFFFu) {
        return dynStrPool_ + dynStrOffsets_[slot];
    }
    return "";
}

void KraxVm::markLive(bool* liveStrs, bool* liveArrs) const {
    uint8_t queue[kMaxArrays]{};
    uint8_t qHead = 0;
    uint8_t qTail = 0;

    auto mark = [&](const Value& v) {
        if (v.type == Value::StrRef && v.u >= 0x8000u) {
            const uint32_t slot = v.u - 0x8000u;
            if (slot < kMaxDynStrs) liveStrs[slot] = true;
        } else if (v.type == Value::ArrRef && v.u < kMaxArrays) {
            if (!liveArrs[v.u]) {
                liveArrs[v.u] = true;
                if (qTail < kMaxArrays) queue[qTail++] = static_cast<uint8_t>(v.u);
            }
        }
    };

    for (uint16_t i = 0; i < header_.globalCount; ++i) mark(globals_[i]);
    for (uint16_t i = 0; i < sp_; ++i) mark(stack_[i]);
    for (uint16_t i = 0; i < localTop_; ++i) mark(locals_[i]);

    while (qHead < qTail) {
        const auto& arr = arrays_[queue[qHead++]];
        for (uint8_t i = 0; i < arr.len; ++i) {
            mark(arr.items[i]);
        }
    }
}

void KraxVm::compactDynStrings(uint8_t pinned) {
    bool liveStrs[kMaxDynStrs]{};
    bool liveArrs[kMaxArrays]{};
    markLive(liveStrs, liveArrs);

    if (pinned < kMaxDynStrs) liveStrs[pinned] = true;
    uint8_t order[kMaxDynStrs]{};
    uint8_t count = 0;
    for (uint8_t s = 0; s < kMaxDynStrs; ++s) {
        if (!liveStrs[s] || dynStrOffsets_[s] == 0xFFFFu) {
            dynStrOffsets_[s] = 0xFFFFu;
        } else {
            order[count++] = s;
        }
    }
    // Sort active slots by current offset so in-place memmove never overlaps forward.
    for (uint8_t i = 1; i < count; ++i) {
        const uint8_t key = order[i];
        int j = static_cast<int>(i) - 1;
        while (j >= 0 && dynStrOffsets_[order[j]] > dynStrOffsets_[key]) {
            order[j + 1] = order[j];
            --j;
        }
        order[j + 1] = key;
    }

    uint16_t writePos = 0;
    for (uint8_t i = 0; i < count; ++i) {
        const uint8_t s = order[i];
        const uint16_t oldOff = dynStrOffsets_[s];
        const size_t len = strnlen(dynStrPool_ + oldOff, kDynStrPoolLen - oldOff);
        const size_t bytes = len + 1u;
        if (writePos != oldOff) {
            memmove(dynStrPool_ + writePos, dynStrPool_ + oldOff, bytes);
            dynStrOffsets_[s] = writePos;
        }
        writePos = static_cast<uint16_t>(writePos + bytes);
    }
    dynStrUsed_ = writePos;
}

void KraxVm::gcArrays() {
    bool liveStrs[kMaxDynStrs]{};
    bool liveArrs[kMaxArrays]{};
    markLive(liveStrs, liveArrs);

    for (uint8_t i = 0; i < kMaxArrays; ++i) {
        if (!liveArrs[i]) {
            arrays_[i].used = false;
            arrays_[i].len = 0;
        }
    }
}

Value KraxVm::allocDynStr(const char* s, size_t len) {
    if (!s) { s = ""; len = 0; }
    if (len > kDynStrPoolLen / 2u) len = utf8::prefix(s, kDynStrPoolLen / 2u);

    auto findFreeSlot = [&]() -> int {
        for (uint8_t i = 0; i < kMaxDynStrs; ++i) {
            if (dynStrOffsets_[i] == 0xFFFFu) return i;
        }
        return -1;
    };

    int slot = findFreeSlot();
    if (slot < 0 || static_cast<size_t>(dynStrUsed_) + len + 1u > kDynStrPoolLen) {
        // str.sub may be copying a slice of the pool that is about to move.
        // Pin the owning slot and rebase the source after compaction.
        uint8_t pinned = 0xff;
        size_t delta = 0;
        const uintptr_t start = reinterpret_cast<uintptr_t>(s) - reinterpret_cast<uintptr_t>(dynStrPool_);
        if (start < dynStrUsed_) {
            for (uint8_t i = 0; i < kMaxDynStrs; ++i) {
                if (dynStrOffsets_[i] <= start && (pinned == 0xff || dynStrOffsets_[i] > dynStrOffsets_[pinned])) {
                    pinned = i;
                }
            }
            if (pinned != 0xff) delta = start - dynStrOffsets_[pinned];
        }
        compactDynStrings(pinned);
        if (pinned != 0xff) s = dynStrPool_ + dynStrOffsets_[pinned] + delta;
        slot = findFreeSlot();
    }
    if (slot < 0 || static_cast<size_t>(dynStrUsed_) + len + 1u > kDynStrPoolLen) {
        setError("Str pool full");
        return Value::strRef(0xFFFFu);
    }

    const uint16_t off = dynStrUsed_;
    if (len > 0) memcpy(dynStrPool_ + off, s, len);
    dynStrPool_[off + len] = '\0';
    dynStrUsed_ = static_cast<uint16_t>(off + len + 1u);
    dynStrOffsets_[slot] = off;
    return Value::strRef(0x8000u | static_cast<uint32_t>(slot));
}

Value KraxVm::allocDynStr(const char* s) {
    if (!s) s = "";
    return allocDynStr(s, strlen(s));
}

KraxVm::VmArray* KraxVm::getArray(const Value& v) {
    if (v.type != Value::ArrRef || v.u >= kMaxArrays || !arrays_[v.u].used) return nullptr;
    return &arrays_[v.u];
}

const KraxVm::VmArray* KraxVm::getArray(const Value& v) const {
    if (v.type != Value::ArrRef || v.u >= kMaxArrays || !arrays_[v.u].used) return nullptr;
    return &arrays_[v.u];
}

Value KraxVm::allocArray(uint8_t initialLen) {
    auto findFree = [&]() -> int {
        for (uint8_t i = 0; i < kMaxArrays; ++i) {
            if (!arrays_[i].used) return i;
        }
        return -1;
    };
    int idx = findFree();
    if (idx < 0) {
        gcArrays();
        idx = findFree();
    }
    if (idx < 0) {
        setError("Array pool full");
        return Value::nil();
    }
    if (initialLen > kMaxArrayLen) initialLen = kMaxArrayLen;
    arrays_[idx].used = true;
    arrays_[idx].len = initialLen;
    for (uint8_t i = 0; i < initialLen; ++i) arrays_[idx].items[i] = Value::nil();
    return Value::arrRef(static_cast<uint32_t>(idx));
}

int32_t KraxVm::asInt(const Value& v) {
    switch (v.type) {
        case Value::Int:   return v.i;
        case Value::Float:
            if (std::isnan(v.f)) return 0;
            if (v.f >= 2147483648.0f) return INT32_MAX;
            if (v.f <= -2147483648.0f) return INT32_MIN;
            return static_cast<int32_t>(v.f);
        case Value::Bool:  return v.i ? 1 : 0;
        default:           return 0;
    }
}

float KraxVm::asFloat(const Value& v) {
    switch (v.type) {
        case Value::Float: return v.f;
        case Value::Int:   return static_cast<float>(v.i);
        case Value::Bool:  return v.i ? 1.0f : 0.0f;
        default:           return 0.0f;
    }
}

bool KraxVm::isTruthy(const Value& v) {
    switch (v.type) {
        case Value::Nil:   return false;
        case Value::Bool:  return v.i != 0;
        case Value::Int:   return v.i != 0;
        case Value::Float: return v.f != 0.0f && !std::isnan(v.f);
        default:           return true;
    }
}

void KraxVm::valueToStr(const Value& v, char* out, size_t maxLen) const {
    if (!out || maxLen == 0) return;
    switch (v.type) {
        case Value::Nil:
            snprintf(out, maxLen, "nil");
            break;
        case Value::Bool:
            snprintf(out, maxLen, "%s", v.i ? "true" : "false");
            break;
        case Value::Int:
            snprintf(out, maxLen, "%ld", static_cast<long>(v.i));
            break;
        case Value::Float:
            if (std::isnan(v.f)) snprintf(out, maxLen, "nan");
            else if (std::isinf(v.f)) snprintf(out, maxLen, "%s", v.f < 0 ? "-inf" : "inf");
            else if (fabsf(v.f) < 2147483520.0f && fabsf(v.f - roundf(v.f)) < 1e-5f) {
                snprintf(out, maxLen, "%ld", static_cast<long>(lroundf(v.f)));
            } else {
                snprintf(out, maxLen, "%.4g", static_cast<double>(v.f));
            }
            break;
        case Value::StrRef:
            utf8::copy(out, maxLen, resolveStr(v));
            break;
        case Value::ArrRef:
            snprintf(out, maxLen, "[arr:%lu]", static_cast<unsigned long>(v.u));
            break;
    }
}

// =============================================================================
// Bytecode Execution Engine
// =============================================================================

bool KraxVm::push(const Value& v) {
    if (sp_ >= kMaxStack) {
        setError("Stack overflow");
        return false;
    }
    stack_[sp_++] = v;
    return true;
}

bool KraxVm::pop(Value& out) {
    if (sp_ == 0 || (frameDepth_ > 0 && sp_ <= frames_[frameDepth_ - 1].baseStack)) {
        setError("Stack underflow");
        return false;
    }
    out = stack_[--sp_];
    return true;
}

Value KraxVm::binaryArith(KbcOp op, const Value& a, const Value& b) {
    if (op == KbcOp::Div) {
        const float fb = asFloat(b);
        return Value::floating(fb == 0.0f ? 0.0f : (asFloat(a) / fb));
    }
    if (a.type == Value::Float || b.type == Value::Float) {
        const float fa = asFloat(a);
        const float fb = asFloat(b);
        switch (op) {
            case KbcOp::Add: return Value::floating(fa + fb);
            case KbcOp::Sub: return Value::floating(fa - fb);
            case KbcOp::Mul: return Value::floating(fa * fb);
            case KbcOp::Mod: return Value::floating(fb == 0.0f ? 0.0f : fmodf(fa, fb));
            default:         return Value::nil();
        }
    }
    const int32_t ia = asInt(a), ib = asInt(b);
    const auto ua = static_cast<uint32_t>(ia);
    const auto ub = static_cast<uint32_t>(ib);
    // Word arithmetic wraps. INT_MIN % -1 must not enter the signed
    // divide instruction, whose corresponding quotient cannot fit.
    switch (op) {
        case KbcOp::Add: return Value::integer(static_cast<int32_t>(ua + ub));
        case KbcOp::Sub: return Value::integer(static_cast<int32_t>(ua - ub));
        case KbcOp::Mul: return Value::integer(static_cast<int32_t>(ua * ub));
        case KbcOp::Mod: return Value::integer(ib == 0 || ib == -1 ? 0 : ia % ib);
        default:         return Value::nil();
    }
}

namespace {
template<class T>
Value compare(KbcOp op, T a, T b) {
    switch (op) {
        case KbcOp::Eq:  return Value::boolean(a == b);
        case KbcOp::Neq: return Value::boolean(a != b);
        case KbcOp::Lt:  return Value::boolean(a < b);
        case KbcOp::Le:  return Value::boolean(a <= b);
        case KbcOp::Gt:  return Value::boolean(a > b);
        case KbcOp::Ge:  return Value::boolean(a >= b);
        default:         return Value::boolean(false);
    }
}
} // namespace

Value KraxVm::binaryCmp(KbcOp op, const Value& a, const Value& b) const {
    // Keep integer loop tests on the CPU's native path. Mixed comparisons
    // preserve all 32 integer bits, including values above 2^24.
    if (a.type == Value::Int && b.type == Value::Int) return compare(op, a.i, b.i);
    if (a.type == Value::Float && b.type == Value::Float) return compare(op, a.f, b.f);
    if (a.type == Value::StrRef && b.type == Value::StrRef) {
        return compare(op, strcmp(resolveStr(a), resolveStr(b)), 0);
    }
    const auto isNum = [](const Value& v) { return v.type == Value::Int || v.type == Value::Float; };
    if ((op == KbcOp::Eq || op == KbcOp::Neq) && !(isNum(a) && isNum(b))) {
        const bool same = a.type == b.type && (a.type == Value::Nil ||
            (a.type == Value::Bool && a.i == b.i) || (a.type == Value::ArrRef && a.u == b.u));
        return Value::boolean(op == KbcOp::Eq ? same : !same);
    }
    const double left = a.type == Value::Int ? static_cast<double>(a.i) : static_cast<double>(asFloat(a));
    const double right = b.type == Value::Int ? static_cast<double>(b.i) : static_cast<double>(asFloat(b));
    return compare(op, left, right);
}

Value KraxVm::binaryBit(KbcOp op, const Value& a, const Value& b) const {
    const int32_t ia = asInt(a);
    const int32_t ib = asInt(b);
    const uint32_t sh = static_cast<uint32_t>(ib) & 31u;
    switch (op) {
        case KbcOp::Band: return Value::integer(ia & ib);
        case KbcOp::Bor:  return Value::integer(ia | ib);
        case KbcOp::Bxor: return Value::integer(ia ^ ib);
        case KbcOp::Shl:  return Value::integer(static_cast<int32_t>(static_cast<uint32_t>(ia) << sh));
        case KbcOp::Shr:  return Value::integer(static_cast<int32_t>(static_cast<uint32_t>(ia) >> sh));
        default:          return Value::integer(0);
    }
}

bool KraxVm::invokeHook(ui::UiHost& host, Hook role, uint16_t funcIdx, const Value* args, uint8_t argc) {
    if (!bin_ || hasError() || stopRequested_ || funcIdx == kKbcInvalidFunc) return false;
    if (funcIdx >= header_.funcCount) {
        setError("Bad hook");
        return false;
    }

    activeHook_ = role;
    const KbcFuncDesc& entryFn = funcs_[funcIdx];
    const uint8_t slotCount = entryFn.localCount >= entryFn.argCount ? entryFn.localCount : entryFn.argCount;
    static_assert(kMaxLocals >= 256u, "kMaxLocals must fit uint8_t slotCount");

    sp_ = 0;
    localTop_ = 0;
    frameDepth_ = 1;
    frames_[0] = {funcIdx, 0, 0, 0, slotCount};
    for (uint8_t i = 0; i < slotCount; ++i) {
        locals_[i] = (i < argc && i < entryFn.argCount && args) ? args[i] : Value::nil();
    }
    localTop_ = slotCount;

    return execute(host, entryFn.entryPc, 0, false);
}

bool KraxVm::readDebugSlot(bool local, uint16_t slot, char* out, size_t size) const {
    if (!debug.paused || !frameDepth_) return false;
    const auto& f = frames_[frameDepth_ - 1];
    if (slot >= (local ? f.localCount : header_.globalCount)) return false;
    valueToStr(local ? locals_[f.localBase + slot] : globals_[slot], out, size);
    return true;
}

void KraxVm::continueDebug(ui::UiHost& host) {
    if (!debug.resume || !frameDepth_) return;
    debug.pauseTime += host.nowMs() - debug.pauseStart;
    debug.resume = debug.paused = false;
    // An explicit KASM .entry can share an index with any hook. Resume
    // by the phase that was suspended, never by the function number.
    const Hook role = activeHook_;
    execute(host, debug.pc, debug.gas, true);
    if (debug.paused) return;
    if (role == Hook::Init) finishMount(host);
    else completeFrame(host, role != Hook::Draw);
}

bool KraxVm::execute(ui::UiHost& host, uint16_t pc, uint32_t gas, bool resumed) {
    halted_ = false;
    const auto nowUs = [] { return static_cast<uint32_t>(esp_timer_get_time()); };
    const uint32_t startUs = nowUs() - (resumed ? debug.activeUs : 0u);
    const auto elapsedUs = [&] { return nowUs() - startUs; };

    while (!halted_ && !stopRequested_ && !hasError() && frameDepth_ > 0) {
        debug.pc = pc;
        const bool stepStop = debug.step && (pc < debug.from || pc >= debug.until);
        if (debug.session && !resumed && (stepStop || debug.breakpoint == pc)) {
            debug.pauseStart = host.nowMs();
            debug.paused = true;
            debug.step = false;
            debug.gas = gas;
            debug.activeUs = elapsedUs();
            return true;
        }
        resumed = false;
        if (gas >= kGasLimit) {
            setError("Gas limit");
            break;
        }
        // Avoid a timer call per opcode. Slow syscalls are checked separately.
        if (gas && (gas & 127u) == 0 && elapsedUs() >= kHookBudgetUs) {
            setError("Hook time limit");
            break;
        }
        ++gas;

        CallFrame& frame = frames_[frameDepth_ - 1];
        const KbcFuncDesc& fn = funcs_[frame.funcIdx];
        const uint32_t fnStart = fn.entryPc;
        const uint32_t fnEnd   = fnStart + fn.codeLen;

        if (pc >= fnEnd) {
            // Implicit RET at end of function
            Value ret = (sp_ > frame.baseStack) ? stack_[sp_ - 1] : Value::nil();
            sp_ = frame.baseStack;
            localTop_ = frame.localBase;
            const uint16_t retPc = frame.returnPc;
            --frameDepth_;
            if (frameDepth_ == 0) break;
            if (!push(ret)) break;
            pc = retPc;
            continue;
        }

        const auto op = static_cast<KbcOp>(code_[pc++]);
        auto needBytes = [&](uint32_t n) -> bool {
            if (static_cast<uint32_t>(pc) + n > fnEnd) {
                setError("Truncated op");
                return false;
            }
            return true;
        };

        switch (op) {
            case KbcOp::Nop:
                break;
            case KbcOp::Halt:
                halted_ = true;
                frameDepth_ = 0;
                break;
            case KbcOp::Pop: {
                Value dummy;
                if (!pop(dummy)) break;
                break;
            }
            case KbcOp::Dup: {
                if (sp_ <= frame.baseStack) {
                    setError("Stack underflow");
                    break;
                }
                push(stack_[sp_ - 1]);
                break;
            }
            case KbcOp::PushNil:
                push(Value::nil());
                break;
            case KbcOp::PushTrue:
                push(Value::boolean(true));
                break;
            case KbcOp::PushFalse:
                push(Value::boolean(false));
                break;
            case KbcOp::PushI8:
                if (!needBytes(1)) break;
                push(Value::integer(static_cast<int8_t>(code_[pc++])));
                break;
            case KbcOp::PushI32:
                if (!needBytes(4)) break;
                push(Value::integer(readI32(code_ + pc)));
                pc += 4;
                break;
            case KbcOp::PushF32:
                if (!needBytes(4)) break;
                push(Value::floating(readF32(code_ + pc)));
                pc += 4;
                break;
            case KbcOp::PushStr: {
                if (!needBytes(2)) break;
                const uint16_t idx = readU16(code_ + pc);
                pc += 2;
                if (idx >= header_.strCount) {
                    setError("Bad str idx");
                    break;
                }
                push(Value::strRef(idx));
                break;
            }
            case KbcOp::LoadL: {
                if (!needBytes(1)) break;
                const uint8_t slot = code_[pc++];
                if (slot >= frame.localCount) {
                    setError("Bad local");
                    break;
                }
                push(locals_[frame.localBase + slot]);
                break;
            }
            case KbcOp::StoreL: {
                if (!needBytes(1)) break;
                const uint8_t slot = code_[pc++];
                if (slot >= frame.localCount) {
                    setError("Bad local");
                    break;
                }
                Value v;
                if (!pop(v)) break;
                locals_[frame.localBase + slot] = v;
                break;
            }
            case KbcOp::LoadG: {
                if (!needBytes(2)) break;
                const uint16_t idx = readU16(code_ + pc);
                pc += 2;
                if (idx >= header_.globalCount) {
                    setError("Bad global");
                    break;
                }
                push(globals_[idx]);
                break;
            }
            case KbcOp::StoreG: {
                if (!needBytes(2)) break;
                const uint16_t idx = readU16(code_ + pc);
                pc += 2;
                if (idx >= header_.globalCount) {
                    setError("Bad global");
                    break;
                }
                Value v;
                if (!pop(v)) break;
                globals_[idx] = v;
                break;
            }
            case KbcOp::NewArr: {
                if (!needBytes(1)) break;
                const uint8_t cnt = code_[pc++];
                if (cnt > kMaxArrayLen) {
                    setError("Array limit");
                    break;
                }
                if (sp_ < frame.baseStack + cnt) {
                    setError("Stack underflow");
                    break;
                }
                Value arrVal = allocArray(cnt);
                if (hasError()) break;
                VmArray* arr = getArray(arrVal);
                if (!arr) {
                    setError("Array alloc");
                    break;
                }
                for (int i = static_cast<int>(cnt) - 1; i >= 0; --i) {
                    pop(arr->items[i]);
                }
                push(arrVal);
                break;
            }
            case KbcOp::GetIdx: {
                Value idxVal, objVal;
                if (!pop(idxVal) || !pop(objVal)) break;
                const int32_t idx = asInt(idxVal);
                if (objVal.type == Value::ArrRef) {
                    const VmArray* arr = getArray(objVal);
                    if (arr && idx >= 0 && static_cast<uint32_t>(idx) < arr->len) {
                        push(arr->items[idx]);
                    } else {
                        push(Value::nil());
                    }
                } else if (objVal.type == Value::StrRef) {
                    const char* s = resolveStr(objVal);
                    const size_t pos = idx >= 0 ? utf8::offset(s, idx) : 0;
                    if (idx >= 0 && s[pos]) {
                        push(allocDynStr(s + pos, utf8::width(s + pos)));
                    } else {
                        push(Value::nil());
                    }
                } else {
                    push(Value::nil());
                }
                break;
            }
            case KbcOp::SetIdx: {
                Value val, idxVal, objVal;
                if (!pop(val) || !pop(idxVal) || !pop(objVal)) break;
                const int32_t idx = asInt(idxVal);
                VmArray* arr = getArray(objVal);
                if (arr && idx >= 0 && static_cast<size_t>(idx) < kMaxArrayLen) {
                    while (arr->len <= static_cast<uint8_t>(idx)) {
                        arr->items[arr->len++] = Value::nil();
                    }
                    arr->items[idx] = val;
                }
                break;
            }
            case KbcOp::Add:
            case KbcOp::Sub:
            case KbcOp::Mul:
            case KbcOp::Div:
            case KbcOp::Mod: {
                if (sp_ < frame.baseStack + 2u) { setError("Stack underflow"); break; }
                --sp_;
                stack_[sp_ - 1] = binaryArith(op, stack_[sp_ - 1], stack_[sp_]);
                break;
            }
            case KbcOp::Neg: {
                Value a;
                if (!pop(a)) break;
                if (a.type == Value::Float) push(Value::floating(-a.f));
                else push(Value::integer(static_cast<int32_t>(0u - static_cast<uint32_t>(asInt(a)))));
                break;
            }
            case KbcOp::Eq:
            case KbcOp::Neq:
            case KbcOp::Lt:
            case KbcOp::Le:
            case KbcOp::Gt:
            case KbcOp::Ge: {
                if (sp_ < frame.baseStack + 2u) { setError("Stack underflow"); break; }
                --sp_;
                stack_[sp_ - 1] = binaryCmp(op, stack_[sp_ - 1], stack_[sp_]);
                break;
            }
            case KbcOp::Not: {
                Value a;
                if (!pop(a)) break;
                push(Value::boolean(!isTruthy(a)));
                break;
            }
            case KbcOp::Concat: {
                Value b, a;
                if (!pop(b) || !pop(a)) break;
                char joined[192]{};
                valueToStr(a, joined, sizeof(joined));
                const size_t used = strlen(joined);
                valueToStr(b, joined + used, sizeof(joined) - used);
                push(allocDynStr(joined));
                break;
            }
            case KbcOp::Band:
            case KbcOp::Bor:
            case KbcOp::Bxor:
            case KbcOp::Shl:
            case KbcOp::Shr: {
                if (sp_ < frame.baseStack + 2u) { setError("Stack underflow"); break; }
                --sp_;
                stack_[sp_ - 1] = binaryBit(op, stack_[sp_ - 1], stack_[sp_]);
                break;
            }
            case KbcOp::Bnot: {
                Value a;
                if (!pop(a)) break;
                push(Value::integer(~asInt(a)));
                break;
            }
            case KbcOp::Jmp:
            case KbcOp::Jz:
            case KbcOp::Jnz: {
                if (!needBytes(2)) break;
                const int16_t rel = readI16(code_ + pc);
                pc += 2;
                bool take = true;
                if (op != KbcOp::Jmp) {
                    Value cond;
                    if (!pop(cond)) break;
                    const bool tr = isTruthy(cond);
                    take = (op == KbcOp::Jnz) ? tr : !tr;
                }
                if (take) {
                    const int32_t target = static_cast<int32_t>(pc) + static_cast<int32_t>(rel);
                    if (target < static_cast<int32_t>(fnStart) || target > static_cast<int32_t>(fnEnd)) {
                        setError("Bad jump");
                        break;
                    }
                    pc = static_cast<uint16_t>(target);
                }
                break;
            }
            case KbcOp::Call: {
                if (!needBytes(3)) break;
                const uint16_t calleeIdx = readU16(code_ + pc);
                const uint8_t callArgc = code_[pc + 2];
                pc += 3;
                if (calleeIdx >= header_.funcCount) {
                    setError("Bad call");
                    break;
                }
                if (frameDepth_ >= kMaxFrames) {
                    setError("Call overflow");
                    break;
                }
                if (sp_ < frame.baseStack + callArgc) {
                    setError("Stack underflow");
                    break;
                }
                const KbcFuncDesc& callee = funcs_[calleeIdx];
                const uint8_t calleeSlots = callee.localCount >= callee.argCount
                    ? callee.localCount : callee.argCount;
                if (localTop_ + calleeSlots > kMaxLocals) {
                    setError("Local overflow");
                    break;
                }
                const uint16_t argStart = static_cast<uint16_t>(sp_ - callArgc);
                const uint16_t newLocalBase = localTop_;
                for (uint8_t i = 0; i < calleeSlots; ++i) {
                    locals_[newLocalBase + i] =
                        (i < callArgc && i < callee.argCount) ? stack_[argStart + i] : Value::nil();
                }
                sp_ = argStart;
                localTop_ = static_cast<uint16_t>(newLocalBase + calleeSlots);
                frames_[frameDepth_++] = {calleeIdx, pc, sp_, newLocalBase, calleeSlots};
                pc = callee.entryPc;
                break;
            }
            case KbcOp::Ret: {
                Value ret = (sp_ > frame.baseStack) ? stack_[sp_ - 1] : Value::nil();
                sp_ = frame.baseStack;
                localTop_ = frame.localBase;
                const uint16_t retPc = frame.returnPc;
                --frameDepth_;
                if (frameDepth_ == 0) {
                    halted_ = true;
                    break;
                }
                push(ret);
                pc = retPc;
                break;
            }
            case KbcOp::Sys: {
                if (!needBytes(3)) break;
                const uint16_t sysId = readU16(code_ + pc);
                const uint8_t sysArgc = code_[pc + 2];
                pc += 3;
                if (sp_ < frame.baseStack + sysArgc) {
                    setError("Stack underflow");
                    break;
                }
                // Arguments stay rooted and in place until the bridge returns.
                const uint16_t argStart = static_cast<uint16_t>(sp_ - sysArgc);
                const uint16_t reqPerm = requiredPermForSyscall(sysId);
                if (reqPerm == 0 || !validSyscallArity(sysId, sysArgc)) {
                    setError("Bad syscall");
                    break;
                }
                if ((header_.permMask & reqPerm) == 0) {
                    setError("Perm denied");
                    break;
                }
                const Value ret = dispatchSyscall(host, sysId, stack_ + argStart, sysArgc);
                sp_ = argStart;
                if (!hasError() && !stopRequested_ && elapsedUs() >= kHookBudgetUs) setError("Hook time limit");
                if (dl_.overflow) setError(dl_.count >= DisplayList::kMaxCmds ? "Draw limit (128)" : "Text limit (768 B)");
                if (!stopRequested_ && !hasError()) {
                    push(ret);
                }
                break;
            }
            default:
                setError("Bad opcode");
                break;
        }
    }

    sp_ = 0;
    localTop_ = 0;
    frameDepth_ = 0;
    lastGasUsed_ = gas;
    if (gas > peakGas_) peakGas_ = gas;
    return !hasError();
}

// Publish a finished display list once per frame, including after a
// breakpoint in draw(). Repeated frames with identical pixels stay off SPI.
void KraxVm::completeFrame(ui::UiHost& host, bool draw) {
    if (debug.paused) return;
    if (draw && !hasError() && !stopRequested_ && header_.fnDraw != kKbcInvalidFunc) {
        dl_.clear();
        // invokeHook initializes all missing arguments to nil.
        invokeHook(host, Hook::Draw, header_.fnDraw);
    }
    if (hasError() || stopRequested_) {
        releaseAllHardware(host);
        dirty_ = true;
        return;
    }
    if (debug.paused) return;
    const uint32_t digest = dl_.digest();
    if (digest != lastDlDigest_) {
        lastDlDigest_ = digest;
        dirty_ = true;
    }
}

void KraxVm::finishMount(ui::UiHost& host) {
    if (!stopRequested_ && !hasError() && header_.fnMount != kKbcInvalidFunc) {
        invokeHook(host, Hook::Mount, header_.fnMount);
    }
    completeFrame(host);
}

bool KraxVm::mount(ui::UiHost& host) {
    if (!bin_ || isMounted() || hasError()) return false;
    mountedHost_ = &host;
    recordVmLoad(true, 0, 0, 0, 0);
    dirty_ = true;
    if (header_.initFn != kKbcInvalidFunc) invokeHook(host, Hook::Init, header_.initFn);
    if (!debug.paused) finishMount(host);
    return !hasError();
}

void KraxVm::tick(ui::UiHost& host, uint32_t nowMs) {
    if (mountedHost_ != &host || hasError() || stopRequested_) return;
    if (debug.paused) { continueDebug(host); return; }
    nowMs -= debug.pauseTime;
    lastGasUsed_ = 0;
    const int64_t t0 = esp_timer_get_time();
    if (header_.fnTick != kKbcInvalidFunc) {
        const KbcFuncDesc& fn = funcs_[header_.fnTick];
        Value args[2]{};
        uint8_t argc = 0;
        if (fn.argCount == 1) {
            args[0] = Value::integer(static_cast<int32_t>(nowMs));
            argc = 1;
        } else if (fn.argCount >= 2) {
            args[0] = Value::nil();
            args[1] = Value::integer(static_cast<int32_t>(nowMs));
            argc = 2;
        }
        invokeHook(host, Hook::Tick, header_.fnTick, args, argc);
    }
    if (debug.paused) return;
    const uint32_t tickGas = lastGasUsed_;
    completeFrame(host);
    if (debug.paused) return;
    if (tickGas > lastGasUsed_) lastGasUsed_ = tickGas;
    const int64_t t1 = esp_timer_get_time();
    lastFrameUs_ = t1 > t0 ? static_cast<uint32_t>(t1 - t0) : 0;
    const uint32_t gasPct = (lastGasUsed_ * 100u) / kGasLimit;
    const uint32_t timePct = lastFrameUs_ / 330u; // 33 ms tick budget
    const uint8_t rawLoad = static_cast<uint8_t>((gasPct > timePct ? gasPct : timePct) > 100u
        ? 100u : (gasPct > timePct ? gasPct : timePct));
    vmLoadPct_ = static_cast<uint8_t>((vmLoadPct_ * 2u + rawLoad) / 3u);
    recordVmLoad(true, lastGasUsed_, peakGas_, lastFrameUs_, vmLoadPct_);
}

void KraxVm::dispatchAction(ui::UiHost& host, const ui::InputAction& action) {
    if (mountedHost_ != &host || hasError() || stopRequested_) return;

    if (debug.paused) return;
    lastActionKind_ = static_cast<uint8_t>(action.kind);
    lastActionCh_ = action.ch;
    lastActionRepeat_ = action.repeat;

    if (header_.fnAction != kKbcInvalidFunc) {
        const KbcFuncDesc& fn = funcs_[header_.fnAction];
        Value args[3]{};
        uint8_t argc = 0;
        if (fn.argCount == 1) {
            args[0] = Value::integer(static_cast<int32_t>(action.kind));
            argc = 1;
        } else if (fn.argCount == 2) {
            args[0] = Value::nil();
            args[1] = Value::integer(static_cast<int32_t>(action.kind));
            argc = 2;
        } else if (fn.argCount >= 3) {
            char chStr[2] = {action.ch, '\0'};
            args[0] = Value::integer(static_cast<int32_t>(action.kind));
            args[1] = action.ch ? allocDynStr(chStr, 1) : allocDynStr("", 0);
            args[2] = Value::boolean(action.repeat);
            argc = 3;
        }
        invokeHook(host, Hook::Action, header_.fnAction, args, argc);
    }

    completeFrame(host);
}

void KraxVm::unmount(ui::UiHost& host) {
    if (!hasError() && header_.fnUnmount != kKbcInvalidFunc) {
        // A cooperative stop ends the current hook but must still let the
        // add-on finish its normal unmount cleanup within the gas limit.
        stopRequested_ = false;
        invokeHook(host, Hook::Unmount, header_.fnUnmount);
    }
    mountedHost_ = nullptr;
    releaseAllHardware(host);
}

} // namespace krax::vm
