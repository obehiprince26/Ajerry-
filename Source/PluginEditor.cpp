#include "PluginEditor.h"
#include "PluginProcessor.h"

#include <algorithm>
#include <iterator>
#include <cmath>
#include <juce_gui_extra/juce_gui_extra.h>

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

    // Rebuild a preset over the current parameter layout. Missing parameters
    // retain their factory defaults; unknown IDs are ignored; malformed values
    // never enter APVTS. Version 0 is the legacy unversioned preset format.
    juce::ValueTree makeSafePresetState(
        const juce::ValueTree& source,
        juce::AudioProcessorValueTreeState& parameters)
    {
        if (!source.isValid() || source.getType() != parameters.state.getType())
            return {};

        const int version = static_cast<int>(source.getProperty("stateVersion", 0));
        if (version < 0 || version > AJERRYAudioProcessor::currentStateVersion)
            return {};

        auto restored = parameters.copyState();
        bool loadedAnyParameter = false;
        for (int i = 0; i < restored.getNumChildren(); ++i)
        {
            auto destination = restored.getChild(i);
            const auto id = destination.getProperty("id").toString();
            if (id.isEmpty())
                continue;

            if (auto* parameter = parameters.getParameter(id))
                destination.setProperty("value", parameter->getDefaultValue(), nullptr);

            const auto incoming = source.getChildWithProperty("id", id);
            if (!incoming.isValid())
                continue;

            const auto rawValue = incoming.getProperty("value");
            const bool numeric = rawValue.isInt() || rawValue.isInt64() || rawValue.isDouble();
            if (!numeric)
                continue;

            const double value = static_cast<double>(rawValue);
            if (!std::isfinite(value))
                continue;

            destination.setProperty("value", juce::jlimit(0.0, 1.0, value), nullptr);
            loadedAnyParameter = true;
        }

        if (!loadedAnyParameter)
            return {};

        restored.setProperty("stateVersion", AJERRYAudioProcessor::currentStateVersion, nullptr);
        restored.setProperty("presetName", source.getProperty("presetName", "Imported Preset"), nullptr);
        return restored;
    }
}

void AJERRYKnobLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                               float position, float, float, juce::Slider& slider)
{
    const bool gateStyle = slider.getProperties().getWithDefault(juce::Identifier("ajerryGateStyle"), false);
    const bool compactControl = slider.getProperties().getWithDefault(
        juce::Identifier("ajerryCompactEqControl"), false);
    // EQ's four-band controls reserve their full 58 px row for a readable
    // label, flat dial, 25 px pointer and value. Other pages retain full-size dials.
    const float diameter = compactControl
        ? juce::jmax(24.0f, juce::jmin((float) width - 14.0f, (float) height - 24.0f))
        : juce::jmax(12.0f, juce::jmin((float) width - 14.0f,
                                      (float) height - (gateStyle ? 50.0f : 50.0f)));
    const float cx = (float) x + (float) width * 0.5f;
    const float topInset = compactControl ? 11.0f : 22.0f;
    const float cy = (float) y + topInset + diameter * 0.5f;
    const float radius = diameter * 0.5f;

    if (gateStyle)
    {
        // Type A: the only 3D/scalloped knob in the master reference.
        g.setColour(juce::Colour(0xffb8860b));
        g.fillEllipse(cx - radius - 2.0f, cy - radius - 2.0f, diameter + 4.0f, diameter + 4.0f);
        g.setColour(juce::Colour(0xffffd700));
        g.fillEllipse(cx - radius, cy - radius, diameter, diameter);
        g.setColour(juce::Colour(0xffd4a900));
        for (int i = 0; i < 24; ++i)
        {
            const float angle = juce::MathConstants<float>::twoPi * (float) i / 24.0f;
            g.drawLine(cx + std::cos(angle) * radius * 0.90f,
                       cy + std::sin(angle) * radius * 0.90f,
                       cx + std::cos(angle) * radius * 1.04f,
                       cy + std::sin(angle) * radius * 1.04f, 2.0f);
        }
    }
    else
    {
        // Type B: flat 2D gold circle, with no shading, ridges or gradient.
        g.setColour(juce::Colour(0xffffd700));
        g.fillEllipse(cx - radius, cy - radius, diameter, diameter);
    }

    // Keep the master-reference pointer orientation at each parameter's default.
    // SPOT is the sole Type-B exception: its default marker points down-left (7 o'clock).
    const float defaultPosition = (float) slider.getProperties().getWithDefault(
        juce::Identifier("ajerryDefaultPosition"), 0.5);
    const bool spotMarker = slider.getProperties().getWithDefault(
        juce::Identifier("ajerrySpotMarker"), false);
    const float defaultAngle = spotMarker ? juce::MathConstants<float>::pi * 0.75f
                                          : -juce::MathConstants<float>::halfPi;
    const float angle = defaultAngle
        + (position - defaultPosition) * juce::MathConstants<float>::pi * 1.5f;
    g.setColour(juce::Colour(0xff0a0a0a));
    const float pointerLength = gateStyle ? 30.0f : 25.0f;
    g.drawLine(cx, cy, cx + std::cos(angle) * pointerLength,
               cy + std::sin(angle) * pointerLength, gateStyle ? 4.0f : 3.0f);

    g.setFont(uiFont(compactControl ? 9.0f : 11.0f));
    g.setColour(juce::Colour(0xffffd700));
    g.drawText(slider.getName(), x, y, width, compactControl ? 10 : 16,
               juce::Justification::centred);
    // The master reference uses a plain value beneath every dial,
    // never a bordered JUCE text-entry box.
    g.setFont(uiFont(compactControl ? 9.0f : 11.0f));
    g.setColour(juce::Colour(0xffffd700));
    g.drawText(slider.getTextFromValue(slider.getValue()), x,
               y + height - (compactControl ? 12 : 19), width,
               compactControl ? 11 : 16, juce::Justification::centred);
}

void AJERRYFlatButtonLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button,
                                                        const juce::Colour& background,
                                                        bool highlighted, bool down)
{
    auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
    if (button.getProperties().getWithDefault(juce::Identifier("ajerryRoundListen"), false))
    {
        g.setColour(background);
        g.fillEllipse(bounds);
        g.setColour(juce::Colour(0xffff0000));
        g.drawEllipse(bounds, 1.0f);
    }
    else if (button.getProperties().getWithDefault(juce::Identifier("ajerryTabButton"), false))
    {
        g.setColour(background);
        g.fillRoundedRectangle(bounds, 5.0f);
        g.setColour(juce::Colour(0xffffd700));
        g.drawRoundedRectangle(bounds, 5.0f, 1.0f);
    }
    else if (button.getProperties().getWithDefault(juce::Identifier("ajerryPresetLabel"), false))
    {
        // This is the existing preset-name line, now clickable without adding
        // a border, fill, or any new visible element to the locked layout.
    }
    else
    {
        g.setColour(background);
        g.fillRect(bounds);
        g.setColour(juce::Colour(0xffffd700));
        g.drawRect(bounds, 1.0f);
    }
    // Keep the locked master palette exact while hovering or pressing:
    // active tabs stay gold, inactive tabs stay black, and selected modes stay blue.
    juce::ignoreUnused(highlighted, down);
}

void AJERRYFlatButtonLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button,
                                                  bool, bool)
{
    const auto colourId = button.getToggleState() ? juce::TextButton::textColourOnId
                                                   : juce::TextButton::textColourOffId;
    g.setColour(button.findColour(colourId));
    const bool tabButton = button.getProperties().getWithDefault(
        juce::Identifier("ajerryTabButton"), false);
    const bool listenButton = button.getProperties().getWithDefault(
        juce::Identifier("ajerryRoundListen"), false);
    const bool compactFooterButton = button.getProperties().getWithDefault(
        juce::Identifier("ajerryFooterButton"), false);
    const bool bypassButton = button.getProperties().getWithDefault(
        juce::Identifier("ajerryBypassButton"), false);
    const bool presetLabel = button.getProperties().getWithDefault(
        juce::Identifier("ajerryPresetLabel"), false);
    // Master GUI typography: navigation 14 px, LISTEN 10 px,
    // BYPASS / preset-row controls 11 px, standard controls 12 px.
    g.setFont(uiFont(tabButton ? 14.0f : (listenButton ? 10.0f
        : ((compactFooterButton || bypassButton || presetLabel) ? 11.0f : 12.0f))));
    g.drawFittedText(button.getButtonText(), button.getLocalBounds().reduced(4),
                     presetLabel ? juce::Justification::centredRight
                                 : juce::Justification::centred, 1);
}

