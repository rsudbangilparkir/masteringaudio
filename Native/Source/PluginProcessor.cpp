#include "PluginProcessor.h"
#include "PluginEditor.h"

AIMasteringAudioProcessor::AIMasteringAudioProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      juce::Thread("AIMasterBackgroundAnalyzer"),
      apvts_(*this, nullptr, "AIMasterParams", createParameterLayout())
{
    pGlobalBypass_     = apvts_.getRawParameterValue("globalBypass");
    pEmergencyLimiter_ = apvts_.getRawParameterValue("emergencyLimiter");
    pInputGainDb_      = apvts_.getRawParameterValue("inputGainDb");
    pOutputGainDb_     = apvts_.getRawParameterValue("outputGainDb");
    pAiAdaptive_       = apvts_.getRawParameterValue("aiAdaptive");
    pBroadcastPreset_  = apvts_.getRawParameterValue("broadcastPreset");

    pEqEnabled_        = apvts_.getRawParameterValue("eqEnabled");
    for (size_t i = 0; i < 7; ++i) {
        pEqGain_[i]    = apvts_.getRawParameterValue("eqGain" + juce::String(static_cast<int>(i)));
    }
    pDynEqEnabled_     = apvts_.getRawParameterValue("dynEqEnabled");
    pDynEqLowRange_    = apvts_.getRawParameterValue("dynEqLowRange");
    pDynEqHighRange_   = apvts_.getRawParameterValue("dynEqHighRange");

    pMbEnabled_        = apvts_.getRawParameterValue("mbEnabled");
    pMbLowThresh_      = apvts_.getRawParameterValue("mbLowThresh");
    pMbMidThresh_      = apvts_.getRawParameterValue("mbMidThresh");
    pMbHighThresh_     = apvts_.getRawParameterValue("mbHighThresh");

    pBbEnabled_        = apvts_.getRawParameterValue("bbEnabled");
    pBbThresh_         = apvts_.getRawParameterValue("bbThresh");
    pBbRatio_          = apvts_.getRawParameterValue("bbRatio");

    pGlueEnabled_      = apvts_.getRawParameterValue("glueEnabled");
    pGlueThresh_       = apvts_.getRawParameterValue("glueThresh");
    pGlueMix_          = apvts_.getRawParameterValue("glueMix");

    pExciterEnabled_   = apvts_.getRawParameterValue("exciterEnabled");
    pExciterDrive_     = apvts_.getRawParameterValue("exciterDrive");
    pExciterMix_       = apvts_.getRawParameterValue("exciterMix");

    pImagerEnabled_    = apvts_.getRawParameterValue("imagerEnabled");
    pStereoWidth_      = apvts_.getRawParameterValue("stereoWidth");
    pMonoMakerHz_      = apvts_.getRawParameterValue("monoMakerHz");

    pClipperEnabled_   = apvts_.getRawParameterValue("clipperEnabled");
    pClipperDrive_     = apvts_.getRawParameterValue("clipperDrive");

    pLimiterEnabled_   = apvts_.getRawParameterValue("limiterEnabled");
    pLimiterCeiling_   = apvts_.getRawParameterValue("limiterCeiling");
    pLimiterDrive_     = apvts_.getRawParameterValue("limiterDrive");
    pLimiterLookahead_ = apvts_.getRawParameterValue("limiterLookaheadMs");

    aiController_.reset(readUserSettingsSnapshot());
    startThread(juce::Thread::Priority::low);
}

AIMasteringAudioProcessor::~AIMasteringAudioProcessor() {
    stopThread(1500);
}

