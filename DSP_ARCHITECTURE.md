# DSP Signal Chain & Real-Time Architecture

## 1. Signal Processing Order

Both the native C++ `ai_master::MasteringChain` (`Native/Source/DSP/MasteringChain.h`) and the browser `AudioWorkletProcessor` (`src/audio/workletCode.ts`) execute the same mastering & broadcast pipeline:

1. **Input Gain** (`SmoothParam` ramp, `-24 dB` to `+24 dB`)
2. **7-Band Parametric EQ** (`ParametricEQ.h` — HPF, Low Shelf / Punch, Low-Mid Cut, Mid, Presence, High-Mid, High Air Shelf; chunked POD coefficient recomputation)
3. **2-Band Dynamic EQ** (`DynamicEQ.h` — Bandpass sidechain detectors at ~235 Hz and ~3.8 kHz driving dynamic peaking attenuation)
4. **3-Band Multiband Compressor** (`MultibandCompressor.h` — 4th-order Linkwitz-Riley LR4 crossovers with per-band threshold, ratio, attack, release, makeup, and GR meters)
5. **Broadband Compressor** (`BroadbandCompressor.h` — Soft-knee stereo-linked leveling compressor)
6. **Glue Compressor** (`GlueCompressor.h` — Smooth bus compressor with parallel wet/dry mix)
7. **Harmonic Exciter** (`HarmonicExciter.h` — High-pass crossover feeding asymmetric `tanh` saturation + DC blocker to synthesize real 2nd & 3rd upper harmonics)
8. **Stereo Imager & Mono Maker** (`StereoImager.h` — Mid/Side width matrix plus LR4 low-frequency Mono Maker summing bass below cutoff cleanly to mono)
9. **Soft Clipper** (`SoftClipper.h` — Smooth knee saturation shaving fast transients ahead of the limiter)
10. **Lookahead True-Peak Limiter + Emergency Safety Limiter** (`LookaheadLimiter.h` — Preallocated circular lookahead delay buffer, 4x Lanczos-3 windowed-sinc inter-sample True Peak detection, stereo-linked envelope, brickwall ceiling enforcement, plus independent `-0.3 dBFS` Emergency Safety Limiter)
11. **Output Gain** (`SmoothParam` ramp, `-12 dB` to `+12 dB`)

## 2. Real-Time Audio Thread Safety Guarantees

Inside `AIMasteringAudioProcessor::processBlock()` (`Native/Source/PluginProcessor.cpp`):
- **Zero heap allocations / deallocations:** All filters (`StereoBiquad`), lookahead ring buffers (`std::array<float, 4096>`), and scratch buffers are fixed-capacity POD members initialized in `prepareToPlay()`.
- **Zero mutex locks:** Parameter updates use pre-bound `std::atomic<float>*` raw pointers from APVTS, and AI parameter snapshots use lock-free double-buffered atomic index swapping.
- **Zero blocking I/O or AI inference:** Audio samples are pushed via wait-free SPSC `LockFreeAudioFifo` (`Native/Source/Analysis/RealtimeAnalyzer.h`) to a low-priority background thread (`juce::Thread`) that runs FFT, LUFS metering, and AI adaptation.
- **Smooth parameter transitions:** Gain, mix, drive, ceiling, EQ gain/freq/Q, and width changes use exponential `SmoothParam` ramps (`15–20 ms`) to eliminate zipper noise, clicks, and pops.

## 3. Metering & Loudness Calibration (`LoudnessMeter.h`)

- **K-Weighting:** Sample-rate-invariant bilinear transform for ITU-R BS.1770-4 Stage 1 (+4 dB high shelf) and Stage 2 (38.1 Hz RLB high-pass).
- **Momentary LUFS:** 400 ms sliding window (`4 x 100 ms` sub-blocks).
- **Short-Term LUFS:** 3.0 s sliding window (`30 x 100 ms` sub-blocks).
- **Integrated LUFS:** Bounded 761-bin histogram implementing absolute `-70 LUFS` and relative `-10 LU` gating in O(1) memory across arbitrarily long streams.
- **Loudness Range (LRA):** EBU Tech 3342 10th-to-95th percentile with `-20 LU` relative gating.
- **True Peak (`dBTP`) vs Sample Peak (`dBFS`):** 8-tap Lanczos-3 4x polyphase FIR interpolation catches inter-sample peaks missed by standard sample peak detectors.
