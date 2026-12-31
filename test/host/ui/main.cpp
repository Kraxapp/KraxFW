#include "app/AppKernel.hpp"
#include "FakeOta.hpp"
#include "UsbFixtures.hpp"
#include "modules/addons/AddonsModule.hpp"
#include <LittleFS.h>
#include "core/BootHealth.hpp"
#include "core/Logger.hpp"
#include "core/MemoryStats.hpp"
#include "core/OtaSession.hpp"
#include "modules/ModuleRegistry.hpp"
#include "modules/ScreenAdapter.hpp"
#include "modules/system/I2cScannerModule.hpp"
#include "modules/system/KeyTesterModule.hpp"
#include "modules/system/PowerInfoModule.hpp"
#include "modules/system/MicSpectrumModule.hpp"
#include "modules/system/SettingsModule.hpp"
#include "modules/system/SystemInfoModule.hpp"
#include <cassert>
#include <cstdio>
#include <cmath>
#include <dirent.h>
#include <driver/i2s.h>
#include <esp32-hal-cpu.h>
#include <esp_sleep.h>
#include <new>
#include <nvs.h>

namespace krax {
void Logger::log(LogLevel, const char*, const char*, ...) {}
uint32_t currentFreeHeap() { return 211200; }
void recordLoopTick(uint32_t, uint32_t) {}
static LoadStats load{13, 930, 7200};
const LoadStats& currentLoadStats() { return load; }
MemorySnapshot captureMemorySnapshot() {
    MemorySnapshot state;
    state.chipModel = "ESP32-S3";
    state.cpuFreqMhz = fake::cpu;
    state.uptimeSec = millis() / 1000;
    state.freeHeap = currentFreeHeap();
    state.totalHeap = 307200;
    state.minFreeHeap = 153600;
    state.maxAllocBlock = 112640;
    state.sketchUsed = 1485000;
    state.sketchFree = 3145728 - state.sketchUsed;
    return state;
}
const firmware::Descriptor firmware::descriptor = firmware::identity();
void recordVmLoad(bool active, uint32_t, uint32_t, uint32_t, uint8_t) { load.vmActive = active; }
void clearVmLoad() { load.vmActive = false; }
namespace vm {
uint8_t vmThemeIndex(const ui::UiHost& host) { return host.services().config.themeIndex; }
void KraxVm::releaseAllHardware(ui::UiHost&) {}
Value KraxVm::dispatchHardware(ui::UiHost&, uint16_t, const Value*, uint8_t) {
    std::abort();
}
} // namespace vm

// Use the production module arena, navigation and lifecycle with system tools and the add-on launcher.
template<class M>
IModule* make(void* arena) {
    static_assert(sizeof(M) <= ModuleRegistry::kArenaSize);
    return new (arena) M();
}
using ui::ModuleIcon;
const ModuleEntry ModuleRegistry::kEntries[] = {
    {{"sys.settings", "Settings", "NVS", Category::System, ModuleIcon::Sliders, false},
     make<ScreenModuleAdapter<SettingsModule>>},
    {{"sys.power", "Battery & Power", "LIVE", Category::System, ModuleIcon::Battery, false},
     make<ScreenModuleAdapter<PowerInfoModule>>},
    {{"sys.info", "Chip & Memory", "LIVE", Category::System, ModuleIcon::Chip, false},
     make<SystemInfoModule>},
    {{"sys.i2c", "I2C Scanner", "HW", Category::System, ModuleIcon::I2cBus, false},
     make<I2cScannerModule>},
    {{"sys.keys", "Key Tester", "HW", Category::System, ModuleIcon::Keycap, false},
     make<KeyTesterModule>},
    {{"sys.mic", "Mic Spectrum", "ES8311", Category::System, ModuleIcon::Mic, false}, make<MicSpectrumModule>},
    {{"addons.list", "Add-ons", "KBC", Category::Addons, ModuleIcon::Script, false},
     make<ScreenModuleAdapter<AddonsModule>>},
};
const size_t ModuleRegistry::kEntryCount = sizeof(kEntries) / sizeof(kEntries[0]);
} // namespace krax

