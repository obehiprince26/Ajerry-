#include "PluginEditor.h"
#include "PluginProcessor.h"

#include <cmath>

namespace
{
    const juce::Colour black { 0xff0a0a0a };
    const juce::Colour gold { 0xffffd700 };
    const juce::Colour blue { 0xff1e6bff };
    const juce::Colour red { 0xffff0000 };
    const juce::Colour green { 0xff00c853 };
    const juce::Colour yellow { 0xffffd600 };
    const juce::Colour meterRed { 0xffff1744 };

    juce::Font uiFont(float size, bool bold = true)
    {
        return juce::Font(juce::FontOptions(size).withName("Arial")
                          .withStyle(bold ? "Bold" : "Regular"));
    }
}

AJERRYAudioProcessorEditor::AJERRYAudioProcessorEditor(AJERRYAudioProcessor& processor)
    : AudioProcessorEditor(&processor), audioProcessor(processor)
{
    setSize(1000, 820);
    const juce::StringArray names { "1 GATE", "2 SPOT", "3 EQ", "4 COMP",
                                    "5 SOFTEN", "6 DOUBLER", "7 DELAY", "8 REVERB" };
    for (int i = 0; i < 8; ++i)
    {
        tabButtons[(size_t) i] = std::make_unique<juce::TextButton>(names[i]);
        auto* button = tabButtons[(size_t) i].get();
        button->setClickingTogglesState(false);
        button->onClick = [this, i] { setActiveTab(i); };
        addAndMakeVisible(*button);
    }
    bypassButton.setClickingTogglesState(true);
    bypassButton.setColour(juce::TextButton::buttonColourId, black);
    bypassButton.setColour(juce::TextButton::textColourOffId, gold);
    bypassButton.setColour(juce::TextButton::textColourOnId, gold);
    addAndMakeVisible(bypassButton);

    for (auto* button : { &saveButton, &loadButton })
    {
        button->setColour(juce::TextButton::buttonColourId, black);
        button->setColour(juce::TextButton::buttonColourId, black);
        button->setColour(juce::TextButton::textColourOffId, gold);
        button->setColour(juce::TextButton::textColourOnId, gold);
        addAndMakeVisible(*button);
    }
    presetLabel.setText("PRESET 1: ---", juce::dontSendNotification);
    presetLabel.setFont(uiFont(11));
    presetLabel.setColour(juce::Label::textColourId, gold);
    presetLabel.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(presetLabel);
    saveButton.onClick = [this] { savePreset(); };
    loadButton.onClick = [this] { loadPreset(); };

    // Transparent rotary hit targets preserve the master artwork while
    // forwarding mouse gestures to the real APVTS parameters.
    const auto add = [this](int tab, const juce::String& id, int cx, int cy, int diameter)
    {
        addKnobControl(tab, id, { cx - diameter / 2, cy - diameter / 2, diameter, diameter });
    };
    add(0, AjerryParameters::gateThreshold, 660, 390, 130);
    add(0, AjerryParameters::gateRange, 835, 390, 130);
    add(1, AjerryParameters::spotAmount, 670, 410, 90);
    add(1, AjerryParameters::spotSpeed, 825, 410, 90);
    add(2, AjerryParameters::eqHighPass, 381, 300, 76);
    add(2, AjerryParameters::eqLowPass, 381, 475, 76);
    const char* bandNames[] { "low", "lowmid", "mid", "high" };
    for (int i = 0; i < 4; ++i)
    {
        const int y = 438 + i * 59;
        const juce::String prefix = "eq." + juce::String(bandNames[i]);
        add(2, prefix + ".gain", 650, y + 8, 34);
        add(2, prefix + ".freq", 780, y + 8, 34);
        add(2, prefix + ".q", 910, y + 8, 34);
    }
    add(3, AjerryParameters::compThreshold, 105, 420, 75);
    add(3, AjerryParameters::compRatio, 205, 420, 75);
    add(3, AjerryParameters::compGain, 155, 585, 75);
    add(4, AjerryParameters::softenAmount, 488, 365, 120);
    add(5, AjerryParameters::doublerMix, 488, 365, 120);
    add(6, AjerryParameters::delayTime, 175, 430, 115);
    add(6, AjerryParameters::delayAmount, 488, 430, 115);
    add(7, AjerryParameters::reverbRoom, 175, 430, 115);
    add(7, AjerryParameters::reverbAmount, 488, 430, 115);
    setActiveTab(0);
}

