#pragma once

#include "hal/Audio.hpp"
#include "hal/BoardPins.hpp"
#include "hal/Display.hpp"
#include "hal/Keyboard.hpp"
#include "hal/Peripherals.hpp"
#include "hal/Power.hpp"
#include "hal/SettingsStore.hpp"
#include "hal/WifiCredsStore.hpp"

namespace krax {
enum class HidTransport { Usb, Ble };

struct Hal {
    I2cBus i2c;
    Display display;
    Keyboard keyboard;
    Power power;
    SettingsStore settings;
    HardwareProbe probes;
    WifiCredsStore wifiCreds;
    Audio audio;
    struct {
        bool isUsbMounted() const { return true; }
        bool isBleConnected() const { return false; }
        void setActiveTransport(HidTransport) {}
    } hid;

    bool begin(AppConfig& out) {
        out = settings.load().value;
        i2c.begin(Wire, BoardPins::kI2cSda, BoardPins::kI2cScl, BoardPins::kI2cFreqHz);
        probes = probeOnboardPeripherals(i2c);
        keyboard.begin(i2c);
        power.begin();
        return display.begin(out.brightness);
    }
};
} // namespace krax
