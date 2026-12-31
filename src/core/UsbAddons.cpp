#include "UsbProvisioner.hpp"
#include "core/Hex.hpp"
#include "core/LittleFsMount.hpp"
#include "modules/addons/AddonsModule.hpp"
#include "vm/AddonDirectory.hpp"
#include "vm/KbcFile.hpp"
#include "vm/KbcInstall.hpp"
#include <Arduino.h>
#include <LittleFS.h>
#include <cstdio>
#include <cstring>

namespace krax {
namespace {
struct AddonListEntry {
    char slug[41];
    size_t size;
    uint32_t crc;
};

} // namespace

void UsbProvisioner::cleanupAddonTmp() {
    if (!addonUploadOpen_) return;
    addonFile_.close();
    if (addonSlug_[0]) {
        char tmp[64];
        vm::addonPath(tmp, addonSlug_, "kbc.tmp");
        LittleFS.remove(tmp);
    }
    addonUploadOpen_ = false;
    addonSlug_[0] = '\0';
    addonBytes_ = addonExpectedBytes_ = 0;
    addonCrc_ = 0;
}

void UsbProvisioner::handleAddonList(const char* line) {
    size_t offset = 0;
    if (json_mini::findKeyValue(line, "offset") && !json_mini::extractUInt(line, "offset", offset)) {
        return sendError("invalid_offset");
    }

    AddonListEntry entries[kAddonListPageSize]{};
    uint8_t* const crcBuf = rx_.borrowChunkBuffer();
    const auto readEntry = [&](const char* slug, size_t index) -> const char* {
        char path[64];
        vm::addonPath(path, slug);
        File file = LittleFS.open(path, FILE_READ);
        if (!file || file.isDirectory()) return "addon_read_failed";
        auto& item = entries[index];
        strcpy(item.slug, slug);
        item.size = file.size();
        size_t remaining = item.size;
        while (remaining) {
            const size_t n = file.read(crcBuf, remaining < usb::kMaxChunkBytes ? remaining : usb::kMaxChunkBytes);
            if (!n || n > remaining) return "addon_read_failed";
            item.crc = json_mini::crc32Update(item.crc, crcBuf, n);
            remaining -= n;
        }
        return nullptr;
    };
    const auto page = vm::readAddonPage(offset, kAddonListPageSize, readEntry);
    if (page.error) return sendError(page.error);
    const auto pageCount = page.count;
    const auto total = page.total;
    const bool hasMore = (offset < total) && (pageCount < (total - offset));
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_list\",\"offset\":%u,\"total\":%u,"
                  "\"has_more\":%s,\"addons\":[",
                  static_cast<unsigned>(offset),
                  static_cast<unsigned>(total),
                  hasMore ? "true" : "false");

    // addonSlug has already restricted names to a safe ASCII alphabet.
    char crcHex[9]{};
    for (size_t i = 0; i < pageCount; ++i) {
        if (i > 0) Serial.print(',');
        json_mini::crc32Hex(entries[i].crc, crcHex);
        Serial.printf("{\"slug\":\"%s\",\"ext\":\"%s\",\"size\":%u,\"crc32\":\"%s\"}",
                      entries[i].slug,
                      "kbc",
                      static_cast<unsigned>(entries[i].size),
                      crcHex);
    }
    Serial.print("]}\n");
}

