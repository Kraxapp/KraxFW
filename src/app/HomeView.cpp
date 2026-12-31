#include "HomeView.hpp"
#include "modules/ModuleRegistry.hpp"
#include "ui/Layout.hpp"
#include <cstdio>

namespace krax {
namespace {
using ui::BandPainter;
using ui::FontRole;
using ui::Layout;
using ui::Theme;

static_assert(HomeModel::kEdges[HomeModel::kLast] == Layout::kContentH);
constexpr int16_t kListY = Layout::kContentY + 3, kListStep = 17, kRowH = 15;
constexpr ui::Rect kBytePose{16, 30, 76, 48};
constexpr int16_t kGridY = 20, kGridStep = 34, kTileH = 30;
static_assert(kGridY + ((kCategoryCount - 1) / 2) * kGridStep + kTileH <= Layout::kFooter.y);
static_assert(kListY + (kCategoryCount - 1) * kListStep + kRowH == Layout::kFooter.y - 3);

uint16_t midpoint565(uint16_t a, uint16_t b) {
    constexpr uint16_t mask = 0xF7DE;
    return static_cast<uint16_t>(((a & mask) >> 1) + ((b & mask) >> 1));
}

void formatCategoryTag(Category id, const HomeStatus& st, char* out, size_t maxLen) {
    if (id == Category::Remote) {
        if (st.btConnected) snprintf(out, maxLen, "BT ON");
        else if (st.usbConnected) snprintf(out, maxLen, "USB ON");
        else snprintf(out, maxLen, "USB / BT");
        return;
    }
    if (id == Category::Addons) {
        snprintf(out, maxLen, "KraxVM / USB");
        return;
    }
    const size_t n = ModuleRegistry::countInCategory(id, true);
    snprintf(out, maxLen, "%u %s", static_cast<unsigned>(n), n == 1 ? "tool" : "tools");
}

// Reactive Byte mascot (zero idle CPU/battery cost — redraws only on selection/status change)
void drawByte(BandPainter& p, const Theme& t, uint8_t visibleRow, Category selCat,
              const HomeStatus& st, uint8_t frame) {
    if (!p.intersects(26, 76)) return;
    constexpr int8_t lift[] = {2, -7, -5, -2, 0};
    const int dy = lift[frame];
    const auto ink = t.accent;
    const bool linked = st.usbConnected || st.btConnected;
    const bool sleepy = st.lowBattery;
    const bool excited = linked && selCat == Category::Remote;
    const int16_t clawLift = (excited ? -3 : 0) + dy;

    // Core pixel crab body
    p.fillRect(38, 52, 34, 7, ink);
    p.fillRect(30, 59, 50, 18, ink);
    p.fillRect(38, 77, 34, 7, ink);

    const int16_t gaze = static_cast<int16_t>(visibleRow);
    for (int side : {-1, 1}) {
        const auto block = [&](int dx, int y, int w, int h) {
            p.fillRect(55 + (side < 0 ? -dx - w : dx), y, w, h, ink);
        };
        // Antennae
        block(10, 38 + dy / 2, 7, 7);
        block(3, 45 + dy / 2, 7, 7 - dy / 2);
        // Claws (perk up when USB/BT Remote is active!)
        block(24, 65 + clawLift, 11, 7);
        block(31, 58 + clawLift, 4, 7);
        block(24, 58 + clawLift, 4, 7);
        // Feet
        block(3, 84, 7, 7);
        block(3, 91, 14, 7);

        // Reactive eyes
        const int16_t ex = static_cast<int16_t>(52 + side * 10);
        const int16_t ey = static_cast<int16_t>(61 + gaze);
        if (frame == 0) {
            p.fillRect(ex, ey + 4, 6, 2, t.onAccent);
        } else if (sleepy) {
            // Half-lidded sleepy eyes on low battery
            p.fillRect(ex, static_cast<int16_t>(ey + 4), 6, 4, t.onAccent);
        } else if (selCat == Category::Remote) {
            // Sleek sunglasses / visor look for Remote
            p.fillRect(ex, static_cast<int16_t>(ey + 1), 7, 5, t.onAccent);
        } else if (selCat == Category::WiFi || selCat == Category::Ble) {
            // Wide alert scanner eyes
            p.fillRect(ex, ey, 6, 8, t.onAccent);
            p.fillRect(static_cast<int16_t>(ex + (side < 0 ? 4 : 1)),
                       static_cast<int16_t>(ey + 2), 2, 2, ink);
        } else {
            p.fillRect(ex, ey, 6, 8, t.onAccent);
        }
    }

    // Reactive mouth / visor bridge
    if (selCat == Category::Remote && frame != 0) {
        p.fillRect(50, static_cast<int16_t>(63 + gaze), 10, 2, t.onAccent);
        // Subtle smile
        p.fillRect(51, 74, 8, 2, t.onAccent);
        p.fillRect(50, 73, 2, 2, t.onAccent);
        p.fillRect(58, 73, 2, 2, t.onAccent);
    } else if (sleepy) {
        p.fillRect(53, 75, 4, 2, t.onAccent);
    } else {
        p.fillRect(52, 74, 6, 3, t.onAccent);
    }

    if (frame == 1 || frame == 2) {
        const int x = frame == 1 ? 25 : 21;
        p.drawHLine(x - 3, 42, 7, t.accentBright);
        p.drawVLine(x, 39, 7, t.accentBright);
        p.fillRect(85, 48, 2, 2, t.accentBright);
    }

    // Contextual antenna accent: wireless wave for WiFi/BLE/Signals, green link dot for USB/BT
    if (linked) {
        p.fillCircle(72, 36, 3, t.ok);
    } else if (selCat == Category::WiFi || selCat == Category::Ble || selCat == Category::Signals) {
        p.drawArc(72, 39, 6, 5, 290.0f, 355.0f, t.accentBright);
        p.drawArc(72, 39, 9, 8, 295.0f, 350.0f, t.accentSoft);
    }
}

// All six category shortcuts fit alongside Byte. Moving the cursor changes
// only two rows and the face, so the list never needs to scroll.
constexpr ui::Rect categoryRow(uint8_t index) {
    return {106, static_cast<int16_t>(kListY + index * kListStep), 128, kRowH};
}

void drawKraxRow(BandPainter& p, const Theme& t, uint8_t i, uint8_t selected, const HomeStatus& st) {
    const auto row = categoryRow(i);
    if (!p.intersects(row.y, row.h)) return;
    const bool active = i == selected;
    const auto y = row.midY();
    const auto& cat = kCategories[i];
    const char number[] = {static_cast<char>('1' + i), 0};
    p.fillRoundRect(row.x, row.y, row.w, row.h, 5, active ? t.accent : t.surface);
    p.drawTextMidLeft(number, 114, y, active ? t.onAccent : t.textDim, FontRole::Mono);
    ui::drawCategoryIcon(p, cat.id, 132, y, active ? t.onAccent : t.accentBright);
    p.drawTextEllipsized(cat.title, 145, y, 65, active ? t.onAccent : t.textPrimary,
                         active ? FontRole::Title : FontRole::Body);
    if (active) {
        p.drawTextMidRight("→", 226, y, t.onAccent, FontRole::Title);
    } else if (cat.id == Category::Remote && (st.usbConnected || st.btConnected)) {
        p.fillCircle(222, y, 2, t.ok);
    }
}

void drawKraxList(BandPainter& p, const Theme& t, uint8_t selected, const HomeStatus& st, uint8_t frame,
                  bool poseOnly) {
    if (!poseOnly) ui::drawCard(p, t, {6, kListY, 96, 100});
    drawByte(p, t, selected, kCategories[selected].id, st, frame);
    if (poseOnly) return;
    p.drawTextMidCentered("Byte", 54, 108, t.accentBright, FontRole::Micro);
    for (uint8_t i = 0; i < kCategoryCount; ++i) drawKraxRow(p, t, i, selected, st);
}

// Style 0b: Krax balanced 2x3 Keycap Grid
void drawKraxGrid(BandPainter& p, const Theme& t, uint8_t selected, const HomeStatus& st) {
    const bool linked = st.usbConnected || st.btConnected;
    for (uint8_t i = 0; i < kCategoryCount; ++i) {
        const int16_t y = static_cast<int16_t>(kGridY + (i / 2) * kGridStep);
        if (!p.intersects(y, kTileH)) continue;
        const int16_t x = static_cast<int16_t>(6 + (i % 2) * 116);
        const bool active = i == selected;
        const auto color = active ? t.onAccent : t.textPrimary;
        const char number[] = {static_cast<char>('1' + i), 0};
        p.fillRoundRect(x, y, 112, kTileH, 6, active ? t.accent : t.surface);
        ui::drawCategoryIcon(p, kCategories[i].id, static_cast<int16_t>(x + 15),
                             static_cast<int16_t>(y + 15), active ? t.onAccent : t.accentBright, 1);
        p.drawTextMidLeft(kCategories[i].title, static_cast<int16_t>(x + 27),
                          static_cast<int16_t>(y + 15), color, FontRole::Title);
        if (!active && kCategories[i].id == Category::Remote && linked) {
            p.fillCircle(static_cast<int16_t>(x + 93), static_cast<int16_t>(y + 15), 2, t.ok);
        }
        p.drawTextMidRight(number, static_cast<int16_t>(x + 106), static_cast<int16_t>(y + 15),
                           active ? color : t.textDim, FontRole::Mono);
    }
}

// Style 1: Deck (Bento featured card + crisp right dock)
void drawDeck(BandPainter& p, const Theme& t, uint8_t selected, uint8_t offset, const HomeStatus& st, int lift, bool poseOnly) {
    const auto& cat = kCategories[selected];
    const ui::Rect hero{6, 21, 130, 95};
    if (!poseOnly) ui::drawCard(p, t, hero);

    // Icon badge
    p.fillRoundRect(static_cast<int16_t>(hero.x + 10), static_cast<int16_t>(hero.y + 10), 32, 32, 9, t.accentSoft);
    ui::drawCategoryIcon(p, cat.id, static_cast<int16_t>(hero.x + 26),
                         static_cast<int16_t>(hero.y + 26 + lift), t.accentBright, 2);

    if (poseOnly) return;

    // Dynamic count / status tag
    char tag[14];
    formatCategoryTag(cat.id, st, tag, sizeof(tag));
    const bool isLiveRemote = cat.id == Category::Remote && (st.usbConnected || st.btConnected);
    ui::drawBadge(p, t, static_cast<int16_t>(hero.right() - 10), static_cast<int16_t>(hero.y + 20),
                  tag,
                  isLiveRemote ? t.bg : t.accentBright,
                  isLiveRemote ? t.ok : t.bg);

    p.drawTextEllipsized(cat.title, static_cast<int16_t>(hero.x + 11), static_cast<int16_t>(hero.y + 59),
                         static_cast<int16_t>(hero.w - 22), t.textPrimary, FontRole::Heading);
    p.drawTextEllipsized(cat.shortDesc, static_cast<int16_t>(hero.x + 11), static_cast<int16_t>(hero.y + 80),
                         static_cast<int16_t>(hero.w - 22), t.textSecondary, FontRole::Micro);

    constexpr uint8_t kVis = 4;
    for (uint8_t v = 0; v < kVis; ++v) {
        const uint8_t i = static_cast<uint8_t>(offset + v);
        if (i >= kCategoryCount) break;
        const int16_t y = static_cast<int16_t>(21 + v * 24);
        if (!p.intersects(y, 21)) continue;
        const bool active = i == selected;
        const ui::Rect pill{142, y, 86, 21};
        if (!p.intersects(pill.y, pill.h)) continue;
        p.fillRoundRect(pill, 6, active ? t.accent : t.surface);
        const char num[] = {static_cast<char>('1' + i), 0};
        p.drawTextMidLeft(num, static_cast<int16_t>(pill.x + 7), pill.midY(),
                          active ? t.onAccent : t.textDim, FontRole::Mono);
        p.drawTextEllipsized(kCategories[i].title, static_cast<int16_t>(pill.x + 18), pill.midY(),
                             static_cast<int16_t>(pill.w - 24),
                             active ? t.onAccent : t.textPrimary,
                             active ? FontRole::Title : FontRole::Body);
    }
    ui::drawScrollbar(p, t, 233, 23, 91, kCategoryCount, kVis, offset, true);
}

// Style 2: Imprint (Swiss editorial hero card + giant Krax sigil + bottom icon dock)
void drawImprint(BandPainter& p, const Theme& t, uint8_t selected, const HomeStatus& st, int lift, bool poseOnly) {
    const auto& cat = kCategories[selected];
    const auto poster = Layout::kPanel;
    if (!p.intersects(poster.y, poster.h)) return;
    p.fillRoundRect(poster, 6, t.accent);

    // Oversized pixel emblem
    const uint16_t markCol = midpoint565(t.accent, midpoint565(t.accent, t.onAccent));
    ui::drawCategoryIcon(p, cat.id, 192, 66 + lift, markCol, 4);

    if (poseOnly) return;

    // Top-left index counter (03 / 06) + live tag
    char idx[14];
    snprintf(idx, sizeof(idx), "0%u / 0%u", static_cast<unsigned>(selected + 1),
             static_cast<unsigned>(kCategoryCount));
    p.drawTextMidLeft(idx, 18, 33, midpoint565(t.onAccent, t.accent), FontRole::Mono);

    char tag[14];
    formatCategoryTag(cat.id, st, tag, sizeof(tag));
    p.drawTextMidLeft(tag, 70, 33, t.onAccent, FontRole::Micro);

    // Bold category title + description
    p.drawTextMidLeft(cat.title, 18, 57, t.onAccent, FontRole::Hero);
    p.drawTextMidLeft(cat.shortDesc, 18, 76, midpoint565(t.onAccent, t.accent), FontRole::Body);

    // Bottom 6-icon horizontal dock inside poster
    const int16_t dockY = 100;
    for (uint8_t i = 0; i < kCategoryCount; ++i) {
        const int16_t cx = static_cast<int16_t>(26 + i * 24);
        const bool active = i == selected;
        if (active) {
            p.fillRoundRect(static_cast<int16_t>(cx - 11), static_cast<int16_t>(dockY - 10), 22, 20, 6, t.onAccent);
            ui::drawCategoryIcon(p, kCategories[i].id, cx, dockY, t.accent, 1);
        } else {
            ui::drawCategoryIcon(p, kCategories[i].id, cx, dockY,
                                 midpoint565(t.onAccent, t.accent), 1);
        }
    }
}

// Style 3a: Eclipse (Horizon arc + crisp centered typography + bottom 6-icon dock)
constexpr int16_t eclipseCenter(uint8_t index) {
    return static_cast<int16_t>(25 + index * 38);
}

void drawEclipseHero(BandPainter& p, const Theme& t, uint8_t selected, int lift, bool poseOnly) {
    if (poseOnly) {
        ui::drawCategoryIcon(p, kCategories[selected].id, eclipseCenter(selected), 100 + lift, t.onAccent);
        return;
    }
    ui::drawCard(p, t, Layout::kPanel);
    const int16_t cx = 120;
    // Decorative twin horizon arcs tucked cleanly beneath the headline (zero text overlap!)
    p.drawArc(cx, 152, 132, 131, 215.0f, 325.0f, t.surfaceHi);
    p.drawArc(cx, 158, 128, 127, 222.0f, 318.0f, t.accentSoft);
    // Subtle corner star sparks
    p.fillRect(28, 31, 2, 2, t.accentSoft);
    p.fillRect(212, 34, 2, 2, t.accentSoft);
    p.fillRect(46, 56, 1, 1, t.textDim);
    p.fillRect(194, 52, 1, 1, t.textDim);

    // Centered category headline + description
    const auto& cat = kCategories[selected];
    ui::drawKraxMark(p, cx, 28, t.accentBright, 1);
    p.drawTextMidCentered(cat.title, cx, 50, t.textPrimary, FontRole::Hero);
    p.drawTextMidCentered(cat.shortDesc, cx, 71, t.textSecondary, FontRole::Micro);

    // Sleek 6-icon bottom dock (all categories immediately visible)
    const int16_t dockY = 100;
    for (uint8_t i = 0; i < kCategoryCount; ++i) {
        const int16_t ix = eclipseCenter(i);
        const bool active = i == selected;
        if (active) {
            p.fillRoundRect(static_cast<int16_t>(ix - 16), static_cast<int16_t>(dockY - 12),
                            32, 24, 7, t.accent);
        }
        ui::drawCategoryIcon(p, kCategories[i].id, ix, dockY + (active ? lift : 0),
                             active ? t.onAccent : t.textSecondary, 1);
    }
}

// Style 3b: Eclipse scrolled drawer (compact 4-row vertical list)
void drawEclipseDrawer(BandPainter& p, const Theme& t, uint8_t selected, uint8_t offset,
                       const HomeStatus& st) {
    ui::drawCard(p, t, {6, 20, 228, 15}, true);
    p.drawTextMidLeft("All categories", 12, 27, t.textSecondary, FontRole::Micro);
    p.drawTextMidRight("↑ Eclipse", 228, 27, t.accentBright, FontRole::Micro);
    constexpr uint8_t kVis = 4;
    for (uint8_t v = 0; v < kVis; ++v) {
        const uint8_t i = static_cast<uint8_t>(offset + v);
        if (i >= kCategoryCount) break;
        const int16_t y = static_cast<int16_t>(37 + v * 21);
        if (!p.intersects(y, 18)) continue;
        const bool sel = i == selected;
        const auto& cat = kCategories[i];
        const ui::Rect r{6, y, 222, 18};
        char tag[14];
        formatCategoryTag(cat.id, st, tag, sizeof(tag));
        ui::drawListRow(p, t, r, cat.title, tag, t.accentBright, sel, true, 12);
    }
    ui::drawScrollbar(p, t, 233, 35, 81, kCategoryCount, kVis, offset, true);
}
} // namespace

void HomeView::paint(ui::DirtyCanvas& canvas, const ui::Theme& t, uint32_t now, bool force,
                     const HomeStatus& status) {
    const bool poseOnly = reactionDue_ && !force && !model_.due(now);
    const auto change = model_.take(now, force);
    const uint8_t s = model_.style();
    const uint8_t off = model_.scrollOffset();
    const uint8_t sel = selected();

    constexpr int shifts[] = {1, -2, -1, 0, 0};
    const int lift = shifts[reaction_.frame];
    auto paint = [&](BandPainter& p) {
        if (s == 1) drawDeck(p, t, sel, off, status, lift, poseOnly);
        else if (s == 2) drawImprint(p, t, sel, status, lift, poseOnly);
        else if (s == 3) {
            if (expanded()) drawEclipseDrawer(p, t, sel, off, status);
            else drawEclipseHero(p, t, sel, lift, poseOnly);
        } else {
            if (expanded()) drawKraxGrid(p, t, sel, status);
            else drawKraxList(p, t, sel, status, reaction_.frame, poseOnly);
        }
    };
    // These insets cover the union of the resting and lifted poses. The
    // clip also bounds the LCD transfer, not just the drawing operations.
    if (poseOnly && !expanded()) {
        if (s == 0) canvas.render(kBytePose, t.surface, paint);
        else if (s == 1) canvas.render({16, 31, 32, 32}, t.surface, paint);
        else if (s == 2) canvas.render({164, 36, 56, 60}, t.accent, paint);
        else canvas.render({static_cast<int16_t>(eclipseCenter(sel) - 8), 92, 16, 16}, t.accent, paint);
        return;
    }
    const auto paintBand = [&](int16_t y0, int16_t y1) {
        canvas.renderBands(y0, y1, t.bg, paint);
    };
    if (!change.selectionOnly || s != 0) {
        paintBand(static_cast<int16_t>(Layout::kContentY + change.from),
                  static_cast<int16_t>(Layout::kContentY + change.to));
        return;
    }

    // Partial fast-path redraw for Krax style (Byte + affected rows)
    if (expanded()) {
        for (size_t row = 0; row < (kCategoryCount + 1) / 2; ++row) {
            if (row != change.previous / 2 && row != sel / 2) continue;
            const int16_t y = static_cast<int16_t>(kGridY + row * kGridStep);
            paintBand(y, static_cast<int16_t>(y + kTileH));
        }
    } else {
        canvas.render(kBytePose, t.surface, [&](BandPainter& p) {
            drawByte(p, t, sel, kCategories[sel].id, status, reaction_.frame);
        });
        for (const auto i : {change.previous, sel}) {
            canvas.render(categoryRow(i), t.bg, [&](BandPainter& p) {
                drawKraxRow(p, t, i, sel, status);
            });
        }
    }
}

const ui::KeyHint* HomeView::footerHints(size_t& outCount) const {
    static constexpr ui::KeyHint list[] = {{"Ent", "Open"}, {"V", "Style"}, {"H", "Keys"}};
    static constexpr ui::KeyHint grid[] = {{"1-6", "Open"}, {"Esc", "Close"}, {"H", "Keys"}};
    static constexpr ui::KeyHint orbit[] = {{"↓", "List"}, {"Ent", "Open"}, {"H", "Keys"}};
    outCount = 3;
    if (model_.expanded()) return grid;
    return model_.style() == 3 ? orbit : list;
}
} // namespace krax
