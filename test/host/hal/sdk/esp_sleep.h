#pragma once

#include <cassert>
#include <esp_system.h>

using gpio_num_t = int;
namespace fake {
inline esp_err_t ext0Result = ESP_OK;
inline unsigned wakeAttempts = 0, starts = 0;
}
inline esp_err_t esp_sleep_enable_ext0_wakeup(gpio_num_t pin, int level) {
    assert(pin == 0 && level == 0);
    ++fake::wakeAttempts;
    return fake::ext0Result;
}
inline void esp_deep_sleep_start() { ++fake::starts; }