void AJERRYAudioProcessorEditor::addKnobControl(int tab, const juce::String& parameterId,
                                                   juce::Rectangle<int> bounds)
{
    auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(
        audioProcessor.parameters.getParameter(parameterId));
    if (parameter == nullptr)
        return;

    KnobControl control;
    control.tab = tab;
    control.bounds = bounds;
    control.slider = std::make_unique<juce::Slider>();
    control.slider->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    control.slider->setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    const auto range = parameter->getNormalisableRange();
    control.slider->setRange(range.start, range.end, range.interval);
    control.slider->setRotaryParameters(-juce::MathConstants<float>::pi * 0.75f,
                                         juce::MathConstants<float>::pi * 0.75f, true);
    control.slider->setAlpha(0.01f);
    control.slider->setInterceptsMouseClicks(true, false);
    control.slider->onValueChange = [this] { repaint(); };
    control.slider->setBounds(bounds);
    addAndMakeVisible(*control.slider);
    control.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        audioProcessor.parameters, parameterId, *control.slider);
    knobControls.push_back(std::move(control));
}

void AJERRYAudioProcessorEditor::setActiveTab(int index)
{
    activeTab = juce::jlimit(0, 7, index);
    const juce::String bypassIds[] {
        AjerryParameters::gateBypass, AjerryParameters::spotBypass,
        AjerryParameters::eqBypass, AjerryParameters::compBypass,
        AjerryParameters::softenBypass, AjerryParameters::doublerBypass,
        AjerryParameters::delayBypass, AjerryParameters::reverbBypass
    };
    bypassAttachment.reset();
    bypassButton.setToggleState(
        audioProcessor.parameters.getRawParameterValue(bypassIds[activeTab])->load() > 0.5f,
        juce::dontSendNotification);
    bypassAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        audioProcessor.parameters, bypassIds[activeTab], bypassButton);
    for (int i = 0; i < 8; ++i)
    {
        const bool active = i == activeTab;
        auto& b = *tabButtons[(size_t) i];
        b.setColour(juce::TextButton::buttonColourId, active ? gold : black);
        b.setColour(juce::TextButton::textColourOffId, active ? black : gold);
        b.setColour(juce::TextButton::textColourOnId, black);
        b.setColour(juce::TextButton::buttonOnColourId, gold);
        b.setButtonText(juce::String(i + 1) + " " +
            juce::StringArray { "GATE", "SPOT", "EQ", "COMP", "SOFTEN", "DOUBLER", "DELAY", "REVERB" }[i]);
    }
    resized();
    repaint();
}

void AJERRYAudioProcessorEditor::resized()
{
    const int tabY = 62, tabH = 49, gap = 4, tabW = 119;
    for (int i = 0; i < 8; ++i)
        tabButtons[(size_t) i]->setBounds(10 + i * (tabW + gap), tabY, tabW, tabH);
    bypassButton.setBounds(activeTab == 2 ? juce::Rectangle<int>(311, 620, 140, 32)
                                          : juce::Rectangle<int>(430, 715, 140, 32));
    bypassButton.setColour(juce::TextButton::buttonColourId, black);
    bypassButton.setColour(juce::TextButton::textColourOffId, gold);
    bypassButton.setColour(juce::TextButton::textColourOnId, gold);
    bypassButton.setVisible(true);
    presetLabel.setBounds(260, 779, 300, 24);
    saveButton.setBounds(585, 779, 90, 24);
    loadButton.setBounds(685, 779, 90, 24);
    for (auto& control : knobControls)
    {
        control.slider->setBounds(control.bounds);
        control.slider->setVisible(control.tab == activeTab);
    }
}