AJERRYAudioProcessorEditor::AJERRYAudioProcessorEditor(AJERRYAudioProcessor& processor)
    : AudioProcessorEditor(&processor), audioProcessor(processor)
{
    setSize(1000, 820);
    currentPresetName = audioProcessor.parameters.state.getProperty("presetName", "---").toString();
    spotListenButton.setLookAndFeel(&flatButtonLookAndFeel);
    spotListenButton.setClickingTogglesState(true);
    spotListenButton.getProperties().set(juce::Identifier("ajerryRoundListen"), true);
    spotListenButton.setColour(juce::TextButton::buttonColourId, red);
    spotListenButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff8b0000));
    spotListenButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    spotListenButton.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    spotListenButton.onClick = [this]
    {
        const bool listening = spotListenButton.getToggleState();
        audioProcessor.spotListenEnabled.store(listening, std::memory_order_relaxed);
        if (listening)
        {
            // Keep the previous completed 60-second result visible while the
            // next capture runs. The audio thread resets only the in-progress
            // session; it publishes a replacement after the new full minute.
            audioProcessor.spotAnalysisLocked.store(false, std::memory_order_release);
            audioProcessor.spotAnalysisResetRequested.store(true, std::memory_order_release);
        }
        spotListenButton.setButtonText("LISTEN");
        repaint();
    };
    addAndMakeVisible(spotListenButton);

    // Shared circular LISTEN control. GATE starts/stops its one-minute room-noise
    // capture. Other pages retain their own button state; their page-specific
    // analysis actions must be connected only when defined by the master logic.
    analysisListenButton.setLookAndFeel(&flatButtonLookAndFeel);
    analysisListenButton.setClickingTogglesState(true);
    analysisListenButton.getProperties().set(juce::Identifier("ajerryRoundListen"), true);
    analysisListenButton.setColour(juce::TextButton::buttonColourId, red);
    analysisListenButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff8b0000));
    analysisListenButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    analysisListenButton.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    analysisListenButton.setTooltip("LISTEN - GATE measures room noise; EQ analyses the spectrum; other pages reveal their existing live analysis");
    analysisListenButton.onClick = [this]
    {
        const bool listening = analysisListenButton.getToggleState();
        if (activeTab == 0)
        {
            audioProcessor.gateListenEnabled.store(listening, std::memory_order_release);
            if (listening)
                audioProcessor.gateListenResetRequested.store(true, std::memory_order_release);
        }
        else if (activeTab == 2)
        {
            audioProcessor.eqListenEnabled.store(listening, std::memory_order_release);
            if (listening)
                audioProcessor.eqListenResetRequested.store(true, std::memory_order_release);
        }
        else if (activeTab >= 3 && activeTab <= 7)
        {
            // Other modules expose only their existing live waveform/quality
            // telemetry here; LISTEN never invents additional suggestions.
            audioProcessor.analysisTelemetryEnabled.store(listening, std::memory_order_release);
        }
        else
        {
            analysisListenButton.setToggleState(false, juce::dontSendNotification);
        }
        repaint();
    };
    addAndMakeVisible(analysisListenButton);

    const juce::StringArray names { "1 GATE", "2 SPOT", "3 EQ", "4 COMP",
                                    "5 SOFTEN", "6 DOUBLER", "7 DELAY", "8 REVERB" };
    for (int i = 0; i < 8; ++i)
    {
        tabButtons[(size_t) i] = std::make_unique<juce::TextButton>(names[i]);
        auto* button = tabButtons[(size_t) i].get();
        button->getProperties().set(juce::Identifier("ajerryTabButton"), true);
        button->setLookAndFeel(&flatButtonLookAndFeel);
        button->setClickingTogglesState(false);
        button->onClick = [this, i] { setActiveTab(i); };
        addAndMakeVisible(*button);
    }
    // Store each parameter's normalized factory value so the marker points
    // straight up at the default setting. SPOT alone uses the master 7 o'clock marker.
    const auto setKnobReference = [this](juce::Slider& knob, const char* parameterId,
                                         bool spotMarker = false)
    {
        const auto* parameter = audioProcessor.parameters.getParameter(parameterId);
        const float defaultPosition = parameter != nullptr ? parameter->getDefaultValue() : 0.5f;
        knob.getProperties().set(juce::Identifier("ajerryDefaultPosition"), defaultPosition);
        knob.getProperties().set(juce::Identifier("ajerrySpotMarker"), spotMarker);
    };

    const char* gateIds[] { AjerryParameters::gateThreshold, AjerryParameters::gateRange };
    const char* gateNames[] { "THRESHOLD", "RANGE" };
    for (size_t i = 0; i < gateKnobs.size(); ++i)
    {
        gateKnobs[i] = std::make_unique<juce::Slider>();
        auto& knob = *gateKnobs[i];
        knob.setName(gateNames[i]);
        knob.getProperties().set(juce::Identifier("ajerryGateStyle"), true);
        setKnobReference(knob, gateIds[i]);
        knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        knob.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        knob.setLookAndFeel(&knobLookAndFeel);
        knob.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
        knob.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(0xff0a0a0a));
        knob.setColour(juce::Slider::textBoxOutlineColourId, juce::Colour(0xffffd700));
        addAndMakeVisible(knob);
        gateKnobAttachments[i] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            audioProcessor.parameters, gateIds[i], knob);
    }
    const char* spotIds[] { AjerryParameters::spotAmount, AjerryParameters::spotSpeed };
    const char* spotNames[] { "AMOUNT", "SPEED" };
    for (size_t i = 0; i < spotKnobs.size(); ++i)
    {
        spotKnobs[i] = std::make_unique<juce::Slider>();
        auto& knob = *spotKnobs[i];
        knob.setName(spotNames[i]);
        setKnobReference(knob, spotIds[i], true);
        knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        knob.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        knob.setLookAndFeel(&knobLookAndFeel);
        knob.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
        knob.setColour(juce::Slider::textBoxBackgroundColourId, black);
        knob.setColour(juce::Slider::textBoxOutlineColourId, gold);
        addAndMakeVisible(knob);
        spotKnobAttachments[i] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            audioProcessor.parameters, spotIds[i], knob);
    }
    spotLockButton.setLookAndFeel(&flatButtonLookAndFeel);
    spotLockButton.setClickingTogglesState(false);
    spotLockButton.setColour(juce::TextButton::buttonColourId, blue);
    spotLockButton.setColour(juce::TextButton::buttonOnColourId, blue);
    spotLockButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    spotLockButton.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    spotLockButton.setTooltip("Transfer the detected key and scale into the SPOT KEY and SCALE selections");
    spotLockButton.onClick = [this]
    {
        if (!audioProcessor.spotCandidateKeyValid.load(std::memory_order_acquire))
            return;
        const int candidateKey = audioProcessor.spotCandidateKey.load(std::memory_order_relaxed);
        const int candidateScale = audioProcessor.spotCandidateScale.load(std::memory_order_relaxed);
        if (candidateKey < 0 || candidateKey > 11 || candidateScale < 0 || candidateScale > 1)
            return;
        auto* keyParameter = dynamic_cast<juce::AudioParameterChoice*>(
            audioProcessor.parameters.getParameter(AjerryParameters::spotKey));
        auto* scaleParameter = dynamic_cast<juce::AudioParameterChoice*>(
            audioProcessor.parameters.getParameter(AjerryParameters::spotScale));
        auto* lockParameter = audioProcessor.parameters.getParameter(AjerryParameters::spotLock);
        if (keyParameter == nullptr || scaleParameter == nullptr || lockParameter == nullptr)
            return;

        // Publish both musical constraints before setting the lock flag. The
        // audio thread therefore cannot observe a newly locked root with the
        // previous scale. Keep the manual-edit callbacks suppressed throughout.
        isProgrammaticSpotKeyUpdate_ = true;
        keyParameter->setValueNotifyingHost(keyParameter->getNormalisableRange().convertTo0to1(
            static_cast<float>(candidateKey)));
        scaleParameter->setValueNotifyingHost(scaleParameter->getNormalisableRange().convertTo0to1(
            static_cast<float>(candidateScale)));
        lockParameter->setValueNotifyingHost(1.0f);
        isProgrammaticSpotKeyUpdate_ = false;
        spotLockButton.setToggleState(true, juce::dontSendNotification);
    };
    addAndMakeVisible(spotLockButton);
    spotLockAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        audioProcessor.parameters, AjerryParameters::spotLock, spotLockButton);

    const char* spotChoiceIds[] { AjerryParameters::spotKey, AjerryParameters::spotScale };
    const juce::StringArray spotItems[] {
        { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" },
        { "Major", "Minor", "Chromatic" }
    };
    for (size_t i = 0; i < spotChoices.size(); ++i)
    {
        spotChoices[i] = std::make_unique<juce::ComboBox>();
        spotChoices[i]->addItemList(spotItems[i], 1);
        spotChoices[i]->setColour(juce::ComboBox::backgroundColourId, black);
        spotChoices[i]->setColour(juce::ComboBox::textColourId, gold);
        spotChoices[i]->setColour(juce::ComboBox::outlineColourId, gold);
        addAndMakeVisible(*spotChoices[i]);
        spotChoiceAttachments[i] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            audioProcessor.parameters, spotChoiceIds[i], *spotChoices[i]);
    }
    // User edits to either musical constraint invalidate the previously locked key.
    // Attachment-driven/programmatic synchronization is suppressed by JUCE's
    // dontSendNotification path; the explicit guard protects our own key transfer.
    spotChoices[0]->onChange = [this] { clearSpotLockOnManualEdit(); };
    spotChoices[1]->onChange = [this] { clearSpotLockOnManualEdit(); };

    const char* modeIds[] { AjerryParameters::softenMode, AjerryParameters::doublerMode };
    const juce::StringArray modeItems[] {
        { "Guitar", "Vocals", "Mix Bus" },
        { "Verse", "Chorus", "Rap", "Trap", "Hook" }
    };
    for (size_t group = 0; group < modeButtons.size(); ++group)
    {
        for (int item = 0; item < modeItems[group].size(); ++item)
        {
            auto& button = modeButtons[group][static_cast<size_t>(item)];
            button = std::make_unique<juce::TextButton>(modeItems[group][item]);
            button->setLookAndFeel(&flatButtonLookAndFeel);
            button->setClickingTogglesState(false);
            button->setColour(juce::TextButton::buttonColourId, black);
            button->setColour(juce::TextButton::buttonOnColourId, blue);
            button->setColour(juce::TextButton::textColourOffId, gold);
            button->setColour(juce::TextButton::textColourOnId, juce::Colours::white);
            button->onClick = [this, group, item, parameterId = juce::String(modeIds[group])]
            {
                if (auto* parameter = audioProcessor.parameters.getParameter(parameterId))
                    parameter->setValueNotifyingHost(parameter->getNormalisableRange().convertTo0to1(
                        static_cast<float>(item)));
                for (size_t index = 0; index < modeButtons[group].size(); ++index)
                    if (modeButtons[group][index] != nullptr)
                        modeButtons[group][index]->setToggleState(static_cast<int>(index) == item,
                                                                  juce::dontSendNotification);
            };
            addAndMakeVisible(*button);
        }
    }
    const char* mixAmountIds[] { AjerryParameters::softenAmount, AjerryParameters::doublerMix };
    const char* mixAmountNames[] { "AMOUNT", "MIX" };
    for (size_t i = 0; i < mixAmountKnobs.size(); ++i)
    {
        mixAmountKnobs[i] = std::make_unique<juce::Slider>();
        auto& knob = *mixAmountKnobs[i];
        knob.setName(mixAmountNames[i]);
        setKnobReference(knob, mixAmountIds[i]);
        knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        knob.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        knob.setLookAndFeel(&knobLookAndFeel);
        knob.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
        knob.setColour(juce::Slider::textBoxBackgroundColourId, black);
        knob.setColour(juce::Slider::textBoxOutlineColourId, gold);
        addAndMakeVisible(knob);
        mixAmountAttachments[i] =
            std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
                audioProcessor.parameters, mixAmountIds[i], knob);
    }
    const char* compIds[] { AjerryParameters::compThreshold, AjerryParameters::compRatio, AjerryParameters::compGain };
    const char* compNames[] { "THRESHOLD", "RATIO", "GAIN NORMAL" };
    for (size_t i = 0; i < compKnobs.size(); ++i)
    {
        compKnobs[i] = std::make_unique<juce::Slider>();
        auto& knob = *compKnobs[i];
        knob.setName(compNames[i]);
        setKnobReference(knob, compIds[i]);
        knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        knob.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        knob.setLookAndFeel(&knobLookAndFeel);
        knob.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
        knob.setColour(juce::Slider::textBoxBackgroundColourId, black);
        knob.setColour(juce::Slider::textBoxOutlineColourId, gold);
        addAndMakeVisible(knob);
        compKnobAttachments[i] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            audioProcessor.parameters, compIds[i], knob);
    }
    const char* delayIds[] { AjerryParameters::delayTime, AjerryParameters::delayAmount };
    const char* delayNames[] { "TIME", "DELAY" };
    for (size_t i = 0; i < delayKnobs.size(); ++i)
    {
        delayKnobs[i] = std::make_unique<juce::Slider>();
        auto& knob = *delayKnobs[i];
        knob.setName(delayNames[i]);
        setKnobReference(knob, delayIds[i]);
        knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        knob.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        knob.setLookAndFeel(&knobLookAndFeel);
        knob.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
        knob.setColour(juce::Slider::textBoxBackgroundColourId, black);
        knob.setColour(juce::Slider::textBoxOutlineColourId, gold);
        addAndMakeVisible(knob);
        delayKnobAttachments[i] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            audioProcessor.parameters, delayIds[i], knob);
    }
    reverbAmountKnob = std::make_unique<juce::Slider>();
    reverbAmountKnob->setName("REVERB");
    setKnobReference(*reverbAmountKnob, AjerryParameters::reverbAmount);
    reverbAmountKnob->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    reverbAmountKnob->setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    reverbAmountKnob->setLookAndFeel(&knobLookAndFeel);
    reverbAmountKnob->setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
    reverbAmountKnob->setColour(juce::Slider::textBoxBackgroundColourId, black);
    reverbAmountKnob->setColour(juce::Slider::textBoxOutlineColourId, gold);
    addAndMakeVisible(*reverbAmountKnob);
    reverbAmountAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        audioProcessor.parameters, AjerryParameters::reverbAmount, *reverbAmountKnob);
    reverbRoomKnob = std::make_unique<juce::Slider>();
    reverbRoomKnob->setName("TIME / SIZE");
    reverbRoomKnob->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    reverbRoomKnob->setRange(0.0, 3.0, 1.0);
    reverbRoomKnob->setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    reverbRoomKnob->textFromValueFunction = [](double value)
    {
        const juce::String rooms[] { "SMALL ROOM", "STUDIO", "HALL", "CATHEDRAL" };
        return rooms[juce::jlimit(0, 3, juce::roundToInt(value))];
    };
    reverbRoomKnob->setLookAndFeel(&knobLookAndFeel);
    reverbRoomKnob->setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
    reverbRoomKnob->setColour(juce::Slider::textBoxBackgroundColourId, black);
    reverbRoomKnob->setColour(juce::Slider::textBoxOutlineColourId, gold);
    reverbRoomKnob->onValueChange = [this]
    {
        if (auto* parameter = dynamic_cast<juce::AudioParameterChoice*>(
                audioProcessor.parameters.getParameter(AjerryParameters::reverbRoom)))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(
                static_cast<float>(juce::roundToInt(reverbRoomKnob->getValue()))));
    };
    if (auto* parameter = dynamic_cast<juce::AudioParameterChoice*>(
            audioProcessor.parameters.getParameter(AjerryParameters::reverbRoom)))
    {
        reverbRoomKnob->setValue(parameter->getIndex(), juce::dontSendNotification);
        // Hall (choice index 2 of 4) is the master factory default. Keep its
        // indicator at 12 o'clock at that default, while the dial remains live
        // when the user selects Small Room, Studio or Cathedral.
        reverbRoomKnob->getProperties().set(
            juce::Identifier("ajerryDefaultPosition"),
            reverbRoomKnob->valueToProportionOfLength(2.0));
    }
    addAndMakeVisible(*reverbRoomKnob);

    const char* eqIds[] {
        AjerryParameters::eqHighPass, AjerryParameters::eqLowPass,
        "eq.low.gain", "eq.low.freq", "eq.low.q",
        "eq.lowmid.gain", "eq.lowmid.freq", "eq.lowmid.q",
        "eq.mid.gain", "eq.mid.freq", "eq.mid.q",
        "eq.high.gain", "eq.high.freq", "eq.high.q"
    };
    const char* eqNames[] {
        "HP", "LP", "LOW GAIN", "LOW FREQ", "LOW Q",
        "LOW-MID GAIN", "LOW-MID FREQ", "LOW-MID Q",
        "MID GAIN", "MID FREQ", "MID Q", "HIGH GAIN", "HIGH FREQ", "HIGH Q"
    };
    for (size_t i = 0; i < eqKnobs.size(); ++i)
    {
        eqKnobs[i] = std::make_unique<juce::Slider>();
        auto& knob = *eqKnobs[i];
        knob.setName(eqNames[i]);
        setKnobReference(knob, eqIds[i]);
        knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        if (i < 2)
            knob.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        else
        {
            knob.getProperties().set(juce::Identifier("ajerryCompactEqControl"), true);
            knob.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        }
        knob.setLookAndFeel(&knobLookAndFeel);
        knob.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white);
        knob.setColour(juce::Slider::textBoxBackgroundColourId, black);
        knob.setColour(juce::Slider::textBoxOutlineColourId, gold);
        addAndMakeVisible(knob);
        eqKnobAttachments[i] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            audioProcessor.parameters, eqIds[i], knob);
    }
    // Capture each parameter's actual startup position so every flat knob points
    // straight up at its master-reference default; SPOT points down-left at 7 o'clock.
    const auto setMasterPointerDefault = [this](juce::Slider& slider, bool isSpot = false)
    {
        slider.getProperties().set(juce::Identifier("ajerryDefaultPosition"),
                                   slider.valueToProportionOfLength(slider.getValue()));
        slider.getProperties().set(juce::Identifier("ajerrySpotMarker"), isSpot);

        // Professional interaction: every rotary is keyboard-focusable, has a
        // value popup while adjusting, and double-click returns to its startup value.
        slider.setMouseDragSensitivity(180);
        slider.setDoubleClickReturnValue(true, slider.getValue());
        slider.setPopupDisplayEnabled(true, true, this);
        slider.setTooltip(slider.getName() + " - drag to adjust; double-click to reset");
        slider.setWantsKeyboardFocus(true);
    };
    for (auto& knob : gateKnobs) if (knob != nullptr) setMasterPointerDefault(*knob);
    for (auto& knob : spotKnobs) if (knob != nullptr) setMasterPointerDefault(*knob, true);
    for (auto& knob : mixAmountKnobs) if (knob != nullptr) setMasterPointerDefault(*knob);
    for (auto& knob : compKnobs) if (knob != nullptr) setMasterPointerDefault(*knob);
    for (auto& knob : delayKnobs) if (knob != nullptr) setMasterPointerDefault(*knob);
    for (auto& knob : eqKnobs) if (knob != nullptr) setMasterPointerDefault(*knob);
    if (reverbAmountKnob != nullptr) setMasterPointerDefault(*reverbAmountKnob);
    if (reverbRoomKnob != nullptr)
    {
        reverbRoomKnob->setMouseDragSensitivity(180);
        reverbRoomKnob->setDoubleClickReturnValue(true, 2.0);
        reverbRoomKnob->setPopupDisplayEnabled(true, true, this);
        reverbRoomKnob->setTooltip("TIME / SIZE - drag to choose Small Room, Studio, Hall or Cathedral");
        reverbRoomKnob->setWantsKeyboardFocus(true);
    }

    bypassButton.setLookAndFeel(&flatButtonLookAndFeel);
    bypassButton.getProperties().set(juce::Identifier("ajerryBypassButton"), true);
    bypassButton.setClickingTogglesState(true);
    addChildComponent(bypassButton);

    // EQ suggestions are populated only by a completed worker-thread capture.
    applyEqSuggestionButton.setLookAndFeel(&flatButtonLookAndFeel);
    applyEqSuggestionButton.setColour(juce::TextButton::buttonColourId, blue);
    applyEqSuggestionButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    applyEqSuggestionButton.setTooltip("Apply the measured HP / LP suggestions from the latest EQ LISTEN capture");
    applyEqSuggestionButton.setEnabled(false);
    applyEqSuggestionButton.onClick = [this]
    {
        if (!audioProcessor.eqAnalysisComplete.load(std::memory_order_acquire))
            return;
        const float suggestedHp = audioProcessor.eqSuggestedHighPassHz.load(std::memory_order_relaxed);
        const float suggestedLp = audioProcessor.eqSuggestedLowPassHz.load(std::memory_order_relaxed);
        if (!std::isfinite(suggestedHp) || !std::isfinite(suggestedLp)
            || suggestedHp < 20.0f || suggestedHp > 20000.0f
            || suggestedLp < 20.0f || suggestedLp > 20000.0f
            || suggestedHp >= suggestedLp)
            return;
        if (auto* hp = audioProcessor.parameters.getParameter(AjerryParameters::eqHighPass))
            hp->setValueNotifyingHost(hp->getNormalisableRange().convertTo0to1(suggestedHp));
        if (auto* lp = audioProcessor.parameters.getParameter(AjerryParameters::eqLowPass))
            lp->setValueNotifyingHost(lp->getNormalisableRange().convertTo0to1(suggestedLp));
    };
    addAndMakeVisible(applyEqSuggestionButton);

    presetSelectButton.setLookAndFeel(&flatButtonLookAndFeel);
    presetSelectButton.getProperties().set(juce::Identifier("ajerryFooterButton"), true);
    presetSelectButton.getProperties().set(juce::Identifier("ajerryPresetLabel"), true);
    presetSelectButton.setClickingTogglesState(false);
    presetSelectButton.setColour(juce::TextButton::buttonColourId, black);
    presetSelectButton.setColour(juce::TextButton::textColourOffId, gold);
    presetSelectButton.setButtonText("[PRESET 1: " + currentPresetName + "]");
    presetSelectButton.setTooltip("Choose a saved AJERRY preset to load");
    presetSelectButton.onClick = [this] { loadPresetButton.triggerClick(); };

    savePresetButton.setLookAndFeel(&flatButtonLookAndFeel);
    loadPresetButton.setLookAndFeel(&flatButtonLookAndFeel);
    savePresetButton.getProperties().set(juce::Identifier("ajerryFooterButton"), true);
    loadPresetButton.getProperties().set(juce::Identifier("ajerryFooterButton"), true);
    savePresetButton.setTooltip("Save all eight AJERRY stages as a named preset on this computer");
    loadPresetButton.setTooltip("Load a previously saved AJERRY preset");
    savePresetButton.onClick = [this]
    {
        const auto presetDirectory = juce::File::getSpecialLocation(
            juce::File::userApplicationDataDirectory).getChildFile("AJERRY").getChildFile("Presets");
        presetDirectory.createDirectory();
        presetFileChooser = std::make_unique<juce::FileChooser>(
            "Save AJERRY Preset", presetDirectory.getChildFile("My Vocal Preset.ajerry"), "*.ajerry");
        presetFileChooser->launchAsync(
            juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
            [this](const juce::FileChooser& chooser)
            {
                auto file = chooser.getResult();
                if (file == juce::File{}) return;
                if (!file.hasFileExtension("ajerry"))
                    file = file.withFileExtension(".ajerry");
                auto state = audioProcessor.parameters.copyState();
                state.setProperty("stateVersion", AJERRYAudioProcessor::currentStateVersion, nullptr);
                state.setProperty("presetName", file.getFileNameWithoutExtension(), nullptr);
                if (const auto xml = state.createXml(); xml != nullptr && file.replaceWithText(xml->toString()))
                {
                    currentPresetName = file.getFileNameWithoutExtension();
                    audioProcessor.parameters.state.setProperty("presetName", currentPresetName, nullptr);
                    presetSelectButton.setButtonText("[PRESET 1: " + currentPresetName + "]");
                    repaint();
                }
            });
    };
    loadPresetButton.onClick = [this]
    {
        const auto presetDirectory = juce::File::getSpecialLocation(
            juce::File::userApplicationDataDirectory).getChildFile("AJERRY").getChildFile("Presets");
        presetDirectory.createDirectory();
        presetFileChooser = std::make_unique<juce::FileChooser>(
            "Load AJERRY Preset", presetDirectory, "*.ajerry");
        presetFileChooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [this](const juce::FileChooser& chooser)
            {
                const auto file = chooser.getResult();
                if (!file.existsAsFile()) return;
                const auto xml = juce::XmlDocument::parse(file);
                if (xml == nullptr || !xml->hasTagName(audioProcessor.parameters.state.getType().toString()))
                    return;
                const auto sourceState = juce::ValueTree::fromXml(*xml);
                auto state = makeSafePresetState(sourceState, audioProcessor.parameters);
                if (!state.isValid()) return;
                audioProcessor.parameters.replaceState(state);
                currentPresetName = state.getProperty("presetName", file.getFileNameWithoutExtension()).toString();
                presetSelectButton.setButtonText("[PRESET 1: " + currentPresetName + "]");
                repaint();
            });
    };
    loadPresetButton.setEnabled(true);
    addAndMakeVisible(presetSelectButton);
    addAndMakeVisible(savePresetButton);
    addAndMakeVisible(loadPresetButton);

    setActiveTab(0);
    startTimerHz(30);
}

