#include "KraxVm.hpp"
#include "BoardConfig.hpp"
#include "core/IrModel.hpp"
#include "core/Logger.hpp"
#include "hal/BoardPins.hpp"
#include "services/ServiceHub.hpp"
#include "ui/Theme.hpp"
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <WiFi.h>
#include <Wire.h>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <esp_system.h>
#include <esp_wifi.h>

namespace krax::vm {

namespace {

void hsvToRgb(float hDeg, float sNorm, float vNorm, uint8_t& r, uint8_t& g, uint8_t& b) {
    float h = std::isfinite(hDeg) ? fmodf(hDeg, 360.0f) : 0.0f;
    if (std::isnan(sNorm)) sNorm = 0;
    if (std::isnan(vNorm)) vNorm = 0;
    if (h < 0.0f) h += 360.0f;
    if (sNorm < 0.0f) sNorm = 0.0f;
    if (sNorm > 1.0f) sNorm = 1.0f;
    if (vNorm < 0.0f) vNorm = 0.0f;
    if (vNorm > 1.0f) vNorm = 1.0f;

    const float c = vNorm * sNorm;
    const float x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f));
    const float m = vNorm - c;

    float rf = 0, gf = 0, bf = 0;
    if (h < 60.0f)       { rf = c; gf = x; }
    else if (h < 120.0f) { rf = x; gf = c; }
    else if (h < 180.0f) { gf = c; bf = x; }
    else if (h < 240.0f) { gf = x; bf = c; }
    else if (h < 300.0f) { rf = x; bf = c; }
    else                 { rf = c; bf = x; }

    r = static_cast<uint8_t>((rf + m) * 255.0f + 0.5f);
    g = static_cast<uint8_t>((gf + m) * 255.0f + 0.5f);
    b = static_cast<uint8_t>((bf + m) * 255.0f + 0.5f);
}

void setLed(ui::UiHost& host, bool& acquired, uint8_t r, uint8_t g, uint8_t b) {
    const bool lit = (r | g | b) != 0;
    if (lit && !acquired) host.applyBrightness(100);
    neopixelWrite(BoardPins::kRgbLed, r, g, b);
    if (!lit && acquired) host.applyBrightness(host.services().config.brightness);
    acquired = lit;
}

bool isGrovePin(int32_t pin) {
    return pin == BoardPins::kGroveScl || pin == BoardPins::kGroveSda; // GPIO 1 or 2
}

bool ensureGroveI2c(KraxVm::BridgeHw& hw) {
    if (hw.groveBusReady) return true;
    hw.groveBusReady = hw.groveBus.begin(Wire1, BoardPins::kGroveSda, BoardPins::kGroveScl, 100000);
    return hw.groveBusReady;
}

void releaseBle(ui::UiHost& host, KraxVm::BridgeHw& hw) {
    if (hw.bleSpoofAcquired) {
        host.services().bleSpoof.stop();
        hw.bleSpoofAcquired = false;
    }
    if (hw.bleCustomActive) {
        if (auto* adv = NimBLEDevice::getAdvertising()) adv->stop();
        NimBLEDevice::deinit(true);
        hw.bleCustomActive = false;
    }
}

void stopWifiScanState(ui::UiHost& host, KraxVm::BridgeHw& hw) {
    if (!hw.wifiAcquired) return;
    if (WiFi.getMode() != WIFI_OFF) {
        esp_wifi_scan_stop();
        esp_wifi_clear_ap_list();
    }
    WiFi.scanDelete();
    host.services().net.suspendAutoConnect(false);
    if (!host.services().net.isOnlineMode()) {
        WiFi.disconnect(true, false);
        WiFi.mode(WIFI_OFF);
    }
    hw.wifiScanBusy = false;
    hw.wifiAcquired = false;
}

