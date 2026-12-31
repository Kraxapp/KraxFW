#include "FakeOta.hpp"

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
    assert(update.begin(nextPartition.size + 1, fileSha, nullptr, nullptr));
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