AJERRYAudioProcessorEditor::~AJERRYAudioProcessorEditor()
{
    // Cancel any outstanding native file chooser before the editor is destroyed.
    presetFileChooser.reset();
    for (auto& button : tabButtons)
        if (button != nullptr)
            button->setLookAndFeel(nullptr);
    bypassButton.setLookAndFeel(nullptr);
    analysisListenButton.setLookAndFeel(nullptr);
    applyEqSuggestionButton.setLookAndFeel(nullptr);
    spotLockButton.setLookAndFeel(nullptr);
    presetSelectButton.setLookAndFeel(nullptr);
    savePresetButton.setLookAndFeel(nullptr);
    loadPresetButton.setLookAndFeel(nullptr);
    for (auto& knob : eqKnobs)
        if (knob != nullptr)
            knob->setLookAndFeel(nullptr);
    for (auto& knob : mixAmountKnobs)
        if (knob != nullptr)
            knob->setLookAndFeel(nullptr);
    if (reverbRoomKnob != nullptr)
        reverbRoomKnob->setLookAndFeel(nullptr);
    for (auto& knob : gateKnobs)
        if (knob != nullptr)
            knob->setLookAndFeel(nullptr);
    for (auto& knob : spotKnobs)
        if (knob != nullptr)
            knob->setLookAndFeel(nullptr);
}