namespace {
using namespace krax;
AppKernel app;
auto& dev = app.services().hal;
auto& lcd = dev.display.board;
auto& cfg = app.services().config;
FILE* frames = nullptr;
unsigned snapshots = 0;
unsigned staleFrames = 0;
uint32_t frameTime = 0;

void tick(uint32_t advance = 0) {
    fake::now += advance;
    app.tick();
    // Drivers can advance millis() during a tick. A comparison redraw
    // must use the clock after that work but before the final poll delay.
    frameTime = fake::lastDelayStart;
    assert(!lcd.writing && !lcd.pending && !fake::locks);
}

void settle() {
    for (unsigned i = 0; i < 10; ++i) tick(22);
}

constexpr auto press(uint8_t row, uint8_t col) {
    return static_cast<uint8_t>(keypad::releaseCode(row, col) | 0x80);
}

void tap(uint8_t event) {
    Wire.key(event);
    Wire.key(event & 0x7f);
    tick();
}

constexpr auto enter = press(2, 13), back = press(0, 13), tab = press(1, 0);
constexpr auto right = press(3, 12), left = press(3, 10), up = press(2, 11), down = press(3, 11);
constexpr auto s = press(2, 3), h = press(2, 7), i = press(1, 8), b = press(3, 7);
constexpr auto four = press(0, 4), v = press(3, 6), g = press(2, 6);

// Repaint at the same instant. A partial redraw must produce the same panel
// contents as a full render, including text and icons spanning strip edges.
void checkRedraw(const char* title) {
    const auto previous = lcd;
    fake::now = frameTime;
    app.invalidate(Dirty::All);
    tick();
    unsigned diff = 0;
    int first = 135, last = -1;
    for (int y = 0; y < 135; ++y) {
        for (int x = 0; x < 240; ++x) {
            if (previous.img[y][x] == lcd.img[y][x]) continue;
            if (y < first) first = y;
            last = y;
            ++diff;
        }
    }
    if (diff) {
        ++staleFrames;
        std::fprintf(stderr, "%s: %u stale pixels, y=%d..%d\n", title, diff, first, last);
    }
}

void snapshot(const char* title) {
    ++snapshots;
    if (frames) {
        std::printf("%2u  %s\n", snapshots, title);
        lcd.dump(frames);
    }
    checkRedraw(title);
}

void startup() {
    fake::now = UINT32_MAX - 1000;
    Wire.bmi[0] = 0x24;
    assert(app.begin());
    assert(lcd.transfers > 0 && dev.keyboard.isReady());
    tick(2000);
    settle();
    const auto quiet = lcd.transfers;
    tick(200);
    assert(lcd.transfers == quiet && fake::now - frameTime == 15);
    snapshot("Home");
    tap(h);
    settle();
    snapshot("Shortcuts");
    tap(s);
    settle();
    assert(ModuleRegistry::active() && ModuleRegistry::active()->asScreen());
    assert(fake::now - frameTime == 5);
    snapshot("Settings");
    tap(left);
    assert(cfg.brightness == 89 && dev.display.brightness == 89);
    tap(tab);
    tap(right);
    settle();
    snapshot("Theme picker");
    assert(cfg.themeIndex == 0 && &app.theme() == &ui::kThemes[1]);
    tick(1700);
    assert(fake::nvs.writes == 1 && dev.settings.load().value.themeIndex == 0);
    tap(back);
    assert(cfg.themeIndex == 0 && &app.theme() == &ui::kThemes[0]);
    tap(tab);
    tap(right);
    tap(enter);
    assert(cfg.themeIndex == 1);
    tap(back);
    assert(!ModuleRegistry::active());
    assert(dev.settings.load().value.themeIndex == 1);
}

void battery() {
    tap(b);
    settle();
    assert(ModuleRegistry::active() && ModuleRegistry::active()->asScreen());
    snapshot("Power");
    tap(enter);
    assert(app.activeConfirmId() != 0xFFFF);
    settle();
    snapshot("Confirm sleep");
    const auto confirm = lcd;
    app.toast("Saved", ToastTone::Ok);
    settle();
    const auto footer = ui::Layout::kFooter;
    if (memcmp(&confirm.img[footer.y], &lcd.img[footer.y], sizeof(lcd.img[0]) * footer.h)) {
        ++staleFrames;
        std::fprintf(stderr, "Confirmation hints hidden by a late toast\n");
    }
    tap(tab);
    assert(!fake::starts && app.activeConfirmId() == 0xFFFF);
    tap(enter);
    tick(2501);
    assert(app.activeConfirmId() == 0xFFFF && !fake::starts);
    tap(enter);
    fake::ext0Result = ESP_FAIL;
    tap(enter);
    assert(!fake::starts && !dev.display.sleeping);
    settle();
    snapshot("Wake failure");
    fake::ext0Result = ESP_OK;
    for (auto& sample : fake::adc) sample = 0;
    tick(2100);
    settle();
    snapshot("No ADC sample");
    for (auto& sample : fake::adc) sample = 2000;
    tick(2100);
    tap(back);
    assert(!ModuleRegistry::active());
}

void info() {
    tap(i);
    settle();
    snapshot("Core");
    tap(tab);
    settle();
    snapshot("Memory");
    tap(tab);
    tap(enter);
    settle();
    snapshot("Hardware");
    tap(four);
    settle();
    snapshot("Boot");
    tap(back);
    assert(!ModuleRegistry::active());
}

void keyboardTest() {
    app.openModule("sys.keys");
    tick();
    settle();
    snapshot("Keys");
    for (unsigned col = 1; col <= 7; ++col) tap(press(0, col));
    Wire.key(press(2, 1));
    Wire.key(press(2, 2));
    Wire.key(press(2, 3));
    tick();
    assert(dev.keyboard.heldCount() == 3 && dev.keyboard.held(2, 1));
    assert(!dev.keyboard.held(0xff, 0xff));
    snapshot("Chord");
    Wire.key(press(2, 1) & 0x7f);
    Wire.key(press(2, 2) & 0x7f);
    Wire.key(press(2, 3) & 0x7f);
    tick();
    for (uint8_t row = 0; row < Keyboard::kRows; ++row) {
        for (uint8_t col = 0; col < Keyboard::kCols; ++col) tap(press(row, col));
    }
    char label[16]{};
    uint16_t color = 0;
    AppContext ctx{dev, cfg, [](const AppConfig& c) -> const ui::Theme& { return ui::themeByIndex(c.themeIndex); },
                   nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &app.services()};
    assert(ModuleRegistry::active()->statusContext(ctx, label, sizeof(label), color));
    assert(!strcmp(label, "56/56"));
    snapshot("Full matrix");
    Wire.key(press(2, 0));
    tap(press(0, 0));
    Wire.key(press(2, 0) & 0x7f);
    tick();
    assert(!ModuleRegistry::active());
    app.openModule("sys.i2c");
    tick();
    for (unsigned n = 0; n < 16; ++n) tick();
    snapshot("I2C");
    tap(tab);
    assert(Wire1.started);
    tap(back);
    assert(!Wire1.started && !ModuleRegistry::active());
}

void command(const char* op, const std::string& fields = {}, const std::string& expected = "\"ok\":true") {
    assert(!Serial.available() && Serial.output.empty());
    Serial.input = "{\"op\":\"" + std::string(op) + "\"" + (fields.empty() ? "" : "," + fields) + "}\n";
    tick();
    assert(!Serial.available());
    if (Serial.output.find(expected) == std::string::npos) {
        std::fprintf(stderr, "%s missing %s\n", op, expected.c_str());
        assert(false);
    }
    Serial.output.clear();
}

void wakeAndUpdate() {
    tap(s);
    settle();
    const auto value = cfg.brightness;
    tick(300100);
    assert(dev.display.sleeping && fake::cpu == 80);
    const auto sleeping = lcd.transfers;
    tick(1200);
    assert(lcd.transfers == sleeping && fake::now - frameTime == 60);
    Wire.key(left);
    tick();
    assert(!dev.display.sleeping && fake::cpu == 240);
    tick(450);
    tick(80);
    Wire.key(left & 0x7f);
    tick();
    assert(cfg.brightness == value);
    tap(left);
    assert(cfg.brightness + 1 == value);
    tap(back);
    const Buffer image = fixture();
    const auto size = image.size();
    command("ota_begin", "\"size\":" + std::to_string(size) + ",\"sha256\":\"" + fileSha + "\"");
    settle();
    assert(fake::now - frameTime == 1);
    const auto writing = lcd;
    size_t offset = 0;
    unsigned pixels = 0;
    for (unsigned pct = 1; pct <= OtaSession::kVerifyProgress; ++pct) {
        const auto end = (size * pct + OtaSession::kVerifyProgress - 1) / OtaSession::kVerifyProgress;
        const auto before = lcd.pixels;
        command("ota_chunk", packets::encode(image, offset, end - offset));
        pixels += lcd.pixels - before;
        offset = end;
        checkRedraw("OTA progress");
        bool changed = false;
        for (int y = 24; y < 52; ++y) {
            if (memcmp(&writing.img[y][18], &lcd.img[y][18], 120 * sizeof(uint16_t))) changed = true;
        }
        assert(changed == (pct == OtaSession::kVerifyProgress));
        if (pct == 42) {
            snapshot("Update");
            tap(s);
            assert(!ModuleRegistry::active());
        }
    }
    assert(trace.flash == image && !trace.selected);
    assert(pixels < OtaSession::kVerifyProgress * ui::Layout::kContent.w * ui::Layout::kContent.h / 5u);
    std::printf("OTA: %u pixels for %u progress updates\n", pixels, OtaSession::kVerifyProgress);
    snapshot("Verifying");
    tap(back);
    assert(trace.cancelled == 1 && !trace.hashes);
    settle();
    snapshot("Cancelled");
    command("hello", {}, "\"transfer\":\"idle\"");
    trace = {};
    command("ota_begin", "\"size\":" + std::to_string(size) + ",\"sha256\":\"" + fileSha + "\"");
    auto badImage = image;
    badImage[firmware::kDescriptorOffset + offsetof(firmware::Descriptor, board)] ^= 1;
    command("ota_chunk", packets::encode(badImage, 0, 1024), "ota_wrong_board");
    command("ota_abort");
    assert(!trace.opened && !trace.selected);
    settle();
    snapshot("Wrong board");
}

void addons() {
    char base64[1536];
    assert(fgets(base64, sizeof(base64), stdin));
    base64[strcspn(base64, "\r\n")] = 0;
    Buffer image(1024);
    image.resize(json_mini::decodeBase64(base64, image.data(), image.size()));
    assert(!image.empty());

    unsigned pc = 0;
    assert(scanf("%u", &pc) == 1 && pc < image.size());
    const std::string slug = "\"slug\":\"counter\"";
    const auto install = [&](bool changed = false) {
        command("addon_begin", slug + ",\"size\":" + std::to_string(image.size()));
        command("addon_chunk", packets::encode(image, 0, image.size()));
        command("addon_commit", packets::crc(image), changed ? "\"restart_required\":true" : "\"restart_required\":false");
    };
    constexpr auto a = press(2, 2), x = press(3, 4), r = press(1, 4);
    tap(a);
    settle();
    snapshot("Empty");
    assert(ModuleRegistry::active());
    install();
    tick(2000);
    snapshot("Installed");
    tap(tab);
    settle();
    snapshot("Information");
    tap(x);
    settle();
    assert(app.activeConfirmId() != 0xFFFF);
    snapshot("Delete");
    // A replacement invalidates the previously confirmed row, even when
    // Enter was already in the input queue when the commit arrived.
    command("addon_begin", slug);
    command("addon_chunk", packets::encode(image, 0, image.size()));
    Wire.key(enter);
    Wire.key(enter & 0x7f);
    command("addon_commit", packets::crc(image));
    assert(app.activeConfirmId() == 0xFFFF && fake::fs.files.at("/addons/counter.kbc") == image);
    tap(enter);
    settle();
    assert(AddonsModule::isRunning("counter"));
    snapshot("Running");
    const auto start = lcd;
    tap(right);
    settle();
    assert(memcmp(start.img, lcd.img, sizeof(lcd.img)));
    snapshot("After action");
    install();
    assert(!AddonsModule::updatePending());
    assert(scanf("%1535s", base64) == 1);
    Buffer other(1024);
    other.resize(json_mini::decodeBase64(base64, other.data(), other.size()));
    assert(other != image && other.size() == image.size());
    image.swap(other);
    install(true);
    command("hello", {}, "\"vm_active\":true,\"vm_update_pending\":true");
    assert(AddonsModule::isRunning("counter") && AddonsModule::updatePending());
    tick(2000);
    snapshot("Updated file");
    Wire.key(press(2, 0));
    tap(enter);
    Wire.key(press(2, 0) & 0x7f);
    tick();
    settle();
    assert(AddonsModule::isRunning("counter") && !AddonsModule::updatePending());
    command("hello", {}, "\"vm_update_pending\":false");
    snapshot("Reloaded");
    install();
    image.swap(other);
    install(true);
    command("addon_run", slug + ",\"session\":17,\"breakpoint\":" + std::to_string(pc));
    settle();
    assert(AddonsModule::isPaused());
    snapshot("Paused");
    size_t lit = 0;
    for (unsigned y = 28; y < 102; ++y) {
        for (unsigned x = 16; x < 220; ++x) if (lcd.img[y][x] == app.theme().warn) ++lit;
    }
    assert(lit > 20);
    command("debug", "\"session\":17,\"cmd\":\"global\",\"slot\":0", "\"value\":\"41\"");
    command("debug", "\"session\":17,\"cmd\":\"continue\"");
    // The command tick resumes exactly one draw before the next breakpoint.
    assert(!AddonsModule::isPaused());
    tap(right);
    settle();
    command("debug", "\"session\":17,\"cmd\":\"global\",\"slot\":0", "\"value\":\"42\"");
    for (unsigned step = 0; step < 3; ++step) {
        const auto paused = lcd;
        command("debug", "\"session\":17,\"cmd\":\"step\"");
        tick(34);
        assert(AddonsModule::isPaused());
        checkRedraw("Paused PC after a single step");
        assert(memcmp(paused.img, lcd.img, sizeof(lcd.img)));
    }
    command("debug", "\"session\":17,\"cmd\":\"stop\"");
    assert(!AddonsModule::isRunning("counter"));
    tap(back);
    assert(!ModuleRegistry::active());
    command("addon_run", slug + ",\"session\":19,\"breakpoint\":" + std::to_string(pc));
    settle();
    assert(AddonsModule::isPaused());
    command("debug", "\"session\":19,\"cmd\":\"stop\"");
    assert(!ModuleRegistry::active() && !AddonsModule::isRunning("counter"));
    for (int n = 0; n < 21; ++n) fake::fs.files["/addons/item" + std::to_string(n) + ".kbc"] = image;
    const auto before = fake::fs.opens;
    tap(a);
    tick(2000);
    snapshot("Page 1");
    tap(right);
    settle();
    snapshot("Page 2");
    assert(fake::fs.opens == before);
    fake::fs.openError = true;
    tap(r);
    tick(2000);
    snapshot("Unavailable");
    fake::fs.openError = false;
    tap(r);
    settle();
    tap(x);
    tap(enter);
    assert(fake::fs.files.size() == 21);
    // Rebuild 22 entries so item7 is the last file on the first page.
    fake::fs.files["/addons/item8.kbc"] = image;
    tap(r);
    tick(2000);
    constexpr auto find = press(2, 5), seven = press(0, 7), shift = press(2, 1);
    const auto title = [] { return std::string(ModuleRegistry::active()->asScreen()->title()); };
    const auto stop = [] {
        fake::g0 = true;
        tick();
        tick(27);
        fake::g0 = false;
        tick();
        tick(27);
    };
    const auto opened = fake::fs.opens;
    const auto scans = fake::listings;
    tap(find);
    settle();
    snapshot("Find");
    Wire.key(shift);
    tap(i); // Case insensitive
    Wire.key(shift & 0x7f);
    tap(press(1, 5)); // t
    tap(press(1, 3)); // e
    tap(press(3, 9)); // m
    tap(press(0, 1));
    assert(fake::listings == scans);
    tick(151);
    settle();
    assert(fake::listings == scans + 1);
    snapshot("Matches");
    Wire.key(press(2, 0));
    tap(left);
    tap(right);
    Wire.key(press(2, 0) & 0x7f);
    tick(210);
    assert(fake::listings == scans + 1);
    tap(seven);
    tap(seven);
    tick(151);
    snapshot("No matches");
    tap(enter);
    settle();
    snapshot("Empty filter");
    tap(find);
    tap(back);
    tap(back);
    tap(back);
    tap(seven); // item177 -> item7
    tap(enter);
    settle();
    assert(!AddonsModule::isRunning("item7"));
    snapshot("Filtered");
    tap(find);
    tap(tab);
    Wire.key(press(2, 0));
    tap(press(0, 0));
    Wire.key(press(2, 0) & 0x7f);
    tick();
    assert(title().find("7") != std::string::npos); // Escape restored the filter.
    tap(enter);
    assert(AddonsModule::isRunning("item7"));
    stop();
    assert(!AddonsModule::isRunning("item7"));
    tap(back); // clear filter and locate the selected file on the original page
    assert(title() == "Add-ons" && fake::fs.opens == opened + 1);
    fake::fs.files["/addons/aaa.kbc"] = image;
    AddonsModule::notifyFilesChanged();
    tick();
    settle();
    snapshot("Moved row");
    tap(enter);
    assert(AddonsModule::isRunning("item7")); // now the first file of page two
    stop();
    tap(back);
    assert(!ModuleRegistry::active());
}

void micAnalyzer() {
    auto& io = fake::i2s;
    app.openModule("sys.mic");
    tick();
    tick(2000);
    assert(ModuleRegistry::active() && !io.open);
    snapshot("Mic unavailable");
    Wire.codecPresent = true;
    tap(enter);
    assert(io.open && io.rx && dev.audio.micReady());
    snapshot("Mic ready");
    // Make each frame arrive as five independent DMA pages. One missing
    // page must not publish the samples from a previous frame.
    for (unsigned frame = 0; frame < 5; ++frame) {
        for (unsigned n = 0; n < 640; ++n) {
            const double phase = 6.28318530718 * n / 16000;
            const double level = 8000 * std::sin(625 * phase) + 3600 * std::cos(1250 * phase) +
                                 1250 * std::cos(453 * phase) + 630 * std::sin(3150 * phase);
            io.input.push_back(static_cast<int16_t>(level));
            if (n % 128 == 127) tick(8);
        }
    }
    assert(io.open && io.input.empty());
    snapshot("Spectrum");
    tap(tab);
    tick(36);
    snapshot("Scope");
    tap(enter);
    assert(!io.open && !dev.audio.micReady());
    const auto held = io.reads;
    tick(300);
    settle();
    snapshot("Hold");
    tap(tab);
    tick(300);
    assert(io.reads == held);
    tap(enter);
    assert(io.open);
    for (unsigned frame = 0; frame < 10; ++frame) {
        io.input.insert(io.input.end(), 640, 321);
        tick(40);
    }
    const auto idlePixels = lcd.pixels, idleContent = lcd.contentPixels;
    for (unsigned frame = 0; frame < 20; ++frame) {
        io.input.insert(io.input.end(), 640, 321);
        tick(40);
    }
    std::printf("Audio: %u content pixels and %u total during 20 identical frames\n",
                lcd.contentPixels - idleContent, lcd.pixels - idlePixels);
    // The independently polled battery can still refresh the status strip.
    if (lcd.contentPixels != idleContent || lcd.pixels - idlePixels > 240 * 16) ++staleFrames;
    snapshot("Steady silence");
    tick(251);
    assert(!io.open);
    snapshot("Stalled");
    tap(enter);
    assert(io.open);
    tap(back);
    assert(!io.open && io.closes == io.installs && !ModuleRegistry::active());
    std::printf("Audio: %zu bytes in shared arena\n",
                sizeof(MicSpectrumModule));
}

void homeAnimation() {
    // All six categories at all four steps of their selection pulse.
    Display screen;
    ui::DirtyCanvas canvas;
    canvas.begin(screen);
    HomeView home;
    for (unsigned style = 0; style < 4; ++style) {
        home.setStyle(static_cast<uint8_t>(style));
        home.setSelected(0);
        constexpr auto& theme = ui::kThemes[0];
        constexpr HomeStatus status{true, false, false};
        home.paint(canvas, theme, 0, true, status);
        unsigned pixels = 0;
        for (unsigned step = 0; step < kCategoryCount; ++step) {
            uint32_t now = step * 200u;
            assert(!home.handleInput(KeyEvent{KeyCode::Right}, now));
            assert(home.due(now));
            const auto prior = screen.board.pixels;
            home.paint(canvas, theme, now, false, status);
            const auto moved = screen.board;
            if (style == 0) assert(moved.pixels - prior < 8000);
            home.paint(canvas, theme, now, true, status);
            assert(!memcmp(moved.img, screen.board.img, sizeof(moved.img)));
            for (unsigned frame = 1; frame <= 4; ++frame) {
                now += 38;
                assert(home.due(now));
                const auto before = screen.board.pixels;
                home.paint(canvas, theme, now, false, status);
                pixels += screen.board.pixels - before;
                const auto saved = screen.board;
                home.paint(canvas, theme, now, true, status);
                if (memcmp(saved.img, screen.board.img, sizeof(saved.img))) {
                    ++staleFrames;
                    std::fprintf(stderr, "Stale pose: style %u step %u frame %u\n", style, step, frame);
                }
            }
        }
        assert(pixels <= 24 * 4000);
        std::printf("%s: %u pixels per animation frame\n", HomeModel::kStyleNames[style], pixels / 24);
    }
}

void navigation() {
    tap(four);
    settle();
    snapshot("System");
    tap(down);
    tap(up);
    tap(enter);
    assert(ModuleRegistry::active() && ModuleRegistry::active()->asScreen());
    tap(back);
    assert(!ModuleRegistry::active());
    tap(back);
    tap(g);
    settle();
    snapshot("Grid");
    tap(g);
    settle();
    for (unsigned n = 0; n < 4; ++n) {
        tap(v);
        tick(2000);
        settle();
        snapshot("Home style");
    }
    assert(cfg.homeStyle == 0);
    for (unsigned style = 0; style < 4; ++style) {
        for (unsigned step = 0; step < 7; ++step) {
            tap(right);
            settle();
            checkRedraw("Home cursor");
        }
        if (style == 0 || style == 3) {
            tap(g);
            settle();
            checkRedraw("Open drawer");
            tap(tab);
            settle();
            checkRedraw("Drawer selection");
            tap(back);
            settle();
            checkRedraw("Close drawer");
        }
        tap(v);
        settle();
    }
}
} // namespace

int main(int argc, char** argv) {
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    if (argc > 1) {
        frames = std::fopen(argv[1], "wb");
        assert(frames);
    }
    health.runningSlot = health.bootSlot = "app1";
    health.imageState = "valid";
    health.resetReason = "software";
    health.ready = true;
    health.updateCapacity = nextPartition.size;
    startup();
    battery();
    info();
    keyboardTest();
    wakeAndUpdate();
    navigation();
    homeAnimation();
    addons();
    micAnalyzer();
    assert(!ModuleRegistry::active() && !fake::nvs.active);
    if (frames) std::fclose(frames);
    std::printf("UI: %u screens, %u transfers, %u stale frames\n", snapshots, lcd.transfers, staleFrames);
    return staleFrames ? 1 : 0;
}
