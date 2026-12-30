#include "core/BootHealth.hpp"
#include "core/FirmwareImage.hpp"
#include "core/OtaSession.hpp"
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <vector>

using namespace krax;
using namespace krax::firmware;
using Buffer = std::vector<uint8_t>;

static esp_partition_t partition{"app1", 0x300000};
static BootHealth health;
const BootHealth& krax::bootHealth() { return health; }

struct Trace {
    Buffer flash, hashInput;
    int opened = 0, closed = 0, cancelled = 0, selected = 0, hashes = 0;
    enum Failure { None, Begin, Write, End, Select, StartHash, UpdateHash, FinishHash, BadHash } failure = None;
};
static Trace trace;

const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) { return &partition; }
int esp_ota_begin(const esp_partition_t* part, size_t mode, esp_ota_handle_t* handle) {
    assert(part == &partition && mode == OTA_WITH_SEQUENTIAL_WRITES && !trace.opened);
    if (trace.failure == Trace::Begin) return -1;
    *handle = 37;
    trace.opened++;
    return ESP_OK;
}
int esp_ota_abort(esp_ota_handle_t handle) {
    assert(handle == 37 && trace.opened && !trace.closed && !trace.cancelled);
    trace.cancelled++;
    return ESP_OK;
}
int esp_ota_write(esp_ota_handle_t handle, const void* src, size_t length) {
    assert(handle == 37 && length && trace.opened && !trace.closed && !trace.cancelled);
    if (trace.failure == Trace::Write) return -1;
    const auto* bytes = static_cast<const uint8_t*>(src);
    trace.flash.insert(trace.flash.end(), bytes, bytes + length);
    return ESP_OK;
}
int esp_ota_end(esp_ota_handle_t handle) {
    assert(handle == 37 && trace.opened && !trace.closed && !trace.cancelled);
    trace.closed++;
    return trace.failure == Trace::End ? ESP_ERR_OTA_VALIDATE_FAILED : ESP_OK;
}
int esp_ota_set_boot_partition(const esp_partition_t* part) {
    assert(part == &partition && trace.closed && !trace.cancelled && !trace.selected);
    if (trace.failure == Trace::Select) return -1;
    trace.selected++;
    return ESP_OK;
}
void mbedtls_sha256_init(mbedtls_sha256_context*) { ++trace.hashes; }
void mbedtls_sha256_free(mbedtls_sha256_context*) { assert(trace.hashes == 1); --trace.hashes; }
int mbedtls_sha256_starts_ret(mbedtls_sha256_context*, int mode) {
    assert(mode == 0);
    return trace.failure == Trace::StartHash;
}
int mbedtls_sha256_update_ret(mbedtls_sha256_context*, const uint8_t* src, size_t length) {
    trace.hashInput.insert(trace.hashInput.end(), src, src + length);
    return trace.failure == Trace::UpdateHash;
}
int mbedtls_sha256_finish_ret(mbedtls_sha256_context*, uint8_t* dst) {
    memset(dst, trace.failure == Trace::BadHash ? 0x10 : 0xab, 32);
    return trace.failure == Trace::FinishHash;
}

constexpr char fileSha[] = "abababababababababababababababababababababababababababababababab";
constexpr char elfSha[]  = "CDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCDCD";
constexpr auto tag = identity();

static Buffer fixture() {
    Buffer image(65553);
    for (size_t i = 0; i < image.size(); ++i) image[i] = static_cast<uint8_t>(i);
    image[0] = 0xe9; image[1] = 6; image[12] = 9; image[13] = 0;
    memcpy(image.data() + 32, "\x32\x54\xcd\xab", 4);
    memset(image.data() + kElfOffset, 0xcd, 32);
    memcpy(image.data() + kDescriptorOffset, &tag, sizeof(tag));
    return image;
}

static void cleared(const OtaSession& update) {
    assert(!update.active() && !update.progress() && !update.received());
    assert(!trace.hashes && trace.opened == trace.closed + trace.cancelled);
}

