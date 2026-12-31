#include "AppKernel.hpp"
#include "SystemOverlays.hpp"
#include "BoardConfig.hpp"
#include "core/MemoryStats.hpp"
#include "modules/ModuleRegistry.hpp"

namespace krax {

void AppKernel::renderStatus(const NavEntry& top, uint32_t nowMs, bool updating) {
    const auto& t = theme();
    ui::StatusBarModel sb{};
    sb.lift = navPulse_.frame == 1 || navPulse_.frame == 2 ? 1 : 0;
    sb.isHome = (top.kind == ScreenKind::Home);
    sb.title = sb.isHome ? "Krax" : FirmwareInfo::kName;
    if (sb.isHome) sb.fwVersion = FirmwareInfo::kVersion;
    char ctxBuf[16]{};
    uint16_t ctxCol = t.accentBright;

    if (updating || shortcuts_) {
        sb.isHome = false;
        sb.fwVersion = nullptr;
        sb.title = updating ? "USB update" : "Keyboard shortcuts";
        sb.module = updating ? ui::ModuleIcon::Chip : ui::ModuleIcon::Keycap;
    } else if (top.kind != ScreenKind::Module) {
        if (top.kind == ScreenKind::Category) {
            sb.category = categoryView_.category();
            sb.title = categoryTitle(static_cast<Category>(top.index));
        }
        if (hal_.hid.isBleConnected()) {
            sb.contextLabel = "BT";
            sb.contextColor = t.ok;
        } else if (hal_.hid.isUsbMounted()) {
            sb.contextLabel = "USB";
            sb.contextColor = t.ok;
        } else if (services_.net.state() == NetState::WpsListening) {
            sb.contextLabel = "WPS";
            sb.contextColor = t.accentBright;
        } else if (services_.net.isConnected()) {
            sb.contextLabel = "WiFi";
            sb.contextColor = t.ok;
        }
    } else if (top.kind == ScreenKind::Module && ModuleRegistry::active()) {
        auto* mod = ModuleRegistry::active();
        if (const auto* item = ModuleRegistry::entryAt(activeModuleIdx_)) sb.module = item->desc.icon;
        if (const ui::Screen* scr = mod->asScreen()) {
            if (const char* mt = scr->title()) sb.title = mt;
            if (scr->statusChip(*this, ctxBuf, sizeof(ctxBuf), ctxCol)) {
                sb.contextLabel = ctxBuf;
                sb.contextColor = ctxCol;
            }
            sb.scanRailPhase = scr->scanRailPhase(nowMs);
        } else {
            if (const char* mt = mod->screenTitle()) sb.title = mt;
            if (mod->statusContext(ctx_, ctxBuf, sizeof(ctxBuf), ctxCol)) {
                sb.contextLabel = ctxBuf;
                sb.contextColor = ctxCol;
            }
            sb.scanRailPhase = mod->scanRailPhase(nowMs);
        }
    }

    sb.batteryAvailable = hal_.power.telemetry().fresh();
    sb.batteryPct = hal_.power.getBatteryPercent();
    sb.powerState = hal_.power.state();
    sb.showHeapHud = config_.showHeapHud;
    if (sb.showHeapHud) {
        sb.freeHeapBytes = currentFreeHeap();
        sb.cpuLoadPct = currentLoadStats().cpuPct;
    }
    sb.capsLock = (hal_.keyboard.modifiers() & KeyMod::Caps) != 0;

    // StatusBar height is 16px = exactly one single strip transfer (<1 ms SPI)
    canvas_.render(ui::Layout::kStatusBar, t.bg, [&](ui::BandPainter& p) {
        ui::drawStatusBar(p, t, sb);
    });
}

void AppKernel::renderFooter(const NavEntry& top, uint32_t nowMs, bool updating) {
    const auto& t = theme();
    const bool toastVisible = toastText_[0] != '\0' && static_cast<int32_t>(toastUntilMs_ - nowMs) > 0;
    size_t hintCount = 0;
    const ui::KeyHint* hints = nullptr;
    if (updating) {
        static constexpr ui::KeyHint cancel[] = {{"Esc", "Cancel update"}};
        hints = cancel;
        hintCount = 1;
    } else if (shortcuts_) {
        static constexpr ui::KeyHint help[] = {{"Key", "Launch"}, {"Esc", "Close"}};
        static constexpr ui::KeyHint grid[] = {{"G", "Grid"}, {"Key", "Launch"}, {"Esc", "Close"}};
        static constexpr ui::KeyHint list[] = {{"G", "List"}, {"Key", "Launch"}, {"Esc", "Close"}};
        const bool home = top.kind == ScreenKind::Home;
        hints = home && home_.style() == 0 ? grid : home && home_.style() == 3 ? list : help;
        hintCount = hints == help ? 2 : 3;
    } else if (top.kind == ScreenKind::Home) {
        hints = home_.footerHints(hintCount);
    } else if (top.kind == ScreenKind::Category) {
        hints = categoryView_.footerHints(hintCount);
    } else if (top.kind == ScreenKind::Module && ModuleRegistry::active()) {
        if (textEditor_.active()) {
            hints = textEditor_.footerHints(hintCount);
        } else if (const ui::Screen* scr = ModuleRegistry::active()->asScreen()) {
            hints = scr->footerHints(hintCount);
        } else {
            hints = ModuleRegistry::active()->footerHints(hintCount);
        }
    }

    canvas_.render(ui::Layout::kFooter, t.bg, [&](ui::BandPainter& p) {
        ui::drawFooterHints(p, t, hints, hintCount,
                            toastVisible && !updating ? toastText_ : nullptr, toastTone_,
                            toastPulse_.frame, pressedKey_);
    });
}

void AppKernel::renderDirty(uint32_t nowMs) {
    const auto* top = nav_.top();
    if (!top) return;
    if (deepSleeping_) return;
    const bool updating = usbProvisioner_.isOtaActive();
    const bool overlay = updating || shortcuts_;
    const auto previousProgress = updateProgress_;
    bool progressOnly = false;
    if (updating) {
        const auto pct = usbProvisioner_.progress();
        if (updateProgress_ == 0xff) dirty_ = Dirty::All;
        else if (pct != updateProgress_) {
            progressOnly = !(dirty_ & Dirty::Content);
            dirty_ |= Dirty::Content;
        }
        updateProgress_ = pct;
    } else if (updateProgress_ != 0xff) {
        updateProgress_ = 0xff;
        dirty_ = Dirty::All;
    }
    const bool homeDue = !overlay && top->kind == ScreenKind::Home && home_.due(nowMs);
    const bool rowDue = !overlay && top->kind == ScreenKind::Category && categoryView_.advance(nowMs);
    if (dirty_ == Dirty::None && !homeDue && !rowDue) return;
    const auto& t = theme();

    if (dirty_ & Dirty::StatusBar) renderStatus(*top, nowMs, updating);

    if (overlay) {
        if (progressOnly) {
            ui::redrawUpdateProgress(canvas_, t, previousProgress, updateProgress_);
        } else if (dirty_ & Dirty::Content) {
            canvas_.render(ui::Layout::kContent, t.bg, [&](ui::BandPainter& p) {
                if (updating) ui::drawUpdatePanel(p, t, updateProgress_);
                else ui::drawShortcutPanel(p, t, top->kind == ScreenKind::Home, categoryView_.shortcutCount());
            });
        }
    } else if (top->kind == ScreenKind::Home && (homeDue || (dirty_ & Dirty::Content) ||
                                          home_.style() != config_.homeStyle)) {
        const bool styleChanged = (home_.style() != config_.homeStyle);
        if (styleChanged) home_.setStyle(config_.homeStyle);
        const HomeStatus hst{
            hal_.hid.isUsbMounted(),
            hal_.hid.isBleConnected(),
            hal_.power.telemetry().lowBattery(),
        };
        home_.paint(canvas_, t, nowMs, styleChanged || (dirty_ & Dirty::Content) != 0, hst);
    } else if ((dirty_ & Dirty::Content) || rowDue) {
        auto region = ui::Layout::kContent;
        if (rowDue && !(dirty_ & Dirty::Content)) {
            const auto row = categoryView_.selectedRow();
            region.y = row.y;
            region.h = row.h;
        }
        canvas_.render(region, t.bg, [&](ui::BandPainter& p) {
            if (top->kind == ScreenKind::Category) {
                categoryView_.render(p, t);
            } else if (top->kind == ScreenKind::Module && ModuleRegistry::active()) {
                if (textEditor_.active()) {
                    textEditor_.draw(p, *this);
                } else if (ui::Screen* scr = ModuleRegistry::active()->asScreen()) {
                    scr->onDraw(*this, p);
                } else {
                    ModuleRegistry::active()->onRender(ctx_, p);
                }
            }
        });
    }

    if (dirty_ & Dirty::Footer) renderFooter(*top, nowMs, updating);
    dirty_ = Dirty::None;
}

} // namespace krax
