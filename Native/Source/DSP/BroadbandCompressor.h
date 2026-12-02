#pragma once
#include "DspUtils.h"

namespace ai_master {

struct BroadbandCompressorParams {
    bool enabled = true;
    float thresholdDb = -19.0f;
    float ratio = 1.8f;
    float attackMs = 12.0f;
    float releaseMs = 140.0f;
    float kneeDb = 3.5f;
    float makeupDb = 0.6f;
};

class BroadbandCompressor {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate;
        env_.reset();
        smoothMakeup_.prepare(sampleRate, 0.02f);
        smoothMakeup_.reset(dbToGain(params_.makeupDb));
        lastGrDb_ = 0.0f;
        setParameters(params_);
    }

    void reset() noexcept {
        env_.reset();
        lastGrDb_ = 0.0f;
    }

    void setParameters(const BroadbandCompressorParams& p) noexcept {
        params_ = p;
        env_.prepare(sampleRate_, p.attackMs, p.releaseMs);
        smoothMakeup_.setTarget(dbToGain(p.makeupDb));
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !params_.enabled) {
            lastGrDb_ = 0.0f;
            return;
        }

        float minGr = 0.0f;
        for (int i = 0; i < numSamples; ++i) {
            const float L = chL[i];
            const float R = chR ? chR[i] : L;
            const float det = env_.process(L, R);
            const float grDb = computeSoftKneeGainReductionDb(
                gainToDb(det), params_.thresholdDb, params_.ratio, params_.kneeDb);
            if (grDb < minGr) minGr = grDb;

            const float g = dbToGain(grDb) * smoothMakeup_.next();
            chL[i] = L * g;
            if (chR) chR[i] = R * g;
        }
        lastGrDb_ = minGr;
    }

    float getGrDb() const noexcept { return lastGrDb_; }

private:
    double sampleRate_ = 48000.0;
    BroadbandCompressorParams params_;
    StereoEnvelope env_;
    SmoothParam smoothMakeup_;
    float lastGrDb_ = 0.0f;
};

} // namespace ai_master
