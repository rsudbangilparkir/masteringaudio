#pragma once
#include "DspUtils.h"
#include <array>

namespace ai_master {

struct MultibandBandParams {
    float thresholdDb = -20.0f;
    float ratio = 2.2f;
    float attackMs = 12.0f;
    float releaseMs = 140.0f;
    float makeupDb = 0.5f;
};

struct MultibandCompressorParams {
    bool enabled = true;
    float lowCrossHz = 135.0f;
    float highCrossHz = 2800.0f;
    MultibandBandParams low{ -20.0f, 2.2f, 18.0f, 160.0f, 0.5f };
    MultibandBandParams mid{ -18.0f, 1.9f, 10.0f, 120.0f, 0.4f };
    MultibandBandParams high{ -21.0f, 2.0f, 4.0f, 80.0f, 0.4f };
};

class MultibandCompressor {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate;
        reset();
        for (int i = 0; i < 3; ++i) smoothMakeup_[i].prepare(sampleRate, 0.02f);
        setParameters(params_);
    }

    void reset() noexcept {
        lp1A_.reset(); lp1B_.reset(); hp1A_.reset(); hp1B_.reset();
        lp2A_.reset(); lp2B_.reset(); hp2A_.reset(); hp2B_.reset();
        for (int i = 0; i < 3; ++i) {
            env_[i].reset();
            lastGrDb_[i] = 0.0f;
        }
    }

    void setParameters(const MultibandCompressorParams& p) noexcept {
        params_ = p;
        constexpr float kBwQ = 0.70710678f;
        const float lowF = std::clamp(p.lowCrossHz, 40.0f, 500.0f);
        const float highF = std::clamp(p.highCrossHz, 800.0f, 10000.0f);

        const auto cLp1 = BiquadCoeffs::calculate(BiquadType::LowPass, sampleRate_, lowF, kBwQ, 0.0f);
        const auto cHp1 = BiquadCoeffs::calculate(BiquadType::HighPass, sampleRate_, lowF, kBwQ, 0.0f);
        const auto cLp2 = BiquadCoeffs::calculate(BiquadType::LowPass, sampleRate_, highF, kBwQ, 0.0f);
        const auto cHp2 = BiquadCoeffs::calculate(BiquadType::HighPass, sampleRate_, highF, kBwQ, 0.0f);

        lp1A_.coeffs = lp1B_.coeffs = cLp1;
        hp1A_.coeffs = hp1B_.coeffs = cHp1;
        lp2A_.coeffs = lp2B_.coeffs = cLp2;
        hp2A_.coeffs = hp2B_.coeffs = cHp2;

        const MultibandBandParams* b[3] = { &p.low, &p.mid, &p.high };
        for (int i = 0; i < 3; ++i) {
            env_[i].prepare(sampleRate_, b[i]->attackMs, b[i]->releaseMs);
            smoothMakeup_[i].setTarget(dbToGain(b[i]->makeupDb));
        }
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !params_.enabled) {
            lastGrDb_ = { 0.0f, 0.0f, 0.0f };
            return;
        }

        const MultibandBandParams* b[3] = { &params_.low, &params_.mid, &params_.high };
        std::array<float, 3> minGr{ 0.0f, 0.0f, 0.0f };

        for (int i = 0; i < numSamples; ++i) {
            const float inL = chL[i];
            const float inR = chR ? chR[i] : inL;

            // 4th-order Linkwitz-Riley Split 1 (Low vs Mid+High)
            float lowL = inL, lowR = inR;
            lp1A_.processSample(lowL, lowR);
            lp1B_.processSample(lowL, lowR);

            float restL = inL, restR = inR;
            hp1A_.processSample(restL, restR);
            hp1B_.processSample(restL, restR);

            // 4th-order Linkwitz-Riley Split 2 (Mid vs High)
            float midL = restL, midR = restR;
            lp2A_.processSample(midL, midR);
            lp2B_.processSample(midL, midR);

            float highL = restL, highR = restR;
            hp2A_.processSample(highL, highR);
            hp2B_.processSample(highL, highR);

            float* bandL[3] = { &lowL, &midL, &highL };
            float* bandR[3] = { &lowR, &midR, &highR };

            for (int k = 0; k < 3; ++k) {
                const float det = env_[k].process(*bandL[k], *bandR[k]);
                const float grDb = computeSoftKneeGainReductionDb(
                    gainToDb(det), b[k]->thresholdDb, b[k]->ratio, 2.5f);
                if (grDb < minGr[k]) minGr[k] = grDb;
                const float gain = dbToGain(grDb) * smoothMakeup_[k].next();
                *bandL[k] *= gain;
                *bandR[k] *= gain;
            }

            chL[i] = lowL + midL + highL;
            if (chR) chR[i] = lowR + midR + highR;
        }

        lastGrDb_ = minGr;
    }

    float getLowGrDb() const noexcept { return lastGrDb_[0]; }
    float getMidGrDb() const noexcept { return lastGrDb_[1]; }
    float getHighGrDb() const noexcept { return lastGrDb_[2]; }

private:
    double sampleRate_ = 48000.0;
    MultibandCompressorParams params_;
    StereoBiquad lp1A_, lp1B_, hp1A_, hp1B_;
    StereoBiquad lp2A_, lp2B_, hp2A_, hp2B_;
    std::array<StereoEnvelope, 3> env_;
    std::array<SmoothParam, 3> smoothMakeup_;
    std::array<float, 3> lastGrDb_{ 0.0f, 0.0f, 0.0f };
};

} // namespace ai_master
