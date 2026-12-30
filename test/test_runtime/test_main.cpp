#include "core/HomeModel.hpp"
#include "core/LoopMeter.hpp"
#include "hal/ToneQueue.hpp"
#include "core/SettingsCodec.hpp"
#include "ui/InputAction.hpp"
#include "core/Keypad.hpp"
#include "core/Hex.hpp"
#include "core/TextInput.hpp"
#include "core/Utf8.hpp"
#include "core/UsbProtocol.hpp"
#include "vm/AddonFooter.hpp"
#include "vm/AddonPaths.hpp"
#include "vm/AddonStore.hpp"
#include "vm/KbcInstall.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using namespace krax;
using namespace krax::vm;

static void navigationTests() {
    NavStack<3> stack;
    NavEntry entry;
    assert(stack.push({ScreenKind::Home, 0, 0}));
    // A hotkey or a USB launch can bypass the category view.
    assert(stack.pushFromMenu({ScreenKind::Module, 2, 0}, 4, 17));
    assert(stack.pop(entry) && stack.top()->savedCursor == 4);
    assert(stack.pushFromMenu({ScreenKind::Category, 3, 0}, 3));
    assert(stack.pushFromMenu({ScreenKind::Module, 5, 0}, 3, 7));
    assert(!stack.pushFromMenu({ScreenKind::Module, 1, 0}, 0, 0));
    assert(stack.pop(entry) && entry.index == 5 && stack.top()->savedCursor == 7);
    assert(stack.pop(entry) && stack.top()->savedCursor == 3);

    const KeyCode codes[] = {KeyCode::Up, KeyCode::Down, KeyCode::Left, KeyCode::Right};
    const ui::ActionKind actions[] = {ui::ActionKind::Up, ui::ActionKind::Down,
                                      ui::ActionKind::Left, ui::ActionKind::Right};
    for (size_t i = 0; i < 4; ++i) {
        const KeyEvent key{KeyCode::Char, KeyEventType::Press, ";.,/"[i]};
        assert(ui::translateLegendNav(key, true).code == codes[i]);
        const auto mapped = ui::InputAction::fromKeyEvent(key);
        assert(mapped.kind == actions[i] && mapped.raw == &key);
        const auto raw = ui::InputAction::fromKeyEvent(key, false);
        assert(raw.kind == ui::ActionKind::Char && raw.ch == key.ch);
    }
    HomeModel home;
    for (uint8_t style = 0; style < HomeModel::kStyleCount; ++style) {
        home.setStyle(style);
        home.restore(0);
        home.input({KeyCode::Tab, KeyEventType::Press, 0, KeyMod::Shift}, 10);
        assert(home.selected() == kCategoryCount - 1);
        home.input({KeyCode::Tab, KeyEventType::Press}, 20);
        assert(home.selected() == 0);
    }
}

static void editorTests() {
    TextInput<5> field;
    field.set("abcd");
    auto key = [&](KeyCode code, char ch = 0, KeyEventType type = KeyEventType::Press) {
        return field.handleKey(KeyEvent{code, type, ch}, true, true);
    };
    key(KeyCode::Left);
    key(KeyCode::Char, 'X');
    assert(!strcmp(field.c_str(), "abcXd") && field.cursor() == 4);
    assert(key(KeyCode::Space) == TextEditAction::None);
    key(KeyCode::Back);
    key(KeyCode::Up);
    assert(key(KeyCode::Back) == TextEditAction::None);
    key(KeyCode::Delete);
    assert(!strcmp(field.c_str(), "bcd") && field.cursor() == 0);
    key(KeyCode::Down);
    key(KeyCode::Space);
    assert(!strcmp(field.c_str(), "bcd "));
    assert(key(KeyCode::Enter, 0, KeyEventType::Repeat) == TextEditAction::None);
    assert(key(KeyCode::Enter) == TextEditAction::Submit);
    field.clear();
    assert(field.empty() && !field.cursor());
}

static void keypadTests() {
    bool seen[4][14]{};
    unsigned count = 0;
    for (uint8_t code = 0; code < 128; ++code) {
        uint8_t row, col, r2, c2;
        if (!keypad::position(code, row, col)) continue;
        assert(row < 4 && col < 14 && !seen[row][col]);
        seen[row][col] = true;
        assert(keypad::position(code | 0x80, r2, c2) && row == r2 && col == c2);
        ++count;
    }
    assert(count == 56);
    keypad::Retry retry;
    assert(!retry.waiting(0x80000001u) && !retry.waiting(UINT32_MAX));
    retry.fail(UINT32_MAX - 30);
    assert(retry.waiting(68) && !retry.waiting(69));
    retry.fail(80);
    retry.fail(200);
    assert(retry.needsInit() && retry.waiting(1199) && !retry.waiting(1200));
    retry.reset();
    assert(!retry.waiting(0xdeadbeefu) && !retry.needsInit());
}

