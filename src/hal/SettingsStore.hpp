#pragma once

#include "core/SettingsCodec.hpp"
#include "core/Types.hpp"

namespace krax {

// Versioned, checksum-guarded NVS persistence layer (shared firmware namespace).
class SettingsStore {
public:
    Result<AppConfig> load();
    // An unreadable record is preserved until the user explicitly resets it.
    Error loadError() const { return loadError_; }
    Error save(const AppConfig& cfg);
    Error resetDefaults(AppConfig& out);

private:
    Result<AppConfig> readRecord();
    Error persist(const AppConfig& cfg);
    Error loadError_ = Error::None;
    settings::Record saved_{};
    bool hasSaved_ = false;
};

} // namespace krax
