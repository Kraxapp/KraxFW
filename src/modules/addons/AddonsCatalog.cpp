#include "AddonsModule.hpp"
#include "core/Utf8.hpp"
#include "vm/AddonDirectory.hpp"
#include "vm/KbcFile.hpp"
#include <LittleFS.h>
#include <cstdio>
#include <cstring>

namespace krax {

namespace {
void formatPermSummary(uint16_t mask, char* out, size_t maxLen) {
    if (!out || maxLen == 0) return;
    struct PermName {
        uint16_t bit;
        const char* label;
    };
    static constexpr PermName kNames[] = {
        {vm::KbcPerm::Storage, "KV"},
        {vm::KbcPerm::Led,     "LED"},
        {vm::KbcPerm::Audio,   "AUD"},
        {vm::KbcPerm::Mic,     "MIC"},
        {vm::KbcPerm::Ir,      "IR"},
        {vm::KbcPerm::Imu,     "IMU"},
        {vm::KbcPerm::Power,   "PWR"},
        {vm::KbcPerm::Bus,     "BUS"},
        {vm::KbcPerm::Wifi,    "WIFI"},
        {vm::KbcPerm::Ble,     "BLE"},
        {vm::KbcPerm::Hid,     "HID"},
    };
    out[0] = '\0';
    size_t pos = 0;
    for (const auto& p : kNames) {
        if ((mask & p.bit) == 0) continue;
        const int n = snprintf(out + pos, maxLen - pos, "%s%s", pos ? " " : "", p.label);
        if (n <= 0 || pos + static_cast<size_t>(n) >= maxLen) break;
        pos += static_cast<size_t>(n);
    }
    if (pos == 0) {
        snprintf(out, maxLen, (mask & vm::KbcPerm::Ui) ? "UI only" : "None");
    }
}
} // namespace

void AddonsModule::scanLittleFs(ui::UiHost& host, bool preserve) {
    // A file can move to another page after an install. Remember its name
    // before replacing the page, then restore it after the local sort.
    const auto selected = list_.selected();
    const auto keep = preserve && selected < count_ ? files_[selected] : AddonFile{};
    filesChanged_ = false;
    confirmingSnap_ = false;
    host.clearConfirm();
    const auto readEntry = [&](const char* slug, size_t index) -> const char* {
        strcpy(files_[index].slug, slug);
        return nullptr;
    };
    auto page = vm::readAddonPage(pageStart_, kMaxFiles, readEntry, filter_, keep.slug);
    if (!page.error) {
        const size_t desired = page.focus != SIZE_MAX ? page.focus : pageStart_;
        const size_t last = page.total ? page.total - 1 : 0;
        const size_t start = (desired < last ? desired : last) / kMaxFiles * kMaxFiles;
        if (start != pageStart_) {
            pageStart_ = start;
            if (page.total) page = vm::readAddonPage(start, kMaxFiles, readEntry, filter_);
        }
    }
    fsReady_ = !page.error;
    count_ = page.count;
    total_ = page.total;

    // Sort alphabetically by slug.
    for (size_t i = 1; i < count_; ++i) {
        const AddonFile key = files_[i];
        size_t j = i;
        while (j > 0 && strcmp(key.slug, files_[j - 1].slug) < 0) {
            files_[j] = files_[j - 1];
            --j;
        }
        files_[j] = key;
    }

    uint16_t cursor = preserve ? selected : 0;
    for (size_t i = 0; i < count_; ++i) {
        if (!strcmp(files_[i].slug, keep.slug)) { cursor = static_cast<uint16_t>(i); break; }
    }
    list_.configure(static_cast<uint16_t>(count_), host.profile().visibleRows, cursor);
    host.invalidate(Dirty::All);
}

void AddonsModule::openSearch(ui::UiHost& host) {
    view_ = View::Find;
    search_.input.set(filter_);
    updateMatches(host);
    host.invalidate(Dirty::All);
}

void AddonsModule::updateMatches(ui::UiHost& host) {
    search_.pending = false;
    search_.failed = false;
    search_.matches = 0;
    if (!search_.input.empty()) {
        const auto read = [&](const char* slug, size_t row) -> const char* {
            strcpy(search_.preview[row].slug, slug);
            return nullptr;
        };
        const auto page = vm::readAddonPage(0, Search::kPreviewRows, read, search_.input.c_str());
        search_.failed = page.error != nullptr;
        search_.matches = page.total;
    }
    host.invalidate(Dirty::Content | Dirty::StatusBar);
}

void AddonsModule::editSearch(ui::UiHost& host, const ui::InputAction& action) {
    if (!action.raw || !action.isPressOrRepeat()) return;
    if (action.isAction() && action.isPress()) {
        search_.input.clear();
        updateMatches(host);
        return;
    }
    auto key = *action.raw;
    if (key.code == KeyCode::Char) {
        if (key.ch >= 'A' && key.ch <= 'Z') key.ch += 'a' - 'A';
        if (!((key.ch >= 'a' && key.ch <= 'z') || (key.ch >= '0' && key.ch <= '9') ||
              key.ch == '-' || key.ch == '_')) return;
    }
    const auto length = search_.input.length();
    switch (search_.input.handleKey(key, false, true)) {
        case TextEditAction::Changed:
            if (length != search_.input.length()) {
                search_.editedAt = host.nowMs();
                search_.pending = true;
            }
            host.invalidate(Dirty::Content | Dirty::StatusBar);
            break;
        case TextEditAction::Cancel:
            view_ = View::List;
            host.invalidate(Dirty::All);
            break;
        case TextEditAction::Submit:
            // Submit only filters the list. Running an add-on always takes
            // a separate physical press, even for a single match.
            strcpy(filter_, search_.input.c_str());
            snprintf(filterTitle_, sizeof(filterTitle_), "Find · %s", filter_);
            pageStart_ = 0;
            view_ = View::List;
            scanLittleFs(host, false);
            break;
        case TextEditAction::None: break;
    }
}

void AddonsModule::loadKbcMeta(const char* slug) {
    kbcValid_ = false;
    kbcSizeBytes_ = 0;
    kbcRawKeys_ = false;
    snprintf(kbcTitle_, sizeof(kbcTitle_), "%s", slug ? slug : "Add-on");
    kbcDesc_[0] = '\0';
    snprintf(kbcPerms_, sizeof(kbcPerms_), "Unknown");
    snprintf(kbcStats_, sizeof(kbcStats_), "Invalid KBC");

    if (!fsReady_ || !slug || !slug[0]) return;
    char path[64]{};
    vm::addonPath(path, slug);
    vm::KbcFile image;
    vm::KbcLayout layout;
    const char* error = image.read(path);
    kbcSizeBytes_ = image.size;
    if (!error) error = vm::validateKbc(image.bytes.get(), image.size, layout);
    if (error) {
        utf8::copy(kbcStats_, sizeof(kbcStats_), error);
        return;
    }
    vm::KbcHeader hdr;
    memcpy(&hdr, image.bytes.get(), sizeof(hdr));
    kbcValid_ = true;
    kbcRawKeys_ = (hdr.flags & vm::KbcFlag::WantsRawKeys) != 0;
    formatPermSummary(hdr.permMask, kbcPerms_, sizeof(kbcPerms_));
    snprintf(kbcStats_, sizeof(kbcStats_), "%ufn · %ugl · %luB",
             static_cast<unsigned>(hdr.funcCount),
             static_cast<unsigned>(hdr.globalCount),
             static_cast<unsigned long>(hdr.codeBytes));

    const auto* pool = reinterpret_cast<const char*>(image.bytes.get() + layout.strings);
    const auto* offsets = image.bytes.get() + sizeof(hdr);
    if (hdr.strCount && *pool) utf8::copy(kbcTitle_, sizeof(kbcTitle_), pool);
    if (hdr.strCount > 1) utf8::copy(kbcDesc_, sizeof(kbcDesc_), pool + vm::kbcWord(offsets + 2));
}

void AddonsModule::inspectSelected() {
    if (count_ == 0 || list_.selected() >= count_) return;
    loadKbcMeta(files_[list_.selected()].slug);
    view_ = View::Inspect;
}

void AddonsModule::deleteSelected(ui::UiHost& host) {
    if (count_ == 0 || list_.selected() >= count_ || !fsReady_) return;
    const auto& item = files_[list_.selected()];
    char path[64]{};
    vm::addonPath(path, item.slug);
    if (LittleFS.remove(path)) {
        bool ok = true;
        for (const char* ext : {"kv", "kv.tmp"}) {
            vm::addonPath(path, item.slug, ext);
            if (LittleFS.exists(path) && !LittleFS.remove(path)) ok = false;
        }
        host.toast(ok ? "Removed" : "App removed - data remains", ok ? ToastTone::Ok : ToastTone::Warn);
    } else {
        host.toast("Delete failed", ToastTone::Err);
    }
    view_ = View::List;
    confirmingSnap_ = false;
    scanLittleFs(host);
}

} // namespace krax
