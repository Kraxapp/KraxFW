#include "SettingsModule.hpp"
#include "core/HomeModel.hpp"
#include "services/ServiceHub.hpp"
#include "ui/Theme.hpp"
#include <cstdio>

namespace krax {

namespace {

enum SettingId : uint16_t {
    kBrightness = 0,
    kDimTimeout,
    kTheme,
    kInterface,
    kHeapHud,
    kLegendNav,
    kResetDefaults,
    kReboot,
    kDeepSleep,
};

struct SettingsCtx {
    ServiceHub* svc = nullptr;
    ui::UiHost* host = nullptr;
    mutable char buf[24]{};
};

void readBrightness(const void* context, ui::FormRowState& out) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    const auto& cfg = ctx.svc->config;
    snprintf(ctx.buf, sizeof(ctx.buf), "%u%%", cfg.brightness);
    out.value = ctx.buf;
    out.percent = cfg.brightness;
}

void adjBrightness(void* context, int8_t dir, bool repeat) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    const int8_t step = repeat ? static_cast<int8_t>(dir * 5) : dir;
    ctx.svc->settings.adjustBrightness(step);
    ctx.host->markConfigDirty();
}

void readDim(const void* context, ui::FormRowState& out) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    const uint16_t sec = ctx.svc->config.dimTimeoutSec;
    if (sec == 0) snprintf(ctx.buf, sizeof(ctx.buf), "Off");
    else snprintf(ctx.buf, sizeof(ctx.buf), "%us", sec);
    out.value = ctx.buf;
}

void adjDim(void* context, int8_t dir, bool) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    ctx.svc->settings.stepDimTimeout(dir);
    ctx.host->markConfigDirty();
}

void readTheme(const void* context, ui::FormRowState& out) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    const auto& cfg = ctx.svc->config;
    const auto& t = ui::themeByIndex(cfg.themeIndex);
    snprintf(ctx.buf, sizeof(ctx.buf), "%s %u/%u", t.name,
             static_cast<unsigned>(cfg.themeIndex + 1),
             static_cast<unsigned>(ui::kThemeCount));
    out.value = ctx.buf;
    out.hasSwatch = true;
    out.swatchColor = t.accentBright;
}

void adjTheme(void* context, int8_t dir, bool) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    const uint8_t idx = ctx.svc->settings.stepTheme(dir);
    ctx.host->applyTheme(idx);
    ctx.host->markConfigDirty();
}

void readInterface(const void* context, ui::FormRowState& out) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    const uint8_t s = ctx.svc->config.homeStyle < HomeModel::kStyleCount
        ? ctx.svc->config.homeStyle : 0;
    out.value = HomeModel::kStyleNames[s];
    out.valueColor = ctx.host->theme().accentBright;
}

void adjInterface(void* context, int8_t dir, bool) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    ctx.svc->settings.stepHomeStyle(dir);
    ctx.host->markConfigDirty();
}

void readHeapHud(const void* context, ui::FormRowState& out) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    out.toggled = ctx.svc->config.showHeapHud;
}

void adjHeapHud(void* context, int8_t dir, bool) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    ctx.svc->settings.setHeapHud(dir > 0);
    ctx.host->markConfigDirty();
    ctx.host->invalidate(Dirty::StatusBar);
}

void selHeapHud(void* context, ui::UiHost& host) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    ctx.svc->settings.toggleHeapHud();
    host.markConfigDirty();
    host.invalidate(Dirty::StatusBar);
}

void readLegendNav(const void* context, ui::FormRowState& out) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    out.toggled = ctx.svc->config.keyLegendNav;
}

void adjLegendNav(void* context, int8_t dir, bool) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    ctx.svc->settings.setLegendNav(dir > 0);
    ctx.host->markConfigDirty();
}

void selLegendNav(void* context, ui::UiHost& host) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    ctx.svc->settings.toggleLegendNav();
    host.markConfigDirty();
}

void readReset(const void*, ui::FormRowState& out) { out.tag = "CLEAR"; }
void selReset(void* context, ui::UiHost& host) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    if (ctx.svc->settings.resetDefaults() != Error::None) {
        host.toast("Reset failed", ToastTone::Err);
        return;
    }
    host.applyTheme(ctx.svc->config.themeIndex);
    host.toast("Defaults restored", ToastTone::Ok);
}

void readReboot(const void*, ui::FormRowState& out) { out.tag = "EXEC"; }
void selReboot(void* context, ui::UiHost& host) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    if (ctx.svc->settings.reboot() != Error::None) host.toast("Save failed - reboot cancelled", ToastTone::Err);
}