void AJERRYAudioProcessorEditor::savePreset()
{
    presetChooser = std::make_unique<juce::FileChooser>(
        "Save AJERRY preset", juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.ajerry");
    juce::Component::SafePointer<AJERRYAudioProcessorEditor> safeThis(this);
    presetChooser->launchAsync(juce::FileBrowserComponent::saveMode |
                               juce::FileBrowserComponent::canSelectFiles,
        [safeThis](const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;
            const auto file = chooser.getResult();
            if (file != juce::File{})
            {
                juce::MemoryBlock state;
                safeThis->audioProcessor.getStateInformation(state);
                if (file.replaceWithData(state.getData(), state.getSize()))
                    safeThis->presetLabel.setText("PRESET 1: " + file.getFileNameWithoutExtension(),
                                                   juce::dontSendNotification);
            }
            safeThis->presetChooser.reset();
        });
}

void AJERRYAudioProcessorEditor::loadPreset()
{
    presetChooser = std::make_unique<juce::FileChooser>(
        "Load AJERRY preset", juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.ajerry");
    juce::Component::SafePointer<AJERRYAudioProcessorEditor> safeThis(this);
    presetChooser->launchAsync(juce::FileBrowserComponent::openMode |
                               juce::FileBrowserComponent::canSelectFiles,
        [safeThis](const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;
            const auto file = chooser.getResult();
            if (file.existsAsFile())
            {
                juce::MemoryBlock state;
                if (file.loadFileAsData(state))
                {
                    safeThis->audioProcessor.setStateInformation(state.getData(),
                                                                  (int) state.getSize());
                    safeThis->presetLabel.setText("PRESET 1: " + file.getFileNameWithoutExtension(),
                                                   juce::dontSendNotification);
                    safeThis->repaint();
                }
            }
            safeThis->presetChooser.reset();
        });
}

void AJERRYAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(black);
    g.setColour(gold);
    g.drawRect(getLocalBounds().reduced(1), 1.0f);
    drawHeader(g);

    const juce::String screenTitles[] { "AJERRY GATE PRO", "AJERRY SPOT PRO", "AJERRY EQ PRO",
        "AJERRY COMP PRO", "AJERRY SOFTEN PRO", "AJERRY DOUBLER PRO",
        "AJERRY DELAY PRO", "AJERRY REVERB PRO" };
    g.setFont(uiFont(22));
    g.setColour(gold);
    g.drawText(screenTitles[activeTab], 250, 122, 500, 30, juce::Justification::centred);

    switch (activeTab)
    {
        case 0: drawGate(g); break;
        case 1: drawSpot(g); break;
        case 2: drawEq(g); break;
        case 3: drawComp(g); break;
        case 4: drawSoften(g); break;
        case 5: drawDoubler(g); break;
        case 6: drawDelay(g); break;
        case 7: drawReverb(g); break;
        default: break;
    }

    g.setColour(gold);
    g.drawLine(1.0f, 766.0f, 999.0f, 766.0f, 1.0f);
}

void AJERRYAudioProcessorEditor::drawHeader(juce::Graphics& g)
{
    g.setColour(gold);
    g.setFont(uiFont(28));
    g.drawText("AJERRY", 18, 8, 250, 40, juce::Justification::centredLeft);
    const auto meter = [&g](int x, const juce::String& label)
    {
        g.setFont(uiFont(10));
        g.setColour(juce::Colours::white);
        g.drawText(label, x, 2, 110, 12, juce::Justification::centred);
        g.setColour(green); g.fillRect(x, 18, 55, 10);
        g.setColour(yellow); g.fillRect(x + 55, 18, 27, 10);
        g.setColour(meterRed); g.fillRect(x + 82, 18, 28, 10);
        g.setColour(juce::Colours::white);
        juce::Path p; p.addTriangle((float)x + 50, 14, (float)x + 62, 14, (float)x + 56, 20);
        g.fillPath(p);
    };
    meter(700, "IN"); meter(820, "OUT");
    g.setColour(gold);
    g.drawEllipse(936.0f, 5.0f, 48.0f, 48.0f, 2.0f);
    g.setFont(uiFont(18));
    g.drawText("AJ", 936, 5, 48, 48, juce::Justification::centred);
}

void AJERRYAudioProcessorEditor::drawPanel(juce::Graphics& g, juce::Rectangle<float> r,
                                             const juce::String& title)
{
    g.setColour(gold); g.drawRect(r, 1.0f);
    g.setFont(uiFont(13)); g.setColour(gold);
    g.drawText(title, r.getX() + 8, r.getY() + 7, r.getWidth() - 16, 22,
               juce::Justification::centred);
}

void AJERRYAudioProcessorEditor::drawKnob(juce::Graphics& g, float cx, float cy, float d,
                                           const juce::String& label, const juce::String& value,
                                           bool gateStyle, bool spotMarker,
                                           const juce::String& parameterId)
{
    float normalized = 0.5f;
    juce::String displayedValue = value;
    if (parameterId.isNotEmpty())
    {
        if (auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(
                audioProcessor.parameters.getParameter(parameterId)))
        {
            if (const auto* raw = audioProcessor.parameters.getRawParameterValue(parameterId))
            {
                const float current = raw->load();
                normalized = parameter->convertTo0to1(current);
                displayedValue = parameter->getText(current, 8);
            }
        }
    }
    g.setFont(uiFont(11)); g.setColour(gold);
    g.drawText(label, (int)(cx - d), (int)(cy - d - 25), (int)(d * 2), 18,
               juce::Justification::centred);
    auto bounds = juce::Rectangle<float>(cx - d * 0.5f, cy - d * 0.5f, d, d);
    if (gateStyle)
    {
        g.setColour(juce::Colour(0xffb8860b)); g.fillEllipse(bounds.expanded(3.0f));
        g.setColour(gold); g.fillEllipse(bounds);
        g.setColour(juce::Colour(0xffd4a900));
        for (int i = 0; i < 24; ++i)
        {
            const float a = juce::MathConstants<float>::twoPi * i / 24.0f;
            g.drawLine(cx + std::cos(a) * d * 0.48f, cy + std::sin(a) * d * 0.48f,
                       cx + std::cos(a) * d * 0.56f, cy + std::sin(a) * d * 0.56f, 3.0f);
        }
    }
    else
    {
        g.setColour(gold); g.fillEllipse(bounds);
    }
    g.setColour(black);
    const float angle = parameterId.isNotEmpty()
        ? (-juce::MathConstants<float>::pi * 0.75f
           + normalized * juce::MathConstants<float>::pi * 1.5f)
        : (spotMarker ? juce::MathConstants<float>::pi * 0.75f
                      : -juce::MathConstants<float>::halfPi);
    g.drawLine(cx, cy, cx + std::cos(angle) * d * 0.34f,
               cy + std::sin(angle) * d * 0.34f, gateStyle ? 4.0f : 3.0f);
    g.setFont(uiFont(11)); g.setColour(juce::Colours::white);
    g.drawText(displayedValue, (int)(cx - d), (int)(cy + d * 0.58f), (int)(d * 2), 20,
               juce::Justification::centred);
}

void AJERRYAudioProcessorEditor::drawListen(juce::Graphics& g, float cx, float cy, float d)
{
    g.setColour(red); g.fillEllipse(cx - d * 0.5f, cy - d * 0.5f, d, d);
    g.setColour(juce::Colours::white); g.setFont(uiFont(10));
    g.drawText("LISTEN", (int)(cx - d * 0.5f), (int)(cy - 9), (int)d, 18,
               juce::Justification::centred);
}

void AJERRYAudioProcessorEditor::drawWaveform(juce::Graphics& g, juce::Rectangle<float> r, bool stereo)
{
    g.setColour(juce::Colour(0xff12315f));
    for (int i = 0; i < 8; ++i)
        g.drawHorizontalLine((int)(r.getY() + i * r.getHeight() / 8.0f), r.getX(), r.getRight());
    g.setColour(blue);
    juce::Path p;
    const int count = 90;
    for (int i = 0; i < count; ++i)
    {
        const float x = r.getX() + r.getWidth() * i / (float)(count - 1);
        const float decay = stereo ? 0.75f : std::exp(-i / 32.0f);
        const float y = r.getCentreY() + std::sin(i * 0.72f) * r.getHeight() * 0.34f * decay;
        if (i == 0) p.startNewSubPath(x, y); else p.lineTo(x, y);
    }
    g.strokePath(p, juce::PathStrokeType(1.8f));
    if (stereo)
    {
        g.setColour(juce::Colour(0xff48a6ff));
        g.drawLine(r.getX(), r.getCentreY(), r.getRight(), r.getCentreY(), 1.0f);
    }
}

void AJERRYAudioProcessorEditor::drawLearningMeter(juce::Graphics& g, juce::Rectangle<float> r,
                                                     float position)
{
    g.setFont(uiFont(9)); g.setColour(juce::Colours::white);
    const float w = r.getWidth();
    const juce::String labels[] { "-12", "-9", "-6", "-3", "0" };
    const float xs[] { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
    for (int i = 0; i < 5; ++i)
        g.drawText(labels[i], (int)(r.getX() + w * xs[i] - 12), (int)r.getY() - 16, 24, 14,
                   juce::Justification::centred);
    g.setColour(green); g.fillRect(r.getX(), r.getY(), w * 0.5f, r.getHeight());
    g.setColour(yellow); g.fillRect(r.getX() + w * 0.5f, r.getY(), w * 0.25f, r.getHeight());
    g.setColour(meterRed); g.fillRect(r.getX() + w * 0.75f, r.getY(), w * 0.25f, r.getHeight());
    const float px = r.getX() + w * juce::jlimit(0.0f, 1.0f, position);
    juce::Path pointer; pointer.addTriangle(px - 8, r.getY() - 2, px + 8, r.getY() - 2, px, r.getY() + 8);
    g.setColour(juce::Colours::white); g.fillPath(pointer);
    g.setFont(uiFont(9));
    g.setColour(green); g.drawText("GOOD", (int)r.getX(), (int)r.getBottom() + 3, (int)(w * .5f), 14, juce::Justification::centred);
    g.setColour(yellow); g.drawText("CAREFUL", (int)(r.getX() + w * .5f), (int)r.getBottom() + 3, (int)(w * .25f), 14, juce::Justification::centred);
    g.setColour(meterRed); g.drawText("TOO MUCH", (int)(r.getX() + w * .75f), (int)r.getBottom() + 3, (int)(w * .25f), 14, juce::Justification::centred);
}

void AJERRYAudioProcessorEditor::drawFooter(juce::Graphics& g, const juce::String& text,
                                              bool bypassInFooter)
{
    juce::ignoreUnused(bypassInFooter);
    g.setColour(gold); g.drawLine(1.0f, 704.0f, 999.0f, 704.0f, 1.0f);
    g.setColour(juce::Colours::white); g.setFont(uiFont(10));
    g.drawFittedText(text, 12, 748, 976, 15, juce::Justification::centred, 1);
}

void AJERRYAudioProcessorEditor::drawGate(juce::Graphics& g)
{
    drawPanel(g, { 28, 160, 462, 520 }, "ROOM NOISE / GATE STATUS");
    drawPanel(g, { 510, 160, 462, 520 }, "GATE CONTROLS");
    drawListen(g, 259, 320, 120);
    g.setFont(uiFont(11)); g.setColour(juce::Colours::white);
    g.drawFittedText("Listen to room noise 1 min\nSUGGESTED THRESHOLD: ---\nSUGGESTED RANGE: ---\nPress LISTEN to show suggestion\nSuggestion Only\nYou Set It Yourself",
                     70, 400, 380, 130, juce::Justification::centred, 6);
    g.setColour(gold); g.drawRect(48, 565, 422, 90, 1);
    g.drawVerticalLine(259, 565, 655);
    g.setFont(uiFont(13)); g.setColour(juce::Colours::white);
    g.drawText("GATE OPEN", 48, 590, 211, 30, juce::Justification::centred);
    g.drawText("GATE CLOSED", 259, 590, 211, 30, juce::Justification::centred);
    drawKnob(g, 660, 390, 130, "THRESHOLD", "0", true, false, AjerryParameters::gateThreshold);
    drawKnob(g, 835, 390, 130, "RANGE", "0", true, false, AjerryParameters::gateRange);
    drawFooter(g, "TIP: Gate cuts room noise between words / Step 1 of 8 - AJERRY GATE PRO - CLEAN + CUT - Attack Hold Release AUTO - Always ON");
}

void AJERRYAudioProcessorEditor::drawSpot(juce::Graphics& g)
{
    drawPanel(g, { 28, 135, 450, 545 }, "BEAT KEY DETECTOR");
    drawPanel(g, { 498, 135, 474, 545 }, "VOCAL AUTO-TUNE");
    drawListen(g, 100, 230);
    g.setFont(uiFont(15)); g.setColour(gold);
    g.drawFittedText("Key: A Minor\nBPM: 110\nConfidence: 95%\nAUTO APPLIED", 150, 190, 270, 140, juce::Justification::centredLeft, 4);
    g.setColour(blue); g.fillRect(165, 350, 180, 34);
    g.setColour(juce::Colours::white); g.setFont(uiFont(11));
    g.drawText("LOCK THIS KEY", 165, 350, 180, 34, juce::Justification::centred);
    const int pianoX = 555, pianoY = 195, keyW = 38;
    for (int i = 0; i < 12; ++i)
    {
        g.setColour(i == 0 || i == 4 || i == 7 ? green : juce::Colours::white);
        g.fillRect(pianoX + i * keyW, pianoY, keyW - 2, 95);
        g.setColour(black); g.drawRect(pianoX + i * keyW, pianoY, keyW - 2, 95);
    }
    drawKnob(g, 670, 410, 90, "AMOUNT", "0%", false, true, AjerryParameters::spotAmount);
    drawKnob(g, 825, 410, 90, "SPEED", "0%", false, true, AjerryParameters::spotSpeed);
    g.setFont(uiFont(12)); g.setColour(gold);
    g.drawText("KEY: C  ▼", 590, 555, 300, 24, juce::Justification::centred);
    g.drawText("SCALE: MAJOR  ▼", 590, 590, 300, 24, juce::Justification::centred);
    drawFooter(g, "AJERRY - Formant Preservation - Smooth Correction - Better Pitch Detection - Always ON");
}

void AJERRYAudioProcessorEditor::drawEq(juce::Graphics& g)
{
    // Screen 3 follows the locked AJERRY master: suggestion/learning on the
    // left, HP/LP filters in the middle, and graph + four-band controls right.
    drawPanel(g, { 22, 135, 250, 545 }, "SUGGESTION");

    // Headphone mark and LISTEN control occupy the first position in the box.
    g.setColour(gold);
    g.drawEllipse(49.0f, 166.0f, 34.0f, 34.0f, 2.0f);
    g.setColour(black);
    g.fillRect(47, 182, 8, 22);
    g.fillRect(77, 182, 8, 22);
    g.setColour(gold);
    g.drawLine(51, 183, 51, 194, 2.0f);
    g.drawLine(81, 183, 81, 194, 2.0f);
    drawListen(g, 116, 220, 70.0f);

    g.setFont(uiFont(11));
    g.setColour(gold);
    g.drawText("HP / LP SUGGESTION", 35, 275, 224, 22, juce::Justification::centred);
    g.setFont(uiFont(10));
    g.setColour(juce::Colours::white);
    g.drawFittedText("HP: 80 Hz\\nLP: 16 kHz", 48, 300, 198, 44,
                     juce::Justification::centred, 2);
    g.setColour(blue);
    g.fillRect(65, 352, 165, 30);
    g.setColour(juce::Colours::white);
    g.setFont(uiFont(10));
    g.drawText("APPLY SUGGESTION", 65, 352, 165, 30, juce::Justification::centred);

    g.setFont(uiFont(11));
    g.setColour(gold);
    g.drawText("LEARNING METER", 35, 435, 224, 20, juce::Justification::centred);
    drawLearningMeter(g, { 42, 485, 210, 16 }, 0.25f);
    g.setFont(uiFont(9));
    g.setColour(juce::Colours::white);
    g.drawFittedText("Pointer shows if EQ is good.", 38, 530, 218, 34,
                     juce::Justification::centred, 2);

    drawPanel(g, { 286, 135, 190, 545 }, "FILTERS");
    drawKnob(g, 381, 300, 76, "HP", "80 Hz", false, false, AjerryParameters::eqHighPass);
    drawKnob(g, 381, 475, 76, "LP", "16 kHz", false, false, AjerryParameters::eqLowPass);

    drawPanel(g, { 490, 135, 482, 230 }, "EQ GRAPH");
    g.setColour(juce::Colour(0xff14315b));
    for (int i = 1; i < 8; ++i)
        g.drawHorizontalLine(145 + i * 24, 500, 962);
    for (int i = 1; i < 12; ++i)
        g.drawVerticalLine(500 + i * 38, 145, 355);
    g.setColour(gold);
    juce::Path curve;
    curve.startNewSubPath(505, 320);
    curve.cubicTo(560, 310, 580, 170, 650, 205);
    curve.cubicTo(730, 245, 790, 180, 850, 225);
    curve.cubicTo(900, 270, 930, 290, 960, 300);
    g.strokePath(curve, juce::PathStrokeType(2.0f));
    const juce::Colour dots[] {
        juce::Colours::cyan, green, juce::Colours::orange, juce::Colours::purple
    };
    for (int i = 0; i < 4; ++i)
    {
        g.setColour(dots[i]);
        g.fillEllipse(590 + i * 95, 205 + (i % 2) * 25, 12, 12);
    }

    drawPanel(g, { 490, 380, 482, 300 }, "4-BAND EQ");
    const juce::String bands[] { "LOW", "LOW-MID", "MID", "HIGH" };
    const juce::String controls[] { "GAIN", "FREQ", "Q" };
    for (int i = 0; i < 4; ++i)
    {
        const int y = 438 + i * 59;
        g.setFont(uiFont(10));
        g.setColour(gold);
        g.drawText(bands[i], 500, y - 8, 86, 20, juce::Justification::centredLeft);
        for (int j = 0; j < 3; ++j)
        {
            const juce::String value = j == 0 ? "0 dB" : (j == 1 ? "1 kHz" : "0.8");
            const juce::String parameterId = juce::String("eq.")
                + juce::StringArray { "low", "lowmid", "mid", "high" }[i]
                + (j == 0 ? ".gain" : (j == 1 ? ".freq" : ".q"));
            drawKnob(g, 650 + j * 130, y + 8, 34, controls[j], value,
                     false, false, parameterId);
        }
    }

    drawFooter(g,
        "Step 3 of 8 - AJERRY EQ PRO - HP cuts low rumble - LP cuts high hiss - GAIN boosts / cuts - FREQ picks frequency - Q picks width",
        false);
}

void AJERRYAudioProcessorEditor::drawComp(juce::Graphics& g)
{
    drawPanel(g, { 22, 135, 300, 545 }, "COMPRESSOR CONTROLS");
    drawListen(g, 90, 225);
    drawKnob(g, 105, 420, 75, "THRESHOLD", "-18 dB", false, false, AjerryParameters::compThreshold);
    drawKnob(g, 205, 420, 75, "RATIO", "4:1", false, false, AjerryParameters::compRatio);
    drawKnob(g, 155, 585, 75, "GAIN NORMAL", "+4 dB", false, false, AjerryParameters::compGain);
    drawPanel(g, { 338, 135, 300, 545 }, "GAIN REDUCTION");
    g.setFont(uiFont(10)); g.setColour(juce::Colours::white);
    g.drawText("0             -3             -6             -9            -12", 355, 300, 265, 18, juce::Justification::centred);
    g.setColour(green); g.fillRect(355, 325, 66, 16);
    g.setColour(yellow); g.fillRect(421, 325, 66, 16);
    g.setColour(meterRed); g.fillRect(487, 325, 132, 16);
    juce::Path p; p.addTriangle(413, 307, 429, 307, 421, 325);
    g.setColour(juce::Colours::white); g.fillPath(p);
    g.setFont(uiFont(9)); g.setColour(green); g.drawText("GOOD", 355, 348, 66, 18, juce::Justification::centred);
    g.setColour(yellow); g.drawText("CAREFUL", 421, 348, 66, 18, juce::Justification::centred);
    g.setColour(meterRed); g.drawText("TOO MUCH", 487, 348, 132, 18, juce::Justification::centred);
    g.setFont(uiFont(11)); g.setColour(gold);
    g.drawFittedText("Stage 1  GENTLE LA-2A\nSoft, smooth, catches gently first\n\nStage 2  CATCHER 1176\nFaster, catches peaks\n\nBoth stages share the work for natural control.",
                     355, 410, 265, 210, juce::Justification::centred, 8);
    drawPanel(g, { 654, 135, 318, 545 }, "ANALYSIS");
    drawWaveform(g, { 675, 230, 275, 300 });
    drawFooter(g, "Step 4 of 8 - AJERRY COMP PRO - THRESHOLD decides when - RATIO decides how hard - GAIN NORMAL puts volume back");
}

void AJERRYAudioProcessorEditor::drawSoften(juce::Graphics& g)
{
    drawPanel(g, { 22, 135, 300, 470 }, "MODE");
    drawListen(g, 90, 225);
    const juce::String modes[] { "Guitar", "Vocals", "Mix Bus" };
    for (int i = 0; i < 3; ++i)
    {
        g.setColour(i == 1 ? blue : black); g.fillRect(80, 330 + i * 55, 180, 38);
        g.setColour(gold); g.drawRect(80, 330 + i * 55, 180, 38, 1);
        g.setColour(juce::Colours::white); g.setFont(uiFont(12));
        g.drawText(modes[i], 80, 330 + i * 55, 180, 38, juce::Justification::centred);
    }
    drawPanel(g, { 338, 135, 300, 470 }, "AMOUNT");
    drawKnob(g, 488, 365, 120, "AMOUNT", "50%", false, false, AjerryParameters::softenAmount);
    drawPanel(g, { 654, 135, 318, 470 }, "ANALYSIS - HARSHNESS / ESSES");
    drawWaveform(g, { 675, 240, 275, 300 });
    drawPanel(g, { 22, 620, 950, 70 }, "AJERRY LEARNING METER - SOUND QUALITY, NOT LOUDNESS");
    drawLearningMeter(g, { 150, 660, 690, 16 });
    drawFooter(g, "Step 5 of 8 - AJERRY SOFTEN PRO - MODE picks source - AMOUNT softens harshness");
}

void AJERRYAudioProcessorEditor::drawDoubler(juce::Graphics& g)
{
    drawPanel(g, { 22, 135, 300, 470 }, "MODE");
    drawListen(g, 90, 220);
    const juce::String modes[] { "Verse", "Chorus", "Rap", "Trap", "Hook" };
    for (int i = 0; i < 5; ++i)
    {
        g.setColour(i == 1 ? blue : black); g.fillRect(95, 270 + i * 55, 160, 38);
        g.setColour(gold); g.drawRect(95, 270 + i * 55, 160, 38, 1);
        g.setColour(juce::Colours::white); g.setFont(uiFont(12));
        g.drawText(modes[i], 95, 270 + i * 55, 160, 38, juce::Justification::centred);
    }
    drawPanel(g, { 338, 135, 300, 470 }, "MIX");
    drawKnob(g, 488, 365, 120, "MIX", "60%", false, false, AjerryParameters::doublerMix);
    drawPanel(g, { 654, 135, 318, 470 }, "OUTPUT - DOUBLED VOICE / STEREO");
    drawWaveform(g, { 675, 235, 275, 315 }, true);
    drawPanel(g, { 22, 620, 950, 70 }, "AJERRY LEARNING METER - THICKNESS / WIDENESS QUALITY, NOT LOUDNESS");
    drawLearningMeter(g, { 150, 660, 690, 16 });
    drawFooter(g, "TIP: Chorus needs wider doubler / Step 6 of 8 - Select vocal section mode - Adjust MIX for stereo width and thickness");
}

void AJERRYAudioProcessorEditor::drawDelay(juce::Graphics& g)
{
    drawPanel(g, { 22, 135, 300, 545 }, "TIME / SPEED");
    drawListen(g, 90, 225);
    drawKnob(g, 175, 430, 115, "TIME", "300 ms", false, false, AjerryParameters::delayTime);
    drawPanel(g, { 338, 135, 300, 545 }, "DELAY / ECHO");
    drawKnob(g, 488, 430, 115, "DELAY", "30%", false, false, AjerryParameters::delayAmount);
    drawPanel(g, { 654, 135, 318, 545 }, "ANALYSIS");
    drawWaveform(g, { 675, 240, 275, 300 });
    drawFooter(g, "Step 7 of 8 - AJERRY DELAY PRO - TIME controls speed - DELAY controls echo amount");
}

void AJERRYAudioProcessorEditor::drawReverb(juce::Graphics& g)
{
    drawPanel(g, { 22, 135, 300, 545 }, "TIME / SIZE");
    drawListen(g, 90, 225);
    drawKnob(g, 175, 430, 115, "ROOM", "HALL", false, false, AjerryParameters::reverbRoom);
    g.setFont(uiFont(10)); g.setColour(gold);
    g.drawFittedText("Small Room   Studio\nHall   Cathedral", 55, 530, 235, 50,
                     juce::Justification::centred, 2);
    drawPanel(g, { 338, 135, 300, 545 }, "REVERB / ROOM");
    drawKnob(g, 488, 430, 115, "REVERB", "40%", false, false, AjerryParameters::reverbAmount);
    drawPanel(g, { 654, 135, 318, 545 }, "ANALYSIS - DECAY TAIL");
    drawWaveform(g, { 675, 240, 275, 300 });
    drawFooter(g, "Step 8 of 8 - AJERRY REVERB PRO - TIME shows room name - REVERB keeps voice clear");
}
