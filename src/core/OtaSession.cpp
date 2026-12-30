#include "OtaSession.hpp"
#include "BootHealth.hpp"
#include "FirmwareImage.hpp"
#include "Hex.hpp"
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>
#include <new>

namespace krax {

struct OtaSession::State {
    const esp_partition_t* partition = nullptr;
    esp_ota_handle_t handle = 0;
    bool opened = false;
    size_t expected = 0;
    size_t received = 0;
    uint8_t digest[32]{};
    mbedtls_sha256_context hash{};
    firmware::Expected target{};
    firmware::Prefix header{};

    State() { mbedtls_sha256_init(&hash); }
    ~State() {
        if (opened) esp_ota_abort(handle);
        mbedtls_sha256_free(&hash);
    }

    const char* write(const uint8_t* data, size_t count) {
        if (!count || count > expected - received) return "ota_size_overflow";
        if (mbedtls_sha256_update_ret(&hash, data, count)) return "ota_hash_failed";
        received += count;
        if (!opened) {
            const size_t consumed = header.append(data, count);
            if (!header.ready()) return nullptr;
            if (const char* error = header.validate(target)) return error;
            if (esp_ota_begin(partition, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) return "ota_begin_failed";
            opened = true;
            if (esp_ota_write(handle, header.data(), firmware::kPrefixBytes) != ESP_OK) return "ota_write_failed";
            data += consumed;
            count -= consumed;
        }
        if (count && esp_ota_write(handle, data, count) != ESP_OK) return "ota_write_failed";
        return nullptr;
    }
};

OtaSession::OtaSession() = default;
OtaSession::~OtaSession() = default;

const char* OtaSession::begin(size_t size, const char* sha256, const char* version, const char* elf) {
    if (active()) return "ota_in_progress";
    if (!bootHealth().ready) return "ota_unconfirmed";
    const auto* part = esp_ota_get_next_update_partition(nullptr);
    if (!part) return "no_ota_partition";
    if (size < 65536) return "invalid_ota_size";
    if (size > part->size) return "ota_too_large";

    std::unique_ptr<State> next(new (std::nothrow) State);
    if (!next) return "out_of_memory";
    if (!parseHex(sha256, next->digest)) return "invalid_sha256";
    if (version || elf) {
        if (!version || !firmware::validVersion(version) || !parseHex(elf, next->target.elf)) {
            return "invalid_ota_identity";
        }
        memcpy(next->target.version, version, strlen(version) + 1);
    }
    if (mbedtls_sha256_starts_ret(&next->hash, 0) != 0) return "sha256_init_failed";
    next->expected = size;
    next->partition = part;
    state_ = std::move(next);
    return nullptr;
}

const char* OtaSession::append(const uint8_t* bytes, size_t count) {
    if (!state_) return "no_active_ota";
    const char* error = state_->write(bytes, count);
    if (error) cancel();
    return error;
}

const char* OtaSession::finish(const char* sha256, Receipt& receipt) {
    if (!state_) return "no_active_ota";
    // All exits now release the hash and abort any unfinished SDK write.
    auto transfer = std::move(state_);
    if (!transfer->opened || transfer->received != transfer->expected) return "ota_size_mismatch";
    uint8_t digest[32];
    if (sha256) {
        if (!parseHex(sha256, digest)) return "invalid_sha256";
        if (memcmp(digest, transfer->digest, sizeof(digest))) return "sha256_mismatch";
    }
    if (mbedtls_sha256_finish_ret(&transfer->hash, digest)) return "ota_hash_failed";
    if (memcmp(digest, transfer->digest, sizeof(digest))) return "sha256_mismatch";

    // esp_ota_end consumes the handle on both success and failure.
    const esp_err_t end = esp_ota_end(transfer->handle);
    transfer->opened = false;
    if (end != ESP_OK) return end == ESP_ERR_OTA_VALIDATE_FAILED ? "ota_invalid_image" : "ota_end_failed";
    if (esp_ota_set_boot_partition(transfer->partition) != ESP_OK) return "ota_set_boot_failed";
    receipt.bootSlot = transfer->partition->label;
    receipt.bytes = transfer->received;
    formatHex(digest, receipt.sha256);
    return nullptr;
}

void OtaSession::cancel() { state_.reset(); }
size_t OtaSession::received() const { return state_ ? state_->received : 0; }

uint8_t OtaSession::progress() const {
    // Only the verified reboot is completion.
    return state_ ? static_cast<uint8_t>(state_->received * 99u / state_->expected) : 0;
}

} // namespace krax