void AJERRYAudioProcessorEditor::clearSpotLockOnManualEdit()
{
    if (isProgrammaticSpotKeyUpdate_)
        return;

    if (auto* lockParameter = audioProcessor.parameters.getParameter(AjerryParameters::spotLock))
    {
        if (lockParameter->getValue() >= 0.5f)
        {
            lockParameter->beginChangeGesture();
            lockParameter->setValueNotifyingHost(0.0f);
            lockParameter->endChangeGesture();
        }
    }
}

void AJERRYAudioProcessorEditor::timerCallback()
{
    const bool listening = audioProcessor.spotListenEnabled.load(std::memory_order_relaxed);
    const bool gateListening = audioProcessor.gateListenEnabled.load(std::memory_order_relaxed);
    const bool eqListening = audioProcessor.eqListenEnabled.load(std::memory_order_relaxed);
    const bool telemetryListening = audioProcessor.analysisTelemetryEnabled.load(std::memory_order_relaxed);
    const bool pageListening = activeTab == 0 ? gateListening
        : activeTab == 2 ? eqListening : activeTab >= 3 ? telemetryListening : false;
    if (analysisListenButton.getToggleState() != pageListening)
        analysisListenButton.setToggleState(pageListening, juce::dontSendNotification);
    applyEqSuggestionButton.setEnabled(
        audioProcessor.eqAnalysisComplete.load(std::memory_order_acquire));
    if (spotListenButton.getToggleState() != listening)
        spotListenButton.setToggleState(listening, juce::dontSendNotification);

    // KEY LOCK is actionable only while the worker has published a valid
    // candidate for the current capture generation. Keep the visible control
    // state synchronized with asynchronous analysis and session cancellation.
    const bool validKeyCandidate = audioProcessor.spotCandidateKeyValid.load(std::memory_order_acquire);
    const int candidateKey = audioProcessor.spotCandidateKey.load(std::memory_order_relaxed);
    spotLockButton.setEnabled(validKeyCandidate && candidateKey >= 0 && candidateKey < 12);

    // The master reference keeps the LISTEN label and red circular control unchanged.
    // A completed capture is indicated in the detector status, not by changing the button.
    spotListenButton.setButtonText("LISTEN");

    // Preset state can also change through host state restoration or automation.
    // Update the existing footer label only when its stored name actually changes.
    const juce::String latestPresetName = audioProcessor.parameters.state
        .getProperty("presetName", "---").toString();
    if (latestPresetName != currentPresetName)
    {
        currentPresetName = latestPresetName;
        presetSelectButton.setButtonText("[PRESET 1: " + currentPresetName + "]");
    }

    // Keep choice controls synchronized with host automation and restored state.
    if (reverbRoomKnob != nullptr)
        if (auto* parameter = dynamic_cast<juce::AudioParameterChoice*>(
                audioProcessor.parameters.getParameter(AjerryParameters::reverbRoom)))
            reverbRoomKnob->setValue(parameter->getIndex(), juce::dontSendNotification);

    // AudioProcessorValueTreeState raw values are normalized [0, 1], not
    // discrete choice indices. Read AudioParameterChoice::getIndex() so
    // externally automated SOFTEN/DOUBLER modes select the correct button.
    for (size_t group = 0; group < modeButtons.size(); ++group)
    {
        const auto parameterId = group == 0
            ? AjerryParameters::softenMode : AjerryParameters::doublerMode;
        const auto* parameter = dynamic_cast<const juce::AudioParameterChoice*>(
            audioProcessor.parameters.getParameter(parameterId));
        const int selected = parameter != nullptr ? parameter->getIndex() : 0;
        const int count = group == 0 ? 3 : 5;
        for (int item = 0; item < count; ++item)
        {
            auto& button = modeButtons[group][static_cast<size_t>(item)];
            if (button == nullptr)
                continue;
            const bool active = item == selected;
            button->setToggleState(active, juce::dontSendNotification);
            button->setColour(juce::TextButton::buttonColourId, active ? blue : black);
            button->setColour(juce::TextButton::textColourOffId,
                              active ? juce::Colours::white : gold);
        }
    }

    repaint();
}

