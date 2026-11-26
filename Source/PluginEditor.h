#pragma once
#include <JuceHeader.h>
#include <array>
#include <memory>
#include "PluginProcessor.h"

// AJERRY 2027 PRO 200 - locked black/gold editor.
// The processor and its parameter IDs remain the source of truth.
class AjerryVST3AudioProcessorEditor : public juce::AudioProcessorEditor
{
public:
    explicit AjerryVST3AudioProcessorEditor(AjerryVST3AudioProcessor&);
    ~AjerryVST3AudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void showTab(int index);
    void hideControls();
    void attachControls(int index);

    AjerryVST3AudioProcessor& proc;
    juce::Label titleLabel, subHeaderLabel, infoLabel, footerLabel;
    juce::TextButton tabButtons[8];
    juce::String tabNames[8] = {"1 GATE", "2 SPOTON", "3 EQ", "4 COMP", "5 SOFTEN", "6 DOUBLER", "7 DELAY", "8 REVERB"};
    // Custom gold gear-edge rotary face from the locked AJERRY reference.
    class GoldKnobLookAndFeel final : public juce::LookAndFeel_V4
    {
    public:
        void drawRotarySlider(juce::Graphics&, int, int, int, int, float, float, float, juce::Slider&) override;
    };
    GoldKnobLookAndFeel goldKnobLookAndFeel;
    juce::Slider knobs[3];
    juce::Label knobLabels[3];
    juce::TextButton bypassButton;
    juce::ComboBox keyBox, scaleBox;

    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    std::array<std::unique_ptr<SliderAttachment>, 3> attachments;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> keyAttachment, scaleAttachment;
    int currentTab = 0;
    int activeKnobCount = 2;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AjerryVST3AudioProcessorEditor)
};
