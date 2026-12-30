#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "DSP/PitchFrameFreshness.h"
#include "DSP/StereoAnalysis.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace
{
void logStateCheckpoint(const char* label, const juce::ValueTree& tree)
{
    const bool hasPreset = tree.hasProperty("presetName");
    const auto preset = tree.getProperty("presetName");
    const char* presetType = !hasPreset ? "missing"
        : (preset.isString() ? "string" : "non-string");

    std::cerr << "[STATE-DIAG] " << label
              << " root=" << tree.getType().toString().toStdString()
              << " presetName.present=" << (hasPreset ? "true" : "false")
              << " presetName.type=" << presetType
              << " presetName.value=" << (hasPreset ? preset.toString().toStdString() : "<missing>")
              << " stateVersion=" << tree.getProperty("stateVersion", -1).toString().toStdString()
              << " children=" << tree.getNumChildren()
              << std::endl;
}
}

AJERRYAudioProcessor::AJERRYAudioProcessor()
    : AudioProcessor(BusesProperties()
#if ! JucePlugin_IsMidiEffect
#if ! JucePlugin_IsSynth
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
#endif
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)
#endif
      ),
      parameters(*this, nullptr, "AJERRY_PARAMETERS", AjerryParameters::createLayout())
{
    spotAmountParameter = parameters.getRawParameterValue(AjerryParameters::spotAmount);
    spotSpeedParameter = parameters.getRawParameterValue(AjerryParameters::spotSpeed);
    spotKeyParameter = parameters.getRawParameterValue(AjerryParameters::spotKey);
    spotScaleParameter = parameters.getRawParameterValue(AjerryParameters::spotScale);
    spotBypassParameter = parameters.getRawParameterValue(AjerryParameters::spotBypass);
    eqHighPassParameter = parameters.getRawParameterValue(AjerryParameters::eqHighPass);
    eqLowPassParameter = parameters.getRawParameterValue(AjerryParameters::eqLowPass);
    gateThresholdParameter = parameters.getRawParameterValue(AjerryParameters::gateThreshold);
    gateRangeParameter = parameters.getRawParameterValue(AjerryParameters::gateRange);
    gateBypassParameter = parameters.getRawParameterValue(AjerryParameters::gateBypass);
    eqBypassParameter = parameters.getRawParameterValue(AjerryParameters::eqBypass);
    compThresholdParameter = parameters.getRawParameterValue(AjerryParameters::compThreshold);
    compRatioParameter = parameters.getRawParameterValue(AjerryParameters::compRatio);
    compGainParameter = parameters.getRawParameterValue(AjerryParameters::compGain);
    compBypassParameter = parameters.getRawParameterValue(AjerryParameters::compBypass);
    softenAmountParameter = parameters.getRawParameterValue(AjerryParameters::softenAmount);
    softenModeParameter = parameters.getRawParameterValue(AjerryParameters::softenMode);
    softenBypassParameter = parameters.getRawParameterValue(AjerryParameters::softenBypass);
    delayTimeParameter = parameters.getRawParameterValue(AjerryParameters::delayTime);
    delayAmountParameter = parameters.getRawParameterValue(AjerryParameters::delayAmount);
    delayBypassParameter = parameters.getRawParameterValue(AjerryParameters::delayBypass);
    doublerMixParameter = parameters.getRawParameterValue(AjerryParameters::doublerMix);
    doublerModeParameter = parameters.getRawParameterValue(AjerryParameters::doublerMode);
    doublerBypassParameter = parameters.getRawParameterValue(AjerryParameters::doublerBypass);
    reverbRoomParameter = parameters.getRawParameterValue(AjerryParameters::reverbRoom);
    reverbAmountParameter = parameters.getRawParameterValue(AjerryParameters::reverbAmount);
    reverbBypassParameter = parameters.getRawParameterValue(AjerryParameters::reverbBypass);

    constexpr const char* bandNames[4] { "low", "lowmid", "mid", "high" };
    constexpr const char* suffixes[3] { ".gain", ".freq", ".q" };
    for (int band = 0; band < 4; ++band)
        for (int parameter = 0; parameter < 3; ++parameter)
        {
            const juce::String id = juce::String("eq.") + bandNames[band] + suffixes[parameter];
            eqBandParameters[band][parameter] = parameters.getRawParameterValue(id);
        }
}

bool AJERRYAudioProcessor::applyDetectedSpotKeyAndScale()
{
    if (!spotCandidateKeyValid.load(std::memory_order_acquire))
        return false;

    const int candidateKey = spotCandidateKey.load(std::memory_order_relaxed);
    const int candidateScale = spotCandidateScale.load(std::memory_order_relaxed);
    if (candidateKey < 0 || candidateKey > 11 || candidateScale < 0 || candidateScale > 1)
        return false;

    auto* keyParameter = dynamic_cast<juce::AudioParameterChoice*>(
        parameters.getParameter(AjerryParameters::spotKey));
    auto* scaleParameter = dynamic_cast<juce::AudioParameterChoice*>(
        parameters.getParameter(AjerryParameters::spotScale));
    auto* lockParameter = parameters.getParameter(AjerryParameters::spotLock);
    if (keyParameter == nullptr || scaleParameter == nullptr || lockParameter == nullptr)
        return false;

    // Drop the lock before changing either constraint. This also makes a
    // repeated transfer safe when a previous key was already locked.
    lockParameter->setValueNotifyingHost(0.0f);
    keyParameter->setValueNotifyingHost(keyParameter->getNormalisableRange().convertTo0to1(
        static_cast<float>(candidateKey)));
    scaleParameter->setValueNotifyingHost(scaleParameter->getNormalisableRange().convertTo0to1(
        static_cast<float>(candidateScale)));
    lockParameter->setValueNotifyingHost(1.0f);
    return true;
}

void AJERRYAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    activeSampleRate = juce::jmax(1.0, sampleRate);
    transportTracker.reset();
    mpmAudioSamplePosition = 0;
    mpmStereoPolarity = 1;
    // Re-prepare can follow a device/sample-rate change. Stop the consumer
    // before changing its analysis epoch and clearing its SPSC queue.
    mpmWorker.stop();
    mpmWorker.setSampleRate(activeSampleRate);
    mpmWorker.resetSession();
    mpmWorker.start();
    gateWorker.stop();
    gateWorker.resetSession();
    gateWorker.start();
    eqListenWorker.stop();
    eqListenWorker.setSampleRate(activeSampleRate);
    eqListenWorker.resetSession();
    eqListenWorker.start();
    // AJERRY is a studio-first vocal processor: prepare SPOT for the full
    // 45 Hz Extended range on every session. Its fixed latency is reported
    // once here so the DAW can compensate the complete studio processing path.
    spotProEngine.prepare(activeSampleRate, samplesPerBlock, 45.0);

    setLatencySamples(spotProEngine.getLatencySamples());
    const int delayCapacity = juce::jmax(2, static_cast<int>(std::ceil(activeSampleRate)) + samplesPerBlock + 1);
    delayBuffer.setSize(2, delayCapacity, false, true, true);
    delayBuffer.clear();
    delayWritePosition = 0;
    delaySamplesSmoothed = static_cast<float>(activeSampleRate * 0.300);
    const int doublerCapacity = juce::jmax(2, static_cast<int>(std::ceil(activeSampleRate * 0.080)) + samplesPerBlock + 1);
    doublerBuffer.setSize(2, doublerCapacity, false, true, true);
    doublerBuffer.clear();
    doublerWritePosition = 0;
    reverbProcessor.reset();
    const float eqInitialMaximum = static_cast<float>(juce::jmax(20.0, activeSampleRate * 0.45));
    eqHighPassSmoothed = juce::jlimit(20.0f, eqInitialMaximum,
        eqHighPassParameter != nullptr
            ? eqHighPassParameter->load(std::memory_order_relaxed) : 80.0f);
    eqLowPassSmoothed = juce::jlimit(20.0f, eqInitialMaximum,
        eqLowPassParameter != nullptr
            ? eqLowPassParameter->load(std::memory_order_relaxed) : 16000.0f);
    for (int band = 0; band < 4; ++band)
    {
        eqGainSmoothed[static_cast<size_t>(band)] = eqBandParameters[band][0] != nullptr
            ? eqBandParameters[band][0]->load(std::memory_order_relaxed) : 0.0f;
        eqFrequencySmoothed[static_cast<size_t>(band)] = eqBandParameters[band][1] != nullptr
            ? eqBandParameters[band][1]->load(std::memory_order_relaxed) : 1000.0f;
        eqQSmoothed[static_cast<size_t>(band)] = eqBandParameters[band][2] != nullptr
            ? eqBandParameters[band][2]->load(std::memory_order_relaxed) : 0.8f;
    }
    for (int channel = 0; channel < 2; ++channel)
    {
        eqHighPassFilters[channel].reset();
        eqLowPassFilters[channel].reset();
        softenHighPassFilters[channel].reset();
        softenHighPassFilters[channel].setCoefficients(
            juce::IIRCoefficients::makeHighPass(activeSampleRate,
                juce::jmin(5600.0, activeSampleRate * 0.40), 0.707));
        for (int band = 0; band < 4; ++band)
            eqPeakFilters[band][channel].reset();
    }
    gateThresholdSmoothed.reset(activeSampleRate, 0.010);
    gateRangeSmoothed.reset(activeSampleRate, 0.010);
    compThresholdSmoothed.reset(activeSampleRate, 0.010);
    compRatioSmoothed.reset(activeSampleRate, 0.010);
    softenAmountSmoothed.reset(activeSampleRate, 0.010);
    gateThresholdSmoothed.setCurrentAndTargetValue(gateThresholdParameter != nullptr
        ? gateThresholdParameter->load(std::memory_order_relaxed) : 0.0f);
    gateRangeSmoothed.setCurrentAndTargetValue(gateRangeParameter != nullptr
        ? gateRangeParameter->load(std::memory_order_relaxed) : -30.0f);
    compThresholdSmoothed.setCurrentAndTargetValue(compThresholdParameter != nullptr
        ? compThresholdParameter->load(std::memory_order_relaxed) : -18.0f);
    compRatioSmoothed.setCurrentAndTargetValue(compRatioParameter != nullptr
        ? compRatioParameter->load(std::memory_order_relaxed) : 4.0f);
    softenAmountSmoothed.setCurrentAndTargetValue(softenAmountParameter != nullptr
        ? softenAmountParameter->load(std::memory_order_relaxed) * 0.01f : 0.5f);
    gateEnvelope = 0.0f;
    gateGain = 1.0f;
    gateHoldSamplesRemaining = 0;
    softenEnvelope[0] = softenEnvelope[1] = 0.0f;
    softenBroadbandEnvelope[0] = softenBroadbandEnvelope[1] = 0.0f;
    doublerLfoPhase = 0.0f;
    gateListenEnabled.store(false, std::memory_order_relaxed);
    gateListenResetRequested.store(false, std::memory_order_relaxed);
    gateAnalysisComplete.store(false, std::memory_order_relaxed);
    gateCurrentlyOpen.store(true, std::memory_order_relaxed);
    gateSuggestedThresholdDb.store(0.0f, std::memory_order_relaxed);
    gateSuggestedRangeDb.store(-30.0f, std::memory_order_relaxed);
    gateNoiseFloorDb.store(-120.0f, std::memory_order_relaxed);
    gateListenSamplesCaptured.store(0, std::memory_order_relaxed);
    eqListenEnabled.store(false, std::memory_order_relaxed);
    eqListenResetRequested.store(false, std::memory_order_relaxed);
    eqAnalysisComplete.store(false, std::memory_order_relaxed);
    eqListenSamplesCaptured.store(0, std::memory_order_relaxed);
    analysisTelemetryEnabled.store(false, std::memory_order_relaxed);
    eqSuggestedHighPassHz.store(80.0f, std::memory_order_relaxed);
    eqSuggestedLowPassHz.store(16000.0f, std::memory_order_relaxed);
    eqCaptureSession = 0;
    eqCaptureInProgress = false;
    eqCaptureSubmitted = false;
    gateListenFrameSumSquares = 0.0;
    gateListenFramePeak = 0.0f;
    gateListenFrameSamples = 0;
    gateCaptureSession = 0;
    gateCaptureInProgress = false;
    gateCaptureSubmitted = false;
    eqLearningPosition.store(0.25f, std::memory_order_relaxed);
    softenLearningPosition.store(0.25f, std::memory_order_relaxed);
    doublerLearningPosition.store(0.25f, std::memory_order_relaxed);
    compressorEnvelopeDb = -120.0f;
    compressorPeakEnvelopeDb = -120.0f;
    compressorGain = 1.0f;
    compressorPeakGain = 1.0f;
    compressorMakeupSmoothed = juce::Decibels::decibelsToGain(
        compGainParameter != nullptr ? compGainParameter->load(std::memory_order_relaxed) : 4.0f);
    delayWetSmoothed = (delayAmountParameter != nullptr
        ? delayAmountParameter->load(std::memory_order_relaxed) : 30.0f) * 0.01f;
    doublerWetSmoothed = (doublerMixParameter != nullptr
        ? doublerMixParameter->load(std::memory_order_relaxed) : 60.0f) * 0.01f;
    reverbWetSmoothed = (reverbAmountParameter != nullptr
        ? reverbAmountParameter->load(std::memory_order_relaxed) : 40.0f) * 0.01f;
    reverbRoomSizeSmoothed = 0.68f;
    reverbDampingSmoothed = 0.50f;
    gainReductionDb.store(0.0f, std::memory_order_relaxed);
    inputPeakLinear.store(0.0f, std::memory_order_relaxed);
    outputPeakLinear.store(0.0f, std::memory_order_relaxed);
    inputSignalPresent.store(false, std::memory_order_relaxed);
    detectedBpm.store(0.0f, std::memory_order_relaxed);
    spotListenEnabled.store(false, std::memory_order_relaxed);
    spotAnalysisResetRequested.store(false, std::memory_order_relaxed);
    spotAnalysisLocked.store(false, std::memory_order_relaxed);
    spotSamplesCaptured = 0;
    beatConfidence.store(0.0f, std::memory_order_relaxed);
    spotCaptureSession = 0;
    spotCaptureInProgress = false;
    spotCaptureSubmitted = false;
    hasCompletedSpotAnalysis = false;
    mpmWorker.clearKeyCandidate();
    spotCandidateKey.store(-1, std::memory_order_relaxed);
    spotCandidateScale.store(0, std::memory_order_relaxed);
    spotKeyConfidence.store(0.0f, std::memory_order_relaxed);
    spotCandidateKeyValid.store(false, std::memory_order_relaxed);
}