static void rejectHeader(size_t offset, const char* reason) {
    auto image = fixture();
    image[offset] ^= 0x80;
    trace = {};
    OtaSession update;
    assert(!update.begin(image.size(), fileSha, tag.version, elfSha));
    assert(!update.append(image.data(), kPrefixBytes - 1));
    assert(!trace.opened);
    const char* error = update.append(image.data() + kPrefixBytes - 1, 1);
    assert(error && !strcmp(error, reason));
    cleared(update);
    assert(!trace.opened && !trace.selected && trace.flash.empty());
}

int main() {
    auto image = fixture();
    OtaSession update;
    OtaSession::Receipt receipt;
    assert(update.begin(image.size(), fileSha, nullptr, nullptr));
    health.ready = true;
    assert(update.begin(image.size(), fileSha, tag.version, nullptr));
    assert(update.begin(image.size(), fileSha, nullptr, elfSha));
    assert(update.begin(image.size(), "a", nullptr, nullptr));
    assert(update.begin(image.size(), fileSha, tag.version, "0z"));
    assert(update.begin(1024, fileSha, nullptr, nullptr));
    assert(update.begin(partition.size + 1, fileSha, nullptr, nullptr));
    cleared(update);
    rejectHeader(0, "ota_invalid_image");
    rejectHeader(12, "ota_invalid_image");
    rejectHeader(32, "ota_invalid_image");
    rejectHeader(kElfOffset, "ota_wrong_build");
    rejectHeader(kDescriptorOffset, "ota_missing_descriptor");
    rejectHeader(kDescriptorOffset + 6, "ota_unknown_format");
    rejectHeader(kDescriptorOffset + offsetof(Descriptor, board), "ota_wrong_board");
    rejectHeader(kDescriptorOffset + offsetof(Descriptor, version), "ota_wrong_version");

    for (size_t chunk : {1, 17, 180, 351, 352, 353, 640, 1024}) {
        trace = {};
        assert(!update.begin(image.size(), fileSha, tag.version, elfSha));
        assert(update.begin(image.size(), fileSha, nullptr, nullptr));
        for (size_t i = 0; i < image.size(); i += chunk) {
            const size_t n = std::min(chunk, image.size() - i);
            assert(!update.append(image.data() + i, n));
            assert(update.received() == i + n);
            assert(trace.opened == (i + n >= kPrefixBytes));
        }
        assert(update.progress() == 99);
        assert(!update.finish(fileSha, receipt));
        assert(receipt.bytes == image.size() && !strcmp(receipt.sha256, fileSha) && !strcmp(receipt.bootSlot, "app1"));
        assert(trace.hashInput == image && trace.flash == image && trace.selected == 1);
        assert(update.finish(nullptr, receipt));
        cleared(update);
    }

    for (auto fail : {Trace::Begin, Trace::Write, Trace::End, Trace::Select,
                      Trace::StartHash, Trace::UpdateHash, Trace::FinishHash, Trace::BadHash}) {
        trace = {};
        trace.failure = fail;
        const char* error = update.begin(image.size(), fileSha, tag.version, elfSha);
        if (!error) error = update.append(image.data(), image.size());
        if (!error) error = update.finish(nullptr, receipt);
        assert(error && !trace.selected);
        cleared(update);
    }

    for (size_t n : {1u, 1024u}) {
        trace = {};
        assert(!update.begin(image.size(), fileSha, nullptr, nullptr));
        assert(!update.append(image.data(), n));
        update.cancel();
        update.cancel();
        assert(!trace.selected && trace.cancelled == (n >= kPrefixBytes));
        cleared(update);
    }
    trace = {};
    assert(!update.begin(image.size(), fileSha, nullptr, nullptr));
    assert(!update.append(image.data(), image.size()));
    assert(update.finish(elfSha, receipt));
    assert(!trace.selected);
    cleared(update);
    puts("OTA preflight, fragment boundaries, resource lifetime and failure tests passed.");
}
