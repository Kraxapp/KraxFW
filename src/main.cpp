#include "app/AppKernel.hpp"
#include "core/Logger.hpp"
#include "core/BootHealth.hpp"
#include "BoardConfig.hpp"
#include <Arduino.h>
#include <cstdio>

// Reduce Arduino loopTask stack from 8 KB to 6 KB now that TLS/HTTPClient are gone
// (matches Arduino.h / cores/esp32/main.cpp C++ linkage).
size_t getArduinoLoopTaskStackSize() { return 6144; }

static krax::AppKernel g_kernel;
static bool g_bootOk = false;

void setup() {
    // A 1 KiB chunk takes 1,368 bytes after Base64, plus its JSON envelope.
    Serial.setRxBufferSize(krax::UsbProvisioner::kLineBufSize + 64);
    Serial.enableReboot(false);
    Serial.begin(115200);
    // Wait briefly for USB-CDC host without stalling battery-only boot
    const uint32_t start = millis();
    while (!Serial && (millis() - start) < 400u) {
        delay(10);
    }

    g_bootOk = g_kernel.begin();
    if (g_bootOk) g_kernel.tick(false);
    if (!krax::finishStartup(g_bootOk)) {
        if (g_bootOk) g_kernel.toast("OTA not confirmed", krax::ToastTone::Err);
        else KRAX_LOGE("MAIN", "Kernel boot failed, halting loop");
    } else if (krax::bootHealth().confirmedNow && !g_kernel.services().settings.temporary()) {
        char status[48];
        snprintf(status, sizeof(status), "KraxFW %s confirmed", krax::FirmwareInfo::kVersion);
        g_kernel.toast(status, krax::ToastTone::Ok);
    }
}

void loop() {
    if (!g_bootOk) {
        delay(1000);
        return;
    }
    g_kernel.tick();
}
