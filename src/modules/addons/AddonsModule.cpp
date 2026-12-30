#include "AddonsModule.hpp"
#include "core/LittleFsMount.hpp"
#include "core/JsonMini.hpp"
#include "core/Utf8.hpp"
#include "vm/KbcFile.hpp"
#include "vm/AddonPaths.hpp"
#include "hal/BoardPins.hpp"
#include "services/ServiceHub.hpp"
#include "ui/Layout.hpp"
#include <Arduino.h>
#include <LittleFS.h>
#include <cstdio>
#include <cstring>
#include <new>

namespace krax {

char AddonsModule::s_autoSlug[41]{};
vm::KraxVm* AddonsModule::s_activeVm_ = nullptr;
uint32_t AddonsModule::s_pendingSession_ = 0;
uint16_t AddonsModule::s_pendingBreakpoint_ = 0xffff;

void AddonsModule::prepareDebug(uint32_t session, uint16_t breakpoint) {
    s_pendingSession_ = session;
    s_pendingBreakpoint_ = breakpoint;
}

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
    if (!session || !s_activeVm_ || s_activeVm_->debug.session != session) {
        Serial.println("{\"v\":1,\"ok\":false,\"error\":\"debug_inactive\"}");
        return;
    }
    auto& d = s_activeVm_->debug;
    d.lastPoll = millis();
    if (!strcmp(command, "stop")) s_activeVm_->requestStop();
    else if (!strcmp(command, "pause")) { d.from = d.until = 0; d.step = true; }
    else if (!strcmp(command, "step") || !strcmp(command, "continue")) {
        if (d.paused) {
            size_t from = 0, until = 0;
            json_mini::extractUInt(line, "from", from);
            json_mini::extractUInt(line, "until", until);
            d.from = from <= d.pc ? from : 0;
            d.until = until <= 32768 ? until : 0;
            d.step = !strcmp(command, "step");
            d.resume = true;
        }
    }
    char value[64]{}, escaped[160]{}, error[100]{};
    if (json_mini::extractUInt(line, "slot", slot) && slot < 256)
        s_activeVm_->readDebugSlot(!strcmp(command, "local"), slot, value, sizeof(value));
    json_mini::jsonEscape(value, escaped, sizeof(escaped));
    json_mini::jsonEscape(s_activeVm_->errorMsg(), error, sizeof(error));
    Serial.printf("{\"v\":1,\"op\":\"debug\",\"ok\":true,\"session\":%lu,\"pc\":%u,\"paused\":%s,\"value\":\"%s\",\"fault\":\"%s\"}\n",
        static_cast<unsigned long>(session), d.pc, d.paused && !d.resume ? "true" : "false", escaped, error);
}

namespace {

constexpr ui::KeyHint kEmptyHints[] = {
    {"R",   "Refresh"},
    {"Esc", "Back"},
};

constexpr ui::KeyHint kListKbcHints[] = {
    {"Ent", "Run"},
    {"Tab", "Info"},
    {"Esc", "Back"},
};

constexpr ui::KeyHint kInspectKbcHints[] = {
    {"Ent", "Run"},
    {"X",   "Del"},
    {"Esc", "Back"},
};

constexpr ui::KeyHint kConfirmDelHints[] = {
    {"Ent", "Delete"},
    {"Esc", "Cancel"},
};

constexpr ui::KeyHint kRunDefaultHints[] = {
    {"G0",  "Stop"},
    {"Esc", "Hold Exit"},
};

void formatPermSummary(uint16_t mask, char* out, size_t maxLen) {
    if (!out || maxLen == 0) return;
    struct PermName {
        uint16_t bit;
        const char* label;
    };
    static constexpr PermName kNames[] = {
        {vm::KbcPerm::Storage, "KV"},
        {vm::KbcPerm::Led,     "LED"},
        {vm::KbcPerm::Audio,   "AUD"},
        {vm::KbcPerm::Mic,     "MIC"},
        {vm::KbcPerm::Ir,      "IR"},
        {vm::KbcPerm::Imu,     "IMU"},
        {vm::KbcPerm::Power,   "PWR"},
        {vm::KbcPerm::Bus,     "BUS"},
        {vm::KbcPerm::Wifi,    "WIFI"},
        {vm::KbcPerm::Ble,     "BLE"},
        {vm::KbcPerm::Hid,     "HID"},
    };
    out[0] = '\0';
    size_t pos = 0;
    for (const auto& p : kNames) {
        if ((mask & p.bit) == 0) continue;
        const int n = snprintf(out + pos, maxLen - pos, "%s%s", pos ? " " : "", p.label);
        if (n <= 0 || pos + static_cast<size_t>(n) >= maxLen) break;
        pos += static_cast<size_t>(n);
    }
    if (pos == 0) {
        snprintf(out, maxLen, (mask & vm::KbcPerm::Ui) ? "UI only" : "None");
    }
}

bool isG0Action(const ui::InputAction& action) {
    return action.raw != nullptr && action.raw->rawByte == 0xFEu;
}

bool isBackReleaseAction(const ui::InputAction& action) {
    if (action.pressed) return false;
    if (action.kind == ui::ActionKind::Back) return true;
    if (action.raw && action.raw->row == 0 && action.raw->col == 0) return true;
    return false;
}

} // namespace

