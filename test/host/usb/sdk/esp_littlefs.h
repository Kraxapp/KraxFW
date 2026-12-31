#pragma once
inline bool esp_littlefs_mounted(const char*) { return fake::flash.mounted; }
