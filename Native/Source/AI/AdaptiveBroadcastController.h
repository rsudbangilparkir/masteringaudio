#pragma once
#include "AIBackend.h"
#include "RuleBasedBaselineEngine.h"
#include "OnnxRuntimeEngine.h"
#include <atomic>
#include <string>

namespace ai_master {

struct AdaptiveControllerStatus {
    bool enabled = true;
    bool silenceGated = false;
    bool fallbackActive = true;
    bool neuralModelLoaded = false;
    float confidence = 0.0f;
    uint64_t cycleCount = 0;
    std::string backendName = "Rule-Based Adaptive Baseline";
    std::string lastDecision = "Idle";
};

// Runs strictly OFF the audio thread (called from a dedicated low-priority JUCE/background thread or test loop).
// Never blocks audio processing; publishes updated MasteringChainSettings via double-buffered atomic index.
class AdaptiveBroadcastController {
public:
    void reset(const MasteringChainSettings& baseline) noexcept {
        baselineSettings_ = baseline;
        activeSettings_ = baseline;
        published_[0] = baseline;
        published_[1] = baseline;
        publishedIdx_.store(0, std::memory_order_release);
        settingsVersion_.fetch_add(1, std::memory_order_release);
        status_ = AdaptiveControllerStatus{};
        status_.enabled = enabled_;
        status_.fallbackActive = !onnxEngine_.isNeuralModelLoaded();
        status_.neuralModelLoaded = onnxEngine_.isNeuralModelLoaded();
    }

    void setEnabled(bool enabled) noexcept {
        enabled_ = enabled;
        status_.enabled = enabled;
    }

    bool isEnabled() const noexcept { return enabled_; }

    void setTargetConfig(const BroadcastTargetConfig& cfg) noexcept {
        target_ = cfg;
    }

    void setUserLockedMask(bool lockEq, bool lockDynamics, bool lockImager, bool lockLimiter) noexcept {
        lockEq_ = lockEq;
        lockDynamics_ = lockDynamics;
        lockImager_ = lockImager;
        lockLimiter_ = lockLimiter;
    }

    bool loadOnnxModel(const std::string& path) noexcept {
        const bool ok = onnxEngine_.loadModel(path);
        status_.neuralModelLoaded = ok;
        status_.fallbackActive = !ok;
        status_.backendName = onnxEngine_.name();
        return ok;
    }