bool AddonsModule::isRunning(const char* slug) {
    return s_activeVm_ && !strcmp(s_activeVm_->slug(), slug);
}

void AddonsModule::requestAutoLaunch(const char* slug) {
    if (!slug || !slug[0]) {
        s_autoSlug[0] = '\0';
        return;
    }
    snprintf(s_autoSlug, sizeof(s_autoSlug), "%s", slug);
}

void AddonsModule::onMount(ui::UiHost& host) {
    view_ = View::List;
    backHeld_ = false;
    confirmingSnap_ = false;
    launchedFromUsb_ = s_autoSlug[0] != 0;
    scanLittleFs(host);
    tryAutoLaunch(host);
}

void AddonsModule::onUnmount(ui::UiHost& host) {
    stopVm(host, false);
}

void AddonsModule::tryAutoLaunch(ui::UiHost& host) {
    if (s_autoSlug[0] == '\0') return;
    char target[41]{};
    snprintf(target, sizeof(target), "%s", s_autoSlug);
    s_autoSlug[0] = '\0';

    if (view_ == View::Running) stopVm(host, false);
    if (s_filesChanged_) scanLittleFs(host);
    for (size_t i = 0; i < count_; ++i) {
        if (!strcmp(files_[i].slug, target)) {
            list_.configure(static_cast<uint16_t>(count_), host.profile().visibleRows, static_cast<uint16_t>(i));
            break;
        }
    }
    // A USB launch can target an item outside the currently cached page.
    launchVm(host, target);
    s_pendingSession_ = 0;
    s_pendingBreakpoint_ = vm::kKbcInvalidFunc;
}

void AddonsModule::scanLittleFs(ui::UiHost& host) {
    s_filesChanged_ = false;
    confirmingSnap_ = false;
    host.clearConfirm();
    fsReady_ = ensureLittleFsMounted();
    // Bound the file index to one page regardless of the volume size.
    do {
        count_ = total_ = 0;
        if (!fsReady_ || !LittleFS.exists("/addons")) break;
        File dir = LittleFS.open("/addons");
        if (!dir || !dir.isDirectory()) { fsReady_ = false; break; }
        for (File file = dir.openNextFile(); file; file = dir.openNextFile()) {
            char slug[41];
            if (file.isDirectory() || !vm::addonSlug(file.name(), slug)) continue;
            if (total_++ < pageStart_ || count_ == kMaxFiles) continue;
            auto& item = files_[count_++];
            strcpy(item.slug, slug);
            item.sizeBytes = static_cast<uint32_t>(file.size());
        }
        if (count_ || !pageStart_) break;
        pageStart_ = total_ ? ((total_ - 1) / kMaxFiles) * kMaxFiles : 0;
    } while (total_ > 0);

    // Sort alphabetically by slug.
    for (size_t i = 1; i < count_; ++i) {
        const AddonFile key = files_[i];
        size_t j = i;
        while (j > 0 && strcmp(key.slug, files_[j - 1].slug) < 0) {
            files_[j] = files_[j - 1];
            --j;
        }
        files_[j] = key;
    }

    list_.configure(static_cast<uint16_t>(count_), host.profile().visibleRows, list_.selected());
    host.invalidate(Dirty::All);
}

