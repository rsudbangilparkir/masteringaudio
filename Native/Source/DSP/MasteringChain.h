#pragma once
#include "ParametricEQ.h"
#include "DynamicEQ.h"
#include "MultibandCompressor.h"
#include "BroadbandCompressor.h"
#include "GlueCompressor.h"
#include "HarmonicExciter.h"
#include "StereoImager.h"
#include "SoftClipper.h"
#include "LookaheadLimiter.h"

namespace ai_master {

struct MasteringChainSettings {
    bool globalBypass = false;
    float inputGainDb = 0.0f;
    float outputGainDb = 0.0f;

    ParametricEQParams eq;
    DynamicEQParams dynamicEq;
    MultibandCompressorParams multiband;
    BroadbandCompressorParams broadband;
    GlueCompressorParams glue;
    HarmonicExciterParams exciter;
    StereoImagerParams imager;
    SoftClipperParams clipper;
    LookaheadLimiterParams limiter;
};

struct ChainMeterSnapshot {
    float dynEqLowGrDb = 0.0f;
    float dynEqHighGrDb = 0.0f;
    float mbLowGrDb = 0.0f;
    float mbMidGrDb = 0.0f;
    float mbHighGrDb = 0.0f;
    float broadbandGrDb = 0.0f;
    float glueGrDb = 0.0f;
    float limiterGrDb = 0.0f;
    float stereoCorrelation = 1.0f;
    bool emergencyLimiterTriggered = false;
};

class MasteringChain {
public:
    void prepare(double sampleRate, int maxBlockSize = 2048) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        smoothInputGain_.prepare(sampleRate_, 0.015f);
        smoothOutputGain_.prepare(sampleRate_, 0.015f);
        smoothInputGain_.reset(dbToGain(settings_.inputGainDb));
        smoothOutputGain_.reset(dbToGain(settings_.outputGainDb));

        eq_.prepare(sampleRate_);
        dynamicEq_.prepare(sampleRate_);
        multiband_.prepare(sampleRate_);
        broadband_.prepare(sampleRate_);
        glue_.prepare(sampleRate_);
        exciter_.prepare(sampleRate_);
        imager_.prepare(sampleRate_);
        clipper_.prepare(sampleRate_);
        limiter_.prepare(sampleRate_, maxBlockSize);

        setParameters(settings_);
    }

    void reset() noexcept {
        eq_.reset();
        dynamicEq_.reset();
        multiband_.reset();
        broadband_.reset();
        glue_.reset();
        exciter_.reset();
        imager_.reset();
        clipper_.reset();
        limiter_.reset();
    }

    // Real-time safe: POD copy + smoothed targets, zero heap allocations
    void setParameters(const MasteringChainSettings& s) noexcept {
        settings_ = s;
        smoothInputGain_.setTarget(dbToGain(std::clamp(s.inputGainDb, -24.0f, 24.0f)));
        smoothOutputGain_.setTarget(dbToGain(std::clamp(s.outputGainDb, -24.0f, 12.0f)));
        eq_.setParameters(s.eq);
        dynamicEq_.setParameters(s.dynamicEq);
        multiband_.setParameters(s.multiband);
        broadband_.setParameters(s.broadband);
        glue_.setParameters(s.glue);
        exciter_.setParameters(s.exciter);
        imager_.setParameters(s.imager);
        clipper_.setParameters(s.clipper);
        limiter_.setParameters(s.limiter);
    }

    int getLatencySamples() const noexcept {
        return settings_.globalBypass ? 0 : limiter_.getLatencySamples();
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (!chL || numSamples <= 0) return;

        if (settings_.globalBypass) {
            meters_ = ChainMeterSnapshot{};
            return;
        }

        // 1. Input Gain (smoothed)
        for (int i = 0; i < numSamples; ++i) {
            const float g = smoothInputGain_.next();
            chL[i] = sanitizeSample(chL[i] * g);
            if (chR) chR[i] = sanitizeSample(chR[i] * g);
        }

        // 2. Parametric EQ (7-band)
        eq_.process(chL, chR, numSamples);

        // 3. Dynamic EQ (2-band)
        dynamicEq_.process(chL, chR, numSamples);

        // 4. Multiband Compressor (3-band LR4)
        multiband_.process(chL, chR, numSamples);

        // 5. Broadband Compressor
        broadband_.process(chL, chR, numSamples);

        // 6. Glue Compressor
        glue_.process(chL, chR, numSamples);

        // 7. Harmonic Exciter
        exciter_.process(chL, chR, numSamples);

        // 8. Stereo Imager + Mono Maker
        imager_.process(chL, chR, numSamples);

        // 9. Soft Clipper
        clipper_.process(chL, chR, numSamples);

        // 10. Lookahead True-Peak Limiter + Emergency Safety Limiter
        limiter_.process(chL, chR, numSamples);

        // 11. Output Gain (smoothed) + final hard sanity check if emergency limiter active
        const float emergencyCeil = dbToGain(-0.3f);
        for (int i = 0; i < numSamples; ++i) {
            const float g = smoothOutputGain_.next();
            float outL = sanitizeSample(chL[i] * g);
            float outR = chR ? sanitizeSample(chR[i] * g) : outL;
            if (settings_.limiter.emergencyLimiter) {
                const float pk = std::max(std::abs(outL), std::abs(outR));
                if (pk > emergencyCeil && pk > 1e-6f) {
                    const float trim = emergencyCeil / pk;
                    outL *= trim;
                    outR *= trim;
                }
            }
            chL[i] = outL;
            if (chR) chR[i] = outR;
        }

        meters_.dynEqLowGrDb = dynamicEq_.getLowMidGrDb();
        meters_.dynEqHighGrDb = dynamicEq_.getHighMidGrDb();
        meters_.mbLowGrDb = multiband_.getLowGrDb();
        meters_.mbMidGrDb = multiband_.getMidGrDb();
        meters_.mbHighGrDb = multiband_.getHighGrDb();
        meters_.broadbandGrDb = broadband_.getGrDb();
        meters_.glueGrDb = glue_.getGrDb();
        meters_.limiterGrDb = limiter_.getGrDb();
        meters_.stereoCorrelation = imager_.getLastCorrelation();
        meters_.emergencyLimiterTriggered = limiter_.wasEmergencyTriggered();
    }

    const ChainMeterSnapshot& getMeters() const noexcept { return meters_; }

private:
    double sampleRate_ = 48000.0;
    MasteringChainSettings settings_;
    SmoothParam smoothInputGain_, smoothOutputGain_;

    ParametricEQ eq_;
    DynamicEQ dynamicEq_;
    MultibandCompressor multiband_;
    BroadbandCompressor broadband_;
    GlueCompressor glue_;
    HarmonicExciter exciter_;
    StereoImager imager_;
    SoftClipper clipper_;
    LookaheadLimiter limiter_;

    ChainMeterSnapshot meters_;
};

} // namespace ai_master
