#pragma once
using esp_err_t = int;
inline constexpr esp_err_t ESP_OK = 0, ESP_FAIL = -1;
namespace fake { inline unsigned restarts = 0; }
inline void esp_restart() { ++fake::restarts; }