void AddonsModule::loadKbcMeta(const char* slug) {
    kbcValid_ = false;
    kbcRawKeys_ = false;
    snprintf(kbcTitle_, sizeof(kbcTitle_), "%s", slug ? slug : "Add-on");
    kbcDesc_[0] = '\0';
    snprintf(kbcPerms_, sizeof(kbcPerms_), "Unknown");
    snprintf(kbcStats_, sizeof(kbcStats_), "Invalid KBC");

    if (!fsReady_ || !slug || !slug[0]) return;
    char path[64]{};
    vm::addonPath(path, slug);
    vm::KbcFile image;
    vm::KbcLayout layout;
    const char* error = image.read(path);
    if (!error) error = vm::validateKbc(image.bytes.get(), image.size, layout);
    if (error) {
        utf8::copy(kbcStats_, sizeof(kbcStats_), error);
        return;
    }
    vm::KbcHeader hdr;
    memcpy(&hdr, image.bytes.get(), sizeof(hdr));
    kbcValid_ = true;
    kbcRawKeys_ = (hdr.flags & vm::KbcFlag::WantsRawKeys) != 0;
    formatPermSummary(hdr.permMask, kbcPerms_, sizeof(kbcPerms_));
    snprintf(kbcStats_, sizeof(kbcStats_), "%ufn · %ugl · %luB",
             static_cast<unsigned>(hdr.funcCount),
             static_cast<unsigned>(hdr.globalCount),
             static_cast<unsigned long>(hdr.codeBytes));

    const auto* pool = reinterpret_cast<const char*>(image.bytes.get() + layout.strings);
    const auto* offsets = image.bytes.get() + sizeof(hdr);
    if (hdr.strCount && *pool) utf8::copy(kbcTitle_, sizeof(kbcTitle_), pool);
    if (hdr.strCount > 1) utf8::copy(kbcDesc_, sizeof(kbcDesc_), pool + vm::kbcWord(offsets + 2));
}

void AddonsModule::inspectSelected() {
    if (count_ == 0 || list_.selected() >= count_) return;
    loadKbcMeta(files_[list_.selected()].slug);
    view_ = View::Inspect;
}

void AddonsModule::deleteSelected(ui::UiHost& host) {
    if (count_ == 0 || list_.selected() >= count_ || !fsReady_) return;
    const auto& item = files_[list_.selected()];
    char path[64]{};
    vm::addonPath(path, item.slug);
    if (LittleFS.remove(path)) {
        bool ok = true;
        for (const char* ext : {"kv", "kv.tmp"}) {
            vm::addonPath(path, item.slug, ext);
            if (LittleFS.exists(path) && !LittleFS.remove(path)) ok = false;
        }
        host.toast(ok ? "Removed" : "App removed - data remains", ok ? ToastTone::Ok : ToastTone::Warn);
    } else {
        host.toast("Delete failed", ToastTone::Err);
    }
    view_ = View::List;
    confirmingSnap_ = false;
    scanLittleFs(host);
}

bool AddonsModule::launchVm(ui::UiHost& host, const char* slug) {
    stopVm(host, false);
    if (!slug || !slug[0]) return false;

    vm_ = new (std::nothrow) vm::KraxVm();
    if (!vm_) {
        host.toast("Low memory", ToastTone::Err);
        return false;
    }
    char path[64]{};
    vm::addonPath(path, slug);
    if (!vm_->loadFromFile(path, slug)) {
        host.toast(vm_->errorMsg()[0] ? vm_->errorMsg() : "Bad KBC", ToastTone::Err);
        delete vm_;
        vm_ = nullptr;
        return false;
    }

    view_ = View::Running;
    backHeld_ = false;
    lastVmTickMs_ = host.nowMs();
    confirmingSnap_ = false;
    host.clearConfirm();

    s_activeVm_ = vm_;
    vm_->debug.session = s_pendingSession_;
    vm_->debug.lastPoll = millis();
    vm_->debug.breakpoint = s_pendingBreakpoint_;
    s_pendingSession_ = 0;
    s_pendingBreakpoint_ = vm::kKbcInvalidFunc;
    vm_->mount(host, slug);
    pausedSnap_ = vm_->debug.paused;
    lastLoadChipMs_ = host.nowMs();
    if (vm_->stopRequested()) {
        stopVm(host, false);
        return true;
    }
    if (vm_->hasError()) {
        host.toast(vm_->errorMsg(), ToastTone::Err);
    }
    host.invalidate(Dirty::All);
    return true;
}