void collectWifiResults(KraxVm::BridgeHw& hw) {
    hw.wifiApCount = 0;
    wifi_ap_record_t* recs = nullptr;
    const uint16_t n = NetService::takeScanRecords(recs, true);
    for (uint16_t i = 0; i < n; ++i) {
        char ssid[33]{};
        memcpy(ssid, recs[i].ssid, 32);
        ssid[32] = '\0';
        const int8_t rssi = recs[i].rssi;

        if (hw.wifiApCount >= 16 && rssi <= hw.wifiAps[15].rssi) continue;
        uint8_t pos = hw.wifiApCount < 16 ? hw.wifiApCount++ : 15;
        while (pos > 0 && hw.wifiAps[pos - 1].rssi < rssi) {
            hw.wifiAps[pos] = hw.wifiAps[pos - 1];
            --pos;
        }
        snprintf(hw.wifiAps[pos].ssid, sizeof(hw.wifiAps[pos].ssid), "%s", ssid[0] ? ssid : "<hidden>");
        hw.wifiAps[pos].rssi = rssi;
    }
    delete[] recs;
}

bool ensureActiveHid(Hal& hal, KraxVm::BridgeHw& hw) {
    if (hal.hid.isBleConnected()) {
        hal.hid.setActiveTransport(HidTransport::Ble);
        hw.hidUsed = true;
        return true;
    }
    if (hal.hid.isUsbMounted()) {
        hal.hid.setActiveTransport(HidTransport::Usb);
        hw.hidUsed = true;
        return true;
    }
    return false;
}

uint8_t lookupNamedHidKey(const char* name, uint8_t& outAscii) {
    outAscii = 0;
    if (!name || !name[0]) return 0;
    if (name[1] == '\0') {
        outAscii = static_cast<uint8_t>(name[0]);
        return 0;
    }
    if (strcasecmp(name, "enter") == 0 || strcasecmp(name, "return") == 0) return HidUsage::Enter;
    if (strcasecmp(name, "esc") == 0 || strcasecmp(name, "escape") == 0)   return HidUsage::Esc;
    if (strcasecmp(name, "back") == 0 || strcasecmp(name, "backspace") == 0) return HidUsage::Back;
    if (strcasecmp(name, "tab") == 0)   return HidUsage::Tab;
    if (strcasecmp(name, "space") == 0) return HidUsage::Space;
    if (strcasecmp(name, "right") == 0) return 0x4Fu;
    if (strcasecmp(name, "left") == 0)  return 0x50u;
    if (strcasecmp(name, "down") == 0)  return 0x51u;
    if (strcasecmp(name, "up") == 0)    return 0x52u;
    if (strcasecmp(name, "del") == 0 || strcasecmp(name, "delete") == 0) return 0x4Cu;
    if ((name[0] == 'f' || name[0] == 'F') && name[1] >= '1' && name[1] <= '9') {
        int num = atoi(name + 1);
        if (num >= 1 && num <= 12) return static_cast<uint8_t>(0x3Au + (num - 1));
    }
    return 0;
}

} // namespace

void KraxVm::releaseAllHardware(ui::UiHost& host) {
    auto& hal = host.services().hal;

    if (hw_.ledAcquired) setLed(host, hw_.ledAcquired, 0, 0, 0);
    hal.audio.end();

    if (hw_.irTx.isReady()) {
        hw_.irTx.end();
    }
    hw_.imu.end();

    if (hw_.groveBusReady) {
        hw_.groveBus.end();
        hw_.groveBusReady = false;
    }
    if (hw_.groveGpioMask != 0) {
        if (hw_.groveGpioMask & 0x01u) pinMode(BoardPins::kGroveScl, INPUT);
        if (hw_.groveGpioMask & 0x02u) pinMode(BoardPins::kGroveSda, INPUT);
        hw_.groveGpioMask = 0;
    }

    releaseBle(host, hw_);
    stopWifiScanState(host, hw_);

    if (hw_.hidUsed) {
        hal.hid.releaseAll();
        hw_.hidUsed = false;
    }
    keepAwake_ = false;
}

uint8_t vmThemeIndex(const ui::UiHost& host) { return host.services().config.themeIndex; }

