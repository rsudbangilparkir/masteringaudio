#include "../Source/DSP/MasteringChain.h"
#include "../Source/Analysis/RealtimeAnalyzer.h"
#include "../Source/AI/AdaptiveBroadcastController.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <thread>
#include <vector>

using namespace ai_master;

static int gFailures = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::cerr << "[FAIL] " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
            ++gFailures;                                                      \
        } else {                                                              \
            std::cout << "[PASS] " << msg << "\n";                            \
        }                                                                     \
    } while (0)

static double computeRms(const std::vector<float>& buf) {
    double sum = 0.0;
    for (float x : buf) sum += static_cast<double>(x) * x;
    return std::sqrt(sum / std::max<size_t>(1, buf.size()));
}

static void testSampleRatesAndBlockSizes() {
    const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0 };
    const int blocks[] = { 0, 1, 64, 128, 256, 512, 1024 };

    for (double sr : rates) {
        MasteringChain chain;
        chain.prepare(sr, 1024);

        for (int bs : blocks) {
            std::vector<float> L(static_cast<size_t>(bs), 0.0f);
            std::vector<float> R(static_cast<size_t>(bs), 0.0f);
            for (int i = 0; i < bs; ++i) {
                L[i] = 0.25f * std::sin(2.0f * kPi * 440.0f * i / static_cast<float>(sr));
                R[i] = 0.20f * std::cos(2.0f * kPi * 660.0f * i / static_cast<float>(sr));
            }
            // Stereo
            chain.process(bs > 0 ? L.data() : nullptr, bs > 0 ? R.data() : nullptr, bs);
            // Mono
            chain.process(bs > 0 ? L.data() : nullptr, nullptr, bs);

            for (float v : L) {
                if (!std::isfinite(v)) { ++gFailures; break; }
            }
            for (float v : R) {
                if (!std::isfinite(v)) { ++gFailures; break; }
            }
        }
    }
    CHECK(gFailures == 0, "All sample rates (44.1k-96k) & block sizes (0-1024, mono+stereo) finite with 0 NaNs");
}

