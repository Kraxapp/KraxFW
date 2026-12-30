#pragma once

#include "core/MemoryStats.hpp"
#include "modules/IModule.hpp"
#include <cstdint>

namespace krax {

// Live core and memory stats, hardware probes, and current boot diagnostics.
class SystemInfoModule final : public IModule {
public:
    void onEnter(AppContext& ctx) override;
    void onTick(AppContext& ctx, uint32_t nowMs) override;
    ModuleResult onInput(AppContext& ctx, const KeyEvent& ev) override;
    void onRender(AppContext& ctx, ui::BandPainter& p) override;

    const char* screenTitle() const override { return "System info"; }
    const ui::KeyHint* footerHints(size_t& outCount) const override;

private:
    static constexpr uint8_t kTabCount = 4;

    MemorySnapshot snap_{};
    uint8_t tab_ = 0; // 0 = Core, 1 = Memory, 2 = Hardware, 3 = Boot
    uint32_t lastRefreshMs_ = 0;
};

} // namespace krax
