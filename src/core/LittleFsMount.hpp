#pragma once

#include <LittleFS.h>
extern "C" {
#include <esp_littlefs.h>
#include <esp_partition.h>
}

namespace krax {

inline constexpr char kLittleFsRoot[] = "/littlefs";

// A failed mount is NOT evidence that the volume is empty. Only initialize
// a completely erased KraxFW partition. Leave unknown or damaged media alone.
inline bool littleFsPartitionErased(const esp_partition_t* partition) {
    if (!partition || !partition->size) return false;
    uint8_t bytes[256];
    for (size_t pos = 0; pos < partition->size; pos += sizeof(bytes)) {
        const size_t left = partition->size - pos;
        const size_t n = left < sizeof(bytes) ? left : sizeof(bytes);
        if (esp_partition_read(partition, pos, bytes, n) != ESP_OK) return false;
        for (size_t i = 0; i < n; ++i) {
            if (bytes[i] != 0xff) return false;
        }
        if ((pos & 0xFFFFu) == 0) delay(1);
    }
    return true;
}

inline bool ensureLittleFsMounted(bool initializeIfBlank = true) {
    static const esp_partition_t* volume = nullptr;
    if (volume && esp_littlefs_mounted(volume->label)) return true;

    const auto find = [](const char* label) {
        return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, label);
    };
    volume = find("littlefs");
    const bool native = volume != nullptr;
    if (!volume) volume = find("spiffs");
    if (!volume) volume = find(nullptr);
    if (!volume || !volume->label[0]) return false;
    if (LittleFS.begin(false, kLittleFsRoot, 10, volume->label)) return true;
    if (!native || !initializeIfBlank || !littleFsPartitionErased(volume)) return false;
    return LittleFS.format() && LittleFS.begin(false, kLittleFsRoot, 10, volume->label);
}

} // namespace krax