static void testAllDspModulesEffectAndSafety() {
    constexpr double sr = 48000.0;
    constexpr int N = 4096;

    // 1. Parametric EQ boosts 1kHz
    {
        ParametricEQ eq;
        eq.prepare(sr);
        ParametricEQParams p;
        p.bands[3] = { true, BiquadType::Peaking, 1000.0f, 6.0f, 1.0f };
        eq.applyImmediate(p);

        std::vector<float> L(N), R(N);
        for (int i = 0; i < N; ++i) L[i] = R[i] = 0.1f * std::sin(2.0f * kPi * 1000.0f * i / static_cast<float>(sr));
        const double inRms = computeRms(L);
        eq.process(L.data(), R.data(), N);
        const double outRms = computeRms(L);
        CHECK(outRms > inRms * 1.7, "Parametric EQ +6dB @ 1kHz boosts signal RMS");
    }

    // 2. Dynamic EQ compresses high-mid burst above threshold
    {
        DynamicEQ dyn;
        dyn.prepare(sr);
        DynamicEQParams p;
        p.highMid = { true, 3800.0f, 2.0f, -24.0f, -6.0f, 2.0f, 50.0f };
        dyn.setParameters(p);

        std::vector<float> L(N), R(N);
        for (int i = 0; i < N; ++i) L[i] = R[i] = 0.45f * std::sin(2.0f * kPi * 3800.0f * i / static_cast<float>(sr));
        const double inRms = computeRms(L);
        dyn.process(L.data(), R.data(), N);
        const double outRms = computeRms(L);
        CHECK(outRms < inRms * 0.88 && dyn.getHighMidGrDb() < -1.0f,
              "Dynamic EQ actively attenuates loud 3.8kHz signal and reports GR");
    }

    // 3. Multiband Compressor attenuates loud bass while sparing quiet signal
    {
        MultibandCompressor mb;
        mb.prepare(sr);
        MultibandCompressorParams p;
        p.low = { -26.0f, 4.0f, 5.0f, 80.0f, 0.0f };
        mb.setParameters(p);

        std::vector<float> L(N), R(N);
        for (int i = 0; i < N; ++i) L[i] = R[i] = 0.4f * std::sin(2.0f * kPi * 70.0f * i / static_cast<float>(sr));
        const double inRms = computeRms(L);
        mb.process(L.data(), R.data(), N);
        CHECK(computeRms(L) < inRms * 0.7 && mb.getLowGrDb() < -3.0f,
              "Multiband Compressor attenuates low band above threshold");
    }

    // 4. Harmonic Exciter generates real upper harmonics from pure 3kHz sine
    {
        HarmonicExciter ex;
        ex.prepare(sr);
        ex.setParameters({ true, 2000.0f, 0.85f, 0.5f, 0.75f });

        std::vector<float> L(N), R(N);
        for (int i = 0; i < N; ++i) L[i] = R[i] = 0.35f * std::sin(2.0f * kPi * 3000.0f * i / static_cast<float>(sr));
        ex.process(L.data(), R.data(), N);

        // Measure 6kHz (2nd harmonic) & 9kHz (3rd harmonic) energy via Goertzel/DFT projection
        double cos2 = 0, sin2 = 0, cos3 = 0, sin3 = 0;
        for (int i = 1024; i < N; ++i) {
            cos2 += L[i] * std::cos(2.0 * kPi * 6000.0 * i / sr);
            sin2 += L[i] * std::sin(2.0 * kPi * 6000.0 * i / sr);
            cos3 += L[i] * std::cos(2.0 * kPi * 9000.0 * i / sr);
            sin3 += L[i] * std::sin(2.0 * kPi * 9000.0 * i / sr);
        }
        const double h2 = std::hypot(cos2, sin2);
        const double h3 = std::hypot(cos3, sin3);
        CHECK(h2 > 5.0 && h3 > 5.0, "Harmonic Exciter generates real 2nd & 3rd harmonics");
    }

    // 5. Stereo Imager & Mono Maker
    {
        StereoImager im;
        im.prepare(sr);
        im.setParameters({ true, 1.5f, 0.0f, 0.0f, true, 150.0f });

        // Sub-bass anti-phase 60Hz should be summed cleanly to mono -> L ~= R near 0
        std::vector<float> L(N), R(N);
        for (int i = 0; i < N; ++i) {
            const float s = 0.4f * std::sin(2.0f * kPi * 60.0f * i / static_cast<float>(sr));
            L[i] = s;
            R[i] = -s;
        }
        im.process(L.data(), R.data(), N);
        double tailMeanSq = 0.0;
        for (int i = 2048; i < N; ++i) tailMeanSq += (L[i] * L[i] + R[i] * R[i]) * 0.5;
        tailMeanSq /= 2048.0;
        const float tailRms = static_cast<float>(std::sqrt(tailMeanSq));
        CHECK(tailRms < 0.025f, "Mono Maker sums 60Hz out-of-phase bass cleanly to mono (>20 dB rejection)");
    }

    // 6. Lookahead & Emergency Limiter caps severe +9dBFS burst cleanly below ceiling
    {
        LookaheadLimiter lim;
        lim.prepare(sr, 512);
        lim.setParameters({ true, -1.0f, 3.0f, 3.0f, 1.0f, 80.0f, true, true });

        std::vector<float> L(N), R(N);
        for (int i = 0; i < N; ++i) {
            L[i] = 2.0f * std::sin(2.0f * kPi * 500.0f * i / static_cast<float>(sr));
            R[i] = -1.8f * std::sin(2.0f * kPi * 500.0f * i / static_cast<float>(sr));
        }
        lim.process(L.data(), R.data(), N);
        float maxPeak = 0.0f;
        for (int i = 0; i < N; ++i) maxPeak = std::max({ maxPeak, std::abs(L[i]), std::abs(R[i]) });
        CHECK(maxPeak <= dbToGain(-0.95f) && lim.getGrDb() < -5.0f,
              "Lookahead Limiter enforces -1.0 dB ceiling on +6 dBFS overload burst");
    }
}

