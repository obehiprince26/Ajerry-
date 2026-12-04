#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <memory>

class AJERRYAudioProcessor;

class AJERRYAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                         private juce::Timer
{
public:
    explicit AJERRYAudioProcessorEditor(AJERRYAudioProcessor&);
    ~AJERRYAudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void setActiveTab(int index);
    void drawHeader(juce::Graphics&);
    void drawGate(juce::Graphics&);
    void drawSpot(juce::Graphics&);
    void drawEq(juce::Graphics&);
    void drawComp(juce::Graphics&);
    void drawSoften(juce::Graphics&);
    void drawDoubler(juce::Graphics&);
    void drawDelay(juce::Graphics&);
    void drawReverb(juce::Graphics&);
    void drawPanel(juce::Graphics&, juce::Rectangle<float>, const juce::String& title);
    void drawKnob(juce::Graphics&, float cx, float cy, float diameter,
                  const juce::String& label, const juce::String& value,
                  bool gateStyle = false, bool spotMarker = false);
    void drawListen(juce::Graphics&, float cx, float cy, float diameter = 70.0f);
    void drawWaveform(juce::Graphics&, juce::Rectangle<float>, bool stereo = false);
    void drawLearningMeter(juce::Graphics&, juce::Rectangle<float>, float position = 0.25f);
    void drawFooter(juce::Graphics&, const juce::String& text, bool bypassInFooter = true);

    AJERRYAudioProcessor& audioProcessor;
    int activeTab = 0;
    std::array<std::unique_ptr<juce::TextButton>, 8> tabButtons;
    juce::TextButton bypassButton { "BYPASS" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AJERRYAudioProcessorEditor)
};
