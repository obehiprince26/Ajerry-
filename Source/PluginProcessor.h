#pragma once
#include <JuceHeader.h>
#include <array>
#include <atomic>
class AjerryVST3AudioProcessor : public juce::AudioProcessor
{
public:
 AjerryVST3AudioProcessor();
 ~AjerryVST3AudioProcessor() override = default;
 void prepareToPlay(double,int) override;
 void releaseResources() override;
 void processBlock(juce::AudioBuffer<float>&,juce::MidiBuffer&) override;
 juce::AudioProcessorEditor* createEditor() override;
 bool hasEditor() const override {return true;}
 const juce::String getName() const override {return "AJERRY CHANNEL STRIP - Compact";}
 bool acceptsMidi() const override{return false;} bool producesMidi() const override{return false;} bool isMidiEffect() const override{return false;}
 double getTailLengthSeconds() const override{return 3.0;}
 int getNumPrograms() override{return 1;} int getCurrentProgram() override{return 0;} void setCurrentProgram(int) override{}
 const juce::String getProgramName(int) override{return {};} void changeProgramName(int,const juce::String&) override{}
 void getStateInformation(juce::MemoryBlock&) override; void setStateInformation(const void*,int) override;
 juce::AudioProcessorValueTreeState parameters;
 static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
 float meterGR=0.0f;
 std::atomic<float> meterGRPublished{0.0f};
private:
 juce::dsp::IIR::Filter<float> hpFilter,lpFilter,softenFilter[2],eqBandFilters[4];
 std::array<juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>,4> eqBandFrequencySmoothed,eqBandGainSmoothed;
 // True applied gain-reduction state for the stereo-linked serial leveler.
 float compressorEnvelope=0.0f,compressorGainState=1.0f;
 juce::dsp::Compressor<float> peakCatcher;
 juce::dsp::DelayLine<float,juce::dsp::DelayLineInterpolationTypes::Linear> delayLine{96000},doublerLine{96000};
 juce::dsp::Reverb reverb;
 float delayFeedbackState[2]{0.0f,0.0f};
 float gateEnvelope[2]{0.0f,0.0f};
 float gateGainState[2]{1.0f,1.0f};
 bool gateOpen[2]{true,true};
 int gateHoldSamples[2]{0,0};
 juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> bypassSmoothed;
 juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> meterGRSmoothed;
 juce::AudioBuffer<float> bypassDryBuffer,reverbDryBuffer;
 juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> gateAttackSmoothed,gateReleaseSmoothed,compressorAttackSmoothed,compressorReleaseSmoothed,peakThresholdSmoothed;
 juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> delayTimeSmoothed,reverbMixSmoothed,reverbRoomSmoothed,reverbWidthSmoothed,doublerAmountSmoothed,doublerWidthSmoothed,doublerDelaySmoothed,gateThresholdLinSmoothed,gateRangeLinSmoothed,eqHighPassSmoothed,eqLowPassSmoothed,eqGainSmoothed,outputGainSmoothed,delayMixSmoothed,delayFeedbackSmoothed,softenBlendSmoothed,softenFreqSmoothed,compressorThresholdSmoothed,compressorRatioSmoothed;
 float spotonDetectedHz=0.0f,spotonTargetHz=0.0f,spotonCorrectionCents=0.0f,spotonCorrectionState=0.0f; int spotonUnvoicedSamples=0;
 int spotonLockedKey=0,spotonLockedScale=0; bool spotonWasKeyLocked=false;
 float spotonOctaveCandidateHz=0.0f; int spotonOctaveCandidateCount=0;
 static constexpr int spotonBufferSize=16384;
 float spotonPitchBuffer[2][spotonBufferSize]{};
 int spotonWriteIndex=0;
 float spotonPitchPhase=0.0f;
 static constexpr int spotonAnalysisSize=1024;
 float spotonAnalysisBuffer[spotonAnalysisSize]{};
 int spotonAnalysisWrite=0,spotonAnalysisCount=0,spotonAnalysisHop=0,spotonDecimationPhase=0;
 static constexpr int spotonDecimatorTaps=16;
 float spotonDecimatorHistory[spotonDecimatorTaps]{};
 int spotonDecimatorWrite=0;
 JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AjerryVST3AudioProcessor)
};
