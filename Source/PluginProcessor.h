#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <array>
#include <cstdint>
#include "Parameters.h"
#include "DSP/MpmAnalysisWorker.h"
#include "DSP/GateListenWorker.h"
#include "DSP/EqListenWorker.h"
#include "DSP/SpotProEngine.h"
#include "DSP/TransportDiscontinuityTracker.h"

class AJERRYAudioProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int currentStateVersion = 1;

    AJERRYAudioProcessor();
    ~AJERRYAudioProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 5.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    // Apply a validated MPM key-and-scale candidate from the message thread.
    // Returns false without changing parameters when the candidate is invalid.
    bool applyDetectedSpotKeyAndScale();

    void getStateInformation(juce::MemoryBlock& destinationData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState parameters;

    // Cache APVTS atomics during construction. Never build parameter-name
    // strings or look up parameters from the real-time processBlock callback.
    const std::atomic<float>* eqHighPassParameter = nullptr;
    const std::atomic<float>* eqLowPassParameter = nullptr;
    const std::atomic<float>* eqBandParameters[4][3] {};
    const std::atomic<float>* spotAmountParameter = nullptr;
    const std::atomic<float>* spotSpeedParameter = nullptr;
    const std::atomic<float>* spotKeyParameter = nullptr;
    const std::atomic<float>* spotScaleParameter = nullptr;
    const std::atomic<float>* spotBypassParameter = nullptr;
    const std::atomic<float>* gateThresholdParameter = nullptr;
    const std::atomic<float>* gateRangeParameter = nullptr;
    const std::atomic<float>* gateBypassParameter = nullptr;
    std::atomic<bool> gateListenEnabled { false };
    std::atomic<bool> gateListenResetRequested { false };
    std::atomic<bool> gateAnalysisComplete { false };
    std::atomic<bool> gateCurrentlyOpen { true };
    std::atomic<float> gateSuggestedThresholdDb { 0.0f };
    std::atomic<float> gateSuggestedRangeDb { -30.0f };
    std::atomic<float> gateNoiseFloorDb { -120.0f };
    std::atomic<std::uint64_t> gateListenSamplesCaptured { 0 };
    std::atomic<bool> eqListenEnabled { false };
    std::atomic<bool> eqListenResetRequested { false };
    std::atomic<bool> eqAnalysisComplete { false };
    std::atomic<std::uint64_t> eqListenSamplesCaptured { 0 };
    std::atomic<float> eqSuggestedHighPassHz { 80.0f };
    std::atomic<float> eqSuggestedLowPassHz { 16000.0f };
    std::atomic<bool> analysisTelemetryEnabled { false };
    const std::atomic<float>* eqBypassParameter = nullptr;
    const std::atomic<float>* compThresholdParameter = nullptr;
    const std::atomic<float>* compRatioParameter = nullptr;
    const std::atomic<float>* compGainParameter = nullptr;
    const std::atomic<float>* compBypassParameter = nullptr;
    const std::atomic<float>* softenAmountParameter = nullptr;
    const std::atomic<float>* softenModeParameter = nullptr;
    const std::atomic<float>* softenBypassParameter = nullptr;
    const std::atomic<float>* delayTimeParameter = nullptr;
    const std::atomic<float>* delayAmountParameter = nullptr;
    const std::atomic<float>* delayBypassParameter = nullptr;
    const std::atomic<float>* doublerMixParameter = nullptr;
    const std::atomic<float>* doublerModeParameter = nullptr;
    const std::atomic<float>* doublerBypassParameter = nullptr;
    const std::atomic<float>* reverbRoomParameter = nullptr;
    const std::atomic<float>* reverbAmountParameter = nullptr;
    const std::atomic<float>* reverbBypassParameter = nullptr;

    std::atomic<float> inputPeakLinear { 0.0f };
    std::atomic<float> outputPeakLinear { 0.0f };
    std::atomic<float> gainReductionDb { 0.0f };
    std::atomic<float> inputQuality { 0.5f };
    std::atomic<float> eqLearningPosition { 0.25f };
    std::atomic<float> softenLearningPosition { 0.25f };
    std::atomic<float> doublerLearningPosition { 0.25f };
    std::atomic<bool> inputSignalPresent { false };
    std::atomic<float> detectedBpm { 0.0f };
    std::atomic<float> beatConfidence { 0.0f };
    std::atomic<bool> spotListenEnabled { false };
    std::atomic<bool> spotAnalysisResetRequested { false };
    std::atomic<bool> spotAnalysisLocked { false };
    std::atomic<float> spotPitchHz { 0.0f };
    std::atomic<float> spotPitchClarity { 0.0f };
    // Packed as key index + 12 * scale index; -1 means no valid candidate.
    std::atomic<int> spotCandidateKeyScale { -1 };
    std::atomic<float> spotKeyConfidence { 0.0f };
    std::atomic<bool> spotCandidateKeyValid { false };
    std::uint64_t spotSamplesCaptured = 0;
    std::uint64_t mpmAudioSamplePosition = 0;
    int mpmStereoPolarity = 1;
    static constexpr int waveformHistorySize = 128;
    std::array<std::atomic<float>, waveformHistorySize> inputLevelHistory {};
    std::array<std::atomic<float>, waveformHistorySize> outputLevelHistory {};
    std::atomic<int> levelHistoryWritePosition { 0 };

private:
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> gateThresholdSmoothed;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> gateRangeSmoothed;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> compThresholdSmoothed;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> compRatioSmoothed;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> softenAmountSmoothed;
    float gateEnvelope = 0.0f;
    float gateGain = 1.0f;
    float eqHighPassSmoothed = 80.0f;
    float eqLowPassSmoothed = 16000.0f;
    std::array<float, 4> eqGainSmoothed {};
    std::array<float, 4> eqFrequencySmoothed { 1000.0f, 1000.0f, 1000.0f, 1000.0f };
    std::array<float, 4> eqQSmoothed { 0.8f, 0.8f, 0.8f, 0.8f };
    int gateHoldSamplesRemaining = 0;
    float softenEnvelope[2] {};
    float softenBroadbandEnvelope[2] {};
    float doublerLfoPhase = 0.0f;
    double gateListenFrameSumSquares = 0.0;
    float gateListenFramePeak = 0.0f;
    std::uint32_t gateListenFrameSamples = 0;
    std::uint32_t gateCaptureSession = 0;
    bool gateCaptureInProgress = false;
    bool gateCaptureSubmitted = false;
    float compressorEnvelopeDb = -120.0f;
    float compressorPeakEnvelopeDb = -120.0f;
    float compressorGain = 1.0f;
    float compressorPeakGain = 1.0f;
    float compressorMakeupSmoothed = 1.0f;
    float delayWetSmoothed = 0.0f;
    float doublerWetSmoothed = 0.0f;
    float reverbWetSmoothed = 0.0f;
    float reverbRoomSizeSmoothed = 0.68f;
    float reverbDampingSmoothed = 0.50f;
    ajerry::dsp::TransportDiscontinuityTracker transportTracker;
    std::uint32_t spotCaptureSession = 0;
    bool spotCaptureInProgress = false;
    bool spotCaptureSubmitted = false;
    bool hasCompletedSpotAnalysis = false;
    juce::IIRFilter eqHighPassFilters[2];
    juce::IIRFilter eqLowPassFilters[2];
    juce::IIRFilter eqPeakFilters[4][2];
    juce::IIRFilter softenHighPassFilters[2];
    juce::AudioBuffer<float> delayBuffer;
    int delayWritePosition = 0;
    float delaySamplesSmoothed = 13230.0f;
    juce::AudioBuffer<float> doublerBuffer;
    int doublerWritePosition = 0;
    juce::Reverb reverbProcessor;
    double activeSampleRate = 44100.0;
    ajerry::dsp::MpmAnalysisWorker mpmWorker;
    ajerry::dsp::GateListenWorker gateWorker;
    ajerry::dsp::EqListenWorker eqListenWorker;
    std::uint32_t eqCaptureSession = 0;
    bool eqCaptureInProgress = false;
    bool eqCaptureSubmitted = false;
    ajerry::dsp::SpotProEngine spotProEngine;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AJERRYAudioProcessor)
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();
