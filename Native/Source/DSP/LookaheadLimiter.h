#pragma once
#include "DspUtils.h"
#include <array>

#ifdef AI_MASTER_HAS_JUCE
#include <juce_dsp/juce_dsp.h>
#endif

namespace ai_master {

struct LookaheadLimiterParams {
    bool enabled = true;
    float ceilingDb = -1.0f;      // Target true-peak ceiling (-6 .. -0.1 dBTP)
    float driveDb = 0.0f;         // Limiter input push (0 .. 18 dB)
    float lookaheadMs = 3.0f;     // 0 .. 10 ms
    float attackMs = 1.5f;        // Fast envelope smoothing
    float releaseMs = 95.0f;      // Transparent release
    bool oversampling4x = true;
    bool emergencyLimiter = true; // Final hard true-peak safety guard at -0.3 dBFS
};

// Zero-allocation Lookahead True-Peak Limiter with Emergency Safety Brickwall.
// Ring buffer uses fixed capacity sized for up to 192 kHz * 12 ms so processBlock never allocates.
class LookaheadLimiter {
public:
    static constexpr int kMaxRingSamples = 4096;

    void prepare(double sampleRate, int maxBlockSize = 2048) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        (void)maxBlockSize;
        smoothDrive_.prepare(sampleRate_, 0.015f);
        smoothCeiling_.prepare(sampleRate_, 0.015f);
        smoothDrive_.reset(dbToGain(std::clamp(params_.driveDb, 0.0f, 18.0f)));
        smoothCeiling_.reset(dbToGain(std::clamp(params_.ceilingDb, -6.0f, -0.05f)));

#ifdef AI_MASTER_HAS_JUCE
        oversampler_.initProcessing(static_cast<size_t>(std::max(64, maxBlockSize)));
        oversampler_.reset();
#endif
        reset();
        setParameters(params_);
    }

    void reset() noexcept {
        ringL_.fill(0.0f);
        ringR_.fill(0.0f);
        writePos_ = 0;
        gainEnv_ = 1.0f;
        lastGrDb_ = 0.0f;
        emergencyTriggered_ = false;
        histL_.fill(0.0f);
        histR_.fill(0.0f);
#ifdef AI_MASTER_HAS_JUCE
        oversampler_.reset();
#endif
    }

    void setParameters(const LookaheadLimiterParams& p) noexcept {
        params_ = p;
        smoothDrive_.setTarget(dbToGain(std::clamp(p.driveDb, 0.0f, 18.0f)));
        smoothCeiling_.setTarget(dbToGain(std::clamp(p.ceilingDb, -6.0f, -0.05f)));

        const int desiredDelay = static_cast<int>(std::round(
            std::clamp(p.lookaheadMs, 0.0f, 10.0f) * 0.001 * sampleRate_));
        delaySamples_ = std::clamp(desiredDelay, 0, kMaxRingSamples - 16);

        releaseCoeff_ = static_cast<float>(std::exp(
            -1.0 / (sampleRate_ * std::max(15.0, static_cast<double>(p.releaseMs)) * 0.001)));
        attackCoeff_ = static_cast<float>(std::exp(
            -1.0 / (sampleRate_ * std::max(0.2, static_cast<double>(p.attackMs)) * 0.001)));
    }

    int getLatencySamples() const noexcept {
        return params_.enabled ? delaySamples_ : 0;
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0) return;

        float minGrDb = 0.0f;
        bool emergencyHit = false;
        const float emergencyCeil = dbToGain(-0.3f);

        if (!params_.enabled) {
            if (params_.emergencyLimiter) {
                for (int i = 0; i < numSamples; ++i) {
                    applyEmergencySafety(chL[i], chR ? &chR[i] : nullptr, emergencyCeil, emergencyHit);
                }
            }
            lastGrDb_ = 0.0f;
            emergencyTriggered_ = emergencyHit;
            return;
        }

