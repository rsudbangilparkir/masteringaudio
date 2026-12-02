import {
  MasteringChainParams,
  TargetProfile,
  TrackAnalysisReport,
} from '../types/mastering';

// ============================================================================
// ONNX Model Integration Interface (Phase 1 -> Phase 2 Future Model Hook)
// ============================================================================
// No trained ONNX weights are shipped in Phase 1. Both the browser engine
// (TypeScript) and the JUCE VST3 C++ plugin (IMasteringInferenceEngine.h)
// program against this identical feature-tensor / parameter-tensor contract
// so a trained mastering neural network (.onnx) can be dropped in later
// without rewriting UI, DSP, or host automation.

export const ONNX_FEATURE_VECTOR_SIZE = 24;
export const ONNX_PARAM_VECTOR_SIZE = 32;

export interface MasteringModelInputTensor {
  // Normalized 24-float feature vector matching JUCE C++ OnnxRuntimeEngine
  features: Float32Array; // length 24
  featureNames: string[];
  targetLufs: number;
  maxTruePeakDb: number;
}

export interface MasteringModelOutputTensor {
  // Normalized 32-float DSP prediction vector
  parameters: Float32Array; // length 32
  predictedStyleLogits?: Float32Array;
}

export interface IMasteringModelBackend {
  readonly id: 'rule_based_baseline_v1' | 'onnx_runtime_future';
  readonly displayName: string;
  readonly isModelLoaded: boolean;
  readonly modelUri?: string;

  predictChain(
    analysis: TrackAnalysisReport,
    target: TargetProfile
  ): Promise<{
    params: MasteringChainParams;
    inputTensor: MasteringModelInputTensor;
    notes: string;
  }>;
}

export function extractModelInputTensor(
  analysis: TrackAnalysisReport,
  target: TargetProfile
): MasteringModelInputTensor {
  const s = analysis.spectrum;
  const featureNames = [
    'integrated_lufs_norm',
    'lra_norm',
    'true_peak_norm',
    'rms_norm',
    'crest_factor_norm',
    'stereo_correlation',
    'mid_side_ratio',
    'sub_20_60_db',
    'bass_60_140_db',
    'low_mid_140_350_db',
    'mid_350_1200_db',
    'presence_1200_4000_db',
    'brilliance_4k_10k_db',
    'air_10k_20k_db',
    'spectral_centroid_log',
    'spectral_tilt_db_oct',
    'onset_transient_density',
    'target_lufs_norm',
    'target_tp_norm',
    'lufs_delta_needed',
    'bass_to_lowmid_ratio',
    'presence_to_mid_ratio',
    'air_to_mid_ratio',
    'style_confidence',
  ];

  const features = new Float32Array([
    (analysis.integratedLufs + 36) / 36,
    analysis.lraLu / 20,
    (analysis.truePeakDb + 24) / 24,
    (analysis.rmsDb + 36) / 36,
    analysis.crestFactorDb / 24,
    analysis.stereoCorrelation,
    Math.min(2, s.midSideRatio) / 2,
    (s.subEnergyDb + 60) / 60,
    (s.bassEnergyDb + 60) / 60,
    (s.lowMidEnergyDb + 60) / 60,
    (s.midEnergyDb + 60) / 60,
    (s.presenceEnergyDb + 60) / 60,
    (s.brillianceDb + 60) / 60,
    (s.airEnergyDb + 60) / 60,
    Math.log10(Math.max(20, s.spectralCentroidHz)) / 4.3,
    (s.spectralTiltDbPerOct + 6) / 12,
    s.onsetTransientDensity,
    (target.targetLufs + 36) / 36,
    (target.maxTruePeakDb + 6) / 6,
    (target.targetLufs - analysis.integratedLufs) / 24,
    (s.bassEnergyDb - s.lowMidEnergyDb) / 12,
    (s.presenceEnergyDb - s.midEnergyDb) / 12,
    (s.airEnergyDb - s.midEnergyDb) / 18,
    analysis.styleConfidence,
  ]);

  return {
    features,
    featureNames,
    targetLufs: target.targetLufs,
    maxTruePeakDb: target.maxTruePeakDb,
  };
}

// Stub adapter documenting how onnxruntime-web would plug into Phase 2
export class OnnxRuntimeFutureBackend implements IMasteringModelBackend {
  readonly id = 'onnx_runtime_future' as const;
  readonly displayName = 'ONNX Runtime Web (No .onnx Model Supplied)';
  readonly isModelLoaded = false;
  readonly modelUri?: string;

  constructor(modelUri?: string) {
    this.modelUri = modelUri;
  }

  async predictChain(): Promise<never> {
    throw new Error(
      'No trained ONNX model file is supplied in Phase 1. Switch to Rule-Based Adaptive Baseline v1 or attach a trained mastering_model.onnx conforming to MasteringModelInputTensor[24] -> MasteringModelOutputTensor[32].'
    );
  }
}
