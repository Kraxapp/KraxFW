#pragma once
#include <cstdint>
#include <string>

namespace krax {
struct AddonsModule {
    static inline std::string active;
    static inline unsigned changes = 0;
    static bool isPaused() { return false; }
    static bool isRunning(const char* slug) { return active == slug; }
    static void notifyFilesChanged() { ++changes; }
    static bool updatePending() { return false; }
    static bool notifyInstalled(const char*, const uint8_t*, size_t) { notifyFilesChanged(); return false; }
    static void handleDebug(const char*) {}
    static void requestAutoLaunch(const char* slug, uint32_t, uint16_t) { active = slug; }
};
} // namespace krax
