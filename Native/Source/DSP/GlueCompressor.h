#pragma once
#include "DspUtils.h"

namespace ai_master {

struct GlueCompressorParams {
    bool enabled = true;
    float thresholdDb = -16.0f;
    float ratio = 2.0f;
    float attackMs = 30.0f;
    float releaseMs = 200.0f;
    float makeupDb = 0.5f;
    float mix = 0.85f; // 0..1 parallel wet/dry
};

class GlueCompressor {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate;
        env_.reset();
        smoothMakeup_.prepare(sampleRate, 0.02f);
        smoothMix_.prepare(sampleRate, 0.02f);
        smoothMakeup_.reset(dbToGain(params_.makeupDb));
        smoothMix_.reset(std::clamp(params_.mix, 0.0f, 1.0f));
        lastGrDb_ = 0.0f;
        setParameters(params_);
    }

    void reset() noexcept {
        env_.reset();
        lastGrDb_ = 0.0f;
    }

    void setParameters(const GlueCompressorParams& p) noexcept {
        params_ = p;
        env_.prepare(sampleRate_, p.attackMs, p.releaseMs);
        smoothMakeup_.setTarget(dbToGain(p.makeupDb));
        smoothMix_.setTarget(std::clamp(p.mix, 0.0f, 1.0f));
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !params_.enabled) {
            lastGrDb_ = 0.0f;
            return;
        }

        float minGr = 0.0f;
        for (int i = 0; i < numSamples; ++i) {
            const float dryL = chL[i];
            const float dryR = chR ? chR[i] : dryL;

            const float det = env_.process(dryL, dryR);
            const float grDb = computeSoftKneeGainReductionDb(
                gainToDb(det), params_.thresholdDb, params_.ratio, 4.0f);
            if (grDb < minGr) minGr = grDb;

            const float compGain = dbToGain(grDb) * smoothMakeup_.next();
            const float wetL = dryL * compGain;
            const float wetR = dryR * compGain;
            const float mix = smoothMix_.next();

            chL[i] = dryL * (1.0f - mix) + wetL * mix;
            if (chR) chR[i] = dryR * (1.0f - mix) + wetR * mix;
        }
        lastGrDb_ = minGr;
    }

    float getGrDb() const noexcept { return lastGrDb_; }

private:
    double sampleRate_ = 48000.0;
    GlueCompressorParams params_;
    StereoEnvelope env_;
    SmoothParam smoothMakeup_;
    SmoothParam smoothMix_;
    float lastGrDb_ = 0.0f;
};

} // namespace ai_master
