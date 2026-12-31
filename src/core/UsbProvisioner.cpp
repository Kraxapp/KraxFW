#include "UsbProvisioner.hpp"
#include "core/BootHealth.hpp"
#include "core/FirmwareImage.hpp"
#include "core/Hex.hpp"
#include "core/LittleFsMount.hpp"
#include "core/MemoryStats.hpp"
#include "modules/addons/AddonsModule.hpp"
#include "services/ServiceHub.hpp"
#include <Arduino.h>
#include <LittleFS.h>
#include <cstdio>
#include <cstring>

namespace krax {

namespace {

const char* netStateLabel(NetState st) {
    switch (st) {
        case NetState::OfflineMode:  return "offline";
        case NetState::Disconnected: return "disconnected";
        case NetState::Connecting:   return "connecting";
        case NetState::Connected:    return "connected";
        case NetState::WpsListening: return "wps_listening";
        case NetState::WpsFailed:    return "wps_failed";
        default:                     return "unknown";
    }
}

} // namespace

void UsbProvisioner::cancelTransfer() {
    ota_.cancel();
    cleanupAddonTmp();
    rx_.reset();
}

void UsbProvisioner::sendError(const char* msg) const {
    char esc[96]{};
    json_mini::jsonEscape(msg ? msg : "error", esc, sizeof(esc));
    Serial.printf("{\"v\":1,\"ok\":false,\"error\":\"%s\"}\n", esc);
}

void UsbProvisioner::sendHello(const ServiceHub& services) {
    char uid[13]{};
    json_mini::getHwUid(uid);

    const bool fsOk = ensureLittleFsMounted();
    const size_t fsTotal = fsOk ? LittleFS.totalBytes() : 0u;
    const size_t fsUsed = fsOk ? LittleFS.usedBytes() : 0u;

    char escSsid[80]{};
    if (services.net.isConnected()) {
        json_mini::jsonEscape(services.net.currentSsid(), escSsid, sizeof(escSsid));
    }

    char escErr[96]{};
    json_mini::jsonEscape(services.net.statusText(), escErr, sizeof(escErr));

    const auto& keys = services.hal.keyboard;
    const auto& battery = services.hal.power.telemetry();
    char sample[48]{};
    if (battery.fresh()) {
        snprintf(sample, sizeof(sample), ",\"battery_mv\":%u,\"battery_pct\":%u",
                 battery.filteredMv, battery.percent);
    }
    const auto mem = captureMemorySnapshot();
    const auto& load = currentLoadStats();
    const auto& boot = bootHealth();
    const auto boolean = [](bool value) { return value ? "true" : "false"; };
    Serial.printf(
        "{\"v\":1,\"ok\":true,\"op\":\"hello\",\"hw_uid\":\"%s\",\"board\":\"cardputer-adv\",\"fw_version\":\"%s\","
        "\"app_mode\":\"%s\",\"supports_usb_ota\":%s,\"supports_kbc\":true,\"supports_debug\":true,"
        "\"image_format\":1,\"supports_offsets\":true,\"supports_target\":true,\"max_chunk\":%u,\"transfer\":\"%s\","
        "\"elf_sha256\":\"%s\",\"keyboard_ready\":%s,\"vm_paused\":%s,"
        "\"keyboard_errors\":%u,\"keyboard_overflows\":%u,\"settings_temporary\":%s,"
        "\"uptime_sec\":%u,\"battery_ready\":%s%s,"
        "\"ota_slot\":\"%s\",\"boot_slot\":\"%s\",\"ota_state\":\"%s\",\"last_invalid_slot\":\"%s\","
        "\"boot_ok\":%s,\"reset_reason\":\"%s\",\"ota_capacity\":%u,"
        "\"heap_free\":%u,\"heap_min\":%u,\"loop_stack_min\":%u,\"cpu_pct\":%u,"
        "\"loop_busy_us\":%u,\"loop_period_us\":%u,"
        "\"vm_active\":%s,\"vm_update_pending\":%s,\"vm_load_pct\":%u,\"vm_frame_us\":%u,\"vm_peak_gas\":%u,"
        "\"fs_ready\":%s,\"fs_total\":%u,\"fs_used\":%u,\"wifi_saved_count\":%u,"
        "\"wifi_connected\":%s,\"wifi_ssid\":\"%s\",\"wifi_ip\":\"%s\","
        "\"wifi_status\":\"%s\",\"wifi_err\":\"%s\",\"wifi_reason\":%u}\n",
        uid, firmware::descriptor.version, services.net.isOnlineMode() ? "online" : "offline",
        boolean(boot.ready && boot.updateCapacity), static_cast<unsigned>(usb::kMaxChunkBytes),
        ota_.active() ? "ota" : addonUploadOpen_ ? "addon" : "idle",
        boot.elfSha256, boolean(keys.isReady()), boolean(AddonsModule::isPaused()),
        static_cast<unsigned>(keys.busErrorCount()), static_cast<unsigned>(keys.overflowCount()),
        boolean(services.settings.temporary()), static_cast<unsigned>(mem.uptimeSec), boolean(battery.fresh()), sample,
        boot.runningSlot, boot.bootSlot, boot.imageState, boot.lastInvalidSlot,
        boolean(boot.ready), boot.resetReason, static_cast<unsigned>(boot.updateCapacity),
        static_cast<unsigned>(mem.freeHeap), static_cast<unsigned>(mem.minFreeHeap),
        static_cast<unsigned>(mem.stackFreeBytes), load.cpuPct, load.loopBusyUs, load.loopPeriodUs,
        boolean(load.vmActive), boolean(AddonsModule::updatePending()), load.vmLoadPct,
        static_cast<unsigned>(load.vmFrameUs), static_cast<unsigned>(load.vmPeakGas),
        boolean(fsOk), static_cast<unsigned>(fsTotal), static_cast<unsigned>(fsUsed),
        static_cast<unsigned>(services.net.savedCount()), boolean(services.net.isConnected()), escSsid,
        services.net.isConnected() ? services.net.currentIp() : "", netStateLabel(services.net.state()),
        escErr, static_cast<unsigned>(services.net.lastDisconnectReason()));
}

void UsbProvisioner::handleWifiSet(const char* line, ServiceHub& services, ToastFn onToast) {
    char ssid[33]{};
    char pass[65]{};
    if (!json_mini::extractString(line, "ssid", ssid, sizeof(ssid)) || ssid[0] == '\0') {
        sendError("invalid_ssid");
        return;
    }
    bool passPresent = false;
    if (!json_mini::extractOptionalPass(line, pass, sizeof(pass), passPresent)) {
        sendError("invalid_pass");
        return;
    }
    (void)passPresent;

    if (!services.net.connectManual(ssid, pass, true)) {
        const Error saveErr = services.net.lastSaveError();
        if (saveErr == Error::NoSpace) {
            sendError("nvs_full");
        } else if (saveErr == Error::InvalidArg) {
            sendError("invalid_wifi_args");
        } else if (saveErr != Error::None) {
            sendError("wifi_save_failed");
        } else {
            sendError("wifi_connect_failed");
        }
        return;
    }

    char escSsid[80]{};
    json_mini::jsonEscape(ssid, escSsid, sizeof(escSsid));
    Serial.printf(
        "{\"v\":1,\"ok\":true,\"op\":\"wifi_set\",\"saved_wifi\":%s,\"wifi_saved_count\":%u,"
        "\"wifi_connected\":%s,\"wifi_ssid\":\"%s\",\"app_mode\":\"online\"}\n",
        (services.net.lastSaveError() == Error::None) ? "true" : "false",
        static_cast<unsigned>(services.net.savedCount()),
        services.net.isConnected() ? "true" : "false",
        escSsid);

    if (onToast) {
        char msg[40]{};
        snprintf(msg, sizeof(msg), "WiFi: %.32s", ssid);
        onToast(msg, ToastTone::Ok);
    }
}

void UsbProvisioner::handleWifiList(const ServiceHub& services) const {
    const auto saved = services.hal.wifiCreds.load();
    if (!saved.ok()) return sendError("wifi_read_failed");
    const auto& res = saved.value;
    Serial.print("{\"v\":1,\"ok\":true,\"op\":\"wifi_list\",\"ssids\":[");
    bool first = true;
    char esc[80]{};
    for (uint8_t i = 0; i < res.count; ++i) {
        if (res.entries[i].ssid[0] == '\0') continue;
        if (!first) Serial.print(',');
        first = false;
        json_mini::jsonEscape(res.entries[i].ssid, esc, sizeof(esc));
        Serial.printf("\"%s\"", esc);
    }
    Serial.print("]}\n");
}

void UsbProvisioner::handleWifiDel(const char* line, ServiceHub& services) {
    char ssid[33]{};
    if (!json_mini::extractString(line, "ssid", ssid, sizeof(ssid)) || ssid[0] == '\0') {
        sendError("invalid_ssid");
        return;
    }
    const Error err = services.net.forgetNetwork(ssid);
    if (err != Error::None) {
        sendError(err == Error::NotFound ? "ssid_not_found" : "wifi_del_failed");
        return;
    }
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"wifi_del\",\"wifi_saved_count\":%u}\n",
                  static_cast<unsigned>(services.net.savedCount()));
}

