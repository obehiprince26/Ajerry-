#pragma once
#include <JuceHeader.h>
#include <array>
#include <memory>
#include "PluginProcessor.h"

// AJERRY 2027 PRO 200 - locked black/gold editor.
// The processor and its parameter IDs remain the source of truth.

class AjerryEQGraph : public juce::Component
{
public:
    explicit AjerryEQGraph(juce::AudioProcessorValueTreeState& s) : state(s) {}
    void paint(juce::Graphics& g) override
    {
        auto r=getLocalBounds().toFloat().reduced(28.0f,18.0f);
        auto plot=r.withTrimmedBottom(26.0f);
        g.setColour(juce::Colour(0xFF071426));g.fillRect(plot);
        g.setColour(juce::Colour(0xFF31506B));
        for(int i=0;i<=4;++i){float y=plot.getY()+plot.getHeight()*(float)i/4.0f;g.drawHorizontalLine((int)y,plot.getX(),plot.getRight());}
        const float marks[5]={20.0f,100.0f,1000.0f,10000.0f,20000.0f};
        for(float f:marks){float x=xForFrequency(f,plot);g.drawVerticalLine((int)x,plot.getY(),plot.getBottom());}
        g.setColour(juce::Colour(0xFFFFD700));
        juce::Path curve;bool first=true;
        for(int px=0;px<=plot.getWidth();++px){float x=plot.getX()+(float)px;float f=frequencyForX(x,plot);float db=0.0f;for(int b=0;b<4;++b){float fc=value(freqIds[b],defaults[b]);float gain=value(gainIds[b],0.0f);float oct=std::log2(juce::jmax(1.0f,f)/juce::jmax(1.0f,fc));db+=gain*std::exp(-0.5f*(oct/0.9f)*(oct/0.9f));}db=juce::jlimit(-12.0f,12.0f,db);float y=plot.getBottom()-(db+12.0f)/24.0f*plot.getHeight();if(first){curve.startNewSubPath(x,y);first=false;}else curve.lineTo(x,y);}
        g.strokePath(curve,juce::PathStrokeType(2.2f));
        for(int b=0;b<4;++b){float f=value(freqIds[b],defaults[b]),db=value(gainIds[b],0.0f);juce::Point<float> p{xForFrequency(f,plot),yForGain(db,plot)};g.setColour(colours[b]);g.fillEllipse(p.x-6.0f,p.y-6.0f,12.0f,12.0f);g.setColour(juce::Colours::white);g.drawEllipse(p.x-6.0f,p.y-6.0f,12.0f,12.0f,1.0f);}
        g.setFont(11.0f);g.setColour(juce::Colour(0xFFFFD700));
        for(int i=0;i<5;++i){float x=xForFrequency(marks[i],plot);juce::String label=marks[i]>=1000.0f?juce::String(marks[i]/1000.0f,marks[i]>=10000.0f?0:1)+"kHz":juce::String((int)marks[i])+"Hz";g.drawText(label,(int)x-24,(int)plot.getBottom()+3,48,16,juce::Justification::centred);}
        const char* labels[4]={"LOW","LOW-MID","MID","HIGH"};for(int i=0;i<4;++i){g.setColour(colours[i]);g.drawText(labels[i],getWidth()/4*i+2,getHeight()-17,getWidth()/4-4,14,juce::Justification::centred);}
    }
    void mouseDown(const juce::MouseEvent& e) override
    {
        auto plot=getLocalBounds().toFloat().reduced(28.0f,18.0f).withTrimmedBottom(26.0f);float best=18.0f;selected=-1;
        for(int b=0;b<4;++b){juce::Point<float> p{xForFrequency(value(freqIds[b],defaults[b]),plot),yForGain(value(gainIds[b],0.0f),plot)};float d=p.getDistanceFrom(e.position);if(d<best){best=d;selected=b;}}
        if(selected>=0){if(auto* p=state.getParameter(freqIds[selected]))p->beginChangeGesture();if(auto* p=state.getParameter(gainIds[selected]))p->beginChangeGesture();mouseDrag(e);}
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        if(selected<0)return;auto plot=getLocalBounds().toFloat().reduced(28.0f,18.0f).withTrimmedBottom(26.0f);
        float f=frequencyForX(juce::jlimit(plot.getX(),plot.getRight(),e.position.x),plot);
        float db=juce::jlimit(-12.0f,12.0f,12.0f-24.0f*(e.position.y-plot.getY())/plot.getHeight());
        setValue(freqIds[selected],f);setValue(gainIds[selected],db);repaint();
    }
    void mouseUp(const juce::MouseEvent&) override
    {
        if(selected>=0){if(auto* p=state.getParameter(freqIds[selected]))p->endChangeGesture();if(auto* p=state.getParameter(gainIds[selected]))p->endChangeGesture();selected=-1;}
    }
private:
    juce::AudioProcessorValueTreeState& state;int selected=-1;
    static constexpr const char* freqIds[4]={"eqLowFreq","eqLowMidFreq","eqMidFreq","eqHighFreq"};
    static constexpr const char* gainIds[4]={"eqLowGain","eqLowMidGain","eqMidGain","eqHighGain"};
    static constexpr float defaults[4]={120.0f,400.0f,1000.0f,5000.0f};
    static constexpr juce::uint32 colours[4]={0xFF25C8FF,0xFF22CC66,0xFFFF9933,0xFFB56BFF};
    float value(const char* id,float fallback) const {auto* p=state.getRawParameterValue(id);return p?p->load():fallback;}
    void setValue(const char* id,float v){if(auto* p=state.getParameter(id))p->setValueNotifyingHost(p->convertTo0to1(v));}
    static float xForFrequency(float f,juce::Rectangle<float> r){float n=(std::log(juce::jlimit(20.0f,20000.0f,f))-std::log(20.0f))/(std::log(20000.0f)-std::log(20.0f));return r.getX()+n*r.getWidth();}
    static float frequencyForX(float x,juce::Rectangle<float> r){float n=juce::jlimit(0.0f,1.0f,(x-r.getX())/r.getWidth());return std::exp(std::log(20.0f)+n*(std::log(20000.0f)-std::log(20.0f)));}
    static float yForGain(float db,juce::Rectangle<float> r){return r.getBottom()-(juce::jlimit(-12.0f,12.0f,db)+12.0f)/24.0f*r.getHeight();}
};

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
    AjerryEQGraph eqGraph;
    juce::Label titleLabel, subHeaderLabel, infoLabel, footerLabel;
    juce::TextButton tabButtons[8];
    juce::String tabNames[8] = {"1 GATE", "2 SPOTON", "3 EQ", "4 COMP", "5 SOFTEN", "6 DOUBLER", "7 DELAY", "8 REVERB"};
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
