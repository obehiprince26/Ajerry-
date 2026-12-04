#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include "Parameters.h"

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
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destinationData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState parameters;

    // Lock-free peak values shared with the editor's timer-driven meter display.
    std::atomic<float> inputPeakLinear { 0.0f };
    std::atomic<float> outputPeakLinear { 0.0f };
    std::atomic<float> inputQuality { 0.5f };
    std::atomic<bool> inputSignalPresent { false };

private:
    // Audio-thread-only DSP state. Buffers are allocated in prepareToPlay, never processBlock.
    float gateEnvelope = 0.0f;
    float gateGain = 1.0f;
    float compressorEnvelopeDb = -120.0f;
    float compressorGain = 1.0f;
    juce::IIRFilter eqHighPassFilters[2];
    juce::IIRFilter eqLowPassFilters[2];
    juce::IIRFilter eqPeakFilters[4][2];
    juce::AudioBuffer<float> delayBuffer;
    int delayWritePosition = 0;
    double activeSampleRate = 44100.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AJERRYAudioProcessor)
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();
