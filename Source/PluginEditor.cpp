#include "PluginEditor.h"

namespace
{
    constexpr juce::uint32 gold = 0xFFFFD700;
    constexpr juce::uint32 black = 0xFF000000;
    constexpr juce::uint32 green = 0xFF22CC66;

    // These IDs are defined by AjerryVST3AudioProcessor::createParameterLayout().
    // Gate, SPOTON and EQ retain the two-control locked face; later modules use three.
    const char* const parameterIds[8][3] = {
        {"gate", "gateRange", nullptr},
        {"tune", "tuneSpeed", nullptr},
        {"hp", "lp", nullptr},
        {"threshold", "ratio", "gain"},
        {"soften", "softenFreq", "softenMix"},
        {"doubler", "doublerWidth", "doublerDelay"},
        {"delayTime", "delayMix", "delayFeedback"},
        {"reverbTime", "reverbMix", "reverbWidth"}
    };

    const char* const knobNames[8][3] = {
        {"THRESHOLD", "RANGE", ""},
        {"AMOUNT", "SPEED", ""},
        {"HIGH-PASS", "LOW-PASS", ""},
        {"THRESHOLD", "RATIO", "GAIN"},
        {"AMOUNT", "FREQUENCY", "MIX"},
        {"AMOUNT", "WIDTH", "DELAY"},
        {"TIME", "MIX", "FEEDBACK"},
        {"ROOM SIZE", "MIX", "WIDTH"}
    };

    const char* const footerText[8] = {
        "Step 1 of 8 - Attack / Hold / Release remain automatic",
        "AJERRY SPOTON - Formant-aware pitch analysis controls",
        "AJERRY EQ PRO - HP removes rumble, LP reduces hiss",
        "AJERRY COMP PRO - Serial dynamics controls - normal gain staging",
        "AJERRY SOFTEN - High-frequency smoothing and blend",
        "AJERRY DOUBLER - Stereo width and short-delay control",
        "AJERRY DELAY - Time, wet mix and feedback",
        "AJERRY REVERB - Room size, wet mix and stereo width"
    };
}

