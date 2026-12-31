#include "FakeOta.hpp"
#include "core/Hex.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include "core/LittleFsMount.hpp"
#include "core/MemoryStats.hpp"
#include "core/UsbProvisioner.hpp"
#include "modules/addons/AddonsModule.hpp"
#include "services/ServiceHub.hpp"
#include "vm/KbcFormat.hpp"
#include <dirent.h>
#include <UsbFixtures.hpp>

namespace krax {
const firmware::Descriptor firmware::descriptor = firmware::identity();
MemorySnapshot captureMemorySnapshot() { return {}; }
const LoadStats& currentLoadStats() {
    static const LoadStats load{};
    return load;
}
} // namespace krax

namespace {
using namespace krax;
using namespace fake;
using packets::encode;
using packets::crc;
UsbProvisioner port;
ServiceHub services;
unsigned replies = 0, opened = 0;
std::string message;
ToastTone tone = ToastTone::Info;

void poll() {
    port.poll(services, [](const char* text, ToastTone kind) {
        message = text;
        tone = kind;
    }, [](const char* id) {
        assert(!strcmp(id, "addons.list"));
        ++opened;
    });
}

void feed(const std::string& bytes) {
    Serial.input += bytes;
    do { poll(); } while (Serial.available());
}

void expect(const std::string& field) {
    assert(!Serial.output.empty() && Serial.output.find('\n') == Serial.output.size() - 1);
    if (Serial.output.find(field) == std::string::npos) {
        std::fprintf(stderr, "Reply %u missing %s\n", replies + 1, field.c_str());
        assert(false);
    }
    Serial.output.clear();
    ++replies;
}

void request(const std::string& json, const std::string& field) {
    feed(json + "\n");
    expect(field);
}

void command(const std::string& op, const std::string& fields = {}, const std::string& error = {}) {
    request("{\"v\":1,\"op\":\"" + op + "\"" + (fields.empty() ? "" : "," + fields) + "}",
            error.empty() ? "\"ok\":true,\"op\":\"" + op + "\"" : "\"ok\":false,\"error\":\"" + error + "\"");
}

void mountChecks() {
    flash.raw.back() = 0x7f; // Non-erased tail in a non-aligned partition.
    command("addon_list", {}, "littlefs_mount_failed");
    flash.raw.back() = 0xff;
    flash.readable = false;
    command("addon_list", {}, "littlefs_mount_failed");
    flash.readable = true;
    flash.volume.label = "spiffs";
    command("addon_list", {}, "littlefs_mount_failed");
    flash.volume.label = "littlefs";
    assert(flash.formats == 0 && !ensureLittleFsMounted(false));
    command("addon_list");
    assert(flash.formats == 1 && flash.mounted);
    // Loss of the mount after a successful operation must not look like
    // an empty catalogue. The host may otherwise re-install removed files.
    flash.formatted = flash.mounted = false;
    flash.raw[0] = 0;
    command("addon_list", {}, "littlefs_mount_failed");
    flash.formatted = true;
    command("addon_list");
    assert(flash.formats == 1);
}

void receiver() {
    feed("\r\n  {\"op\":\"hel");
    assert(Serial.output.empty());
    feed("lo\"}\r\n");
    expect("\"transfer\":\"idle\"");
    feed("{\"op\":");
    now += 3000;
    poll();
    command("hello");
    request(std::string(4096, 'z'), "line_too_long");
    request(std::string(1, '\0') + "{\"op\":\"hello\"}", "invalid_json");
    request("{\"op\":\"addon_list\",\"op\":\"hello\"}", "invalid_json");
    request("{\"op\":\"hello\",\"v\":2}", "invalid_version");
    command("hello", "\"target\":\"112233445566\"", "wrong_device");
    command("hello", "\"target\":\"000000000000\"");
    request("{\"op\":\"hello\"}", "\"keyboard_errors\":5,\"keyboard_overflows\":2,\"settings_temporary\":true");
    feed("{\"op\":\"hello\"}\n");
    assert(Serial.output.find("\"battery_pct\"") == std::string::npos);
    expect("\"battery_ready\":false");
    auto& data = services.hal.power.data;
    data.rawMv = data.filteredMv = 3800;
    data.percent = 50;
    request("{\"op\":\"hello\"}", "\"battery_ready\":true,\"battery_mv\":3800,\"battery_pct\":50");
    Serial.input = "{\"op\":\"hello\"}\n{\"op\":\"addon_list\"}\n";
    poll();
    assert(Serial.available());
    expect("\"op\":\"hello\"");
    poll();
    expect("\"op\":\"addon_list\"");
}

Buffer app(bool runnable = true) {
    using namespace krax::vm;
    KbcHeader header{};
    memcpy(header.magic, kKbcMagic, 4);
    header.version = kKbcVersion;
    header.fnMount = header.fnTick = header.fnAction = header.fnDraw = header.fnUnmount = kKbcInvalidFunc;
    header.initFn = runnable ? 0 : kKbcInvalidFunc;
    header.funcCount = 1;
    header.codeBytes = 1229;
    KbcFuncDesc desc{kKbcInvalidFunc, 0, 0, 0, static_cast<uint16_t>(header.codeBytes)};
    Buffer result(sizeof(header) + sizeof(desc) + header.codeBytes, static_cast<uint8_t>(KbcOp::Nop));
    memcpy(result.data(), &header, sizeof(header));
    memcpy(result.data() + sizeof(header), &desc, sizeof(desc));
    result.back() = static_cast<uint8_t>(KbcOp::Halt);
    return result;
}

const std::string file = "/addons/demo.kbc", saved = "/addons/demo.kv", tmp = file + ".tmp";
const std::string slug = "\"slug\":\"demo\"";
const Buffer old{4, 5, 6}, kv{7, 8, 9};

void preserved() {
    assert(!port.transferring() && !fs.files.count(tmp));
    assert(fs.files.at(file) == old && fs.files.at(saved) == kv);
    assert(!fs.renames && !AddonsModule::changes);
}

void startApp(const Buffer& image, bool upload = true) {
    command("addon_begin", slug + ",\"size\":" + std::to_string(image.size()));
    assert(port.transferring() && !port.isOtaActive() && fs.files.count(tmp));
    if (!upload) return;
    command("addon_chunk", encode(image, 0, 1024));
    command("addon_chunk", encode(image, 1024, image.size() - 1024));
}

void transfers() {
    const auto data = app();
    fs.directory = true;
    fs.files[file] = old;
    fs.files[saved] = kv;
    command("addon_begin", "\"slug\":\"not.valid\"", "invalid_slug");
    command("addon_begin", slug + ",\"ext\":\"lua\"", "kbc_required");
    command("addon_begin", slug + ",\"size\":32769", "addon_too_large");
    fs.openError = true;
    command("addon_begin", slug, "addon_open_failed");
    fs.openError = false;
    preserved();

    now = UINT32_MAX - 100;
    startApp(data, false);
    command("ota_begin", {}, "addon_in_progress");
    command("addon_del", slug, "addon_in_progress");
    command("addon_chunk", "\"data\":\"?\"", "bad_base64");
    command("addon_chunk", encode(data, 0, 1024));
    command("addon_chunk", encode(data, 0, 1024), "offset_mismatch");
    command("addon_abort", "\"slug\":\"other\"", "slug_mismatch");
    now += usb::kIdleMs - 1;
    poll();
    assert(port.transferring() && fs.files.at(tmp).size() == 1024);
    ++now;
    poll();
    preserved();
    assert(tone == ToastTone::Warn);

    startApp(data, false);
    fs.writeError = true;
    command("addon_chunk", encode(data, 0, 1024), "addon_write_failed");
    fs.writeError = false;
    preserved();
    startApp(data);
    command("addon_commit", "\"crc32\":\"ABCD1234\"", "crc32_mismatch");
    preserved();
    startApp(data);
    command("addon_commit", {}, "crc32_required");
    preserved();
    startApp(data, false);
    command("addon_commit", crc(data), "size_mismatch");
    preserved();
    for (auto fault : {&fs.readError, &fs.corruptRead, &fs.renameError}) {
        startApp(data);
        *fault = true;
        command("addon_commit", crc(data), fs.renameError ? "addon_commit_failed" : "addon_verify_failed");
        *fault = false;
        preserved();
    }
    auto broken = data;
    broken[0] ^= 0x80;
    startApp(broken);
    command("addon_commit", crc(broken), "invalid_kbc");
    preserved();
    const auto library = app(false);
    startApp(library);
    command("addon_commit", crc(library), "missing_entrypoint");
    preserved();

    startApp(data);
    command("addon_commit", slug + "," + crc(data));
    assert(!port.transferring() && !fs.files.count(tmp));
    assert(fs.files.at(file) == data && fs.files.at(saved) == kv);
    assert(fs.renames == 1 && AddonsModule::changes == 1);
    request("{\"op\":\"addon_list\"}", crc(data));
    fs.readError = true;
    command("addon_list", {}, "addon_read_failed");
    fs.readError = false;
    for (unsigned i = 0; i < 10; ++i) fs.files["/addons/other" + std::to_string(i) + ".kbc"] = {1};
    fs.files[file + ".tmp"] = {2};
    fs.opens = 0;
    request("{\"op\":\"addon_list\"}", "\"total\":11,\"has_more\":true");
    assert(fs.opens == 8);
    request("{\"op\":\"addon_list\",\"offset\":8}", "\"total\":11,\"has_more\":false");
    assert(fs.opens == 11);
    failAt = 10; // Failure after the first page must still fail the full response.
    command("addon_list", {}, "addon_list_failed");
    failAt = -1;
    closeFail = true;
    command("addon_list", {}, "addon_list_failed");
    closeFail = false;
    fs.openError = true;
    command("addon_list", {}, "addon_list_failed");
    fs.openError = false;
    assert(!directoryOpen);
    command("addon_run", slug + ",\"session\":4294967296", "invalid_session");
    command("addon_run", slug);
    assert(opened == 1 && AddonsModule::active == "demo");
    command("addon_del", slug, "addon_running");
    AddonsModule::active.clear();
    fs.removeError = true;
    command("addon_del", slug, "addon_del_failed");
    assert(fs.files.at(file) == data && fs.files.at(saved) == kv);
    fs.removeError = false;
    command("addon_del", slug);
    assert(!fs.files.count(file) && !fs.files.count(saved) && !fs.files.count(tmp));
}

void updates() {
    const auto image = fixture();
    const auto fields = "\"size\":" + std::to_string(image.size()) + ",\"sha256\":\"" + fileSha +
                        "\",\"fw_version\":\"" + tag.version + "\",\"elf_sha256\":\"" + elfSha + "\"";
    const auto start = [&] {
        trace = {};
        message.clear();
        command("ota_begin", fields);
        assert(port.isOtaActive() && !port.progress());
    };
    const auto upload = [&] {
        start();
        for (size_t i = 0; i < image.size(); i += 1024) {
            command("ota_chunk", encode(image, i, std::min<size_t>(image.size() - i, 1024)));
            assert(port.progress() == ((i + 1024 >= image.size()) ? 99 : (i + 1024) * 99 / image.size()));
        }
        assert(trace.flash == image && trace.hashInput == image);
    };
    const auto failed = [&] {
        assert(!port.transferring() && tone == ToastTone::Err && !message.empty());
        const auto failure = message;
        command("ota_abort"); // Cleanup after rejection must not hide its cause.
        assert(failure == message && !reboots && !trace.selected && !trace.hashes);
        assert(trace.cancelled + trace.closed == trace.opened);
    };
    command("ota_begin", "\"size\":65536", "sha256_required");
    start();
    command("addon_list", {}, "ota_in_progress");
    command("ota_chunk", encode(image, 0, 351));
    command("ota_chunk", encode(image, 0, 351), "offset_mismatch");
    assert(port.isOtaActive() && !trace.opened);
    command("ota_abort");
    assert(!port.transferring() && !trace.opened && message == "Update cancelled");
    start();
    auto wrong = image;
    wrong[kDescriptorOffset + offsetof(Descriptor, board)] ^= 1;
    command("ota_chunk", encode(wrong, 0, 1024), "ota_wrong_board");
    failed();
    assert(!trace.opened && message.find("board") != std::string::npos);
    start();
    trace.failure = Trace::Write;
    command("ota_chunk", encode(image, 0, 1024), "ota_write_failed");
    failed();
    start();
    command("ota_chunk", encode(image, 0, 1024));
    command("ota_commit", {}, "ota_size_mismatch");
    failed();
    start();
    command("ota_chunk", encode(image, 0, 1024));
    now += usb::kIdleMs;
    poll();
    assert(!port.transferring() && trace.cancelled == 1 && !trace.selected && !reboots);
    upload();
    trace.failure = Trace::BadHash;
    command("ota_commit", {}, "sha256_mismatch");
    failed();
    assert(message.find("Checksum") != std::string::npos);
    upload();
    trace.failure = Trace::Select;
    command("ota_commit", {}, "ota_set_boot_failed");
    failed();
    upload();
    command("ota_commit");
    assert(!port.transferring() && trace.selected == 1 && reboots == 1 && Serial.flushes == 1);
}

// The client and the production firmware exchange their real packets on
// stdin/stdout. Only the SDK, peripherals, flash and reboot are simulated.
int loopback(const char* digest) {
    std::ifstream file("firmware.bin", std::ios::binary);
    assert(file.good());
    const Buffer image{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    assert(image.size() > kDescriptorOffset + sizeof(Descriptor));
    assert(parseHex(digest, trace.referenceDigest));
    trace.reference = &image;
    health.runningSlot = health.bootSlot = "app0";
    health.imageState = "valid";
    memset(health.elfSha256, 'a', 64);
    assert(ensureLittleFsMounted());
    fs.directory = true;
    for (uint8_t i = 0; i < 11; ++i) {
        fs.files["/addons/test" + std::to_string(i) + ".kbc"] = {0, i, 0xff};
    }

    std::string line;
    while (std::getline(std::cin, line)) {
        feed(line + "\n");
        assert(!Serial.output.empty());
        if (reboots && strcmp(health.runningSlot, nextPartition.label)) {
            assert(reboots == 1 && trace.selected == 1 && trace.flash == image);
            assert(trace.hashInput == trace.flash && !trace.hashes && !port.transferring());
            health.runningSlot = health.bootSlot = nextPartition.label;
            uint8_t identity[32];
            memcpy(identity, trace.flash.data() + kElfOffset, sizeof(identity));
            formatHex(identity, health.elfSha256);
        }
        std::cout << Serial.output << std::flush;
        Serial.output.clear();
    }
    assert(reboots == 1 && trace.selected == 1 && !port.transferring());
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    health.ready = true;
    health.updateCapacity = nextPartition.size;
    if (argc == 3 && !strcmp(argv[1], "--loopback")) return loopback(argv[2]);
    assert(argc == 1);
    mountChecks();
    receiver();
    transfers();
    updates();
    std::printf("USB: %u replies, verified cleanup, preserved add-ons and checked restart\n", replies);
}