void AJERRYAudioProcessorEditor::setActiveTab(int index)
{
    const int previousTab = activeTab;
    activeTab = juce::jlimit(0, 7, index);

    // A page change cancels an unfinished capture on the page being left.
    // This prevents hidden GATE/SPOT sessions from continuing in the background.
    if (previousTab == 0 && activeTab != 0)
    {
        audioProcessor.gateListenEnabled.store(false, std::memory_order_release);
        analysisListenButton.setToggleState(false, juce::dontSendNotification);
    }
    if (previousTab == 1 && activeTab != 1)
    {
        audioProcessor.spotListenEnabled.store(false, std::memory_order_release);
        spotListenButton.setToggleState(false, juce::dontSendNotification);
    }
    if (previousTab == 2 && activeTab != 2)
        audioProcessor.eqListenEnabled.store(false, std::memory_order_release);
    if (previousTab >= 3 && previousTab <= 7 && activeTab != previousTab)
        audioProcessor.analysisTelemetryEnabled.store(false, std::memory_order_release);
    if (activeTab != 0 && activeTab != 2 && previousTab != activeTab)
    {
        analysisListenButton.setToggleState(false, juce::dontSendNotification);
        audioProcessor.analysisTelemetryEnabled.store(false, std::memory_order_release);
    }
    else if (activeTab == 2)
        analysisListenButton.setToggleState(
            audioProcessor.eqListenEnabled.load(std::memory_order_acquire),
            juce::dontSendNotification);
    bypassAttachment.reset();
    const char* bypassIds[] {
        AjerryParameters::gateBypass, AjerryParameters::spotBypass, AjerryParameters::eqBypass,
        AjerryParameters::compBypass, AjerryParameters::softenBypass, AjerryParameters::doublerBypass,
        AjerryParameters::delayBypass, AjerryParameters::reverbBypass
    };
    bypassButton.setButtonText("BYPASS");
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
    const int tabY = 60, tabH = 52, gap = 4, tabW = 119;
    for (int i = 0; i < 8; ++i)
        tabButtons[(size_t) i]->setBounds(10 + i * (tabW + gap), tabY, tabW, tabH);
    // One real, parameter-attached BYPASS control per page; never paint a duplicate.
    bypassButton.setBounds(activeTab == 2 ? juce::Rectangle<int>(311, 620, 140, 32)
                                          : juce::Rectangle<int>(430, 715, 140, 32));
    bypassButton.setColour(juce::TextButton::buttonColourId, black);
    bypassButton.setColour(juce::TextButton::textColourOffId, gold);
    bypassButton.setColour(juce::TextButton::textColourOnId, gold);
    bypassButton.setVisible(true);
    applyEqSuggestionButton.setBounds(65, 352, 165, 30);
    applyEqSuggestionButton.setVisible(activeTab == 2);
    presetSelectButton.setBounds(300, 783, 290, 20);
    savePresetButton.setBounds(610, 784, 62, 20);
    loadPresetButton.setBounds(680, 784, 62, 20);
    const juce::Rectangle<int> gateBounds[] {
        { 588, 294, 144, 198 }, { 763, 294, 144, 198 }
    };
    for (size_t i = 0; i < gateKnobs.size(); ++i)
    {
        gateKnobs[i]->setBounds(gateBounds[i]);
        gateKnobs[i]->setVisible(activeTab == 0);
    }
    const juce::Rectangle<int> spotBounds[] { { 625, 367, 90, 120 }, { 780, 367, 90, 120 } };
    for (size_t i = 0; i < spotKnobs.size(); ++i)
    {
        spotKnobs[i]->setBounds(spotBounds[i]);
        spotKnobs[i]->setVisible(activeTab == 1);
    }
    spotListenButton.setBounds(65, 195, 70, 70);
    spotListenButton.setVisible(activeTab == 1);

    // Master LISTEN placement: GATE is 120 px and centred in its left panel;
    // the remaining processing pages use the 70 px upper-left control.
    const juce::Rectangle<int> analysisListenBounds[] {
        { 199, 260, 120, 120 }, // GATE
        { 91, 185, 70, 70 },    // EQ - clear of the headphone mark beside it
        { 55, 190, 70, 70 },    // COMP
        { 55, 190, 70, 70 },    // SOFTEN
        { 55, 185, 70, 70 },    // DOUBLER
        { 55, 190, 70, 70 },    // DELAY
        { 55, 190, 70, 70 }     // REVERB
    };
    const int analysisTabIndices[] { 0, 2, 3, 4, 5, 6, 7 };
    const auto listenIndex = std::find(std::begin(analysisTabIndices),
                                       std::end(analysisTabIndices), activeTab);
    if (listenIndex != std::end(analysisTabIndices))
    {
        const auto index = static_cast<size_t>(std::distance(std::begin(analysisTabIndices), listenIndex));
        analysisListenButton.setBounds(analysisListenBounds[index]);
        analysisListenButton.setVisible(true);
    }
    else
    {
        analysisListenButton.setVisible(false);
    }
    spotLockButton.setBounds(165, 350, 180, 34);
    spotLockButton.setVisible(activeTab == 1);
    spotChoices[0]->setBounds(590, 555, 300, 26);
    spotChoices[1]->setBounds(590, 590, 300, 26);
    for (auto& choice : spotChoices)
        choice->setVisible(activeTab == 1);
    for (size_t group = 0; group < modeButtons.size(); ++group)
    {
        const int count = group == 0 ? 3 : 5;
        const int buttonX = group == 0 ? 80 : 95;
        const int buttonWidth = group == 0 ? 180 : 160;
        const int buttonHeight = group == 0 ? 38 : 34;
        const int buttonGap = group == 0 ? 12 : 8;
        const int startY = group == 0 ? 340 : 292;
        const auto parameterId = group == 0
            ? AjerryParameters::softenMode : AjerryParameters::doublerMode;
        const auto* parameter = dynamic_cast<const juce::AudioParameterChoice*>(
            audioProcessor.parameters.getParameter(parameterId));
        const int selected = parameter != nullptr ? parameter->getIndex() : 0;
        for (int item = 0; item < count; ++item)
        {
            auto& button = modeButtons[group][static_cast<size_t>(item)];
            if (button == nullptr)
                continue;
            button->setBounds(buttonX, startY + item * (buttonHeight + buttonGap), buttonWidth, buttonHeight);
            button->setToggleState(item == selected, juce::dontSendNotification);
            button->setColour(juce::TextButton::buttonColourId, item == selected ? blue : black);
            button->setColour(juce::TextButton::textColourOffId, item == selected ? juce::Colours::white : gold);
            button->setVisible(activeTab == (group == 0 ? 4 : 5));
        }
    }
    const juce::Rectangle<int> mixAmountBounds[] { { 443, 299, 90, 120 }, { 443, 299, 90, 120 } };
    for (size_t i = 0; i < mixAmountKnobs.size(); ++i)
    {
        mixAmountKnobs[i]->setBounds(mixAmountBounds[i]);
        mixAmountKnobs[i]->setVisible(activeTab == (i == 0 ? 4 : 5));
    }
    const juce::Rectangle<int> compBounds[] { { 41, 340, 90, 120 }, { 131, 340, 90, 120 }, { 221, 340, 90, 120 } };
    for (size_t i = 0; i < compKnobs.size(); ++i)
    {
        compKnobs[i]->setBounds(compBounds[i]);
        compKnobs[i]->setVisible(activeTab == 3);
    }
    const juce::Rectangle<int> delayBounds[] { { 130, 359, 90, 120 }, { 443, 359, 90, 120 } };
    for (size_t i = 0; i < delayKnobs.size(); ++i)
    {
        delayKnobs[i]->setBounds(delayBounds[i]);
        delayKnobs[i]->setVisible(activeTab == 6);
    }
    reverbRoomKnob->setBounds(130, 359, 90, 120);
    reverbRoomKnob->setVisible(activeTab == 7);
    if (auto* parameter = dynamic_cast<juce::AudioParameterChoice*>(
            audioProcessor.parameters.getParameter(AjerryParameters::reverbRoom)))
        reverbRoomKnob->setValue(parameter->getIndex(), juce::dontSendNotification);
    reverbAmountKnob->setBounds(443, 359, 90, 120);
    reverbAmountKnob->setVisible(activeTab == 7);
    eqKnobs[0]->setBounds(336, 229, 90, 120);
    eqKnobs[1]->setBounds(336, 404, 90, 120);
    eqKnobs[0]->setVisible(activeTab == 2);
    eqKnobs[1]->setVisible(activeTab == 2);
    for (size_t i = 2; i < eqKnobs.size(); ++i)
    {
        const int band = static_cast<int>((i - 2) / 3);
        const int control = static_cast<int>((i - 2) % 3);
        eqKnobs[i]->setBounds(600 + control * 120, 407 + band * 59, 92, 58);
        eqKnobs[i]->setVisible(activeTab == 2);
    }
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
    // Master reference: centered 22 px screen subheading immediately
    // below the navigation row and above the main workspace.
    g.drawText(screenTitles[activeTab], 250, 113, 500, 22, juce::Justification::centred);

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
    g.drawLine(1.0f, 778.0f, 999.0f, 778.0f, 1.0f);
}

