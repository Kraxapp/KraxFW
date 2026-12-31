#pragma once
#include "hal/WifiCredsStore.hpp"

namespace krax {
enum class AppMode { Offline, Online };
enum class NetState { OfflineMode, Disconnected, Connecting, Connected, WpsListening, WpsFailed };
struct OfflineNetwork {
    template<class T> void begin(T&) {}
    void tick(uint32_t) {}
    bool takeStateChanged() { return false; }
    bool isConnected() const { return false; }
    bool isOnlineMode() const { return false; }
    const char* currentSsid() const { return ""; }
    const char* currentIp() const { return ""; }
    const char* statusText() const { return "offline"; }
    uint8_t lastDisconnectReason() const { return 0; }
    uint8_t savedCount() const { return 0; }
    NetState state() const { return NetState::OfflineMode; }
    Error lastSaveError() const { return Error::NotReady; }
    bool connectManual(const char*, const char*, bool) { return false; }
    Error forgetNetwork(const char*) { return Error::NotReady; }
    void setMode(AppMode) {}
};
} // namespace krax
