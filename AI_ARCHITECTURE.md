# AI Adaptive Architecture & ONNX Integration

## 1. Execution Model (Zero Audio-Thread Blocking)

Both the native C++ plugin and the browser studio isolate AI analysis and decision-making completely from the real-time audio callback:
- **Native C++ (`Native/Source/AI/AdaptiveBroadcastController.h`):** Runs on the low-priority background `juce::Thread` (~90 ms cadence), reading the latest double-buffered `AnalysisSnapshot` and publishing updated `MasteringChainSettings` lock-free to `processBlock()`.
- **Browser App (`src/ai/LiveBroadcastAI.ts` & `src/ai/onnxInterface.ts`):** Runs asynchronously every `300 ms` off the AudioWorklet thread and dispatches smooth parameter targets over `workletNode.port.postMessage`.

## 2. Active Inference Engines & Fallback Contract

| Environment | Neural Engine | Fallback Engine | Status |
|---|---|---|---|
| **Browser** | `OnnxRuntimeWebBackend` (`onnxruntime-web` WASM) | `RuleBasedBaselineEngine` (`computeAdaptiveMaster` / `stepLiveBroadcastAi`) | Supports uploading user `.onnx` models; falls back automatically when no model is loaded or validation fails |
| **Native C++** | `OnnxRuntimeEngine` (`HAS_ONNXRUNTIME`) | `RuleBasedBaselineEngine` (`Native/Source/AI/RuleBasedBaselineEngine.h`) | Compiles cleanly with or without ONNX Runtime C++ SDK; automatic fallback if absent or model load fails |

> **Honesty Note:** No trained `.onnx` neural weights file is bundled in this repository. All out-of-the-box adaptive mastering and broadcast behavior runs on the deterministic, documented `RuleBasedBaselineEngine`.

## 3. Shared ONNX Tensor Contract

Both TypeScript (`src/ai/onnxInterface.ts`) and C++ (`Native/Source/AI/AIBackend.h`) use the same feature contract:
- **Input Tensor:** `float32[1, 24]` normalized acoustic/loudness/spectral features (Momentary/Short-Term/Integrated LUFS, LRA, True Peak, Crest Factor, Correlation, M/S ratio, sub/bass/low-mid/mid/presence/brilliance/air bands, spectral tilt, target LUFS delta, ceiling delta).
- **Output Tensor:** `float32[>=14]` (reserved `[1, 32]`) bounded delta offsets mapped onto Parametric EQ, Dynamic EQ, Multiband Threshold, Broadband Threshold, Glue Threshold, Exciter Mix, Stereo Width, Mono Maker Hz, Limiter Drive, and Output Gain.

## 4. Safety Guards & Adaptive Control Targets

The adaptive controller modifies parameters gradually across **all** major DSP stages:
- Parametric EQ (sub/bass, 240 Hz mud, 2.6 kHz presence, air shelf)
- Dynamic EQ (low-mid & high-mid attenuation ranges)
- Multiband Compressor (low & high thresholds/ratios)
- Broadband & Glue Compressors (thresholds & ratios on high-crest material)
- Harmonic Exciter (drive & mix)
- Stereo Imager & Mono Maker (width & low-frequency mono cutoff)
- Lookahead Limiter Drive & Output Gain

Stability protections:
1. **Silence Gate (`< -54 LUFS`):** Holds current parameters so background noise is never boosted during pauses.
2. **Telemetry Sanity Guard:** Rejects `NaN` / `Inf` frames and retains the last valid DSP state.
3. **Max-Delta Step Clamping & Rate Smoothing:** Bounds per-cycle adjustments (`0.1–0.7 dB` / `2–5%`) to avoid pumping or audible jumps.
4. **User Override Locks:** Respects manual bypass, emergency limiter, and locked module masks.
