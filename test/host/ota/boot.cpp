#include "core/BootHealth.hpp"
#include "core/Logger.hpp"
#include <esp_ota_ops.h>
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace krax;
extern "C" bool verifyRollbackLater();
static esp_partition_t app0{"app0", 0x300000, 0x10000};
static esp_partition_t app1{"app1", 0x300000, 0x310000};
static const esp_partition_t* nextBoot;
static esp_ota_img_states_t state;
static int readError, confirmError, confirmations, rollbacks;
static bool loseEntry;
void krax::Logger::log(LogLevel, const char*, const char*, ...) {}
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) { return &app0; }
const esp_partition_t* esp_ota_get_running_partition() { return &app1; }
const esp_partition_t* esp_ota_get_boot_partition() { return nextBoot; }
const esp_partition_t* esp_ota_get_last_invalid_partition() { return nullptr; }
const esp_app_desc_t* esp_ota_get_app_description() {
    static const esp_app_desc_t desc{{0x4b, 0x01, 0xf0}};
    return &desc;
}
int esp_ota_get_state_partition(const esp_partition_t* part, esp_ota_img_states_t* result) {
    assert(part == &app1);
    if (!readError) *result = state;
    return readError;
}
int esp_ota_mark_app_valid_cancel_rollback() {
    assert(state == ESP_OTA_IMG_PENDING_VERIFY);
    confirmations++;
    if (loseEntry) readError = ESP_ERR_NOT_FOUND;
    if (!confirmError) state = ESP_OTA_IMG_VALID;
    return confirmError;
}
int esp_ota_mark_app_invalid_rollback_and_reboot() {
    assert(state == ESP_OTA_IMG_PENDING_VERIFY);
    rollbacks++;
    return -1; // No fallback available in this test.
}

int main() {
    assert(verifyRollbackLater());
    nextBoot = &app1;
    state = ESP_OTA_IMG_UNDEFINED;
    assert(finishStartup(true));
    assert(!strcmp(bootHealth().imageState, "untracked"));
    assert(!finishStartup(false));
    readError = ESP_ERR_NOT_FOUND;
    assert(finishStartup(true));
    readError = -1;
    assert(!finishStartup(true));
    assert(!strcmp(bootHealth().imageState, "unreadable"));
    readError = 0;
    state = ESP_OTA_IMG_NEW;
    assert(!finishStartup(true));
    state = ESP_OTA_IMG_ABORTED;
    assert(!finishStartup(true));
    state = ESP_OTA_IMG_INVALID;
    assert(!finishStartup(true));
    assert(!confirmations && !rollbacks);

    state = ESP_OTA_IMG_PENDING_VERIFY;
    assert(!finishStartup(false) && !bootHealth().ready);
    assert(!confirmations && rollbacks == 1);
    nextBoot = nullptr;
    assert(!finishStartup(true) && !bootHealth().confirmedNow);
    nextBoot = &app0;
    assert(!finishStartup(true) && !bootHealth().confirmedNow && !confirmations);
    nextBoot = &app1;
    confirmError = -1;
    assert(!finishStartup(true) && bootHealth().pending);
    assert(confirmations == 1);
    confirmError = 0;
    loseEntry = true;
    assert(!finishStartup(true) && !bootHealth().ready);
    assert(!bootHealth().confirmedNow);
    loseEntry = false;
    readError = 0;
    state = ESP_OTA_IMG_PENDING_VERIFY;
    assert(finishStartup(true) && !bootHealth().pending);
    assert(!strcmp(bootHealth().imageState, "valid") && bootHealth().confirmedNow);
    assert(strlen(bootHealth().elfSha256) == 64 && !strncmp(bootHealth().elfSha256, "4b01f0", 6));
    assert(finishStartup(true) && !bootHealth().confirmedNow);
    nextBoot = &app0;
    assert(!finishStartup(true));
    nextBoot = nullptr;
    assert(!finishStartup(true));
    assert(confirmations == 3 && rollbacks == 1);
    puts("First boot, confirmation, reset protection and slot checks passed.");
}
