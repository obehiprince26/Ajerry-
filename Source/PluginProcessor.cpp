#include "PluginProcessor.h"
#include "PluginEditor.h"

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
    inputPeakLinear.store(0.0f, std::memory_order_relaxed);
    outputPeakLinear.store(0.0f, std::memory_order_relaxed);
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

    // Foundation stage remains clean pass-through; meter data is sampled without locks.
    for (int channel = inputChannels; channel < outputChannels; ++channel)
        buffer.clear(channel, 0, samples);

    float outputPeak = 0.0f;
    for (int channel = 0; channel < outputChannels; ++channel)
        outputPeak = juce::jmax(outputPeak, buffer.getMagnitude(channel, 0, samples));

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
