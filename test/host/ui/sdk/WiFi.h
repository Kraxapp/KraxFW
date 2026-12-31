#pragma once

enum wifi_mode_t { WIFI_OFF, WIFI_AP, WIFI_AP_STA };
inline struct {
    wifi_mode_t getMode() const { return WIFI_OFF; }
    void setSleep(bool) {}
} WiFi;