static void settingsTests() {
    constexpr uint32_t magic = 0xff123456;
    AppConfig cfg;
    cfg.themeIndex = 11;
    cfg.dimTimeoutSec = 299;
    cfg.homeStyle = 3;
    cfg.remoteProfile = 2;
    cfg.favorites[7] = 9;
    cfg.showHeapHud = true;
    cfg.keyLegendNav = false;
    auto record = settings::encode(cfg, magic);
    const auto decoded = settings::decode(record, sizeof(record), magic);
    assert(decoded.ok() && decoded.value.dimTimeoutSec == 299 && decoded.value.themeIndex == 11);
    assert(decoded.value.homeStyle == 3 && decoded.value.favorites[7] == 9);
    assert(!decoded.value.keyLegendNav && decoded.value.showHeapHud);
    assert(!settings::decode(record, 27, magic).ok());
    assert(!settings::decode(record, 28, 1).ok());
    for (size_t byte = 0; byte < sizeof(record); ++byte) {
        auto damaged = record;
        reinterpret_cast<uint8_t*>(&damaged)[byte] ^= 0x80;
        assert(!settings::decode(damaged, sizeof(record), magic).ok());
    }
    record.fields[0] = 3;
    record.fields[19] = 255; // Schema 3 padding
    record.sum = settings::checksum(record.fields, sizeof(record.fields));
    const auto old = settings::decode(record, 28, magic);
    assert(old.ok() && old.value.homeStyle == 0 && old.value.remoteProfile == 2);
    record.fields[0] = 2;
    const auto sum = settings::checksum(record.fields, 10);
    memcpy(record.fields + 12, &sum, sizeof(sum));
    const auto legacy = settings::decode(record, 20, magic);
    assert(legacy.ok() && legacy.value.version == 4 && legacy.value.remoteProfile == 0);
    assert(legacy.value.dimTimeoutSec == 299 && legacy.value.showHeapHud);
    ++record.fields[2];
    assert(!settings::decode(record, 20, magic).ok());
    record = settings::encode(cfg, magic);
    record.fields[7] = 2;
    record.sum = settings::checksum(record.fields, 20);
    assert(!settings::decode(record, 28, magic).ok());

    settings::PendingSave pending;
    assert(!pending.due(0));
    const uint32_t start = UINT32_MAX - 900;
    pending.schedule(start);
    pending.schedule(start + 300);
    assert(!pending.due(start + 1799) && pending.due(start + 1800));
    uint32_t now = start + 1800;
    for (uint32_t wait : {5000, 10000, 20000, 40000, 60000, 60000}) {
        pending.complete(now, false);
        assert(pending.failed() && pending.pending());
        now += wait;
        assert(!pending.due(now - 1) && pending.due(now));
    }
    pending.complete(now, true);
    assert(!pending.failed() && !pending.pending());
}

struct MemoryFile {
    std::string bytes;
    int reads = 0, writes = 0;
    bool failRead = false, failWrite = false;
    bool read(char* out, size_t maxBytes, size_t& n) {
        ++reads;
        if (failRead || bytes.size() > maxBytes) return false;
        n = bytes.size();
        memcpy(out, bytes.data(), n);
        return true;
    }
    bool replace(const char* data, size_t n) {
        ++writes;
        if (failWrite) return false;
        bytes.assign(data, n);
        return true;
    }
};