Value KraxVm::dispatchHardware(ui::UiHost& host, uint16_t sysId, const Value* args, uint8_t argc) {
    auto& hal = host.services().hal;
    auto arg = [&](uint8_t idx) -> Value {
        return idx < argc ? args[idx] : Value::nil();
    };

    auto imuAxis = [&](float ImuSample::*axis) {
        const auto* sample = hw_.imu.get(hal.i2c);
        return Value::floating(sample ? sample->*axis : 0.0f);
    };

    switch (sysId) {
        // ---------------------------------------------------------------------
        // Input (0x001A..0x001D)
        // ---------------------------------------------------------------------
        case KbcSys::InputG0:
            return Value::boolean(digitalRead(BoardPins::kBtnG0) == LOW);

        // ---------------------------------------------------------------------
        // LED (0x0020..0x0022)
        // ---------------------------------------------------------------------
        case KbcSys::LedSet: {
            auto c8 = [](int32_t v) -> uint8_t {
                return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
            };
            const uint8_t r = c8(asInt(arg(0)));
            const uint8_t g = c8(asInt(arg(1)));
            const uint8_t b = c8(asInt(arg(2)));
            setLed(host, hw_.ledAcquired, r, g, b);
            return Value::nil();
        }
        case KbcSys::LedHsv: {
            const float h = asFloat(arg(0));
            float s = asFloat(arg(1));
            float v = asFloat(arg(2));
            const bool unitRange = (arg(1).type == Value::Float || arg(2).type == Value::Float) &&
                                   s <= 1.0f && v <= 1.0f;
            if (!unitRange) {
                const float scale = (s > 100.0f || v > 100.0f) ? 255.0f : 100.0f;
                s /= scale;
                v /= scale;
            }
            uint8_t r = 0, g = 0, b = 0;
            hsvToRgb(h, s, v, r, g, b);
            setLed(host, hw_.ledAcquired, r, g, b);
            return Value::nil();
        }
        case KbcSys::LedOff:
            setLed(host, hw_.ledAcquired, 0, 0, 0);
            return Value::nil();

        // ---------------------------------------------------------------------
        // Audio & Mic (0x0024..0x0028) — shared I2S_NUM_0
        // ---------------------------------------------------------------------
        case KbcSys::AudioTone: {
            const int32_t hz = asInt(arg(0));
            const int32_t ms = argc >= 2 ? asInt(arg(1)) : 80;
            const int32_t vol = argc >= 3 ? asInt(arg(2)) : (hal.audio.ready() ? hal.audio.volume() : 65);
            const uint8_t vClamp = static_cast<uint8_t>(vol < 0 ? 0 : (vol > 100 ? 100 : vol));
            if (!hal.audio.ready()) {
                if (!hal.audio.begin(hal.i2c, vClamp)) return Value::boolean(false);
            }
            const uint16_t fClamp = static_cast<uint16_t>(hz < 120 ? 120 : (hz > 12000 ? 12000 : hz));
            const uint16_t dClamp = static_cast<uint16_t>(ms < 10 ? 10 : (ms > 500 ? 500 : ms));
            return Value::boolean(hal.audio.playTone(fClamp, dClamp, vClamp));
        }
        case KbcSys::AudioStop:
            if (hal.audio.ready()) hal.audio.end();
            return Value::nil();
        case KbcSys::MicStart:
            return Value::boolean(hal.audio.beginMic(hal.i2c));
        case KbcSys::MicLevel:
            return Value::floating(hal.audio.micLevel());
        case KbcSys::MicStop:
            if (hal.audio.micReady()) hal.audio.end();
            return Value::nil();

        // ---------------------------------------------------------------------
        // IR TX (0x002A..0x002C)
        // ---------------------------------------------------------------------
        case KbcSys::IrNec:
        case KbcSys::IrSamsung: {
            if (!hw_.irTx.isReady() && !hw_.irTx.begin(BoardPins::kIrTx)) {
                return Value::boolean(false);
            }
            const ir::Protocol proto = (sysId == KbcSys::IrSamsung) ? ir::Protocol::Samsung : ir::Protocol::Nec;
            const ir::Code code{
                proto,
                static_cast<uint16_t>(asInt(arg(0))),
                static_cast<uint8_t>(asInt(arg(1))),
            };
            const uint8_t frames = argc >= 3 ? static_cast<uint8_t>(asInt(arg(2))) : 1;
            return Value::boolean(hw_.irTx.send(code, frames, false));
        }
        case KbcSys::IrSony: {
            if (!hw_.irTx.isReady() && !hw_.irTx.begin(BoardPins::kIrTx)) {
                return Value::boolean(false);
            }
            const uint32_t data = static_cast<uint32_t>(asInt(arg(0)));
            const int32_t bits = argc >= 2 ? asInt(arg(1)) : 12;
            ir::Protocol proto = ir::Protocol::Sony;
            uint16_t addrMask = 0x1Fu;
            if (bits == 15) {
                proto = ir::Protocol::Sony15;
                addrMask = 0xFFu;
            } else if (bits != 12) {
                return Value::boolean(false);
            }
            const ir::Code code{
                proto,
                static_cast<uint16_t>((data >> 7) & addrMask),
                static_cast<uint8_t>(data & 0x7Fu),
            };
            return Value::boolean(hw_.irTx.send(code, 1, false));
        }

        // ---------------------------------------------------------------------
        // IMU BMI270 (0x0030..0x0038)
        // ---------------------------------------------------------------------
        case KbcSys::ImuOk:    return Value::boolean(hw_.imu.get(hal.i2c) != nullptr);
        case KbcSys::ImuAx:    return imuAxis(&ImuSample::ax);
        case KbcSys::ImuAy:    return imuAxis(&ImuSample::ay);
        case KbcSys::ImuAz:    return imuAxis(&ImuSample::az);
        case KbcSys::ImuPitch: return imuAxis(&ImuSample::pitchDeg);
        case KbcSys::ImuRoll:  return imuAxis(&ImuSample::rollDeg);
        case KbcSys::ImuGx:    return imuAxis(&ImuSample::gx);
        case KbcSys::ImuGy:    return imuAxis(&ImuSample::gy);
        case KbcSys::ImuGz:    return imuAxis(&ImuSample::gz);

        // ---------------------------------------------------------------------
        // Power (0x003A..0x003D)
        // ---------------------------------------------------------------------
        case KbcSys::PowerPct:
            return Value::integer(hal.power.telemetry().percent);
        case KbcSys::PowerMv:
            return Value::integer(hal.power.telemetry().filteredMv);
        case KbcSys::PowerCharging: {
            const auto st = hal.power.telemetry().state;
            return Value::boolean(st == PowerState::Charging || st == PowerState::UsbOrFull);
        }
        // ---------------------------------------------------------------------
        // Grove GPIO (allowlisted G1/G2) & I2C (Wire1 G2/G1) (0x0058..0x005E)
        // ---------------------------------------------------------------------
        case KbcSys::GpioMode: {
            const int32_t pin = asInt(arg(0));
            if (!isGrovePin(pin)) return Value::boolean(false);
            if (hw_.groveBusReady) {
                hw_.groveBus.end();
                hw_.groveBusReady = false;
            }
            uint8_t mode = INPUT;
            if (arg(1).type == Value::StrRef) {
                const char* m = resolveStr(arg(1));
                if (strcasecmp(m, "out") == 0 || strcasecmp(m, "output") == 0) mode = OUTPUT;
                else if (strcasecmp(m, "pullup") == 0) mode = INPUT_PULLUP;
            } else {
                const int32_t m = asInt(arg(1));
                if (m == 1) mode = OUTPUT;
                else if (m == 2) mode = INPUT_PULLUP;
            }
            pinMode(static_cast<uint8_t>(pin), mode);
            hw_.groveGpioMask |= (pin == BoardPins::kGroveScl) ? 0x01u : 0x02u;
            return Value::boolean(true);
        }
        case KbcSys::GpioRead: {
            const int32_t pin = asInt(arg(0));
            if (!isGrovePin(pin)) return Value::integer(-1);
            return Value::integer(digitalRead(static_cast<uint8_t>(pin)));
        }
        case KbcSys::GpioWrite: {
            const int32_t pin = asInt(arg(0));
            if (!isGrovePin(pin)) return Value::boolean(false);
            digitalWrite(static_cast<uint8_t>(pin), isTruthy(arg(1)) ? HIGH : LOW);
            hw_.groveGpioMask |= (pin == BoardPins::kGroveScl) ? 0x01u : 0x02u;
            return Value::boolean(true);
        }
        case KbcSys::GpioAdc: {
            const int32_t pin = asInt(arg(0));
            if (!isGrovePin(pin)) return Value::integer(-1);
            return Value::integer(static_cast<int32_t>(analogReadMilliVolts(static_cast<uint8_t>(pin))));
        }
        case KbcSys::I2cProbe: {
            if (!ensureGroveI2c(hw_)) return Value::boolean(false);
            return Value::boolean(hw_.groveBus.probe(static_cast<uint8_t>(asInt(arg(0)))));
        }
        case KbcSys::I2cRead: {
            if (!ensureGroveI2c(hw_)) return Value::integer(-1);
            const uint8_t addr = static_cast<uint8_t>(asInt(arg(0)));
            const uint8_t reg  = static_cast<uint8_t>(asInt(arg(1)));
            if (argc >= 3 && asInt(arg(2)) > 1) {
                int32_t req = asInt(arg(2));
                if (req > static_cast<int32_t>(kMaxArrayLen)) req = static_cast<int32_t>(kMaxArrayLen);
                uint8_t buf[kMaxArrayLen]{};
                const size_t got = hw_.groveBus.readRegs(addr, reg, buf, static_cast<size_t>(req));
                if (got == 0) return Value::nil();
                const Value arrVal = allocArray(static_cast<uint8_t>(got));
                if (VmArray* arr = getArray(arrVal)) {
                    for (size_t i = 0; i < got; ++i) arr->items[i] = Value::integer(buf[i]);
                }
                return arrVal;
            }
            const auto res = hw_.groveBus.readReg8(addr, reg);
            return Value::integer(res.ok() ? res.value : -1);
        }
        case KbcSys::I2cWrite: {
            if (!ensureGroveI2c(hw_)) return Value::boolean(false);
            const Error err = hw_.groveBus.writeReg8(static_cast<uint8_t>(asInt(arg(0))),
                                                     static_cast<uint8_t>(asInt(arg(1))),
                                                     static_cast<uint8_t>(asInt(arg(2))));
            return Value::boolean(err == Error::None);
        }

        // ---------------------------------------------------------------------
        // Radio & HID (0x0060..0x006D)
        // ---------------------------------------------------------------------
        case KbcSys::WifiConnected:
            return Value::boolean(host.services().net.isConnected());
        case KbcSys::WifiRssi:
            return Value::integer(host.services().net.isConnected() ? WiFi.RSSI() : -127);
        case KbcSys::WifiIp:
            return allocDynStr(host.services().net.isConnected() ? host.services().net.currentIp() : "");
        case KbcSys::WifiScan: {
            const bool asyncMode = (argc >= 1 && isTruthy(arg(0)));
            if (hw_.wifiScanBusy) {
                uint8_t st = 0;
                if (NetService::isScanDone(hw_.wifiScanSeq, st)) {
                    hw_.wifiScanBusy = false;
                    if (st == 0) collectWifiResults(hw_);
                    return Value::integer(hw_.wifiApCount);
                }
                return Value::integer(-1);
            }

            // Yield BLE before WiFi scan on single 2.4 GHz radio.
            if (hal.hid.isBleActive()) {
                hal.hid.stopBle();
                hal.hid.setActiveTransport(HidTransport::None);
            }
            releaseBle(host, hw_);

            host.services().net.suspendAutoConnect(true);
            hw_.wifiAcquired = true;

            const wifi_mode_t curMode = WiFi.getMode();
            if (curMode != WIFI_STA && curMode != WIFI_AP_STA) {
                if (!WiFi.mode(WIFI_STA)) return Value::integer(0);
            }
            if (!NetService::waitForStaReady(800)) return Value::integer(0);
            if (WiFi.status() != WL_CONNECTED) {
                host.services().net.abortConnectingForScan();
            }

            WiFi.scanDelete();
            esp_wifi_clear_ap_list();
            NetService::clearScanDone();
            hw_.wifiScanSeq = NetService::currentScanSeq() + 1u;

            wifi_scan_config_t cfg{};
            cfg.show_hidden = true;
            cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
            cfg.scan_time.active.min = 35;
            cfg.scan_time.active.max = 65;
            if (esp_wifi_scan_start(&cfg, false) != ESP_OK) {
                return Value::integer(0);
            }
            hw_.wifiScanBusy = true;
            if (asyncMode) return Value::integer(-1);

            const uint32_t start = millis();
            uint8_t st = 0;
            while ((millis() - start) < 1800u) {
                if (digitalRead(BoardPins::kBtnG0) == LOW) {
                    esp_wifi_scan_stop();
                    hw_.wifiScanBusy = false;
                    requestStop();
                    return Value::integer(0);
                }
                if (NetService::isScanDone(hw_.wifiScanSeq, st)) {
                    hw_.wifiScanBusy = false;
                    if (st == 0) collectWifiResults(hw_);
                    return Value::integer(hw_.wifiApCount);
                }
                delay(15);
            }
            esp_wifi_scan_stop();
            hw_.wifiScanBusy = false;
            return Value::integer(0);
        }
        case KbcSys::WifiSsid: {
            const int32_t idx = asInt(arg(0));
            if (idx < 0 || static_cast<uint8_t>(idx) >= hw_.wifiApCount) {
                return allocDynStr("", 0);
            }
            return allocDynStr(hw_.wifiAps[idx].ssid);
        }
        case KbcSys::WifiApRssi: {
            const int32_t idx = asInt(arg(0));
            if (idx < 0 || static_cast<uint8_t>(idx) >= hw_.wifiApCount) {
                return Value::integer(-127);
            }
            return Value::integer(hw_.wifiAps[idx].rssi);
        }
        case KbcSys::BleAdv: {
            stopWifiScanState(host, hw_);
            if (hal.hid.isBleActive()) {
                hal.hid.stopBle();
                hal.hid.setActiveTransport(HidTransport::None);
            }

            if (arg(0).type == Value::StrRef) {
                const char* mode = resolveStr(arg(0));
                if (strcasecmp(mode, "apple") == 0 || strcasecmp(mode, "airpods") == 0) {
                    releaseBle(host, hw_);
                    const uint8_t pct = argc >= 2 ? static_cast<uint8_t>(asInt(arg(1))) : 85;
                    hw_.bleSpoofAcquired = host.services().bleSpoof.start(BleSpoofProfile::Apple, pct, 0);
                    return Value::boolean(hw_.bleSpoofAcquired);
                }
                if (strcasecmp(mode, "android") == 0 || strcasecmp(mode, "fastpair") == 0) {
                    releaseBle(host, hw_);
                    const uint8_t model = argc >= 2 ? static_cast<uint8_t>(asInt(arg(1))) : 0;
                    hw_.bleSpoofAcquired = host.services().bleSpoof.start(BleSpoofProfile::Android, 85, model);
                    return Value::boolean(hw_.bleSpoofAcquired);
                }
            }

            if (hw_.bleSpoofAcquired) {
                host.services().bleSpoof.stop();
                hw_.bleSpoofAcquired = false;
            }
            char nameBuf[25] = "Krax-Beacon";
            if (argc >= 1 && arg(0).type == Value::StrRef) {
                const char* s = resolveStr(arg(0));
                if (s && s[0]) snprintf(nameBuf, sizeof(nameBuf), "%s", s);
            }
            if (!hw_.bleCustomActive) {
                NimBLEDevice::init(nameBuf);
                NimBLEDevice::setPower(ESP_PWR_LVL_P6);
                hw_.bleCustomActive = true;
            }
            auto* adv = NimBLEDevice::getAdvertising();
            if (!adv) return Value::boolean(false);
            if (adv->isAdvertising()) adv->stop();

            NimBLEAdvertisementData advData;
            if (arg(0).type == Value::ArrRef) {
                if (const VmArray* arr = getArray(arg(0))) {
                    uint8_t raw[31]{};
                    const size_t n = arr->len <= 31 ? arr->len : 31;
                    for (size_t i = 0; i < n; ++i) raw[i] = static_cast<uint8_t>(asInt(arr->items[i]));
                    advData.addData(reinterpret_cast<char*>(raw), n);
                }
            } else {
                advData.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
                advData.setName(nameBuf);
            }
            adv->setScanResponse(false);
            adv->setAdvertisementType(BLE_GAP_CONN_MODE_NON);
            adv->setAdvertisementData(advData);
            return Value::boolean(adv->start());
        }
        case KbcSys::BleStop:
            releaseBle(host, hw_);
            return Value::nil();
        case KbcSys::HidReady:
            return Value::boolean(ensureActiveHid(hal, hw_));
        case KbcSys::HidType: {
            if (!ensureActiveHid(hal, hw_)) return Value::boolean(false);
            char text[256]{};
            valueToStr(arg(0), text, sizeof(text));
            for (size_t i = 0; text[i] != '\0'; ++i) {
                if (digitalRead(BoardPins::kBtnG0) == LOW) {
                    requestStop();
                    hal.hid.releaseAll();
                    return Value::boolean(false);
                }
                hal.hid.sendChar(text[i]);
            }
            return Value::boolean(true);
        }
        case KbcSys::HidKey: {
            if (!ensureActiveHid(hal, hw_)) return Value::boolean(false);
            const uint8_t mods = argc >= 2 ? static_cast<uint8_t>(asInt(arg(1))) : 0;
            if (arg(0).type == Value::StrRef) {
                uint8_t ascii = 0;
                const uint8_t usage = lookupNamedHidKey(resolveStr(arg(0)), ascii);
                if (usage != 0) return Value::boolean(hal.hid.sendKey(mods, usage));
                if (ascii != 0) {
                    if (mods == 0) return Value::boolean(hal.hid.sendChar(static_cast<char>(ascii)));
                    const char lc = static_cast<char>(tolower(ascii));
                    if (lc >= 'a' && lc <= 'z') {
                        return Value::boolean(hal.hid.sendKey(mods, static_cast<uint8_t>(0x04u + (lc - 'a'))));
                    }
                }
                return Value::boolean(false);
            }
            return Value::boolean(hal.hid.sendKey(mods, static_cast<uint8_t>(asInt(arg(0)))));
        }
        case KbcSys::HidMouse: {
            if (!ensureActiveHid(hal, hw_)) return Value::boolean(false);
            auto clampI8 = [](int32_t v) -> int8_t {
                return static_cast<int8_t>(v < -127 ? -127 : (v > 127 ? 127 : v));
            };
            const int8_t dx = clampI8(asInt(arg(0)));
            const int8_t dy = clampI8(asInt(arg(1)));
            const int8_t wh = argc >= 3 ? clampI8(asInt(arg(2))) : 0;
            const uint8_t btn = argc >= 4 ? static_cast<uint8_t>(asInt(arg(3))) : 0;
            return Value::boolean(hal.hid.sendMouse(dx, dy, wh, btn));
        }

        default:
            return Value::nil();
    }
}

} // namespace krax::vm
