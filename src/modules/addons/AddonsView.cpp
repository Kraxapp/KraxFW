#include "AddonsModule.hpp"
#include "ui/Layout.hpp"
#include <cstdio>

namespace krax {

namespace {
constexpr ui::KeyHint kEmptyHints[] = {
    {"R",   "Refresh"},
    {"Esc", "Back"},
};

constexpr ui::KeyHint kListKbcHints[] = {
    {"Ent", "Run"},
    {"Tab", "Info"},
    {"F",   "Find"},
};

constexpr ui::KeyHint kInspectKbcHints[] = {
    {"Ent", "Run"},
    {"X",   "Del"},
    {"Esc", "Back"},
};

constexpr ui::KeyHint kConfirmDelHints[] = {
    {"Ent", "Delete"},
    {"Esc", "Cancel"},
};

constexpr ui::KeyHint kRunDefaultHints[] = {
    {"G0",  "Stop"},
    {"Esc", "Hold Exit"},
};
} // namespace

ui::ListItem AddonsModule::provideItem(const void* ctx, uint16_t index) {
    const auto* rctx = static_cast<const RenderCtx*>(ctx);
    ui::ListItem item{};
    if (!rctx || !rctx->self || index >= rctx->self->count_) return item;
    const auto& f = rctx->self->files_[index];
    item.title = f.slug;
    item.badge = "VM";
    item.icon = ui::ModuleIcon::Script;
    item.showNumber = true;
    item.showChevron = true;
    if (rctx->theme) {
        item.badgeColor = rctx->theme->accentBright;
    }
    return item;
}

void AddonsModule::drawSearch(ui::BandPainter& p, const ui::Theme& t) const {
    const auto& input = search_.input;
    ui::drawInputField(p, t, {6, 20, 228, 28}, input.c_str(), input.cursor(), "Part of file name");
    if (input.empty() || search_.pending || search_.failed || !search_.matches) {
        const char* message = input.empty() ? "Search all pages" :
                              search_.pending ? "Searching..." :
                              search_.failed ? "Storage unavailable" : "No matches";
        const char* hint = input.empty() ? "Letters, numbers, - and _" :
                           search_.pending ? "" : search_.failed ? "Esc, then R to retry" : "Tab to clear search";
        ui::drawEmptyState(p, t, message, hint, false, Category::System, {6, 51, 228, 67});
        return;
    }
    for (size_t i = 0; i < search_.matches && i < Search::kPreviewRows; ++i) {
        const int16_t y = 52 + static_cast<int16_t>(i) * 23;
        if (!p.intersects(y, 21)) continue;
        ui::drawCard(p, t, {6, y, 228, 21});
        p.drawTextEllipsized(search_.preview[i].slug, 14, y + 10, 212, t.textPrimary, ui::FontRole::Body);
    }
}

void AddonsModule::onDraw(const ui::UiHost& host, ui::BandPainter& p) {
    if (view_ == View::Running && vm_) {
        vm_->renderDisplayList(host, p);
        return;
    }

    const auto& t = host.theme();
    const auto& panel = host.profile().panelRect();

    if (view_ == View::Find) {
        drawSearch(p, t);
        return;
    }

    if (confirmingSnap_ && list_.selected() < count_) {
        ui::drawCard(p, t, panel, true);
        p.drawTextMidLeft("Delete add-on?", panel.x + 12, panel.y + 17, t.danger, ui::FontRole::Heading);
        p.drawTextEllipsized(files_[list_.selected()].slug, panel.x + 12, panel.y + 40, panel.w - 24,
                             t.textPrimary, ui::FontRole::Title);
        p.drawTextMidLeft("Saved data will also be deleted.", panel.x + 12, panel.y + 61, t.textSecondary);
        p.drawTextMidLeft("Press Enter to confirm", panel.x + 12, panel.y + 81, t.textPrimary);
        return;
    }

    if (view_ == View::Inspect && list_.selected() < count_) {
        const auto& item = files_[list_.selected()];

        const ui::Rect hdrRect{panel.x, panel.y, panel.w, 30};
        if (p.intersects(hdrRect.y, hdrRect.h)) {
            ui::drawCard(p, t, hdrRect);
            const char* badge = kbcValid_ ? "VM" : "ERR";
            const uint16_t bFg = kbcValid_ ? t.onAccent : t.bg;
            const uint16_t bBg = kbcValid_ ? t.accent : t.danger;
            ui::drawBadge(p, t, static_cast<int16_t>(hdrRect.right() - 8),
                          static_cast<int16_t>(hdrRect.y + 10), badge, bFg, bBg);

            p.drawTextEllipsized(kbcTitle_, static_cast<int16_t>(hdrRect.x + 9),
                                 static_cast<int16_t>(hdrRect.y + 10),
                                 static_cast<int16_t>(hdrRect.w - 64), t.textPrimary, ui::FontRole::Title);

            char sub[64]{};
            snprintf(sub, sizeof(sub), "%s · %lu B", item.slug, static_cast<unsigned long>(kbcSizeBytes_));
            p.drawTextEllipsized(sub, static_cast<int16_t>(hdrRect.x + 9),
                                 static_cast<int16_t>(hdrRect.y + 23),
                                 static_cast<int16_t>(hdrRect.w - 18), t.textSecondary, ui::FontRole::Micro);
        }

        const ui::Rect bodyRect{panel.x, static_cast<int16_t>(panel.y + 34), panel.w,
                                static_cast<int16_t>(panel.h - 34)};
        ui::drawCard(p, t, bodyRect);

        ui::drawKeyValueRow(p, t, static_cast<int16_t>(bodyRect.x + 9),
                            static_cast<int16_t>(bodyRect.y + 14),
                            static_cast<int16_t>(bodyRect.w - 18),
                            "Perms", kbcPerms_, kbcValid_ ? t.accentBright : t.danger);
        ui::drawKeyValueRow(p, t, static_cast<int16_t>(bodyRect.x + 9),
                            static_cast<int16_t>(bodyRect.y + 31),
                            static_cast<int16_t>(bodyRect.w - 18),
                            "Stats", kbcStats_, t.textPrimary);
        if (kbcDesc_[0]) {
            p.drawTextEllipsized(kbcDesc_, static_cast<int16_t>(bodyRect.x + 9),
                                 static_cast<int16_t>(bodyRect.y + 49),
                                 static_cast<int16_t>(bodyRect.w - 18),
                                 t.textSecondary, ui::FontRole::Micro);
        } else {
            ui::drawKeyValueRow(p, t, static_cast<int16_t>(bodyRect.x + 9),
                                static_cast<int16_t>(bodyRect.y + 49),
                                static_cast<int16_t>(bodyRect.w - 18),
                                "Input", kbcRawKeys_ ? "RawKeys" : "Standard", t.textSecondary);
        }
        return;
    }

    RenderCtx rctx{this, &t};
    list_.draw(p, t, host.profile(), &AddonsModule::provideItem, &rctx,
               !fsReady_ ? "Storage unavailable" : filter_[0] ? "No matches" : "No add-ons yet",
               !fsReady_ ? "Press R to retry" : filter_[0] ? "F to edit · Esc to clear" : "Install via USB-C");
}

const char* AddonsModule::title() const {
    if (view_ == View::Running && vm_) return vm_->title();
    if (view_ == View::Inspect && list_.selected() < count_) return files_[list_.selected()].slug;
    if (view_ == View::Find) return "Find add-on";
    return filter_[0] ? filterTitle_ : "Add-ons";
}

bool AddonsModule::wantsRawKeys() const {
    return view_ == View::Find || (view_ == View::Running && vm_ && vm_->wantsRawKeys());
}

bool AddonsModule::statusChip(const ui::UiHost& host, char* out, size_t maxLen, uint16_t& outColor) const {
    if (!out || maxLen == 0) return false;
    const auto& t = host.theme();
    if (view_ == View::Find) {
        if (search_.pending || search_.input.empty() || search_.failed) return false;
        outColor = search_.matches ? t.accentBright : t.warn;
        snprintf(out, maxLen, "%u found", static_cast<unsigned>(search_.matches));
        return true;
    }
    if (view_ == View::Running && vm_) {
        if (vm_->hasError()) {
            outColor = t.danger;
            snprintf(out, maxLen, "ERR");
        } else if (vm_->debug.paused) {
            outColor = t.warn;
            snprintf(out, maxLen, "PC %u", vm_->debug.pc);
        } else if (reloadPending_) {
            outColor = t.warn;
            snprintf(out, maxLen, "NEW");
        } else {
            const uint8_t pct = vm_->loadPct();
            outColor = pct >= 85 ? t.danger : (pct >= 60 ? t.warn : t.ok);
            snprintf(out, maxLen, "VM %u%%", static_cast<unsigned>(pct));
        }
        return true;
    }
    if (view_ == View::Inspect && list_.selected() < count_) {
        outColor = t.accentBright;
        snprintf(out, maxLen, "VM");
        return true;
    }
    if (count_ > 0) {
        outColor = t.accentBright;
        if (total_ > kMaxFiles) {
            snprintf(out, maxLen, "%u/%u", static_cast<unsigned>(pageStart_ / kMaxFiles + 1),
                     static_cast<unsigned>((total_ - 1) / kMaxFiles + 1));
        } else snprintf(out, maxLen, "%u", static_cast<unsigned>(count_));
        return true;
    }
    return false;
}

const ui::KeyHint* AddonsModule::footerHints(size_t& outCount) const {
    if (view_ == View::Running) {
        if (reloadPending_) {
            static constexpr ui::KeyHint update[] = {{"Fn+Ent", "Run update"}, {"G0", "Stop"}};
            outCount = 2;
            return update;
        }
        if (vm_ && vm_->hasError()) {
            static constexpr ui::KeyHint hints[] = {{"Ent", "Retry"}, {"Esc", "Add-ons"}};
            outCount = 2;
            return hints;
        }
        if (vm_ && vm_->debug.paused) {
            static constexpr ui::KeyHint hints[] = {{"USB", "Paused"}, {"G0", "Stop"}};
            outCount = 2;
            return hints;
        }
        if (vm_ && vm_->hasCustomFooter()) {
            return vm_->customFooterHints(outCount);
        }
        outCount = sizeof(kRunDefaultHints) / sizeof(kRunDefaultHints[0]);
        return kRunDefaultHints;
    }
    if (confirmingSnap_) {
        outCount = sizeof(kConfirmDelHints) / sizeof(kConfirmDelHints[0]);
        return kConfirmDelHints;
    }
    if (view_ == View::Inspect) {
        outCount = sizeof(kInspectKbcHints) / sizeof(kInspectKbcHints[0]);
        return kInspectKbcHints;
    }
    if (view_ == View::Find) {
        static constexpr ui::KeyHint hints[] = {{"Tab", "Clear"}, {"Ent", "Filter"}, {"Esc", "Cancel"}};
        outCount = 3;
        return hints;
    }
    if (filter_[0] && total_ <= kMaxFiles && fsReady_) {
        static constexpr ui::KeyHint hints[] = {{"F", "Edit"}, {"Ent", "Run"}, {"Esc", "Clear"}};
        static constexpr ui::KeyHint empty[] = {{"F", "Edit"}, {"Esc", "Clear"}};
        outCount = count_ ? 3 : 2;
        return count_ ? hints : empty;
    }
    if (count_ == 0) {
        outCount = sizeof(kEmptyHints) / sizeof(kEmptyHints[0]);
        return kEmptyHints;
    }
    if (total_ > kMaxFiles) {
        static constexpr ui::KeyHint hints[] = {{"←→", "Page"}, {"F", "Find"}, {"Tab", "Info"}};
        outCount = 3;
        return hints;
    }
    outCount = sizeof(kListKbcHints) / sizeof(kListKbcHints[0]);
    return kListKbcHints;
}

} // namespace krax