void UsbProvisioner::handleAddonBegin(const char* line) {
    char slug[41];
    if (!json_mini::extractString(line, "slug", slug, sizeof(slug)) || !vm::validSlug(slug)) {
        return sendError("invalid_slug");
    }
    size_t expected = 0;
    const auto* size = json_mini::findKeyValue(line, "size");
    if (size && !json_mini::detail::isJsonNull(size)) {
        if (!json_mini::extractUInt(line, "size", expected) || !expected) return sendError("invalid_size");
        if (expected > vm::kKbcMaxFileSize) return sendError("addon_too_large");
    }
    char ext[8];
    const auto* type = json_mini::findKeyValue(line, "ext");
    if (type && !json_mini::detail::isJsonNull(type) &&
        (!json_mini::extractString(line, "ext", ext, sizeof(ext)) || strcmp(ext, "kbc"))) {
        return sendError(!strcmp(ext, "lua") ? "kbc_required" : "invalid_ext");
    }
    if (!ensureLittleFsMounted()) return sendError("littlefs_mount_failed");
    if (!LittleFS.exists("/addons") && !LittleFS.mkdir("/addons")) return sendError("addon_open_failed");

    char tmp[64];
    vm::addonPath(tmp, slug, "kbc.tmp");
    addonFile_ = LittleFS.open(tmp, FILE_WRITE);
    if (!addonFile_) return sendError("addon_open_failed");
    strcpy(addonSlug_, slug);
    addonBytes_ = 0;
    addonExpectedBytes_ = expected;
    addonCrc_ = 0;
    addonUploadOpen_ = true;
    lastTransferMs_ = millis();
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_begin\",\"slug\":\"%s\",\"ext\":\"kbc\",\"max_chunk\":%u}\n",
                  addonSlug_, static_cast<unsigned>(usb::kMaxChunkBytes));
}

static bool slugMatches(const char* line, const char* expected) {
    char slug[41];
    return !json_mini::findKeyValue(line, "slug") ||
           (json_mini::extractString(line, "slug", slug, sizeof(slug)) && !strcmp(slug, expected));
}

void UsbProvisioner::handleAddonChunk(char* line) {
    if (!addonUploadOpen_) return sendError("no_active_upload");
    if (!slugMatches(line, addonSlug_)) return sendError("slug_mismatch");
    size_t n = 0;
    if (const char* error = usb::readChunk(line, addonBytes_, n)) return sendError(error);
    const auto* raw = reinterpret_cast<const uint8_t*>(line);
    const size_t limit = addonExpectedBytes_ ? addonExpectedBytes_ : vm::kKbcMaxFileSize;
    if (n > limit - addonBytes_) {
        const auto* reason = addonExpectedBytes_ ? "size_mismatch" : "addon_too_large";
        cleanupAddonTmp();
        return sendError(reason);
    }
    if (addonFile_.write(raw, n) != n) {
        cleanupAddonTmp();
        return sendError("addon_write_failed");
    }
    addonBytes_ += n;
    addonCrc_ = json_mini::crc32Update(addonCrc_, raw, n);
    lastTransferMs_ = millis();
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_chunk\",\"bytes\":%u}\n", static_cast<unsigned>(addonBytes_));
}

void UsbProvisioner::handleAddonCommit(const char* line, ToastFn onToast) {
    if (!addonUploadOpen_) return sendError("no_active_upload");
    if (!slugMatches(line, addonSlug_)) return sendError("slug_mismatch");
    auto fail = [&](const char* reason) {
        cleanupAddonTmp();
        sendError(reason);
    };
    if (addonExpectedBytes_ && addonExpectedBytes_ != addonBytes_) return fail("size_mismatch");
    const auto* crc = json_mini::findKeyValue(line, "crc32");
    if (!crc || json_mini::detail::isJsonNull(crc)) return fail("crc32_required");
    char expected[9], actual[9];
    uint8_t bytes[4];
    if (!json_mini::extractString(line, "crc32", expected, sizeof(expected)) ||
        !parseHex(expected, bytes)) return fail("invalid_crc32");
    json_mini::crc32Hex(addonCrc_, actual);
    formatHex(bytes, expected);
    if (strcmp(actual, expected)) return fail("crc32_mismatch");

    addonFile_.close();
    char tmp[64], path[64];
    vm::addonPath(tmp, addonSlug_, "kbc.tmp");
    vm::addonPath(path, addonSlug_);
    if (addonBytes_ < sizeof(vm::KbcHeader)) return fail("invalid_kbc");
    vm::KbcFile image;
    if (image.read(tmp) || image.size != addonBytes_ ||
        json_mini::crc32Update(0, image.bytes.get(), image.size) != addonCrc_) return fail("addon_verify_failed");
    if (const char* error = vm::validateKbcInstall(image.bytes.get(), image.size)) return fail(error);

    // Replace in one LittleFS rename. A failed write, validation or rename
    // must always leave the previously runnable image and KV data intact.
    if (!LittleFS.rename(tmp, path)) return fail("addon_commit_failed");
    addonUploadOpen_ = false;
    const bool changed = AddonsModule::notifyInstalled(addonSlug_, image.bytes.get(), image.size);
    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_commit\",\"slug\":\"%s\",\"ext\":\"kbc\","
                  "\"bytes\":%u,\"crc32\":\"%s\",\"restart_required\":%s}\n",
                  addonSlug_, static_cast<unsigned>(addonBytes_), actual, changed ? "true" : "false");
    if (onToast) {
        char msg[40];
        snprintf(msg, sizeof(msg), "Installed %.29s", addonSlug_);
        onToast(changed ? "New file - Fn+Enter to run" : msg, ToastTone::Ok);
    }
}