void AJERRYAudioProcessor::releaseResources()
{
    mpmWorker.stop();
    // No processBlock callback is active during release. Reset the MPM worker
    // generation and discard any partial BPM/key capture before the next prepare.
    mpmWorker.resetSession();
    spotListenEnabled.store(false, std::memory_order_release);
    spotAnalysisResetRequested.store(false, std::memory_order_release);
    spotAnalysisLocked.store(false, std::memory_order_release);
    spotSamplesCaptured = 0;
    spotCaptureInProgress = false;
    spotCaptureSubmitted = false;
    hasCompletedSpotAnalysis = false;
    detectedBpm.store(0.0f, std::memory_order_release);
    beatConfidence.store(0.0f, std::memory_order_release);
    spotPitchHz.store(0.0f, std::memory_order_release);
    spotPitchClarity.store(0.0f, std::memory_order_release);
    spotCandidateKey.store(-1, std::memory_order_relaxed);
    spotCandidateScale.store(0, std::memory_order_relaxed);
    spotKeyConfidence.store(0.0f, std::memory_order_relaxed);
    spotCandidateKeyValid.store(false, std::memory_order_release);
    gateWorker.stop();
    // releaseResources is called after the host has stopped audio processing.
    // Invalidate GATE's queued generation and clear its visible capture state so
    // a released/reloaded processor cannot retain a stale LISTEN session.
    gateWorker.resetSession();
    gateListenEnabled.store(false, std::memory_order_release);
    gateListenResetRequested.store(false, std::memory_order_release);
    gateAnalysisComplete.store(false, std::memory_order_release);
    gateCurrentlyOpen.store(true, std::memory_order_release);
    gateSuggestedThresholdDb.store(0.0f, std::memory_order_release);
    gateSuggestedRangeDb.store(-30.0f, std::memory_order_release);
    gateNoiseFloorDb.store(-120.0f, std::memory_order_release);
    gateListenSamplesCaptured.store(0, std::memory_order_release);
    gateCaptureInProgress = false;
    gateCaptureSubmitted = false;
    gateListenFrameSumSquares = 0.0;
    gateListenFramePeak = 0.0f;
    gateListenFrameSamples = 0;
    eqListenWorker.stop();
    eqListenWorker.resetSession();
    eqListenEnabled.store(false, std::memory_order_release);
    eqListenResetRequested.store(false, std::memory_order_release);
    eqAnalysisComplete.store(false, std::memory_order_release);
    eqListenSamplesCaptured.store(0, std::memory_order_release);
    eqSuggestedHighPassHz.store(80.0f, std::memory_order_release);
    eqSuggestedLowPassHz.store(16000.0f, std::memory_order_release);
    analysisTelemetryEnabled.store(false, std::memory_order_release);
    eqCaptureInProgress = false;
    eqCaptureSubmitted = false;
    inputPeakLinear.store(0.0f, std::memory_order_relaxed);
    outputPeakLinear.store(0.0f, std::memory_order_relaxed);
}

bool AJERRYAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    if (output != juce::AudioChannelSet::mono() && output != juce::AudioChannelSet::stereo())
        return false;

#if ! JucePlugin_IsSynth
    if (output != layouts.getMainInputChannelSet())
        return false;
#endif
    return true;
}

void AJERRYAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    float inputPeak = 0.0f;
    const int inputChannels = getTotalNumInputChannels();
    const int outputChannels = getTotalNumOutputChannels();
    const int samples = buffer.getNumSamples();

    // Read host transport only from processBlock. The tracker handles
    // stop/start, loop changes, seeks, and loss of previously valid timing.
    bool transportDiscontinuity = false;
    if (auto* playHead = getPlayHead())
    {
        const auto position = playHead->getPosition();
        if (position.hasValue())
        {
            const auto samplePosition = position->getTimeInSamples();
            transportDiscontinuity = transportTracker.observe(
                position->getIsPlaying(), position->getIsLooping(),
                samplePosition.hasValue(),
                samplePosition.hasValue() ? *samplePosition : 0,
                samples);
        }
        else
        {
            transportDiscontinuity = transportTracker.observeUnavailable();
        }
    }
    else
    {
        transportDiscontinuity = transportTracker.observeUnavailable();
    }

    if (transportDiscontinuity)
    {
        // The worker is live here: advance its epoch without writing its
        // sequence-protected pitch tuple from the audio-thread producer.
        mpmWorker.invalidateSession();
        mpmAudioSamplePosition = 0;
        mpmStereoPolarity = 1;
        spotListenEnabled.store(false, std::memory_order_release);
        spotAnalysisResetRequested.store(false, std::memory_order_release);
        spotSamplesCaptured = 0;
        spotCaptureInProgress = false;
        spotCaptureSubmitted = false;
        spotAnalysisLocked.store(hasCompletedSpotAnalysis, std::memory_order_release);
        spotCandidateKey.store(-1, std::memory_order_relaxed);
        spotCandidateScale.store(0, std::memory_order_relaxed);
        spotKeyConfidence.store(0.0f, std::memory_order_relaxed);
        spotCandidateKeyValid.store(false, std::memory_order_release);

        const bool gateWasCapturing = gateCaptureInProgress || gateCaptureSubmitted;
        eqListenWorker.resetSession();
        eqListenEnabled.store(false, std::memory_order_release);
        eqListenResetRequested.store(false, std::memory_order_release);
        eqCaptureInProgress = false;
        eqCaptureSubmitted = false;
        eqListenSamplesCaptured.store(0, std::memory_order_release);
        eqAnalysisComplete.store(false, std::memory_order_release);
        gateWorker.resetSession();
        gateListenEnabled.store(false, std::memory_order_release);
        gateListenResetRequested.store(false, std::memory_order_release);
        gateCaptureInProgress = false;
        gateCaptureSubmitted = false;
        gateListenSamplesCaptured.store(0, std::memory_order_release);
        gateListenFrameSumSquares = 0.0;
        gateListenFramePeak = 0.0f;
        gateListenFrameSamples = 0;
        if (gateWasCapturing)
            gateAnalysisComplete.store(false, std::memory_order_release);

        // Flush time-based DSP history at the same transport boundary as
        // analysis state. This prevents pre-seek grains, delay taps, or
        // reverb tails from being replayed at the new timeline position.
        spotProEngine.reset();
        delayBuffer.clear();
        delayWritePosition = 0;
        delaySamplesSmoothed = static_cast<float>(activeSampleRate * 0.300);
        doublerBuffer.clear();
        doublerWritePosition = 0;
        doublerLfoPhase = 0.0f;
        reverbProcessor.reset();
        gateEnvelope = 0.0f;
        gateGain = 1.0f;
        gateHoldSamplesRemaining = 0;
        softenEnvelope[0] = softenEnvelope[1] = 0.0f;
        softenBroadbandEnvelope[0] = softenBroadbandEnvelope[1] = 0.0f;
        compressorEnvelopeDb = -120.0f;
        compressorPeakEnvelopeDb = -120.0f;
        compressorGain = 1.0f;
        compressorPeakGain = 1.0f;
        gainReductionDb.store(0.0f, std::memory_order_relaxed);
        for (int channel = 0; channel < 2; ++channel)
        {
            eqHighPassFilters[channel].reset();
            eqLowPassFilters[channel].reset();
            softenHighPassFilters[channel].reset();
            for (int band = 0; band < 4; ++band)
                eqPeakFilters[band][channel].reset();
        }
        inputPeakLinear.store(0.0f, std::memory_order_relaxed);
        outputPeakLinear.store(0.0f, std::memory_order_relaxed);
    }

    // Contain invalid host/input samples at the processor boundary. A single
    // NaN must not poison a whole filter state, compressor envelope or reverb.
    for (int channel = 0; channel < inputChannels; ++channel)
    {
        auto* data = buffer.getWritePointer(channel);
        for (int sample = 0; sample < samples; ++sample)
        {
            if (!std::isfinite(data[sample]))
                data[sample] = 0.0f;
        }
        inputPeak = juce::jmax(inputPeak, buffer.getMagnitude(channel, 0, samples));
    }

    // Phase-align the stereo analysis fold-down without changing either
    // audio channel. This prevents equal-level anti-phase vocals from
    // cancelling before MPM and the PSOLA local-periodicity check.
    if (inputChannels >= 2 && samples > 0)
    {
        double leftEnergy = 0.0;
        double rightEnergy = 0.0;
        double crossEnergy = 0.0;
        const auto* left = buffer.getReadPointer(0);
        const auto* right = buffer.getReadPointer(1);
        for (int sample = 0; sample < samples; ++sample)
        {
            leftEnergy += static_cast<double>(left[sample]) * left[sample];
            rightEnergy += static_cast<double>(right[sample]) * right[sample];
            crossEnergy += static_cast<double>(left[sample]) * right[sample];
        }
        mpmStereoPolarity = ajerry::dsp::updateStereoAnalysisPolarity(
            crossEnergy, leftEnergy, rightEnergy, mpmStereoPolarity);
    }

    // EQ LISTEN copies the untouched input into a bounded worker queue. The
    // FFT and all suggestion decisions remain off the real-time audio thread.
    if (eqListenResetRequested.exchange(false, std::memory_order_acq_rel))
    {
        if (eqCaptureInProgress && !eqCaptureSubmitted)
            eqListenWorker.finishCapture(eqCaptureSession, false);
        ++eqCaptureSession;
        if (eqCaptureSession == 0)
            ++eqCaptureSession;
        eqListenSamplesCaptured.store(0, std::memory_order_relaxed);
        eqAnalysisComplete.store(false, std::memory_order_release);
        eqCaptureSubmitted = false;
        eqCaptureInProgress = eqListenWorker.beginCapture(eqCaptureSession);
        if (!eqCaptureInProgress)
            eqListenEnabled.store(false, std::memory_order_release);
    }

    if (eqCaptureInProgress && !eqListenEnabled.load(std::memory_order_relaxed)
        && !eqCaptureSubmitted)
    {
        eqListenWorker.finishCapture(eqCaptureSession, false);
        eqCaptureInProgress = false;
        eqListenSamplesCaptured.store(0, std::memory_order_release);
    }

    if (eqCaptureInProgress && eqListenEnabled.load(std::memory_order_relaxed)
        && !eqCaptureSubmitted && inputChannels > 0)
    {
        const auto captureLimit = static_cast<std::uint64_t>(activeSampleRate * 4.0 + 0.5);
        const auto captured = eqListenSamplesCaptured.load(std::memory_order_relaxed);
        const auto remaining = captureLimit > captured ? captureLimit - captured : 0;
        const int count = static_cast<int>(std::min<std::uint64_t>(
            static_cast<std::uint64_t>(samples), remaining));
        bool queueHealthy = true;
        for (int sample = 0; sample < count; ++sample)
        {
            float mono = buffer.getReadPointer(0)[sample];
            if (inputChannels >= 2)
                mono = 0.5f * (mono + static_cast<float>(mpmStereoPolarity)
                                      * buffer.getReadPointer(1)[sample]);
            if (!eqListenWorker.pushSample(eqCaptureSession, mono))
            {
                queueHealthy = false;
                break;
            }
        }
        const auto totalCaptured = captured + static_cast<std::uint64_t>(count);
        eqListenSamplesCaptured.store(totalCaptured, std::memory_order_release);
        if (!queueHealthy)
        {
            eqCaptureInProgress = false;
            eqCaptureSubmitted = false;
            eqListenEnabled.store(false, std::memory_order_release);
            eqListenSamplesCaptured.store(0, std::memory_order_release);
            eqAnalysisComplete.store(false, std::memory_order_release);
        }
        else if (totalCaptured >= captureLimit)
        {
            eqCaptureSubmitted = eqListenWorker.finishCapture(eqCaptureSession, true);
            if (!eqCaptureSubmitted)
            {
                eqCaptureInProgress = false;
                eqListenEnabled.store(false, std::memory_order_release);
                eqAnalysisComplete.store(false, std::memory_order_release);
            }
        }
    }

    if (eqCaptureSubmitted && eqListenWorker.completedSession() == eqCaptureSession)
    {
        eqSuggestedHighPassHz.store(eqListenWorker.suggestedHighPassHz(), std::memory_order_relaxed);
        eqSuggestedLowPassHz.store(eqListenWorker.suggestedLowPassHz(), std::memory_order_relaxed);
        eqAnalysisComplete.store(true, std::memory_order_release);
        eqCaptureSubmitted = false;
        eqCaptureInProgress = false;
        eqListenEnabled.store(false, std::memory_order_release);
    }
    else if ((eqCaptureInProgress || eqCaptureSubmitted)
        && eqListenWorker.failedSession() == eqCaptureSession)
    {
        eqCaptureSubmitted = false;
        eqCaptureInProgress = false;
        eqListenEnabled.store(false, std::memory_order_release);
        eqAnalysisComplete.store(false, std::memory_order_release);
        eqListenSamplesCaptured.store(0, std::memory_order_release);
    }

    // Analyse the untouched input before any processing so the learning meter
    // reports source integrity, not changes introduced by the GATE or later DSP.
    double dcSum = 0.0;
    int validSamples = 0;
    int clippedSamples = 0;
    for (int channel = 0; channel < inputChannels; ++channel)
    {
        const auto* data = buffer.getReadPointer(channel);
        for (int sample = 0; sample < samples; ++sample)
        {
            const float value = data[sample];
            if (!std::isfinite(value))
                continue;
            dcSum += static_cast<double>(value);
            ++validSamples;
            if (std::abs(value) >= 0.999f)
                ++clippedSamples;
        }
    }

    const bool signalPresent = validSamples > 0 && inputPeak > 1.0e-5f;
    float quality = 0.5f; // neutral until there is enough signal to estimate integrity
    if (signalPresent)
    {
        const double dcOffset = std::abs(dcSum / static_cast<double>(validSamples));
        const double clippedRatio = static_cast<double>(clippedSamples) /
                                    static_cast<double>(validSamples);
        quality = static_cast<float>(juce::jlimit(0.0, 1.0,
            1.0 - (clippedRatio * 4.0) - (dcOffset * 2.0)));
    }
    inputQuality.store(quality, std::memory_order_relaxed);
    inputSignalPresent.store(signalPresent, std::memory_order_relaxed);

    // GATE LISTEN: the callback forms only bounded 10 ms RMS/peak features.
    // Percentile sorting and all statistical decisions run on gateWorker.
    if (gateListenResetRequested.exchange(false, std::memory_order_acq_rel))
    {
        if (gateCaptureInProgress && !gateCaptureSubmitted)
            gateWorker.finishCapture(gateCaptureSession, false);

        ++gateCaptureSession;
        if (gateCaptureSession == 0)
            ++gateCaptureSession;
        gateListenFrameSumSquares = 0.0;
        gateListenFramePeak = 0.0f;
        gateListenFrameSamples = 0;
        gateListenSamplesCaptured.store(0, std::memory_order_relaxed);
        gateAnalysisComplete.store(false, std::memory_order_release);
        gateCaptureSubmitted = false;
        gateCaptureInProgress = gateWorker.beginCapture(gateCaptureSession);
        if (!gateCaptureInProgress)
            gateListenEnabled.store(false, std::memory_order_release);
    }

    if (gateCaptureInProgress && !gateListenEnabled.load(std::memory_order_relaxed)
        && !gateCaptureSubmitted)
    {
        gateWorker.finishCapture(gateCaptureSession, false);
        gateCaptureInProgress = false;
        gateListenFrameSumSquares = 0.0;
        gateListenFramePeak = 0.0f;
        gateListenFrameSamples = 0;
    }

    if (gateCaptureInProgress && gateListenEnabled.load(std::memory_order_relaxed)
        && !gateCaptureSubmitted && inputChannels > 0)
    {
        const auto captureLimit = ajerry::dsp::GateListenStatistics::captureSamples(activeSampleRate);
        const auto frameLength = ajerry::dsp::GateListenStatistics::samplesPerFrame(activeSampleRate);
        const auto captured = gateListenSamplesCaptured.load(std::memory_order_relaxed);
        const auto remaining = captureLimit > captured ? captureLimit - captured : 0;
        const int count = static_cast<int>(std::min<std::uint64_t>(
            static_cast<std::uint64_t>(samples), remaining));
        bool queueHealthy = true;

        for (int sample = 0; sample < count; ++sample)
        {
            double channelPower = 0.0;
            float linkedPeak = 0.0f;
            for (int channel = 0; channel < inputChannels; ++channel)
            {
                const float value = buffer.getReadPointer(channel)[sample];
                channelPower += static_cast<double>(value) * static_cast<double>(value);
                linkedPeak = juce::jmax(linkedPeak, std::abs(value));
            }

            gateListenFrameSumSquares += channelPower / static_cast<double>(inputChannels);
            gateListenFramePeak = juce::jmax(gateListenFramePeak, linkedPeak);
            ++gateListenFrameSamples;

            if (gateListenFrameSamples >= frameLength)
            {
                const float frameRms = static_cast<float>(std::sqrt(
                    gateListenFrameSumSquares / static_cast<double>(gateListenFrameSamples)));
                if (!gateWorker.pushFrame(gateCaptureSession, frameRms, gateListenFramePeak))
                {
                    queueHealthy = false;
                    break;
                }
                gateListenFrameSumSquares = 0.0;
                gateListenFramePeak = 0.0f;
                gateListenFrameSamples = 0;
            }
        }

        const auto totalCaptured = captured + static_cast<std::uint64_t>(count);
        gateListenSamplesCaptured.store(totalCaptured, std::memory_order_release);

        if (!queueHealthy)
        {
            // A rejected frame invalidates this capture. Discard the partial
            // frame and reset the visible count immediately so the GUI cannot
            // display progress for analysis that will never be published.
            gateCaptureInProgress = false;
            gateCaptureSubmitted = false;
            gateListenEnabled.store(false, std::memory_order_release);
            gateListenSamplesCaptured.store(0, std::memory_order_release);
            gateListenFrameSumSquares = 0.0;
            gateListenFramePeak = 0.0f;
            gateListenFrameSamples = 0;
            gateAnalysisComplete.store(false, std::memory_order_release);
        }
        else if (totalCaptured >= captureLimit)
        {
            // Supported 44.1/48 kHz rates produce exactly 6,000 complete
            // 10 ms frames in 60 seconds. Reject any unexpected partial frame.
            if (gateListenFrameSamples == 0
                && gateWorker.finishCapture(gateCaptureSession, true))
                gateCaptureSubmitted = true;
            else
            {
                gateCaptureInProgress = false;
                gateCaptureSubmitted = false;
                gateListenEnabled.store(false, std::memory_order_release);
                gateListenSamplesCaptured.store(0, std::memory_order_release);
                gateListenFrameSumSquares = 0.0;
                gateListenFramePeak = 0.0f;
                gateListenFrameSamples = 0;
                gateAnalysisComplete.store(false, std::memory_order_release);
            }
        }
    }

    if (gateCaptureSubmitted
        && gateWorker.completedSession() == gateCaptureSession)
    {
        gateNoiseFloorDb.store(gateWorker.noiseFloorDb(), std::memory_order_relaxed);
        gateSuggestedThresholdDb.store(gateWorker.suggestedThresholdDb(), std::memory_order_relaxed);
        gateSuggestedRangeDb.store(gateWorker.suggestedRangeDb(), std::memory_order_relaxed);
        gateAnalysisComplete.store(true, std::memory_order_release);
        gateCaptureSubmitted = false;
        gateCaptureInProgress = false;
        gateListenEnabled.store(false, std::memory_order_release);
    }
    else if ((gateCaptureInProgress || gateCaptureSubmitted)
        && gateWorker.failedSession() == gateCaptureSession)
    {
        gateCaptureSubmitted = false;
        gateCaptureInProgress = false;
        gateListenEnabled.store(false, std::memory_order_release);
        gateAnalysisComplete.store(false, std::memory_order_release);
        gateListenSamplesCaptured.store(0, std::memory_order_release);
    }

    // SPOT beat detector: analyse only while LISTEN is active. Reset is consumed
    // on the audio thread so history is never concurrently mutated by the GUI.
    const bool spotListening = spotListenEnabled.load(std::memory_order_relaxed);
    const bool resetRequested = spotAnalysisResetRequested.exchange(false, std::memory_order_acq_rel);
    if (resetRequested && !spotCaptureSubmitted)
    {
        ++spotCaptureSession;
        if (spotCaptureSession == 0)
            ++spotCaptureSession;
        mpmWorker.beginKeyCapture(spotCaptureSession);
        spotCandidateKey.store(-1, std::memory_order_relaxed);
        spotCandidateScale.store(0, std::memory_order_relaxed);
        spotKeyConfidence.store(0.0f, std::memory_order_relaxed);
        spotCandidateKeyValid.store(false, std::memory_order_release);
        spotSamplesCaptured = 0;
        spotCaptureInProgress = true;
        spotCaptureSubmitted = false;
        // Preserve the last completed BPM/confidence result until this new
        // 60-second capture is finalised. Keep MPM pitch tracking continuous.
        spotAnalysisLocked.store(false, std::memory_order_relaxed);
    }
    else if (resetRequested && spotCaptureSubmitted)
    {
        // A second LISTEN request cannot interrupt a completed capture while
        // its ordered worker finalisation is still pending.
        spotListenEnabled.store(false, std::memory_order_release);
    }
    // Stopping LISTEN must retain the completed result and lock. A fresh LISTEN
    // request performs the reset above on the audio thread before capturing again.
    // A cancelled LISTEN session is discarded; it cannot replace the previous
    // completed BPM/confidence result or leave a partial key candidate.
    if (spotCaptureInProgress && !spotListening
        && !spotAnalysisLocked.load(std::memory_order_relaxed) && !spotCaptureSubmitted)
    {
        mpmWorker.finishCapture(spotCaptureSession, false);
        spotCaptureInProgress = false;
        spotCandidateKey.store(-1, std::memory_order_relaxed);
        spotCandidateScale.store(0, std::memory_order_relaxed);
        spotKeyConfidence.store(0.0f, std::memory_order_relaxed);
        spotCandidateKeyValid.store(false, std::memory_order_release);
        spotAnalysisLocked.store(hasCompletedSpotAnalysis, std::memory_order_release);
    }
    const bool spotCaptureActive = spotListening
        && !spotAnalysisLocked.load(std::memory_order_relaxed) && !spotCaptureSubmitted;

    const auto captureLimit = static_cast<std::uint64_t>(std::max(1.0, activeSampleRate * 60.0));
    const int spotSamplesThisBlock = spotCaptureActive
        ? static_cast<int>(std::min<std::uint64_t>(static_cast<std::uint64_t>(samples),
            captureLimit - std::min(spotSamplesCaptured, captureLimit))) : 0;

    // MPM and the 60-second BPM/key analyses share the background worker.
    // Only bounded mono FIFO pushes and the exact capture sample count occur here.
    const std::uint64_t mpmBlockStartPosition = mpmAudioSamplePosition;
    bool mpmQueueHealthy = true;
    if (inputChannels > 0)
    {
        for (int sample = 0; sample < samples; ++sample)
        {
            float mono = buffer.getReadPointer(0)[sample];
            if (inputChannels >= 2)
                mono = 0.5f * (mono + static_cast<float>(mpmStereoPolarity)
                                      * buffer.getReadPointer(1)[sample]);
            const std::uint32_t captureTag = spotCaptureActive && sample < spotSamplesThisBlock
                ? spotCaptureSession : 0u;
            const auto samplePosition = mpmBlockStartPosition + static_cast<std::uint64_t>(sample);
            if (!mpmWorker.push(mono, captureTag, samplePosition))
            {
                // One failed publication invalidates this analysis epoch. Stop
                // feeding this block immediately instead of repeatedly pushing
                // into a full FIFO or counting samples that were not queued.
                mpmQueueHealthy = false;
                break;
            }
        }
    }
    // Advance by the host block, not by accepted queue records: this clock
    // represents the live audio timeline even when the worker FIFO overflows.
    mpmAudioSamplePosition += static_cast<std::uint64_t>(samples);

    if (spotCaptureActive && !mpmQueueHealthy)
    {
        spotCaptureInProgress = false;
        spotCaptureSubmitted = false;
        spotListenEnabled.store(false, std::memory_order_release);
        spotCandidateKey.store(-1, std::memory_order_relaxed);
        spotCandidateScale.store(0, std::memory_order_relaxed);
        spotKeyConfidence.store(0.0f, std::memory_order_relaxed);
        spotCandidateKeyValid.store(false, std::memory_order_release);
        spotAnalysisLocked.store(hasCompletedSpotAnalysis, std::memory_order_release);
    }
    else if (spotCaptureActive)
    {
        spotSamplesCaptured += static_cast<std::uint64_t>(spotSamplesThisBlock);
        if (spotSamplesCaptured >= captureLimit && !spotCaptureSubmitted)
        {
            spotCaptureSubmitted = mpmWorker.finishCapture(spotCaptureSession, true);
            if (!spotCaptureSubmitted)
            {
                spotCaptureInProgress = false;
                spotListenEnabled.store(false, std::memory_order_release);
                spotCandidateKey.store(-1, std::memory_order_relaxed);
                spotCandidateScale.store(0, std::memory_order_relaxed);
                spotKeyConfidence.store(0.0f, std::memory_order_relaxed);
                spotCandidateKeyValid.store(false, std::memory_order_release);
                spotAnalysisLocked.store(hasCompletedSpotAnalysis, std::memory_order_release);
            }
        }
    }

    // The ordered end marker is consumed only after every captured sample.
    // Keep the previous completed result visible until worker finalisation.
    if (spotCaptureSubmitted
        && mpmWorker.completedCaptureSession() == spotCaptureSession)
    {
        detectedBpm.store(mpmWorker.completedBpm(), std::memory_order_release);
        beatConfidence.store(mpmWorker.completedBeatConfidence(), std::memory_order_release);
        hasCompletedSpotAnalysis = true;
        spotCaptureInProgress = false;
        spotCaptureSubmitted = false;
        spotAnalysisLocked.store(true, std::memory_order_release);
        spotListenEnabled.store(false, std::memory_order_release);
    }
    else if (spotCaptureSubmitted
        && mpmWorker.failedCaptureSession() == spotCaptureSession)
    {
        // FIFO overflow or a failed end marker invalidates the new capture.
        // Preserve the previous completed result instead of publishing partial data.
        spotCaptureInProgress = false;
        spotCaptureSubmitted = false;
        spotAnalysisLocked.store(hasCompletedSpotAnalysis, std::memory_order_release);
        spotListenEnabled.store(false, std::memory_order_release);
    }
    // The worker owns chroma scoring. Accept a candidate only if its capture
    // session and generation still match the current LISTEN epoch.
    const auto candidateGenerationBefore = mpmWorker.sessionGeneration();
    const auto publishedCandidateGeneration = mpmWorker.candidateGeneration();
    const auto candidateSession = mpmWorker.candidateCaptureSession();
    const int candidateKey = mpmWorker.candidateKey();
    const int candidateScale = mpmWorker.candidateScale();
    const float candidateConfidence = mpmWorker.keyConfidence();
    const bool workerHasCandidate = mpmWorker.hasKeyCandidate();
    const auto candidateGenerationAfter = mpmWorker.sessionGeneration();
    const bool candidateEpochCurrent = ajerry::dsp::isAnalysisGenerationCurrent(
        candidateGenerationBefore, publishedCandidateGeneration, candidateGenerationAfter);
    const bool candidateBelongsToCapture = candidateSession == spotCaptureSession;
    spotCandidateKey.store(candidateEpochCurrent && candidateBelongsToCapture
                                ? candidateKey : -1, std::memory_order_relaxed);
    spotCandidateScale.store(candidateEpochCurrent && candidateBelongsToCapture
                                  ? candidateScale : 0, std::memory_order_relaxed);
    spotKeyConfidence.store(candidateEpochCurrent && candidateBelongsToCapture
                                ? candidateConfidence : 0.0f, std::memory_order_relaxed);
    spotCandidateKeyValid.store(candidateEpochCurrent && candidateBelongsToCapture
                                     && workerHasCandidate, std::memory_order_release);

    // First live DSP stage: GATE threshold and range are read lock-free from APVTS.
    // Attack/release are automatic as specified by the master reference.
    const auto* thresholdParameter = gateThresholdParameter;
    const auto* rangeParameter = gateRangeParameter;
    const auto* bypassParameter = gateBypassParameter;
    const bool gateBypassed = bypassParameter != nullptr && bypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float thresholdDb = thresholdParameter != nullptr
        ? thresholdParameter->load(std::memory_order_relaxed) : 0.0f;
    const float rangeDb = rangeParameter != nullptr
        ? rangeParameter->load(std::memory_order_relaxed) : 0.0f;
    gateThresholdSmoothed.setTargetValue(thresholdDb);
    gateRangeSmoothed.setTargetValue(rangeDb);
    const double sampleRate = juce::jmax(1.0, getSampleRate());
    const float attackCoefficient = static_cast<float>(std::exp(-1.0 / (0.010 * sampleRate)));
    const float releaseCoefficient = static_cast<float>(std::exp(-1.0 / (0.100 * sampleRate)));
    const float gainSmoothingCoefficient = static_cast<float>(std::exp(-1.0 / (0.005 * sampleRate)));
    const int gateHoldSamples = juce::jmax(1, static_cast<int>(std::lround(sampleRate * 0.050)));

    for (int sample = 0; sample < samples; ++sample)
    {
        const float thresholdLinear = juce::Decibels::decibelsToGain(gateThresholdSmoothed.getNextValue());
        const float currentRangeDb = gateRangeSmoothed.getNextValue();
        const float closedGain = juce::Decibels::decibelsToGain(currentRangeDb);
        float linkedPeak = 0.0f;
        for (int channel = 0; channel < inputChannels; ++channel)
            linkedPeak = juce::jmax(linkedPeak, std::abs(buffer.getReadPointer(channel)[sample]));

        const float envelopeCoefficient = linkedPeak > gateEnvelope
            ? attackCoefficient : releaseCoefficient;
        gateEnvelope = envelopeCoefficient * gateEnvelope
                     + (1.0f - envelopeCoefficient) * linkedPeak;

        if (gateEnvelope >= thresholdLinear)
            gateHoldSamplesRemaining = gateHoldSamples;
        else if (gateHoldSamplesRemaining > 0)
            --gateHoldSamplesRemaining;
        // At the master factory default RANGE is 0 dB, which means the
        // closed state applies no attenuation. Report OPEN in that neutral
        // configuration instead of showing CLOSED while passing unity gain.
        const bool gateHasAttenuation = currentRangeDb < -0.01f;
        const bool gateOpen = gateBypassed || !gateHasAttenuation
                           || gateEnvelope >= thresholdLinear
                           || gateHoldSamplesRemaining > 0;
        const float targetGain = (!gateBypassed && !gateOpen) ? closedGain : 1.0f;
        gateGain = gainSmoothingCoefficient * gateGain
                 + (1.0f - gainSmoothingCoefficient) * targetGain;

        if (!gateBypassed)
            for (int channel = 0; channel < inputChannels; ++channel)
                buffer.getWritePointer(channel)[sample] *= gateGain;
        gateCurrentlyOpen.store(gateOpen, std::memory_order_relaxed);
    }

    // SPOT PRO is the second stage. MPM supplies F0/clarity telemetry only;
    // the separate preallocated TD-PSOLA engine performs the actual correction.
    // Its sample-accurate fixed latency is reported by prepareToPlay and retained
    // identically in dry, bypass and wet states.
    // Read frequency, clarity, source timestamp, and generation as one
    // sequence-consistent snapshot. The worker may publish a new frame while
    // this callback reads; reject the snapshot if publication overlaps it.
    // Also reject an old frame if overflow/reset advances the stream epoch.
    const auto pitchSequenceBefore = mpmWorker.pitchSequence();
    const auto pitchGenerationBefore = mpmWorker.sessionGeneration();
    const auto publishedPitchGeneration = mpmWorker.pitchGeneration();
    const float spotHz = mpmWorker.frequencyHz();
    const float spotClarity = mpmWorker.clarity();
    const bool workerHasPitch = mpmWorker.hasPitch();
    const auto pitchSamplePosition = mpmWorker.pitchSamplePosition();
    const auto pitchGenerationAfter = mpmWorker.sessionGeneration();
    const auto pitchSequenceAfter = mpmWorker.pitchSequence();
    const bool pitchSnapshotStable = (pitchSequenceBefore == pitchSequenceAfter)
                                  && ((pitchSequenceBefore & 1u) == 0u);
    const bool pitchGenerationCurrent = pitchSnapshotStable
        && ajerry::dsp::isAnalysisGenerationCurrent(
            pitchGenerationBefore, publishedPitchGeneration, pitchGenerationAfter);
    constexpr std::uint64_t maximumPitchAgeSamples =
        ajerry::dsp::MpmPitchTracker::windowSize + ajerry::dsp::MpmAnalysisWorker::hopSize;
    const bool pitchResultFresh = ajerry::dsp::isPitchFrameFresh(
        mpmAudioSamplePosition, pitchSamplePosition, maximumPitchAgeSamples);
    constexpr float spotMinimumHz = 45.0f;
    const bool spotPitchValid = pitchGenerationCurrent && workerHasPitch && pitchResultFresh
        && spotClarity >= ajerry::dsp::SpotProEngine::minimumClarity
        && std::isfinite(spotHz) && spotHz >= spotMinimumHz;
    spotPitchHz.store(spotHz, std::memory_order_relaxed);
    spotPitchClarity.store(spotClarity, std::memory_order_relaxed);
    const float spotAmount = spotAmountParameter != nullptr
        ? spotAmountParameter->load(std::memory_order_relaxed) : 0.0f;
    const float spotSpeed = spotSpeedParameter != nullptr
        ? spotSpeedParameter->load(std::memory_order_relaxed) : 0.0f;
    const int spotKey = spotKeyParameter != nullptr
        ? static_cast<int>(spotKeyParameter->load(std::memory_order_relaxed)) : 0;
    const int spotScale = spotScaleParameter != nullptr
        ? static_cast<int>(spotScaleParameter->load(std::memory_order_relaxed)) : 0;
    const bool spotBypassed = spotBypassParameter != nullptr
        && spotBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    spotProEngine.processBlock(buffer, spotHz, spotClarity, spotPitchValid,
                               spotAmount, spotSpeed, spotKey, spotScale, spotBypassed,
                               mpmStereoPolarity);
    // EQ filter stage: HP and LP controls now shape the live signal.
    // Coefficients are calculated once per block; the audio loop performs no allocation.
    const auto* hpParameter = eqHighPassParameter;
    const auto* lpParameter = eqLowPassParameter;
    const auto* eqBypassParameter = this->eqBypassParameter;
    const bool eqBypassed = eqBypassParameter != nullptr
        && eqBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float nyquistSafeMaximum = static_cast<float>(activeSampleRate * 0.45);
    const float hpTarget = juce::jlimit(20.0f, nyquistSafeMaximum,
        hpParameter != nullptr ? hpParameter->load(std::memory_order_relaxed) : 80.0f);
    const float lpTarget = juce::jlimit(20.0f, nyquistSafeMaximum,
        lpParameter != nullptr ? lpParameter->load(std::memory_order_relaxed) : 16000.0f);
    // Smooth in log-frequency space so automation does not cause abrupt
    // coefficient jumps or audible zippering. Coefficients are still rebuilt
    // once per block; the audio sample loop remains allocation/lock free.
    const float eqSmoothing = static_cast<float>(1.0 - std::exp(
        -static_cast<double>(samples) / (0.020 * juce::jmax(1.0, activeSampleRate))));
    const auto smoothLog = [eqSmoothing](float current, float target) noexcept
    {
        const float safeCurrent = juce::jmax(1.0e-3f, current);
        const float safeTarget = juce::jmax(1.0e-3f, target);
        return std::exp(std::log(safeCurrent)
            + (std::log(safeTarget) - std::log(safeCurrent)) * eqSmoothing);
    };
    eqHighPassSmoothed = smoothLog(eqHighPassSmoothed, hpTarget);
    eqLowPassSmoothed = smoothLog(eqLowPassSmoothed, lpTarget);

    // Keep the filter states tracking live input while bypassed. This avoids
    // stale IIR history causing a transient when EQ is re-enabled; bypass still
    // passes the untouched samples to the next stage.
    for (int band = 0; band < 4; ++band)
    {
        const auto index = static_cast<size_t>(band);
        const float gainTarget = eqBandParameters[band][0] != nullptr
            ? eqBandParameters[band][0]->load(std::memory_order_relaxed) : 0.0f;
        const float frequencyTarget = juce::jlimit(20.0f, nyquistSafeMaximum,
            eqBandParameters[band][1] != nullptr
                ? eqBandParameters[band][1]->load(std::memory_order_relaxed) : 1000.0f);
        const float qTarget = juce::jlimit(0.1f, 10.0f,
            eqBandParameters[band][2] != nullptr
                ? eqBandParameters[band][2]->load(std::memory_order_relaxed) : 0.8f);
        eqGainSmoothed[index] += (gainTarget - eqGainSmoothed[index]) * eqSmoothing;
        eqFrequencySmoothed[index] = smoothLog(eqFrequencySmoothed[index], frequencyTarget);
        eqQSmoothed[index] = smoothLog(eqQSmoothed[index], qTarget);
    }

    for (int channel = 0; channel < juce::jmin(inputChannels, 2); ++channel)
    {
        eqHighPassFilters[channel].setCoefficients(
            juce::IIRCoefficients::makeHighPass(activeSampleRate, eqHighPassSmoothed));
        eqLowPassFilters[channel].setCoefficients(
            juce::IIRCoefficients::makeLowPass(activeSampleRate, eqLowPassSmoothed));
        auto* channelData = buffer.getWritePointer(channel);
        for (int band = 0; band < 4; ++band)
        {
            const auto index = static_cast<size_t>(band);
            const float gain = juce::Decibels::decibelsToGain(eqGainSmoothed[index]);
            eqPeakFilters[band][channel].setCoefficients(
                juce::IIRCoefficients::makePeakFilter(activeSampleRate,
                    eqFrequencySmoothed[index], eqQSmoothed[index], gain));
        }
        for (int sample = 0; sample < samples; ++sample)
        {
            float value = eqLowPassFilters[channel].processSingleSampleRaw(
                eqHighPassFilters[channel].processSingleSampleRaw(channelData[sample]));
            for (int band = 0; band < 4; ++band)
                value = eqPeakFilters[band][channel].processSingleSampleRaw(value);
            if (!eqBypassed)
                channelData[sample] = value;
        }
    }

    // EQ learning feedback combines measured post-EQ headroom with the actual
    // gain/Q profile. It is a quality-risk estimate, not a loudness meter.
    if (!eqBypassed && inputChannels > 0 && samples > 0)
    {
        float peakAfterEq = 0.0f;
        double energyAfterEq = 0.0;
        int clippedAfterEq = 0;
        for (int channel = 0; channel < inputChannels; ++channel)
            for (int sample = 0; sample < samples; ++sample)
            {
                const float value = buffer.getReadPointer(channel)[sample];
                peakAfterEq = juce::jmax(peakAfterEq, std::abs(value));
                energyAfterEq += static_cast<double>(value) * value;
                if (std::abs(value) >= 0.999f) ++clippedAfterEq;
            }
        float gainStress = 0.0f;
        float narrowBandStress = 0.0f;
        for (int band = 0; band < 4; ++band)
        {
            const float gainDb = eqBandParameters[band][0] != nullptr
                ? eqBandParameters[band][0]->load(std::memory_order_relaxed) : 0.0f;
            const float q = eqBandParameters[band][2] != nullptr
                ? eqBandParameters[band][2]->load(std::memory_order_relaxed) : 0.8f;
            gainStress += std::abs(gainDb) / 48.0f;
            narrowBandStress += juce::jmax(0.0f, q - 1.5f) / 34.0f;
        }
        const float clipRatio = static_cast<float>(clippedAfterEq)
            / static_cast<float>(juce::jmax(1, inputChannels * samples));
        const float headroomStress = juce::jmax(0.0f, peakAfterEq - 0.90f) * 2.0f;
        const float activity = energyAfterEq > 1.0e-10 ? 1.0f : 0.0f;
        const float risk = juce::jlimit(0.0f, 1.0f,
            gainStress * 0.65f + narrowBandStress + headroomStress + clipRatio * 4.0f);
        eqLearningPosition.store(activity > 0.0f ? 0.25f + 0.75f * risk : 0.25f,
                                 std::memory_order_relaxed);
    }
    else if (eqBypassed)
        eqLearningPosition.store(0.25f, std::memory_order_relaxed);

    // COMP stage: linked detector, smooth gain reduction, and makeup gain.
    const auto* compThresholdParameter = this->compThresholdParameter;
    const auto* compRatioParameter = this->compRatioParameter;
    const auto* compGainParameter = this->compGainParameter;
    const auto* compBypassParameter = this->compBypassParameter;
    const bool compBypassed = compBypassParameter != nullptr
        && compBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float compThresholdDb = compThresholdParameter != nullptr
        ? compThresholdParameter->load(std::memory_order_relaxed) : -18.0f;
    const float compRatio = juce::jmax(1.0f, compRatioParameter != nullptr
        ? compRatioParameter->load(std::memory_order_relaxed) : 4.0f);
    const float makeupGain = juce::Decibels::decibelsToGain(compGainParameter != nullptr
        ? compGainParameter->load(std::memory_order_relaxed) : 4.0f);
    compThresholdSmoothed.setTargetValue(compThresholdDb);
    compRatioSmoothed.setTargetValue(compRatio);
    const float compAttackCoefficient = static_cast<float>(
        std::exp(-1.0 / (0.010 * juce::jmax(1.0, activeSampleRate))));
    const float compReleaseCoefficient = static_cast<float>(
        std::exp(-1.0 / (0.100 * juce::jmax(1.0, activeSampleRate))));
    // A second, faster peak-catching envelope complements the slower optical-style
    // leveler. Both are fixed-state and sample-smoothed; no callback allocation.
    const float peakAttackCoefficient = static_cast<float>(
        std::exp(-1.0 / (0.0005 * juce::jmax(1.0, activeSampleRate))));
    const float peakReleaseCoefficient = static_cast<float>(
        std::exp(-1.0 / (0.050 * juce::jmax(1.0, activeSampleRate))));
    const float compGainSmoothing = static_cast<float>(
        std::exp(-1.0 / (0.005 * juce::jmax(1.0, activeSampleRate))));
    const float peakGainSmoothing = static_cast<float>(
        std::exp(-1.0 / (0.002 * juce::jmax(1.0, activeSampleRate))));
    const float makeupSmoothing = compGainSmoothing;
    if (compBypassed)
    {
        // Never resume from stale detector/gain state after a long bypass.
        compressorEnvelopeDb = -120.0f;
        compressorPeakEnvelopeDb = -120.0f;
        compressorGain = 1.0f;
        compressorPeakGain = 1.0f;
    }
    if (!compBypassed)
    {
        for (int sample = 0; sample < samples; ++sample)
        {
            const float currentCompThresholdDb = compThresholdSmoothed.getNextValue();
            const float currentCompRatio = compRatioSmoothed.getNextValue();
            float detectorPeak = 0.0f;
            for (int channel = 0; channel < inputChannels; ++channel)
                detectorPeak = juce::jmax(detectorPeak,
                    std::abs(buffer.getReadPointer(channel)[sample]));

            const float detectorDb = juce::Decibels::gainToDecibels(
                juce::jmax(detectorPeak, 1.0e-6f), -120.0f);
            const float detectorCoefficient = detectorDb > compressorEnvelopeDb
                ? compAttackCoefficient : compReleaseCoefficient;
            compressorEnvelopeDb = detectorCoefficient * compressorEnvelopeDb
                                  + (1.0f - detectorCoefficient) * detectorDb;

            const float peakCoefficient = detectorDb > compressorPeakEnvelopeDb
                ? peakAttackCoefficient : peakReleaseCoefficient;
            compressorPeakEnvelopeDb = peakCoefficient * compressorPeakEnvelopeDb
                                     + (1.0f - peakCoefficient) * detectorDb;

            // Stage 1: smooth optical-style compression. Stage 2: faster,
            // gentler FET-style peak catcher to control transients between
            // the slower detector's updates without changing the GUI controls.
            // Six-dB soft knee gives the optical-style leveler a smooth onset.
            const float levelerOverDb = compressorEnvelopeDb - currentCompThresholdDb;
            float levelerReductionDb = 0.0f;
            if (levelerOverDb >= 3.0f)
                levelerReductionDb = levelerOverDb * (1.0f / currentCompRatio - 1.0f);
            else if (levelerOverDb > -3.0f)
            {
                const float knee = levelerOverDb + 3.0f;
                levelerReductionDb = (knee * knee / 12.0f) * (1.0f / currentCompRatio - 1.0f);
            }
            const float levelerTargetGain = juce::Decibels::decibelsToGain(levelerReductionDb);
            compressorGain = compGainSmoothing * compressorGain
                           + (1.0f - compGainSmoothing) * levelerTargetGain;

            // The faster FET-style catcher uses a tighter three-dB knee.
            const float peakOverDb = compressorPeakEnvelopeDb - currentCompThresholdDb;
            const float peakRatio = juce::jmax(2.0f, currentCompRatio * 0.5f);
            float peakReductionDb = 0.0f;
            if (peakOverDb >= 1.5f)
                peakReductionDb = peakOverDb * (1.0f / peakRatio - 1.0f);
            else if (peakOverDb > -1.5f)
            {
                const float knee = peakOverDb + 1.5f;
                peakReductionDb = (knee * knee / 6.0f) * (1.0f / peakRatio - 1.0f);
            }
            const float peakTargetGain = juce::Decibels::decibelsToGain(peakReductionDb);
            compressorPeakGain = peakGainSmoothing * compressorPeakGain
                               + (1.0f - peakGainSmoothing) * peakTargetGain;

            compressorMakeupSmoothed = makeupSmoothing * compressorMakeupSmoothed
                                       + (1.0f - makeupSmoothing) * makeupGain;
            const float appliedGain = compressorGain * compressorPeakGain * compressorMakeupSmoothed;
            for (int channel = 0; channel < inputChannels; ++channel)
                buffer.getWritePointer(channel)[sample] *= appliedGain;
        }
    }

    gainReductionDb.store(compBypassed ? 0.0f : juce::jlimit(0.0f, 12.0f,
        -juce::Decibels::gainToDecibels(
            juce::jmax(compressorGain * compressorPeakGain, 1.0e-6f), -120.0f)),
        std::memory_order_relaxed);

    // SOFTEN stage: adaptive high-frequency reduction plus a very light soft knee.
    // The detector and filters are preallocated; the audio callback performs no I/O or locking.
    const auto* softenAmountParameter = this->softenAmountParameter;
    const auto* softenModeParameter = this->softenModeParameter;
    const auto* softenBypassParameter = this->softenBypassParameter;
    const bool softenBypassed = softenBypassParameter != nullptr
        && softenBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float softenAmountTarget = juce::jlimit(0.0f, 1.0f,
        (softenAmountParameter != nullptr ? softenAmountParameter->load(std::memory_order_relaxed) : 50.0f) * 0.01f);
    softenAmountSmoothed.setTargetValue(softenAmountTarget);
    const int softenMode = softenModeParameter != nullptr
        ? static_cast<int>(softenModeParameter->load(std::memory_order_relaxed)) : 1;
    const float sensitivity = softenMode == 0 ? 0.85f : softenMode == 2 ? 0.75f : 1.0f;
    const float softenAttack = static_cast<float>(std::exp(-1.0 / (0.004 * activeSampleRate)));
    const float softenRelease = static_cast<float>(std::exp(-1.0 / (0.075 * activeSampleRate)));
    double softenHighEnergy = 0.0;
    double softenTotalEnergy = 0.0;
    double softenReductionTotal = 0.0;
    int softenMetricSamples = 0;
    if (!softenBypassed)
    {
        // Advance the amount smoother once per sample and share that value
        // across both channels to keep stereo processing time-aligned.
        for (int sample = 0; sample < samples; ++sample)
        {
            const float softenAmount = softenAmountSmoothed.getNextValue();
            for (int channel = 0; channel < juce::jmin(inputChannels, 2); ++channel)
            {
                auto* channelData = buffer.getWritePointer(channel);
                const float dry = channelData[sample];
                const float high = softenHighPassFilters[channel].processSingleSampleRaw(dry);
                const float magnitude = std::abs(high);
                const float broadbandMagnitude = std::abs(dry);
                const float coefficient = magnitude > softenEnvelope[channel]
                    ? softenAttack : softenRelease;
                softenEnvelope[channel] = coefficient * softenEnvelope[channel]
                    + (1.0f - coefficient) * magnitude;
                const float broadbandCoefficient = broadbandMagnitude > softenBroadbandEnvelope[channel]
                    ? softenAttack : softenRelease;
                softenBroadbandEnvelope[channel] = broadbandCoefficient * softenBroadbandEnvelope[channel]
                    + (1.0f - broadbandCoefficient) * broadbandMagnitude;
                // Scale the de-essing threshold to the current vocal level so
                // quiet takes are not ignored and loud takes are not clamped
                // by one fixed absolute threshold.
                const float threshold = juce::jmax(0.004f,
                    softenBroadbandEnvelope[channel] * 0.38f * sensitivity);
                const float excess = juce::jmax(0.0f, softenEnvelope[channel] - threshold);
                const float reduction = softenAmount * 0.72f
                    * excess / (softenEnvelope[channel] + 1.0e-6f);
                const float deEssed = dry - high * reduction;
                const float drive = 1.0f + softenAmount * 0.35f;
                const float rounded = std::tanh(deEssed * drive) / drive;
                channelData[sample] = deEssed + (rounded - deEssed) * (softenAmount * 0.20f);
                const float residualHigh = high * (1.0f - reduction);
                softenHighEnergy += static_cast<double>(residualHigh) * residualHigh;
                softenTotalEnergy += static_cast<double>(dry) * dry;
                softenReductionTotal += reduction;
                ++softenMetricSamples;
            }
        }
    }
    else if (softenBypassed)
    {
        for (int channel = 0; channel < juce::jmin(inputChannels, 2); ++channel)
        {
            softenHighPassFilters[channel].reset();
            softenEnvelope[channel] = 0.0f;
            softenBroadbandEnvelope[channel] = 0.0f;
        }
    }
    if (!softenBypassed && softenMetricSamples > 0)
    {
        const float highRatio = static_cast<float>(std::sqrt(
            softenHighEnergy / (softenTotalEnergy + 1.0e-12)));
        const float averageReduction = static_cast<float>(
            softenReductionTotal / static_cast<double>(softenMetricSamples));
        const float residualHarshness = juce::jlimit(0.0f, 1.0f,
            (highRatio - 0.16f) * 2.8f);
        const float overSoftening = juce::jlimit(0.0f, 1.0f,
            (averageReduction - 0.32f) * 2.0f);
        softenLearningPosition.store(0.25f + 0.75f
            * juce::jmax(residualHarshness, overSoftening), std::memory_order_relaxed);
    }
    else
        softenLearningPosition.store(0.25f, std::memory_order_relaxed);

    // DOUBLER stage: subtly modulated stereo delay taps create a moving double.
    // The 1.2 ms modulation is bounded and interpolated to avoid zipper noise.
    const auto* doublerMixParameter = this->doublerMixParameter;
    const auto* doublerModeParameter = this->doublerModeParameter;
    const auto* doublerBypassParameter = this->doublerBypassParameter;
    const bool doublerBypassed = doublerBypassParameter != nullptr
        && doublerBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float doublerWet = juce::jlimit(0.0f, 1.0f,
        (doublerMixParameter != nullptr ? doublerMixParameter->load(std::memory_order_relaxed) : 60.0f) * 0.01f);
    const int doublerMode = doublerModeParameter != nullptr
        ? static_cast<int>(doublerModeParameter->load(std::memory_order_relaxed)) : 1;
    const float modeScale = doublerMode == 0 ? 0.85f : doublerMode == 2 ? 1.0f
                             : doublerMode == 3 ? 1.12f : doublerMode == 4 ? 1.2f : 1.0f;
    const float lfoRate = doublerMode == 0 ? 0.16f : doublerMode == 2 ? 0.24f
                        : doublerMode == 3 ? 0.34f : doublerMode == 4 ? 0.28f : 0.22f;
    const int doublerLength = doublerBuffer.getNumSamples();
    const float baseDelayLeft = activeSampleRate * 0.017f * modeScale;
    const float baseDelayRight = activeSampleRate * 0.023f * modeScale;
    const int doublerChannels = juce::jmin(inputChannels, doublerBuffer.getNumChannels());
    const float doublerWetTarget = doublerBypassed ? 0.0f : doublerWet;
    const float doublerWetSmoothing = static_cast<float>(
        std::exp(-1.0 / (0.030 * juce::jmax(1.0, activeSampleRate))));
    double doublerLeftEnergy = 0.0;
    double doublerRightEnergy = 0.0;
    double doublerCrossEnergy = 0.0;
    if (doublerLength > 1)
    {
        for (int sample = 0; sample < samples; ++sample)
        {
            doublerWetSmoothed = doublerWetSmoothing * doublerWetSmoothed
                               + (1.0f - doublerWetSmoothing) * doublerWetTarget;
            const float modulation = std::sin(doublerLfoPhase) * activeSampleRate * 0.0012f;
            doublerLfoPhase += 2.0f * juce::MathConstants<float>::pi * lfoRate
                             / static_cast<float>(juce::jmax(1.0, activeSampleRate));
            if (doublerLfoPhase >= 2.0f * juce::MathConstants<float>::pi)
                doublerLfoPhase -= 2.0f * juce::MathConstants<float>::pi;
            const float delays[2] { baseDelayLeft + modulation, baseDelayRight - modulation };
            for (int channel = 0; channel < doublerChannels; ++channel)
            {
                const float dry = buffer.getReadPointer(channel)[sample];
                float readPosition = static_cast<float>(doublerWritePosition) - delays[channel];
                while (readPosition < 0.0f) readPosition += static_cast<float>(doublerLength);
                while (readPosition >= static_cast<float>(doublerLength)) readPosition -= static_cast<float>(doublerLength);
                const int indexA = static_cast<int>(readPosition);
                const int indexB = (indexA + 1) % doublerLength;
                const float fraction = readPosition - static_cast<float>(indexA);
                const float a = doublerBuffer.getSample(channel, indexA);
                const float b = doublerBuffer.getSample(channel, indexB);
                const float delayed = a + (b - a) * fraction;
                doublerBuffer.setSample(channel, doublerWritePosition, dry);
                buffer.getWritePointer(channel)[sample] = dry * (1.0f - doublerWetSmoothed)
                                                           + delayed * doublerWetSmoothed;
            }
            if (doublerChannels >= 2)
            {
                const float left = buffer.getReadPointer(0)[sample];
                const float right = buffer.getReadPointer(1)[sample];
                doublerLeftEnergy += static_cast<double>(left) * left;
                doublerRightEnergy += static_cast<double>(right) * right;
                doublerCrossEnergy += static_cast<double>(left) * right;
            }
            doublerWritePosition = (doublerWritePosition + 1) % doublerLength;
        }
    }
    if (!doublerBypassed && doublerChannels >= 2 && samples > 0
        && doublerLeftEnergy > 1.0e-10 && doublerRightEnergy > 1.0e-10)
    {
        const double normaliser = std::sqrt(doublerLeftEnergy * doublerRightEnergy) + 1.0e-12;
        const float correlation = static_cast<float>(doublerCrossEnergy / normaliser);
        const float narrowRisk = juce::jlimit(0.0f, 1.0f, (correlation - 0.90f) / 0.10f);
        const float phaseRisk = juce::jlimit(0.0f, 1.0f, (0.20f - correlation) / 0.20f);
        doublerLearningPosition.store(0.25f + 0.75f * juce::jmax(narrowRisk, phaseRisk),
                                      std::memory_order_relaxed);
    }
    else
        doublerLearningPosition.store(doublerChannels < 2 && !doublerBypassed ? 0.50f : 0.25f,
                                      std::memory_order_relaxed);

    // DELAY stage: preallocated circular buffer, adjustable 10-1000 ms tap,
    // wet/dry mix, and a conservative fixed feedback path for audible repeats.
    const auto* delayTimeParameter = this->delayTimeParameter;
    const auto* delayAmountParameter = this->delayAmountParameter;
    const auto* delayBypassParameter = this->delayBypassParameter;
    const bool delayBypassed = delayBypassParameter != nullptr
        && delayBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float delayTimeMs = juce::jlimit(10.0f, 1000.0f,
        delayTimeParameter != nullptr ? delayTimeParameter->load(std::memory_order_relaxed) : 300.0f);
    const float delayWet = juce::jlimit(0.0f, 1.0f,
        (delayAmountParameter != nullptr ? delayAmountParameter->load(std::memory_order_relaxed) : 30.0f) * 0.01f);
    const int delayLength = delayBuffer.getNumSamples();
    const float delaySamplesTarget = juce::jlimit(1.0f, static_cast<float>(delayLength - 2),
        static_cast<float>(activeSampleRate * static_cast<double>(delayTimeMs) * 0.001));
    const int delayChannels = juce::jmin(inputChannels, delayBuffer.getNumChannels());
    constexpr float delayFeedback = 0.25f;
    const float delayWetTarget = delayBypassed ? 0.0f : delayWet;
    const float delayWetSmoothing = static_cast<float>(
        std::exp(-1.0 / (0.020 * juce::jmax(1.0, activeSampleRate))));
    const float delayTimeSmoothing = static_cast<float>(
        std::exp(-1.0 / (0.050 * juce::jmax(1.0, activeSampleRate))));

    if (delayChannels > 0 && delayLength > 2)
    {
        for (int sample = 0; sample < samples; ++sample)
        {
            // Smooth tap movement and interpolate between adjacent ring-buffer
            // samples. This prevents zippering/clicks when TIME is automated.
            delaySamplesSmoothed = delayTimeSmoothing * delaySamplesSmoothed
                                 + (1.0f - delayTimeSmoothing) * delaySamplesTarget;
            float readPosition = static_cast<float>(delayWritePosition) - delaySamplesSmoothed;
            while (readPosition < 0.0f)
                readPosition += static_cast<float>(delayLength);
            while (readPosition >= static_cast<float>(delayLength))
                readPosition -= static_cast<float>(delayLength);
            const int readIndexA = static_cast<int>(readPosition);
            const int readIndexB = (readIndexA + 1) % delayLength;
            const float fraction = readPosition - static_cast<float>(readIndexA);
            delayWetSmoothed = delayWetSmoothing * delayWetSmoothed
                             + (1.0f - delayWetSmoothing) * delayWetTarget;
            for (int channel = 0; channel < delayChannels; ++channel)
            {
                const float dry = buffer.getReadPointer(channel)[sample];
                const float tapA = delayBuffer.getSample(channel, readIndexA);
                const float tapB = delayBuffer.getSample(channel, readIndexB);
                const float delayed = tapA + (tapB - tapA) * fraction;
                const float feedback = delayBypassed ? 0.0f : delayFeedback;
                delayBuffer.setSample(channel, delayWritePosition, dry + delayed * feedback);
                buffer.getWritePointer(channel)[sample] = dry * (1.0f - delayWetSmoothed)
                                                           + delayed * delayWetSmoothed;
            }
            delayWritePosition = (delayWritePosition + 1) % delayLength;
        }
    }

    // REVERB stage: JUCE's stereo reverb with room-dependent decay and damping.
    const auto* reverbRoomParameter = this->reverbRoomParameter;
    const auto* reverbAmountParameter = this->reverbAmountParameter;
    const auto* reverbBypassParameter = this->reverbBypassParameter;
    const bool reverbBypassed = reverbBypassParameter != nullptr
        && reverbBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float reverbWet = juce::jlimit(0.0f, 1.0f,
        (reverbAmountParameter != nullptr ? reverbAmountParameter->load(std::memory_order_relaxed) : 40.0f) * 0.01f);
    const int reverbRoom = reverbRoomParameter != nullptr
        ? static_cast<int>(reverbRoomParameter->load(std::memory_order_relaxed)) : 2;
    juce::Reverb::Parameters reverbSettings;
    const float roomSizeTarget = reverbRoom == 0 ? 0.22f : reverbRoom == 1 ? 0.38f
                                 : reverbRoom == 3 ? 0.92f : 0.68f;
    const float dampingTarget = reverbRoom == 0 ? 0.72f : reverbRoom == 3 ? 0.28f : 0.50f;
    const float reverbBlockSmoothing = static_cast<float>(1.0 - std::exp(
        -static_cast<double>(samples) / (0.080 * juce::jmax(1.0, activeSampleRate))));
    reverbWetSmoothed += ((reverbBypassed ? 0.0f : reverbWet) - reverbWetSmoothed)
                       * reverbBlockSmoothing;
    reverbRoomSizeSmoothed += (roomSizeTarget - reverbRoomSizeSmoothed) * reverbBlockSmoothing;
    reverbDampingSmoothed += (dampingTarget - reverbDampingSmoothed) * reverbBlockSmoothing;
    reverbSettings.roomSize = reverbRoomSizeSmoothed;
    reverbSettings.damping = reverbDampingSmoothed;
    reverbSettings.wetLevel = reverbWetSmoothed;
    reverbSettings.dryLevel = 1.0f - reverbWetSmoothed;
    reverbSettings.width = 1.0f;
    reverbSettings.freezeMode = 0.0f;
    reverbProcessor.setParameters(reverbSettings);
    // Keep the reverb network running at zero wet while bypassed so its
    // internal delay lines continue to decay instead of freezing and
    // reappearing as a stale tail when the stage is re-enabled.
    if (inputChannels >= 2)
        reverbProcessor.processStereo(buffer.getWritePointer(0), buffer.getWritePointer(1), samples);
    else if (inputChannels == 1)
        reverbProcessor.processMono(buffer.getWritePointer(0), samples);

    for (int channel = inputChannels; channel < outputChannels; ++channel)
        buffer.clear(channel, 0, samples);

    // Final numerical safety net: no non-finite value may reach the host or
    // poison the output meter after a filter/reverb state excursion.
    float outputPeak = 0.0f;
    for (int channel = 0; channel < outputChannels; ++channel)
    {
        auto* output = buffer.getWritePointer(channel);
        float channelPeak = 0.0f;
        for (int sample = 0; sample < samples; ++sample)
        {
            if (!std::isfinite(output[sample]))
                output[sample] = 0.0f;
            channelPeak = juce::jmax(channelPeak, std::abs(output[sample]));
        }
        outputPeak = juce::jmax(outputPeak, channelPeak);
    }

    const float previousInput = inputPeakLinear.load(std::memory_order_relaxed);
    const float previousOutput = outputPeakLinear.load(std::memory_order_relaxed);
    // Use a time-based peak decay rather than a fixed per-block multiplier.
    // This keeps the live IN/OUT meter response consistent across host block sizes.
    const float meterPeakDecay = static_cast<float>(std::exp(
        -static_cast<double>(samples) / (0.250 * juce::jmax(1.0, activeSampleRate))));
    inputPeakLinear.store(juce::jmax(inputPeak, previousInput * meterPeakDecay),
                          std::memory_order_relaxed);
    outputPeakLinear.store(juce::jmax(outputPeak, previousOutput * meterPeakDecay),
                           std::memory_order_relaxed);

    // Publish real input/output block levels for the editor's scrolling analysis traces.
    // Atomic slots keep the audio and message threads independent without locks or allocation.
    const int historyPosition = levelHistoryWritePosition.load(std::memory_order_relaxed);
    inputLevelHistory[static_cast<size_t>(historyPosition)].store(inputPeak, std::memory_order_relaxed);
    outputLevelHistory[static_cast<size_t>(historyPosition)].store(outputPeak, std::memory_order_relaxed);
    levelHistoryWritePosition.store((historyPosition + 1) % waveformHistorySize, std::memory_order_relaxed);
}

