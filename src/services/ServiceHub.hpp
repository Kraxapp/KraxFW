#pragma once

#include "NetService.hpp"
#include "PowerService.hpp"
#include "SettingsService.hpp"
#include "core/Config.hpp"
#include "hal/Hal.hpp"

namespace krax {

// Unified service hub accessible from every screen via host.services() or ctx.services.
struct ServiceHub {
    Hal& hal;
    AppConfig& config;
    SettingsService settings;
    PowerService power;
    NetService net;

    ServiceHub(Hal& h, AppConfig& cfg)
        : hal(h), config(cfg), settings(h, cfg), power(h) {}
};

} // namespace krax
