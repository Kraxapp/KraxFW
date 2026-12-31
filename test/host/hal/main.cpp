#include "hal/Audio.hpp"
#include "hal/BoardPins.hpp"
#include <driver/i2s.h>
#include "hal/Imu.hpp"
#include "hal/Keyboard.hpp"
#include "hal/WifiCredsStore.hpp"
#include "services/SettingsService.hpp"
#include <cstdio>
#include <esp_sleep.h>
#include <nvs.h>

namespace {
using namespace krax;
unsigned failures = 0, checks = 0;
#define CHECK(expr) do { ++checks; if (!(expr)) { ++failures; \
    std::fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #expr); } } while (0)

bool start(I2cBus& bus) {
    return bus.begin(Wire, BoardPins::kI2cSda, BoardPins::kI2cScl, BoardPins::kI2cFreqHz);
}

struct Keypad {
    I2cBus bus;
    Keyboard kb;
    KeyEvent event;
    Keypad() {
        Wire = {};
        fake::interrupt = nullptr;
        fake::now = 0;
        fake::irq = fake::g0 = false;
    }
    void begin() { CHECK(start(bus)); CHECK(kb.begin(bus)); }
    void poll(uint32_t now) { fake::now = now; kb.poll(now); CHECK(fake::locks == 0); }
    bool next(KeyEventType type) { return kb.nextEvent(event) && event.type == type; }
    bool empty() { return !kb.nextEvent(event); }
};

constexpr uint8_t down(int row, int col) {
    return static_cast<uint8_t>(0x80 | (col / 2 * 10 + col % 2 * 4 + row + 1));
}
constexpr uint8_t up(uint8_t raw) { return raw & 0x7F; }
constexpr auto a = down(2, 2), esc = down(0, 0), fn = down(2, 0);

void startup() {
    Keypad k;
    fake::now = UINT32_MAX - 1000;
    Wire.beginOk = false;
    CHECK(!start(k.bus));
    CHECK(!k.kb.begin(k.bus));
    Wire.beginOk = true;
    fake::g0 = true;
    k.poll(fake::now + 5);
    k.poll(fake::now + 24);
    CHECK(k.empty());
    k.poll(fake::now + 1);
    CHECK(k.next(KeyEventType::Press) && k.event.isBack() && k.event.rawByte == 0xFE);
    fake::g0 = false;
    k.poll(0);
    k.poll(25);
    CHECK(k.next(KeyEventType::Release) && k.event.code == KeyCode::Back);
    k.poll(3998);
    CHECK(!k.kb.isReady());
    k.poll(3999);
    CHECK(k.kb.isReady() && Wire.started && Wire.timeout == 25);
    CHECK(Wire.tca[0x1D] == 0x7F && Wire.tca[0x1E] == 0xFF && Wire.tca[1] == 0x29);
}

void keyboard() {
    Keypad k;
    k.begin();
    Wire.key(a);
    Wire.key(a); // duplicate press
    Wire.key(0x89); // unwired
    k.poll(UINT32_MAX - 419);
    CHECK(k.next(KeyEventType::Press) && k.event.ch == 'a' && k.empty());
    k.poll(UINT32_MAX);
    CHECK(k.empty());
    k.poll(0);
    CHECK(k.next(KeyEventType::Repeat) && k.event.ch == 'a');
    Wire.key(up(a));
    k.poll(75);
    CHECK(k.next(KeyEventType::Release) && k.empty());
    Wire.key(fn);
    Wire.key(esc);
    k.poll(81);
    CHECK(k.next(KeyEventType::Press) && k.event.mods == KeyMod::Fn);
    CHECK(k.next(KeyEventType::Press) && k.event.isBack());
    Wire.missing = true;
    fake::irq = true;
    k.poll(90);
    k.poll(189);
    CHECK(k.kb.busErrorCount() == 1);
    k.poll(190);
    k.poll(290);
    CHECK(!k.kb.isReady() && !k.kb.heldCount() && !k.kb.modifiers());
    CHECK(k.next(KeyEventType::Release) && k.event.code == KeyCode::Back);
    CHECK(k.next(KeyEventType::Release) && k.event.code == KeyCode::RawOnly && !k.event.mods);
    Wire.missing = false;
    k.poll(1289);
    CHECK(!k.kb.isReady());
    k.poll(1290);
    CHECK(k.kb.isReady() && k.empty());
}

void fifo() {
    Keypad k;
    k.begin();
    Wire.key(a);
    k.poll(0);
    CHECK(k.next(KeyEventType::Press));
    Wire.key(up(a)); // overwritten when event 11 arrives
    for (unsigned i = 0; i < 10; ++i) Wire.key(down(1, 1));
    k.poll(30);
    CHECK(k.kb.overflowCount() == 1 && !k.kb.heldCount());
    CHECK(k.next(KeyEventType::Release) && k.event.ch == 'a' && k.empty());
    k.poll(505);
    CHECK(k.empty());
    Wire.key(a);
    Wire.overflowDuringRead = true;
    k.poll(510);
    CHECK(k.kb.overflowCount() == 2 && !k.kb.heldCount() && k.empty());
    k.poll(520);
    Wire.key(a);
    Wire.onClear = up(a); // release between reading the FIFO and acknowledging INT
    k.poll(550);
    k.poll(560);
    CHECK(k.next(KeyEventType::Press));
    CHECK(k.next(KeyEventType::Release) && k.empty() && !k.kb.heldCount());
}

void lostReply() {
    Keypad k;
    k.begin();
    Wire.key(a);
    k.poll(10);
    CHECK(k.next(KeyEventType::Press));
    Wire.key(up(a));
    Wire.loseRead = true;
    k.poll(20);
    k.poll(120);
    CHECK(k.kb.busErrorCount() == 1 && !k.kb.heldCount());
    CHECK(k.next(KeyEventType::Release) && k.event.ch == 'a' && k.empty());
    Wire.key(a);
    k.poll(140);
    CHECK(k.next(KeyEventType::Press) && k.event.ch == 'a');
    CHECK(k.kb.begin(k.bus));
    k.poll(1000);
    CHECK(k.empty() && !k.kb.heldCount() && !k.kb.busErrorCount());
}

void wakeFilter() {
    keypad::WakeFilter filter;
    KeyEvent held{KeyCode::Char, KeyEventType::Press, 'a', 0, 2, 2};
    CHECK(filter.consume(held, true));
    held.type = KeyEventType::Repeat;
    held.ch = 'A';
    CHECK(filter.consume(held, false));
    KeyEvent other{KeyCode::Char, KeyEventType::Press, 's', 0, 2, 3};
    CHECK(!filter.consume(other, false));
    CHECK(filter.consume(held, false));
    held.type = KeyEventType::Release;
    CHECK(filter.consume(held, false));
    held.type = KeyEventType::Press;
    CHECK(!filter.consume(held, false));
    CHECK(filter.consume(held, true));
    CHECK(!filter.consume(held, false)); // hardware lost a release
    CHECK(!filter.consume(other, false));
}

void transactions() {
    Wire = {};
    I2cBus bus;
    CHECK(bus.readReg8(0x34, 1).err == Error::NotReady);
    CHECK(start(bus));
    fake::busy = true;
    CHECK(bus.readReg8(0x34, 1).err == Error::Timeout);
    CHECK(!bus.probe(0x34));
    fake::busy = false;
    Wire.failWriteAt = 1;
    CHECK(bus.writeReg8(0x34, 1, 2) == Error::BusError);
    Wire.failWriteAt = -1;
    uint8_t bytes[3]{0, 0, 0xFE};
    Wire.adjustReadSize = 1;
    CHECK(bus.readRegs(0x69, 0, bytes, 2) == 0 && bytes[2] == 0xFE);
    Wire.adjustReadSize = 0;
    Wire.readLimit = 1;
    CHECK(bus.readRegs(0x69, 0, bytes, 2) == 0);
    Wire.readLimit = -1;
    Wire.timeout = 49;
    I2cBus::Scan scan;
    unsigned ticks = 0;
    while (!scan.done() && ticks++ < 15) {
        CHECK(bus.scanStep(scan) == Error::None && Wire.timeout == 49 && !fake::locks);
    }
    CHECK(ticks == 14 && scan.done() && scan.progress() == 100);
    CHECK(scan.count() == 2 && scan.address(0) == 0x34 && scan.address(1) == 0x69);
    CHECK(bus.scanStep(scan) == Error::None && scan.address(2) == 0);
    fake::us = UINT32_MAX - 1000;
    Wire.probeCostUs = 1100;
    Wire.allPresent = true;
    scan = {};
    CHECK(bus.scanStep(scan) == Error::None && scan.count() == 2);
    Wire.probeError = 5;
    CHECK(bus.scanStep(scan) == Error::Timeout && Wire.timeout == 49 && !fake::locks);
    Wire.probeError = 0;
    Wire.probeCostUs = 0;
    for (unsigned i = 0; i < 14; ++i) CHECK(bus.scanStep(scan) == Error::None);
    CHECK(scan.count() == 112 && scan.address(0) == 8 && scan.address(111) == 0x77);
    Wire.allPresent = false;
    Wire.bmi[0] = 0x24;
    Wire.bmi[0x21] = 1;
    Imu sensor;
    CHECK(sensor.begin(bus));
    CHECK(Wire.initBytes == 328);
    Wire.bmi[0x11] = 0x20; // +1 g vertical
    Wire.bmi[0x13] = 0xC0; // -1000 deg/s
    ImuSample sample;
    CHECK(sensor.read(sample) && sample.az == 1.0f && sample.gx == -1000.0f);
    Wire.readLimit = 6;
    CHECK(!sensor.read(sample) && sample.az == 1.0f);
    sensor.end();
    CHECK(Wire.bmi[0x7D] == 0 && !Wire.unlocked && !fake::locks);
    bus.end();
    CHECK(!Wire.started && !bus.probe(0x69));
}

void motion() {
    Wire = {};
    I2cBus bus;
    Wire.beginOk = false;
    CHECK(!start(bus));
    ImuSampler motion;
    fake::now = UINT32_MAX - 900;
    CHECK(!motion.get(bus) && !bus.isReady());
    Wire.beginOk = true;
    fake::now += 999;
    CHECK(!motion.get(bus) && !bus.isReady());
    ++fake::now;
    CHECK(!motion.get(bus) && bus.isReady()); // wrong chip
    Wire.bmi[0] = 0x24;
    Wire.bmi[0x21] = 1;
    Wire.bmi[0x11] = 0x20;
    auto count = Wire.transactions;
    fake::now += 999;
    CHECK(!motion.get(bus) && Wire.transactions == count);
    ++fake::now;
    const auto* sample = motion.get(bus);
    CHECK(sample && sample->az == 1 && Wire.imuResets == 1 && Wire.initBytes == 328);
    count = Wire.transactions;
    fake::now += 7;
    CHECK(motion.get(bus) == sample && Wire.transactions == count);
    Wire.readLimit = 6;
    ++fake::now;
    CHECK(!motion.get(bus) && Wire.transactions == count + 1);
    Wire.readLimit = -1;
    Wire.bmi[0x11] = 0xE0;
    fake::now += 99;
    CHECK(!motion.get(bus) && Wire.transactions == count + 1);
    ++fake::now;
    sample = motion.get(bus);
    CHECK(sample && sample->az == -1 && Wire.imuResets == 1);

    Wire.missing = true;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        fake::now += 100;
        CHECK(!motion.get(bus));
    }
    Wire.missing = false;
    count = Wire.transactions;
    fake::now += 999;
    CHECK(!motion.get(bus) && Wire.transactions == count);
    ++fake::now;
    CHECK(motion.get(bus) && Wire.imuResets == 2);
    motion.end();
    CHECK(Wire.bmi[0x7D] == 0 && !Wire.unlocked && !fake::locks);
    Wire.missing = true;
    CHECK(!motion.get(bus)); // no cached reading across a VM restart
    motion.end();