juce::AudioProcessorValueTreeState::ParameterLayout AIMasteringAudioProcessor::createParameterLayout() {
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;

    p.push_back(std::make_unique<juce::AudioParameterBool>("globalBypass", "Global Bypass", false));
    p.push_back(std::make_unique<juce::AudioParameterBool>("emergencyLimiter", "Emergency Safety Limiter", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("inputGainDb", "Input Gain", -24.0f, 24.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("outputGainDb", "Output Gain", -12.0f, 12.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterBool>("aiAdaptive", "AI Adaptive Broadcast", true));
    p.push_back(std::make_unique<juce::AudioParameterChoice>(
        "broadcastPreset", "Broadcast Preset",
        juce::StringArray{ "Speech / Podcast", "Radio Broadcast", "Live Music", "Vocal + Music", "Karaoke Streaming", "General Online Streaming" }, 5));

    p.push_back(std::make_unique<juce::AudioParameterBool>("eqEnabled", "Parametric EQ Enabled", true));
    const float defaultEq[7] = { 0.0f, 0.5f, -0.8f, 0.0f, 0.6f, 0.5f, 0.8f };
    for (int i = 0; i < 7; ++i) {
        p.push_back(std::make_unique<juce::AudioParameterFloat>(
            "eqGain" + juce::String(i), "EQ Band " + juce::String(i + 1) + " Gain", -12.0f, 12.0f, defaultEq[i]));
    }

    p.push_back(std::make_unique<juce::AudioParameterBool>("dynEqEnabled", "Dynamic EQ Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("dynEqLowRange", "DynEQ Low-Mid Range", -9.0f, 0.0f, -2.5f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("dynEqHighRange", "DynEQ High-Mid Range", -9.0f, 0.0f, -2.5f));

    p.push_back(std::make_unique<juce::AudioParameterBool>("mbEnabled", "Multiband Comp Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("mbLowThresh", "MB Low Thresh", -40.0f, 0.0f, -20.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("mbMidThresh", "MB Mid Thresh", -40.0f, 0.0f, -18.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("mbHighThresh", "MB High Thresh", -40.0f, 0.0f, -21.0f));

    p.push_back(std::make_unique<juce::AudioParameterBool>("bbEnabled", "Broadband Comp Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("bbThresh", "Broadband Thresh", -40.0f, 0.0f, -19.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("bbRatio", "Broadband Ratio", 1.0f, 8.0f, 1.8f));

    p.push_back(std::make_unique<juce::AudioParameterBool>("glueEnabled", "Glue Comp Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("glueThresh", "Glue Thresh", -36.0f, 0.0f, -16.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("glueMix", "Glue Mix", 0.0f, 1.0f, 0.85f));

    p.push_back(std::make_unique<juce::AudioParameterBool>("exciterEnabled", "Exciter Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("exciterDrive", "Exciter Drive", 0.0f, 1.0f, 0.22f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("exciterMix", "Exciter Mix", 0.0f, 1.0f, 0.20f));

    p.push_back(std::make_unique<juce::AudioParameterBool>("imagerEnabled", "Stereo Imager Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("stereoWidth", "Stereo Width", 0.0f, 2.0f, 1.05f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("monoMakerHz", "Mono Maker Hz", 20.0f, 250.0f, 95.0f));

    p.push_back(std::make_unique<juce::AudioParameterBool>("clipperEnabled", "Soft Clipper Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("clipperDrive", "Soft Clipper Drive", 0.0f, 12.0f, 0.8f));

    p.push_back(std::make_unique<juce::AudioParameterBool>("limiterEnabled", "Lookahead Limiter Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("limiterCeiling", "Limiter Ceiling", -6.0f, -0.1f, -1.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("limiterDrive", "Limiter Drive", 0.0f, 18.0f, 1.5f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("limiterLookaheadMs", "Limiter Lookahead ms", 0.0f, 10.0f, 3.0f));

    return { p.begin(), p.end() };
}

void AIMasteringAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    currentSampleRate_.store(sampleRate, std::memory_order_release);
    currentBlockSize_.store(samplesPerBlock, std::memory_order_release);

    dspChain_.prepare(sampleRate, std::max(64, samplesPerBlock));
    inputAnalyzer_.prepare(sampleRate);
    outputAnalyzer_.prepare(sampleRate);

    const auto s = readUserSettingsSnapshot();
    dspChain_.setParameters(s);
    aiController_.reset(s);

    const int lat = dspChain_.getLatencySamples();
    lastLatencySamples_.store(lat, std::memory_order_release);
    setLatencySamples(lat);
}

void AIMasteringAudioProcessor::releaseResources() {
    dspChain_.reset();
    inputAnalyzer_.reset();
    outputAnalyzer_.reset();
}

bool AIMasteringAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    const auto& inSet = layouts.getMainInputChannelSet();
    const auto& outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo()) {
        return false;
    }
    return inSet == outSet;
}

ai_master::MasteringChainSettings AIMasteringAudioProcessor::readUserSettingsSnapshot() const noexcept {
    ai_master::MasteringChainSettings s;
    s.globalBypass = pGlobalBypass_->load(std::memory_order_relaxed) >= 0.5f;
    s.inputGainDb  = pInputGainDb_->load(std::memory_order_relaxed);
    s.outputGainDb = pOutputGainDb_->load(std::memory_order_relaxed);

    s.eq.enabled = pEqEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    for (size_t i = 0; i < 7; ++i) {
        s.eq.bands[i].gainDb = pEqGain_[i]->load(std::memory_order_relaxed);
    }

    s.dynamicEq.enabled = pDynEqEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.dynamicEq.lowMid.rangeDb = pDynEqLowRange_->load(std::memory_order_relaxed);
    s.dynamicEq.highMid.rangeDb = pDynEqHighRange_->load(std::memory_order_relaxed);

    s.multiband.enabled = pMbEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.multiband.low.thresholdDb = pMbLowThresh_->load(std::memory_order_relaxed);
    s.multiband.mid.thresholdDb = pMbMidThresh_->load(std::memory_order_relaxed);
    s.multiband.high.thresholdDb = pMbHighThresh_->load(std::memory_order_relaxed);

    s.broadband.enabled = pBbEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.broadband.thresholdDb = pBbThresh_->load(std::memory_order_relaxed);
    s.broadband.ratio = pBbRatio_->load(std::memory_order_relaxed);

    s.glue.enabled = pGlueEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.glue.thresholdDb = pGlueThresh_->load(std::memory_order_relaxed);
    s.glue.mix = pGlueMix_->load(std::memory_order_relaxed);

    s.exciter.enabled = pExciterEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.exciter.drive = pExciterDrive_->load(std::memory_order_relaxed);
    s.exciter.mix = pExciterMix_->load(std::memory_order_relaxed);

    s.imager.enabled = pImagerEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.imager.stereoWidth = pStereoWidth_->load(std::memory_order_relaxed);
    s.imager.monoMakerHz = pMonoMakerHz_->load(std::memory_order_relaxed);

    s.clipper.enabled = pClipperEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.clipper.driveDb = pClipperDrive_->load(std::memory_order_relaxed);

    s.limiter.enabled = pLimiterEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.limiter.ceilingDb = pLimiterCeiling_->load(std::memory_order_relaxed);
    s.limiter.driveDb = pLimiterDrive_->load(std::memory_order_relaxed);
    s.limiter.lookaheadMs = pLimiterLookahead_->load(std::memory_order_relaxed);
    s.limiter.emergencyLimiter = pEmergencyLimiter_->load(std::memory_order_relaxed) >= 0.5f;
    return s;
}

// ============================================================================
// REAL-TIME AUDIO CALLBACK: Zero heap allocations, zero locks, zero I/O, zero blocking AI
// ============================================================================
void AIMasteringAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();
    if (numSamples <= 0 || numChannels <= 0) return;

    float* chL = buffer.getWritePointer(0);
    float* chR = (numChannels > 1) ? buffer.getWritePointer(1) : nullptr;

    // 1. Push input samples to lock-free input analyzer FIFO
    inputAnalyzer_.pushFromAudioThread(chL, chR, numSamples);

    // 2. Read user parameters via pre-bound atomics & merge AI adaptive overrides lock-free
    ai_master::MasteringChainSettings active = readUserSettingsSnapshot();
    const bool aiEnabled = pAiAdaptive_->load(std::memory_order_relaxed) >= 0.5f;
    if (aiEnabled) {
        const uint64_t ver = aiController_.getSettingsVersion();
        if (ver > 0) {
            const auto aiSettings = aiController_.getPublishedSettings();
            // Respect user's explicit bypass/emergency flags while applying AI DSP adjustments
            active.eq.bands = aiSettings.eq.bands;
            active.dynamicEq = aiSettings.dynamicEq;
            active.multiband = aiSettings.multiband;
            active.broadband = aiSettings.broadband;
            active.glue = aiSettings.glue;
            active.exciter = aiSettings.exciter;
            active.imager.stereoWidth = aiSettings.imager.stereoWidth;
            active.imager.monoMakerHz = aiSettings.imager.monoMakerHz;
            active.limiter.driveDb = aiSettings.limiter.driveDb;
            active.outputGainDb = aiSettings.outputGainDb;
            lastAppliedAiVersion_ = ver;
        }
    }

    dspChain_.setParameters(active);

    // 3. Process entire 11-stage DSP mastering pipeline in-place (zero allocation)
    dspChain_.process(chL, chR, numSamples);

    // Clear any extra auxiliary channels beyond stereo
    for (int ch = 2; ch < numChannels; ++ch) {
        buffer.clear(ch, 0, numSamples);
    }

    // 4. Push processed audio to lock-free output analyzer FIFO
    outputAnalyzer_.pushFromAudioThread(chL, chR, numSamples);

    // 5. Publish DSP GR meters lock-free to GUI
    const int cur = meterIdx_.load(std::memory_order_relaxed);
    const int next = 1 - cur;
    meterBuffers_[next] = dspChain_.getMeters();
    meterIdx_.store(next, std::memory_order_release);
}

// Dedicated low-priority background thread for FFT, BS.1770 LUFS, and AI Adaptive Engine
void AIMasteringAudioProcessor::run() {
    while (!threadShouldExit()) {
        inputAnalyzer_.processPendingAnalysis();
        const bool hadOutput = outputAnalyzer_.processPendingAnalysis();

        const bool aiOn = pAiAdaptive_->load(std::memory_order_relaxed) >= 0.5f;
        const int presetIdx = static_cast<int>(std::lround(pBroadcastPreset_->load(std::memory_order_relaxed)));

        aiController_.setEnabled(aiOn);
        aiController_.setTargetConfig(ai_master::getBroadcastTargetForPreset(
            static_cast<ai_master::BroadcastModePreset>(std::clamp(presetIdx, 0, 5))));

        if (hadOutput) {
            const auto outSnap = outputAnalyzer_.getLatestSnapshot();
            const auto userBase = readUserSettingsSnapshot();
            aiController_.step(outSnap, userBase);

            const juce::ScopedLock sl(aiUiLock_);
            cachedAiStatus_ = aiController_.getStatus();
        } else {
            const juce::ScopedLock sl(aiUiLock_);
            cachedAiStatus_ = aiController_.getStatus();
        }

        // Update latency if lookahead changed significantly (outside audio callback)
        const int desiredLat = dspChain_.getLatencySamples();
        if (desiredLat != lastLatencySamples_.load(std::memory_order_relaxed)) {
            lastLatencySamples_.store(desiredLat, std::memory_order_release);
            setLatencySamples(desiredLat);
        }

        wait(90);
    }
}

ai_master::ChainMeterSnapshot AIMasteringAudioProcessor::getChainMeters() const noexcept {
    return meterBuffers_[meterIdx_.load(std::memory_order_acquire)];
}

ai_master::AdaptiveControllerStatus AIMasteringAudioProcessor::getAiStatus() const noexcept {
    const juce::ScopedLock sl(aiUiLock_);
    return cachedAiStatus_;
}

bool AIMasteringAudioProcessor::loadOnnxModelFile(const juce::File& file) {
    const bool ok = aiController_.loadOnnxModel(file.getFullPathName().toStdString());
    const juce::ScopedLock sl(aiUiLock_);
    cachedAiStatus_ = aiController_.getStatus();
    return ok;
}

void AIMasteringAudioProcessor::applyBroadcastPreset(int presetIndex) {
    currentProgram_ = std::clamp(presetIndex, 0, 5);
    if (auto* p = apvts_.getParameter("broadcastPreset")) {
        p->setValueNotifyingHost(static_cast<float>(currentProgram_) / 5.0f);
    }
    const auto target = ai_master::getBroadcastTargetForPreset(
        static_cast<ai_master::BroadcastModePreset>(currentProgram_));

    auto setParam = [&](const char* id, float plainVal) {
        if (auto* param = apvts_.getParameter(id)) {
            param->setValueNotifyingHost(param->convertTo0to1(plainVal));
        }
    };

    setParam("limiterCeiling", target.targetCeilingDb);
    setParam("stereoWidth", target.targetStereoWidth);
    setParam("monoMakerHz", target.monoMakerHz);
}

void AIMasteringAudioProcessor::setCurrentProgram(int index) {
    applyBroadcastPreset(index);
}

const juce::String AIMasteringAudioProcessor::getProgramName(int index) {
    static const char* kNames[6] = {
        "Speech / Podcast", "Radio Broadcast", "Live Music",
        "Vocal + Music", "Karaoke Streaming", "General Online Streaming"
    };
    return kNames[std::clamp(index, 0, 5)];
}

void AIMasteringAudioProcessor::getStateInformation(juce::MemoryBlock& destData) {
    auto state = apvts_.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    copyXmlToBinary(*xml, destData);
}

void AIMasteringAudioProcessor::setStateInformation(const void* data, int sizeInBytes) {
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState && xmlState->hasTagName(apvts_.state.getType())) {
        apvts_.replaceState(juce::ValueTree::fromXml(*xmlState));
    }
}

juce::AudioProcessorEditor* AIMasteringAudioProcessor::createEditor() {
    return new AIMasteringAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new AIMasteringAudioProcessor();
}
