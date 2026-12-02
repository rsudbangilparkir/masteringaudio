#pragma once
#include "DspUtils.h"
#include <array>

namespace ai_master {

struct DynamicEqBandParams {
    bool enabled = true;
    float freqHz = 240.0f;
    float q = 2.2f;
    float thresholdDb = -22.0f;
    float rangeDb = -3.0f; // Max attenuation (-9 to 0)
    float attackMs = 12.0f;
    float releaseMs = 140.0f;
};

struct DynamicEQParams {
    bool enabled = true;
    DynamicEqBandParams lowMid{ true, 235.0f, 2.2f, -22.0f, -2.5f, 12.0f, 140.0f };
    DynamicEqBandParams highMid{ true, 3800.0f, 2.5f, -20.0f, -2.5f, 6.0f, 100.0f };
};

class DynamicEQ {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate;
        for (int i = 0; i < 2; ++i) {
            sidechain_[i].reset();
            dynamicPeak_[i].reset();
            env_[i].reset();
            smoothRange_[i].prepare(sampleRate, 0.02f);
            lastGrDb_[i] = 0.0f;
        }
        setParameters(params_);
    }

    void reset() noexcept {
        for (int i = 0; i < 2; ++i) {
            sidechain_[i].reset();
            dynamicPeak_[i].reset();
            env_[i].reset();
            lastGrDb_[i] = 0.0f;
        }
    }

    void setParameters(const DynamicEQParams& p) noexcept {
        params_ = p;
        const DynamicEqBandParams* bands[2] = { &p.lowMid, &p.highMid };
        for (int i = 0; i < 2; ++i) {
            sidechain_[i].coeffs = BiquadCoeffs::calculate(
                BiquadType::BandPass, sampleRate_, bands[i]->freqHz, bands[i]->q, 0.0f);
            env_[i].prepare(sampleRate_, bands[i]->attackMs, bands[i]->releaseMs);
            smoothRange_[i].setTarget(std::clamp(bands[i]->rangeDb, -12.0f, 0.0f));
        }
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !params_.enabled) {
            lastGrDb_[0] = lastGrDb_[1] = 0.0f;
            return;
        }

        const DynamicEqBandParams* bands[2] = { &params_.lowMid, &params_.highMid };
        float minGr[2] = { 0.0f, 0.0f };

        for (int i = 0; i < numSamples; ++i) {
            float L = chL[i];
            float R = chR ? chR[i] : L;

            for (int b = 0; b < 2; ++b) {
                const auto& cfg = *bands[b];
                const float rangeVal = smoothRange_[b].next();
                if (!cfg.enabled || rangeVal >= -0.05f) continue;

                float scL = L, scR = R;
                sidechain_[b].processSample(scL, scR);
                const float lvl = env_[b].process(scL, scR);
                const float lvlDb = gainToDb(lvl);

                float cutDb = 0.0f;
                if (lvlDb > cfg.thresholdDb) {
                    const float over = std::min(1.0f, (lvlDb - cfg.thresholdDb) / 12.0f);
                    cutDb = rangeVal * over;
                }
                if (cutDb < minGr[b]) minGr[b] = cutDb;

                // Update dynamic peaking filter every 16 samples or when gain shifts meaningfully
                if ((i & 15) == 0 || std::abs(cutDb - activeCutDb_[b]) > 0.15f) {
                    activeCutDb_[b] = cutDb;
                    dynamicPeak_[b].coeffs = (cutDb < -0.05f)
                        ? BiquadCoeffs::calculate(BiquadType::Peaking, sampleRate_, cfg.freqHz, cfg.q, cutDb)
                        : BiquadCoeffs::makeIdentity();
                }
                dynamicPeak_[b].processSample(L, R);
            }

            chL[i] = L;
            if (chR) chR[i] = R;
        }

        lastGrDb_[0] = minGr[0];
        lastGrDb_[1] = minGr[1];
    }

    float getLowMidGrDb() const noexcept { return lastGrDb_[0]; }
    float getHighMidGrDb() const noexcept { return lastGrDb_[1]; }

private:
    double sampleRate_ = 48000.0;
    DynamicEQParams params_;
    std::array<StereoBiquad, 2> sidechain_, dynamicPeak_;
    std::array<StereoEnvelope, 2> env_;
    std::array<SmoothParam, 2> smoothRange_;
    std::array<float, 2> activeCutDb_{ 0.0f, 0.0f };
    std::array<float, 2> lastGrDb_{ 0.0f, 0.0f };
};

} // namespace ai_master
