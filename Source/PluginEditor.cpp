#include "PluginEditor.h"

namespace
{
    constexpr juce::uint32 gold = 0xFFFFD700;
    constexpr juce::uint32 black = 0xFF000000;
    constexpr juce::uint32 green = 0xFF22CC66;

    // These IDs are defined by AjerryVST3AudioProcessor::createParameterLayout().
    // Gate, SPOTON and EQ retain the two-control locked face; later modules use three.
    // Only expose controls present in the locked reference face.
    // Additional DSP parameters remain available internally and are not remapped.
    const char* const parameterIds[8][3] = {
        {"gate", "gateRange", nullptr},
        {"tune", "tuneSpeed", nullptr},
        {"hp", "lp", nullptr},
        {"threshold", "ratio", "gain"},
        {"soften", nullptr, nullptr},
        {"doubler", nullptr, nullptr},
        {"delayTime", "delayMix", nullptr},
        {"reverbTime", "reverbMix", nullptr}
    };

    const char* const knobNames[8][3] = {
        {"THRESHOLD", "RANGE", ""},
        {"AMOUNT", "SPEED", ""},
        {"HIGH-PASS", "LOW-PASS", ""},
        {"THRESHOLD", "RATIO", "GAIN"},
        {"AMOUNT", "", ""},
        {"AMOUNT", "", ""},
        {"TIME / SPEED", "DELAY / ECHO", ""},
        {"TIME / SIZE", "REVERB / ROOM", ""}
    };

    const char* const footerText[8] = {
        "Step 1 of 8 - Attack / Hold / Release remain automatic",
        "SPOTON - Beat grid and voiced-pitch analysis are separate",
        "AJERRY EQ PRO - HP removes rumble, LP reduces hiss",
        "AJERRY COMP PRO - Serial dynamics controls - normal gain staging",
        "AJERRY SOFTEN - Harshness / esses control",
        "AJERRY DOUBLER - Doubled voice / stereo amount",
        "AJERRY SIMPLE DELAY - Time controls speed; delay controls echo amount",
        "AJERRY IMPROVED REVERB - Time sets room size; reverb keeps voice clear"
    };
}

void AjerryVST3AudioProcessorEditor::GoldKnobLookAndFeel::drawRotarySlider(
    juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
    float rotaryStartAngle, float rotaryEndAngle, juce::Slider&)
{
    const float diameter = (float)juce::jmin(width, height) * 0.78f;
    const float cx = (float)x + (float)width * 0.5f;
    const float cy = (float)y + (float)height * 0.5f;
    const float outer = diameter * 0.5f;
    const float inner = outer * 0.78f;
    juce::Path gear;
    constexpr int teeth = 48;
    for (int i = 0; i < teeth; ++i)
    {
        const float angle = juce::MathConstants<float>::twoPi * (float)i / (float)teeth
                          - juce::MathConstants<float>::halfPi;
        const float radius = (i % 4 < 2) ? outer : outer * 0.94f;
        const juce::Point<float> point(cx + radius * std::cos(angle), cy + radius * std::sin(angle));
        if (i == 0) gear.startNewSubPath(point); else gear.lineTo(point);
    }
    gear.closeSubPath();
    g.setColour(juce::Colour(0xFFFFD700));
    g.fillPath(gear);
    g.setColour(juce::Colour(0xFF8A6D1A));
    g.strokePath(gear, juce::PathStrokeType(1.2f));
    g.setColour(juce::Colour(0xFF000000));
    g.fillEllipse(cx - inner, cy - inner, inner * 2.0f, inner * 2.0f);

    const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);
    const float markerLength = inner * 0.78f;
    g.setColour(juce::Colour(0xFFFFD700));
    g.drawLine(cx, cy, cx + std::sin(angle) * markerLength,
               cy - std::cos(angle) * markerLength, 3.0f);
    g.fillEllipse(cx - 3.0f, cy - 3.0f, 6.0f, 6.0f);
}

