#pragma once

#include "Config.hpp"
#include "Types.hpp"
#include <cstring>

namespace krax::settings {

inline uint32_t checksum(const void* data, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; ++i) h = (h ^ bytes[i]) * 16777619u;
    return h;
}

// cfg_v1 is a little-endian wire record. Keep the historical padding at
// offset 3, independent of compiler padding and native bool representation.
struct Record {
    uint32_t magic;
    uint8_t fields[20];
    uint32_t sum;
};
static_assert(sizeof(Record) == 28 && AppConfig::kSchemaVersion == 4, "Review settings migration");

inline Record encode(AppConfig cfg, uint32_t magic) {
    cfg.sanitize();
    Record record{};
    record.magic = magic;
    auto& p = record.fields;
    p[0] = static_cast<uint8_t>(cfg.version);
    p[2] = cfg.brightness;
    p[4] = static_cast<uint8_t>(cfg.dimTimeoutSec);
    p[5] = static_cast<uint8_t>(cfg.dimTimeoutSec >> 8);
    p[6] = cfg.themeIndex;
    p[7] = cfg.showHeapHud;
    p[8] = cfg.keyLegendNav;
    p[9] = cfg.remoteProfile;
    p[10] = cfg.pointerSpeed;
    memcpy(p + 11, cfg.favorites, sizeof(cfg.favorites));
    p[19] = cfg.homeStyle;
    record.sum = checksum(p, sizeof(p));
    return record;
}

inline Result<AppConfig> decode(const Record& record, size_t length, uint32_t magic) {
    const auto& p = record.fields;
    const bool v2 = length == 20 && p[0] == 2;
    const bool current = length == sizeof(record) && (p[0] == 3 || p[0] == AppConfig::kSchemaVersion);
    if ((!v2 && !current) || record.magic != magic || p[1] || p[7] > 1 || p[8] > 1) {
        return Result<AppConfig>::failure(Error::CorruptData);
    }
    uint32_t stored = record.sum;
    if (v2) memcpy(&stored, p + 12, sizeof(stored));
    if (stored != checksum(p, v2 ? 10 : sizeof(p))) return Result<AppConfig>::failure(Error::CorruptData);
    AppConfig cfg{};
    cfg.brightness = p[2];
    cfg.dimTimeoutSec = static_cast<uint16_t>(p[4] | (p[5] << 8));
    cfg.themeIndex = p[6];
    cfg.showHeapHud = p[7] != 0;
    cfg.keyLegendNav = p[8] != 0;
    if (!v2) {
        cfg.remoteProfile = p[9];
        cfg.pointerSpeed = p[10];
        memcpy(cfg.favorites, p + 11, sizeof(cfg.favorites));
        if (p[0] >= 4) cfg.homeStyle = p[19];
    }
    cfg.sanitize();
    return Result<AppConfig>::success(cfg);
}

class PendingSave {
public:
    void schedule(uint32_t now) {
        pending_ = true;
        due_ = now + 1500u;
    }
    bool pending() const { return pending_; }
    bool due(uint32_t now) const { return pending_ && static_cast<int32_t>(now - due_) >= 0; }
    bool failed() const { return retryDelay_ != 0; }
    void complete(uint32_t now, bool ok) {
        pending_ = !ok;
        retryDelay_ = ok ? 0u : (retryDelay_ == 0 ? 5000u : retryDelay_ >= 30000u ? 60000u : retryDelay_ * 2u);
        due_ = now + retryDelay_;
    }

private:
    uint32_t due_ = 0;
    uint32_t retryDelay_ = 0;
    bool pending_ = false;
};

} // namespace krax::settings
