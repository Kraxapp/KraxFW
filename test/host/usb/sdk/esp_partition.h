#pragma once
constexpr int ESP_PARTITION_TYPE_DATA = 1, ESP_PARTITION_SUBTYPE_DATA_SPIFFS = 2;
inline const esp_partition_t* esp_partition_find_first(int, int, const char* label) {
    const auto& part = fake::flash.volume;
    return !label || !std::strcmp(label, part.label) ? &part : nullptr;
}
inline int esp_partition_read(const esp_partition_t*, size_t offset, void* out, size_t count) {
    const auto& disk = fake::flash;
    if (!disk.readable || offset + count > disk.raw.size()) return -1;
    std::memcpy(out, disk.raw.data() + offset, count);
    return ESP_OK;
}
