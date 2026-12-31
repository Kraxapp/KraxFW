#include "I2cScannerModule.hpp"
#include "hal/BoardPins.hpp"
#include "hal/Peripherals.hpp"
#include "ui/Layout.hpp"
#include <Wire.h>
#include <cstdio>

namespace krax {

void I2cScannerModule::onEnter(AppContext& ctx) {
    useGrove_ = false;
    startScan(ctx);
}

bool I2cScannerModule::statusContext(const AppContext& ctx, char* out, size_t maxLen, uint16_t& outColor) const {
    const auto& t = ctx.getTheme(ctx.config);
    outColor = error_ != Error::None ? t.danger : useGrove_ ? t.warn : t.accentBright;
    if (running()) snprintf(out, maxLen, "%u%%", scan_.progress());
    else if (error_ != Error::None) snprintf(out, maxLen, "ERROR");
    else snprintf(out, maxLen, "%s %u", useGrove_ ? "EXT" : "INT", scan_.count());
    return true;
}

void I2cScannerModule::startScan(AppContext& ctx) {
    grove_.end();
    scan_ = {};
    list_ = {};
    const bool ready = useGrove_ ? grove_.begin(Wire1, BoardPins::kGroveSda, BoardPins::kGroveScl, 100000)
                                 : ctx.hal.i2c.isReady();
    error_ = ready ? Error::None : Error::NotReady;
    ctx.requestDirty(Dirty::StatusBar | Dirty::Content);
}

void I2cScannerModule::onTick(AppContext& ctx, uint32_t) {
    if (!running()) return;
    const auto previousCount = scan_.count();
    error_ = (useGrove_ ? grove_ : ctx.hal.i2c).scanStep(scan_);
    if (!running()) {
        grove_.end();
        ctx.requestDirty(Dirty::StatusBar | Dirty::Content);
    }
    if (scan_.count() != previousCount) {
        for (auto i = previousCount; i < scan_.count(); ++i) {
            if (scan_.address(i) == restoreAddress_) list_.selected = i;
        }
        list_.configure(scan_.count(), 4);
        ctx.requestDirty(Dirty::Content);
    }
}

ModuleResult I2cScannerModule::onInput(AppContext& ctx, const KeyEvent& ev) {
    if (ev.isBack()) return ModuleResult::Exit;

    if (ev.type == KeyEventType::Press && ev.code == KeyCode::Tab) {
        useGrove_ = !useGrove_;
        restoreAddress_ = 0;
        startScan(ctx);
        ctx.showToastTone(useGrove_ ? "Grove G2/G1" : "Internal G8/G9", ToastTone::Info);
        return ModuleResult::Stay;
    }

    if (ev.type == KeyEventType::Press && ev.isSelect()) {
        if (!running()) {
            restoreAddress_ = scan_.address(list_.selected);
            startScan(ctx);
        }
        return ModuleResult::Stay;
    }

    if (ev.isUp() || ev.isDown() || ev.isLeft() || ev.isRight()) {
        restoreAddress_ = 0;
        if (list_.move((ev.isUp() || ev.isLeft()) ? -1 : 1, true)) {
            ctx.requestDirty(Dirty::Content);
        }
    }
    return ModuleResult::Stay;
}

void I2cScannerModule::onRender(AppContext& ctx, ui::BandPainter& p) {
    const auto& t = ctx.getTheme(ctx.config);

    const int16_t hdrY = static_cast<int16_t>(ui::Layout::kContentY + 4);
    if (p.intersects(hdrY, 16)) {
        ui::drawCard(p, t, {6, hdrY, 228, 16});
        p.drawTextMidLeft(useGrove_ ? "Grove Bus · G2/G1" : "Internal Bus · G8/G9",
                          10, static_cast<int16_t>(hdrY + 8), t.textSecondary, ui::FontRole::Micro);
        char cntBuf[14];
        if (error_ != Error::None) snprintf(cntBuf, sizeof(cntBuf), "RETRY");
        else if (running()) snprintf(cntBuf, sizeof(cntBuf), "SCANNING");
        else snprintf(cntBuf, sizeof(cntBuf), "%u FOUND", scan_.count());
        ui::drawBadge(p, t, ui::Layout::kW - 8, static_cast<int16_t>(hdrY + 8),
                      cntBuf, useGrove_ ? t.bg : t.accentBright, useGrove_ ? t.warn : t.accentSoft);
    }

    if (error_ != Error::None || (!scan_.count() && running())) {
        const char* message = error_ == Error::Timeout ? "I2C timeout" :
                              error_ == Error::None ? "Checking devices" : "Bus unavailable";
        ui::drawEmptyState(p, t, message, running() ? "Esc to cancel" : "Check wiring, Enter to retry",
                           false, Category::System, {6, 39, 228, 79});
        return;
    }
    if (!scan_.count()) {
        ui::drawEmptyState(p, t, "No I2C devices",
                           useGrove_ ? "Check Grove G2/G1 wiring" : "Enter to rescan G8/G9",
                           false, Category::System, {6, 39, 228, 79});
        return;
    }

    const int16_t startY = static_cast<int16_t>(ui::Layout::kContentY + 23);
    const int16_t rowH = 18;
    const int16_t gap = 2;
    const bool showScroll = scan_.count() > list_.visibleRows;
    const int16_t rowW = static_cast<int16_t>(ui::Layout::kW - (showScroll ? 16 : 12));

    for (uint16_t v = 0; v < list_.visibleRows; ++v) {
        const uint16_t idx = static_cast<uint16_t>(list_.scrollOffset + v);
        if (idx >= scan_.count()) break;
        const bool sel = (idx == list_.selected);
        const ui::Rect r{6, static_cast<int16_t>(startY + v * (rowH + gap)), rowW, rowH};
        if (!p.intersects(r.y, r.h)) continue;
        const int16_t cy = r.midY();

        if (sel) {
            p.fillRoundRect(r, 6, t.accent);
        } else {
            ui::drawCard(p, t, r);
        }

        char addrBuf[8];
        snprintf(addrBuf, sizeof(addrBuf), "0x%02X", scan_.address(idx));
        p.drawTextMidLeft(addrBuf, static_cast<int16_t>(r.x + 10), cy,
                          sel ? t.onAccent : t.accentBright, ui::FontRole::Mono);
        p.drawTextEllipsized(knownI2cDeviceName(scan_.address(idx)),
                             static_cast<int16_t>(r.x + 48), cy,
                             static_cast<int16_t>(r.w - 56),
                             sel ? t.onAccent : t.textPrimary,
                             sel ? ui::FontRole::Title : ui::FontRole::Body);
    }

    if (showScroll) {
        ui::drawScrollbar(p, t, ui::Layout::kW - 6, static_cast<int16_t>(startY + 2), 76,
                          list_.count, list_.visibleRows, list_.scrollOffset, true);
    }
}

const ui::KeyHint* I2cScannerModule::footerHints(size_t& outCount) const {
    static constexpr ui::KeyHint kHints[] = {
        {"Tab", "Bus"}, {"Ent", "Scan"}, {"Esc", "Back"}
    };
    outCount = 3;
    return kHints;
}

} // namespace krax
