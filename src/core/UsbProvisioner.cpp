#include "UsbProvisioner.hpp"
#include "BoardConfig.hpp"
#include "core/JsonMini.hpp"
#include "core/Hex.hpp"
#include "core/BootHealth.hpp"
#include "vm/KbcFile.hpp"
#include "vm/AddonPaths.hpp"
#include "core/LittleFsMount.hpp"
#include "core/MemoryStats.hpp"
#include "modules/addons/AddonsModule.hpp"
#include <Arduino.h>
#include <LittleFS.h>
#include <esp32-hal-tinyusb.h>
#include <esp_system.h>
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

char toLowerAscii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool isValidHexLen(const char* s, size_t expectedLen) {
    if (!s) return false;
    size_t i = 0;
    for (; s[i] != '\0'; ++i) {
        const char c = s[i];
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return i == expectedLen;
}

bool equalsIgnoreCase(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (toLowerAscii(*a) != toLowerAscii(*b)) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

void copyLowerHex(const char* src, char* dst, size_t dstSize) {
    if (!dst || dstSize == 0) return;
    size_t i = 0;
    if (src) {
        for (; src[i] != '\0' && i + 1 < dstSize; ++i) {
            dst[i] = toLowerAscii(src[i]);
        }
    }
    dst[i] = '\0';
}

struct AddonListEntry {
    char slug[41];
    size_t size;
    uint32_t crc;
};

} // namespace

UsbProvisioner::~UsbProvisioner() {
    abortOta();
}

bool UsbProvisioner::ensureLittleFs() {
    if (!fsReady_) {
        fsReady_ = ensureLittleFsMounted(true);
    }
    return fsReady_;
}

void UsbProvisioner::cleanupAddonTmp() {
    if (!addonUploadOpen_) return;
    addonFile_.close();
    if (fsReady_ && addonSlug_[0]) {
        char tmp[64];
        vm::addonPath(tmp, addonSlug_, "kbc.tmp");
        LittleFS.remove(tmp);
    }
    addonUploadOpen_ = false;
    addonSlug_[0] = '\0';
    addonBytes_ = addonExpectedBytes_ = 0;
    addonCrc_ = 0;
}

void UsbProvisioner::cancelTransfer() {
    abortOta();
    cleanupAddonTmp();
    rx_.reset();
}

void UsbProvisioner::resetOtaState() {
    otaHandle_ = 0;
    otaPart_ = nullptr;
    otaBytes_ = 0;
    otaExpectedBytes_ = 0;
    otaExpectedSha_[0] = '\0';
    otaActive_ = false;
}

void UsbProvisioner::abortOta() {
    if (!otaActive_) return;
    esp_ota_abort(otaHandle_);
    mbedtls_sha256_free(&otaShaCtx_);
    resetOtaState();
}

void UsbProvisioner::sendError(const char* msg) const {
    char esc[96]{};
    json_mini::jsonEscape(msg ? msg : "error", esc, sizeof(esc));
    Serial.printf("{\"v\":1,\"ok\":false,\"error\":\"%s\"}\n", esc);
}

void UsbProvisioner::sendHello(const ServiceHub& services) {
    char uid[13]{};
    json_mini::getHwUid(uid);

    const bool fsOk = ensureLittleFs();
    const size_t fsTotal = fsOk ? LittleFS.totalBytes() : 0u;
    const size_t fsUsed = fsOk ? LittleFS.usedBytes() : 0u;

    char escSsid[80]{};
    if (services.net.isConnected()) {
        json_mini::jsonEscape(services.net.currentSsid(), escSsid, sizeof(escSsid));
    }

    char escErr[96]{};
    json_mini::jsonEscape(services.net.statusText(), escErr, sizeof(escErr));

    const auto mem = captureMemorySnapshot();
    const auto& load = currentLoadStats();
    const auto& boot = bootHealth();
    const auto boolean = [](bool value) { return value ? "true" : "false"; };
    Serial.printf(
        "{\"v\":1,\"ok\":true,\"op\":\"hello\",\"hw_uid\":\"%s\",\"board\":\"cardputer-adv\",\"fw_version\":\"%s\","
        "\"app_mode\":\"%s\",\"supports_usb_ota\":%s,\"supports_kbc\":true,\"supports_debug\":true,"
        "\"supports_offsets\":true,\"supports_target\":true,\"max_chunk\":%u,\"transfer\":\"%s\","
        "\"elf_sha256\":\"%s\",\"keyboard_ready\":%s,\"vm_paused\":%s,"
        "\"ota_slot\":\"%s\",\"boot_slot\":\"%s\",\"ota_state\":\"%s\",\"last_invalid_slot\":\"%s\","
        "\"boot_ok\":%s,\"reset_reason\":\"%s\",\"ota_capacity\":%u,"
        "\"heap_free\":%u,\"heap_min\":%u,\"loop_stack_min\":%u,\"cpu_pct\":%u,"
        "\"vm_active\":%s,\"vm_load_pct\":%u,\"vm_frame_us\":%u,\"vm_peak_gas\":%u,"
        "\"fs_ready\":%s,\"fs_total\":%u,\"fs_used\":%u,\"wifi_saved_count\":%u,"
        "\"wifi_connected\":%s,\"wifi_ssid\":\"%s\",\"wifi_ip\":\"%s\","
        "\"wifi_status\":\"%s\",\"wifi_err\":\"%s\",\"wifi_reason\":%u}\n",
        uid, FirmwareInfo::kVersion, services.net.isOnlineMode() ? "online" : "offline",
        boolean(boot.ready && boot.updateCapacity), static_cast<unsigned>(usb::kMaxChunkBytes),
        otaActive_ ? "ota" : addonUploadOpen_ ? "addon" : "idle",
        boot.elfSha256, boolean(services.hal.keyboard.isReady()), boolean(AddonsModule::isPaused()),
        boot.runningSlot, boot.bootSlot, boot.imageState, boot.lastInvalidSlot,
        boolean(boot.ready), boot.resetReason, static_cast<unsigned>(boot.updateCapacity),
        static_cast<unsigned>(mem.freeHeap), static_cast<unsigned>(mem.minFreeHeap),
        static_cast<unsigned>(mem.stackFreeBytes), load.cpuPct, boolean(load.vmActive), load.vmLoadPct,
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

void UsbProvisioner::handleAddonList(const char* line) {
    if (!ensureLittleFs()) {
        sendError("littlefs_mount_failed");
        return;
    }

    size_t offset = 0;
    if (json_mini::findKeyValue(line, "offset")) {
        if (!json_mini::extractUInt(line, "offset", offset)) {
            sendError("invalid_offset");
            return;
        }
    }

    AddonListEntry entries[kAddonListPageSize]{};
    size_t pageCount = 0;
    size_t total = 0;

    if (LittleFS.exists("/addons")) {
        File dir = LittleFS.open("/addons");
        if (!dir || !dir.isDirectory()) return sendError("addon_list_failed");
        uint8_t crcBuf[256];
        for (File file = dir.openNextFile(); file; file = dir.openNextFile()) {
            char slug[41];
            if (file.isDirectory() || !vm::addonSlug(file.name(), slug)) continue;
            if (total++ < offset || pageCount == kAddonListPageSize) continue;
            auto& item = entries[pageCount++];
            strcpy(item.slug, slug);
            item.size = file.size();
            size_t remaining = item.size;
            while (remaining) {
                const size_t n = file.read(crcBuf, remaining < sizeof(crcBuf) ? remaining : sizeof(crcBuf));
                if (!n || n > remaining) return sendError("addon_read_failed");
                item.crc = json_mini::crc32Update(item.crc, crcBuf, n);
                remaining -= n;
            }
        }
    }

    const bool hasMore = (offset < total) && (pageCount < (total - offset));
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_list\",\"offset\":%u,\"total\":%u,"
                  "\"has_more\":%s,\"addons\":[",
                  static_cast<unsigned>(offset),
                  static_cast<unsigned>(total),
                  hasMore ? "true" : "false");

    char escSlug[88]{};
    char crcHex[9]{};
    for (size_t i = 0; i < pageCount; ++i) {
        if (i > 0) Serial.print(',');
        json_mini::jsonEscape(entries[i].slug, escSlug, sizeof(escSlug));
        json_mini::crc32Hex(entries[i].crc, crcHex);
        Serial.printf("{\"slug\":\"%s\",\"ext\":\"%s\",\"size\":%u,\"crc32\":\"%s\"}",
                      escSlug,
                      "kbc",
                      static_cast<unsigned>(entries[i].size),
                      crcHex);
    }
    Serial.print("]}\n");
}

void UsbProvisioner::handleAddonBegin(const char* line) {
    char slug[41];
    if (!json_mini::extractString(line, "slug", slug, sizeof(slug)) || !vm::validSlug(slug)) {
        return sendError("invalid_slug");
    }
    size_t expected = 0;
    const auto* size = json_mini::findKeyValue(line, "size");
    if (size && !json_mini::detail::isJsonNull(size)) {
        if (!json_mini::extractUInt(line, "size", expected) || !expected) return sendError("invalid_size");
        if (expected > vm::kKbcMaxFileSize) return sendError("addon_too_large");
    }
    char ext[8];
    const auto* type = json_mini::findKeyValue(line, "ext");
    if (type && !json_mini::detail::isJsonNull(type) &&
        (!json_mini::extractString(line, "ext", ext, sizeof(ext)) || strcmp(ext, "kbc"))) {
        return sendError(!strcmp(ext, "lua") ? "kbc_required" : "invalid_ext");
    }
    if (!ensureLittleFs()) return sendError("littlefs_mount_failed");
    if (!LittleFS.exists("/addons") && !LittleFS.mkdir("/addons")) return sendError("addon_open_failed");

    char tmp[64];
    vm::addonPath(tmp, slug, "kbc.tmp");
    addonFile_ = LittleFS.open(tmp, FILE_WRITE);
    if (!addonFile_) return sendError("addon_open_failed");
    strcpy(addonSlug_, slug);
    addonBytes_ = 0;
    addonExpectedBytes_ = expected;
    addonCrc_ = 0;
    addonUploadOpen_ = true;
    lastTransferMs_ = millis();
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_begin\",\"slug\":\"%s\",\"ext\":\"kbc\",\"max_chunk\":%u}\n",
                  addonSlug_, static_cast<unsigned>(usb::kMaxChunkBytes));
}

static bool slugMatches(const char* line, const char* expected) {
    char slug[41];
    return !json_mini::findKeyValue(line, "slug") ||
           (json_mini::extractString(line, "slug", slug, sizeof(slug)) && !strcmp(slug, expected));
}

void UsbProvisioner::handleAddonChunk(char* line) {
    if (!addonUploadOpen_) return sendError("no_active_upload");
    if (!slugMatches(line, addonSlug_)) return sendError("slug_mismatch");
    size_t n = 0;
    if (const char* error = usb::readChunk(line, addonBytes_, n)) return sendError(error);
    const auto* raw = reinterpret_cast<const uint8_t*>(line);
    const size_t limit = addonExpectedBytes_ ? addonExpectedBytes_ : vm::kKbcMaxFileSize;
    if (n > limit - addonBytes_) {
        const auto* reason = addonExpectedBytes_ ? "size_mismatch" : "addon_too_large";
        cleanupAddonTmp();
        return sendError(reason);
    }
    if (addonFile_.write(raw, n) != n) {
        cleanupAddonTmp();
        return sendError("addon_write_failed");
    }
    addonBytes_ += n;
    addonCrc_ = json_mini::crc32Update(addonCrc_, raw, n);
    lastTransferMs_ = millis();
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_chunk\",\"bytes\":%u}\n", static_cast<unsigned>(addonBytes_));
}

