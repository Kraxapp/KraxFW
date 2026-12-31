#pragma once

#include "core/Config.hpp"
#include "hal/Hal.hpp"
#include <cstdint>

namespace krax {

// Clean service facade over device settings & NVS persistence.
class SettingsService {
public:
    SettingsService(Hal& hal, AppConfig& config) : hal_(hal), config_(config) {}

    AppConfig& config() { return config_; }
    const AppConfig& config() const { return config_; }

    uint8_t adjustBrightness(int8_t delta);
    uint16_t stepDimTimeout(int8_t dir);
    uint8_t stepTheme(int8_t dir);
    uint8_t stepHomeStyle(int8_t dir);
    void toggleHeapHud();
    void setHeapHud(bool on);
    void toggleLegendNav();
    void setLegendNav(bool on);

    bool temporary() const { return hal_.settings.loadError() != Error::None; }
    Error resetDefaults();
    Error save();
    Error reboot();
    Error deepSleep();
    static const char* sleepError(Error err);

private:
    Hal& hal_;
    AppConfig& config_;
};

} // namespace krax
