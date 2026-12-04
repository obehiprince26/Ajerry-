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
}

void AJERRYAudioProcessor::releaseResources()
{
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
    // Foundation stage only: clean pass-through. DSP modules will be connected
    // and tested individually before this becomes the production signal chain.
    for (int channel = getTotalNumInputChannels(); channel < getTotalNumOutputChannels(); ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());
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
    // States created before versioning are treated as schema version 1.
    const auto stateVersion = static_cast<int>(restoredState.getProperty("stateVersion", 1));

    // Never load a state written by a newer, potentially incompatible schema.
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
