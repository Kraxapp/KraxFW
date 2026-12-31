#pragma once

// The two native test binaries share one deterministic SDK fixture per process.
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

static esp_partition_t nextPartition{"app1", 0x300000};
static BootHealth health;
const BootHealth& krax::bootHealth() { return health; }

struct Trace {
    Buffer flash, hashInput;
    // In the pipe test, use the reference digest only for the exact bytes
    // hashed independently by Python. The SDK itself is not linked here.
    const Buffer* reference = nullptr;
    uint8_t referenceDigest[32]{};
    int opened = 0, closed = 0, cancelled = 0, selected = 0, hashes = 0;
    enum Failure { None, Begin, Write, End, Select, StartHash, UpdateHash, FinishHash, BadHash } failure = None;
};
static Trace trace;

const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) { return &nextPartition; }
int esp_ota_begin(const esp_partition_t* part, size_t mode, esp_ota_handle_t* handle) {
    assert(part == &nextPartition && mode == OTA_WITH_SEQUENTIAL_WRITES && !trace.opened);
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
    assert(part == &nextPartition && trace.closed && !trace.cancelled && !trace.selected);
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
    if (trace.reference) {
        if (trace.hashInput != *trace.reference) return -1;
        memcpy(dst, trace.referenceDigest, sizeof(trace.referenceDigest));
    } else {
        memset(dst, trace.failure == Trace::BadHash ? 0x10 : 0xab, 32);
    }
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