    Wire.missing = false;
    Imu sensor;
    Wire.readLimit = 1; // lose status after reading the chip ID
    const auto before = fake::now;
    CHECK(!sensor.begin(bus) && fake::now - before == 3 && !sensor.isReady());
    Wire.readLimit = -1;
    Wire.imuWrites = 0;
    CHECK(sensor.begin(bus));
    const auto setupWrites = Wire.imuWrites;
    CHECK(setupWrites == 51);
    sensor.end();
    for (int i = 0; i < setupWrites; ++i) {
        Wire.imuWrites = 0;
        Wire.imuFailAt = i;
        CHECK(!sensor.begin(bus) && !sensor.isReady());
        CHECK(Wire.bmi[0x7D] == 0 && !fake::locks);
        Wire.imuFailAt = -1;
        CHECK(sensor.begin(bus) && Wire.initBytes == 328);
        sensor.end();
    }
}

void battery() {
    Power power;
    for (auto& sample : fake::adc) sample = 0;
    fake::now = UINT32_MAX - 1000;
    power.begin();
    CHECK(!power.telemetry().initialized && !power.telemetry().fresh());
    CHECK(!power.update(998) && fake::readings == 4);
    for (auto& sample : fake::adc) sample = 1900;
    CHECK(power.update(999) && power.getBatteryMv() == 3800 && power.getBatteryPercent() == 50);
    fake::adc[0] = 0;
    fake::adc[1] = 0;
    CHECK(power.update(2999) && !power.telemetry().fresh());
    CHECK(power.telemetry().minMv == 3800 && power.getBatteryMv() == 3800);
    fake::adc[0] = 1900;
    CHECK(power.update(4999) && power.telemetry().fresh());
    CHECK(power.telemetry().maxMv == 3800 && power.getBatteryMv() == 3800);
}

