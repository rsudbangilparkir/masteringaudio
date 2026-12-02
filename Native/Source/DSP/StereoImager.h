#pragma once
#include "DspUtils.h"

namespace ai_master {

struct StereoImagerParams {
    bool enabled = true;
    float stereoWidth = 1.05f;   // 0.0 (mono) .. 2.0 (wide)
    float midGainDb = 0.0f;
    float sideGainDb = 0.0f;
    bool monoMakerEnabled = true;
    float monoMakerHz = 95.0f;   // Frequencies below this are summed cleanly to mono
};

class StereoImager {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate;
        reset();
        smoothWidth_.prepare(sampleRate, 0.02f);
        smoothMid_.prepare(sampleRate, 0.02f);
        smoothSide_.prepare(sampleRate, 0.02f);
        smoothWidth_.reset(std::clamp(params_.stereoWidth, 0.0f, 2.0f));
        smoothMid_.reset(dbToGain(params_.midGainDb));
        smoothSide_.reset(dbToGain(params_.sideGainDb));
        setParameters(params_);
    }

    void reset() noexcept {
        lpA_.reset(); lpB_.reset();
        hpA_.reset(); hpB_.reset();
        correlation_ = 1.0f;
    }

    void setParameters(const StereoImagerParams& p) noexcept {
        params_ = p;
        constexpr float kBwQ = 0.70710678f;
        const float cross = std::clamp(p.monoMakerHz, 20.0f, 350.0f);
        const auto cLp = BiquadCoeffs::calculate(BiquadType::LowPass, sampleRate_, cross, kBwQ, 0.0f);
        const auto cHp = BiquadCoeffs::calculate(BiquadType::HighPass, sampleRate_, cross, kBwQ, 0.0f);
        lpA_.coeffs = lpB_.coeffs = cLp;
        hpA_.coeffs = hpB_.coeffs = cHp;

        smoothWidth_.setTarget(std::clamp(p.stereoWidth, 0.0f, 2.0f));
        smoothMid_.setTarget(dbToGain(p.midGainDb));
        smoothSide_.setTarget(dbToGain(p.sideGainDb));
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !chR) {
            correlation_ = 1.0f;
            return;
        }
        if (!params_.enabled) return;

        double sumLR = 0.0, sumL2 = 0.0, sumR2 = 0.0;
        for (int i = 0; i < numSamples; ++i) {
            const float inL = chL[i];
            const float inR = chR[i];
            const float width = smoothWidth_.next();
            const float midGain = smoothMid_.next();
            const float sideGain = smoothSide_.next();

            float outL = 0.0f, outR = 0.0f;

            if (params_.monoMakerEnabled && params_.monoMakerHz > 22.0f) {
                // Split low band & upper band via LR4
                float lowL = inL, lowR = inR;
                lpA_.processSample(lowL, lowR);
                lpB_.processSample(lowL, lowR);

                float highL = inL, highR = inR;
                hpA_.processSample(highL, highR);
                hpB_.processSample(highL, highR);

                const float lowMid = 0.5f * (lowL + lowR) * midGain;
                const float hiMid = 0.5f * (highL + highR) * midGain;
                const float hiSide = 0.5f * (highL - highR) * width * sideGain;

                outL = lowMid + (hiMid + hiSide);
                outR = lowMid + (hiMid - hiSide);
            } else {
                const float mid = 0.5f * (inL + inR) * midGain;
                const float side = 0.5f * (inL - inR) * width * sideGain;
                outL = mid + side;
                outR = mid - side;
            }

            chL[i] = sanitizeSample(outL);
            chR[i] = sanitizeSample(outR);

            sumLR += static_cast<double>(outL) * static_cast<double>(outR);
            sumL2 += static_cast<double>(outL) * static_cast<double>(outL);
            sumR2 += static_cast<double>(outR) * static_cast<double>(outR);
        }

        const double denom = std::sqrt(sumL2 * sumR2);
        correlation_ = (denom > 1e-12)
            ? static_cast<float>(std::clamp(sumLR / denom, -1.0, 1.0))
            : 1.0f;
    }

    float getLastCorrelation() const noexcept { return correlation_; }

private:
    double sampleRate_ = 48000.0;
    StereoImagerParams params_;
    StereoBiquad lpA_, lpB_, hpA_, hpB_;
    SmoothParam smoothWidth_, smoothMid_, smoothSide_;
    float correlation_ = 1.0f;
};

} // namespace ai_master
