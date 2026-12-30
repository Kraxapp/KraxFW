#pragma once

#include "KbcFormat.hpp"
#include "core/Utf8.hpp"
#include <cstring>
#include <memory>
#include <new>

namespace krax::vm {

// Shared by the installer, metadata inspector and runtime. All offsets are
// checked before the first dereference, including on 32-bit size_t targets.
struct KbcLayout {
    size_t functions = 0;
    size_t strings = 0;
    size_t code = 0;
    uint16_t maxBranchBytes = 0;

    const char* check(const KbcHeader& h, size_t size) {
        if (size < sizeof(h) || size > kKbcMaxFileSize) return "Bad KBC size";
        if (memcmp(h.magic, kKbcMagic, 4) || h.version != kKbcVersion) return "Bad KBC header";
        if (h.globalCount > kKbcMaxGlobals) return "Too many globals";
        if (!h.funcCount || h.funcCount > kKbcMaxFuncs) return "Bad func count";
        maxBranchBytes = 0;
        functions = sizeof(h) + static_cast<size_t>(h.strCount) * sizeof(uint16_t);
        strings = functions + static_cast<size_t>(h.funcCount) * sizeof(KbcFuncDesc);
        code = strings + h.strPoolBytes;
        if (code > size || h.codeBytes != size - code) return "Corrupt KBC layout";
        const uint16_t hooks[] = {h.fnMount, h.fnTick, h.fnAction, h.fnDraw, h.fnUnmount, h.initFn};
        for (const auto hook : hooks) {
            if (hook != kKbcInvalidFunc && hook >= h.funcCount) return "Bad hook index";
        }
        return nullptr;
    }
};

// A library of helpers can be valid KBC, but installing it would replace
// a working program with one that can never be invoked.
inline bool hasEntryPoint(const KbcHeader& h) {
    return h.initFn != kKbcInvalidFunc || h.fnMount != kKbcInvalidFunc ||
           h.fnDraw != kKbcInvalidFunc || h.fnTick != kKbcInvalidFunc || h.fnAction != kKbcInvalidFunc;
}

inline uint16_t kbcWord(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

inline const char* validateKbc(const uint8_t* data, size_t size, KbcLayout& layout) {
    if (!data || size < sizeof(KbcHeader)) return "Truncated KBC";
    KbcHeader h{};
    memcpy(&h, data, sizeof(h));
    if (const char* err = layout.check(h, size)) return err;

    const uint8_t* pool = data + layout.strings;
    size_t stringPos = 0;
    for (uint16_t i = 0; i < h.strCount; ++i) {
        const auto start = kbcWord(data + sizeof(h) + i * 2u);
        if (start != stringPos || start >= h.strPoolBytes) return "Bad string offset";
        const void* end = memchr(pool + start, 0, h.strPoolBytes - start);
        if (!end) return "Unterminated str";
        const size_t bytes = static_cast<const uint8_t*>(end) - (pool + start);
        if (utf8::prefix(reinterpret_cast<const char*>(pool + start), bytes) != bytes) return "Bad UTF-8";
        stringPos += bytes + 1;
    }
    if (stringPos != h.strPoolBytes) return "Bad string pool";

    const uint8_t* code = data + layout.code;
    // At most 4 KiB, released before the first hook. No stack-sized image copies.
    const size_t bitmapBytes = (h.codeBytes + 7u) / 8u;
    std::unique_ptr<uint8_t[]> starts(bitmapBytes ? new (std::nothrow) uint8_t[bitmapBytes]() : nullptr);
    if (bitmapBytes && !starts) return "Out of memory";
    size_t pc = 0;
    for (uint16_t i = 0; i < h.funcCount; ++i) {
        KbcFuncDesc fn{};
        memcpy(&fn, data + layout.functions + i * sizeof(fn), sizeof(fn));
        if (fn.nameStrIdx != kKbcInvalidFunc && fn.nameStrIdx >= h.strCount) return "Bad func name";
        if (fn.argCount > fn.localCount) return "Bad local count";
        const size_t end = pc + fn.codeLen;
        if (fn.entryPc != pc || end > h.codeBytes) return "Bad func bounds";
        bool jumps = false;
        while (pc < end) {
            starts[pc / 8] |= static_cast<uint8_t>(1u << (pc % 8));
            const uint8_t* op = code + pc;
            const size_t n = opcodeSize(*op);
            if (!n) return "Bad opcode";
            if (n > end - pc) return "Truncated op";
            switch (static_cast<KbcOp>(*op)) {
                case KbcOp::LoadG:
                case KbcOp::StoreG:
                    if (kbcWord(op + 1) >= h.globalCount) return "Bad global";
                    break;
                case KbcOp::LoadL:
                case KbcOp::StoreL:
                    if (op[1] >= fn.localCount) return "Bad local";
                    break;
                case KbcOp::PushStr:
                    if (kbcWord(op + 1) >= h.strCount) return "Bad str idx";
                    break;
                case KbcOp::NewArr:
                    if (op[1] > kKbcMaxArrayLength) return "Array limit";
                    break;
                case KbcOp::Jmp:
                case KbcOp::Jz:
                case KbcOp::Jnz:
                    jumps = true;
                    break;
                case KbcOp::Call:
                    if (kbcWord(op + 1) >= h.funcCount || op[3] > kKbcMaxStack) return "Bad call";
                    break;
                case KbcOp::Sys: {
                    const uint16_t id = kbcWord(op + 1);
                    if (!validSyscallArity(id, op[3])) return "Bad syscall";
                    if (!(h.permMask & requiredPermForSyscall(id))) return "Perm denied";
                    break;
                }
                default: break;
            }
            pc += n;
        }
        if (!jumps) continue;
        if (fn.codeLen > layout.maxBranchBytes) layout.maxBranchBytes = fn.codeLen;
        for (size_t pos = fn.entryPc; pos < end; pos += opcodeSize(code[pos])) {
            const auto op = static_cast<KbcOp>(code[pos]);
            if (op != KbcOp::Jmp && op != KbcOp::Jz && op != KbcOp::Jnz) continue;
            const int32_t target = static_cast<int32_t>(pos + 3u) + static_cast<int16_t>(kbcWord(code + pos + 1));
            if (target < fn.entryPc || target > static_cast<int32_t>(end)) return "Bad jump";
            if (static_cast<size_t>(target) != end && !(starts[target / 8] & (1u << (target % 8)))) {
                return "Jump into operand";
            }
        }
    }
    return pc == h.codeBytes ? nullptr : "Unused code";
}

} // namespace krax::vm
