#pragma once
#include <cstddef>
#include <cstdint>

using esp_err_t = int;
using esp_ota_handle_t = unsigned;
struct esp_partition_t {
    const char* label;
    uint32_t size;
    uint32_t address = 0;
};
constexpr size_t OTA_WITH_SEQUENTIAL_WRITES = 0xfffffffeu;
constexpr int ESP_OK = 0;
constexpr int ESP_ERR_OTA_VALIDATE_FAILED = 2;
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*);
esp_err_t esp_ota_begin(const esp_partition_t*, size_t, esp_ota_handle_t*);
esp_err_t esp_ota_abort(esp_ota_handle_t);
esp_err_t esp_ota_write(esp_ota_handle_t, const void*, size_t);
esp_err_t esp_ota_end(esp_ota_handle_t);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t*);
constexpr int ESP_ERR_NOT_FOUND = 3;
enum esp_ota_img_states_t {
    ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID, ESP_OTA_IMG_INVALID,
    ESP_OTA_IMG_ABORTED, ESP_OTA_IMG_UNDEFINED
};
struct esp_app_desc_t { uint8_t app_elf_sha256[32]; };
const esp_partition_t* esp_ota_get_running_partition();
const esp_partition_t* esp_ota_get_boot_partition();
const esp_partition_t* esp_ota_get_last_invalid_partition();
const esp_app_desc_t* esp_ota_get_app_description();
esp_err_t esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t*);
esp_err_t esp_ota_mark_app_valid_cancel_rollback();
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot();
