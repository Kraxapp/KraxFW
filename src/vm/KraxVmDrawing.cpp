#include "KraxVm.hpp"
#include "ui/Theme.hpp"
#include <cstdlib>
#include <cstring>
#ifdef _MSC_VER
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

namespace krax::vm {

namespace {

ui::FontRole parseFontRole(const KraxVm& vm, const Value& v) {
    if (v.type == Value::StrRef) {
        const char* s = vm.resolveStr(v);
        if (strcasecmp(s, "micro") == 0 || strcasecmp(s, "xs") == 0)     return ui::FontRole::Micro;
        if (strcasecmp(s, "sm") == 0 || strcasecmp(s, "body") == 0)      return ui::FontRole::Body;
        if (strcasecmp(s, "md") == 0 || strcasecmp(s, "title") == 0)     return ui::FontRole::Title;
        if (strcasecmp(s, "mono") == 0)                                   return ui::FontRole::Mono;
        if (strcasecmp(s, "lg") == 0 || strcasecmp(s, "heading") == 0)   return ui::FontRole::Heading;
        if (strcasecmp(s, "xl") == 0 || strcasecmp(s, "hero") == 0)      return ui::FontRole::Hero;
        return ui::FontRole::Body;
    }
    const int32_t idx = KraxVm::asInt(v);
    if (idx < 0 || idx > 5) return ui::FontRole::Body;
    return static_cast<ui::FontRole>(idx);
}

uint8_t parseAlign(const KraxVm& vm, const Value& v) {
    if (v.type == Value::StrRef) {
        const char* s = vm.resolveStr(v);
        if (strcasecmp(s, "center") == 0) return 1;
        if (strcasecmp(s, "right") == 0)  return 2;
        return 0;
    }
    const int32_t idx = KraxVm::asInt(v);
    return (idx == 1 || idx == 2) ? static_cast<uint8_t>(idx) : 0;
}

ToastTone parseTone(const KraxVm& vm, const Value& v) {
    if (v.type == Value::StrRef) {
        const char* s = vm.resolveStr(v);
        if (strcasecmp(s, "ok") == 0)   return ToastTone::Ok;
        if (strcasecmp(s, "warn") == 0) return ToastTone::Warn;
        if (strcasecmp(s, "err") == 0)  return ToastTone::Err;
        return ToastTone::Info;
    }
    const int32_t idx = KraxVm::asInt(v);
    if (idx == 1) return ToastTone::Ok;
    if (idx == 2) return ToastTone::Warn;
    if (idx == 3) return ToastTone::Err;
    return ToastTone::Info;
}

uint16_t themeColorByToken(const ui::UiHost& host, const KraxVm& vm, const Value& v) {
    const auto& t = host.theme();
    if (v.type == Value::StrRef) {
        const char* s = vm.resolveStr(v);
        if (strcasecmp(s, "bg") == 0)            return t.bg;
        if (strcasecmp(s, "surface") == 0)       return t.surface;
        if (strcasecmp(s, "surfaceAlt") == 0)    return t.surfaceAlt;
        if (strcasecmp(s, "surfaceHi") == 0)     return t.surfaceHi;
        if (strcasecmp(s, "divider") == 0)       return t.divider;
        if (strcasecmp(s, "textPrimary") == 0 || strcasecmp(s, "text") == 0) return t.textPrimary;
        if (strcasecmp(s, "textSecondary") == 0) return t.textSecondary;
        if (strcasecmp(s, "textDim") == 0 || strcasecmp(s, "dim") == 0)      return t.textDim;
        if (strcasecmp(s, "accent") == 0)        return t.accent;
        if (strcasecmp(s, "accentBright") == 0)  return t.accentBright;
        if (strcasecmp(s, "accentSoft") == 0)    return t.accentSoft;
        if (strcasecmp(s, "onAccent") == 0)      return t.onAccent;
        if (strcasecmp(s, "ok") == 0)            return t.ok;
        if (strcasecmp(s, "warn") == 0)          return t.warn;
        if (strcasecmp(s, "danger") == 0)        return t.danger;
        return t.accentBright;
    }
    switch (KraxVm::asInt(v)) {
        case 0:  return t.bg;
        case 1:  return t.surface;
        case 2:  return t.surfaceAlt;
        case 3:  return t.surfaceHi;
        case 4:  return t.divider;
        case 5:  return t.textPrimary;
        case 6:  return t.textSecondary;
        case 7:  return t.textDim;
        case 8:  return t.accent;
        case 9:  return t.accentBright;
        case 10: return t.accentSoft;
        case 11: return t.onAccent;
        case 12: return t.ok;
        case 13: return t.warn;
        case 14: return t.danger;
        default: return vmThemeIndex(host);
    }
}

uint16_t resolveColor565(const ui::UiHost& host, const KraxVm& vm, const Value& v) {
    if (v.type == Value::StrRef) {
        const char* s = vm.resolveStr(v);
        if (s[0] == '#') {
            char* endp = nullptr;
            const unsigned long hex = strtoul(s + 1, &endp, 16);
            if (endp != s + 1) {
                return ui::rgb565(static_cast<uint8_t>((hex >> 16) & 0xFFu),
                                  static_cast<uint8_t>((hex >> 8) & 0xFFu),
                                  static_cast<uint8_t>(hex & 0xFFu));
            }
        }
        return themeColorByToken(host, vm, v);
    }
    const int32_t c = KraxVm::asInt(v);
    if (c > 0xFFFF) {
        return ui::rgb565(static_cast<uint8_t>((c >> 16) & 0xFF),
                          static_cast<uint8_t>((c >> 8) & 0xFF),
                          static_cast<uint8_t>(c & 0xFF));
    }
    return static_cast<uint16_t>(c);
}

} // namespace

int16_t DisplayList::internQr(const char* payload) {
    if (!payload || !*payload || strnlen(payload, sizeof(qr[0].payload)) == sizeof(qr[0].payload)) return -1;

    // clear() resets references, not the matrices. Repeated frames can
    // reuse the encoded symbol without re-running all eight mask trials.
    int16_t freeSlot = -1;
    for (size_t i = 0; i < kKbcMaxDrawQrCodes; ++i) {
        if (!strcmp(qr[i].payload, payload)) {
            if (!qr[i].code.size) return -1;
            qrMask |= 1u << i;
            return static_cast<int16_t>(i);
        }
        if (!(qrMask & (1u << i)) && (freeSlot < 0 || !qr[i].payload[0])) freeSlot = static_cast<int16_t>(i);
    }
    if (freeSlot < 0) return -1;
    auto& slot = qr[freeSlot];
    strcpy(slot.payload, payload);
    slot.code = {};
    for (uint8_t ver = 1; ver <= 4; ++ver) {
        if (lgfx_qrcode_getBufferSize(ver) > sizeof(slot.modules)) break;
        memset(slot.modules, 0, sizeof(slot.modules));
        QRCode candidate{};
        if (lgfx_qrcode_initText(&candidate, slot.modules, ver, ECC_LOW, payload) == 0) {
            slot.code = candidate;
            qrMask |= 1u << freeSlot;
            return freeSlot;
        }
    }
    return -1;
}

Value KraxVm::dispatchDrawing(ui::UiHost& host, uint16_t sysId, const Value* args, uint8_t argc) {
    auto arg = [&](uint8_t idx) -> Value {
        return idx < argc ? args[idx] : Value::nil();
    };

    switch (sysId) {
        // ---------------------------------------------------------------------
        // GFX (0x0001..0x000D)
        // ---------------------------------------------------------------------
        case KbcSys::GfxClear: {
            dl_.clear();
            DrawCmd cmd{};
            cmd.op = DrawOp::Clear;
            if (argc >= 1 && args[0].type != Value::Nil) {
                cmd.flags = 0x01u;
                cmd.color = resolveColor565(host, *this, args[0]);
            }
            dl_.push(cmd);
            return Value::nil();
        }
        case KbcSys::GfxFillRect:
        case KbcSys::GfxDrawRect: {
            DrawCmd cmd{};
            cmd.op = (sysId == KbcSys::GfxFillRect) ? DrawOp::FillRect : DrawOp::DrawRect;
            cmd.x = static_cast<int16_t>(asInt(arg(0)));
            cmd.y = static_cast<int16_t>(asInt(arg(1)));
            cmd.w = static_cast<int16_t>(asInt(arg(2)));
            cmd.h = static_cast<int16_t>(asInt(arg(3)));
            cmd.color = resolveColor565(host, *this, arg(4));
            dl_.push(cmd);
            return Value::nil();
        }
        case KbcSys::GfxFillRound:
        case KbcSys::GfxDrawRound: {
            DrawCmd cmd{};
            cmd.op = (sysId == KbcSys::GfxFillRound) ? DrawOp::FillRound : DrawOp::DrawRound;
            cmd.x = static_cast<int16_t>(asInt(arg(0)));
            cmd.y = static_cast<int16_t>(asInt(arg(1)));
            cmd.w = static_cast<int16_t>(asInt(arg(2)));
            cmd.h = static_cast<int16_t>(asInt(arg(3)));
            cmd.p1 = static_cast<int16_t>(asInt(arg(4)));
            cmd.color = resolveColor565(host, *this, arg(5));
            dl_.push(cmd);
            return Value::nil();
        }
        case KbcSys::GfxFillCircle:
        case KbcSys::GfxDrawCircle: {
            DrawCmd cmd{};
            cmd.op = (sysId == KbcSys::GfxFillCircle) ? DrawOp::FillCircle : DrawOp::DrawCircle;
            cmd.x = static_cast<int16_t>(asInt(arg(0)));
            cmd.y = static_cast<int16_t>(asInt(arg(1)));
            cmd.w = static_cast<int16_t>(asInt(arg(2)));
            cmd.color = resolveColor565(host, *this, arg(3));
            dl_.push(cmd);
            return Value::nil();
        }
        case KbcSys::GfxLine: {
            DrawCmd cmd{};
            cmd.op = DrawOp::Line;
            cmd.x = static_cast<int16_t>(asInt(arg(0)));
            cmd.y = static_cast<int16_t>(asInt(arg(1)));
            cmd.w = static_cast<int16_t>(asInt(arg(2)));
            cmd.h = static_cast<int16_t>(asInt(arg(3)));
            cmd.color = resolveColor565(host, *this, arg(4));
            dl_.push(cmd);
            return Value::nil();
        }
        case KbcSys::GfxPixel: {
            DrawCmd cmd{};
            cmd.op = DrawOp::Pixel;
            cmd.x = static_cast<int16_t>(asInt(arg(0)));
            cmd.y = static_cast<int16_t>(asInt(arg(1)));
            cmd.color = resolveColor565(host, *this, arg(2));
            dl_.push(cmd);
            return Value::nil();
        }
        case KbcSys::GfxText: {
            char buf[96]{};
            valueToStr(arg(0), buf, sizeof(buf));
            const uint16_t off = dl_.internText(buf);
            if (off == 0xFFFFu) return Value::nil();
            DrawCmd cmd{};
            cmd.op = DrawOp::Text;
            cmd.textOff = off;
            cmd.x = static_cast<int16_t>(asInt(arg(1)));
            cmd.y = static_cast<int16_t>(asInt(arg(2)));
            // Canonical signature: gfx.text(str, x, y, size?, color?, align?)
            const Value roleVal = argc >= 4 ? arg(3) : Value::nil();
            const Value colVal  = argc >= 5 ? arg(4) : Value::nil();
            const bool hasColor = colVal.type != Value::Nil;
            cmd.color = hasColor ? resolveColor565(host, *this, colVal) : 0;
            const uint8_t role = static_cast<uint8_t>(roleVal.type != Value::Nil ? parseFontRole(*this, roleVal) : ui::FontRole::Body);
            const uint8_t align = argc >= 6 ? parseAlign(*this, arg(5)) : 0;
            cmd.flags = static_cast<uint8_t>((role & 0x07u) | ((align & 0x03u) << 4) | (hasColor ? 0u : 0x80u));
            dl_.push(cmd);
            return Value::nil();
        }
        case KbcSys::GfxBar: {
            DrawCmd cmd{};
            cmd.op = DrawOp::Bar;
            cmd.x = static_cast<int16_t>(asInt(arg(0)));
            cmd.y = static_cast<int16_t>(asInt(arg(1)));
            cmd.w = static_cast<int16_t>(asInt(arg(2)));
            cmd.h = static_cast<int16_t>(asInt(arg(3)));
            cmd.p1 = static_cast<int16_t>(asInt(arg(4)));
            const bool hasCol = argc >= 6 && arg(5).type != Value::Nil;
            const bool hasBg  = argc >= 7 && arg(6).type != Value::Nil;
            cmd.color = hasCol ? resolveColor565(host, *this, arg(5)) : 0;
            cmd.bgColor = hasBg ? resolveColor565(host, *this, arg(6)) : 0;
            cmd.flags = static_cast<uint8_t>((hasCol ? 0u : 0x80u) | (hasBg ? 0x40u : 0u));
            dl_.push(cmd);
            return Value::nil();
        }
        case KbcSys::GfxQr: {
            DrawCmd cmd{};
            // Never encode only a prefix of a link or other QR payload.
            if (arg(0).type == Value::StrRef) {
                cmd.p1 = dl_.internQr(resolveStr(arg(0)));
            } else {
                char payload[32]{};
                valueToStr(arg(0), payload, sizeof(payload));
                cmd.p1 = dl_.internQr(payload);
            }
            cmd.op = DrawOp::Qr;
            cmd.x = static_cast<int16_t>(argc >= 2 ? asInt(arg(1)) : 6);
            cmd.y = static_cast<int16_t>(argc >= 3 ? asInt(arg(2)) : 5);
            cmd.w = static_cast<int16_t>(argc >= 4 ? asInt(arg(3)) : 96);
            const bool hasDark  = argc >= 5 && arg(4).type != Value::Nil;
            const bool hasLight = argc >= 6 && arg(5).type != Value::Nil;
            cmd.color = hasDark ? resolveColor565(host, *this, arg(4)) : 0;
            cmd.bgColor = hasLight ? resolveColor565(host, *this, arg(5)) : 0;
            cmd.flags = static_cast<uint8_t>((hasDark ? 0x02u : 0u) | (hasLight ? 0x01u : 0u));
            dl_.push(cmd);
            return Value::boolean(cmd.p1 >= 0);
        }
        case KbcSys::GfxRgb565: {
            auto clamp8 = [](int32_t v) -> uint8_t {
                return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
            };
            const uint16_t c = ui::rgb565(clamp8(asInt(arg(0))), clamp8(asInt(arg(1))), clamp8(asInt(arg(2))));
            return Value::integer(c);
        }

        // ---------------------------------------------------------------------
        // UI (0x0010..0x0017)
        // ---------------------------------------------------------------------
        case KbcSys::UiToast: {
            char msg[40]{};
            valueToStr(arg(0), msg, sizeof(msg));
            const ToastTone tone = argc >= 2 ? parseTone(*this, arg(1)) : ToastTone::Info;
            host.toast(msg, tone);
            return Value::nil();
        }
        case KbcSys::UiInvalidate:
            dirty_ = true;
            host.invalidate(Dirty::Content);
            return Value::nil();
        case KbcSys::UiHero: {
            char valBuf[40]{};
            char subBuf[48]{};
            valueToStr(arg(0), valBuf, sizeof(valBuf));
            if (argc >= 2 && arg(1).type != Value::Nil) valueToStr(arg(1), subBuf, sizeof(subBuf));
            const uint16_t valOff = dl_.internText(valBuf);
            const uint16_t subOff = dl_.internText(subBuf);
            DrawCmd cmd{};
            cmd.op = DrawOp::Hero;
            cmd.textOff = valOff;
            cmd.p1 = (subOff == 0xFFFFu) ? -1 : static_cast<int16_t>(subOff);
            cmd.w = (argc >= 3 && arg(2).type != Value::Nil) ? static_cast<int16_t>(asInt(arg(2))) : -1;
            if (argc >= 4 && arg(3).type != Value::Nil) {
                cmd.flags = static_cast<uint8_t>(0x04u | (static_cast<uint32_t>(asInt(arg(3))) & 0x03u));
            }
            dl_.push(cmd);
            return Value::nil();
        }
        case KbcSys::UiCard: {
            DrawCmd cmd{};
            cmd.op = DrawOp::Card;
            if (arg(0).type == Value::StrRef) {
                char tBuf[40]{};
                char bBuf[64]{};
                valueToStr(arg(0), tBuf, sizeof(tBuf));
                if (argc >= 2 && arg(1).type != Value::Nil) valueToStr(arg(1), bBuf, sizeof(bBuf));
                cmd.textOff = dl_.internText(tBuf);
                const uint16_t bodyOff = dl_.internText(bBuf);
                cmd.p1 = (bodyOff == 0xFFFFu) ? -1 : static_cast<int16_t>(bodyOff);
                cmd.x = (argc >= 3 && arg(2).type != Value::Nil) ? static_cast<int16_t>(asInt(arg(2))) : 6;
                cmd.y = (argc >= 4 && arg(3).type != Value::Nil) ? static_cast<int16_t>(asInt(arg(3))) : 56;
                cmd.w = (argc >= 5 && arg(4).type != Value::Nil) ? static_cast<int16_t>(asInt(arg(4))) : 228;
                cmd.h = (argc >= 6 && arg(5).type != Value::Nil) ? static_cast<int16_t>(asInt(arg(5))) : 40;
                cmd.flags = 0x02u;
            } else {
                cmd.x = static_cast<int16_t>(asInt(arg(0)));
                cmd.y = static_cast<int16_t>(asInt(arg(1)));
                cmd.w = static_cast<int16_t>(asInt(arg(2)));
                cmd.h = static_cast<int16_t>(asInt(arg(3)));
                cmd.flags = (argc >= 5 && isTruthy(arg(4))) ? 0x01u : 0x00u;
            }
            dl_.push(cmd);
            return Value::nil();
        }
        case KbcSys::UiFooter: {
            if (footer_.update(argc, [&](size_t i, char* dest, size_t size) {
                valueToStr(args[i], dest, size);
            })) {
                for (uint8_t i = 0; i < footer_.count; ++i) {
                    footerHints_[i] = {footer_.keys[i], footer_.label(i)};
                }
                host.invalidate(Dirty::Footer);
            }
            return Value::nil();
        }
        case KbcSys::UiTheme:
            if (argc == 0) return Value::integer(vmThemeIndex(host));
            return Value::integer(themeColorByToken(host, *this, arg(0)));
        case KbcSys::UiWidth:
            return Value::integer(host.profile().width);
        case KbcSys::UiHeight:
            return Value::integer(host.profile().contentH());

        default:
            setError("Bad syscall");
            return Value::nil();
    }
}

} // namespace krax::vm
