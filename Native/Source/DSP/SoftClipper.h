#pragma once
#include "DspUtils.h"

namespace ai_master {

struct SoftClipperParams {
    bool enabled = true;
    float driveDb = 0.8f;      // 0..12 dB
    float ceilingDb = -0.3f;   // -6..-0.1 dBFS
    float softness = 0.5f;     // 0 (harder) .. 1 (softer knee)
};

class SoftClipper {
public:
    void prepare(double sampleRate) noexcept {
        smoothDriveGain_.prepare(sampleRate, 0.015f);
        smoothCeiling_.prepare(sampleRate, 0.015f);
        smoothDriveGain_.reset(dbToGain(std::clamp(params_.driveDb, 0.0f, 12.0f)));
        smoothCeiling_.reset(dbToGain(std::clamp(params_.ceilingDb, -6.0f, -0.05f)));
    }

    void reset() noexcept {
        clippingActivity_ = 0.0f;
    }

    void setParameters(const SoftClipperParams& p) noexcept {
        params_ = p;
        smoothDriveGain_.setTarget(dbToGain(std::clamp(p.driveDb, 0.0f, 12.0f)));
        smoothCeiling_.setTarget(dbToGain(std::clamp(p.ceilingDb, -6.0f, -0.05f)));
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !params_.enabled) {
            clippingActivity_ = 0.0f;
            return;
        }

        const float shape = 1.0f + std::clamp(params_.softness, 0.0f, 1.0f) * 1.5f;
        float maxTrim = 0.0f;

        for (int i = 0; i < numSamples; ++i) {
            const float drv = smoothDriveGain_.next();
            const float ceil = smoothCeiling_.next();

            auto clipSample = [&](float x) noexcept -> float {
                const float driven = x * drv;
                const float norm = driven / std::max(1e-4f, ceil);
                const float absNorm = std::abs(norm);
                // Smooth algebraic soft clipper: asymptotically approaches 1.0
                float shaped = norm;
                if (absNorm > 0.45f) {
                    const float excess = absNorm - 0.45f;
                    const float knee = 0.55f * shape;
                    const float compressed = 0.45f + knee * std::tanh(excess / knee);
                    shaped = std::copysign(std::min(1.0f, compressed), norm);
                    maxTrim = std::max(maxTrim, absNorm - std::abs(shaped));
                }
                return sanitizeSample(shaped * ceil);
            };

            chL[i] = clipSample(chL[i]);
            if (chR) chR[i] = clipSample(chR[i]);
        }

        clippingActivity_ = maxTrim;
    }

    float getClippingActivity() const noexcept { return clippingActivity_; }

private:
    SoftClipperParams params_;
    SmoothParam smoothDriveGain_, smoothCeiling_;
    float clippingActivity_ = 0.0f;
};

} // namespace ai_master
