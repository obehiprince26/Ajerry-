#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <cmath>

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
}

void AJERRYAudioProcessor::prepareToPlay(double, int)
{
    gateEnvelope = 0.0f;
    gateGain = 1.0f;
    inputPeakLinear.store(0.0f, std::memory_order_relaxed);
    outputPeakLinear.store(0.0f, std::memory_order_relaxed);
    inputSignalPresent.store(false, std::memory_order_relaxed);
}

void AJERRYAudioProcessor::releaseResources()
{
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

    for (int channel = 0; channel < inputChannels; ++channel)
        inputPeak = juce::jmax(inputPeak, buffer.getMagnitude(channel, 0, samples));

    // First live DSP stage: GATE threshold and range are read lock-free from APVTS.
    // Attack/release are automatic as specified by the master reference.
    const auto* thresholdParameter = parameters.getRawParameterValue(AjerryParameters::gateThreshold);
    const auto* rangeParameter = parameters.getRawParameterValue(AjerryParameters::gateRange);
    const auto* bypassParameter = parameters.getRawParameterValue(AjerryParameters::gateBypass);
    const bool gateBypassed = bypassParameter != nullptr && bypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float thresholdDb = thresholdParameter != nullptr
        ? thresholdParameter->load(std::memory_order_relaxed) : 0.0f;
    const float rangeDb = rangeParameter != nullptr
        ? rangeParameter->load(std::memory_order_relaxed) : 0.0f;
    const float thresholdLinear = juce::Decibels::decibelsToGain(thresholdDb);
    const float closedGain = juce::Decibels::decibelsToGain(rangeDb);
    const double sampleRate = juce::jmax(1.0, getSampleRate());
    const float attackCoefficient = static_cast<float>(std::exp(-1.0 / (0.010 * sampleRate)));
    const float releaseCoefficient = static_cast<float>(std::exp(-1.0 / (0.100 * sampleRate)));
    const float gainSmoothingCoefficient = static_cast<float>(std::exp(-1.0 / (0.005 * sampleRate)));

    for (int sample = 0; sample < samples; ++sample)
    {
        float linkedPeak = 0.0f;
        for (int channel = 0; channel < inputChannels; ++channel)
            linkedPeak = juce::jmax(linkedPeak, std::abs(buffer.getReadPointer(channel)[sample]));

        const float envelopeCoefficient = linkedPeak > gateEnvelope
            ? attackCoefficient : releaseCoefficient;
        gateEnvelope = envelopeCoefficient * gateEnvelope
                     + (1.0f - envelopeCoefficient) * linkedPeak;

        const float targetGain = (!gateBypassed && gateEnvelope < thresholdLinear)
            ? closedGain : 1.0f;
        gateGain = gainSmoothingCoefficient * gateGain
                 + (1.0f - gainSmoothingCoefficient) * targetGain;

        if (!gateBypassed)
            for (int channel = 0; channel < inputChannels; ++channel)
                buffer.getWritePointer(channel)[sample] *= gateGain;
    }

    for (int channel = inputChannels; channel < outputChannels; ++channel)
        buffer.clear(channel, 0, samples);

    float outputPeak = 0.0f;
    for (int channel = 0; channel < outputChannels; ++channel)
        outputPeak = juce::jmax(outputPeak, buffer.getMagnitude(channel, 0, samples));

    // A signal-integrity learning estimate, deliberately independent of loudness:
    // penalise clipped samples and DC offset. Silence is marked as insufficient input.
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

    const float previousInput = inputPeakLinear.load(std::memory_order_relaxed);
    const float previousOutput = outputPeakLinear.load(std::memory_order_relaxed);
    inputPeakLinear.store(juce::jmax(inputPeak, previousInput * 0.88f), std::memory_order_relaxed);
    outputPeakLinear.store(juce::jmax(outputPeak, previousOutput * 0.88f), std::memory_order_relaxed);
}

void AJERRYAudioProcessor::getStateInformation(juce::MemoryBlock& destinationData)
{
    auto state = parameters.copyState();
    state.setProperty("stateVersion", currentStateVersion, nullptr);

    if (const auto xml = state.createXml())
        copyXmlToBinary(*xml, destinationData);
}

void AJERRYAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName(parameters.state.getType()))
        return;

    auto restoredState = juce::ValueTree::fromXml(*xml);
    const auto stateVersion = static_cast<int>(restoredState.getProperty("stateVersion", 1));
    if (stateVersion == currentStateVersion)
        parameters.replaceState(restoredState);
}

juce::AudioProcessorEditor* AJERRYAudioProcessor::createEditor()
{
    return new AJERRYAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AJERRYAudioProcessor();
}