void readSleep(const void*, ui::FormRowState& out) { out.tag = "G0 WAKE"; }
void selSleep(void* context, ui::UiHost& host) {
    const auto& ctx = *static_cast<const SettingsCtx*>(context);
    const auto err = ctx.svc->settings.deepSleep();
    if (err != Error::None) host.toast(SettingsService::sleepError(err), ToastTone::Err);
}

const ui::FormRowDef kRows[] = {
    {kBrightness,    ui::FormRowKind::Slider,        "Brightness",     readBrightness, adjBrightness, nullptr,           0},
    {kDimTimeout,    ui::FormRowKind::Value,         "Auto-Dim",       readDim,        adjDim,        nullptr,           0},
    {kTheme,         ui::FormRowKind::Value,         "Theme",          readTheme,      adjTheme,      nullptr,           0},
    {kInterface,     ui::FormRowKind::Value,         "Interface",      readInterface,  adjInterface,  nullptr,           0},
    {kHeapHud,       ui::FormRowKind::Toggle,        "Load & memory",       readHeapHud,    adjHeapHud,    selHeapHud,        0},
    {kLegendNav,     ui::FormRowKind::Toggle,        "Arrow legends",     readLegendNav,  adjLegendNav,  selLegendNav,      0},
    {kResetDefaults, ui::FormRowKind::ConfirmAction, "Reset Defaults", readReset,      nullptr,       selReset,          0},
    {kReboot,        ui::FormRowKind::ConfirmAction, "Reboot",         readReboot,     nullptr,       selReboot,         0},
    {kDeepSleep,     ui::FormRowKind::ConfirmAction, "Deep Sleep",     readSleep,      nullptr,       selSleep,          0},
};

} // namespace

void SettingsModule::onMount(ui::UiHost& host) {
    host_ = &host;
    themePicker_ = false;
    previewIdx_ = host.services().config.themeIndex;
    form_.configure(kRows, sizeof(kRows) / sizeof(kRows[0]), host.profile().visibleRows, 0);
    host.invalidate(Dirty::All);
}

void SettingsModule::onTick(ui::UiHost& host, uint32_t nowMs) {
    if (form_.advance(nowMs)) host.invalidate(Dirty::Content);
}

void SettingsModule::openThemePicker(ui::UiHost& host) {
    previewIdx_ = host.services().config.themeIndex;
    themePicker_ = true;
    host.clearConfirm();
    host.invalidate(Dirty::All);
}

bool SettingsModule::statusChip(const ui::UiHost& host, char* out, size_t maxLen, uint16_t& outColor) const {
    if (!themePicker_) {
        if (!host.services().settings.temporary()) return false;
        outColor = host.theme().warn;
        snprintf(out, maxLen, "TEMP");
        return true;
    }
    outColor = host.theme().accentBright;
    snprintf(out, maxLen, "TRY %u/%u",
             static_cast<unsigned>(previewIdx_ + 1),
             static_cast<unsigned>(ui::kThemeCount));
    return true;
}

ui::ScreenResult SettingsModule::handleThemePicker(ui::UiHost& host, const ui::InputAction& action) {
    const uint8_t count = static_cast<uint8_t>(ui::kThemeCount);
    constexpr uint8_t kCols = 3;
    auto& cfg = host.services().config;

    if (action.isBack()) {
        host.applyTheme(cfg.themeIndex);
        themePicker_ = false;
        host.toast("Preview cancelled", ToastTone::Info);
        host.invalidate(Dirty::All);
        return ui::ScreenResult::Stay;
    }
    if (action.isSelect() && action.isPress()) {
        themePicker_ = false;
        if (cfg.themeIndex != previewIdx_) host.markConfigDirty();
        host.applyTheme(previewIdx_);
        host.toast(ui::themeByIndex(cfg.themeIndex).name, ToastTone::Ok);
        host.invalidate(Dirty::All);
        return ui::ScreenResult::Stay;
    }
    if (action.isShortcut() && action.index < count) {
        previewIdx_ = action.index;
        host.previewTheme(previewIdx_);
        host.invalidate(Dirty::All);
        return ui::ScreenResult::Stay;
    }

    int32_t cur = static_cast<int32_t>(previewIdx_);
    bool moved = false;
    if (action.isRight() || (action.isAction() && !(action.mods & KeyMod::Shift))) {
        cur = (cur + 1) % count;
        moved = true;
    } else if (action.isLeft() || action.isAction()) {
        cur = (cur + count - 1) % count;
        moved = true;
    } else if (action.isDown()) {
        cur = (cur + kCols < count) ? (cur + kCols) : (cur % kCols);
        moved = true;
    } else if (action.isUp()) {
        if (cur >= kCols) {
            cur -= kCols;
        } else {
            const int32_t rows = (count + kCols - 1) / kCols;
            int32_t target = (rows - 1) * kCols + cur;
            while (target >= count) target -= kCols;
            cur = target;
        }
        moved = true;
    }
    if (moved) {
        previewIdx_ = static_cast<uint8_t>(cur);
        host.previewTheme(previewIdx_);
        host.invalidate(Dirty::All);
    }
    return ui::ScreenResult::Stay;
}

