# Building Native VST3 & Standalone on Windows 11

This guide documents how to compile `Native/` into a native Windows 11 VST3 plugin (`AI Mastering Studio.vst3`) and Standalone application (`AI Mastering Studio.exe`).

> **Note:** Automated Windows MSVC/CMake compilation was **not** executed in the cloud Linux sandbox where this codebase was developed. Verify the steps below locally on Windows 11.

## Prerequisites

1. **Visual Studio 2022** (Community, Professional, or Enterprise) with the **Desktop development with C++** workload and Windows 11 SDK installed.
2. **CMake 3.22+** (included with VS 2022 or installed via winget/cmake.org).
3. **Git** (used by CMake `FetchContent` to download JUCE `8.0.4`, or pass `-DJUCE_DIR=C:/path/to/JUCE`).
4. *(Optional)* **ONNX Runtime C++ SDK** (`onnxruntime-win-x64-*` release archive) if you want native C++ `.onnx` neural inference linked into the VST3/Standalone binary. Without it, the plugin automatically uses `RuleBasedBaselineEngine`.

## Build Commands (PowerShell / Developer Command Prompt)

### Standard Build (Rule-Based Adaptive Engine)

```powershell
cmake -B Native/build -S Native -G "Visual Studio 17 2022" -A x64
cmake --build Native/build --config Release
```

### Build With Optional ONNX Runtime C++ SDK

```powershell
cmake -B Native/build -S Native -G "Visual Studio 17 2022" -A x64 `
  -DENABLE_ONNXRUNTIME=ON `
  -DONNXRUNTIME_DIR="C:/sdk/onnxruntime-win-x64-1.20.1"
cmake --build Native/build --config Release
```

*(If `ENABLE_ONNXRUNTIME=ON`, copy `onnxruntime.dll` from `ONNXRUNTIME_DIR/lib/` alongside `AI Mastering Studio.exe` and into `AI Mastering Studio.vst3/Contents/x86_64-win/`).*

## Output Artifacts

After `Release` build succeeds:
- **VST3 Plugin:** `Native/build/AIMasteringStudio_artefacts/Release/VST3/AI Mastering Studio.vst3` (CMake `COPY_PLUGIN_AFTER_BUILD TRUE` attempts to copy to `C:\Program Files\Common Files\VST3\` if run with sufficient permissions).
- **Standalone App:** `Native/build/AIMasteringStudio_artefacts/Release/Standalone/AI Mastering Studio.exe`
- **C++ Test Binaries:** `AIMasterDspTests.exe` and `AIMasterStabilityTest.exe`

## Recommended Host Verification Checklist on Windows 11

1. Run `AIMasterDspTests.exe` and `AIMasterStabilityTest.exe` from `Native/build/Release/`.
2. Launch `AI Mastering Studio.exe`, click **Audio I/O...**, select your microphone / audio interface (WASAPI or ASIO), test `44.1 kHz` / `48 kHz` / `96 kHz` at `128–1024` sample buffers.
3. Load `AI Mastering Studio.vst3` inside OBS Studio, Reaper, Cubase, or FL Studio and verify bypass, state save/restore, and continuous live broadcast throughput.