void UsbProvisioner::handleAddonDel(const char* line) {
    char slug[41]{};
    if (!json_mini::extractString(line, "slug", slug, sizeof(slug)) || !vm::validSlug(slug)) {
        sendError("invalid_slug");
        return;
    }
    if (!ensureLittleFsMounted()) {
        sendError("littlefs_mount_failed");
        return;
    }

    if (AddonsModule::isRunning(slug)) return sendError("addon_running");
    static constexpr const char* kExts[] = {"kbc", "kv", "kv.tmp", "kbc.tmp"};
    char path[64]{};
    unsigned removed = 0;
    for (const char* ext : kExts) {
        vm::addonPath(path, slug, ext);
        if (LittleFS.exists(path)) {
            if (!LittleFS.remove(path)) {
                sendError("addon_del_failed");
                return;
            }
            ++removed;
            AddonsModule::notifyFilesChanged();
        }
    }

    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_del\",\"slug\":\"%s\",\"removed\":%u}\n",
                  slug, removed);
}

void UsbProvisioner::handleAddonRun(const char* line, OpenModuleFn onOpenModule) {
    char slug[41]{};
    if (!json_mini::extractString(line, "slug", slug, sizeof(slug)) || !vm::validSlug(slug)) {
        sendError("invalid_slug");
        return;
    }
    if (!ensureLittleFsMounted()) {
        sendError("littlefs_mount_failed");
        return;
    }

    char kbcPath[64]{};
    vm::addonPath(kbcPath, slug);
    File f = LittleFS.open(kbcPath, FILE_READ);
    if (!f || f.isDirectory()) {
        if (f) f.close();
        sendError("addon_not_found");
        return;
    }
    f.close();

    size_t session = 0, breakpoint = 65535;
    if (json_mini::findKeyValue(line, "session") &&
        (!json_mini::extractUInt(line, "session", session) || !session || session > UINT32_MAX)) {
        return sendError("invalid_session");
    }
    if (json_mini::findKeyValue(line, "breakpoint") &&
        (!session || !json_mini::extractUInt(line, "breakpoint", breakpoint) || breakpoint > 65535)) {
        return sendError("invalid_breakpoint");
    }
    AddonsModule::requestAutoLaunch(slug, static_cast<uint32_t>(session), static_cast<uint16_t>(breakpoint));
    if (onOpenModule) {
        onOpenModule("addons.list");
    }

    Serial.printf("{\"v\":1,\"ok\":true,\"op\":\"addon_run\",\"slug\":\"%s\"}\n", slug);
}

void UsbProvisioner::handleAddonAbort(const char* line) {
    if (addonUploadOpen_ && !slugMatches(line, addonSlug_)) return sendError("slug_mismatch");
    cleanupAddonTmp();
    Serial.print("{\"v\":1,\"ok\":true,\"op\":\"addon_abort\"}\n");
}

} // namespace krax
