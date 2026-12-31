#pragma once
#include <OfflineNetwork.hpp>
#include "core/PowerMath.hpp"

namespace krax {
struct ServiceHub {
    struct {
        struct {
            bool isReady() const { return true; }
            uint32_t busErrorCount() const { return 5; }
            uint32_t overflowCount() const { return 2; }
        } keyboard;
        struct {
            PowerTelemetry data{};
            const PowerTelemetry& telemetry() const { return data; }
        } power;
        WifiCredsStore wifiCreds;
    } hal;
    struct { bool temporary() const { return true; } } settings;
    OfflineNetwork net;
};
inline Result<WifiCredsStore::List> WifiCredsStore::load() const {
    return Result<List>::failure(Error::NotReady);
}
} // namespace krax
