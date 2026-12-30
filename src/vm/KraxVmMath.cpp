#include "KraxVm.hpp"
#include "core/Utf8.hpp"
#include <cerrno>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace krax::vm {

Value KraxVm::dispatchMath(uint16_t sysId, const Value* args, uint8_t argc) {
    auto arg = [&](uint8_t idx) -> Value {
        return idx < argc ? args[idx] : Value::nil();
    };

    switch (sysId) {
        // ---------------------------------------------------------------------
        // Math & Str (0x0048..0x0053)
        // ---------------------------------------------------------------------
        case KbcSys::MathSin:
            return Value::floating(sinf(asFloat(arg(0))));
        case KbcSys::MathCos:
            return Value::floating(cosf(asFloat(arg(0))));
        case KbcSys::MathSqrt: {
            const float x = asFloat(arg(0));
            return Value::floating(x > 0.0f ? sqrtf(x) : 0.0f);
        }
        case KbcSys::MathAbs: {
            if (arg(0).type == Value::Float) return Value::floating(fabsf(arg(0).f));
            const int32_t v = asInt(arg(0));
            return Value::integer(v < 0 ? (v == INT32_MIN ? INT32_MAX : -v) : v);
        }
        case KbcSys::MathMin:
            if (arg(0).type == Value::Float || arg(1).type == Value::Float) {
                const float a = asFloat(arg(0)), b = asFloat(arg(1));
                return Value::floating(a < b ? a : b);
            }
            {
                const int32_t a = asInt(arg(0)), b = asInt(arg(1));
                return Value::integer(a < b ? a : b);
            }
        case KbcSys::MathMax:
            if (arg(0).type == Value::Float || arg(1).type == Value::Float) {
                const float a = asFloat(arg(0)), b = asFloat(arg(1));
                return Value::floating(a > b ? a : b);
            }
            {
                const int32_t a = asInt(arg(0)), b = asInt(arg(1));
                return Value::integer(a > b ? a : b);
            }
        case KbcSys::MathRand: {
            const uint32_t r = esp_random();
            if (argc == 0) {
                return Value::floating(static_cast<float>(r >> 8) / 16777216.0f);
            }
            if (argc == 1) {
                const int32_t n = asInt(arg(0));
                if (n <= 1) return Value::integer(0);
                return Value::integer(static_cast<int32_t>(r % static_cast<uint32_t>(n)));
            }
            const int32_t lo = asInt(arg(0));
            const int32_t hi = asInt(arg(1));
            if (hi <= lo) return Value::integer(lo);
            const uint32_t span = static_cast<uint32_t>(hi) - static_cast<uint32_t>(lo) + 1u;
            // A wrapped span of 0 represents the full 32-bit range.
            return Value::integer(static_cast<int32_t>(static_cast<uint32_t>(lo) + (span ? r % span : r)));
        }
        case KbcSys::MathFloor:
            if (arg(0).type == Value::Int) return arg(0);
            return Value::integer(asInt(Value::floating(floorf(asFloat(arg(0))))));
        case KbcSys::StrLen:
            if (arg(0).type == Value::ArrRef) {
                const VmArray* arr = getArray(arg(0));
                return Value::integer(arr ? arr->len : 0);
            }
            if (arg(0).type == Value::StrRef) {
                return Value::integer(static_cast<int32_t>(strlen(resolveStr(arg(0)))));
            }
            return Value::integer(0);
        case KbcSys::StrSub: {
            const char* s = resolveStr(arg(0));
            const size_t slen = strlen(s);
            int32_t startCp = argc >= 2 ? asInt(arg(1)) : 0;
            if (startCp < 0) startCp = 0;
            const size_t startByte = utf8::offset(s, startCp);
            if (startByte >= slen) return allocDynStr("", 0);
            if (argc < 3) {
                return allocDynStr(s + startByte, slen - startByte);
            }
            const int32_t reqCp = asInt(arg(2));
            if (reqCp <= 0) return allocDynStr("", 0);
            const size_t takeBytes = utf8::offset(s + startByte, reqCp);
            return allocDynStr(s + startByte, takeBytes);
        }
        case KbcSys::StrNum: {
            const Value v = arg(0);
            if (v.type == Value::Int || v.type == Value::Float) return v;
            if (v.type == Value::Bool) return Value::integer(v.i ? 1 : 0);
            if (v.type != Value::StrRef) return Value::nil();
            const char* s = resolveStr(v);
            if (!s || !s[0]) return Value::nil();
            while (isspace(static_cast<unsigned char>(*s))) ++s;
            const char* digits = s + (*s == '-' || *s == '+' ? 1 : 0);
            const bool hex = digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X');
            char* endp = nullptr;
            errno = 0;
            Value result;
            if (!hex && strpbrk(s, ".eE")) {
                const float f = strtof(s, &endp);
                if (!std::isfinite(f)) return Value::nil();
                result = Value::floating(f);
            } else {
                const long n = strtol(s, &endp, hex ? 16 : 10);
                if (errno == ERANGE || n < INT32_MIN || n > INT32_MAX) return Value::nil();
                result = Value::integer(static_cast<int32_t>(n));
            }
            if (endp == s) return Value::nil();
            while (isspace(static_cast<unsigned char>(*endp))) ++endp;
            return *endp ? Value::nil() : result;
        }
        case KbcSys::StrStr: {
            char buf[96]{};
            valueToStr(arg(0), buf, sizeof(buf));
            return allocDynStr(buf);
        }

        default:
            setError("Bad syscall");
            return Value::nil();
    }
}

} // namespace krax::vm