ui::ScreenResult SettingsModule::onAction(ui::UiHost& host, const ui::InputAction& action) {
    host_ = &host;

    if (themePicker_) {
        return handleThemePicker(host, action);
    }
    const auto* row = form_.currentRow();
    if (action.isPress() && (action.isAction() || (action.isSelect() && row && row->id == kTheme))) {
        openThemePicker(host);
        return ui::ScreenResult::Stay;
    }

    bool back = false;
    SettingsCtx ctx{&host.services(), &host};
    form_.handleAction(host, &ctx, action, back);
    return back ? ui::ScreenResult::Pop : ui::ScreenResult::Stay;
}

void SettingsModule::drawThemePicker(const ui::UiHost& host, ui::BandPainter& p) const {
    const auto& cur = host.theme();
    const auto& panel = host.profile().panelRect();
    constexpr uint8_t kCols = 3;
    constexpr uint8_t kRows = 4;
    constexpr int16_t kGapX = 4;
    constexpr int16_t kGapY = 3;
    const int16_t tileW = static_cast<int16_t>((panel.w - kGapX * (kCols - 1)) / kCols);
    const int16_t tileH = static_cast<int16_t>((panel.h - kGapY * (kRows - 1)) / kRows);

    for (uint8_t i = 0; i < ui::kThemeCount && i < kCols * kRows; ++i) {
        const auto& th = ui::kThemes[i];
        const uint8_t col = static_cast<uint8_t>(i % kCols);
        const uint8_t row = static_cast<uint8_t>(i / kCols);
        const ui::Rect r{
            static_cast<int16_t>(panel.x + col * (tileW + kGapX)),
            static_cast<int16_t>(panel.y + row * (tileH + kGapY)),
            tileW,
            tileH,
        };
        if (!p.intersects(r.y, r.h)) continue;

        const bool sel = (i == previewIdx_);
        p.fillRoundRect(r, 6, sel ? cur.accentBright : th.surface);
        const ui::Rect inner = r.inset(1, 1);
        p.fillRoundRect(inner, 4, th.surface);
        p.fillRoundRect(static_cast<int16_t>(inner.x + 3), static_cast<int16_t>(inner.y + 3),
                        6, static_cast<int16_t>(inner.h - 6), 2, th.bg);
        p.fillRoundRect(static_cast<int16_t>(inner.x + 5), static_cast<int16_t>(inner.y + 5),
                        6, static_cast<int16_t>(inner.h - 10), 2, th.accent);
        p.drawTextEllipsized(th.name, static_cast<int16_t>(inner.x + 15), inner.midY(),
                             static_cast<int16_t>(inner.w - 18),
                             sel ? th.accentBright : th.textPrimary,
                             sel ? ui::FontRole::Title : ui::FontRole::Micro);
    }
}

void SettingsModule::onDraw(const ui::UiHost& host, ui::BandPainter& p) {
    if (themePicker_) {
        drawThemePicker(host, p);
        return;
    }
    const SettingsCtx ctx{&host_->services(), host_};
    form_.draw(p, host, &ctx);
}

const ui::KeyHint* SettingsModule::footerHints(size_t& outCount) const {
    if (themePicker_) {
        static constexpr ui::KeyHint kPicker[] = {{"←→↑↓", "Try"}, {"Ent", "Keep"}, {"Esc", "Revert"}};
        outCount = 3;
        return kPicker;
    }
    if (host_) {
        if (host_->activeConfirmId() != 0xFFFF) {
            return form_.footerHints(*host_, outCount);
        }
        const auto* row = form_.currentRow();
        if (row && row->id == kTheme) {
            static constexpr ui::KeyHint kThemes[] = {{"←→", "Switch"}, {"Ent", "Palette"}, {"Esc", "Back"}};
            outCount = 3;
            return kThemes;
        }
        if (row && row->id < kHeapHud) {
            static constexpr ui::KeyHint kHints[] = {{"←→", "Adj"}, {"Tab", "Themes"}, {"Esc", "Back"}};
            outCount = 3;
            return kHints;
        }
        return form_.footerHints(*host_, outCount);
    }
    static constexpr ui::KeyHint kFallback[] = {{"←→", "Adj"}, {"Tab", "Themes"}, {"Esc", "Back"}};
    outCount = 3;
    return kFallback;
}

} // namespace krax