void AddonsModule::stopVm(ui::UiHost& host, bool showToast) {
    if (vm_) {
        if (s_activeVm_ == vm_) s_activeVm_ = nullptr;
        vm_->unload(&host);
        delete vm_;
        vm_ = nullptr;
    }
    backHeld_ = false;
    if (view_ == View::Running) {
        view_ = View::List;
        if (showToast) host.toast("Stopped", ToastTone::Info);
        host.invalidate(Dirty::All);
    }
}

void AddonsModule::onTick(ui::UiHost& host, uint32_t nowMs) {
    if (s_autoSlug[0] != '\0') {
        tryAutoLaunch(host);
        return;
    }

    if (s_filesChanged_ && view_ != View::Running) {
        view_ = View::List;
        scanLittleFs(host);
    }
    const bool confNow = host.isConfirming(kConfirmDeleteId);
    if (confNow != confirmingSnap_) {
        confirmingSnap_ = confNow;
        host.invalidate(Dirty::Content | Dirty::Footer);
    }

    if (view_ == View::List) {
        if (list_.advance(nowMs)) host.invalidate(Dirty::Content);
        return;
    }

    if (view_ != View::Running || !vm_) return;

    if (backHeld_) {
        if (host.services().hal.keyboard.heldCount() == 0 && digitalRead(BoardPins::kBtnG0) != LOW) {
            backHeld_ = false;
        } else if ((nowMs - backPressMs_) > kBackHoldExitMs) {
            stopVm(host, true);
            return;
        }
    }

    if (vm_->stopRequested()) {
        const bool returnToCaller = launchedFromUsb_ && vm_->debug.session;
        stopVm(host, false);
        if (returnToCaller) host.pop();
        return;
    }
    if (vm_->debug.session && static_cast<uint32_t>(nowMs - vm_->debug.lastPoll) > 10000u) {
        if (vm_->debug.paused) { stopVm(host, true); return; }
        vm_->debug.session = 0;
        vm_->debug.step = false;
    }
    host.services().hal.audio.tick(nowMs);
    if (vm_->hasError() || (vm_->debug.paused && !vm_->debug.resume)) return;

    if ((nowMs - lastVmTickMs_) >= kVmTickMs) {
        lastVmTickMs_ = nowMs;
        vm_->tick(host, nowMs);
        if (pausedSnap_ != vm_->debug.paused) {
            pausedSnap_ = vm_->debug.paused;
            host.invalidate(Dirty::All);
        }
        if (vm_->stopRequested()) {
            stopVm(host, false);
            return;
        }
        if (vm_->hasError()) {
            host.toast(vm_->errorMsg(), ToastTone::Err);
            host.invalidate(Dirty::All);
            return;
        }
        if (vm_->consumeDirty()) {
            host.invalidate(Dirty::Content);
        }
        if ((nowMs - lastLoadChipMs_) >= 500u) {
            lastLoadChipMs_ = nowMs;
            host.invalidate(Dirty::StatusBar);
        }
    }
}

