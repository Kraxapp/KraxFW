#pragma once
#include <Arduino.h>
#include <esp_system.h>
constexpr int RESTART_BOOTLOADER = 1;
inline void usb_persist_restart(int mode) { assert(mode == RESTART_BOOTLOADER); esp_restart(); }
