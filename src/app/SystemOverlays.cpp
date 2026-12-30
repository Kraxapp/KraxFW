#include "SystemOverlays.hpp"
#include <cstdio>

namespace krax::ui {

void drawUpdatePanel(BandPainter& p, const Theme& t, uint8_t progress) {
    const auto& r = Layout::kPanel;
    drawCard(p, t, r);
    p.drawTextMidLeft(progress == 100 ? "Verifying image" : "Writing firmware",
                      18, 38, t.textPrimary, FontRole::Title);
    char percent[8];
    snprintf(percent, sizeof(percent), "%u%%", progress);
    p.drawTextMidRight(percent, r.right() - 12, 38, t.accentBright, FontRole::Heading);
    drawProgressBar(p, t, {18, 57, 204, 7}, progress, t.accent);
    p.drawTextMidLeft("Keep the USB cable connected", 18, 82, t.textPrimary);
    p.drawTextMidLeft("Restarts after verification", 18, 100, t.textSecondary, FontRole::Micro);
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
