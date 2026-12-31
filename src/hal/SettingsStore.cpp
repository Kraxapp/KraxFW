#include "SettingsStore.hpp"
#include "BoardConfig.hpp"
#include "core/Logger.hpp"
#include <nvs.h>

namespace krax {

namespace {
constexpr const char* kNamespace = FirmwareInfo::kStorageNamespace;
constexpr const char* kKeyBlob = "cfg_v1";
} // namespace

Result<AppConfig> SettingsStore::load() {
    hasSaved_ = false;
    const auto result = readRecord();
    loadError_ = result.err;
    return result;
}

Result<AppConfig> SettingsStore::readRecord() {
    // The Arduino core initializes NVS. Never erase other namespaces on an open failure.
    nvs_handle_t handle = 0;
    const esp_err_t openErr = nvs_open(kNamespace, NVS_READONLY, &handle);
    if (openErr == ESP_ERR_NVS_NOT_FOUND) return Result<AppConfig>::success({});
    if (openErr != ESP_OK) return Result<AppConfig>::failure(Error::NotReady);

    settings::Record record{};
    size_t len = sizeof(record);
    const esp_err_t err = nvs_get_blob(handle, kKeyBlob, &record, &len);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return Result<AppConfig>::success({});
    if (err != ESP_OK) return Result<AppConfig>::failure(Error::CorruptData);
    const auto decoded = settings::decode(record, len, FirmwareInfo::kBuildMagic);
    if (decoded.ok() && len == sizeof(record)) {
        saved_ = record;
        hasSaved_ = true;
    }
    return decoded;
}

Error SettingsStore::save(const AppConfig& cfg) {
    return loadError_ == Error::None ? persist(cfg) : loadError_;
}

Error SettingsStore::persist(const AppConfig& cfg) {
    const auto record = settings::encode(cfg, FirmwareInfo::kBuildMagic);
    if (hasSaved_ && !memcmp(&saved_, &record, sizeof(record))) return Error::None;
    nvs_handle_t handle = 0;
    if (nvs_open(kNamespace, NVS_READWRITE, &handle) != ESP_OK) return Error::NotReady;
    esp_err_t err = nvs_set_blob(handle, kKeyBlob, &record, sizeof(record));
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err == ESP_OK) {
        saved_ = record;
        hasSaved_ = true;
        return Error::None;
    }
    hasSaved_ = false;
    KRAX_LOGE("NVS", "Save failed err=%d", static_cast<int>(err));
    return err == ESP_ERR_NVS_NOT_ENOUGH_SPACE ? Error::NoSpace : Error::BusError;
}

Error SettingsStore::resetDefaults(AppConfig& out) {
    const AppConfig defaults{};
    const auto err = persist(defaults);
    if (err == Error::None) {
        loadError_ = Error::None;
        out = defaults;
    }
    return err;
}

} // namespace krax
