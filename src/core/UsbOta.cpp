#include "UsbProvisioner.hpp"
#include "core/FirmwareImage.hpp"
#include <Arduino.h>
#include <esp32-hal-tinyusb.h>
#include <esp_system.h>
#include <cstring>

namespace krax {
namespace {
const char* updateMessage(const char* error) {
    if (!strcmp(error, "ota_wrong_board")) return "Wrong board - update stopped";
    if (!strcmp(error, "ota_wrong_build") || !strcmp(error, "ota_wrong_version")) return "Build mismatch";
    if (!strcmp(error, "sha256_mismatch") || !strcmp(error, "invalid_sha256")) return "Checksum mismatch";
    if (!strcmp(error, "ota_size_mismatch") || !strcmp(error, "ota_size_overflow")) return "Wrong update size";
    if (!strcmp(error, "ota_write_failed") || !strcmp(error, "ota_begin_failed")) return "Flash write failed";
    if (!strcmp(error, "ota_set_boot_failed")) return "Cannot switch boot slot";
    if (!strcmp(error, "ota_invalid_image") || !strcmp(error, "ota_missing_descriptor") ||
        !strcmp(error, "ota_unknown_format")) return "Incompatible firmware";
    if (!strcmp(error, "ota_unconfirmed")) return "Check boot status - I then 4";
    return "Update failed - check USB";
}
} // namespace

void UsbProvisioner::reportOtaError(const char* error, ToastFn onToast) const {
    sendError(error);
    if (onToast) onToast(updateMessage(error), ToastTone::Err);
}

void UsbProvisioner::handleOtaBegin(const char* line, ToastFn onToast) {
    size_t size = 0;
    if (!json_mini::extractUInt(line, "size", size)) return sendError("invalid_ota_size");
    const auto* shaValue = json_mini::findKeyValue(line, "sha256");
    if (!shaValue || json_mini::detail::isJsonNull(shaValue)) return sendError("sha256_required");
    char sha[65];
    if (!json_mini::extractString(line, "sha256", sha, sizeof(sha))) return sendError("invalid_sha256");
    char version[sizeof(firmware::Descriptor::version)], elf[65];
    const bool bound = json_mini::findKeyValue(line, "fw_version") || json_mini::findKeyValue(line, "elf_sha256");
    if (bound && (!json_mini::extractString(line, "fw_version", version, sizeof(version)) ||
                  !json_mini::extractString(line, "elf_sha256", elf, sizeof(elf)))) {
        return sendError("invalid_ota_identity");
    }
    const char* error = ota_.begin(size, sha, bound ? version : nullptr, bound ? elf : nullptr);
    if (error) return reportOtaError(error, onToast);
    lastTransferMs_ = millis();
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"ota_begin\",\"size\":%u,\"max_chunk\":%u,\"bound\":%s}\n",
                  static_cast<unsigned>(size), static_cast<unsigned>(usb::kMaxChunkBytes), bound ? "true" : "false");
}

void UsbProvisioner::handleOtaChunk(char* line, ToastFn onToast) {
    if (!ota_.active()) return sendError("no_active_ota");
    size_t n = 0;
    if (const char* error = usb::readChunk(line, ota_.received(), n)) return sendError(error);
    if (const char* error = ota_.append(reinterpret_cast<const uint8_t*>(line), n)) {
        return reportOtaError(error, onToast);
    }
    lastTransferMs_ = millis();
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"ota_chunk\",\"bytes\":%u}\n", static_cast<unsigned>(ota_.received()));
}

void UsbProvisioner::handleOtaCommit(const char* line, ToastFn onToast) {
    if (!ota_.active()) return sendError("no_active_ota");
    const auto* value = json_mini::findKeyValue(line, "sha256");
    const bool hasSha = value && !json_mini::detail::isJsonNull(value);
    char sha[65];
    if (hasSha && !json_mini::extractString(line, "sha256", sha, sizeof(sha))) {
        ota_.cancel();
        return reportOtaError("invalid_sha256", onToast);
    }
    OtaSession::Receipt receipt;
    if (const char* error = ota_.finish(hasSha ? sha : nullptr, receipt)) {
        return reportOtaError(error, onToast);
    }
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"ota_commit\",\"bytes\":%u,"
                  "\"sha256\":\"%s\",\"boot_slot\":\"%s\",\"rebooting\":true}\n",
                  static_cast<unsigned>(receipt.bytes), receipt.sha256, receipt.bootSlot);
    Serial.flush();
    delay(150);
    esp_restart();
}

void UsbProvisioner::handleOtaAbort(ToastFn onToast) {
    if (ota_.active()) {
        ota_.cancel();
        if (onToast) onToast("Update cancelled", ToastTone::Info);
    }
    Serial.print("{\"v\":1,\"ok\":true,\"op\":\"ota_abort\"}\n");
}

void UsbProvisioner::handleRebootBootloader() {
    ota_.cancel();
    cleanupAddonTmp();
    Serial.print("{\"v\":1,\"ok\":true,\"op\":\"reboot_bootloader\",\"rebooting_bootloader\":true}\n");
    Serial.flush();
    delay(150);
    usb_persist_restart(RESTART_BOOTLOADER);
}

} // namespace krax