void powerActions() {
    fake::nvs = {};
    Hal hal;
    auto loaded = hal.settings.load();
    CHECK(loaded.ok());
    SettingsService service(hal, loaded.value);
    CHECK(service.adjustBrightness(20) == 100 && hal.display.brightness == 100);
    CHECK(service.save() == Error::None);
    CHECK(service.save() == Error::None && fake::nvs.writes == 1);
    service.adjustBrightness(-20);
    fake::nvs.commit = ESP_FAIL;
    CHECK(service.reboot() == Error::BusError && fake::restarts == 0);
    CHECK(service.deepSleep() == Error::BusError && !fake::wakeAttempts);
    CHECK(service.resetDefaults() == Error::BusError && loaded.value.brightness == 80);
    fake::nvs.commit = ESP_OK;
    fake::nvs.set = ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    CHECK(service.save() == Error::NoSpace);
    fake::nvs.set = ESP_OK;
    CHECK(service.save() == Error::None && hal.settings.load().value.brightness == 80);
    fake::g0 = true;
    CHECK(service.deepSleep() == Error::WakeHeld && !fake::wakeAttempts && !hal.display.sleeps);
    fake::g0 = false;
    fake::ext0Result = ESP_FAIL;
    CHECK(service.deepSleep() == Error::WakeUnavailable && fake::wakeAttempts == 1 && !hal.display.sleeps);
    fake::ext0Result = ESP_OK;
    CHECK(service.deepSleep() == Error::None && hal.display.sleeps == 1 && fake::starts == 1);
    CHECK(!fake::nvs.active);
}

