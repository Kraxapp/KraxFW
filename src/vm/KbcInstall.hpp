#pragma once

#include "KbcValidator.hpp"

namespace krax::vm {
namespace detail {

// Only run after validateKbc has checked opcode sizes and every branch target.
// Each reachable instruction is visited once. No recursion on the loop stack.
inline const char* checkStack(const uint8_t* code, uint16_t length, uint8_t* heights) {
    constexpr uint16_t none = 0xffff;
    constexpr uint8_t unseen = 0xff;
    static_assert(kKbcMaxStack < unseen && kKbcMaxFileSize < none);
    if (heights) memset(heights, unseen, length);
    uint16_t pending = none;
    int depth = 0;
    size_t pc = 0;
    for (;;) {
        while (pc < length) {
            const uint8_t* op = code + pc;
            const auto kind = static_cast<KbcOp>(*op);
            // Returning from an empty stack yields nil. HALT discards the stack.
            if (kind == KbcOp::Halt || kind == KbcOp::Ret) break;
            if (heights) {
                if (heights[pc] != unseen) {
                    if (heights[pc] != depth) return "kbc_stack_merge";
                    break;
                }
                heights[pc] = static_cast<uint8_t>(depth);
            }
            const auto effect = kKbcStackEffects[*op];
            const int inputs = effect.inputs < 0 ? op[-effect.inputs] : effect.inputs;
            if (depth < inputs) return "kbc_stack_underflow";
            depth += effect.outputs - inputs;
            if (depth > static_cast<int>(kKbcMaxStack)) return "kbc_stack_overflow";

            if (kind == KbcOp::Jz || kind == KbcOp::Jnz) {
                // Branch operands cannot be jump targets. Use their two unused
                // height bytes as a link to the previous deferred fallthrough.
                // This keeps the traversal to one scratch byte per code byte.
                heights[pc + 1] = static_cast<uint8_t>(pending);
                heights[pc + 2] = static_cast<uint8_t>(pending >> 8);
                pending = static_cast<uint16_t>(pc);
            }
            pc += opcodeSize(*op);
            if (kind == KbcOp::Jmp || kind == KbcOp::Jz || kind == KbcOp::Jnz) {
                pc = static_cast<size_t>(static_cast<int32_t>(pc) + static_cast<int16_t>(kbcWord(op + 1)));
            }
        }
        if (pending == none) return nullptr;
        pc = pending;
        pending = kbcWord(heights + pc + 1);
        depth = heights[pc] - 1; // JZ and JNZ both consume the condition.
        pc += 3;
    }
}

} // namespace detail

// Stricter than loading an existing, structurally valid legacy add-on.
// Never replace a working file with a library or a statically broken program.
inline const char* validateKbcInstall(const uint8_t* data, size_t size) {
    KbcLayout layout;
    if (const char* error = validateKbc(data, size, layout)) {
        return !strcmp(error, "Out of memory") ? "out_of_memory" : "invalid_kbc";
    }
    KbcHeader header{};
    memcpy(&header, data, sizeof(header));
    if (!hasEntryPoint(header)) return "missing_entrypoint";

    // The boundary bitmap is already released. Straight-line programs
    // need no extra memory. All functions share one bounded allocation.
    std::unique_ptr<uint8_t[]> heights;
    if (layout.maxBranchBytes) {
        heights.reset(new (std::nothrow) uint8_t[layout.maxBranchBytes]);
        if (!heights) return "out_of_memory";
    }
    for (uint16_t i = 0; i < header.funcCount; ++i) {
        KbcFuncDesc fn{};
        memcpy(&fn, data + layout.functions + i * sizeof(fn), sizeof(fn));
        const auto* code = data + layout.code + fn.entryPc;
        auto* scratch = fn.codeLen <= layout.maxBranchBytes ? heights.get() : nullptr;
        if (const char* error = detail::checkStack(code, fn.codeLen, scratch)) return error;
    }
    return nullptr;
}

} // namespace krax::vm