AjerryVST3AudioProcessorEditor::AjerryVST3AudioProcessorEditor(AjerryVST3AudioProcessor& p)
    : juce::AudioProcessorEditor(&p), proc(p)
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
        knobs[i].setLookAndFeel(&goldKnobLookAndFeel);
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
    scaleBox.addItemList(juce::StringArray{"Major","Minor","Chromatic"},1);
    scaleAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.parameters,"tuneScale",scaleBox);
    keyBox.setColour(juce::ComboBox::textColourId,juce::Colour(gold));
    keyBox.setColour(juce::ComboBox::backgroundColourId,juce::Colour(black));
    keyBox.setColour(juce::ComboBox::outlineColourId,juce::Colour(gold).withAlpha(0.5f));
    scaleBox.setColour(juce::ComboBox::textColourId,juce::Colour(gold));
    scaleBox.setColour(juce::ComboBox::backgroundColourId,juce::Colour(black));
    scaleBox.setColour(juce::ComboBox::outlineColourId,juce::Colour(gold).withAlpha(0.5f));
    keyBox.setVisible(false); scaleBox.setVisible(false);

    addAndMakeVisible(bypassButton);
    bypassButton.setButtonText("BYPASS");
    bypassButton.setClickingTogglesState(true);
    bypassButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xFF8A6D1A));
    bypassButton.setColour(juce::TextButton::textColourOnId, juce::Colour(black));
    bypassButton.setColour(juce::TextButton::textColourOffId, juce::Colour(gold));
    bypassAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc.parameters, "bypass", bypassButton);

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

    activeKnobCount = index == 3 ? 3 :
                      (index == 4 || index == 5) ? 1 :
                      (index == 6 || index == 7) ? 2 : 2;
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
    keyBox.setVisible(currentTab==1);
    scaleBox.setVisible(currentTab==1);

    static const juce::String infoText[8] = {
        "GATE - Threshold and attenuation range | Attack / Release are automatic",
        "SPOTON - Amount, speed, musical key and scale selection",
        "EQ - High-pass and low-pass filtering | EQ gain remains at its processor default",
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
    const auto goldColour = juce::Colour(gold);
    g.setColour(goldColour);
    g.drawRect(getLocalBounds(), 1);
    const int top = 96;
    const int bottom = 112;
    auto area = juce::Rectangle<int>(14, top, getWidth()-28, getHeight()-top-bottom);
    const int columns = (currentTab <= 1) ? 2 : 3;
    const int colW = area.getWidth()/columns;
    juce::Rectangle<int> panels[3];
    for (int i=0;i<columns;++i) {
        panels[i] = { area.getX()+i*colW+4, area.getY()+4,
                      (i==columns-1 ? area.getRight()-(area.getX()+i*colW) : colW)-8,
                      area.getHeight()-8 };
        g.setColour(goldColour.withAlpha(0.8f));
        g.drawRoundedRectangle(panels[i].toFloat(), 5.0f, 1.2f);
    }
    auto text = [&](juce::Rectangle<int> r, const juce::String& s, int size=14,
                    juce::Justification j=juce::Justification::centred) {
        g.setColour(juce::Colour(0xFFFFE58A));
        g.setFont(juce::Font((float)size, juce::Font::bold));
        g.drawFittedText(s, r, j, 2);
    };
    auto listen = [&](juce::Rectangle<int> r) {
        const int d=58; auto b=juce::Rectangle<int>(r.getCentreX()-d/2,r.getY()+42,d,d);
        g.setColour(juce::Colour(0xFFB51F25)); g.fillEllipse(b.toFloat());
        g.setColour(juce::Colours::white); g.setFont(juce::Font(12.0f,juce::Font::bold));
        g.drawFittedText("LISTEN",b,juce::Justification::centred,1);
    };
    auto meter = [&](int y, const juce::String& heading) {
        text({24,y,getWidth()-48,20},heading,13);
        const int x=95,w=getWidth()-190;
        g.setColour(juce::Colour(0xFF26B85A)); g.fillRect(x,y+25,w/3,12);
        g.setColour(juce::Colour(0xFFFFC928)); g.fillRect(x+w/3,y+25,w/3,12);
        g.setColour(juce::Colour(0xFFE23B35)); g.fillRect(x+2*w/3,y+25,w/3,12);
        g.setColour(juce::Colours::white);
        juce::Path pointer; pointer.addTriangle((float)(x+w/3), (float)(y+17),
            (float)(x+w/3-7),(float)(y+7),(float)(x+w/3+7),(float)(y+7));
        g.fillPath(pointer);
        text({x,y+39,w,16},"0       -3       -6       -12       -18",10);
        text({x,y+55,w,16},"GREEN GOOD     /     YELLOW CAREFUL     /     RED TOO MUCH",10);
    };
    if (currentTab==0) {
        auto p=panels[0]; text(p.removeFromTop(30),"ROOM NOISE ANALYSIS");
        listen(p); text({p.getX()+8,p.getY()+108,p.getWidth()-16,22},"Listen to room noise 1 min",11);
        text({p.getX()+8,p.getY()+138,p.getWidth()-16,24},"SUGGESTED THRESHOLD: ---",12);
        text({p.getX()+8,p.getY()+164,p.getWidth()-16,24},"SUGGESTED RANGE: ---",12);
        text({p.getX()+8,p.getY()+190,p.getWidth()-16,34},"Press LISTEN to show suggestion\nSuggestion Only, You Set It Yourself",10);
        text({p.getX()+8,p.getBottom()-58,p.getWidth()-16,42},"GATE OPEN       |       GATE CLOSED",11);
        text(panels[1].removeFromTop(30),"GATE CONTROLS");
        text({panels[1].getX()+8,panels[1].getBottom()-48,panels[1].getWidth()-16,30},"THRESHOLD  /  RANGE",11);
    } else if (currentTab==1) {
        auto p=panels[0]; text(p.removeFromTop(30),"BEAT + KEY DETECTOR"); listen(p);
        text({p.getX()+8,p.getY()+108,p.getWidth()-16,24},"DETECTED KEY: --     SCALE: --",12);
        text({p.getX()+8,p.getY()+135,p.getWidth()-16,22},"BPM: --     CONFIDENCE: --",12);
        text({p.getX()+8,p.getY()+162,p.getWidth()-16,22},"KEY LOCK: NOT ENGAGED",12);
        text({p.getX()+8,p.getBottom()-62,p.getWidth()-16,46},"AUTO DETECT KEY - 1 MIN\nLOCK THIS KEY     DETECTED: --",10);
        auto q=panels[1]; text(q.removeFromTop(28),"VOCAL AUTO-TUNE");
        const int pianoY=q.getY()+38, keyW=(q.getWidth()-20)/12;
        for(int i=0;i<12;++i){juce::Rectangle<int> k(q.getX()+10+i*keyW,pianoY,keyW-1,42);
            g.setColour((i==0||i==2||i==4||i==5||i==7)?juce::Colour(0xFF27B86B):juce::Colours::white);
            g.fillRect(k);g.setColour(juce::Colours::black);g.drawRect(k);}
        text({q.getX()+8,q.getBottom()-52,q.getWidth()-16,20},"AMOUNT       SPEED",11);
    } else if (currentTab==2) {
        text(panels[0].removeFromTop(30),"VOCAL LISTEN + SUGGESTIONS"); listen(panels[0]);
        text({panels[0].getX()+8,panels[0].getY()+108,panels[0].getWidth()-16,52},
             "SUGGESTED HIGH-PASS: 80Hz\nSUGGESTED LOW-PASS: 16kHz",11);
        text({panels[0].getX()+8,panels[0].getY()+164,panels[0].getWidth()-16,34},"Press LISTEN to show suggestion\nSuggestion Only, You Set It Yourself",9);
        text(panels[0].reduced(8).withY(panels[0].getBottom()-55).withHeight(40),"APPLY SUGGESTION",11);
        text(panels[1].removeFromTop(30),"HIGH-PASS / LOW-PASS");
        text(panels[2].removeFromTop(30),"ANALYSIS - EQ CURVE");
        auto graph=panels[2].reduced(18,48);
        g.setColour(juce::Colour(0xFF163D68));g.fillRect(graph);
        g.setColour(juce::Colour(0xFF6EA9D9));
        for(int i=1;i<5;++i)g.drawHorizontalLine(graph.getY()+i*graph.getHeight()/5,(float)graph.getX(),(float)graph.getRight());
        for(int i=1;i<5;++i)g.drawVerticalLine(graph.getX()+i*graph.getWidth()/5,(float)graph.getY(),(float)graph.getBottom());
        juce::Path curve;curve.startNewSubPath((float)graph.getX(),(float)(graph.getCentreY()+25));
        curve.cubicTo((float)(graph.getX()+graph.getWidth()*.25f),(float)graph.getCentreY(),
                      (float)(graph.getX()+graph.getWidth()*.7f),(float)(graph.getCentreY()-20),
                      (float)graph.getRight(),(float)(graph.getCentreY()-10));
        g.setColour(goldColour);g.strokePath(curve,juce::PathStrokeType(2.0f));
        const juce::Colour dots[4]={juce::Colours::cyan,juce::Colours::limegreen,juce::Colours::orange,juce::Colours::violet};
        for(int i=0;i<4;++i){g.setColour(dots[i]);g.fillEllipse((float)(graph.getX()+20+i*(graph.getWidth()-40)/3-5),(float)(graph.getCentreY()-5),10,10);}
        text({panels[2].getX(),graph.getBottom()+2,panels[2].getWidth(),18},"20Hz       100Hz       1kHz       10kHz       20kHz",8);
        text({panels[2].getX(),graph.getY()-20,panels[2].getWidth(),16},"+12dB       +6dB       0dB       -6dB       -12dB",8);
        text({panels[2].getX(),graph.getBottom()+18,panels[2].getWidth(),18},"LOW 120Hz 0dB   |   LOW-MID 400Hz 0dB",8);
        text({panels[2].getX(),graph.getBottom()+34,panels[2].getWidth(),18},"MID 1kHz 0dB   |   HIGH 5kHz 0dB",8);
    } else {
        const juce::String names[8]={"","","","COMPRESSOR","SOFTEN","DOUBLER","DELAY / ECHO","REVERB / ROOM"};
        text(panels[0].removeFromTop(30),currentTab==3?"THRESHOLD":currentTab==4?"MODE":currentTab==5?"MODE":currentTab==6?"TIME / SPEED":"TIME / SIZE");
        text(panels[1].removeFromTop(30),currentTab==3?"RATIO":currentTab==4?"AMOUNT":currentTab==5?"AMOUNT":currentTab==6?"DELAY / ECHO":"REVERB / ROOM");
        text(panels[2].removeFromTop(30),currentTab==3?"GAIN NORMAL":"ANALYSIS");
        if(currentTab==3){
            text({panels[1].getX()+8,panels[1].getBottom()-90,panels[1].getWidth()-16,70},
                 "Stage 1 GENTLE LA-2A -> Stage 2 CATCHER 1176\nSERIAL INSIDE - ONE COMPRESSOR DOES BOTH",9);
            text({panels[2].getX()+8,panels[2].getBottom()-60,panels[2].getWidth()-16,48},"GAIN NORMAL - YOU SET IT YOURSELF\nSUGGESTED THRESHOLD: -18  /  RATIO: 3",9);
        } else if(currentTab==4 || currentTab==5){
            text({panels[0].getX()+8,panels[0].getBottom()-60,panels[0].getWidth()-16,48},
                 currentTab==4?"GUITAR     VOCALS     MIX BUS\nVOCALS SELECTED":"VERSE   CHORUS   RAP   TRAP   HOOK\nCHORUS SELECTED",9);
        } else {
            juce::Path wave; const auto r=panels[2].reduced(18,55);
            wave.startNewSubPath((float)r.getX(),(float)r.getCentreY());
            for(int i=1;i<100;++i){float x=(float)r.getX()+r.getWidth()*i/100.0f;
                float env=currentTab==7?std::exp(-i/24.0f):std::exp(-i/45.0f);
                float y=(float)r.getCentreY()+std::sin(i*1.7f)*r.getHeight()*0.35f*env;
                wave.lineTo(x,y);}
            g.setColour(juce::Colour(0xFF43A8FF));g.strokePath(wave,juce::PathStrokeType(2.0f));
        }
    }
    if(currentTab==2) meter(getHeight()-102,"AJERRY LEARNING METER");
    else if(currentTab==3) meter(getHeight()-102,"GAIN REDUCTION METER");
    else if(currentTab==4||currentTab==5) meter(getHeight()-102,"AJERRY LEARNING METER");
    g.setColour(goldColour.withAlpha(0.6f));
    g.drawHorizontalLine(getHeight()-34,18.0f,(float)getWidth()-18.0f);
}