void AJERRYAudioProcessorEditor::drawHeader(juce::Graphics& g)
{
    g.setColour(gold);
    g.setFont(uiFont(28));
    g.drawText("AJERRY", 18, 8, 250, 40, juce::Justification::centredLeft);
    const auto meter = [&g](int x, const juce::String& label, float linearPeak)
    {
        g.setFont(uiFont(10));
        // The master reference specifies white IN/OUT labels above the live meters.
        g.setColour(juce::Colours::white);
        g.drawText(label, x, 2, 110, 12, juce::Justification::centred);
        // Master reference uses exactly three contiguous colour zones: 50/25/25.
        constexpr float meterWidth = 110.0f;
        g.setColour(green);
        g.fillRect((float) x, 18.0f, meterWidth * 0.5f, 10.0f);
        g.setColour(yellow);
        g.fillRect((float) x + meterWidth * 0.5f, 18.0f, meterWidth * 0.25f, 10.0f);
        g.setColour(meterRed);
        g.fillRect((float) x + meterWidth * 0.75f, 18.0f, meterWidth * 0.25f, 10.0f);

        // Convert the live peak to a -60..0 dB pointer position.
        const float db = juce::Decibels::gainToDecibels(juce::jmax(0.0f, linearPeak), -60.0f);
        const float position = juce::jmap(juce::jlimit(-60.0f, 0.0f, db), -60.0f, 0.0f, 0.0f, 1.0f);

        // Clamp the live peak pointer so its full triangle remains visible at either end.
        const float pointerX = juce::jlimit((float)x + 5.0f, (float)x + meterWidth - 5.0f,
                                            (float)x + position * meterWidth);
        juce::Path pointer;
        pointer.addTriangle(pointerX - 5.0f, 13.0f, pointerX + 5.0f, 13.0f,
                            pointerX, 18.0f);
        g.setColour(juce::Colours::white);
        g.fillPath(pointer);
    };
    meter(700, "IN", audioProcessor.inputPeakLinear.load(std::memory_order_relaxed));
    meter(820, "OUT", audioProcessor.outputPeakLinear.load(std::memory_order_relaxed));
    g.setColour(gold);
    g.drawEllipse(945.0f, 5.0f, 45.0f, 45.0f, 2.0f);
    g.setFont(uiFont(18));
    g.drawText("AJ", 945, 5, 45, 45, juce::Justification::centred);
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
                                           bool gateStyle, bool spotMarker)
{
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
    const float angle = spotMarker ? juce::MathConstants<float>::pi * 0.75f
                                   : -juce::MathConstants<float>::halfPi;
    const float markerLength = gateStyle ? 30.0f : 25.0f;
    g.drawLine(cx, cy, cx + std::cos(angle) * markerLength,
               cy + std::sin(angle) * markerLength, gateStyle ? 4.0f : 3.0f);
    g.setFont(uiFont(11)); g.setColour(juce::Colours::white);
    g.drawText(value, (int)(cx - d), (int)(cy + d * 0.58f), (int)(d * 2), 20,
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

    // Real block-level audio history replaces the old generated decorative sine.
    // COMP/SOFTEN display the input; DOUBLER/DELAY/REVERB display processed output.
    const bool useOutput = activeTab == 5 || activeTab == 6 || activeTab == 7;
    const auto& history = useOutput ? audioProcessor.outputLevelHistory
                                    : audioProcessor.inputLevelHistory;
    const int writePosition = audioProcessor.levelHistoryWritePosition.load(std::memory_order_relaxed);
    const float centreY = r.getCentreY();
    const float halfHeight = r.getHeight() * 0.42f;
    juce::Path upper;
    juce::Path lower;
    bool hasSignal = false;

    for (int i = 0; i < AJERRYAudioProcessor::waveformHistorySize; ++i)
    {
        const int index = (writePosition + i) % AJERRYAudioProcessor::waveformHistorySize;
        const float level = juce::jlimit(0.0f, 1.0f,
            history[static_cast<size_t>(index)].load(std::memory_order_relaxed));
        const float x = r.getX() + r.getWidth() * static_cast<float>(i)
                                      / static_cast<float>(AJERRYAudioProcessor::waveformHistorySize - 1);
        const float amplitude = level * halfHeight;
        const float top = centreY - amplitude;
        const float bottom = centreY + amplitude;
        if (i == 0)
        {
            upper.startNewSubPath(x, top);
            lower.startNewSubPath(x, bottom);
        }
        else
        {
            upper.lineTo(x, top);
            lower.lineTo(x, bottom);
        }
        hasSignal = hasSignal || level > 1.0e-5f;
    }

    g.setColour(blue);
    g.strokePath(upper, juce::PathStrokeType(1.8f));
    if (stereo)
    {
        g.setColour(juce::Colour(0xff48a6ff));
        g.strokePath(lower, juce::PathStrokeType(1.8f));
    }
    else
    {
        g.setColour(blue.withAlpha(0.55f));
        g.strokePath(lower, juce::PathStrokeType(1.2f));
    }

    g.setColour(juce::Colours::white.withAlpha(0.65f));
    g.drawHorizontalLine(static_cast<int>(centreY), r.getX(), r.getRight());
    if (!hasSignal)
    {
        g.setFont(uiFont(10));
        g.setColour(juce::Colours::white.withAlpha(0.7f));
        g.drawText("WAITING FOR AUDIO", r.toNearestInt(), juce::Justification::centred);
    }
}

void AJERRYAudioProcessorEditor::drawLearningMeter(juce::Graphics& g, juce::Rectangle<float> r,
                                                     float position)
{
    g.setFont(uiFont(9)); g.setColour(juce::Colours::white);
    const float w = r.getWidth();
    // Master scale: -12 to 0, with -12..-6 green, -6..-3 yellow, -3..0 red.
    // This is setting quality feedback, never a loudness meter.
    const juce::String labels[] { "-12", "-9", "-6", "-3", "0" };
    const float xs[] { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
    for (int i = 0; i < 5; ++i)
        g.drawText(labels[i], (int)(r.getX() + w * xs[i] - 12), (int)r.getY() - 16, 24, 14,
                   juce::Justification::centred);
    g.setColour(green); g.fillRect(r.getX(), r.getY(), w * 0.5f, r.getHeight());
    g.setColour(yellow); g.fillRect(r.getX() + w * 0.5f, r.getY(), w * 0.25f, r.getHeight());
    g.setColour(meterRed); g.fillRect(r.getX() + w * 0.75f, r.getY(), w * 0.25f, r.getHeight());
    const float px = juce::jlimit(r.getX() + 8.0f, r.getRight() - 8.0f,
                                  r.getX() + w * juce::jlimit(0.0f, 1.0f, position));
    juce::Path pointer; pointer.addTriangle(px - 8, r.getY() - 10, px + 8, r.getY() - 10, px, r.getY());
    g.setColour(juce::Colours::white); g.fillPath(pointer);
    g.setFont(uiFont(9));
    g.setColour(green); g.drawText("GOOD", (int)r.getX(), (int)r.getBottom() + 3, (int)(w * .5f), 14, juce::Justification::centred);
    g.setColour(yellow); g.drawText("CAREFUL", (int)(r.getX() + w * .5f), (int)r.getBottom() + 3, (int)(w * .25f), 14, juce::Justification::centred);
    g.setColour(meterRed); g.drawText("TOO MUCH", (int)(r.getX() + w * .75f), (int)r.getBottom() + 3, (int)(w * .25f), 14, juce::Justification::centred);
}

void AJERRYAudioProcessorEditor::drawFooter(juce::Graphics& g, const juce::String& text,
                                              bool)
{
    // BYPASS is a live APVTS-attached component positioned by resized().
    // Footer painting is reserved for the separator and reference text.
    g.setColour(gold); g.drawLine(1.0f, 752.0f, 999.0f, 752.0f, 1.0f);
    g.setColour(juce::Colours::white); g.setFont(uiFont(11));
    g.drawFittedText(text, 12, 755, 976, 16, juce::Justification::centred, 1);
}

void AJERRYAudioProcessorEditor::drawGate(juce::Graphics& g)
{
    drawPanel(g, { 28, 160, 462, 520 }, "ROOM NOISE / GATE STATUS");
    drawPanel(g, { 510, 160, 462, 520 }, "GATE CONTROLS");
    // The existing LISTEN control now captures exactly one minute of room noise.
    const bool gateListening = audioProcessor.gateListenEnabled.load(std::memory_order_relaxed);
    const bool gateComplete = audioProcessor.gateAnalysisComplete.load(std::memory_order_acquire);
    const auto captured = audioProcessor.gateListenSamplesCaptured.load(std::memory_order_relaxed);
    const auto target = static_cast<std::uint64_t>(std::max(1.0, audioProcessor.getSampleRate() * 60.0));
    const float progress = target > 0 ? juce::jlimit(0.0f, 100.0f,
        100.0f * static_cast<float>(captured) / static_cast<float>(target)) : 0.0f;
    const juce::String thresholdText = gateComplete
        ? juce::String(audioProcessor.gateSuggestedThresholdDb.load(std::memory_order_relaxed), 1) + " dB" : "---";
    const juce::String rangeText = gateComplete
        ? juce::String(audioProcessor.gateSuggestedRangeDb.load(std::memory_order_relaxed), 1) + " dB" : "---";
    const juce::String statusText = gateComplete ? "Room-noise analysis complete"
        : gateListening ? "LISTENING: " + juce::String(progress, 0) + "% - KEEP QUIET"
                        : "Press LISTEN to analyse room noise for 1 minute";
    g.setFont(uiFont(11)); g.setColour(juce::Colours::white);
    g.drawFittedText("Listen to room noise 1 min\nSUGGESTED THRESHOLD: " + thresholdText
                     + "\nSUGGESTED RANGE: " + rangeText + "\n" + statusText
                     + "\nSuggestion Only\nYou Set It Yourself",
                     70, 400, 380, 130, juce::Justification::centred, 6);
    g.setColour(gold); g.drawRect(48, 565, 422, 90, 1);
    g.drawVerticalLine(259, 565, 655);
    const bool gateOpen = audioProcessor.gateCurrentlyOpen.load(std::memory_order_relaxed);
    g.setFont(uiFont(13));
    g.setColour(gateOpen ? green : juce::Colours::white);
    g.drawText("GATE OPEN", 48, 590, 211, 30, juce::Justification::centred);
    g.setColour(gateOpen ? juce::Colours::white : meterRed);
    g.drawText("GATE CLOSED", 259, 590, 211, 30, juce::Justification::centred);
    // Live APVTS-attached rotary component supplies the THRESHOLD control.
    // Live APVTS-attached rotary component supplies the RANGE control.
    drawFooter(g, "TIP: Gate cuts room noise between words / Step 1 of 8 - AJERRY GATE PRO - CLEAN + CUT - Attack Hold Release AUTO - Always ON");
}

void AJERRYAudioProcessorEditor::drawSpot(juce::Graphics& g)
{
    drawPanel(g, { 28, 135, 450, 545 }, "BEAT KEY DETECTOR");
    drawPanel(g, { 498, 135, 474, 545 }, "VOCAL AUTO-TUNE");

    g.setFont(uiFont(13)); g.setColour(gold);
    g.drawText("LIVE DETECTOR STATUS", 150, 190, 270, 24, juce::Justification::centredLeft);

    const float bpm = audioProcessor.detectedBpm.load(std::memory_order_relaxed);
    const float confidence = audioProcessor.beatConfidence.load(std::memory_order_relaxed);
    const bool listening = audioProcessor.spotListenEnabled.load(std::memory_order_relaxed);
    const bool detected = bpm > 0.0f && confidence >= 0.12f;
    const bool locked = audioProcessor.spotAnalysisLocked.load(std::memory_order_acquire);
    g.setFont(uiFont(12)); g.setColour(juce::Colours::white);
    // Display only a key candidate derived from valid MPM pitch-class evidence.
    static const juce::String keyNames[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const bool keyValid = audioProcessor.spotCandidateKeyValid.load(std::memory_order_acquire);
    const int candidateKey = audioProcessor.spotCandidateKey.load(std::memory_order_relaxed);
    const int candidateScale = audioProcessor.spotCandidateScale.load(std::memory_order_relaxed);
    const juce::String keyText = keyValid && candidateKey >= 0 && candidateKey < 12
        ? "KEY: " + keyNames[candidateKey] + (candidateScale == 1 ? " Minor" : " Major")
        : "KEY: --";
    g.drawText(keyText, 150, 220, 270, 22, juce::Justification::centredLeft);
    g.drawText((listening || locked) && detected ? "BPM: " + juce::String(bpm, 1) : "BPM: --",
               150, 246, 125, 22, juce::Justification::centredLeft);
    g.drawText((listening || locked) && (detected || confidence > 0.0f || locked)
                        ? "CONFIDENCE: " + juce::String(confidence * 100.0f, 0) + (detected ? "%" : "% (LOW)")
                        : "CONFIDENCE: --",
               150, 272, 270, 22, juce::Justification::centredLeft);
    g.setFont(uiFont(11)); g.setColour(locked ? green : gold);
    g.drawText(locked ? "ANALYSIS LOCKED - 60 SECONDS COMPLETE"
                      : listening ? "BEAT ANALYSIS: TRACKING - 60 SECOND CAPTURE"
                                  : "AUTO APPLIED: WAITING FOR LISTEN",
               150, 304, 300, 22, juce::Justification::centredLeft);
    const int pianoX = 555, pianoY = 195;
    constexpr int pianoWidth = 408;
    constexpr float whiteKeyWidth = static_cast<float>(pianoWidth) / 7.0f;
    int selectedKey = 0;
    int selectedScale = 0;
    if (const auto* keyParameter = dynamic_cast<const juce::AudioParameterChoice*>(
            audioProcessor.parameters.getParameter(AjerryParameters::spotKey)))
        selectedKey = keyParameter->getIndex();
    if (const auto* scaleParameter = dynamic_cast<const juce::AudioParameterChoice*>(
            audioProcessor.parameters.getParameter(AjerryParameters::spotScale)))
        selectedScale = scaleParameter->getIndex();

    // Render a real one-octave piano: seven white keys with five shorter
    // black keys. Both key colours follow the live KEY and SCALE selectors.
    constexpr int majorIntervals[] { 0, 2, 4, 5, 7, 9, 11 };
    constexpr int minorIntervals[] { 0, 2, 3, 5, 7, 8, 10 };
    const auto isInScale = [selectedKey, selectedScale, &majorIntervals, &minorIntervals](int note)
    {
        const int interval = (note - selectedKey + 12) % 12;
        return selectedScale == 2
            || (selectedScale == 1
                ? std::find(std::begin(minorIntervals), std::end(minorIntervals), interval)
                    != std::end(minorIntervals)
                : std::find(std::begin(majorIntervals), std::end(majorIntervals), interval)
                    != std::end(majorIntervals));
    };
    constexpr int whiteNotes[] { 0, 2, 4, 5, 7, 9, 11 };
    for (int i = 0; i < 7; ++i)
    {
        const auto x = static_cast<float>(pianoX) + static_cast<float>(i) * whiteKeyWidth;
        g.setColour(isInScale(whiteNotes[i]) ? green : juce::Colours::white);
        g.fillRect(x, static_cast<float>(pianoY), whiteKeyWidth, 95.0f);
        g.setColour(black);
        g.drawRect(x, static_cast<float>(pianoY), whiteKeyWidth, 95.0f, 1.0f);
    }
    constexpr int blackNotes[] { 1, 3, 6, 8, 10 };
    constexpr float blackKeyWidth = 27.0f;
    constexpr float blackKeyHeight = 57.0f;
    constexpr float blackKeyCenters[] {
        whiteKeyWidth, 2.0f * whiteKeyWidth, 4.0f * whiteKeyWidth,
        5.0f * whiteKeyWidth, 6.0f * whiteKeyWidth
    };
    for (int i = 0; i < 5; ++i)
    {
        const float x = static_cast<float>(pianoX) + blackKeyCenters[i] - blackKeyWidth * 0.5f;
        g.setColour(isInScale(blackNotes[i]) ? green : juce::Colour(0xff171717));
        g.fillRect(x, static_cast<float>(pianoY), blackKeyWidth, blackKeyHeight);
        g.setColour(gold);
        g.drawRect(x, static_cast<float>(pianoY), blackKeyWidth, blackKeyHeight, 1.0f);
    }
    // Live rotary slider attached to SPOT amount parameter.
    // Live rotary slider attached to SPOT speed parameter.
    g.setFont(uiFont(12)); g.setColour(gold);
    // The labels sit immediately beside the existing live selectors, preserving
    // their master-reference bounds while making KEY and SCALE unambiguous.
    g.setFont(uiFont(11));
    g.setColour(gold);
    g.drawText("KEY:", 545, 557, 40, 22, juce::Justification::centredLeft);
    g.drawText("SCALE:", 535, 592, 50, 22, juce::Justification::centredLeft);
    // KEY and SCALE selectors remain live APVTS-attached ComboBoxes.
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
    // The live EQ LISTEN control is a child component.

    g.setFont(uiFont(11));
    g.setColour(gold);
    g.drawText("HP / LP SUGGESTION", 35, 275, 224, 22, juce::Justification::centred);
    g.setFont(uiFont(10));
    g.setColour(juce::Colours::white);
    const bool suggestionReady = audioProcessor.eqAnalysisComplete.load(std::memory_order_acquire);
    const bool suggestionRunning = audioProcessor.eqListenEnabled.load(std::memory_order_relaxed);
    juce::String suggestionText = "HP: ---\nLP: ---";
    if (suggestionReady)
    {
        const float suggestedHp = audioProcessor.eqSuggestedHighPassHz.load(std::memory_order_relaxed);
        const float suggestedLp = audioProcessor.eqSuggestedLowPassHz.load(std::memory_order_relaxed);
        suggestionText = "HP: " + juce::String(juce::roundToInt(suggestedHp)) + " Hz\nLP: "
            + juce::String(juce::roundToInt(suggestedLp)) + " Hz";
    }
    else if (suggestionRunning)
        suggestionText = "ANALYSING...\nPLEASE WAIT";
    g.drawFittedText(suggestionText, 48, 300, 198, 44,
                     juce::Justification::centred, 2);
    // APPLY SUGGESTION is a live button component positioned in this panel.

    g.setFont(uiFont(11));
    g.setColour(gold);
    g.drawText("LEARNING METER", 35, 435, 224, 20, juce::Justification::centred);
    // Meter position is published by the audio thread from post-EQ headroom
    // and the active gain/Q profile; it is not a copy of a knob position.
    const float eqLearningPosition = audioProcessor.eqLearningPosition.load(std::memory_order_relaxed);
    drawLearningMeter(g, { 42, 485, 210, 16 }, eqLearningPosition);
    g.setFont(uiFont(9));
    g.setColour(juce::Colours::white);
    g.drawFittedText("Pointer follows EQ balance and boost/cut amount - not loudness.",
                     38, 530, 218, 34, juce::Justification::centred, 2);

    drawPanel(g, { 286, 135, 190, 545 }, "FILTERS");
    // Live APVTS-attached rotary components supply HP and LP filter controls.
    // The real APVTS-attached BYPASS button is placed in this FILTERS box by resized().
    // Do not paint a second, non-interactive label over the live control.

    drawPanel(g, { 490, 135, 482, 230 }, "EQ GRAPH");
    g.setColour(juce::Colour(0xff14315b));
    for (int i = 1; i < 8; ++i)
        g.drawHorizontalLine(145 + i * 24, 500, 962);
    for (int i = 1; i < 12; ++i)
        g.drawVerticalLine(500 + i * 38, 145, 355);
    // Live response preview: read the same APVTS values used by the DSP.
    // The curve is a visual estimate of HP/LP filtering and the four parametric bands.
    const auto readParameter = [this](const juce::String& id, float fallback)
    {
        if (const auto* value = audioProcessor.parameters.getRawParameterValue(id))
            return value->load(std::memory_order_relaxed);
        return fallback;
    };
    const char* bandNames[] { "low", "lowmid", "mid", "high" };
    const juce::Colour dots[] {
        juce::Colours::cyan, green, juce::Colours::orange, juce::Colours::purple
    };
    const float hp = readParameter(AjerryParameters::eqHighPass, 80.0f);
    const float lp = readParameter(AjerryParameters::eqLowPass, 16000.0f);
    const auto responseAt = [&](float frequency)
    {
        const float logFrequency = std::log10(juce::jmax(20.0f, frequency));
        float gainDb = 0.0f;
        if (frequency < hp)
            gainDb -= juce::jlimit(0.0f, 18.0f, 18.0f * std::log10(hp / frequency));
        if (frequency > lp)
            gainDb -= juce::jlimit(0.0f, 18.0f, 18.0f * std::log10(frequency / lp));
        for (int band = 0; band < 4; ++band)
        {
            const juce::String prefix = juce::String("eq.") + bandNames[band] + ".";
            const float centre = readParameter(prefix + "freq", 1000.0f);
            const float q = juce::jmax(0.1f, readParameter(prefix + "q", 0.8f));
            const float width = juce::jmax(0.025f, 0.22f / q);
            const float distance = (logFrequency - std::log10(juce::jmax(20.0f, centre))) / width;
            gainDb += readParameter(prefix + "gain", 0.0f) * std::exp(-0.5f * distance * distance);
        }
        return juce::jlimit(-12.0f, 12.0f, gainDb);
    };
    juce::Path curve;
    for (int point = 0; point <= 120; ++point)
    {
        const float proportion = (float) point / 120.0f;
        const float frequency = 20.0f * std::pow(1000.0f, proportion);
        const float x = 505.0f + proportion * 455.0f;
        const float y = 250.0f - responseAt(frequency) * 7.0f;
        if (point == 0)
            curve.startNewSubPath(x, y);
        else
            curve.lineTo(x, y);
    }
    g.setColour(gold);
    g.strokePath(curve, juce::PathStrokeType(2.0f));
    for (int band = 0; band < 4; ++band)
    {
        const juce::String prefix = juce::String("eq.") + bandNames[band] + ".";
        const float centre = readParameter(prefix + "freq", 1000.0f);
        const float proportion = juce::jlimit(0.0f, 1.0f, std::log10(centre / 20.0f) / 3.0f);
        const float x = 505.0f + proportion * 455.0f;
        const float y = 250.0f - responseAt(centre) * 7.0f;
        g.setColour(dots[band]);
        g.fillEllipse(x - 6.0f, y - 6.0f, 12.0f, 12.0f);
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
            juce::ignoreUnused(controls[j]); // Live APVTS-attached controls occupy this row.
        }
    }

    drawFooter(g,
        "Step 3 of 8 - AJERRY EQ PRO - HP cuts low rumble - LP cuts high hiss - GAIN boosts / cuts - FREQ picks frequency - Q picks width",
        false);
}

void AJERRYAudioProcessorEditor::drawComp(juce::Graphics& g)
{
    drawPanel(g, { 22, 135, 300, 545 }, "COMPRESSOR CONTROLS");
    // The live LISTEN control is a child component.
    // Threshold, ratio and gain-normal are live APVTS-attached rotary controls.
    drawPanel(g, { 338, 135, 300, 545 }, "GAIN REDUCTION");
    g.setFont(uiFont(9)); g.setColour(juce::Colours::white);
    const juce::String reductionLabels[] { "0", "-3", "-6", "-9", "-12" };
    const float reductionLabelPositions[] { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
    for (int i = 0; i < 5; ++i)
    {
        const int labelX = juce::roundToInt(355.0f + 264.0f * reductionLabelPositions[i]);
        g.drawText(reductionLabels[i], labelX - 12, 300, 24, 18, juce::Justification::centred);
    }
    g.setColour(green); g.fillRect(355, 325, 66, 16);
    g.setColour(yellow); g.fillRect(421, 325, 66, 16);
    g.setColour(meterRed); g.fillRect(487, 325, 132, 16);
    const float reductionDb = audioProcessor.gainReductionDb.load(std::memory_order_relaxed);
    const float meterPosition = juce::jlimit(0.0f, 1.0f, reductionDb / 12.0f);
    const float pointerX = 355.0f + meterPosition * 264.0f;
    juce::Path p; p.addTriangle(pointerX - 8.0f, 307.0f, pointerX + 8.0f, 307.0f, pointerX, 325.0f);
    g.setColour(juce::Colours::white); g.fillPath(p);
    g.setFont(uiFont(9)); g.setColour(green); g.drawText("GOOD", 355, 348, 66, 18, juce::Justification::centred);
    g.setColour(yellow); g.drawText("CAREFUL", 421, 348, 66, 18, juce::Justification::centred);
    g.setColour(meterRed); g.drawText("TOO MUCH", 487, 348, 132, 18, juce::Justification::centred);
    g.setFont(uiFont(11)); g.setColour(gold);
    g.drawFittedText("Stage 1  GENTLE LA-2A\nSoft, smooth, catches gently first\n\nStage 2  CATCHER 1176\nFaster, catches peaks\n\nBoth stages share the work for natural control.",
                     355, 410, 265, 210, juce::Justification::centred, 8);
    drawPanel(g, { 654, 135, 318, 545 }, "ANALYSIS");
    if (audioProcessor.analysisTelemetryEnabled.load(std::memory_order_relaxed))
        drawWaveform(g, { 675, 230, 275, 300 });
    drawFooter(g, "Step 4 of 8 - AJERRY COMP PRO - THRESHOLD decides when - RATIO decides how hard - GAIN NORMAL puts volume back");
}

void AJERRYAudioProcessorEditor::drawSoften(juce::Graphics& g)
{
    drawPanel(g, { 22, 135, 300, 470 }, "MODE");
    // The live LISTEN control is a child component.
    // Mode selection is a live parameter-attached ComboBox.
    drawPanel(g, { 338, 135, 300, 470 }, "AMOUNT");
    // Live APVTS-attached rotary component supplies the SOFTEN amount.
    drawPanel(g, { 654, 135, 318, 470 }, "ANALYSIS - HARSHNESS / ESSES");
    if (audioProcessor.analysisTelemetryEnabled.load(std::memory_order_relaxed))
        drawWaveform(g, { 675, 240, 275, 300 });
    drawPanel(g, { 22, 620, 950, 70 }, "LEARNING METER - SOFTENING QUALITY");
    const float softenLearningPosition = audioProcessor.softenLearningPosition.load(std::memory_order_relaxed);
    drawLearningMeter(g, { 150, 660, 690, 16 }, softenLearningPosition);
    drawFooter(g, "Step 5 of 8 - AJERRY SOFTEN PRO - MODE picks source - AMOUNT softens harshness");
}

void AJERRYAudioProcessorEditor::drawDoubler(juce::Graphics& g)
{
    drawPanel(g, { 22, 135, 300, 470 }, "MODE");
    // Mode selection is a live parameter-attached ComboBox.
    drawPanel(g, { 338, 135, 300, 470 }, "MIX");
    // Live APVTS-attached rotary component supplies the DOUBLER mix.
    drawPanel(g, { 654, 135, 318, 470 }, "OUTPUT - DOUBLED VOICE / STEREO");
    if (audioProcessor.analysisTelemetryEnabled.load(std::memory_order_relaxed))
        drawWaveform(g, { 675, 235, 275, 315 }, true);
    drawPanel(g, { 22, 620, 950, 70 }, "LEARNING METER - DOUBLER WIDTH QUALITY");
    const float doublerLearningPosition = audioProcessor.doublerLearningPosition.load(std::memory_order_relaxed);
    drawLearningMeter(g, { 150, 660, 690, 16 }, doublerLearningPosition);
    drawFooter(g, "Step 6 of 8 - AJERRY DOUBLER PRO - Select vocal section mode - Adjust MIX for stereo width and thickness");
}

void AJERRYAudioProcessorEditor::drawDelay(juce::Graphics& g)
{
    drawPanel(g, { 22, 135, 300, 545 }, "TIME / SPEED");
    // The live LISTEN control is a child component.
    // TIME and DELAY are live APVTS-attached rotary controls.
    drawPanel(g, { 338, 135, 300, 545 }, "DELAY / ECHO");
    drawPanel(g, { 654, 135, 318, 545 }, "ANALYSIS");
    if (audioProcessor.analysisTelemetryEnabled.load(std::memory_order_relaxed))
        drawWaveform(g, { 675, 240, 275, 300 });
    drawFooter(g, "Step 7 of 8 - AJERRY DELAY PRO - TIME controls speed - DELAY controls echo amount");
}

void AJERRYAudioProcessorEditor::drawReverb(juce::Graphics& g)
{
    drawPanel(g, { 22, 135, 300, 545 }, "TIME / SIZE");
    // The live LISTEN control is a child component.
    // Room selection is a live APVTS-attached ComboBox.
    drawPanel(g, { 338, 135, 300, 545 }, "REVERB / ROOM");
    // Reverb amount is a live APVTS-attached rotary control.
    drawPanel(g, { 654, 135, 318, 545 }, "ANALYSIS - DECAY TAIL");
    if (audioProcessor.analysisTelemetryEnabled.load(std::memory_order_relaxed))
        drawWaveform(g, { 675, 240, 275, 300 });
    drawFooter(g, "Step 8 of 8 - AJERRY REVERB PRO - TIME shows room name - REVERB keeps voice clear");
}