void UsbProvisioner::handleAddonCommit(const char* line, ToastFn onToast) {
    if (!addonUploadOpen_) return sendError("no_active_upload");
    if (!slugMatches(line, addonSlug_)) return sendError("slug_mismatch");
    auto fail = [&](const char* reason) {
        cleanupAddonTmp();
        sendError(reason);
    };
    if (addonExpectedBytes_ && addonExpectedBytes_ != addonBytes_) return fail("size_mismatch");
    const auto* crc = json_mini::findKeyValue(line, "crc32");
    if (!crc || json_mini::detail::isJsonNull(crc)) return fail("crc32_required");
    char expected[9], actual[9];
    if (!json_mini::extractString(line, "crc32", expected, sizeof(expected)) ||
        !isValidHexLen(expected, 8)) return fail("invalid_crc32");
    json_mini::crc32Hex(addonCrc_, actual);
    if (!equalsIgnoreCase(actual, expected)) return fail("crc32_mismatch");

    addonFile_.close();
    char tmp[64], path[64];
    vm::addonPath(tmp, addonSlug_, "kbc.tmp");
    vm::addonPath(path, addonSlug_);
    if (addonBytes_ < sizeof(vm::KbcHeader)) return fail("invalid_kbc");
    vm::KbcFile image;
    vm::KbcLayout layout;
    if (image.read(tmp) || image.size != addonBytes_ ||
        json_mini::crc32Update(0, image.bytes.get(), image.size) != addonCrc_) return fail("addon_verify_failed");
    if (vm::validateKbc(image.bytes.get(), image.size, layout)) return fail("invalid_kbc");
    vm::KbcHeader header;
    memcpy(&header, image.bytes.get(), sizeof(header));
    if (!vm::hasEntryPoint(header)) return fail("missing_entrypoint");

    // Replace in one LittleFS rename. A failed write, validation or rename
    // must always leave the previously runnable image and KV data intact.
    if (!LittleFS.rename(tmp, path)) return fail("addon_commit_failed");
    addonUploadOpen_ = false;
    AddonsModule::notifyFilesChanged();
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_commit\",\"slug\":\"%s\",\"ext\":\"kbc\","
                  "\"bytes\":%u,\"crc32\":\"%s\"}\n", addonSlug_, static_cast<unsigned>(addonBytes_), actual);
    if (onToast) {
        char msg[40];
        snprintf(msg, sizeof(msg), "Installed %.29s", addonSlug_);
        onToast(msg, ToastTone::Ok);
    }
}