void AjerryVST3AudioProcessorEditor::resized()
{
    auto area=getLocalBounds().reduced(8);
    titleLabel.setBounds(area.removeFromTop(28));
    auto tabs=area.removeFromTop(32);
    const int tabWidth=tabs.getWidth()/8;
    for(int i=0;i<8;++i)
        tabButtons[i].setBounds(tabs.removeFromLeft(i==7?tabs.getWidth():tabWidth).reduced(2));
    subHeaderLabel.setBounds(area.removeFromTop(22));

    const int panelTop=100;
    const int panelBottom=116;
    const int panelX=18;
    const int panelWidth=getWidth()-36;
    const int panelHeight=getHeight()-panelTop-panelBottom;
    const int columns=(currentTab<=1)?2:3;
    juce::Rectangle<int> panels[3];
    const int colWidth=panelWidth/columns;
    for(int i=0;i<columns;++i)
        panels[i]={panelX+i*colWidth+6,panelTop+6,
                   (i==columns-1?panelWidth-i*colWidth:colWidth)-12,panelHeight-12};

    for(int i=0;i<3;++i) {
        knobs[i].setVisible(false);
        knobLabels[i].setVisible(false);
    }
    auto placeKnob=[&](int knob,juce::Rectangle<int> panel,int slot,int slots) {
        const int w=panel.getWidth()/slots;
        auto cell=juce::Rectangle<int>(panel.getX()+slot*w,panel.getY()+42,w,panel.getHeight()-90);
        knobLabels[knob].setBounds(cell.removeFromTop(22));
        knobs[knob].setBounds(cell.withSizeKeepingCentre(116,116));
        knobs[knob].setVisible(true);
        knobLabels[knob].setVisible(true);
    };
    if(currentTab<=1) {
        // The left panel remains the detector/listen area; both rotary controls stay in the right panel.
        placeKnob(0,panels[1],0,2);
        placeKnob(1,panels[1],1,2);
    } else if(currentTab==2) {
        placeKnob(0,panels[1],0,2);
        placeKnob(1,panels[1],1,2);
    } else if(currentTab==3) {
        for(int i=0;i<3;++i)
            placeKnob(i,panels[i],0,1);
    } else if(currentTab==4 || currentTab==5) {
        // Locked SOFTEN / DOUBLER face: one amount knob centered in panel two.
        placeKnob(0,panels[1],0,1);
    } else {
        // Locked DELAY / REVERB face: time/size on left, wet echo/room on middle.
        placeKnob(0,panels[0],0,1);
        placeKnob(1,panels[1],0,1);
    }

    infoLabel.setBounds(18,getHeight()-82,getWidth()-36,18);
    keyBox.setBounds(panels[1].getX()+12,panels[1].getBottom()-74,panels[1].getWidth()-24,24);
    scaleBox.setBounds(panels[1].getX()+12,panels[1].getBottom()-44,panels[1].getWidth()-24,24);
    keyBox.setVisible(currentTab==1);
    scaleBox.setVisible(currentTab==1);
    bypassButton.setBounds(getWidth()/2-60,getHeight()-62,120,24);
    footerLabel.setBounds(10,getHeight()-30,getWidth()-20,20);
}
