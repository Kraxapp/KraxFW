#include "KraxVm.hpp"
#include "ui/Components.hpp"
#include "ui/Layout.hpp"
#include <cstdio>
#include <cstring>

namespace krax::vm {

// =============================================================================
// Native Retained DisplayList Renderer (Zero VM execution in onDraw)
// =============================================================================

void KraxVm::renderDisplayList(const ui::UiHost& host, ui::BandPainter& p) const {
    const auto& t = host.theme();
    const auto& panel = host.profile().panelRect();
    const int16_t oy = ui::Layout::kContentY;

    const bool waitingForDraw = debug.paused &&
        (!dl_.count || (dl_.count == 1 && dl_.cmds[0].op == DrawOp::Clear));
    if (hasError() || waitingForDraw) {
        const bool fault = hasError();
        ui::drawCard(p, t, panel);
        p.drawTextMidLeft(fault ? "Add-on stopped" : "Debugger paused",
                          panel.x + 12, panel.y + 19, fault ? t.danger : t.warn, ui::FontRole::Heading);
        p.drawTextEllipsized(fault ? error_ : "Step or continue over USB",
                             panel.x + 12, panel.y + 43, panel.w - 24, t.textPrimary, ui::FontRole::Body);
        char detail[40];
        snprintf(detail, sizeof(detail), "PC %u   ·   %lu instructions", debug.pc,
                 static_cast<unsigned long>(fault ? lastGasUsed_ : debug.gas));
        p.drawTextMidLeft(detail, panel.x + 12, panel.y + 60, t.textSecondary, ui::FontRole::Mono);
        p.drawTextMidLeft(fault ? "Check this step in the debugger" : "G0 stops this add-on",
                          panel.x + 12, panel.y + 81, t.textDim, ui::FontRole::Micro);
        return;
    }

    for (uint16_t i = 0; i < dl_.count; ++i) {
        const DrawCmd& c = dl_.cmds[i];
        switch (c.op) {
            case DrawOp::Clear:
                if (c.flags & 0x01u) {
                    p.fillRect(0, oy, ui::Layout::kW, ui::Layout::kContentH, c.color);
                }
                break;
            case DrawOp::FillRect:
                p.fillRect(c.x, static_cast<int16_t>(oy + c.y), c.w, c.h, c.color);
                break;
            case DrawOp::DrawRect:
                p.drawRect(c.x, static_cast<int16_t>(oy + c.y), c.w, c.h, c.color);
                break;
            case DrawOp::FillRound:
                p.fillRoundRect(c.x, static_cast<int16_t>(oy + c.y), c.w, c.h, c.p1, c.color);
                break;
            case DrawOp::DrawRound:
                p.drawRoundRect(c.x, static_cast<int16_t>(oy + c.y), c.w, c.h, c.p1, c.color);
                break;
            case DrawOp::FillCircle:
                p.fillCircle(c.x, static_cast<int16_t>(oy + c.y), c.w, c.color);
                break;
            case DrawOp::DrawCircle:
                p.drawCircle(c.x, static_cast<int16_t>(oy + c.y), c.w, c.color);
                break;
            case DrawOp::Line:
                p.drawLine(c.x, static_cast<int16_t>(oy + c.y),
                           c.w, static_cast<int16_t>(oy + c.h), c.color);
                break;
            case DrawOp::Pixel:
                p.drawPixel(c.x, static_cast<int16_t>(oy + c.y), c.color);
                break;
            case DrawOp::Text: {
                if (c.textOff >= dl_.textUsed) break;
                const char* txt = dl_.textPool + c.textOff;
                const uint8_t roleIdx = c.flags & 0x07u;
                const auto role = static_cast<ui::FontRole>(roleIdx <= 5u ? roleIdx : 1u);
                const uint8_t align = (c.flags >> 4) & 0x03u;
                const uint16_t fg = (c.flags & 0x80u) ? t.textPrimary : c.color;
                const int16_t ty = static_cast<int16_t>(oy + c.y);
                if (align == 1u) {
                    p.drawTextCentered(txt, c.x, ty, fg, role);
                } else if (align == 2u) {
                    p.drawTextRight(txt, c.x, ty, fg, role);
                } else {
                    p.drawText(txt, c.x, ty, fg, role);
                }
                break;
            }
            case DrawOp::Bar: {
                const uint8_t pct = c.p1 < 0 ? 0 : (c.p1 > 100 ? 100 : static_cast<uint8_t>(c.p1));
                const uint16_t col = (c.flags & 0x80u) ? t.accentBright : c.color;
                const ui::Rect barR{c.x, static_cast<int16_t>(oy + c.y), c.w, c.h};
                if (c.flags & 0x40u) {
                    const int16_t rad = static_cast<int16_t>(barR.h / 2);
                    p.fillRoundRect(barR, rad, c.bgColor);
                    if (pct > 0) {
                        const int16_t fillW = static_cast<int16_t>((barR.w * pct) / 100);
                        if (fillW > 0) {
                            p.fillRoundRect({barR.x, barR.y, fillW, barR.h}, rad, col);
                        }
                    }
                } else {
                    ui::drawProgressBar(p, t, barR, pct, col);
                }
                break;
            }
            case DrawOp::Qr: {
                const int16_t qy = static_cast<int16_t>(oy + c.y);
                const ui::Rect box{c.x, qy, c.w, c.w};
                if (!p.intersects(box.y, box.h)) break;
                const uint16_t paper = (c.flags & 0x01u) ? c.bgColor : t.qrPaper();
                const uint16_t ink = (c.flags & 0x02u) ? c.color : t.qrInk();
                p.fillRoundRect(box, 4, paper);
                if (c.p1 >= 0 && static_cast<size_t>(c.p1) < kKbcMaxDrawQrCodes) {
                    const auto& code = dl_.qr[c.p1].code;
                    if (!code.size) break;
                    const int16_t avail = static_cast<int16_t>(box.w - 8);
                    const int16_t modPx = static_cast<int16_t>(avail / code.size);
                    if (modPx >= 1) {
                        const int16_t drawn = static_cast<int16_t>(code.size * modPx);
                        const int16_t ox = static_cast<int16_t>(box.x + (box.w - drawn) / 2);
                        const int16_t qoy = static_cast<int16_t>(box.y + (box.w - drawn) / 2);
                        for (uint_fast8_t my = 0; my < code.size; ++my) {
                            const int16_t py = static_cast<int16_t>(qoy + my * modPx);
                            if (!p.intersects(py, modPx)) continue;
                            for (uint_fast8_t mx = 0; mx < code.size; ++mx) {
                                if (lgfx_qrcode_getModule(const_cast<QRCode*>(&code), mx, my)) {
                                    p.fillRect(static_cast<int16_t>(ox + mx * modPx), py, modPx, modPx, ink);
                                }
                            }
                        }
                    }
                }
                break;
            }
            case DrawOp::Hero: {
                ui::HeroBannerSpec spec{};
                spec.valueText = (c.textOff < dl_.textUsed) ? (dl_.textPool + c.textOff) : "";
                spec.subText = (c.p1 >= 0 && static_cast<uint16_t>(c.p1) < dl_.textUsed)
                    ? (dl_.textPool + static_cast<uint16_t>(c.p1))
                    : "";
                if (c.w >= 0) {
                    spec.hasProgress = true;
                    spec.progressPct = c.w > 100 ? 100 : static_cast<uint8_t>(c.w);
                }
                if (c.flags & 0x04u) {
                    spec.hasByteMood = true;
                    spec.mood = static_cast<ui::ByteMood>(c.flags & 0x03u);
                }
                ui::drawHeroBanner(p, t, {panel.x, panel.y, panel.w, 48}, spec);
                break;
            }
            case DrawOp::Card: {
                const ui::Rect cardR{c.x, static_cast<int16_t>(oy + c.y), c.w, c.h};
                ui::drawCard(p, t, cardR, (c.flags & 0x01u) != 0);
                if (c.flags & 0x02u) {
                    const char* titleTxt = (c.textOff < dl_.textUsed) ? (dl_.textPool + c.textOff) : "";
                    const char* bodyTxt = (c.p1 >= 0 && static_cast<uint16_t>(c.p1) < dl_.textUsed)
                        ? (dl_.textPool + static_cast<uint16_t>(c.p1))
                        : "";
                    if (titleTxt[0]) {
                        p.drawTextEllipsized(titleTxt, static_cast<int16_t>(cardR.x + 8),
                                             static_cast<int16_t>(cardR.y + 6),
                                             static_cast<int16_t>(cardR.w - 16), t.textPrimary, ui::FontRole::Title);
                    }
                    if (bodyTxt[0]) {
                        p.drawTextEllipsized(bodyTxt, static_cast<int16_t>(cardR.x + 8),
                                             static_cast<int16_t>(cardR.y + 22),
                                             static_cast<int16_t>(cardR.w - 16), t.textSecondary, ui::FontRole::Body);
                    }
                }
                break;
            }
        }
    }
}

} // namespace krax::vm
