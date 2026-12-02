#pragma once
#include "DspUtils.h"

namespace ai_master {

struct HarmonicExciterParams {
    bool enabled = true;
    float cutoffHz = 2800.0f;
    float drive = 0.22f;       // 0..1
    float evenMix = 0.45f;     // 0..1 asymmetric 2nd harmonic balance
    float mix = 0.20f;         // 0..1 parallel exciter blend
};

// High-frequency nonlinear harmonic exciter (HPF sideband -> asymmetric tanh/x^2 saturation + DC block)
class HarmonicExciter {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate;
        reset();
        smoothDrive_.prepare(sampleRate, 0.02f);
        smoothMix_.prepare(sampleRate, 0.02f);
        smoothDrive_.reset(std::clamp(params_.drive, 0.0f, 1.0f));
        smoothMix_.reset(std::clamp(params_.mix, 0.0f, 1.0f));
        setParameters(params_);
    }

    void reset() noexcept {
        hpf_.reset();
        dcBlock_.reset();
    }

    void setParameters(const HarmonicExciterParams& p) noexcept {
        params_ = p;
        const float cf = std::clamp(p.cutoffHz, 600.0f, 14000.0f);
        hpf_.coeffs = BiquadCoeffs::calculate(BiquadType::HighPass, sampleRate_, cf, 0.7071f, 0.0f);
        dcBlock_.coeffs = BiquadCoeffs::calculate(BiquadType::HighPass, sampleRate_, 45.0f, 0.7071f, 0.0f);
        smoothDrive_.setTarget(std::clamp(p.drive, 0.0f, 1.0f));
        smoothMix_.setTarget(std::clamp(p.mix, 0.0f, 1.0f));
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !params_.enabled) return;

        const float evenAmt = std::clamp(params_.evenMix, 0.0f, 1.0f);
        for (int i = 0; i < numSamples; ++i) {
            const float inL = chL[i];
            const float inR = chR ? chR[i] : inL;

            const float drv = smoothDrive_.next();
            const float mix = smoothMix_.next();
            if (mix <= 1e-4f || drv <= 1e-4f) continue;

            float hpL = inL;
            float hpR = inR;
            hpf_.processSample(hpL, hpR);

            // Asymmetric waveshaping generates both odd (3rd/5th) and even (2nd) overtones
            const float pre = 1.0f + drv * 6.5f;
            const float bias = 0.12f * evenAmt * drv;
            const float norm = 1.0f / std::tanh(pre);

            float satL = (std::tanh(hpL * pre + bias) - std::tanh(bias)) * norm;
            float satR = (std::tanh(hpR * pre + bias) - std::tanh(bias)) * norm;

            // Remove any DC offset or sub-harmonic rumble from asymmetric nonlinearity
            dcBlock_.processSample(satL, satR);

            // Blend harmonics back with subtle level compensation
            const float harmL = satL - hpL;
            const float harmR = satR - hpR;

            chL[i] = sanitizeSample(inL + harmL * mix * 1.35f);
            if (chR) chR[i] = sanitizeSample(inR + harmR * mix * 1.35f);
        }
    }

private:
    double sampleRate_ = 48000.0;
    HarmonicExciterParams params_;
    StereoBiquad hpf_;
    StereoBiquad dcBlock_;
    SmoothParam smoothDrive_;
    SmoothParam smoothMix_;
};

} // namespace ai_master
