#include "AppKernel.hpp"
#include "BoardConfig.hpp"
#include "core/Logger.hpp"
#include "core/Utf8.hpp"
#include "core/MemoryStats.hpp"
#include "modules/ModuleRegistry.hpp"
#include <Arduino.h>
#include <WiFi.h>
#include <esp32-hal-cpu.h>
#include <esp_timer.h>
#include <cstdio>
#include <cstring>

namespace krax {

AppKernel* AppKernel::s_instance_ = nullptr;

AppKernel::AppKernel()
    : services_(hal_, config_),
      ctx_{
          hal_,
          config_,
          &AppKernel::themeCallback,
          &AppKernel::toastCallback,
          &AppKernel::toastToneCallback,
          &AppKernel::dirtyCallback,
          &AppKernel::applyThemeCallback,
          &AppKernel::applyBrightnessCallback,
          &AppKernel::markConfigDirtyCallback,
          &AppKernel::openModuleCallback,
          &services_,
      } {}

const ui::Theme& AppKernel::theme() const {
    return ui::themeByIndex(themePreview_ < ui::kThemeCount ? themePreview_ : config_.themeIndex);
}

uint32_t AppKernel::nowMs() const {
    return millis();
}

void AppKernel::invalidate(uint8_t dirtyFlags) {
    dirty_ |= dirtyFlags;
}

void AppKernel::toast(const char* msg, ToastTone tone) {
    showToastInternal(msg, tone);
}

void AppKernel::openModule(const char* moduleId) {
    if (!moduleId || !moduleId[0]) return;
    snprintf(pendingModuleId_, sizeof(pendingModuleId_), "%s", moduleId);
}

void AppKernel::previewTheme(uint8_t themeIndex) {
    themePreview_ = themeIndex;
    dirty_ = Dirty::All;
}

void AppKernel::applyTheme(uint8_t themeIndex) {
    themePreview_ = 0xff;
    config_.themeIndex = themeIndex < ui::kThemeCount ? themeIndex : 0;
    dirty_ = Dirty::All;
}

void AppKernel::applyBrightness(uint8_t pct) {
    hal_.display.setBrightness(pct);
}

void AppKernel::markConfigDirty() {
    noticeOnSave_ = ModuleRegistry::active() != nullptr;
    configSave_.schedule(millis());
}

void AppKernel::openTextEditor(const ui::TextEditorRequest& req) {
    textEditor_.open(req);
    dirty_ = Dirty::All;
}

bool AppKernel::isConfirming(uint16_t actionId) const {
    if (confirmId_ == 0xFFFF || confirmId_ != actionId) return false;
    return static_cast<int32_t>(confirmUntilMs_ - millis()) > 0;
}

void AppKernel::requestConfirm(uint16_t actionId, uint32_t durationMs) {
    dismissToast();
    confirmId_ = actionId;
    confirmUntilMs_ = millis() + durationMs;
}

void AppKernel::clearConfirm() {
    confirmId_ = 0xFFFF;
}

uint16_t AppKernel::activeConfirmId() const {
    if (confirmId_ == 0xFFFF) return 0xFFFF;
    return static_cast<int32_t>(confirmUntilMs_ - millis()) > 0 ? confirmId_ : 0xFFFF;
}

const ui::Theme& AppKernel::themeCallback(const AppConfig& cfg) {
    return ui::themeByIndex(cfg.themeIndex);
}

void AppKernel::toastCallback(const char* msg) {
    if (s_instance_) s_instance_->showToastInternal(msg, ToastTone::Info);
}

void AppKernel::toastToneCallback(const char* msg, ToastTone tone) {
    if (s_instance_) s_instance_->showToastInternal(msg, tone);
}

void AppKernel::dirtyCallback(uint8_t flags) {
    if (s_instance_) s_instance_->dirty_ |= flags;
}

void AppKernel::applyThemeCallback(uint8_t idx) {
    if (s_instance_) s_instance_->applyTheme(idx);
}

void AppKernel::applyBrightnessCallback(uint8_t pct) {
    if (s_instance_) s_instance_->applyBrightness(pct);
}

void AppKernel::markConfigDirtyCallback() {
    if (s_instance_) s_instance_->markConfigDirty();
}

void AppKernel::openModuleCallback(const char* moduleId) {
    if (s_instance_) s_instance_->openModule(moduleId);
}

void AppKernel::flushPendingConfig(bool notify) {
    if (!configSave_.pending()) return;
    if (services_.settings.temporary()) {
        configSave_.complete(millis(), true);
        showToastInternal("Temporary - Reset Defaults to save", ToastTone::Warn);
        return;
    }
    const bool retrying = configSave_.failed();
    const Error err = services_.settings.save();
    configSave_.complete(millis(), err == Error::None);
    if (err == Error::None) {
        // A delayed Home save must not overwrite an install result in
        // the next screen. Recovery from a failed save is always relevant.
        if (retrying || (notify && noticeOnSave_ && !toastText_[0])) showToastInternal("Saved", ToastTone::Ok);
    } else if (!retrying) {
        showToastInternal(err == Error::NoSpace ? "Storage full - retrying" : "Save failed - retrying", ToastTone::Err);
    }
}

void AppKernel::dismissToast() {
    if (!toastText_[0]) return;
    toastText_[0] = 0;
    toastPulse_ = {};
    dirty_ |= Dirty::Footer;
}

void AppKernel::showToastInternal(const char* msg, ToastTone tone) {
    if (!msg || !msg[0]) return;
    // Confirmation instructions take priority over an automatic save or USB
    // notification. An error cancels the confirmation before replacing them.
    if (activeConfirmId() != 0xFFFF) {
        if (tone == ToastTone::Info || tone == ToastTone::Ok) return;
        clearConfirm();
        dirty_ |= Dirty::Content;
    }
    utf8::copy(toastText_, sizeof(toastText_), msg);
    toastTone_ = tone;
    toastPulse_.start(millis());
    toastUntilMs_ = toastPulse_.started + 1800u;
    // In-place footer morph: never obscures content rows or requires content SPI redraw
    dirty_ |= Dirty::Footer;
}

bool AppKernel::begin() {
    s_instance_ = this;

    const bool ok = hal_.begin(config_);
    if (!ok) {
        KRAX_LOGE("APP", "HAL init failed");
        return false;
    }

    canvas_.begin(hal_.display);
    services_.net.begin(hal_);
    home_.setStyle(config_.homeStyle);
    home_.setSelected(static_cast<uint8_t>(Category::Remote));
    nav_.clear();
    nav_.push({ScreenKind::Home, 0, 0});

    lastActivityMs_ = millis();
    lastUsbPollMs_ = lastActivityMs_;
    lastHudTickMs_ = lastActivityMs_;
    lastRailTickMs_ = lastActivityMs_;
    prevUsbMounted_ = hal_.hid.isUsbMounted();
    prevBtConnected_ = hal_.hid.isBleConnected();
    navPulse_.start(millis());
    dirty_ = Dirty::All;

    if (services_.settings.temporary()) {
        showToastInternal("Settings unreadable - temporary", ToastTone::Warn);
    } else if (prevUsbMounted_) {
        showToastInternal("USB ready · H for shortcuts", ToastTone::Info);
    }

    const auto mem = captureMemorySnapshot();
    const auto& pw = hal_.power.telemetry();
    KRAX_LOGI("BOOT", "%s v%s (%s)", FirmwareInfo::kName, FirmwareInfo::kVersion, FirmwareInfo::kBoardName);
    KRAX_LOGI("BOOT", "Chip=%s r%u %uMHz Flash=%luMB PSRAM=%luKB",
               mem.chipModel, mem.chipRevision, mem.cpuFreqMhz,
               static_cast<unsigned long>(mem.flashSize / (1024u * 1024u)),
               static_cast<unsigned long>(mem.psramSize / 1024u));
    KRAX_LOGI("BOOT", "Heap free=%luB min=%luB maxBlk=%luB app=%luKB",
               static_cast<unsigned long>(mem.freeHeap),
               static_cast<unsigned long>(mem.minFreeHeap),
               static_cast<unsigned long>(mem.maxAllocBlock),
               static_cast<unsigned long>(mem.sketchUsed / 1024u));
    KRAX_LOGI("BOOT", "Battery=%umV (%u%%) state=%s modules=%u",
               pw.filteredMv, pw.percent, powerStateLabel(pw.state),
               static_cast<unsigned>(ModuleRegistry::totalCount()));

    renderDirty(lastActivityMs_);
    return true;
}

void AppKernel::wakeDisplay() {
    lastActivityMs_ = millis();
    if (deepSleeping_) {
        deepSleeping_ = false;
        setCpuFrequencyMhz(240);
        if (WiFi.getMode() != WIFI_OFF) WiFi.setSleep(false);
        hal_.display.wakeup();
        dirty_ = Dirty::All;
    }
    if (hal_.display.isDimmed()) hal_.display.setDimmed(false);
}

void AppKernel::updateIdleDimmer(uint32_t nowMs) {
    if (usbProvisioner_.transferring()) {
        wakeDisplay();
        return;
    }
    if (auto* active = ModuleRegistry::active()) {
        if (const auto* scr = active->asScreen(); scr && scr->keepsAwake()) {
            wakeDisplay();
            return;
        }
    }
    const uint32_t idleMs = nowMs - lastActivityMs_;

    // Stage 1: backlight dim after configured dimTimeoutSec
    if (config_.dimTimeoutSec == 0) {
        if (hal_.display.isDimmed() && !deepSleeping_) hal_.display.setDimmed(false);
    } else {
        const uint32_t dimMs = static_cast<uint32_t>(config_.dimTimeoutSec) * 1000u;
        if (!hal_.display.isDimmed() && !deepSleeping_ && idleMs >= dimMs) {
            hal_.display.setDimmed(true);
        }
    }

    // Stage 2: aggressive deep power-save after 5 min of inactivity (unless SoftAP portal is open)
    constexpr uint32_t kDeepSleepTimeoutMs = 5u * 60u * 1000u;
    const wifi_mode_t wm = WiFi.getMode();
    const bool portalActive = (wm == WIFI_AP || wm == WIFI_AP_STA);
    if (!deepSleeping_ && !portalActive && idleMs >= kDeepSleepTimeoutMs) {
        deepSleeping_ = true;
        hal_.display.sleep();
        if (wm != WIFI_OFF) {
            WiFi.setSleep(true);
        }
        setCpuFrequencyMhz(80);
    }
}

void AppKernel::pollKeyboard() {
    hal_.keyboard.poll(millis());

    KeyEvent ev{};
    uint8_t processed = 0;
    while (processed < 12 && hal_.keyboard.nextEvent(ev)) {
        ++processed;
        const bool wakeOnly = wakeKeys_.consume(ev, deepSleeping_);
        if (ev.isPressOrRepeat()) wakeDisplay();
        if (wakeOnly) continue;
        if (ev.type == KeyEventType::Press) {
            // Retain a new warning through key bounce, then let the next
            // deliberate action restore the current screen's navigation hints.
            if (ev.code != KeyCode::RawOnly && (toastTone_ == ToastTone::Ok || toastTone_ == ToastTone::Info ||
                                                millis() - toastPulse_.started >= 500u)) {
                dismissToast();
            }
            const KeyEvent key = ui::translateLegendNav(ev, config_.keyLegendNav);
            const char* cap = key.isBack() ? "Esc" : key.isSelect() ? "Ent" :
                              key.isUp() ? "↑" : key.isDown() ? "↓" :
                              key.isLeft() ? "←" : key.isRight() ? "→" :
                              key.code == KeyCode::Tab ? "Tab" : nullptr;
            if (cap || pressedKey_) {
                pressedKey_ = cap;
                keyPulse_.start(millis());
                dirty_ |= Dirty::Footer;
            }
        }
        handleEvent(ev);
    }
}

void AppKernel::updateTimers(uint32_t nowMs) {
    if (toastPulse_.advance(nowMs)) dirty_ |= Dirty::Footer;
    if (navPulse_.advance(nowMs)) dirty_ |= Dirty::StatusBar;
    if (keyPulse_.advance(nowMs) && keyPulse_.frame == 4) {
        pressedKey_ = nullptr;
        dirty_ |= Dirty::Footer;
    }

    // Debounced auto-save for settings changes
    if (configSave_.due(nowMs)) {
        flushPendingConfig(true);
    }

    // Clear expired footer-morph toast overlay
    if (toastText_[0] != '\0' && static_cast<int32_t>(nowMs - toastUntilMs_) >= 0) {
        dismissToast();
    }

    // Auto-expire host confirm timer
    if (confirmId_ != 0xFFFF && static_cast<int32_t>(nowMs - confirmUntilMs_) >= 0) {
        confirmId_ = 0xFFFF;
        dirty_ |= Dirty::Content | Dirty::Footer;
    }
}

void AppKernel::updateStatus(uint32_t nowMs) {
    const auto* top = nav_.top();
    const bool home = top && top->kind == ScreenKind::Home;
    if (nowMs - lastUsbPollMs_ >= 150u) {
        lastUsbPollMs_ = nowMs;
        const bool usb = hal_.hid.isUsbMounted();
        const bool bluetooth = hal_.hid.isBleConnected();
        if (usb != prevUsbMounted_ || bluetooth != prevBtConnected_) {
            dirty_ |= Dirty::StatusBar | Dirty::Footer;
            if (home) dirty_ |= Dirty::Content;
            if (usb && !prevUsbMounted_ && top && top->kind != ScreenKind::Module) {
                showToastInternal("USB ready · H for shortcuts", ToastTone::Ok);
            }
            prevUsbMounted_ = usb;
            prevBtConnected_ = bluetooth;
        }
    }

    const bool caps = (hal_.keyboard.modifiers() & KeyMod::Caps) != 0;
    if (caps != prevCaps_) {
        prevCaps_ = caps;
        dirty_ |= Dirty::StatusBar;
    }

    const bool sleepy = hal_.power.telemetry().lowBattery();
    if (hal_.power.update(nowMs)) {
        dirty_ |= Dirty::StatusBar;
        if (home && sleepy != hal_.power.telemetry().lowBattery()) dirty_ |= Dirty::Content;
    }
    if (config_.showHeapHud && nowMs - lastHudTickMs_ >= 1000u) {
        lastHudTickMs_ = nowMs;
        dirty_ |= Dirty::StatusBar;
    }
}

void AppKernel::tickModule(uint32_t nowMs) {
    int8_t rail = -1;
    auto* mod = ModuleRegistry::active();
    if (mod && !usbProvisioner_.isOtaActive()) {
        if (auto* screen = mod->asScreen()) {
            screen->onTick(*this, nowMs);
            rail = screen->scanRailPhase(nowMs);
        } else {
            mod->onTick(ctx_, nowMs);
            rail = mod->scanRailPhase(nowMs);
        }
    }
    // Draw the first and last rail immediately. Skip unchanged phases.
    const bool changed = (rail < 0) != (prevRailPhase_ < 0);
    if (changed || (rail >= 0 && rail != prevRailPhase_ && nowMs - lastRailTickMs_ >= 55u)) {
        prevRailPhase_ = rail;
        lastRailTickMs_ = nowMs;
        dirty_ |= Dirty::StatusBar;
    }
    if (popRequested_) {
        popRequested_ = false;
        popNavigation();
    }
    processPendingModule();
}

uint32_t AppKernel::pollDelayMs(uint32_t nowMs) const {
    if (usbProvisioner_.transferring()) return 1;
    if (deepSleeping_) return 60;
    // Keep active screens and key repeats responsive. The menu can poll
    // less often once all motion from the previous action has finished.
    if (!ModuleRegistry::active() && nowMs - lastActivityMs_ >= 500u) return 15;
    return 5;
}

void AppKernel::tick(bool pollUsb) {
    const auto tickStartUs = static_cast<uint32_t>(esp_timer_get_time());

    if (pollUsb) usbProvisioner_.poll(services_, &AppKernel::toastToneCallback, &AppKernel::openModuleCallback);
    if (usbProvisioner_.isOtaActive() && updateProgress_ == 0xff) {
        wakeDisplay();
        clearConfirm();
        flushPendingConfig(false);
    }
    processPendingModule();
    pollKeyboard();

    // Input handlers may update timestamps or start services.
    const uint32_t nowMs = millis();
    services_.net.tick(nowMs);
    if (services_.net.takeStateChanged()) dirty_ |= Dirty::StatusBar;
    updateTimers(nowMs);
    updateStatus(nowMs);
    tickModule(millis());
    updateIdleDimmer(millis());
    renderDirty(millis());

    recordLoopTick(tickStartUs, static_cast<uint32_t>(esp_timer_get_time()));
    delay(pollDelayMs(millis()));
}

} // namespace krax
