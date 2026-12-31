#include "SystemOverlays.hpp"
#include "core/OtaSession.hpp"
#include <cstdio>

namespace krax::ui {

namespace {
constexpr Rect kUpdateBar{18, 57, 204, 7};
constexpr Rect kUpdateHeader{14, 24, 212, 28};
constexpr Rect kPercent{166, 24, 60, 28};

bool verifying(uint8_t progress) {
    return progress >= OtaSession::kVerifyProgress;
}

void drawUpdateHeading(BandPainter& p, const Theme& t, uint8_t progress, bool includeLabel) {
    if (includeLabel) {
        p.drawTextMidLeft(verifying(progress) ? "Verifying image" : "Writing firmware",
                          18, 38, t.textPrimary, FontRole::Title);
    }
    char percent[8];
    snprintf(percent, sizeof(percent), "%u%%", progress);
    p.drawTextMidRight(percent, Layout::kPanel.right() - 12, 38, t.accentBright, FontRole::Heading);
}
} // namespace

void drawUpdatePanel(BandPainter& p, const Theme& t, uint8_t progress) {
    drawCard(p, t, Layout::kPanel);
    if (p.intersects(kUpdateHeader.y, kUpdateHeader.h)) drawUpdateHeading(p, t, progress, true);
    drawProgressBar(p, t, kUpdateBar, progress, t.accent);
    p.drawTextMidLeft("Keep the USB cable connected", 18, 82, t.textPrimary);
    p.drawTextMidLeft("Restarts after verification", 18, 100, t.textSecondary, FontRole::Micro);
}

void redrawUpdateProgress(DirtyCanvas& canvas, const Theme& t, uint8_t previous, uint8_t next) {
    const bool labelChanged = verifying(previous) != verifying(next);
    canvas.render(labelChanged ? kUpdateHeader : kPercent, t.surface, [&](BandPainter& p) {
        drawUpdateHeading(p, t, next, labelChanged);
    });
    canvas.render(kUpdateBar, t.surface, [&](BandPainter& p) {
        drawProgressBar(p, t, kUpdateBar, next, t.accent);
    });
}

void drawShortcutPanel(BandPainter& p, const Theme& t, bool home, uint16_t rows) {
    static constexpr const char* ranges[] = {"-", "1", "1-2", "1-3", "1-4", "1-5"};
    const char* numberKeys = home ? "1-6" : ranges[rows < 5 ? rows : 5];
    const KeyHint keys[] = {
        {"A", "Add-ons"}, {"S", "Settings"}, {"I", "System info"}, {"B", "Battery"},
        {"W", "WiFi setup"}, {"R", "Remote"}, {numberKeys, home ? "Category" : "Open row"},
        home ? KeyHint{"V", "Style"} : KeyHint{"Tab", "Next row"},
    };
    for (int16_t i = 0; i < 8; ++i) {
        const Rect card{static_cast<int16_t>(6 + 116 * (i % 2)), static_cast<int16_t>(20 + 25 * (i / 2)), 112, 23};
        if (!p.intersects(card.y, card.h)) continue;
        drawCard(p, t, card);
        p.drawTextMidCentered(keys[i].key, card.x + 16, card.midY(), t.accentBright, FontRole::Mono);
        p.drawTextEllipsized(keys[i].label, card.x + 32, card.midY(), 76, t.textPrimary, FontRole::Body);
    }
}

} // namespace krax::ui
