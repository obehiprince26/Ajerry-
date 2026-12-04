#include "PluginEditor.h"
#include "PluginProcessor.h"

AJERRYAudioProcessorEditor::AJERRYAudioProcessorEditor(AJERRYAudioProcessor& processor)
    : AudioProcessorEditor(&processor), audioProcessor(processor)
{
    // The approved eight-tab GUI is not drawn in this foundation commit.
    // Its exact geometry and styling will be implemented from the master file.
    setSize(1000, 820);
}

void AJERRYAudioProcessorEditor::paint(juce::Graphics& graphics)
{
    graphics.fillAll(juce::Colour(0xff0a0a0a));
}

void AJERRYAudioProcessorEditor::resized()
{
}