AjerryVST3AudioProcessorEditor::AjerryVST3AudioProcessorEditor(AjerryVST3AudioProcessor& p)
    : juce::AudioProcessorEditor(&p), proc(p), eqGraph(p.parameters), compMeter(p)
{
    setSize(1000, 620);
    setResizable(false, false);

    addAndMakeVisible(titleLabel);
    titleLabel.setText("AJERRY CHANNEL STRIP - Compact", juce::dontSendNotification);
    titleLabel.setColour(juce::Label::textColourId, juce::Colour(gold));
    titleLabel.setJustificationType(juce::Justification::centred);
    titleLabel.setFont(juce::Font(22.0f, juce::Font::bold));

    for (int i = 0; i < 8; ++i)
    {
        addAndMakeVisible(tabButtons[i]);
        tabButtons[i].setButtonText(tabNames[i]);
        tabButtons[i].setClickingTogglesState(true);
        tabButtons[i].setColour(juce::TextButton::textColourOnId, juce::Colour(black));
        tabButtons[i].setColour(juce::TextButton::textColourOffId, juce::Colour(gold));
        tabButtons[i].onClick = [this, i] { showTab(i); };
    }

    for (int i = 0; i < 3; ++i)
    {
        addAndMakeVisible(knobs[i]);
        knobs[i].setSliderStyle(juce::Slider::RotaryVerticalDrag);
        knobs[i].setTextBoxStyle(juce::Slider::TextBoxBelow, false, 76, 20);
        knobs[i].setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(gold));
        knobs[i].setColour(juce::Slider::thumbColourId, juce::Colour(gold));
        knobs[i].setColour(juce::Slider::textBoxTextColourId, juce::Colour(gold));
        knobs[i].setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(black));
        knobs[i].setColour(juce::Slider::textBoxOutlineColourId, juce::Colour(gold).withAlpha(0.35f));

        addAndMakeVisible(knobLabels[i]);
        knobLabels[i].setColour(juce::Label::textColourId, juce::Colour(gold));
        knobLabels[i].setJustificationType(juce::Justification::centred);
    }

    addAndMakeVisible(compMeter);
    compMeter.setVisible(false);

    addAndMakeVisible(eqGraph);
    eqGraph.setVisible(false);

    addAndMakeVisible(subHeaderLabel);
    subHeaderLabel.setColour(juce::Label::textColourId, juce::Colour(gold));
    subHeaderLabel.setJustificationType(juce::Justification::centred);

    addAndMakeVisible(infoLabel);
    infoLabel.setColour(juce::Label::textColourId, juce::Colour(gold));
    infoLabel.setJustificationType(juce::Justification::centred);

    addAndMakeVisible(footerLabel);
    footerLabel.setColour(juce::Label::textColourId, juce::Colour(gold));
    footerLabel.setJustificationType(juce::Justification::centred);

    addAndMakeVisible(keyBox);
    keyBox.addItemList(juce::StringArray{"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"},1);
    keyAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.parameters,"tuneKey",keyBox);
    addAndMakeVisible(scaleBox);
    scaleBox.addItemList(juce::StringArray{"Major","Natural Minor","Chromatic"},1);
    scaleAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.parameters,"tuneScale",scaleBox);
    keyBox.setColour(juce::ComboBox::textColourId,juce::Colour(gold));
    keyBox.setColour(juce::ComboBox::backgroundColourId,juce::Colour(black));
    keyBox.setColour(juce::ComboBox::outlineColourId,juce::Colour(gold).withAlpha(0.5f));
    scaleBox.setColour(juce::ComboBox::textColourId,juce::Colour(gold));
    scaleBox.setColour(juce::ComboBox::backgroundColourId,juce::Colour(black));
    scaleBox.setColour(juce::ComboBox::outlineColourId,juce::Colour(gold).withAlpha(0.5f));
    keyBox.setVisible(false); scaleBox.setVisible(false);
    addAndMakeVisible(keyLockButton);
    keyLockButton.setButtonText("KEY LOCK");
    keyLockButton.setClickingTogglesState(true);
    keyLockButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xFF8A6D1A));
    keyLockButton.setColour(juce::TextButton::textColourOnId, juce::Colour(black));
    keyLockButton.setColour(juce::TextButton::textColourOffId, juce::Colour(gold));
    keyLockAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc.parameters, "tuneKeyLock", keyLockButton);
    keyLockButton.onClick = [this] { keyBox.setEnabled(!keyLockButton.getToggleState()); };
    keyBox.setEnabled(!proc.parameters.getRawParameterValue("tuneKeyLock")->load());

    static const char* bypassIds[8]={"bypassGate","bypassSpoton","bypassEQ","bypassComp","bypassSoften","bypassDoubler","bypassDelay","bypassReverb"};
    for(int i=0;i<8;++i){
        addAndMakeVisible(bypassButtons[i]);
        bypassButtons[i].setButtonText("BYPASS");
        bypassButtons[i].setClickingTogglesState(true);
        bypassButtons[i].setColour(juce::TextButton::buttonColourId,juce::Colour(0xFF8A6D1A));
        bypassButtons[i].setColour(juce::TextButton::textColourOnId,juce::Colour(black));
        bypassButtons[i].setColour(juce::TextButton::textColourOffId,juce::Colour(gold));
        bypassAttachments[(size_t)i]=std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc.parameters,bypassIds[i],bypassButtons[i]);
        bypassButtons[i].setVisible(false);
    }

    showTab(0);
}

void AjerryVST3AudioProcessorEditor::hideControls()
{
    for (int i = 0; i < 3; ++i)
    {
        knobs[i].setVisible(false);
        knobLabels[i].setVisible(false);
    }
}

void AjerryVST3AudioProcessorEditor::attachControls(int index)
{
    for (auto& attachment : attachments)
        attachment.reset();

    activeKnobCount = (index <= 2) ? 2 : (index == 3 ? 3 : ((index == 4 || index == 5) ? 1 : 2));
    for (int i = 0; i < activeKnobCount; ++i)
    {
        // All attachment IDs are checked against the processor parameter layout.
        jassert(proc.parameters.getParameter(parameterIds[index][i]) != nullptr);
        attachments[(size_t)i] = std::make_unique<SliderAttachment>(proc.parameters, parameterIds[index][i], knobs[i]);
        knobLabels[i].setText(knobNames[index][i], juce::dontSendNotification);
        knobs[i].setVisible(true);
        knobLabels[i].setVisible(true);
    }
}