void UsbProvisioner::handleAddonDel(const char* line) {
    char slug[41]{};
    if (!json_mini::extractString(line, "slug", slug, sizeof(slug)) || !vm::validSlug(slug)) {
        sendError("invalid_slug");
        return;
    }
    if (!ensureLittleFs()) {
        sendError("littlefs_mount_failed");
        return;
    }

    if (AddonsModule::isRunning(slug)) return sendError("addon_running");
    static constexpr const char* kExts[] = {"kbc", "kv", "kv.tmp", "kbc.tmp"};
    char path[64]{};
    unsigned removed = 0;
    for (const char* ext : kExts) {
        vm::addonPath(path, slug, ext);
        if (LittleFS.exists(path)) {
            if (!LittleFS.remove(path)) {
                sendError("addon_del_failed");
                return;
            }
            ++removed;
            AddonsModule::notifyFilesChanged();
        }
    }

    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_del\",\"slug\":\"%s\",\"removed\":%u}\n",
                  slug, removed);
}

void UsbProvisioner::handleAddonRun(const char* line, OpenModuleFn onOpenModule) {
    char slug[41]{};
    if (!json_mini::extractString(line, "slug", slug, sizeof(slug)) || !vm::validSlug(slug)) {
        sendError("invalid_slug");
        return;
    }
    if (!ensureLittleFs()) {
        sendError("littlefs_mount_failed");
        return;
    }

    char kbcPath[64]{};
    vm::addonPath(kbcPath, slug);
    File f = LittleFS.open(kbcPath, FILE_READ);
    if (!f || f.isDirectory()) {
        if (f) f.close();
        sendError("addon_not_found");
        return;
    }
    f.close();

    size_t session = 0, breakpoint = 65535;
    if (json_mini::findKeyValue(line, "session") &&
        (!json_mini::extractUInt(line, "session", session) || !session)) return sendError("invalid_session");
    if (json_mini::findKeyValue(line, "breakpoint") &&
        (!session || !json_mini::extractUInt(line, "breakpoint", breakpoint) || breakpoint > 65535)) {
        return sendError("invalid_breakpoint");
    }
    AddonsModule::prepareDebug(session, breakpoint);
    AddonsModule::requestAutoLaunch(slug);
    if (onOpenModule) {
        onOpenModule("addons.list");
    }

    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_run\",\"slug\":\"%s\"}\n", slug);
}

