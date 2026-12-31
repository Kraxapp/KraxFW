#include "AddonsModule.hpp"
#include "core/JsonMini.hpp"
#include "vm/AddonPaths.hpp"
#include <Arduino.h>
#include <cstdio>
#include <cstring>

namespace krax {

AddonsModule::LaunchRequest AddonsModule::next_{};

void AddonsModule::handleDebug(const char* line) {
    size_t session = 0, slot = 0;
    char command[20]{};
    json_mini::extractUInt(line, "session", session);
    if (!json_mini::extractString(line, "cmd", command, sizeof(command)) ||
        (strcmp(command, "status") && strcmp(command, "local") && strcmp(command, "global") &&
         strcmp(command, "pause") && strcmp(command, "stop") && strcmp(command, "step") &&
         strcmp(command, "continue"))) {
        Serial.println(R"({"v":1,"op":"debug","ok":false,"error":"invalid_debug_command"})");
        return;
    }
    auto* active = runningVm();
    if (!session || !active || active->debug.session != session) {
        Serial.println("{\"v\":1,\"ok\":false,\"error\":\"debug_inactive\"}");
        return;
    }
    auto& d = active->debug;
    d.lastPoll = millis();
    if (!strcmp(command, "stop")) active->requestStop();
    else if (!strcmp(command, "pause")) { d.from = d.until = 0; d.step = true; }
    else if (!strcmp(command, "step") || !strcmp(command, "continue")) {
        if (d.paused) {
            size_t from = 0, until = 0;
            json_mini::extractUInt(line, "from", from);
            json_mini::extractUInt(line, "until", until);
            d.from = from <= d.pc ? static_cast<uint16_t>(from) : 0;
            d.until = until <= vm::kKbcMaxFileSize ? static_cast<uint16_t>(until) : 0;
            d.step = !strcmp(command, "step");
            d.resume = true;
        }
    }
    char value[64]{}, escaped[160]{}, error[100]{};
    if (json_mini::extractUInt(line, "slot", slot) && slot < 256)
        active->readDebugSlot(!strcmp(command, "local"), static_cast<uint16_t>(slot), value, sizeof(value));
    json_mini::jsonEscape(value, escaped, sizeof(escaped));
    json_mini::jsonEscape(active->errorMsg(), error, sizeof(error));
    Serial.printf("{\"v\":1,\"op\":\"debug\",\"ok\":true,\"session\":%lu,\"pc\":%u,\"paused\":%s,\"value\":\"%s\",\"fault\":\"%s\"}\n",
        static_cast<unsigned long>(session), d.pc, d.paused && !d.resume ? "true" : "false", escaped, error);
}

bool AddonsModule::isRunning(const char* slug) {
    const auto* active = runningVm();
    return active && slug && !strcmp(active->slug(), slug);
}

bool AddonsModule::isPaused() {
    const auto* active = runningVm();
    return active && active->debug.paused;
}

bool AddonsModule::notifyInstalled(const char* slug, const uint8_t* bytes, size_t size) {
    notifyFilesChanged();
    if (!isRunning(slug)) return false;
    // Keep the user's session alive. The file may have changed without
    // changing the slug or even the byte count.
    mounted_->reloadPending_ = !mounted_->vm_->matchesImage(bytes, size);
    return mounted_->reloadPending_;
}

void AddonsModule::requestAutoLaunch(const char* slug, uint32_t session, uint16_t breakpoint) {
    next_ = {};
    if (!vm::validSlug(slug)) return;
    strcpy(next_.slug, slug);
    next_.session = session;
    next_.breakpoint = breakpoint;
}

void AddonsModule::tryAutoLaunch(ui::UiHost& host) {
    if (!next_.slug[0]) return;
    const auto target = next_;
    next_ = {};

    if (view_ == View::Running) stopVm(host, false);
    if (filesChanged_) scanLittleFs(host);
    for (size_t i = 0; i < count_; ++i) {
        if (!strcmp(files_[i].slug, target.slug)) {
            list_.configure(static_cast<uint16_t>(count_), host.profile().visibleRows, static_cast<uint16_t>(i));
            break;
        }
    }
    // A USB launch can target an item outside the currently cached page.
    launchVm(host, target.slug, target.session, target.breakpoint);
}

} // namespace krax
