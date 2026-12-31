#pragma once

#include "core/NavModel.hpp"
#include "modules/IModule.hpp"
#include <cstdint>

namespace krax {

// Internal G8/G9 or Grove G2/G1, four visible rows.
class I2cScannerModule final : public IModule {
public:
    void onEnter(AppContext& ctx) override;
    void onTick(AppContext& ctx, uint32_t nowMs) override;
    void onExit(AppContext&) override { grove_.end(); }
    int8_t scanRailPhase(uint32_t) const override { return running() ? scan_.progress() : -1; }
    ModuleResult onInput(AppContext& ctx, const KeyEvent& ev) override;
    void onRender(AppContext& ctx, ui::BandPainter& p) override;

    const char* screenTitle() const override { return "I2C"; }
    bool statusContext(const AppContext& ctx, char* out, size_t maxLen, uint16_t& outColor) const override;
    const ui::KeyHint* footerHints(size_t& outCount) const override;

private:
    bool running() const { return error_ == Error::None && !scan_.done(); }
    void startScan(AppContext& ctx);

    I2cBus grove_;
    I2cBus::Scan scan_{};
    Error error_ = Error::None;
    uint8_t restoreAddress_ = 0;
    bool useGrove_ = false;
    ListWindow list_{};
};

} // namespace krax