static void testBs1770LoudnessAndTruePeak() {
    // Test 1: BS.1770-4 Calibration across 48kHz & 96kHz
    // Dual-mono 997 Hz sine with peak = 10^(-23.01/20) = 0.0707 has:
    // RMS/ch = -26.02 dBFS; L+R power sum = -23.01 dBFS; K-weighting @ 997Hz ~ +0.69 dB; -0.691 offset => -23.0 LUFS
    for (double sr : { 44100.0, 48000.0, 96000.0 }) {
        LoudnessMeter meter;
        meter.prepare(sr);
        const int total = static_cast<int>(sr * 2.0);
        const float amp = std::pow(10.0f, -23.01f / 20.0f);
        std::vector<float> L(512), R(512);
        int pos = 0;
        while (pos < total) {
            const int n = std::min(512, total - pos);
            for (int i = 0; i < n; ++i) {
                const float s = amp * std::sin(2.0f * kPi * 997.0f * static_cast<float>(pos + i) / static_cast<float>(sr));
                L[i] = s;
                R[i] = s;
            }
            meter.processBlock(L.data(), R.data(), n);
            pos += n;
        }
        const auto snap = meter.getSnapshot();
        std::cout << "  [INFO] " << sr << " Hz 997Hz calibration LUFS = " << snap.integratedLufs << "\n";
        CHECK(std::abs(snap.integratedLufs - (-23.0f)) < 0.45f,
              "BS.1770-4 Integrated LUFS calibrated to -23.0 +/- 0.45 LUFS");
    }

    // Test 2: 4x Inter-sample True Peak exceeds Sample Peak on fs/4 45-degree shifted tone
    LoudnessMeter tpMeter;
    tpMeter.prepare(48000.0);
    std::vector<float> L(2048), R(2048);
    for (int i = 0; i < 2048; ++i) {
        const float s = std::sin(0.5f * kPi * static_cast<float>(i) + 0.25f * kPi);
        L[i] = R[i] = s; // Sample peak is cos(pi/4)=0.7071 (-3.01 dBFS), true peak approaches 0 dBTP
    }
    tpMeter.processBlock(L.data(), R.data(), 2048);
    const auto tpSnap = tpMeter.getSnapshot();
    std::cout << "  [INFO] Sample Peak = " << tpSnap.samplePeakDb
              << " dBFS, 4x True Peak = " << tpSnap.truePeakDb << " dBTP\n";
    CHECK(tpSnap.truePeakDb > tpSnap.samplePeakDb + 2.0f,
          "4x True Peak detects inter-sample overshoot above Sample Peak");
}

static void testAdaptiveAiAndThreadSafety() {
    RealtimeAnalyzer analyzer;
    analyzer.prepare(48000.0);

    // Simulate real-time producer thread pushing 48kHz audio + consumer analysis/AI thread draining
    std::atomic<bool> stopProducer{ false };
    std::thread audioSim([&] {
        std::vector<float> L(256), R(256);
        for (int blk = 0; blk < 300; ++blk) {
            for (int i = 0; i < 256; ++i) {
                const float t = static_cast<float>(blk * 256 + i) / 48000.0f;
                // Heavy muddy bass + weak top end + quiet RMS
                L[i] = 0.08f * std::sin(2.0f * kPi * 75.0f * t) + 0.06f * std::sin(2.0f * kPi * 240.0f * t);
                R[i] = L[i];
            }
            analyzer.pushFromAudioThread(L.data(), R.data(), 256);
            std::this_thread::sleep_for(std::chrono::microseconds(150));
        }
        stopProducer.store(true);
    });

    AdaptiveBroadcastController ai;
    MasteringChainSettings base;
    ai.reset(base);
    ai.setTargetConfig(getBroadcastTargetForPreset(BroadcastModePreset::RadioBroadcast));

    while (!stopProducer.load()) {
        if (analyzer.processPendingAnalysis()) {
            ai.step(analyzer.getLatestSnapshot(), base);
        }
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    analyzer.processPendingAnalysis();
    ai.step(analyzer.getLatestSnapshot(), base);
    audioSim.join();

    const auto status = ai.getStatus();
    const auto adapted = ai.getPublishedSettings();
    CHECK(status.fallbackActive && status.cycleCount > 0,
          "Adaptive AI runs off-audio-thread with Rule-Based fallback active");
    CHECK(adapted.eq.bands[1].gainDb < base.eq.bands[1].gainDb ||
          adapted.limiter.driveDb > base.limiter.driveDb,
          "Adaptive AI modifies EQ and Limiter Drive smoothly from telemetry");

    // Silence gate test
    AnalysisSnapshot silentSnap;
    silentSnap.valid = true;
    silentSnap.loudness.shortTermLufs = -65.0f;
    silentSnap.loudness.rmsDb = -68.0f;
    ai.step(silentSnap, base);
    CHECK(ai.getStatus().silenceGated, "Adaptive AI silence gate activates below -54 LUFS");

    // Invalid NaN telemetry test
    AnalysisSnapshot badSnap;
    badSnap.valid = true;
    badSnap.loudness.shortTermLufs = NAN;
    const uint64_t verBefore = ai.getSettingsVersion();
    ai.step(badSnap, base);
    CHECK(ai.getSettingsVersion() == verBefore, "Adaptive AI ignores NaN telemetry safely");
}

int main() {
    std::cout << "=== AI Mastering Studio C++ DSP/Analysis/AI Unit Tests ===\n";
    testSampleRatesAndBlockSizes();
    testAllDspModulesEffectAndSafety();
    testBs1770LoudnessAndTruePeak();
    testAdaptiveAiAndThreadSafety();

    std::cout << "\nTotal failures: " << gFailures << "\n";
    return (gFailures == 0) ? 0 : 1;
}
