#include "AddonsModule.hpp"
#include "hal/BoardPins.hpp"
#include "services/ServiceHub.hpp"
#include "vm/AddonPaths.hpp"
#include <Arduino.h>
#include <cstring>
#include <new>

namespace krax {

namespace {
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

void AddonsModule::onMount(ui::UiHost& host) {
    mounted_ = this;
    view_ = View::List;
    backHeld_ = false;
    confirmingSnap_ = false;
    launchedFromUsb_ = next_.slug[0] != 0;
    scanLittleFs(host);
    tryAutoLaunch(host);
}

void AddonsModule::onUnmount(ui::UiHost& host) {
    mounted_ = nullptr;
    stopVm(host, false);
}

bool AddonsModule::launchVm(ui::UiHost& host, const char* slug, uint32_t session, uint16_t breakpoint) {
    stopVm(host, false);
    if (!slug || !slug[0]) return false;

    vm_.reset(new (std::nothrow) vm::KraxVm());
    if (!vm_) {
        host.toast("Low memory", ToastTone::Err);
        return false;
    }
    char path[64]{};
    vm::addonPath(path, slug);
    if (!vm_->loadFromFile(path, slug)) {
        host.toast(vm_->errorMsg()[0] ? vm_->errorMsg() : "Bad KBC", ToastTone::Err);
        vm_.reset();
        return false;
    }

    view_ = View::Running;
    backHeld_ = false;
    lastVmTickMs_ = host.nowMs();
    confirmingSnap_ = false;
    host.clearConfirm();

    vm_->debug.session = session;
    vm_->debug.lastPoll = millis();
    vm_->debug.breakpoint = breakpoint;
    vm_->mount(host);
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

void AddonsModule::reloadVm(ui::UiHost& host) {
    char slug[41];
    strcpy(slug, vm_->slug());
    launchVm(host, slug);
}

void AddonsModule::stopVm(ui::UiHost& host, bool showToast) {
    vm_.reset();
    reloadPending_ = reloadSnap_ = false;
    backHeld_ = false;
    if (view_ == View::Running) {
        view_ = View::List;
        if (showToast) host.toast("Stopped", ToastTone::Info);
        host.invalidate(Dirty::All);
    }
}

void AddonsModule::onTick(ui::UiHost& host, uint32_t nowMs) {
    if (next_.slug[0] != '\0') {
        tryAutoLaunch(host);
        return;
    }

    if (view_ == View::Find) {
        // A live preview uses only directory entries. Wait for typing to
        // settle and never scan again for cursor movement or display draws.
        if (filesChanged_) {
            scanLittleFs(host);
            updateMatches(host);
        } else if (search_.pending && nowMs - search_.editedAt >= 150u) {
            updateMatches(host);
        }
        return;
    }
    if (filesChanged_ && view_ != View::Running) {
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
    if (reloadSnap_ != reloadPending_) {
        reloadSnap_ = reloadPending_;
        host.invalidate(Dirty::StatusBar | Dirty::Footer);
    }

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
        // A step can leave the VM paused at a new PC without an intervening
        // running frame. Its status and partially built display list changed.
        const bool resumed = vm_->debug.resume;
        vm_->tick(host, nowMs);
        if (resumed || pausedSnap_ != vm_->debug.paused) {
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
    if (next_.slug[0]) return ui::ScreenResult::Stay;
    if (view_ == View::Find) {
        editSearch(host, action);
        return ui::ScreenResult::Stay;
    }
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
        if (reloadPending_ && reloadSnap_ && action.isPress() && (action.mods & KeyMod::Fn) &&
            action.raw && action.raw->code == KeyCode::Enter) {
            reloadVm(host);
            return ui::ScreenResult::Stay;
        }
        if (vm_->hasError()) {
            if (action.isBack()) stopVm(host, false);
            else if (action.isSelect() && action.isPress()) reloadVm(host);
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

    if (filesChanged_) {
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
        if (view_ == View::List) {
            if (!filter_[0]) return ui::ScreenResult::Pop;
            filter_[0] = 0;
            pageStart_ = 0;
            scanLittleFs(host);
            return ui::ScreenResult::Stay;
        }
        view_ = View::List;
        host.invalidate(Dirty::All);
        return ui::ScreenResult::Stay;
    }
    if (view_ == View::List && action.isPress() && (action.ch == 'f' || action.ch == 'F')) {
        openSearch(host);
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
            scanLittleFs(host, false);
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

} // namespace krax
