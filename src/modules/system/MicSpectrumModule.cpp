#include "MicSpectrumModule.hpp"
#include "core/AudioLevel.hpp"
#include "hal/Audio.hpp"
#include "ui/Layout.hpp"
#include <cmath>
#include <cstdio>

namespace krax {
namespace {
constexpr int16_t kMaxH = 60;
constexpr float kFloorDb = -54.0f;
constexpr float kGainTable[] = {1.0f, 2.0f, 4.0f, 8.0f};
constexpr const char* kGainLabel[] = {"x1", "x2", "x4", "x8"};
static_assert(Spectrum::kSampleRate == Audio::kSampleRate);

int levelLabel(float db) {
    return static_cast<int>(db - 0.5f);
}

int16_t barHeight(float fraction) {
    return static_cast<int16_t>(fraction * kMaxH + 0.5f);
}
} // namespace

void MicSpectrumModule::start(AppContext& ctx) {
    filled_ = 0;
    state_ = ctx.hal.audio.beginMic(ctx.hal.i2c) ? State::Starting : State::Unavailable;
    ctx.requestDirty(Dirty::All);
}

void MicSpectrumModule::onEnter(AppContext& ctx) { start(ctx); }

void MicSpectrumModule::onExit(AppContext& ctx) {
    if (ctx.hal.audio.micReady()) ctx.hal.audio.end();
}

bool MicSpectrumModule::processAudioFrame(uint32_t nowMs) {
    // The meter reports actual digital level, independent of display gain.
    const auto reading = audio_level::measure(samples_, kBatchSamples);
    const int oldRms = levelLabel(rmsDb_), oldPeak = levelLabel(peakDb_);
    const bool first = state_ == State::Starting;
    const float alpha = first ? 1.0f : reading.db > rmsDb_ ? 0.55f : 0.22f;
    rmsDb_ += (reading.db - rmsDb_) * alpha;
    if (first || rmsDb_ >= peakDb_ || static_cast<int32_t>(nowMs - peakDbHoldUntilMs_) >= 0) {
        peakDb_ = rmsDb_;
        peakDbHoldUntilMs_ = nowMs + 1200u;
    }
    bool changed = first || oldRms != levelLabel(rmsDb_) || (scopeView_ && oldPeak != levelLabel(peakDb_));
    const float gain = kGainTable[gainIdx_];
    // Plot 64 consecutive samples (4 ms) so higher frequencies aren't
    // folded into the lower half of the scope by decimation.
    for (size_t i = 0; i < kScopeSamples; ++i) {
        const float delta = samples_[kBatchSamples - kScopeSamples + i] - reading.mean;
        const float dy = delta * (gain * 34.0f / 32768.0f);
        const auto next = static_cast<int8_t>(dy < -34 ? -34 : dy > 34 ? 34 : dy);
        if (scopeView_ && next != scope_[i]) changed = true;
        scope_[i] = next;
    }

    float power[kBandCount];
    spectrum_.analyze(samples_ + kBatchSamples - Spectrum::kWindow, reading.mean, power);
    for (size_t b = 0; b < kBandCount; ++b) {
        const float scaled = power[b] * gain * gain;
        const float db = scaled >= 1.0f ? 0.0f : scaled <= 1e-6f ? kFloorDb : 10.0f * log10f(scaled);
        const float target = db <= kFloorDb ? 0.0f : (db - kFloorDb) / -kFloorDb;
        const auto oldBar = barHeight(bands_[b]), oldPeakBar = barHeight(peaks_[b]);
        bands_[b] += (target - bands_[b]) * (first ? 1.0f : target > bands_[b] ? 0.62f : 0.24f);
        if (first || bands_[b] >= peaks_[b]) {
            peaks_[b] = bands_[b];
            peakHold_[b] = 8;
        } else if (peakHold_[b]) {
            --peakHold_[b];
        } else {
            peaks_[b] = peaks_[b] > 0.025f ? peaks_[b] - 0.025f : 0.0f;
        }
        if (!scopeView_ && (oldBar != barHeight(bands_[b]) ||
            (showPeaks_ && oldPeakBar != barHeight(peaks_[b])))) changed = true;
    }
    return changed;
}

void MicSpectrumModule::onTick(AppContext& ctx, uint32_t nowMs) {
    if (state_ != State::Live && state_ != State::Starting) return;
    auto& audio = ctx.hal.audio;
    filled_ += audio.readMic(samples_ + filled_, kBatchSamples - filled_);
    if (!audio.micReady()) {
        state_ = State::Stalled;
        ctx.requestDirty(Dirty::All);
        return;
    }
    if (filled_ < kBatchSamples) return;
    filled_ = 0;
    if (processAudioFrame(nowMs)) ctx.requestDirty(Dirty::Content);
    if (state_ == State::Starting) {
        state_ = State::Live;
        ctx.requestDirty(Dirty::StatusBar | Dirty::Footer);
    }
}

ModuleResult MicSpectrumModule::onInput(AppContext& ctx, const KeyEvent& ev) {
    if (ev.isBack()) return ModuleResult::Exit;
    const bool pressed = ev.type == KeyEventType::Press;
    if (pressed && ev.code == KeyCode::Enter) {
        if (state_ == State::Live) {
            // Freeze the display and release the microphone, including DMA.
            ctx.hal.audio.end();
            state_ = State::Held;
            ctx.requestDirty(Dirty::StatusBar | Dirty::Footer);
        } else if (state_ != State::Starting) start(ctx);
    } else if (state_ == State::Live || state_ == State::Held) {
        if (pressed && ev.code == KeyCode::Tab) {
            scopeView_ = !scopeView_;
            ctx.requestDirty(Dirty::Content);
        } else if (pressed && ev.code == KeyCode::Char && (ev.ch == 'm' || ev.ch == 'M') && !scopeView_) {
            showPeaks_ = !showPeaks_;
            ctx.requestDirty(Dirty::Content);
        } else if (state_ == State::Live) {
            const auto prior = gainIdx_;
            if ((ev.isUp() || ev.isRight()) && gainIdx_ < 3) ++gainIdx_;
            if ((ev.isDown() || ev.isLeft()) && gainIdx_) --gainIdx_;
            if (prior != gainIdx_) ctx.requestDirty(Dirty::Content);
        }
    }
    return ModuleResult::Stay;
}

void MicSpectrumModule::renderBars(const ui::Theme& t, ui::BandPainter& p) const {
    const int16_t y0 = ui::Layout::kContentY;
    ui::drawCard(p, t, {6, 20, 228, 16});

    // Top metadata strip
    ui::drawBadge(p, t, 80, y0 + 12, "M Peaks", showPeaks_ ? t.onAccent : t.textSecondary,
                  showPeaks_ ? t.accent : t.surfaceHi);
    ui::drawBadge(p, t, 128, static_cast<int16_t>(y0 + 12), kGainLabel[gainIdx_ & 3u],
                  t.accentBright, t.accentSoft);

    char dbBuf[16];
    snprintf(dbBuf, sizeof(dbBuf), "%d dBFS", levelLabel(rmsDb_));
    const uint16_t dbCol = levelLabel(rmsDb_) > -8 ? t.danger : (levelLabel(rmsDb_) > -18 ? t.warn : t.accentBright);
    p.drawTextMidRight(dbBuf, 232, static_cast<int16_t>(y0 + 12), dbCol, ui::FontRole::Mono);

    // 16 sleek rounded spectrum bars
    ui::drawCard(p, t, {6, 39, 228, 79});
    constexpr int16_t kBarW = 11;
    constexpr int16_t kGap = 3;
    constexpr int16_t kStartX = 10;
    const int16_t baseY = static_cast<int16_t>(y0 + 86);

    // Subtle floor baseline
    p.drawHLine(kStartX - 2, static_cast<int16_t>(baseY + 1),
                static_cast<int16_t>(kBandCount * (kBarW + kGap) - kGap + 4), t.divider);

    for (uint8_t i = 0; i < kBandCount; ++i) {
        const int16_t x = static_cast<int16_t>(kStartX + i * (kBarW + kGap));
        int16_t h = barHeight(bands_[i]);
        if (h < 2) h = 2;
        if (h > kMaxH) h = kMaxH;

        uint16_t col = t.accentBright;
        if (h >= 55) {
            col = t.danger;
        } else if (h >= 47) {
            col = t.warn;
        } else if (h >= 30) {
            col = t.ok;
        }

        const int16_t barY = static_cast<int16_t>(baseY - h + 1);
        if (h >= 5) {
            p.fillRoundRect(x, barY, kBarW, h, 2, col);
        } else {
            p.fillRect(x, barY, kBarW, h, col);
        }

        if (showPeaks_) {
            int16_t ph = barHeight(peaks_[i]);
            if (ph > kMaxH) ph = kMaxH;
            if (ph >= 4) {
                const int16_t py = static_cast<int16_t>(baseY - ph);
                p.fillRect(x, py, kBarW, 2, t.textPrimary);
            }
        }
    }

    // Compact frequency axis labels
    const int16_t axisY = static_cast<int16_t>(y0 + 95);
    p.drawTextMidLeft("120", kStartX, axisY, t.textDim, ui::FontRole::Micro);
    p.drawTextMidCentered("600", static_cast<int16_t>(kStartX + 6 * (kBarW + kGap)), axisY,
                          t.textDim, ui::FontRole::Micro);
    p.drawTextMidCentered("2k", static_cast<int16_t>(kStartX + 11 * (kBarW + kGap)), axisY,
                          t.textDim, ui::FontRole::Micro);
    p.drawTextMidRight("6.5k", 232, axisY, t.textDim, ui::FontRole::Micro);
}

void MicSpectrumModule::renderScope(const ui::Theme& t, ui::BandPainter& p) const {
    const int16_t y0 = ui::Layout::kContentY;
    ui::drawCard(p, t, {6, 20, 228, 16});

    // Top metadata strip
    p.drawTextMidLeft("Scope", 10, static_cast<int16_t>(y0 + 12), t.textSecondary, ui::FontRole::Micro);
    ui::drawBadge(p, t, 88, static_cast<int16_t>(y0 + 12), kGainLabel[gainIdx_ & 3u],
                  t.accentBright, t.accentSoft);

    char stats[28];
    snprintf(stats, sizeof(stats), "RMS %d  PK %d", levelLabel(rmsDb_), levelLabel(peakDb_));
    p.drawTextMidRight(stats, 232, static_cast<int16_t>(y0 + 12), t.accentBright, ui::FontRole::Mono);

    // Tonal waveform canvas card
    const ui::Rect card{6, static_cast<int16_t>(y0 + 23), 228, 79};
    ui::drawCard(p, t, card);

    const int16_t midY = card.midY();
    // Subtle reference gridlines
    p.drawHLine(static_cast<int16_t>(card.x + 4), midY, static_cast<int16_t>(card.w - 8), t.divider);
    p.drawHLine(static_cast<int16_t>(card.x + 4), static_cast<int16_t>(midY - 20),
                static_cast<int16_t>(card.w - 8), t.surfaceAlt);
    p.drawHLine(static_cast<int16_t>(card.x + 4), static_cast<int16_t>(midY + 20),
                static_cast<int16_t>(card.w - 8), t.surfaceAlt);

    const int16_t plotX = static_cast<int16_t>(card.x + 6);
    const int16_t plotW = static_cast<int16_t>(card.w - 12);
    if (!p.intersects(card.y, card.h)) return;
    int16_t prevX = plotX;
    int16_t prevY = midY - scope_[0];
    for (uint8_t i = 1; i < kScopeSamples; ++i) {
        const int16_t x = static_cast<int16_t>(plotX + (i * plotW) / (kScopeSamples - 1));
        const int16_t y = midY - scope_[i];
        p.drawLine(prevX, prevY, x, y, t.accentBright);
        prevX = x;
        prevY = y;
    }
}

void MicSpectrumModule::onRender(AppContext& ctx, ui::BandPainter& p) {
    const auto& t = ctx.getTheme(ctx.config);
    if (state_ == State::Unavailable || state_ == State::Stalled) {
        ui::drawEmptyState(p, t, state_ == State::Stalled ? "Input stopped" : "Mic unavailable",
                           "Press Enter to retry");
    } else if (state_ == State::Starting) {
        ui::drawEmptyState(p, t, "Starting mic", "Waiting for audio");
    } else if (scopeView_) {
        renderScope(t, p);
    } else {
        renderBars(t, p);
    }
}

bool MicSpectrumModule::statusContext(const AppContext& ctx, char* out, size_t maxLen,
                                      uint16_t& outColor) const {
    if (!out || !maxLen) return false;
    const auto& t = ctx.getTheme(ctx.config);
    const char* status = "OFF";
    outColor = t.warn;
    if (state_ == State::Live) { status = "LIVE"; outColor = t.ok; }
    else if (state_ == State::Starting) { status = "WAIT"; outColor = t.textSecondary; }
    else if (state_ == State::Held) status = "HOLD";
    snprintf(out, maxLen, "%s", status);
    return true;
}

const ui::KeyHint* MicSpectrumModule::footerHints(size_t& outCount) const {
    static constexpr ui::KeyHint live[] = {{"Tab", "View"}, {"↑↓", "Gain"}, {"Ent", "Hold"}};
    static constexpr ui::KeyHint held[] = {{"Tab", "View"}, {"Ent", "Resume"}, {"Esc", "Back"}};
    static constexpr ui::KeyHint retry[] = {{"Ent", "Retry"}, {"Esc", "Back"}};
    static constexpr ui::KeyHint back[] = {{"Esc", "Back"}};
    if (state_ == State::Starting) { outCount = 1; return back; }
    if (state_ == State::Live) { outCount = 3; return live; }
    if (state_ == State::Held) { outCount = 3; return held; }
    outCount = 2;
    return retry;
}

} // namespace krax