ui::ScreenResult AddonsModule::onAction(ui::UiHost& host, const ui::InputAction& action) {
    if (view_ == View::Running) {
        if (!vm_) {
            view_ = View::List;
            host.invalidate(Dirty::All);
            return ui::ScreenResult::Stay;
        }
        if (isG0Action(action) && action.isPress()) {
            stopVm(host, true);
            return ui::ScreenResult::Stay;
        }
        if (vm_->hasError()) {
            if (action.isBack()) stopVm(host, false);
            else if (action.isSelect() && action.isPress()) {
                char slug[41];
                strcpy(slug, vm_->slug());
                launchVm(host, slug);
            }
            return ui::ScreenResult::Stay;
        }
        if (action.kind == ui::ActionKind::Back) {
            if (isBackReleaseAction(action)) {
                backHeld_ = false;
                return ui::ScreenResult::Stay;
            }
            if (action.isPress()) {
                backHeld_ = true;
                backPressMs_ = host.nowMs();
            } else if (backHeld_ && (host.nowMs() - backPressMs_) > kBackHoldExitMs) {
                stopVm(host, true);
                return ui::ScreenResult::Stay;
            } else {
                return ui::ScreenResult::Stay;
            }
        } else if (isBackReleaseAction(action)) {
            backHeld_ = false;
            return ui::ScreenResult::Stay;
        }

        if (action.pressed) {
            vm_->dispatchAction(host, action);
            if (vm_->stopRequested()) {
                stopVm(host, false);
                return ui::ScreenResult::Stay;
            }
            if (vm_->hasError()) {
                host.toast(vm_->errorMsg(), ToastTone::Err);
                host.invalidate(Dirty::All);
                return ui::ScreenResult::Stay;
            }
            if (pausedSnap_ != vm_->debug.paused) {
                pausedSnap_ = vm_->debug.paused;
                host.invalidate(Dirty::All);
            }
            if (vm_->consumeDirty()) {
                host.invalidate(Dirty::Content);
            }
        }
        return ui::ScreenResult::Stay;
    }

    if (s_filesChanged_) {
        // The confirmation belongs to the old file index. Do not apply a
        // pending keystroke to a different file installed over USB.
        view_ = View::List;
        scanLittleFs(host);
        return ui::ScreenResult::Stay;
    }
    if (confirmingSnap_) {
        if (action.isBack() || !host.isConfirming(kConfirmDeleteId)) {
            host.clearConfirm();
            confirmingSnap_ = false;
            host.invalidate(Dirty::All);
        } else if (action.isPress() && action.isSelect()) {
            host.clearConfirm();
            deleteSelected(host);
        }
        return ui::ScreenResult::Stay;
    }
    if (action.isBack()) {
        if (view_ == View::List) return ui::ScreenResult::Pop;
        view_ = View::List;
        host.invalidate(Dirty::All);
        return ui::ScreenResult::Stay;
    }
    if (action.isPress() && (action.ch == 'r' || action.ch == 'R')) {
        view_ = View::List;
        scanLittleFs(host);
        if (fsReady_) host.toast("Refreshed", ToastTone::Info);
        return ui::ScreenResult::Stay;
    }
    if (!count_ || list_.selected() >= count_) return ui::ScreenResult::Stay;
    if (action.isPress() && (action.isDelete() || action.ch == 'x' || action.ch == 'X')) {
        host.requestConfirm(kConfirmDeleteId, 5000u);
        confirmingSnap_ = true;
        host.invalidate(Dirty::All);
        return ui::ScreenResult::Stay;
    }
    if (view_ == View::Inspect) {
        if (action.isPress() && action.isSelect()) {
            if (kbcValid_) launchVm(host, files_[list_.selected()].slug);
            else host.toast("Reinstall over USB", ToastTone::Warn);
        } else if (action.isPress() && action.isAction()) {
            view_ = View::List;
            host.invalidate(Dirty::All);
        }
        return ui::ScreenResult::Stay;
    }
    if (action.isPress() && (action.isAction() || action.ch == 'i' || action.ch == 'I')) {
        inspectSelected();
        host.invalidate(Dirty::All);
        return ui::ScreenResult::Stay;
    }
    if (total_ > kMaxFiles && (action.isLeft() || action.isRight())) {
        if (!action.repeat) {
            if (action.isRight()) pageStart_ = pageStart_ + kMaxFiles >= total_ ? 0 : pageStart_ + kMaxFiles;
            else pageStart_ = pageStart_ ? pageStart_ - kMaxFiles : ((total_ - 1) / kMaxFiles) * kMaxFiles;
            scanLittleFs(host);
            list_.configure(static_cast<uint16_t>(count_), host.profile().visibleRows);
        }
        return ui::ScreenResult::Stay;
    }

    uint16_t activated = 0xFFFFu;
    bool back = false;
    if (list_.handleAction(action, activated, back)) {
        host.clearConfirm();
        confirmingSnap_ = false;
        list_.pulse(host.nowMs());
        host.invalidate(Dirty::Content | Dirty::Footer);
    }
    if (activated != 0xFFFFu && activated < count_) {
        host.clearConfirm();
        confirmingSnap_ = false;
        launchVm(host, files_[activated].slug);
    }
    return ui::ScreenResult::Stay;
}

