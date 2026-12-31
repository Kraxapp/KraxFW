#pragma once

#include "modules/IModule.hpp"
#include <cstdint>

namespace krax {

// Live inspector for TCA8418 events, raw FIFO bytes, 4x14 coordinates, and modifier states.
class KeyTesterModule final : public IModule {
public:
    void onEnter(AppContext& ctx) override;
    void onTick(AppContext& ctx, uint32_t nowMs) override;
    bool statusContext(const AppContext& ctx, char* out, size_t maxLen, uint16_t& color) const override;
    ModuleResult onInput(AppContext& ctx, const KeyEvent& ev) override;
    void onRender(AppContext& ctx, ui::BandPainter& p) override;

    const char* screenTitle() const override { return "Key Tester"; }
    bool wantsRawKeys() const override { return true; }
    const ui::KeyHint* footerHints(size_t& outCount) const override;

private:
    KeyEvent last_{};
    bool hasEvent_ = false;
    uint16_t tested_[Keyboard::kRows]{};
    uint8_t testedCount_ = 0;
    bool ready_ = false;
    uint32_t errors_ = 0;
    uint32_t dropped_ = 0;
};

} // namespace krax
