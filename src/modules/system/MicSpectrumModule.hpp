#pragma once

#include "core/Spectrum.hpp"
#include "modules/IModule.hpp"
#include <cstdint>

namespace krax {

class MicSpectrumModule final : public IModule {
public:
    void onEnter(AppContext& ctx) override;
    void onTick(AppContext& ctx, uint32_t nowMs) override;
    ModuleResult onInput(AppContext& ctx, const KeyEvent& ev) override;
    void onRender(AppContext& ctx, ui::BandPainter& p) override;
    void onExit(AppContext& ctx) override;

    const char* screenTitle() const override { return "Mic Spectrum"; }
    bool statusContext(const AppContext& ctx, char* out, size_t maxLen, uint16_t& outColor) const override;
    const ui::KeyHint* footerHints(size_t& outCount) const override;

private:
    // 25 frames per second. The last 512 samples feed the spectrum.
    static constexpr size_t kBatchSamples = Spectrum::kSampleRate / 25;
    static constexpr size_t kBandCount = Spectrum::kBands;
    static constexpr size_t kScopeSamples = 64;
    enum class State : uint8_t { Unavailable, Starting, Live, Held, Stalled };
    void start(AppContext& ctx);
    bool processAudioFrame(uint32_t nowMs);
    void renderBars(const ui::Theme& t, ui::BandPainter& p) const;
    void renderScope(const ui::Theme& t, ui::BandPainter& p) const;

    Spectrum spectrum_;
    int16_t samples_[kBatchSamples]{};
    size_t filled_ = 0;
    int8_t scope_[kScopeSamples]{};
    float bands_[kBandCount]{};
    float peaks_[kBandCount]{};
    uint8_t peakHold_[kBandCount]{};
    uint32_t peakDbHoldUntilMs_ = 0;
    float rmsDb_ = -60.0f;
    float peakDb_ = -60.0f;
    uint8_t gainIdx_ = 1;
    State state_ = State::Unavailable;
    bool scopeView_ = false;
    bool showPeaks_ = true;
};

static_assert(sizeof(MicSpectrumModule) <= 4096, "MicSpectrumModule exceeds 4 KB arena");
static_assert(alignof(MicSpectrumModule) <= 8, "MicSpectrumModule alignment exceeds 8 bytes");

} // namespace krax
