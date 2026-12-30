#pragma once

// The headless build runs the production interpreter and display list.
// Only the clock, host callbacks and peripheral state are replaced.
#include "ui/InputAction.hpp"
#include "ui/Theme.hpp"
#include "ui/UiProfile.hpp"
#include "ui/UiTypes.hpp"
#include <lgfx/utility/lgfx_qrcode.h>
#include <string>

inline int64_t hostTimeUs = 0;
inline uint32_t hostStepUs = 0;
inline int64_t esp_timer_get_time() {
    const int64_t now = hostTimeUs;
    hostTimeUs += hostStepUs;
    return now;
}
inline uint32_t esp_random() { return 0x12345678u; }

namespace krax::ui {

class BandPainter;
struct UiHost {
    uint32_t clock = 0;
    uint8_t invalidated = 0;
    std::string lastToast;
    uint32_t nowMs() const { return clock; }
    const Theme& theme() const { return kThemes[0]; }
    const UiProfile& profile() const { return kCardputerProfile; }
    void invalidate(uint8_t flags) { invalidated |= flags; }
    void toast(const char* msg, ToastTone) { lastToast = msg; }
};

} // namespace krax::ui

namespace krax::vm {
struct VmHardware {};
inline uint8_t vmThemeIndex(const ui::UiHost&) { return 0; }
} // namespace krax::vm
