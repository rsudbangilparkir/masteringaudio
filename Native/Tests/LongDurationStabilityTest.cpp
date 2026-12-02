#include "../Source/DSP/MasteringChain.h"
#include "../Source/Analysis/RealtimeAnalyzer.h"
#include "../Source/AI/AdaptiveBroadcastController.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <vector>

#ifdef __linux__
#include <unistd.h>
static long readProcessRssKb() {
    long rssPages = 0;
    std::ifstream f("/proc/self/statm");
    long sizePages = 0;
    if (f >> sizePages >> rssPages) {
        return rssPages * (sysconf(_SC_PAGESIZE) / 1024);
    }
    return 0;
}
#else
static long readProcessRssKb() { return 0; }
#endif

using namespace ai_master;

// Accelerated 2-hour broadcast sample-stream soak test:
// 7,200 seconds @ 48,000 Hz = 345,600,000 stereo samples processed continuously
// through MasteringChain + LockFreeAudioFifo + RealtimeAnalyzer + AdaptiveBroadcastController.
int main() {
    constexpr double kSampleRate = 48000.0;
    constexpr int kBlockSize = 512;
    constexpr uint64_t kTotalSeconds = 7200; // 2 hours equivalent audio
    constexpr uint64_t kTotalBlocks = (kTotalSeconds * static_cast<uint64_t>(kSampleRate)) / kBlockSize;

    std::cout << "=== Accelerated 2-Hour Broadcast Soak Test (" << kTotalBlocks
              << " blocks = " << (kTotalBlocks * kBlockSize) << " stereo samples @ 48 kHz) ===\n";

    MasteringChain chain;
    chain.prepare(kSampleRate, kBlockSize);

    RealtimeAnalyzer analyzer;
    analyzer.prepare(kSampleRate);

    AdaptiveBroadcastController ai;
    MasteringChainSettings baseSettings;
    baseSettings.limiter.ceilingDb = -1.0f;
    baseSettings.limiter.emergencyLimiter = true;
    ai.reset(baseSettings);
    ai.setTargetConfig(getBroadcastTargetForPreset(BroadcastModePreset::VocalPlusMusic));

    std::vector<float> bufL(kBlockSize), bufR(kBlockSize);

    const long rssStartKb = readProcessRssKb();
    const auto tStart = std::chrono::steady_clock::now();

    float globalMaxAbs = 0.0f;
    uint64_t nonFiniteCount = 0;
    uint64_t aiCycles = 0;
    uint64_t lastAiVer = 0;

    float phase1 = 0.0f, phase2 = 0.0f, phase3 = 0.0f;
    const float inc1 = 2.0f * kPi * 110.0f / static_cast<float>(kSampleRate);
    const float inc2 = 2.0f * kPi * 440.0f / static_cast<float>(kSampleRate);
    const float inc3 = 2.0f * kPi * 3600.0f / static_cast<float>(kSampleRate);

    for (uint64_t b = 0; b < kTotalBlocks; ++b) {
        // Vary program dynamics across the simulated 2 hours (loud, quiet, overload transient, silence)
        const uint64_t sec = (b * kBlockSize) / static_cast<uint64_t>(kSampleRate);
        float amp = 0.25f;
        if ((sec % 300) < 5) amp = 0.0f;          // 5s silence pause every 5 min
        else if ((sec % 120) < 10) amp = 1.15f;   // Hot broadcast transient every 2 min
        else if ((sec % 60) < 20) amp = 0.12f;    // Quiet speech passage

        for (int i = 0; i < kBlockSize; ++i) {
            const float bass = 0.55f * std::sin(phase1);
            const float mid  = 0.35f * std::sin(phase2);
            const float high = 0.20f * std::sin(phase3);
            bufL[i] = amp * (bass + mid + high);
            bufR[i] = amp * (bass + 0.85f * mid - 0.7f * high);
            phase1 += inc1; if (phase1 > 2.0f * kPi) phase1 -= 2.0f * kPi;
            phase2 += inc2; if (phase2 > 2.0f * kPi) phase2 -= 2.0f * kPi;
            phase3 += inc3; if (phase3 > 2.0f * kPi) phase3 -= 2.0f * kPi;
        }

        const uint64_t curVer = ai.getSettingsVersion();
        if (curVer != lastAiVer) {
            chain.setParameters(ai.getPublishedSettings());
            lastAiVer = curVer;
        }

        chain.process(bufL.data(), bufR.data(), kBlockSize);
        analyzer.pushFromAudioThread(bufL.data(), bufR.data(), kBlockSize);

        for (int i = 0; i < kBlockSize; ++i) {
            if (!std::isfinite(bufL[i]) || !std::isfinite(bufR[i])) {
                ++nonFiniteCount;
            }
            globalMaxAbs = std::max({ globalMaxAbs, std::abs(bufL[i]), std::abs(bufR[i]) });
        }

        // Simulate background analyzer + AI worker cadence every ~200 ms of audio (18 blocks)
        if ((b % 18) == 0) {
            analyzer.processPendingAnalysis();
        }
        if ((b % 36) == 0) {
            ai.step(analyzer.getLatestSnapshot(), baseSettings);
            ++aiCycles;
        }
    }

    const auto tEnd = std::chrono::steady_clock::now();
    const long rssEndKb = readProcessRssKb();
    const double elapsedSec = std::chrono::duration<double>(tEnd - tStart).count();
    const double realtimeRatio = static_cast<double>(kTotalSeconds) / std::max(0.001, elapsedSec);
    const auto finalSnap = analyzer.getLatestSnapshot();

    std::cout << "Completed 2-hour simulated audio in " << elapsedSec << " s ("
              << realtimeRatio << "x real-time speed)\n";
    std::cout << "AI adaptation cycles run: " << aiCycles << "\n";
    std::cout << "Non-finite samples: " << nonFiniteCount << "\n";
    std::cout << "Global max output peak: " << gainToDb(globalMaxAbs) << " dBFS (emergency limit -0.3 dBFS)\n";
    std::cout << "Final Integrated LUFS: " << finalSnap.loudness.integratedLufs << " LUFS\n";
    std::cout << "RSS Memory Start -> End: " << rssStartKb << " KB -> " << rssEndKb
              << " KB (delta " << (rssEndKb - rssStartKb) << " KB)\n";

    if (nonFiniteCount > 0 || globalMaxAbs > dbToGain(-0.28f)) {
        std::cerr << "[FAIL] Stability soak check failed safety thresholds!\n";
        return 1;
    }
    std::cout << "[PASS] 2-hour simulated stream soak test passed cleanly with 0 NaNs & bounded peaks.\n";
    return 0;
}