void AjerryVST3AudioProcessorEditor::showTab(int index)
{
    if (index < 0 || index >= 8)
        return;

    currentTab = index;
    for(int i=0;i<8;++i)bypassButtons[i].setVisible(i==currentTab);
    for (int i = 0; i < 8; ++i)
    {
        const bool active = (i == currentTab);
        tabButtons[i].setColour(juce::TextButton::buttonColourId, active ? juce::Colour(gold) : juce::Colour(black));
        tabButtons[i].setColour(juce::TextButton::textColourOnId, juce::Colour(black));
        tabButtons[i].setColour(juce::TextButton::textColourOffId, juce::Colour(gold));
        tabButtons[i].setToggleState(active, juce::dontSendNotification);
    }

    hideControls();
    attachControls(currentTab);
    eqGraph.setVisible(currentTab==2);
    compMeter.setVisible(currentTab==3);
    keyBox.setVisible(currentTab==1);
    scaleBox.setVisible(currentTab==1);
    keyLockButton.setVisible(currentTab==1);

    static const juce::String infoText[8] = {
        "GATE - Threshold and attenuation range | Attack / Release are automatic",
        "SPOTON - Amount, speed, musical key and scale selection",
        "EQ - HP / LP plus four draggable parametric bands",
        "COMP - Threshold, ratio and output gain | Compressor processing is active",
        "SOFTEN - Amount, cutoff frequency and wet blend",
        "DOUBLER - Amount, stereo width and delay time",
        "DELAY - Delay time, wet mix and feedback",
        "REVERB - Room size, wet mix and stereo width"
    };

    subHeaderLabel.setText(currentTab == 2 ? "AJERRY EQ PRO - CLEAN + SHAPE" :
                           currentTab == 3 ? "AJERRY COMP PRO - SERIAL DYNAMICS" :
                           currentTab >= 4 ? "AJERRY CHANNEL STRIP - EFFECT MODULE" : "",
                           juce::dontSendNotification);
    infoLabel.setText(infoText[currentTab], juce::dontSendNotification);
    footerLabel.setText(footerText[currentTab], juce::dontSendNotification);

    resized();
    repaint();
}

void AjerryVST3AudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(black));
    g.setColour(juce::Colour(gold));
    g.drawRect(getLocalBounds(), 1);

    auto boxes = getLocalBounds().reduced(10, 110).withTrimmedBottom(105);
    const int count = (currentTab == 2) ? 3 : activeKnobCount;
    const int boxWidth = boxes.getWidth() / count;
    for (int i = 0; i < count; ++i)
    {
        auto box = boxes.removeFromLeft(i == count - 1 ? boxes.getWidth() : boxWidth).reduced(4);
        g.drawRect(box, 1);
    }

    // The lower strip is intentionally a simple status rail, not a fake signal meter.
    g.setColour(juce::Colour(green).withAlpha(0.8f));
    g.drawRect(18, getHeight() - 76, getWidth() - 36, 1);
}

void AjerryVST3AudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced(8);
    titleLabel.setBounds(area.removeFromTop(28));

    auto tabs = area.removeFromTop(32);
    const int tabWidth = tabs.getWidth() / 8;
    for (int i = 0; i < 8; ++i)
        tabButtons[i].setBounds(tabs.removeFromLeft(i == 7 ? tabs.getWidth() : tabWidth).reduced(2));

    subHeaderLabel.setBounds(area.removeFromTop(22));
    auto controlArea = area.withTrimmedBottom(105).reduced(12, 8);
    if(currentTab==2){
        auto left=controlArea.removeFromLeft(controlArea.getWidth()/3);
        auto middle=controlArea.removeFromLeft(controlArea.getWidth()/2);
        eqGraph.setBounds(controlArea.reduced(4));
        for(int i=0;i<2;++i){auto column=(i==0?left:middle);knobLabels[i].setBounds(column.removeFromTop(28));knobs[i].setBounds(column.withSizeKeepingCentre(170,170).reduced(8));}
    }else if(currentTab==3){
        auto knobArea=controlArea.removeFromTop(controlArea.getHeight()*0.62f);const int columnWidth=knobArea.getWidth()/3;
        for(int i=0;i<3;++i){auto column=knobArea.removeFromLeft(i==2?knobArea.getWidth():columnWidth);knobLabels[i].setBounds(column.removeFromTop(28));knobs[i].setBounds(column.withSizeKeepingCentre(160,160).reduced(8));}
        compMeter.setBounds(controlArea.reduced(12,4));
    }else{
        const int columns=juce::jmax(1,activeKnobCount);const int columnWidth=controlArea.getWidth()/columns;
        for(int i=0;i<activeKnobCount;++i){auto column=controlArea.removeFromLeft(i==activeKnobCount-1?controlArea.getWidth():columnWidth);knobLabels[i].setBounds(column.removeFromTop(28));auto knobBounds=column.withSizeKeepingCentre(190,190);knobs[i].setBounds(knobBounds.reduced(10));}
    }

    infoLabel.setBounds(10, getHeight() - 140, getWidth() - 20, 22);
    keyBox.setBounds(getWidth()/2-180,getHeight()-112,110,26);
    scaleBox.setBounds(getWidth()/2-55,getHeight()-112,190,26);
    keyLockButton.setBounds(getWidth()/2+145,getHeight()-112,105,26);
    footerLabel.setBounds(10, getHeight() - 34, getWidth() - 20, 22);
    for(int i=0;i<8;++i)if(i==currentTab)bypassButtons[i].setBounds(getWidth()/2-60,getHeight()-82,120,26);
}