void UsbProvisioner::handleModeSet(const char* line, ServiceHub& services) {
    char mode[16]{};
    if (!json_mini::extractString(line, "mode", mode, sizeof(mode))) {
        sendError("invalid_mode");
        return;
    }
    if (strcmp(mode, "offline") == 0) {
        services.net.setMode(AppMode::Offline);
    } else if (strcmp(mode, "online") == 0) {
        services.net.setMode(AppMode::Online);
    } else {
        sendError("invalid_mode");
        return;
    }
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"mode_set\",\"app_mode\":\"%s\"}\n",
                  services.net.isOnlineMode() ? "online" : "offline");
}

void UsbProvisioner::handleLine(char* line, ServiceHub& services, ToastFn onToast,
                                OpenModuleFn onOpenModule) {
    if (!line) return;
    while (*line == ' ' || *line == '\t') ++line;
    if (*line != '{') return;

    if (!json_mini::validCommand(line)) return sendError("invalid_json");
    char op[32];
    if (!json_mini::extractString(line, "op", op, sizeof(op))) return sendError("invalid_op");
    size_t version = 0;
    if (json_mini::findKeyValue(line, "v") && (!json_mini::extractUInt(line, "v", version) || version != 1)) {
        return sendError("invalid_version");
    }
    if (json_mini::findKeyValue(line, "target")) {
        char actual[13], expected[13];
        uint8_t uid[6], target[6];
        json_mini::getHwUid(actual);
        if (!json_mini::extractString(line, "target", expected, sizeof(expected)) ||
            !parseHex(actual, uid) || !parseHex(expected, target) || memcmp(uid, target, sizeof(uid))) {
            return sendError("wrong_device");
        }
    }
    if (ota_.active() && strcmp(op, "hello") && strcmp(op, "ota_chunk") && strcmp(op, "ota_commit") &&
        strcmp(op, "ota_abort")) return sendError("ota_in_progress");
    if (addonUploadOpen_ && strcmp(op, "hello") && strcmp(op, "addon_chunk") && strcmp(op, "addon_commit") &&
        strcmp(op, "addon_abort") && strcmp(op, "debug")) return sendError("addon_in_progress");

    if (strcmp(op, "hello") == 0) {
        sendHello(services);
    } else if (strcmp(op, "wifi_set") == 0) {
        handleWifiSet(line, services, onToast);
    } else if (strcmp(op, "wifi_list") == 0) {
        handleWifiList(services);
    } else if (strcmp(op, "wifi_del") == 0) {
        handleWifiDel(line, services);
    } else if (strcmp(op, "mode_set") == 0) {
        handleModeSet(line, services);
    } else if (strcmp(op, "addon_list") == 0) {
        handleAddonList(line);
    } else if (strcmp(op, "addon_begin") == 0) {
        handleAddonBegin(line);
    } else if (strcmp(op, "addon_chunk") == 0) {
        handleAddonChunk(line);
    } else if (strcmp(op, "addon_commit") == 0) {
        handleAddonCommit(line, onToast);
    } else if (strcmp(op, "addon_abort") == 0) {
        handleAddonAbort(line);
    } else if (strcmp(op, "addon_del") == 0) {
        handleAddonDel(line);
    } else if (strcmp(op, "debug") == 0) {
        AddonsModule::handleDebug(line);
    } else if (strcmp(op, "addon_run") == 0) {
        handleAddonRun(line, onOpenModule);
    } else if (strcmp(op, "ota_begin") == 0) {
        handleOtaBegin(line, onToast);
    } else if (strcmp(op, "ota_chunk") == 0) {
        handleOtaChunk(line, onToast);
    } else if (strcmp(op, "ota_commit") == 0) {
        handleOtaCommit(line, onToast);
    } else if (strcmp(op, "ota_abort") == 0) {
        handleOtaAbort(onToast);
    } else if (strcmp(op, "reboot_bootloader") == 0) {
        handleRebootBootloader();
    } else {
        sendError("unknown_op");
    }
}

void UsbProvisioner::poll(ServiceHub& services, ToastFn onToast, OpenModuleFn onOpenModule) {
    const auto now = millis();
    rx_.expire(now);
    if (transferring() && now - lastTransferMs_ >= usb::kIdleMs) {
        cancelTransfer();
        if (onToast) onToast("USB timed out - cancelled", ToastTone::Warn);
    }
    const int available = Serial.available();
    // Bound work per tick even if a host continuously writes to the port.
    for (int i = 0; i < available && i < static_cast<int>(kLineBufSize); ++i) {
        const int c = Serial.read();
        if (c < 0) break;
        using Event = usb::Receiver::Event;
        switch (rx_.feed(static_cast<char>(c), now)) {
            case Event::None: continue;
            case Event::Complete: handleLine(rx_.line(), services, onToast, onOpenModule); break;
            case Event::Overflow: sendError("line_too_long"); break;
            case Event::Invalid: sendError("invalid_json"); break;
        }
        rx_.reset();
        break;
    }
}

} // namespace krax
