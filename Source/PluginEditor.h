#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <memory>

class AJERRYAudioProcessor;
namespace juce { class FileChooser; }

class AJERRYFlatButtonLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&,
                              bool highlighted, bool down) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
};

class AJERRYKnobLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    void drawRotarySlider(juce::Graphics&, int x, int y, int width, int height,
                          float sliderPosProportional, float rotaryStartAngle,
                          float rotaryEndAngle, juce::Slider&) override;
};

class AJERRYAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                         private juce::Timer
{
public:
    explicit AJERRYAudioProcessorEditor(AJERRYAudioProcessor&);
    ~AJERRYAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void setActiveTab(int index);
    void clearSpotLockOnManualEdit();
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
    AJERRYFlatButtonLookAndFeel flatButtonLookAndFeel;
    AJERRYKnobLookAndFeel knobLookAndFeel;
    std::array<std::unique_ptr<juce::Slider>, 2> gateKnobs;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 2> gateKnobAttachments;
    std::array<std::unique_ptr<juce::Slider>, 2> spotKnobs;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 2> spotKnobAttachments;
    std::array<std::unique_ptr<juce::ComboBox>, 2> spotChoices;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>, 2> spotChoiceAttachments;
    std::array<std::array<std::unique_ptr<juce::TextButton>, 5>, 2> modeButtons;
    std::array<std::unique_ptr<juce::Slider>, 2> mixAmountKnobs;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 2> mixAmountAttachments;
    std::array<std::unique_ptr<juce::Slider>, 3> compKnobs;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 3> compKnobAttachments;
    std::array<std::unique_ptr<juce::Slider>, 2> delayKnobs;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 2> delayKnobAttachments;
    std::unique_ptr<juce::Slider> reverbAmountKnob;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> reverbAmountAttachment;
    std::unique_ptr<juce::Slider> reverbRoomKnob;
    std::array<std::unique_ptr<juce::Slider>, 14> eqKnobs;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 14> eqKnobAttachments;
    std::array<std::unique_ptr<juce::TextButton>, 8> tabButtons;
    juce::TextButton spotListenButton { "LISTEN" };
    juce::TextButton analysisListenButton { "LISTEN" };
    juce::TextButton bypassButton { "BYPASS" };
    juce::TextButton spotLockButton { "LOCK THIS KEY" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> spotLockAttachment;
    juce::TextButton applyEqSuggestionButton { "APPLY SUGGESTION" };
    juce::TextButton presetSelectButton { "[PRESET 1: ---]" };
    juce::TextButton savePresetButton { "[SAVE]" };
    juce::TextButton loadPresetButton { "[LOAD]" };
    juce::ValueTree savedPresetState;
    std::unique_ptr<juce::FileChooser> presetFileChooser;
    juce::String currentPresetName { "---" };
    bool isProgrammaticSpotKeyUpdate_ = false;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AJERRYAudioProcessorEditor)
};