void AJERRYAudioProcessor::getStateInformation(juce::MemoryBlock& destinationData)
{
    auto state = parameters.copyState();
    state.setProperty("stateVersion", currentStateVersion, nullptr);
    logStateCheckpoint("SOURCE BEFORE SERIALIZE", state);

    if (const auto xml = state.createXml())
        copyXmlToBinary(*xml, destinationData);
}

void AJERRYAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName(parameters.state.getType()))
        return;

    std::cerr << "[STATE-DIAG] DECODED XML root=" << xml->getTagName().toStdString()
              << " presetName.present=" << (xml->hasAttribute("presetName") ? "true" : "false")
              << " presetName.value=" << xml->getStringAttribute("presetName", "<missing>").toStdString()
              << " stateVersion=" << xml->getIntAttribute("stateVersion", -1)
              << " children=" << xml->getNumChildElements()
              << std::endl;

    const auto sourceState = juce::ValueTree::fromXml(*xml);
    if (!sourceState.isValid())
        return;
    logStateCheckpoint("SOURCE TREE AFTER XML", sourceState);

    // Version 0 is the legacy unversioned host-state format. Rebuild over the
    // current layout so missing parameters use factory defaults, unknown IDs
    // are ignored, and malformed/non-finite values cannot poison APVTS state.
    const int stateVersion = static_cast<int>(sourceState.getProperty("stateVersion", 0));
    if (stateVersion < 0 || stateVersion > currentStateVersion)
        return;

    auto restoredState = parameters.copyState();
    bool loadedAnyParameter = false;
    for (int i = 0; i < restoredState.getNumChildren(); ++i)
    {
        auto destination = restoredState.getChild(i);
        const auto id = destination.getProperty("id").toString();
        if (id.isEmpty())
            continue;

        auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(parameters.getParameter(id));
        if (id == AjerryParameters::spotAmount)
        {
            const auto incomingDiagnostic = sourceState.getChildWithProperty("id", id);
            const auto rawDiagnostic = incomingDiagnostic.getProperty("value");
            const char* sourceValueType =
                rawDiagnostic.isInt() ? "int" :
                rawDiagnostic.isInt64() ? "int64" :
                rawDiagnostic.isDouble() ? "double" :
                rawDiagnostic.isString() ? "string" :
                "other";

            std::cerr << "[STATE-SPOT-LOOP] destinationId=" << id.toStdString()
                      << " parameterFound=" << (parameter != nullptr ? "true" : "false")
                      << " sourceChildFound=" << (incomingDiagnostic.isValid() ? "true" : "false")
                      << " sourceValueType=" << sourceValueType
                      << " sourceValue=" << rawDiagnostic.toString().toStdString()
                      << std::endl;
        }
        if (parameter == nullptr)
            continue;

        // APVTS ValueTree values are denormalised (plain parameter values).
        const auto& range = parameter->getNormalisableRange();
        const float defaultValue = range.snapToLegalValue(
            juce::jlimit(range.start, range.end,
                         parameter->convertFrom0to1(parameter->getDefaultValue())));
        destination.setProperty("value", defaultValue, nullptr);

        const auto incoming = sourceState.getChildWithProperty("id", id);
        if (!incoming.isValid())
            continue;

        const auto rawValue = incoming.getProperty("value");

        double value = 0.0;
        bool numeric = false;

        if (rawValue.isInt() || rawValue.isInt64() || rawValue.isDouble())
        {
            value = static_cast<double>(rawValue);
            numeric = true;
        }
        else if (rawValue.isString())
        {
            const auto text = rawValue.toString().trim();

            if (text.isNotEmpty())
            {
                const auto* begin = text.toRawUTF8();
                char* end = nullptr;

                errno = 0;
                value = std::strtod(begin, &end);

                numeric = end != begin
                    && end != nullptr
                    && *end == '\0'
                    && errno != ERANGE
                    && std::isfinite(value);
            }
        }

        if (!numeric)
            continue;
        if (!std::isfinite(value)
            || value > static_cast<double>(std::numeric_limits<float>::max())
            || value < static_cast<double>(std::numeric_limits<float>::lowest()))
            continue;

        const float clampedValue = juce::jlimit(
            range.start, range.end, static_cast<float>(value));
        const float restoredValue = range.snapToLegalValue(clampedValue);
        destination.setProperty("value", restoredValue, nullptr);
        loadedAnyParameter = true;
    }

    const bool hasPresetMetadata = sourceState.hasProperty("presetName");
    if (!loadedAnyParameter && !hasPresetMetadata)
        return;

    restoredState.setProperty("stateVersion", currentStateVersion, nullptr);
    auto restoredPresetName = sourceState.getProperty("presetName", "---").toString().trim();
    if (restoredPresetName.isEmpty())
        restoredPresetName = "---";
    if (restoredPresetName.length() > 64)
        restoredPresetName = restoredPresetName.substring(0, 64);
    restoredState.setProperty("presetName", restoredPresetName, nullptr);

    logStateCheckpoint("RESTORED TREE BEFORE REPLACE", restoredState);
    std::cerr << "[STATE-DIAG] REPLACE_STATE reached" << std::endl;
    parameters.replaceState(restoredState);
    logStateCheckpoint("APVTS TREE AFTER REPLACE", parameters.state);
}

juce::AudioProcessorEditor* AJERRYAudioProcessor::createEditor()
{
    return new AJERRYAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AJERRYAudioProcessor();
}