void incompatibleSettings() {
    auto& nvs = fake::nvs;
    nvs = {};
    nvs.saved.assign(sizeof(settings::Record) + 4, 0xAC);
    const auto original = nvs.saved;
    Hal hal;
    auto loaded = hal.settings.load();
    CHECK(!loaded.ok());
    SettingsService service(hal, loaded.value);
    CHECK(service.reboot() == Error::None && fake::restarts == 1 && nvs.writes == 0);
    CHECK(service.deepSleep() == Error::None && nvs.saved == original);
    service.adjustBrightness(-5);
    CHECK(service.save() != Error::None && nvs.writes == 0 && nvs.saved == original);
    CHECK(service.resetDefaults() == Error::None && nvs.writes == 1 && hal.settings.load().ok());
    CHECK(!service.temporary() && loaded.value.brightness == AppConfig{}.brightness);
}

void audioFaults() {
    Wire = {};
    auto& io = fake::i2s;
    I2cBus bus;
    Audio audio;
    CHECK(start(bus));
    CHECK(!audio.beginMic(bus) && !io.installs);
    Wire.codecPresent = true;
    const auto closed = [&] {
        CHECK(!audio.ready() && !audio.micReady() && !io.open && io.closes == io.installs);
        CHECK(!fake::locks && !Wire.unlocked);
    };
    for (bool rx : {false, true}) {
        const auto open = [&] { return rx ? audio.beginMic(bus) : audio.begin(bus, 55); };
        for (auto* problem : {&io.installFail, &io.pinsFail, &io.dmaFail}) {
            *problem = true;
            CHECK(!open());
            closed();
            *problem = false;
        }
        Wire.codecWrites = 0;
        CHECK(open() && audio.micReady() == rx && audio.ready() != rx);
        const int steps = Wire.codecWrites;
        CHECK(steps == (rx ? 25 : 21));
        CHECK(Wire.codec[2] == (rx ? 0x18 : 0x10) && Wire.codec[9] == (rx ? 0x0C : 0x10));
        CHECK((Wire.codec[0x32] == 0) == rx);
        CHECK(open() && steps == Wire.codecWrites); // idempotent
        audio.end();
        audio.end();
        closed();
        // Fail each I2C register individually, including the final one.
        for (int step = 0; step < steps; ++step) {
            Wire.codecWrites = 0;
            Wire.codecFailAt = step;
            CHECK(!open());
            closed();
            CHECK(!Wire.codec[0x32] && Wire.codec[0x0d] == 0xfc);
            CHECK(Wire.codecWrites == step + 1 + (rx ? 5 : 4));
        }
        Wire.codecFailAt = -1;
    }
    fake::now = UINT32_MAX - 100;
    CHECK(audio.begin(bus) && audio.playTone(300, 80));
    io.blocked = true;
    audio.tick(fake::now);
    CHECK(audio.ready() && io.writes == 1);
    audio.tick(fake::now + 250);
    closed();
    io.blocked = false;
    CHECK(audio.begin(bus) && audio.playTone(300, 80));
    io.writeFail = true;
    audio.tick(fake::now);
    closed();
    io.writeFail = false;
    CHECK(audio.begin(bus) && audio.playTone(300, 80));
    CHECK(audio.beginMic(bus) && !audio.ready());
    CHECK(!audio.playTone(300, 80) && io.rx && audio.micLevel() == -60);
    for (unsigned i = 0; i < 128; ++i) io.input.push_back(30);
    for (unsigned i = 0; i < 128; ++i) io.input.push_back(i & 1 ? 16384 : -16384);
    CHECK(std::fabs(audio.micLevel() + 6.0206f) < 0.001f && io.input.empty());
    CHECK(std::fabs(audio.micLevel() + 6.0206f) < 0.001f);
    fake::now += 51;
    CHECK(audio.micLevel() == -60 && audio.micReady());
    fake::now += 200;
    CHECK(audio.micLevel() == -60);
    closed();
    for (auto* problem : {&io.readFail, &io.misalign}) {
        CHECK(audio.beginMic(bus));
        *problem = true;
        CHECK(audio.micLevel() == -60);
        closed();
        *problem = false;
    }
    CHECK(audio.beginMic(bus));
    CHECK(audio.begin(bus) && !audio.micReady() && !io.rx);
    const auto sent = io.writes;
    audio.tick(fake::now);
    CHECK(io.writes == sent); // no old tones after switching streams
    Wire.codecFailAt = Wire.codecWrites;
    audio.setVolume(22);
    closed();
}

void profiles() {
    auto& nvs = fake::nvs;
    nvs = {};
    WifiCredsStore store;
    CHECK(store.upsert("sample", nullptr) == Error::None);
    CHECK(store.upsert("sample", nullptr) == Error::None && nvs.writes == 1);
    CHECK(store.upsert("012345678901234567890123456789012", nullptr) == Error::InvalidArg);
    nvs.saved[0] ^= 1;
    CHECK(store.upsert("test", nullptr) == Error::CorruptData && nvs.writes == 1);
    CHECK(store.remove("sample") == Error::CorruptData && !nvs.active);
}
} // namespace

int main() {
    startup();
    keyboard();
    fifo();
    lostReply();
    wakeFilter();
    transactions();
    motion();
    battery();
    powerActions();
    incompatibleSettings();
    profiles();
    audioFaults();
    std::printf("HAL: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