    // Background thread evaluation step: evaluates telemetry, applies hysteresis & smooth convergence,
    // guards against silence or NaN/Inf telemetry, and publishes lock-free snapshot.
    void step(const AnalysisSnapshot& snap, const MasteringChainSettings& userBaseline) noexcept {
        baselineSettings_ = userBaseline;
        status_.enabled = enabled_;

        if (!enabled_) {
            status_.lastDecision = "AI Adaptive paused (manual control)";
            return;
        }

        // Guard 1: invalid / uninitialized telemetry
        if (!snap.valid || !std::isfinite(snap.loudness.shortTermLufs) ||
            !std::isfinite(snap.loudness.truePeakDb) || !std::isfinite(snap.loudness.rmsDb)) {
            status_.lastDecision = "Invalid telemetry; holding last valid parameters";
            return;
        }

        // Guard 2: Silence gate (-54 LUFS & -56 dBFS RMS) -> do not pump compressors or gain during silence
        if (snap.loudness.shortTermLufs < -54.0f && snap.loudness.rmsDb < -56.0f) {
            status_.silenceGated = true;
            status_.lastDecision = "Silence gated (<-54 LUFS); holding current settings";
            return;
        }
        status_.silenceGated = false;

        // Run active AI backend (ONNX if loaded & valid, otherwise automatic Rule-Based fallback)
        AIInferenceResult result = onnxEngine_.isNeuralModelLoaded()
            ? onnxEngine_.infer(snap, target_, userBaseline)
            : baselineEngine_.infer(snap, target_, userBaseline);

        if (!result.success) {
            status_.fallbackActive = true;
            status_.lastDecision = "Inference fallback: holding last valid DSP state";
            return;
        }

        status_.fallbackActive = result.usedFallback || !onnxEngine_.isNeuralModelLoaded();
        status_.neuralModelLoaded = onnxEngine_.isNeuralModelLoaded();
        status_.backendName = result.backendName;
        status_.confidence = result.confidence;

        // Confidence hysteresis: ignore weak changes
        if (result.confidence < 0.35f) {
            status_.lastDecision = "Low confidence; holding";
            return;
        }

        // Gradual max-delta bounded convergence toward suggested settings
        const float rate = std::clamp(target_.adaptationSpeed, 0.05f, 0.65f);
        auto approach = [rate](float cur, float tgt, float maxStep) noexcept -> float {
            const float delta = std::clamp((tgt - cur) * rate, -maxStep, maxStep);
            return cur + delta;
        };

        auto& cur = activeSettings_;
        const auto& sug = result.suggestedSettings;

        if (!lockEq_) {
            for (size_t i = 0; i < 7; ++i) {
                cur.eq.bands[i].gainDb = approach(cur.eq.bands[i].gainDb, sug.eq.bands[i].gainDb, 0.45f);
            }
            cur.dynamicEq.lowMid.rangeDb = approach(cur.dynamicEq.lowMid.rangeDb, sug.dynamicEq.lowMid.rangeDb, 0.5f);
            cur.dynamicEq.highMid.rangeDb = approach(cur.dynamicEq.highMid.rangeDb, sug.dynamicEq.highMid.rangeDb, 0.5f);
        }

        if (!lockDynamics_) {
            cur.multiband.low.thresholdDb = approach(cur.multiband.low.thresholdDb, sug.multiband.low.thresholdDb, 0.7f);
            cur.multiband.low.ratio = approach(cur.multiband.low.ratio, sug.multiband.low.ratio, 0.15f);
            cur.multiband.high.thresholdDb = approach(cur.multiband.high.thresholdDb, sug.multiband.high.thresholdDb, 0.7f);
            cur.broadband.thresholdDb = approach(cur.broadband.thresholdDb, sug.broadband.thresholdDb, 0.7f);
            cur.broadband.ratio = approach(cur.broadband.ratio, sug.broadband.ratio, 0.15f);
            cur.glue.thresholdDb = approach(cur.glue.thresholdDb, sug.glue.thresholdDb, 0.6f);
            cur.glue.ratio = approach(cur.glue.ratio, sug.glue.ratio, 0.15f);
            cur.exciter.drive = approach(cur.exciter.drive, sug.exciter.drive, 0.04f);
            cur.exciter.mix = approach(cur.exciter.mix, sug.exciter.mix, 0.03f);
        }

        if (!lockImager_) {
            cur.imager.stereoWidth = approach(cur.imager.stereoWidth, sug.imager.stereoWidth, 0.05f);
            cur.imager.monoMakerHz = approach(cur.imager.monoMakerHz, sug.imager.monoMakerHz, 5.0f);
        }

        if (!lockLimiter_) {
            cur.limiter.driveDb = approach(cur.limiter.driveDb, sug.limiter.driveDb, 0.5f);
            cur.limiter.ceilingDb = sug.limiter.ceilingDb;
            cur.limiter.emergencyLimiter = true;
            cur.outputGainDb = approach(cur.outputGainDb, sug.outputGainDb, 0.35f);
        }

        // Publish updated chain settings lock-free
        const int curIdx = publishedIdx_.load(std::memory_order_relaxed);
        const int nextIdx = 1 - curIdx;
        published_[nextIdx] = cur;
        publishedIdx_.store(nextIdx, std::memory_order_release);
        settingsVersion_.fetch_add(1, std::memory_order_release);

        ++status_.cycleCount;
        status_.lastDecision = result.issueSummary;
    }

    // Lock-free reader on the audio thread
    uint64_t getSettingsVersion() const noexcept {
        return settingsVersion_.load(std::memory_order_acquire);
    }

    MasteringChainSettings getPublishedSettings() const noexcept {
        const int idx = publishedIdx_.load(std::memory_order_acquire);
        return published_[idx];
    }

    const AdaptiveControllerStatus& getStatus() const noexcept { return status_; }

private:
    bool enabled_ = true;
    bool lockEq_ = false;
    bool lockDynamics_ = false;
    bool lockImager_ = false;
    bool lockLimiter_ = false;

    BroadcastTargetConfig target_;
    MasteringChainSettings baselineSettings_;
    MasteringChainSettings activeSettings_;

    MasteringChainSettings published_[2]{};
    std::atomic<int> publishedIdx_{ 0 };
    std::atomic<uint64_t> settingsVersion_{ 0 };

    RuleBasedBaselineEngine baselineEngine_;
    OnnxRuntimeEngine onnxEngine_;
    AdaptiveControllerStatus status_;
};

} // namespace ai_master
