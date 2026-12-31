#pragma once

#include "hal/I2cBus.hpp"
#include "hal/Imu.hpp"
#include "hal/IrTx.hpp"
#include "ui/DirtyCanvas.hpp"
#include "ui/Screen.hpp"
#include <esp_system.h>
#include <esp_timer.h>
#include <lgfx/utility/lgfx_qrcode.h>

namespace krax::vm {

uint8_t vmThemeIndex(const ui::UiHost& host);

// Bridge hardware state owned per running VM instance (released on exit)
struct VmHardware {
    ImuSampler imu;
    IrTx irTx;
    bool ledAcquired = false;

    I2cBus groveBus;
    bool groveBusReady = false;
    uint8_t groveGpioMask = 0; // bit 0 = G1, bit 1 = G2

    bool wifiAcquired = false;
    bool wifiScanBusy = false;
    uint32_t wifiScanSeq = 0;
    struct WifiAp {
        char ssid[33];
        int8_t rssi;
    };
    WifiAp wifiAps[16]{};
    uint8_t wifiApCount = 0;

    bool bleSpoofAcquired = false;
    bool bleCustomActive = false;
    bool hidUsed = false;
};

} // namespace krax::vm