static void storeTests() {
    MemoryFile file;
    AddonStore store;
    char out[96];
    assert(!store.get(file, "key", out) && !out[0]);
    assert(store.set(file, "key", "a=b"));
    for (int i = 0; i < 100; ++i) {
        assert(store.set(file, "key", "a=b"));
        assert(store.get(file, "key", out) && !strcmp(out, "a=b"));
    }
    assert(file.reads == 1 && file.writes == 1);
    file.failWrite = true;
    assert(!store.set(file, "key", "bad"));
    file.failRead = true;
    assert(!store.set(file, "key", "bad"));
    file.failRead = file.failWrite = false;
    assert(store.get(file, "key", out) && !strcmp(out, "a=b"));
    assert(store.set(file, "x=y", "v\nw"));
    assert(store.get(file, "x_y", out) && !strcmp(out, "v w"));
    assert(store.set(file, "key", ""));
    assert(store.get(file, "key", out) && !out[0]);
    assert(store.set(file, "key", nullptr) && !store.get(file, "key", out));
    assert(!store.set(file, "", "x"));
    assert(!store.set(file, std::string(48, 'k').c_str(), "x"));
    assert(!store.set(file, "key", std::string(96, 'x').c_str()));
    assert(file.bytes == "x_y=v w\n");
    for (const auto* broken : {"k=v", "x\n", "a=x\na=y\n", "=v\n"}) {
        MemoryFile corrupt{broken};
        AddonStore reader;
        assert(!reader.set(corrupt, "k", "v") && corrupt.writes == 0);
    }
    MemoryFile small;
    AddonStore quota;
    for (size_t i = 0; i < AddonStore::kMaxEntries; ++i) {
        assert(quota.set(small, std::to_string(i).c_str(), "a"));
    }
    assert(!quota.set(small, "next", "b"));
    assert(quota.set(small, "3", "c") && quota.set(small, "2", nullptr));
    assert(quota.set(small, "next", "b"));
    MemoryFile full;
    AddonStore large;
    for (int i = 10; i < 31; ++i) assert(large.set(full, std::to_string(i).c_str(), std::string(92, 'x').c_str()));
    assert(large.set(full, "31", std::string(28, 'x').c_str()) && full.bytes.size() == 2048);
    assert(!large.set(full, "31", std::string(29, 'x').c_str()));
    AddonStore reloaded;
    assert(reloaded.get(full, "31", out) && strlen(out) == 28);
}

static void utf8Tests() {
    const char* text = u8"XЯ€😺!";
    assert(utf8::offset(text, 4) == 10 && utf8::offset(text, 100) == 11);
    char out[10];
    assert(utf8::copy(out, sizeof(out), text) == 6 && !strcmp(out, u8"XЯ€"));
    for (auto s : {"\xc0\x80", "\xf0\x90", "\xf4\x90\x80\x80", "\xe0\x80\x80", "\xed\xa0\x80"}) {
        assert(utf8::width(s) == 0);
    }
}

static void usbTests() {
    using namespace json_mini;
    using namespace usb;
    const uint8_t bytes[] = {0, 0x0f, 0x1a, 0x80, 0xff};
    char hex[11];
    formatHex(bytes, hex);
    assert(!strcmp(hex, "000f1a80ff"));
    char out[64];
    assert(validCommand(R"({"v":1,"op":"hello","optional":null,"flag":false})"));
    assert(validCommand("{\"op\":\"wifi_set\",\"ssid\":\"\\uD83D\\uDC3E\"}"));
    assert(extractString("{\"s\":\"\\uD83D\\uDC3E\"}", "s", out, sizeof(out)) && !strcmp(out, u8"🐾"));
    for (auto s : {R"({"op":"abc\q"})", "{\"op\":\"\\u0000\"}", "{\"op\":\"\\udfff\"}",
                   "{\"op\":\"\\ud800\\u1234\"}", "{\"op\":\"\\ud800\"}", R"({"op":"abc"xx})",
                   "{\"op\":\"x\ty\"}", "{\"op\":\"\xff\"}"}) {
        assert(!validCommand(s));
        assert(!extractString(s, "op", out, sizeof(out)) && !*out);
    }
    for (auto s : {R"({"op":1,"op":2})", R"({"op":"hi",})", R"({"op":"hi"}{})", R"({"op":01})",
                   R"({"op":[]})", R"({"op":"hi" "x":1})", R"({"op":"hi")", R"({"op":-})"}) {
        assert(!validCommand(s));
    }
    jsonEscape(u8"😀😺", out, 8);
    assert(!strcmp(out, u8"😀"));

    Receiver rx;
    using Event = Receiver::Event;
    auto feed = [&](const std::string& str) {
        Event result = Event::None;
        for (char c : str) result = rx.feed(c, 9);
        return result;
    };
    assert(feed("\r\n") == Event::None);
    assert(feed(std::string(kLineBytes, 'x') + "\n") == Event::Overflow);
    rx.reset();
    assert(feed(std::string(1, '\0') + "{}\n") == Event::Invalid);
    rx.reset();
    assert(rx.feed('?', UINT32_MAX - 100u) == Event::None);
    rx.expire(3000u);
    std::string b64(1366, 'A');
    std::string line = R"({"op":"addon_chunk","offset":512,"data":")" + b64 + "==\"}\r\n";
    assert(feed(line) == Event::Complete && validCommand(rx.line()));
    size_t n = 0;
    assert(!strcmp(readChunk(rx.line(), 0, n), "offset_mismatch") && !n);
    assert(!readChunk(rx.line(), 512, n) && n == 1024);
    for (size_t i = 0; i < n; ++i) assert(!rx.line()[i]);
    for (auto data : {"", "ZY==", "QQ=", "=", "abc$"}) {
        rx.reset();
        assert(feed(std::string("{\"data\":\"") + data + "\"}\n") == Event::Complete);
        assert(readChunk(rx.line(), 0, n) && !n);
    }
    rx.reset();
    assert(feed(R"({"data":"YWJj"})" "\n") == Event::Complete);
    assert(!readChunk(rx.line(), 0, n) && n == 3 && !memcmp(rx.line(), "abc", 3));
    memset(rx.borrowChunkBuffer(), 0xaa, kMaxChunkBytes);
    rx.reset();
    for (size_t i = 0; i < kMaxChunkBytes; ++i) assert(!rx.line()[i]);
    assert(feed("{}\n") == Event::Complete && !strcmp(rx.line(), "{}"));
    char slug[41];
    assert(addonSlug("/addons/safe_1.kbc", slug) && !strcmp(slug, "safe_1"));
    assert(!addonSlug("safe.kbc.tmp", slug));
    assert(!addonSlug("abc.def.kbc", slug));
    assert(!validSlug("../bad") && !validSlug("a") && !validSlug("-ab"));
    assert(validSlug(std::string(40, 'a').c_str()) && !validSlug(std::string(41, 'a').c_str()));
}

