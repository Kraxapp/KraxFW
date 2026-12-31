#pragma once
#include <OfflineNetwork.hpp>
#include "services/PowerService.hpp"
#include "services/SettingsService.hpp"

namespace krax {
struct ServiceHub {
    Hal& hal;
    AppConfig& config;
    SettingsService settings;
    PowerService power;
    OfflineNetwork net;

    ServiceHub(Hal& h, AppConfig& cfg) : hal(h), config(cfg), settings(h, cfg), power(h) {}
};
} // namespace krax