void UsbProvisioner::handleOtaBegin(const char* line, ToastFn onToast) {
    if (!bootHealth().ready) return sendError("ota_unconfirmed");
    const esp_partition_t* part = esp_ota_get_next_update_partition(nullptr);
    if (!part) {
        sendError("no_ota_partition");
        return;
    }

    size_t expectedSize = 0;
    if (!json_mini::extractUInt(line, "size", expectedSize) || expectedSize < kMinOtaBytes) {
        sendError("invalid_ota_size");
        return;
    }
    if (expectedSize > part->size) {
        sendError("ota_too_large");
        return;
    }

    const char* shaVal = json_mini::findKeyValue(line, "sha256");
    if (!shaVal || json_mini::detail::isJsonNull(shaVal)) {
        sendError("sha256_required");
        return;
    }
    char sha[65]{};
    if (!json_mini::extractString(line, "sha256", sha, sizeof(sha)) || !isValidHexLen(sha, 64)) {
        sendError("invalid_sha256");
        return;
    }

    esp_ota_handle_t handle = 0;
    if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) {
        sendError("ota_begin_failed");
        return;
    }

    mbedtls_sha256_init(&otaShaCtx_);
    if (mbedtls_sha256_starts_ret(&otaShaCtx_, 0) != 0) {
        mbedtls_sha256_free(&otaShaCtx_);
        esp_ota_abort(handle);
        sendError("sha256_init_failed");
        return;
    }

    otaPart_ = part;
    otaHandle_ = handle;
    otaBytes_ = 0;
    otaExpectedBytes_ = expectedSize;
    copyLowerHex(sha, otaExpectedSha_, sizeof(otaExpectedSha_));
    lastTransferMs_ = millis();
    otaActive_ = true;

    if (onToast) {
        onToast("USB OTA...", ToastTone::Info);
    }

    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"ota_begin\",\"size\":%u,\"max_chunk\":%u}\n",
                  static_cast<unsigned>(otaExpectedBytes_),
                  static_cast<unsigned>(usb::kMaxChunkBytes));
}

