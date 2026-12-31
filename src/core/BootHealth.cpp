#include "BootHealth.hpp"
#include "Logger.hpp"
#include "Hex.hpp"
#include <esp_ota_ops.h>
#include <esp_system.h>

// Override the Arduino core's weak C hook. Its default confirms a pending
// image in initArduino(), before setup() or any driver has run.
extern "C" bool verifyRollbackLater() { return true; }

namespace krax {
namespace {
BootHealth health;

const char* reasonLabel(esp_reset_reason_t reason) {
    switch (reason) {
        case ESP_RST_POWERON: return "power-on";
        case ESP_RST_EXT: return "external";
        case ESP_RST_SW: return "software";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "interrupt WDT";
        case ESP_RST_TASK_WDT: return "task WDT";
        case ESP_RST_WDT: return "watchdog";
        case ESP_RST_DEEPSLEEP: return "deep sleep";
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_SDIO: return "SDIO";
        default: return "unknown";
    }
}

bool readImageState(const esp_partition_t* running, bool confirming = false) {
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    health.imageState = "unreadable";
    health.pending = false;
    if (!running) return false;
    const auto error = esp_ota_get_state_partition(running, &state);
    if (error != ESP_OK && error != ESP_ERR_NOT_FOUND) return false;
    switch (state) {
        case ESP_OTA_IMG_PENDING_VERIFY:
            health.imageState = "pending";
            health.pending = true;
            break;
        case ESP_OTA_IMG_NEW: health.imageState = "new"; break;
        case ESP_OTA_IMG_VALID:
            health.imageState = "valid";
            return error == ESP_OK;
        case ESP_OTA_IMG_INVALID: health.imageState = "invalid"; break;
        case ESP_OTA_IMG_ABORTED: health.imageState = "aborted"; break;
        case ESP_OTA_IMG_UNDEFINED:
            // First serial installation may not have an OTA entry yet.
            health.imageState = "untracked";
            return !confirming;
        default: break;
    }
    return false;
}
} // namespace

const BootHealth& bootHealth() { return health; }

bool finishStartup(bool kernelReady) {
    health = BootHealth{};
    const auto* running = esp_ota_get_running_partition();
    const auto* boot = esp_ota_get_boot_partition();
    const auto* next = esp_ota_get_next_update_partition(nullptr);
    const auto* invalid = esp_ota_get_last_invalid_partition();
    health.runningSlot = running ? running->label : "";
    health.bootSlot = boot ? boot->label : "";
    health.lastInvalidSlot = invalid ? invalid->label : "";
    health.updateCapacity = next ? next->size : 0;
    // The SDK's formatted log helper returns only 16 hex characters on
    // this target. The image descriptor contains all 32 digest bytes.
    if (const auto* app = esp_ota_get_app_description()) formatHex(app->app_elf_sha256, health.elfSha256);
    health.resetReason = reasonLabel(esp_reset_reason());
    bool valid = readImageState(running);
    const bool expectedSlot = running && boot && running->address == boot->address;
    if (health.pending) {
        if (!kernelReady) {
            // The IDF checks for a bootable fallback before invalidating us.
            const auto err = esp_ota_mark_app_invalid_rollback_and_reboot();
            KRAX_LOGE("BOOT", "No fallback (%d)", static_cast<int>(err));
            return false;
        }
        // Confirm only the image that the bootloader actually selected.
        if (!expectedSlot) {
            KRAX_LOGE("BOOT", "Pending image does not match boot slot");
            return false;
        }
        const auto err = esp_ota_mark_app_valid_cancel_rollback();
        if (err != ESP_OK) {
            KRAX_LOGE("BOOT", "OTA confirmation failed (%d)", static_cast<int>(err));
            return false;
        }
        valid = readImageState(running, true);
        health.confirmedNow = valid;
    }
    health.ready = kernelReady && valid && expectedSlot;
    KRAX_LOGI("BOOT", "Running %s (%s), reset %s", health.runningSlot, health.imageState, health.resetReason);
    return health.ready;
}
} // namespace krax