ui::ListItem AddonsModule::provideItem(const void* ctx, uint16_t index) {
    const auto* rctx = static_cast<const RenderCtx*>(ctx);
    ui::ListItem item{};
    if (!rctx || !rctx->self || index >= rctx->self->count_) return item;
    const auto& f = rctx->self->files_[index];
    item.title = f.slug;
    item.badge = "VM";
    item.icon = ui::ModuleIcon::Script;
    item.showNumber = true;
    item.showChevron = true;
    if (rctx->theme) {
        item.badgeColor = rctx->theme->accentBright;
    }
    return item;
}

void AddonsModule::onDraw(const ui::UiHost& host, ui::BandPainter& p) {
    if (view_ == View::Running && vm_) {
        vm_->renderDisplayList(host, p);
        return;
    }

    const auto& t = host.theme();
    const auto& panel = host.profile().panelRect();

    if (confirmingSnap_ && list_.selected() < count_) {
        ui::drawCard(p, t, panel, true);
        p.drawTextMidLeft("Delete add-on?", panel.x + 12, panel.y + 17, t.danger, ui::FontRole::Heading);
        p.drawTextEllipsized(files_[list_.selected()].slug, panel.x + 12, panel.y + 40, panel.w - 24,
                             t.textPrimary, ui::FontRole::Title);
        p.drawTextMidLeft("Saved data will also be deleted.", panel.x + 12, panel.y + 61, t.textSecondary);
        p.drawTextMidLeft("Press Enter to confirm", panel.x + 12, panel.y + 81, t.textPrimary);
        return;
    }

    if (view_ == View::Inspect && list_.selected() < count_) {
        const auto& item = files_[list_.selected()];

        const ui::Rect hdrRect{panel.x, panel.y, panel.w, 30};
        if (p.intersects(hdrRect.y, hdrRect.h)) {
            ui::drawCard(p, t, hdrRect);
            const char* badge = kbcValid_ ? "VM" : "ERR";
            const uint16_t bFg = kbcValid_ ? t.onAccent : t.bg;
            const uint16_t bBg = kbcValid_ ? t.accent : t.danger;
            ui::drawBadge(p, t, static_cast<int16_t>(hdrRect.right() - 8),
                          static_cast<int16_t>(hdrRect.y + 10), badge, bFg, bBg);

            p.drawTextEllipsized(kbcTitle_, static_cast<int16_t>(hdrRect.x + 9),
                                 static_cast<int16_t>(hdrRect.y + 10),
                                 static_cast<int16_t>(hdrRect.w - 64), t.textPrimary, ui::FontRole::Title);

            char sub[64]{};
            snprintf(sub, sizeof(sub), "%s · %lu B", item.slug, static_cast<unsigned long>(item.sizeBytes));
            p.drawTextEllipsized(sub, static_cast<int16_t>(hdrRect.x + 9),
                                 static_cast<int16_t>(hdrRect.y + 23),
                                 static_cast<int16_t>(hdrRect.w - 18), t.textSecondary, ui::FontRole::Micro);
        }

        const ui::Rect bodyRect{panel.x, static_cast<int16_t>(panel.y + 34), panel.w,
                                static_cast<int16_t>(panel.h - 34)};
        ui::drawCard(p, t, bodyRect);

        ui::drawKeyValueRow(p, t, static_cast<int16_t>(bodyRect.x + 9),
                            static_cast<int16_t>(bodyRect.y + 14),
                            static_cast<int16_t>(bodyRect.w - 18),
                            "Perms", kbcPerms_, kbcValid_ ? t.accentBright : t.danger);
        ui::drawKeyValueRow(p, t, static_cast<int16_t>(bodyRect.x + 9),
                            static_cast<int16_t>(bodyRect.y + 31),
                            static_cast<int16_t>(bodyRect.w - 18),
                            "Stats", kbcStats_, t.textPrimary);
        if (kbcDesc_[0]) {
            p.drawTextEllipsized(kbcDesc_, static_cast<int16_t>(bodyRect.x + 9),
                                 static_cast<int16_t>(bodyRect.y + 49),
                                 static_cast<int16_t>(bodyRect.w - 18),
                                 t.textSecondary, ui::FontRole::Micro);
        } else {
            ui::drawKeyValueRow(p, t, static_cast<int16_t>(bodyRect.x + 9),
                                static_cast<int16_t>(bodyRect.y + 49),
                                static_cast<int16_t>(bodyRect.w - 18),
                                "Input", kbcRawKeys_ ? "RawKeys" : "Standard", t.textSecondary);
        }
        return;
    }

    RenderCtx rctx{this, &t};
    list_.draw(p, t, host.profile(), &AddonsModule::provideItem, &rctx,
               fsReady_ ? "No add-ons yet" : "Storage unavailable",
               fsReady_ ? "Install via USB-C" : "Press R to retry");
}

