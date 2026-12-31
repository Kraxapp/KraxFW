#pragma once

#include "core/TextInput.hpp"
#include "ui/Components.hpp"
#include "ui/Screen.hpp"
#include "vm/KraxVm.hpp"
#include <memory>
#include <cstddef>
#include <cstdint>

namespace krax {

class AddonsModule final : public ui::Screen {
public:
    void onMount(ui::UiHost& host) override;
    void onUnmount(ui::UiHost& host) override;
    void onTick(ui::UiHost& host, uint32_t nowMs) override;
    ui::ScreenResult onAction(ui::UiHost& host, const ui::InputAction& action) override;
    void onDraw(const ui::UiHost& host, ui::BandPainter& p) override;

    const char* title() const override;
    bool wantsRawKeys() const override;
    bool keepsAwake() const override { return vm_ && !vm_->hasError() && (vm_->keepAwake() || vm_->debug.paused); }
    bool statusChip(const ui::UiHost& host, char* out, size_t maxLen, uint16_t& outColor) const override;
    const ui::KeyHint* footerHints(size_t& outCount) const override;

    // USB callbacks run on the kernel loop. Only the next launch needs to
    // outlive the current screen.
    static void requestAutoLaunch(const char* slug, uint32_t session, uint16_t breakpoint);
    static void handleDebug(const char* line);
    static bool isRunning(const char* slug);
    static bool isPaused();
    static bool updatePending() { return mounted_ && mounted_->reloadPending_; }
    static bool notifyInstalled(const char* slug, const uint8_t* bytes, size_t size);
    static void notifyFilesChanged() { if (mounted_) mounted_->filesChanged_ = true; }

private:
    enum class View : uint8_t { List = 0, Find, Inspect, Running };

    struct AddonFile {
        char slug[41];
    };

    struct RenderCtx {
        const AddonsModule* self = nullptr;
        const ui::Theme* theme = nullptr;
    };

    static constexpr size_t   kMaxFiles = 20;
    static constexpr uint16_t kConfirmDeleteId = 1;
    static constexpr uint32_t kVmTickMs = 33;
    static constexpr uint32_t kBackHoldExitMs = 450;

    void scanLittleFs(ui::UiHost& host, bool preserve = true);
    void openSearch(ui::UiHost& host);
    void editSearch(ui::UiHost& host, const ui::InputAction& action);
    void updateMatches(ui::UiHost& host);
    void drawSearch(ui::BandPainter& painter, const ui::Theme& theme) const;
    void inspectSelected();
    void loadKbcMeta(const char* slug);
    void deleteSelected(ui::UiHost& host);
    bool launchVm(ui::UiHost& host, const char* slug, uint32_t session = 0,
                  uint16_t breakpoint = vm::kKbcInvalidFunc);
    void reloadVm(ui::UiHost& host);
    void stopVm(ui::UiHost& host, bool showToast = true);
    void tryAutoLaunch(ui::UiHost& host);

    static ui::ListItem provideItem(const void* ctx, uint16_t index);

    AddonFile    files_[kMaxFiles]{};
    size_t       count_ = 0;
    size_t       pageStart_ = 0;
    size_t       total_ = 0;
    ui::ListView list_{};
    View         view_ = View::List;

    struct Search {
        TextInput<40> input;
        static constexpr size_t kPreviewRows = 3;
        AddonFile preview[kPreviewRows]{};
        size_t matches = 0;
        uint32_t editedAt = 0;
        bool pending = false;
        bool failed = false;
    } search_{};
    char filter_[41]{};
    char filterTitle_[52]{};

    char         kbcTitle_[40]{};
    char         kbcDesc_[48]{};
    char         kbcPerms_[44]{};
    char         kbcStats_[40]{};
    size_t       kbcSizeBytes_ = 0;
    bool         kbcValid_ = false;
    bool         kbcRawKeys_ = false;

    std::unique_ptr<vm::KraxVm> vm_;
    uint32_t     lastVmTickMs_ = 0;
    uint32_t     lastLoadChipMs_ = 0;
    bool         backHeld_ = false;
    uint32_t     backPressMs_ = 0;
    bool         fsReady_ = false;
    bool         confirmingSnap_ = false;
    bool         pausedSnap_ = false;
    bool         launchedFromUsb_ = false;

    bool filesChanged_ = false;
    bool reloadPending_ = false;
    bool reloadSnap_ = false;
    static inline AddonsModule* mounted_ = nullptr;
    static vm::KraxVm* runningVm() { return mounted_ ? mounted_->vm_.get() : nullptr; }

    struct LaunchRequest {
        char slug[41]{};
        uint32_t session = 0;
        uint16_t breakpoint = vm::kKbcInvalidFunc;
    };
    static LaunchRequest next_;
};

static_assert(sizeof(AddonsModule) <= 3500, "AddonsModule must fit in ScreenModuleAdapter arena");
static_assert(alignof(AddonsModule) <= 8, "AddonsModule alignment exceeds arena alignment");

} // namespace krax