using Image = std::vector<uint8_t>;
static Image image(Image code, uint16_t perm = KbcPerm::Ui) {
    KbcHeader h{};
    memcpy(h.magic, kKbcMagic, 4);
    h.version = kKbcVersion;
    h.funcCount = 1;
    h.permMask = perm;
    h.codeBytes = static_cast<uint32_t>(code.size());
    KbcFuncDesc fn{kKbcInvalidFunc, 0, 0, 0, static_cast<uint16_t>(code.size())};
    Image data(sizeof(h) + sizeof(fn));
    memcpy(data.data(), &h, sizeof(h));
    memcpy(data.data() + sizeof(h), &fn, sizeof(fn));
    data.insert(data.end(), code.begin(), code.end());
    return data;
}

static bool valid(const Image& data) {
    KbcLayout layout;
    return !validateKbc(data.data(), data.size(), layout);
}

static void addonFooterTests() {
    AddonFooter footer;
    static_assert(sizeof(footer) == 85);
    const auto set = [&](std::vector<std::string> args) {
        return footer.update(static_cast<uint8_t>(args.size()), [&](size_t i, char* out, size_t size) {
            utf8::copy(out, size, args.at(i).c_str());
        });
    };
    assert(!set({""}));
    const char* text = "Enter · Запуск  Esc · Выход";
    assert(set({text}) && footer.count == 1 && !strcmp(footer.label(0), text));
    assert(!set({text}));
    assert(set({std::string(45, 'a') + "🚀"}) && strlen(footer.label(0)) == 45);
    assert(set({"A", "B", "Enter", "Выбрать", "Esc", "Домой"}));
    assert(footer.count == 3 && !strcmp(footer.keys[1], "Enter"));
    assert(!strcmp(footer.label(0), "B") && !strcmp(footer.label(2), "Домой"));
    assert(set({"A", "12345678901234🚀"}) && !strcmp(footer.label(0), "12345678901234"));
    assert(!set({"A", "12345678901234🚀"}));
    assert(set({""}) && !footer.count);
}