const char* AddonsModule::title() const {
    if (view_ == View::Running && vm_) return vm_->title();
    if (view_ == View::Inspect && list_.selected() < count_) return files_[list_.selected()].slug;
    return "Add-ons";
}

bool AddonsModule::wantsRawKeys() const {
    return view_ == View::Running && vm_ && vm_->wantsRawKeys();
}

bool AddonsModule::statusChip(const ui::UiHost& host, char* out, size_t maxLen, uint16_t& outColor) const {
    if (!out || maxLen == 0) return false;
    const auto& t = host.theme();
    if (view_ == View::Running && vm_) {
        if (vm_->hasError()) {
            outColor = t.danger;
            snprintf(out, maxLen, "ERR");
        } else if (vm_->debug.paused) {
            outColor = t.warn;
            snprintf(out, maxLen, "PC %u", vm_->debug.pc);
        } else {
            const uint8_t pct = vm_->loadPct();
            outColor = pct >= 85 ? t.danger : (pct >= 60 ? t.warn : t.ok);
            snprintf(out, maxLen, "VM %u%%", static_cast<unsigned>(pct));
        }
        return true;
    }
    if (view_ == View::Inspect && list_.selected() < count_) {
        outColor = t.accentBright;
        snprintf(out, maxLen, "VM");
        return true;
    }
    if (count_ > 0) {
        outColor = t.accentBright;
        if (total_ > kMaxFiles) {
            snprintf(out, maxLen, "%u/%u", static_cast<unsigned>(pageStart_ / kMaxFiles + 1),
                     static_cast<unsigned>((total_ - 1) / kMaxFiles + 1));
        } else snprintf(out, maxLen, "%u", static_cast<unsigned>(count_));
        return true;
    }
    return false;
}

const ui::KeyHint* AddonsModule::footerHints(size_t& outCount) const {
    if (view_ == View::Running) {
        if (vm_ && vm_->hasError()) {
            static constexpr ui::KeyHint hints[] = {{"Ent", "Retry"}, {"Esc", "Add-ons"}};
            outCount = 2;
            return hints;
        }
        if (vm_ && vm_->debug.paused) {
            static constexpr ui::KeyHint hints[] = {{"USB", "Paused"}, {"G0", "Stop"}};
            outCount = 2;
            return hints;
        }
        if (vm_ && vm_->hasCustomFooter()) {
            return vm_->customFooterHints(outCount);
        }
        outCount = sizeof(kRunDefaultHints) / sizeof(kRunDefaultHints[0]);
        return kRunDefaultHints;
    }
    if (confirmingSnap_) {
        outCount = sizeof(kConfirmDelHints) / sizeof(kConfirmDelHints[0]);
        return kConfirmDelHints;
    }
    if (view_ == View::Inspect) {
        outCount = sizeof(kInspectKbcHints) / sizeof(kInspectKbcHints[0]);
        return kInspectKbcHints;
    }
    if (count_ == 0) {
        outCount = sizeof(kEmptyHints) / sizeof(kEmptyHints[0]);
        return kEmptyHints;
    }
    if (total_ > kMaxFiles) {
        static constexpr ui::KeyHint hints[] = {{"←→", "Page"}, {"Ent", "Run"}, {"Tab", "Info"}};
        outCount = 3;
        return hints;
    }
    outCount = sizeof(kListKbcHints) / sizeof(kListKbcHints[0]);
    return kListKbcHints;
}

} // namespace krax
