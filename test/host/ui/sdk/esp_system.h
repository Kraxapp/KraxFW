#pragma once
#include <cstdlib>
#include <esp_ota_ops.h>
inline constexpr int ESP_FAIL = -1;
inline void esp_restart() { std::abort(); }
inline uint32_t esp_random() { return 0x12345678; }