static void installTests() {
    const auto byte = [](KbcOp op) { return static_cast<uint8_t>(op); };
    const auto check = [](const Image& code, const char* expected = nullptr) {
        const auto data = image(code);
        assert(valid(data)); // stack analysis is stricter than structural validation
        const char* result = validateKbcInstall(data.data(), data.size());
        assert(expected ? result && !strcmp(result, expected) : !result);
    };
    const auto pop = byte(KbcOp::Pop), push = byte(KbcOp::PushNil), ret = byte(KbcOp::Ret);
    const auto jz = byte(KbcOp::Jz), jnz = byte(KbcOp::Jnz), jump = byte(KbcOp::Jmp);
    const auto nop = byte(KbcOp::Nop);
    check({pop}, "kbc_stack_underflow");
    check({byte(KbcOp::Dup)}, "kbc_stack_underflow");
    check({push, byte(KbcOp::GetIdx)}, "kbc_stack_underflow");
    check({push, byte(KbcOp::NewArr), 2}, "kbc_stack_underflow");
    check({byte(KbcOp::Call), 0, 0, 1}, "kbc_stack_underflow");
    check({byte(KbcOp::Sys), KbcSys::UiHero, 0, 1}, "kbc_stack_underflow");
    check({push, byte(KbcOp::NewArr), 1, pop, ret});
    check({jz, 0, 0}, "kbc_stack_underflow");
    check({push, jz, 1, 0, push, nop, ret}, "kbc_stack_merge");
    check({push, jump, 0xfc, 0xff}, "kbc_stack_merge");
    check({push, jnz, 1, 0, ret, pop}, "kbc_stack_underflow");
    check({push, jz, 1, 0, pop, ret}, "kbc_stack_underflow");
    check({push, jz, 1, 0, push, ret});
    check({push, jnz, 0xfc, 0xff, ret});
    check({jump, 1, 0, pop, ret});
    check({ret, pop});
    check({byte(KbcOp::Halt), pop});
    check(Image(kKbcMaxStack, push));
    check(Image(kKbcMaxStack + 1, push), "kbc_stack_overflow");

    // 8,000 pending branches with offsets above 255. Revisit each join, then
    // verify that even the oldest deferred fallthrough is checked.
    Image nested{push, jz, 1, 0, nop};
    for (size_t i = 0; i < 8000; ++i) nested.insert(nested.end(), {push, jnz, 0, 0});
    check(nested);
    nested[4] = pop;
    check(nested, "kbc_stack_underflow");

    auto bad = image({jump, 0xfe, 0xff});
    assert(!strcmp(validateKbcInstall(bad.data(), bad.size()), "invalid_kbc"));
    assert(!strcmp(validateKbcInstall(nullptr, 0), "invalid_kbc"));
    bad = image({ret});
    for (size_t offset = 16; offset < 28; ++offset) bad[offset] = 0xff;
    assert(!strcmp(validateKbcInstall(bad.data(), bad.size()), "missing_entrypoint"));
}

static void kbcTests() {
    KbcHeader empty{};
    empty.initFn = empty.fnMount = empty.fnDraw = empty.fnTick = empty.fnAction = kKbcInvalidFunc;
    assert(!hasEntryPoint(empty));
    empty.fnAction = 0;
    assert(hasEntryPoint(empty));
    const auto jump = static_cast<uint8_t>(KbcOp::Jmp);
    const auto sys = static_cast<uint8_t>(KbcOp::Sys);
    assert(valid(image({jump, 0, 0})));             // End of function
    assert(valid(image({jump, 0xfd, 0xff})));       // Loop to instruction start
    assert(!valid(image({jump, 0xfe, 0xff})));      // Operand
    assert(!valid(image({jump, 1, 0})));
    assert(valid(image({sys, KbcSys::GfxClear, 0, 1})));
    assert(!valid(image({sys, KbcSys::GfxClear, 0, 1}, 0)));
    assert(!valid(image({sys, KbcSys::GfxClear, 0, 42})));
    assert(!valid(image({sys, 0xff, 0xff, 1})));
    assert(!valid(image({static_cast<uint8_t>(KbcOp::LoadG), 0, 0})));
    assert(!valid(image({static_cast<uint8_t>(KbcOp::LoadL), 0})));
    assert(!valid(image({static_cast<uint8_t>(KbcOp::PushI32), 0})));
    assert(!valid(image({0xff})));
    assert(!valid(image(Image(kKbcMaxFileSize, 0))));
}

static void verifyPreset(unsigned index) {
    uint32_t length = 0;
    assert(fread(&length, sizeof(length), 1, stdin) == 1 && length < kKbcMaxFileSize + 1);
    Image data(length);
    assert(fread(data.data(), 1, length, stdin) == length);
    KbcLayout layout;
    const char* error = validateKbc(data.data(), length, layout);
    if (error) fprintf(stderr, "Preset %u rejected: %s\n", index, error);
    assert(!error);
    assert(!validateKbcInstall(data.data(), length));
    const auto first = data[layout.strings];
    data[layout.strings] = 0xff;
    assert(!valid(data));
    data[layout.strings] = first;
    for (size_t n = 0; n < length; ++n) assert(validateKbc(data.data(), n, layout));
    data[layout.strings - 1] ^= 0x80; // Alter last codeLen
    assert(!valid(data));
    data[layout.strings - 1] ^= 0x80;
    data[layout.code - 1] = 'x';
    assert(!valid(data));
}

