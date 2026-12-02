#pragma once
#include "DspUtils.h"
#include <array>

namespace ai_master {

struct EqBandSettings {
    bool enabled = true;
    BiquadType type = BiquadType::Peaking;
    float freqHz = 1000.0f;
    float gainDb = 0.0f;
    float q = 1.0f;
};

struct ParametricEQParams {
    bool enabled = true;
    std::array<EqBandSettings, 7> bands{{
        { true, BiquadType::HighPass,  28.0f,    0.0f, 0.7f },
        { true, BiquadType::Peaking,   85.0f,    0.5f, 1.0f },
        { true, BiquadType::Peaking,   240.0f,  -0.8f, 1.4f },
        { true, BiquadType::Peaking,   850.0f,   0.0f, 1.0f },
        { true, BiquadType::Peaking,   2600.0f,  0.6f, 1.1f },
        { true, BiquadType::Peaking,   6400.0f,  0.5f, 1.2f },
        { true, BiquadType::HighShelf, 12000.0f, 0.8f, 0.7f }
    }};
};

class ParametricEQ {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate;
        for (size_t i = 0; i < 7; ++i) {
            filters_[i].reset();
            smoothGainDb_[i].prepare(sampleRate, 0.02f);
            smoothFreq_[i].prepare(sampleRate, 0.02f);
            smoothQ_[i].prepare(sampleRate, 0.02f);
        }
        applyImmediate(params_);
    }

    void reset() noexcept {
        for (auto& f : filters_) f.reset();
    }

    void setParameters(const ParametricEQParams& p) noexcept {
        params_ = p;
        for (size_t i = 0; i < 7; ++i) {
            const auto& b = p.bands[i];
            const float targetGain = (p.enabled && b.enabled) ? b.gainDb : 0.0f;
            smoothGainDb_[i].setTarget(targetGain);
            smoothFreq_[i].setTarget(std::clamp(b.freqHz, 18.0f, 20000.0f));
            smoothQ_[i].setTarget(std::clamp(b.q, 0.2f, 10.0f));
        }
    }

    void applyImmediate(const ParametricEQParams& p) noexcept {
        params_ = p;
        for (size_t i = 0; i < 7; ++i) {
            const auto& b = p.bands[i];
            const float g = (p.enabled && b.enabled) ? b.gainDb : 0.0f;
            smoothGainDb_[i].reset(g);
            smoothFreq_[i].reset(std::clamp(b.freqHz, 18.0f, 20000.0f));
            smoothQ_[i].reset(std::clamp(b.q, 0.2f, 10.0f));
            updateBandCoeffs(i);
        }
    }

    // Zero-allocation block processing; updates POD coefficients only every 32 samples while smoothing
    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !params_.enabled) return;

        int pos = 0;
        while (pos < numSamples) {
            const int chunk = std::min(32, numSamples - pos);
            for (size_t i = 0; i < 7; ++i) {
                if (!params_.bands[i].enabled) continue;
                bool changed = false;
                for (int k = 0; k < chunk; ++k) {
                    const float prevG = smoothGainDb_[i].current;
                    const float prevF = smoothFreq_[i].current;
                    const float prevQ = smoothQ_[i].current;
                    smoothGainDb_[i].next();
                    smoothFreq_[i].next();
                    smoothQ_[i].next();
                    if (std::abs(smoothGainDb_[i].current - prevG) > 1e-4f ||
                        std::abs(smoothFreq_[i].current - prevF) > 1e-3f ||
                        std::abs(smoothQ_[i].current - prevQ) > 1e-4f) {
                        changed = true;
                    }
                }
                if (changed) updateBandCoeffs(i);
            }

            for (int k = 0; k < chunk; ++k) {
                float L = chL[pos + k];
                float R = chR ? chR[pos + k] : L;
                for (size_t i = 0; i < 7; ++i) {
                    if (params_.bands[i].enabled) {
                        filters_[i].processSample(L, R);
                    }
                }
                chL[pos + k] = L;
                if (chR) chR[pos + k] = R;
            }
            pos += chunk;
        }
    }

private:
    void updateBandCoeffs(size_t idx) noexcept {
        const auto& b = params_.bands[idx];
        if (!params_.enabled || !b.enabled) {
            filters_[idx].coeffs = BiquadCoeffs::makeIdentity();
            return;
        }
        filters_[idx].coeffs = BiquadCoeffs::calculate(
            b.type,
            sampleRate_,
            smoothFreq_[idx].current,
            smoothQ_[idx].current,
            smoothGainDb_[idx].current
        );
    }

    double sampleRate_ = 48000.0;
    ParametricEQParams params_;
    std::array<StereoBiquad, 7> filters_;
    std::array<SmoothParam, 7> smoothGainDb_, smoothFreq_, smoothQ_;
};

} // namespace ai_master
