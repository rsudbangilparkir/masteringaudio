import {
  LiveAiIssueDetection,
  LiveAiStatus,
  LiveTelemetry,
  MasteringChainParams,
} from '../types/mastering';

function clamp(v: number, min: number, max: number): number {
  return Math.max(min, Math.min(max, v));
}

function moveToward(current: number, target: number, maxStep: number): number {
  const diff = target - current;
  if (Math.abs(diff) <= maxStep) return target;
  return current + Math.sign(diff) * maxStep;
}

// Simulates the non-blocking background AI adaptive control thread:
// Reads continuous real-time telemetry (never blocking audio callbacks),
// detects spectral/dynamic anomalies, and computes gradual smoothed adjustments
// toward target broadcast loudness and tonal balance.
export function stepLiveBroadcastAi(
  currentParams: MasteringChainParams,
  telemetry: LiveTelemetry,
  targetLufs: number,
  targetTpDb: number,
  prevStatus: LiveAiStatus
): { nextParams: MasteringChainParams; status: LiveAiStatus } {
  // Fail-safe guard: if telemetry has NaN or dead/uninitialized readings, keep last valid params
  if (
    !Number.isFinite(telemetry.momentaryLufs) ||
    !Number.isFinite(telemetry.lowEnergyDb) ||
    !Number.isFinite(telemetry.correlation)
  ) {
    return {
      nextParams: currentParams,
      status: {
        ...prevStatus,
        state: 'fallback_safe',
        usingFallback: true,
        activeAdjustmentSummary: 'Invalid telemetry frame — holding last valid DSP parameters safely.',
      },
    };
  }

  // Silence gate: if signal is below -54 LUFS, monitor without chasing noise floor
  if (telemetry.shortTermLufs < -54 && telemetry.momentaryLufs < -54) {
    return {
      nextParams: currentParams,
      status: {
        ...prevStatus,
        state: 'monitoring',
        usingFallback: false,
        issues: {
          excessiveBass: false,
          harshFrequencies: false,
          weakVocalPresence: false,
          excessiveDynamics: false,
          stereoImbalance: false,
        },
        activeAdjustmentSummary: 'Signal below noise-floor gate (-54 LUFS) — holding current settings.',
      },
    };
  }

  const next = structuredClone(currentParams);
  const actions: string[] = [];

  // 1. Detect spectral & dynamic characteristics
  const lowVsMid = telemetry.lowEnergyDb - telemetry.midBandEnergyDb;
  const highVsMid = telemetry.highEnergyDb - telemetry.midBandEnergyDb;
  const activeLufs = telemetry.shortTermLufs > -55 ? telemetry.shortTermLufs : telemetry.momentaryLufs;
  const lufsError = targetLufs - activeLufs;
  const msDelta = telemetry.sideEnergyDb - telemetry.midEnergyDb;

  const issues: LiveAiIssueDetection = {
    excessiveBass: lowVsMid > 4.5,
    harshFrequencies: highVsMid > 2.5,
    weakVocalPresence: highVsMid < -7.5 && telemetry.midBandEnergyDb < telemetry.lowEnergyDb - 2.0,
    excessiveDynamics: telemetry.crestDb > 14.5 || telemetry.lraLu > 9.5,
    stereoImbalance: telemetry.correlation < 0.15 || msDelta > 1.5,
  };

  // 2. Gradual smoothed adjustments (small steps per cycle to prevent audible pumping)
  if (issues.excessiveBass) {
    const desiredLowCut = clamp(next.eqBands[2].gain - 0.25, -4.5, 2.0);
    next.eqBands[2].gain = Number(moveToward(next.eqBands[2].gain, desiredLowCut, 0.25).toFixed(2));
    next.dynLowMid.rangeDb = Number(moveToward(next.dynLowMid.rangeDb, -4.5, 0.2).toFixed(2));
    actions.push('Taming low-mid bass buildup');
  } else {
    // Gently relax toward neutral anchor if balanced
    next.eqBands[2].gain = Number(moveToward(next.eqBands[2].gain, -1.2, 0.1).toFixed(2));
  }

  if (issues.harshFrequencies) {
    next.dynHighMid.rangeDb = Number(moveToward(next.dynHighMid.rangeDb, -4.8, 0.25).toFixed(2));
    next.eqBands[5].gain = Number(moveToward(next.eqBands[5].gain, -1.0, 0.15).toFixed(2));
    actions.push('Smoothing harsh upper-mid peaks');
  } else if (issues.weakVocalPresence) {
    next.eqBands[4].gain = Number(moveToward(next.eqBands[4].gain, 2.2, 0.2).toFixed(2));
    actions.push('Lifting vocal presence (2.6 kHz)');
  }

  if (issues.excessiveDynamics) {
    next.dynamics.broadbandRatio = Number(moveToward(next.dynamics.broadbandRatio, 3.0, 0.15).toFixed(2));
    next.dynamics.broadbandThresholdDb = Number(moveToward(next.dynamics.broadbandThresholdDb, -22, 0.5).toFixed(1));
    actions.push('Tightening dynamic leveling');
  }

  if (issues.stereoImbalance) {
    next.imager.widthPct = Math.round(moveToward(next.imager.widthPct, 92, 2));
    next.imager.monoMakerEnabled = true;
    actions.push('Stabilizing stereo phase correlation');
  }

  // 3. Gradual AGC / Loudness maintenance toward target LUFS
  if (Math.abs(lufsError) > 1.0) {
    const desiredLimDrive = clamp(next.limiter.driveDb + clamp(lufsError * 0.25, -0.4, 0.4), 0.5, 11.0);
    next.limiter.driveDb = Number(desiredLimDrive.toFixed(2));
    actions.push(`Leveling output toward ${targetLufs.toFixed(1)} LUFS`);
  }
  next.limiter.ceilingDb = targetTpDb;

  const isAdapting = actions.length > 0;
  return {
    nextParams: next,
    status: {
      enabled: true,
      state: isAdapting ? 'adapting' : 'monitoring',
      lastUpdateTimestamp: Date.now(),
      adaptationCount: prevStatus.adaptationCount + (isAdapting ? 1 : 0),
      issues,
      activeAdjustmentSummary: isAdapting
        ? actions.join(' · ')
        : `Balanced on target (${activeLufs.toFixed(1)} LUFS, Corr ${telemetry.correlation.toFixed(2)})`,
      usingFallback: false,
    },
  };
}
