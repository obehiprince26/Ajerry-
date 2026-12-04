#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

class AJERRYAudioProcessor;

class AJERRYAudioProcessorEditor final : public juce::AudioProcessorEditor
{
public:
    explicit AJERRYAudioProcessorEditor(AJERRYAudioProcessor&);
    ~AJERRYAudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    AJERRYAudioProcessor& audioProcessor;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AJERRYAudioProcessorEditor)
};