        for (int i = 0; i < numSamples; ++i) {
            const float drv = smoothDrive_.next();
            const float ceil = smoothCeiling_.next();

            const float inL = sanitizeSample(chL[i] * drv);
            const float inR = sanitizeSample((chR ? chR[i] : chL[i]) * drv);

            // Shift 8-sample history for 4x windowed-sinc inter-sample True Peak lookahead detection
            for (int k = 0; k < 7; ++k) {
                histL_[k] = histL_[k + 1];
                histR_[k] = histR_[k + 1];
            }
            histL_[7] = inL;
            histR_[7] = inR;

            const float tpL = params_.oversampling4x
                ? sincTruePeak4x(histL_)
                : std::abs(inL);
            const float tpR = params_.oversampling4x
                ? sincTruePeak4x(histR_)
                : std::abs(inR);
            const float peakDet = std::max(tpL, tpR);

            // Push current driven sample into lookahead delay ring
            ringL_[writePos_] = inL;
            ringR_[writePos_] = inR;

            const int readPos = (writePos_ - delaySamples_ + kMaxRingSamples) % kMaxRingSamples;
            const float delayedL = ringL_[readPos];
            const float delayedR = ringR_[readPos];
            writePos_ = (writePos_ + 1) % kMaxRingSamples;

            // Compute required stereo-linked attenuation
            const float reqGain = (peakDet > ceil && peakDet > 1e-6f)
                ? (ceil / peakDet)
                : 1.0f;

            // Instant/ultra-fast attack down toward reqGain, smooth release back toward 1.0
            if (reqGain < gainEnv_) {
                gainEnv_ = (delaySamples_ > 8)
                    ? (attackCoeff_ * gainEnv_ + (1.0f - attackCoeff_) * reqGain)
                    : reqGain;
            } else {
                gainEnv_ = releaseCoeff_ * gainEnv_ + (1.0f - releaseCoeff_) * 1.0f;
            }

            float outL = delayedL * gainEnv_;
            float outR = delayedR * gainEnv_;

            // Exact brickwall cap after envelope smoothing to prevent any transient overshoot
            const float postPeak = std::max(std::abs(outL), std::abs(outR));
            float totalGain = gainEnv_;
            if (postPeak > ceil && postPeak > 1e-6f) {
                const float trim = ceil / postPeak;
                outL *= trim;
                outR *= trim;
                totalGain *= trim;
            }

            if (params_.emergencyLimiter) {
                applyEmergencySafety(outL, &outR, emergencyCeil, emergencyHit);
            }

            const float grDb = gainToDb(totalGain, -40.0f);
            if (grDb < minGrDb) minGrDb = grDb;

            chL[i] = sanitizeSample(outL);
            if (chR) chR[i] = sanitizeSample(outR);
        }

        lastGrDb_ = minGrDb;
        emergencyTriggered_ = emergencyHit;
    }

    float getGrDb() const noexcept { return lastGrDb_; }
    bool wasEmergencyTriggered() const noexcept { return emergencyTriggered_; }

private:
    static inline void applyEmergencySafety(float& L, float* R, float emergencyCeil, bool& hit) noexcept {
        const float absL = std::abs(L);
        const float absR = R ? std::abs(*R) : 0.0f;
        const float peak = std::max(absL, absR);
        if (peak > emergencyCeil && peak > 1e-6f) {
            const float g = emergencyCeil / peak;
            L *= g;
            if (R) *R *= g;
            hit = true;
        }
    }

    double sampleRate_ = 48000.0;
    LookaheadLimiterParams params_;
    std::array<float, kMaxRingSamples> ringL_{};
    std::array<float, kMaxRingSamples> ringR_{};
    std::array<float, 8> histL_{};
    std::array<float, 8> histR_{};
    int writePos_ = 0;
    int delaySamples_ = 144;
    float gainEnv_ = 1.0f;
    float attackCoeff_ = 0.9f;
    float releaseCoeff_ = 0.999f;
    SmoothParam smoothDrive_, smoothCeiling_;
    float lastGrDb_ = 0.0f;
    bool emergencyTriggered_ = false;

#ifdef AI_MASTER_HAS_JUCE
    juce::dsp::Oversampling<float> oversampler_{ 2, 2, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR };
#endif
};

} // namespace ai_master