void UsbProvisioner::handleOtaChunk(char* line) {
    if (!otaActive_) return sendError("no_active_ota");
    size_t n = 0;
    if (const char* error = usb::readChunk(line, otaBytes_, n)) return sendError(error);
    const auto* raw = reinterpret_cast<const uint8_t*>(line);
    if (n > otaExpectedBytes_ - otaBytes_) {
        abortOta();
        return sendError("ota_size_overflow");
    }
    if (esp_ota_write(otaHandle_, raw, n) != ESP_OK) {
        abortOta();
        return sendError("ota_write_failed");
    }
    if (mbedtls_sha256_update_ret(&otaShaCtx_, raw, n) != 0) {
        abortOta();
        return sendError("ota_hash_failed");
    }
    otaBytes_ += n;
    lastTransferMs_ = millis();
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"ota_chunk\",\"bytes\":%u}\n", static_cast<unsigned>(otaBytes_));
}

void UsbProvisioner::handleOtaCommit(const char* line, ToastFn onToast) {
    if (!otaActive_) return sendError("no_active_ota");
    const auto fail = [&](const char* reason) {
        abortOta();
        sendError(reason);
    };
    if (otaBytes_ != otaExpectedBytes_) return fail("ota_size_mismatch");
    const auto* sha = json_mini::findKeyValue(line, "sha256");
    if (sha && !json_mini::detail::isJsonNull(sha)) {
        char expected[65];
        if (!json_mini::extractString(line, "sha256", expected, sizeof(expected)) ||
            !isValidHexLen(expected, 64)) return fail("invalid_sha256");
        if (!equalsIgnoreCase(expected, otaExpectedSha_)) return fail("sha256_mismatch");
    }
    uint8_t digest[32];
    if (mbedtls_sha256_finish_ret(&otaShaCtx_, digest)) return fail("ota_hash_failed");
    char actual[65];
    formatHex(digest, actual);
    if (strcmp(actual, otaExpectedSha_)) return fail("sha256_mismatch");
    mbedtls_sha256_free(&otaShaCtx_);

    const auto* part = otaPart_;
    const size_t bytes = otaBytes_;
    // esp_ota_end consumes the handle on both success and failure.
    const esp_err_t endErr = esp_ota_end(otaHandle_);
    resetOtaState();
    if (endErr != ESP_OK) return sendError(endErr == ESP_ERR_OTA_VALIDATE_FAILED ? "ota_invalid_image" : "ota_end_failed");
    if (esp_ota_set_boot_partition(part) != ESP_OK) return sendError("ota_set_boot_failed");
    if (onToast) onToast("Verified - restarting", ToastTone::Ok);
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"ota_commit\",\"bytes\":%u,"
                  "\"sha256\":\"%s\",\"boot_slot\":\"%s\",\"rebooting\":true}\n",
                  static_cast<unsigned>(bytes), actual, part->label);
    Serial.flush();
    delay(150);
    esp_restart();
}

