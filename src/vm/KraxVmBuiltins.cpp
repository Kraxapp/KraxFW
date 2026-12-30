#include "KraxVm.hpp"
#include "BoardConfig.hpp"
#include "core/MemoryStats.hpp"

namespace krax::vm {

namespace {

const char* actionKindToStr(uint8_t kind) {
    switch (static_cast<ui::ActionKind>(kind)) {
        case ui::ActionKind::Up:       return "up";
        case ui::ActionKind::Down:     return "down";
        case ui::ActionKind::Left:     return "left";
        case ui::ActionKind::Right:    return "right";
        case ui::ActionKind::Select:   return "select";
        case ui::ActionKind::Back:     return "back";
        case ui::ActionKind::Action:   return "action";
        case ui::ActionKind::Shortcut: return "shortcut";
        case ui::ActionKind::Delete:   return "delete";
        case ui::ActionKind::Char:     return "char";
        default:                       return "none";
    }
}

} // namespace

// execute() has already checked the permission mask, arity and stack.
// Separate the hot routes so a text draw or math call never reserves
// stack space for unrelated device drivers or filesystem paths.
Value KraxVm::dispatchSyscall(ui::UiHost& host, uint16_t sysId, const Value* args, uint8_t argc) {
    if (sysId <= KbcSys::UiHeight) return dispatchDrawing(host, sysId, args, argc);
    if (sysId >= KbcSys::MathSin && sysId <= KbcSys::StrStr) return dispatchMath(sysId, args, argc);
    switch (sysId) {
        case KbcSys::InputKind:
            return allocDynStr(actionKindToStr(lastActionKind_));
        case KbcSys::InputCh: {
            if (lastActionCh_ == 0) return allocDynStr("", 0);
            char s[2] = {lastActionCh_, '\0'};
            return allocDynStr(s, 1);
        }
        case KbcSys::InputRepeat:
            return Value::boolean(lastActionRepeat_);
        case KbcSys::PowerKeepAwake:
            keepAwake_ = isTruthy(args[0]);
            return Value::boolean(keepAwake_);

        // ---------------------------------------------------------------------
        // Sys & Store (0x0040..0x0045)
        // ---------------------------------------------------------------------
        case KbcSys::SysMillis:
            return Value::integer(static_cast<int32_t>(host.nowMs() - debug.pauseTime));
        case KbcSys::SysHeapFree:
            return Value::integer(static_cast<int32_t>(currentFreeHeap()));
        case KbcSys::SysFw:
            return allocDynStr(FirmwareInfo::kVersion);
        case KbcSys::SysExit:
            requestStop();
            return Value::nil();
        case KbcSys::StoreGet:
        case KbcSys::StoreSet:
            return dispatchStore(sysId, args, argc);
        default:
            return dispatchHardware(host, sysId, args, argc);
    }
}

} // namespace krax::vm
