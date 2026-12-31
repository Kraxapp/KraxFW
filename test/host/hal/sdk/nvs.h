#pragma once

#include <cassert>
#include <cstdint>
#include <cstring>
#include <esp_system.h>
#include <vector>

using nvs_handle_t = unsigned;
inline constexpr int NVS_READONLY = 0, NVS_READWRITE = 1;
inline constexpr esp_err_t ESP_ERR_NVS_NOT_FOUND = 1, ESP_ERR_NVS_NOT_ENOUGH_SPACE = 2,
                           ESP_ERR_NVS_INVALID_LENGTH = 3;

namespace fake {
// Single open handle, in-memory test records only. Commit failures never publish pending data.
struct Nvs {
    std::vector<uint8_t> saved, staged;
    esp_err_t open = ESP_OK, get = ESP_OK, set = ESP_OK, commit = ESP_OK;
    unsigned writes = 0;
    bool active = false;
};
inline Nvs nvs;
}

inline esp_err_t nvs_open(const char*, int mode, nvs_handle_t* handle) {
    assert(!fake::nvs.active);
    if (fake::nvs.open != ESP_OK) return fake::nvs.open;
    *handle = mode + 1;
    fake::nvs.active = true;
    return ESP_OK;
}
inline void nvs_close(nvs_handle_t) {
    assert(fake::nvs.active);
    fake::nvs.staged.clear();
    fake::nvs.active = false;
}
inline esp_err_t nvs_get_blob(nvs_handle_t handle, const char*, void* data, size_t* length) {
    const auto& nvs = fake::nvs;
    assert(nvs.active && handle == NVS_READONLY + 1);
    if (nvs.get != ESP_OK) return nvs.get;
    if (nvs.saved.empty()) return ESP_ERR_NVS_NOT_FOUND;
    if (*length < nvs.saved.size()) return ESP_ERR_NVS_INVALID_LENGTH;
    *length = nvs.saved.size();
    memcpy(data, nvs.saved.data(), *length);
    return ESP_OK;
}
inline esp_err_t nvs_set_blob(nvs_handle_t handle, const char*, const void* data, size_t length) {
    auto& nvs = fake::nvs;
    assert(nvs.active && handle == NVS_READWRITE + 1);
    ++nvs.writes;
    if (nvs.set != ESP_OK) return nvs.set;
    const auto* bytes = static_cast<const uint8_t*>(data);
    nvs.staged.assign(bytes, bytes + length);
    return ESP_OK;
}
inline esp_err_t nvs_commit(nvs_handle_t handle) {
    auto& nvs = fake::nvs;
    assert(nvs.active && handle == NVS_READWRITE + 1 && !nvs.staged.empty());
    if (nvs.commit != ESP_OK) return nvs.commit;
    nvs.saved = nvs.staged;
    return ESP_OK;
}