void UsbProvisioner::handleOtaAbort() {
    abortOta();
    Serial.print("{\"v\":1,\"ok\":true,\"op\":\"ota_abort\"}\n");
}

void UsbProvisioner::handleRebootBootloader() {
    abortOta();
    cleanupAddonTmp();
    Serial.print("{\"v\":1,\"ok\":true,\"op\":\"reboot_bootloader\",\"rebooting_bootloader\":true}\n");
    Serial.flush();
    delay(150);
    usb_persist_restart(RESTART_BOOTLOADER);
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
        json_mini::getHwUid(actual);
        if (!json_mini::extractString(line, "target", expected, sizeof(expected)) ||
            !equalsIgnoreCase(actual, expected)) return sendError("wrong_device");
    }
    if (otaActive_ && strcmp(op, "hello") && strcmp(op, "ota_chunk") && strcmp(op, "ota_commit") &&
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
        if (addonUploadOpen_ && !slugMatches(line, addonSlug_)) return sendError("slug_mismatch");
        cleanupAddonTmp();
        Serial.print("{\"v\":1,\"ok\":true,\"op\":\"addon_abort\"}\n");
    } else if (strcmp(op, "addon_del") == 0) {
        handleAddonDel(line);
    } else if (strcmp(op, "debug") == 0) {
        AddonsModule::handleDebug(line);
    } else if (strcmp(op, "addon_run") == 0) {
        handleAddonRun(line, onOpenModule);
    } else if (strcmp(op, "ota_begin") == 0) {
        handleOtaBegin(line, onToast);
    } else if (strcmp(op, "ota_chunk") == 0) {
        handleOtaChunk(line);
    } else if (strcmp(op, "ota_commit") == 0) {
        handleOtaCommit(line, onToast);
    } else if (strcmp(op, "ota_abort") == 0) {
        handleOtaAbort();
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
