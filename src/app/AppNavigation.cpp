#include "AppKernel.hpp"
#include "core/Logger.hpp"
#include "core/MemoryStats.hpp"
#include "modules/ModuleRegistry.hpp"
#include <Arduino.h>
#include <cstdio>

namespace krax {

void AppKernel::processPendingModule() {
    if (pendingModuleId_[0] == '\0') return;
    wakeDisplay();
    shortcuts_ = false;
    char targetId[sizeof(pendingModuleId_)]{};
    snprintf(targetId, sizeof(targetId), "%s", pendingModuleId_);
    pendingModuleId_[0] = '\0';
    const size_t regIdx = ModuleRegistry::findById(targetId);
    if (regIdx < ModuleRegistry::totalCount()) {
        // A running add-on is replaced by AddonsModule::onTick. Re-entering
        // the same screen would leave a duplicate in the Back history.
        if (const auto* top = nav_.top(); top && top->kind == ScreenKind::Module &&
            activeModuleIdx_ == regIdx && ModuleRegistry::active()) return;
        launchModule(regIdx);
    } else {
        showToastInternal("Module missing", ToastTone::Err);
    }
}

void AppKernel::enterCategory(Category cat) {
    // Single-module categories launch directly — zero extra tap
    if (ModuleRegistry::countInCategory(cat, true) == 1) {
        const size_t regIdx = ModuleRegistry::findByCategory(cat, 0);
        if (regIdx < ModuleRegistry::totalCount()) {
            launchModule(regIdx);
            return;
        }
    }
    categoryView_.enter(cat, 0);
    nav_.pushFromMenu({ScreenKind::Category, static_cast<uint8_t>(cat), 0}, home_.selected());
    navPulse_.start(millis());
    dirty_ = Dirty::All;
}

void AppKernel::launchModule(size_t regIdx) {
    const auto* entry = ModuleRegistry::entryAt(regIdx);
    if (!entry) return;

    if (const auto* top = nav_.top(); top && top->kind == ScreenKind::Module) exitActiveModule();
    const NavEntry target{ScreenKind::Module, static_cast<uint8_t>(regIdx), 0};
    if (!nav_.pushFromMenu(target, home_.selected(), categoryView_.selected())) {
        KRAX_LOGW("NAV", "Stack full launching '%s', replacing top", entry->desc.id);
        *nav_.top() = target;
    }
    if (!mountModule(regIdx)) {
        popNavigation();
        showToastInternal("Launch error", ToastTone::Err);
    }
}

bool AppKernel::mountModule(size_t regIdx) {
    const auto* entry = ModuleRegistry::entryAt(regIdx);
    if (!entry) return false;
    moduleEnterHeap_ = currentFreeHeap();
    IModule* mod = ModuleRegistry::constructActive(regIdx);
    if (!mod) return false;
    activeModuleIdx_ = regIdx;
    textEditor_.close();
    clearConfirm();
    popRequested_ = false;
    navPulse_.start(millis());
    dirty_ = Dirty::All;
    KRAX_LOGI("MOD", "Enter '%s' (heap=%luB)", entry->desc.id,
               static_cast<unsigned long>(moduleEnterHeap_));
    if (ui::Screen* scr = mod->asScreen()) {
        scr->onMount(*this);
    } else {
        mod->onEnter(ctx_);
    }
    return true;
}

void AppKernel::exitActiveModule() {
    themePreview_ = 0xff;
    flushPendingConfig(false);
    textEditor_.close();
    clearConfirm();
    popRequested_ = false;

    IModule* mod = ModuleRegistry::active();
    const auto* entry = ModuleRegistry::entryAt(activeModuleIdx_);
    if (mod) {
        if (ui::Screen* scr = mod->asScreen()) {
            scr->onUnmount(*this);
        } else {
            mod->onExit(ctx_);
        }
        ModuleRegistry::destroyActive();
    }

    const uint32_t afterHeap = currentFreeHeap();
    const int32_t delta = static_cast<int32_t>(afterHeap) - static_cast<int32_t>(moduleEnterHeap_);
    if (delta < -128) {
        KRAX_LOGW("MOD", "Exit '%s' heap delta=%ldB (LEAK?)",
                   entry ? entry->desc.id : "?", static_cast<long>(delta));
    } else {
        KRAX_LOGI("MOD", "Exit '%s' heap delta=%ldB free=%luB",
                   entry ? entry->desc.id : "?", static_cast<long>(delta),
                   static_cast<unsigned long>(afterHeap));
    }
}

void AppKernel::popNavigation() {
    const auto* top = nav_.top();
    if (!top || nav_.depth() <= 1) return;

    if (top->kind == ScreenKind::Module) {
        exitActiveModule();
    }

    NavEntry popped{};
    nav_.pop(popped);

    while (const auto* nowTop = nav_.top()) {
        if (nowTop->kind == ScreenKind::Category) {
            categoryView_.enter(static_cast<Category>(nowTop->index), nowTop->savedCursor);
        } else if (nowTop->kind == ScreenKind::Home) {
            home_.setSelected(static_cast<uint8_t>(nowTop->savedCursor));
        } else if (nowTop->kind == ScreenKind::Module && !mountModule(nowTop->index)) {
            // Recover from a stale entry without leaving an empty screen.
            nav_.pop(popped);
            continue;
        }
        break;
    }
    navPulse_.start(millis());
    dirty_ = Dirty::All;
}

bool AppKernel::handleMenuKey(const KeyEvent& ev, bool home) {
    if (ev.type != KeyEventType::Press) return shortcuts_;
    if (shortcuts_ && (ev.isBack() || ev.isSelect())) {
        shortcuts_ = false;
        dirty_ = Dirty::All;
        return true;
    }
    if (shortcuts_ && !home && ev.code == KeyCode::Tab) {
        shortcuts_ = false;
        dirty_ = Dirty::All;
        return false;
    }
    if (ev.code != KeyCode::Char) return shortcuts_;
    const char key = ev.ch >= 'A' && ev.ch <= 'Z' ? ev.ch + ('a' - 'A') : ev.ch;
    if (key == 'h' || key == '?') {
        shortcuts_ = !shortcuts_;
        dismissToast();
        dirty_ = Dirty::All;
        return true;
    }
    const auto shortcuts = home ? kCategoryCount : categoryView_.shortcutCount();
    if (shortcuts_ && ((key >= '1' && key < '1' + static_cast<int>(shortcuts)) ||
                      (home && key == 'g' && (home_.style() == 0 || home_.style() == 3)))) {
        shortcuts_ = false;
        dirty_ = Dirty::All;
        return false;
    }
    const char* id = nullptr;
    switch (key) {
        case 'a': id = "addons.list"; break;
        case 's': id = "sys.settings"; break;
        case 'i': id = "sys.info"; break;
        case 'b': id = "sys.power"; break;
        case 'w': id = "krax.wifi"; break;
        case 'r':
            if (!hal_.hid.isUsbMounted() && !hal_.hid.isBleConnected()) {
                showToastInternal("Connect USB or Bluetooth", ToastTone::Info);
                return true;
            }
            hal_.hid.setActiveTransport(hal_.hid.isBleConnected() ? HidTransport::Ble : HidTransport::Usb);
            id = "remote.hid";
            break;
        case 'v':
            if (!home) return shortcuts_;
            shortcuts_ = false;
            config_.homeStyle = static_cast<uint8_t>((config_.homeStyle + 1u) % AppConfig::kHomeStyleCount);
            home_.setStyle(config_.homeStyle);
            markConfigDirty();
            showToastInternal(HomeModel::kStyleNames[config_.homeStyle], ToastTone::Info);
            dirty_ = Dirty::All;
            return true;
        default: return shortcuts_;
    }
    shortcuts_ = false;
    openModule(id);
    processPendingModule();
    return true;
}

void AppKernel::handleEvent(const KeyEvent& rawEv) {
    if (usbProvisioner_.isOtaActive()) {
        if (rawEv.isBack()) {
            usbProvisioner_.cancelTransfer();
            showToastInternal("Update cancelled", ToastTone::Info);
            dirty_ = Dirty::All;
        }
        return;
    }
    const auto* top = nav_.top();
    if (!top) return;
    if (top->kind != ScreenKind::Module && handleMenuKey(rawEv, top->kind == ScreenKind::Home)) return;

    if (top->kind == ScreenKind::Home) {
        const KeyEvent ev = ui::translateLegendNav(rawEv, config_.keyLegendNav);
        const bool wasExpanded = home_.expanded();
        const bool openCat = home_.handleInput(ev, lastActivityMs_);
        if (wasExpanded != home_.expanded()) dirty_ |= Dirty::Footer;
        if (openCat) {
            enterCategory(kCategories[home_.selected()].id);
        }
        return;
    }

    if (top->kind == ScreenKind::Category) {
        const KeyEvent ev = ui::translateLegendNav(rawEv, config_.keyLegendNav);
        bool back = false;
        size_t launchIdx = ModuleRegistry::totalCount();
        if (categoryView_.handleInput(ev, back, launchIdx)) {
            categoryView_.animate(lastActivityMs_);
            dirty_ |= Dirty::Content;
        }
        if (back) {
            popNavigation();
        } else if (launchIdx < ModuleRegistry::totalCount()) {
            launchModule(launchIdx);
        }
        return;
    }

    if (top->kind != ScreenKind::Module) return;
    auto* mod = ModuleRegistry::active();
    if (!mod) {
        popNavigation();
        return;
    }
    if (textEditor_.active()) {
        textEditor_.handleAction(*this, ui::InputAction::fromKeyEvent(rawEv, false));
        return;
    }
    bool exit = false;
    if (auto* screen = mod->asScreen()) {
        const auto action = ui::InputAction::fromKeyEvent(rawEv, !screen->wantsRawKeys() && config_.keyLegendNav);
        exit = screen->onAction(*this, action) == ui::ScreenResult::Pop;
    } else {
        const auto ev = ui::translateLegendNav(rawEv, !mod->wantsRawKeys() && config_.keyLegendNav);
        exit = mod->onInput(ctx_, ev) == ModuleResult::Exit;
    }
    if (exit || popRequested_) {
        pendingModuleId_[0] = 0;
        popNavigation();
    } else {
        processPendingModule();
    }
}

} // namespace krax