static void loopMeterTests() {
    LoopMeter meter;
    LoadStats result;
    uint32_t now = UINT32_MAX - 10000u;
    meter.record(now, now, result);
    auto tick = [&](uint32_t work) {
        const uint32_t start = now + 5000u;
        now = start + work;
        meter.record(start, now, result);
    };
    // 5 ms idle, 0 ms work, 5 ms idle, 40 ms work. Clamping the long
    // tick's work against the previous 5 ms would report 10% instead of 80%.
    for (unsigned i = 0; i < 5; ++i) { tick(0); tick(40000); }
    assert(result.cpuPct == 80 && result.loopBusyUs == 20000 && result.loopPeriodUs == 25000);
    for (unsigned i = 0; i < 20; ++i) {
        meter.record(now, now + 250000u, result);
        now += 250000u;
    }
    assert(result.cpuPct == 100);
    for (unsigned i = 0; i < 1000; ++i) tick(0);
    assert(result.cpuPct == 0);
}

static std::vector<int32_t> renderTone(bool partial) {
    ToneQueue queue;
    assert(queue.push(433, 500, 60));
    assert(queue.push(860, 10, 0));
    std::vector<int32_t> pcm;
    std::vector<uint8_t> volume;
    uint32_t calls = 0;
    auto setVolume = [&](uint8_t v) { volume.push_back(v); return true; };
    auto write = [&](const int32_t* stereo, size_t frames) {
        assert(frames && frames <= ToneQueue::kChunk);
        ++calls;
        if (partial && calls % 9 == 0) return size_t{0};
        const size_t n = partial && calls % 5 == 0 ? (frames + 1) / 2 : frames;
        for (size_t i = 0; i < n; ++i) {
            assert(stereo[2 * i] == stereo[2 * i + 1]);
            assert(!(stereo[2 * i] & 0xFFFF));
            pcm.push_back(stereo[2 * i]);
        }
        return n;
    };
    for (uint32_t t = 0; t < 900 && queue.size(); ++t) {
        const size_t pos = pcm.size();
        assert(queue.pump(UINT32_MAX - 100u + t, setVolume, write));
        assert(pcm.size() - pos <= ToneQueue::kDmaPage * ToneQueue::kPages);
    }
    assert(queue.size() == 0 && volume == std::vector<uint8_t>({60, 0}));
    // 8000 frames (500 ms) and 160 frames (10 ms), each rounded up to 128.
    assert(pcm.size() == 8064 + 256);
    assert(!pcm[0] && pcm[1] && pcm[7801]);
    for (size_t i = 7999; i < pcm.size(); ++i) assert(!pcm[i]);
    return pcm;
}

static void toneTests() {
    assert(renderTone(false) == renderTone(true));
    ToneQueue queue;
    assert(!queue.push(10, 40, 100) && !queue.push(200, 501, 20) && !queue.push(200, 0, 20));
    for (unsigned i = 0; i < 4; ++i) assert(queue.push(500, 30, 55));
    assert(!queue.push(500, 30, 55));
    auto volume = [](uint8_t v) { return v == 55; };
    auto busy = [](const int32_t*, size_t) -> size_t { return 0; };
    assert(queue.pump(100, volume, busy));
    assert(queue.pump(349, volume, busy));
    assert(!queue.pump(350, volume, busy));
    queue.clear();
    assert(!queue.size() && queue.push(800, 42, 75));
    assert(!queue.pump(500, volume, busy)); // volume write failed
    queue.setVolume(55);
    assert(!queue.pump(500, volume, [](const int32_t*, size_t n) { return n + 1; }));
}

int main(int argc, char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    navigationTests();
    editorTests();
    keypadTests();
    settingsTests();
    storeTests();
    utf8Tests();
    usbTests();
    toneTests();
    loopMeterTests();
    kbcTests();
    installTests();
    addonFooterTests();
    const int count = argc > 1 ? std::atoi(argv[1]) : 0;
    for (int i = 0; i < count; ++i) verifyPreset(i);
    printf("Runtime tests passed (including %d compiler fixtures).\n", count);
}
