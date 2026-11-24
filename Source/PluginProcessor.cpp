#include "PluginProcessor.h"
#include "PluginEditor.h"
AjerryVST3AudioProcessor::AjerryVST3AudioProcessor()
 : AudioProcessor(BusesProperties().withInput("Input",juce::AudioChannelSet::stereo(),true).withOutput("Output",juce::AudioChannelSet::stereo(),true)),parameters(*this,nullptr,"PARAMETERS",createParameterLayout()){}
juce::AudioProcessorValueTreeState::ParameterLayout AjerryVST3AudioProcessor::createParameterLayout(){
 juce::AudioProcessorValueTreeState::ParameterLayout l;
 // Stage 1 — Gate
 l.add(std::make_unique<juce::AudioParameterFloat>("gate","Gate Threshold",-80.0f,0.0f,-40.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("gateRange","Gate Range",-80.0f,0.0f,-24.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("gateAttack","Gate Attack",0.1f,100.0f,5.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("gateRelease","Gate Release",5.0f,1000.0f,120.0f));
 // Stage 2 — SPOTON; key is 0=C through 11=B. Scale default is major.
 l.add(std::make_unique<juce::AudioParameterFloat>("tune","SPOTON Amount",0.0f,100.0f,0.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("tuneSpeed","SPOTON Speed",1.0f,100.0f,35.0f));
 l.add(std::make_unique<juce::AudioParameterInt>("tuneKey","SPOTON Key",0,11,0));
 l.add(std::make_unique<juce::AudioParameterChoice>("tuneScale","SPOTON Scale",juce::StringArray{"Major","Natural Minor","Chromatic"},0));
 l.add(std::make_unique<juce::AudioParameterBool>("tuneKeyLock","SPOTON Key Lock",false));
 // Stage 3 — EQ
 l.add(std::make_unique<juce::AudioParameterFloat>("hp","High Pass",20.0f,500.0f,80.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("lp","Low Pass",2000.0f,20000.0f,16000.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("eqGain","EQ Gain",-12.0f,12.0f,0.0f)); // Legacy hidden parameter; no EQ master-gain control is exposed.
 const char* bandFreqIds[4]={"eqLowFreq","eqLowMidFreq","eqMidFreq","eqHighFreq"}; const char* bandGainIds[4]={"eqLowGain","eqLowMidGain","eqMidGain","eqHighGain"}; const char* bandFreqNames[4]={"EQ Low Frequency","EQ Low-Mid Frequency","EQ Mid Frequency","EQ High Frequency"}; const char* bandGainNames[4]={"EQ Low Gain","EQ Low-Mid Gain","EQ Mid Gain","EQ High Gain"}; const float bandDefaults[4]={120.0f,400.0f,1000.0f,5000.0f};
 for(int i=0;i<4;++i){l.add(std::make_unique<juce::AudioParameterFloat>(bandFreqIds[i],bandFreqNames[i],juce::NormalisableRange<float>(20.0f,20000.0f,0.01f,0.35f),bandDefaults[i]));l.add(std::make_unique<juce::AudioParameterFloat>(bandGainIds[i],bandGainNames[i],-12.0f,12.0f,0.0f));}
 // Stage 4 — Compressor
 l.add(std::make_unique<juce::AudioParameterFloat>("threshold","Comp Threshold",-60.0f,0.0f,-18.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("ratio","Comp Ratio",1.0f,20.0f,3.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("gain","Output Gain",-12.0f,12.0f,4.0f));
 // Stage 5 — Soften
 l.add(std::make_unique<juce::AudioParameterFloat>("soften","Soften Amount",0.0f,100.0f,50.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("softenFreq","Soften Frequency",1500.0f,16000.0f,8500.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("softenMix","Soften Mix",0.0f,100.0f,35.0f));
 // Stage 6 — Doubler
 l.add(std::make_unique<juce::AudioParameterFloat>("doubler","Doubler Amount",0.0f,100.0f,60.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("doublerWidth","Doubler Width",0.0f,100.0f,60.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("doublerDelay","Doubler Delay",5.0f,40.0f,18.0f));
 // Stage 7 — Delay
 l.add(std::make_unique<juce::AudioParameterFloat>("delayTime","Delay Time",1.0f,1000.0f,300.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("delayMix","Delay Mix",0.0f,100.0f,10.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("delayFeedback","Delay Feedback",0.0f,85.0f,20.0f));
 // Stage 8 — Reverb
 l.add(std::make_unique<juce::AudioParameterFloat>("reverbTime","Reverb Size",50.0f,2000.0f,300.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("reverbMix","Reverb Mix",0.0f,100.0f,20.0f));
 l.add(std::make_unique<juce::AudioParameterFloat>("reverbWidth","Reverb Width",0.0f,100.0f,100.0f));
 l.add(std::make_unique<juce::AudioParameterBool>("bypass","Master Bypass",false));
 l.add(std::make_unique<juce::AudioParameterBool>("bypassGate","Gate Bypass",false));
 l.add(std::make_unique<juce::AudioParameterBool>("bypassSpoton","SPOTON Bypass",false));
 l.add(std::make_unique<juce::AudioParameterBool>("bypassEQ","EQ Bypass",false));
 l.add(std::make_unique<juce::AudioParameterBool>("bypassComp","Compressor Bypass",false));
 l.add(std::make_unique<juce::AudioParameterBool>("bypassSoften","Soften Bypass",false));
 l.add(std::make_unique<juce::AudioParameterBool>("bypassDoubler","Doubler Bypass",false));
 l.add(std::make_unique<juce::AudioParameterBool>("bypassDelay","Delay Bypass",false));
 l.add(std::make_unique<juce::AudioParameterBool>("bypassReverb","Reverb Bypass",false));
 return l;
}
void AjerryVST3AudioProcessor::prepareToPlay(double sr,int block){
 juce::dsp::ProcessSpec spec{sr,(juce::uint32)juce::jmax(1,block),(juce::uint32)juce::jmax(1,getTotalNumOutputChannels())};
 bypassDryBuffer.setSize((int)spec.numChannels,(int)spec.maximumBlockSize);meterGRSmoothed.reset(sr,0.05);meterGRSmoothed.setCurrentAndTargetValue(0.0f);reverbDryBuffer.setSize((int)spec.numChannels,(int)spec.maximumBlockSize);bypassSmoothed.reset(sr,0.02);bypassSmoothed.setCurrentAndTargetValue(0.0f);hpFilter.prepare(spec);lpFilter.prepare(spec);for(auto& filter : softenFilter) filter.prepare(spec);for(auto& filter:eqBandFilters)filter.prepare(spec);peakCatcher.prepare(spec);delayLine.prepare(spec);doublerLine.prepare(spec);reverb.reset();reverbMixSmoothed.reset(sr,0.05);reverbMixSmoothed.setCurrentAndTargetValue(0.20f);reverbRoomSmoothed.reset(sr,0.08);reverbRoomSmoothed.setCurrentAndTargetValue(0.15f);reverbWidthSmoothed.reset(sr,0.08);reverbWidthSmoothed.setCurrentAndTargetValue(1.0f);
 delayLine.setMaximumDelayInSamples(juce::jmax(1,(int)sr-1));doublerLine.setMaximumDelayInSamples(juce::jmax(1,(int)sr-1));
 delayLine.reset();doublerLine.reset();delayFeedbackState[0]=delayFeedbackState[1]=0.0f;hpFilter.reset();lpFilter.reset();for(auto& filter : softenFilter) filter.reset();for(auto& filter:eqBandFilters)filter.reset();compressorEnvelope=0.0f;compressorGainState=1.0f;peakCatcher.reset();gateEnvelope[0]=gateEnvelope[1]=0.0f;gateGainState[0]=gateGainState[1]=1.0f;spotonDetectedHz=spotonTargetHz=spotonCorrectionCents=spotonCorrectionState=0.0f;spotonUnvoicedSamples=0;spotonLockedKey=juce::roundToInt(parameters.getRawParameterValue("tuneKey")->load());spotonLockedScale=juce::roundToInt(parameters.getRawParameterValue("tuneScale")->load());spotonWasKeyLocked=parameters.getRawParameterValue("tuneKeyLock")->load()>0.5f;spotonOctaveCandidateHz=0.0f;spotonOctaveCandidateCount=0;spotonWriteIndex=0;spotonPitchPhase=0.0f;juce::zeromem(spotonPitchBuffer,sizeof(spotonPitchBuffer));spotonAnalysisWrite=spotonAnalysisCount=spotonAnalysisHop=spotonDecimationPhase=0;juce::zeromem(spotonAnalysisBuffer,sizeof(spotonAnalysisBuffer));spotonDecimatorWrite=0;juce::zeromem(spotonDecimatorHistory,sizeof(spotonDecimatorHistory));gateOpen[0]=gateOpen[1]=true;gateHoldSamples[0]=gateHoldSamples[1]=0;gateAttackSmoothed.reset(sr,0.03);gateAttackSmoothed.setCurrentAndTargetValue(5.0f);gateReleaseSmoothed.reset(sr,0.05);gateReleaseSmoothed.setCurrentAndTargetValue(120.0f);compressorAttackSmoothed.reset(sr,0.04);compressorAttackSmoothed.setCurrentAndTargetValue(18.0f);compressorReleaseSmoothed.reset(sr,0.06);compressorReleaseSmoothed.setCurrentAndTargetValue(120.0f);peakThresholdSmoothed.reset(sr,0.04);peakThresholdSmoothed.setCurrentAndTargetValue(-12.0f);gateThresholdLinSmoothed.reset(sr,0.02);gateThresholdLinSmoothed.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(-40.0f));gateRangeLinSmoothed.reset(sr,0.02);gateRangeLinSmoothed.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(-24.0f));eqHighPassSmoothed.reset(sr,0.03);eqHighPassSmoothed.setCurrentAndTargetValue(80.0f);eqLowPassSmoothed.reset(sr,0.03);eqLowPassSmoothed.setCurrentAndTargetValue(16000.0f);eqGainSmoothed.reset(sr,0.02);eqGainSmoothed.setCurrentAndTargetValue(0.0f);outputGainSmoothed.reset(sr,0.02);outputGainSmoothed.setCurrentAndTargetValue(1.0f);delayTimeSmoothed.reset(sr,0.05);delayTimeSmoothed.setCurrentAndTargetValue(300.0f);doublerAmountSmoothed.reset(sr,0.03);doublerAmountSmoothed.setCurrentAndTargetValue(0.60f);doublerWidthSmoothed.reset(sr,0.03);doublerWidthSmoothed.setCurrentAndTargetValue(0.60f);doublerDelaySmoothed.reset(sr,0.05);doublerDelaySmoothed.setCurrentAndTargetValue(18.0f);delayMixSmoothed.reset(sr,0.02);delayMixSmoothed.setCurrentAndTargetValue(0.0f);delayFeedbackSmoothed.reset(sr,0.02);delayFeedbackSmoothed.setCurrentAndTargetValue(0.0f);softenBlendSmoothed.reset(sr,0.02);softenBlendSmoothed.setCurrentAndTargetValue(0.0f);softenFreqSmoothed.reset(sr,0.03);softenFreqSmoothed.setCurrentAndTargetValue(8500.0f);
 const float initialNyquistSafe=juce::jmax(1000.0f,(float)sr*0.45f);
 hpFilter.coefficients=juce::dsp::IIR::Coefficients<float>::makeHighPass(sr,juce::jmin(80.0f,initialNyquistSafe*0.5f));
 lpFilter.coefficients=juce::dsp::IIR::Coefficients<float>::makeLowPass(sr,juce::jmin(16000.0f,initialNyquistSafe));
 const float initialBandFreqs[4]={120.0f,400.0f,1000.0f,5000.0f};for(int i=0;i<4;++i){eqBandFrequencySmoothed[(size_t)i].reset(sr,0.03);eqBandFrequencySmoothed[(size_t)i].setCurrentAndTargetValue(initialBandFreqs[i]);eqBandGainSmoothed[(size_t)i].reset(sr,0.03);eqBandGainSmoothed[(size_t)i].setCurrentAndTargetValue(0.0f);eqBandFilters[i].coefficients=juce::dsp::IIR::Coefficients<float>::makePeakFilter(sr,initialBandFreqs[i],0.8f,1.0f);}
 for(auto& filter : softenFilter) filter.coefficients=juce::dsp::IIR::Coefficients<float>::makeLowPass(sr,juce::jmin(8500.0f,initialNyquistSafe));
 compressorThresholdSmoothed.reset(sr,0.02);compressorThresholdSmoothed.setCurrentAndTargetValue(-18.0f);compressorRatioSmoothed.reset(sr,0.02);compressorRatioSmoothed.setCurrentAndTargetValue(3.0f);/* Main compressor is the custom stereo-linked leveler in processBlock. */peakCatcher.setThreshold(-12.0f);peakCatcher.setRatio(4.0f);peakCatcher.setAttack(2.0f);peakCatcher.setRelease(70.0f);
}
void AjerryVST3AudioProcessor::releaseResources(){}
void AjerryVST3AudioProcessor::processBlock(juce::AudioBuffer<float>& b,juce::MidiBuffer&){
 juce::ScopedNoDenormals noDenormals;
 const int channels=b.getNumChannels(),samples=b.getNumSamples();
 for(int c=getTotalNumInputChannels();c<channels;++c)b.clear(c,0,samples);
 // Sanitize non-finite host input before it reaches filters, detectors, or effect buffers.
 for(int ch=0;ch<channels;++ch){auto* data=b.getWritePointer(ch);for(int i=0;i<samples;++i)if(!std::isfinite(data[i]))data[i]=0.0f;}
 // Keep the audio callback allocation-free. If a host sends a block larger than the
 // capacity announced in prepareToPlay(), fail safely to sanitized dry passthrough.
 if(samples>bypassDryBuffer.getNumSamples()||samples>reverbDryBuffer.getNumSamples()||channels>bypassDryBuffer.getNumChannels()||channels>reverbDryBuffer.getNumChannels()){meterGR=0.0f;meterGRPublished.store(0.0f,std::memory_order_relaxed);return;}
 const bool bypassTarget=parameters.getRawParameterValue("bypass")->load()>0.5f;bypassSmoothed.setTargetValue(bypassTarget?1.0f:0.0f);for(int ch=0;ch<channels;++ch)bypassDryBuffer.copyFrom(ch,0,b,ch,0,samples);
 const float gateDb=parameters.getRawParameterValue("gate")->load(),gateRangeDb=parameters.getRawParameterValue("gateRange")->load(),gateAttack=parameters.getRawParameterValue("gateAttack")->load(),gateRelease=parameters.getRawParameterValue("gateRelease")->load();
 const float hp=parameters.getRawParameterValue("hp")->load(),lp=parameters.getRawParameterValue("lp")->load(),eqGain=parameters.getRawParameterValue("eqGain")->load();
 const char* bandFreqIds[4]={"eqLowFreq","eqLowMidFreq","eqMidFreq","eqHighFreq"};const char* bandGainIds[4]={"eqLowGain","eqLowMidGain","eqMidGain","eqHighGain"};float bandFreqTargets[4],bandGainTargets[4];for(int i=0;i<4;++i){bandFreqTargets[i]=parameters.getRawParameterValue(bandFreqIds[i])->load();bandGainTargets[i]=parameters.getRawParameterValue(bandGainIds[i])->load();}
 const float thr=parameters.getRawParameterValue("threshold")->load(),ratio=parameters.getRawParameterValue("ratio")->load(),gain=parameters.getRawParameterValue("gain")->load();
 const float softenAmt=parameters.getRawParameterValue("soften")->load()/100.0f,softenFreq=parameters.getRawParameterValue("softenFreq")->load(),softenMix=parameters.getRawParameterValue("softenMix")->load()/100.0f;
 const float doublerAmt=parameters.getRawParameterValue("doubler")->load()/100.0f,doublerWidth=parameters.getRawParameterValue("doublerWidth")->load()/100.0f,doublerMs=parameters.getRawParameterValue("doublerDelay")->load();
 const float delayMs=parameters.getRawParameterValue("delayTime")->load(),delayMix=parameters.getRawParameterValue("delayMix")->load()/100.0f,feedback=parameters.getRawParameterValue("delayFeedback")->load()/100.0f;
 const float reverbMs=parameters.getRawParameterValue("reverbTime")->load(),reverbMix=parameters.getRawParameterValue("reverbMix")->load()/100.0f,reverbWidth=parameters.getRawParameterValue("reverbWidth")->load()/100.0f;
 const float sr=juce::jmax(1.0f,(float)getSampleRate());
 eqGainSmoothed.setTargetValue(juce::jlimit(-12.0f,12.0f,eqGain));
 // Keep every filter cutoff safely below Nyquist at all supported host sample rates.
 const float nyquistSafe=juce::jmax(1000.0f,sr*0.45f);
 const float hpTarget=juce::jlimit(20.0f,juce::jmin(500.0f,nyquistSafe*0.5f),hp);
 const float lpTarget=juce::jlimit(juce::jmin(2000.0f,nyquistSafe*0.75f),nyquistSafe,lp);
 eqHighPassSmoothed.setTargetValue(hpTarget);eqLowPassSmoothed.setTargetValue(lpTarget);
 hpFilter.coefficients=juce::dsp::IIR::Coefficients<float>::makeHighPass(sr,eqHighPassSmoothed.skip(samples));
 lpFilter.coefficients=juce::dsp::IIR::Coefficients<float>::makeLowPass(sr,eqLowPassSmoothed.skip(samples));
 const float softenMax=juce::jmax(1500.0f,juce::jmin(16000.0f,nyquistSafe));
 softenFreqSmoothed.setTargetValue(juce::jlimit(1500.0f,softenMax,softenFreq));const float softenFreqBlock=softenFreqSmoothed.skip(samples);for(auto& filter : softenFilter) filter.coefficients=juce::dsp::IIR::Coefficients<float>::makeLowPass(sr,softenFreqBlock);
 compressorThresholdSmoothed.setTargetValue(juce::jlimit(-60.0f,0.0f,thr));compressorRatioSmoothed.setTargetValue(juce::jlimit(1.0f,20.0f,ratio));const float smoothedThreshold=compressorThresholdSmoothed.skip(samples),smoothedRatio=compressorRatioSmoothed.skip(samples);/* Threshold and ratio drive the custom main compressor below. */
 // Adaptive vocal timing: stronger ratios tighten the leveler; the peak catcher remains fast but adjusts its release to avoid pumping.
 const float levelerAttackTarget=juce::jlimit(6.0f,24.0f,24.0f-std::min(18.0f,smoothedRatio-1.0f));const float levelerReleaseTarget=juce::jlimit(70.0f,180.0f,180.0f-smoothedRatio*5.0f);
 compressorAttackSmoothed.setTargetValue(levelerAttackTarget);compressorReleaseSmoothed.setTargetValue(levelerReleaseTarget);
 compressorAttackSmoothed.skip(samples);compressorReleaseSmoothed.skip(samples);
 peakThresholdSmoothed.setTargetValue(juce::jlimit(-60.0f,0.0f,thr+6.0f));peakCatcher.setThreshold(peakThresholdSmoothed.skip(samples));
 peakCatcher.setAttack(juce::jlimit(0.5f,3.0f,2.8f-smoothedRatio*0.1f));peakCatcher.setRelease(juce::jlimit(45.0f,100.0f,100.0f-smoothedRatio*2.5f));
 delayTimeSmoothed.setTargetValue(juce::jlimit(1.0f,1000.0f,delayMs));
  reverbRoomSmoothed.setTargetValue(juce::jlimit(0.05f,1.0f,reverbMs/2000.0f));reverbWidthSmoothed.setTargetValue(juce::jlimit(0.0f,1.0f,reverbWidth));juce::dsp::Reverb::Parameters rp;rp.roomSize=reverbRoomSmoothed.skip(samples);rp.wetLevel=1.0f;rp.dryLevel=0.0f;reverbMixSmoothed.setTargetValue(juce::jlimit(0.0f,1.0f,reverbMix));rp.width=reverbWidthSmoothed.skip(samples);rp.damping=juce::jlimit(0.15f,0.85f,0.25f+reverbMs/4000.0f);rp.freezeMode=0.0f;reverb.setParameters(rp);
if(!parameters.getRawParameterValue("bypassGate")->load()){
 // Stage 1: smoothed gate with hysteresis and click-free gain transitions.
 gateThresholdLinSmoothed.setTargetValue(juce::Decibels::decibelsToGain(juce::jlimit(-80.0f,0.0f,gateDb)));gateRangeLinSmoothed.setTargetValue(juce::Decibels::decibelsToGain(juce::jlimit(-80.0f,0.0f,gateRangeDb)));
 gateAttackSmoothed.setTargetValue(juce::jlimit(0.1f,100.0f,gateAttack));gateReleaseSmoothed.setTargetValue(juce::jlimit(5.0f,1000.0f,gateRelease));
 // Advance gate timing smoothers per sample so fast automation does not jump at block edges.
 // Gate gain follows the same automatic attack/release timing as the detector.
 // Stereo-linked detector: use the louder channel to drive one shared gate,
 // preserving the stereo image instead of independently opening/closing L and R.
 if(channels==2){
  float env=gateEnvelope[0],gateGain=gateGainState[0];
  for(int i=0;i<samples;++i){
   const float openThreshold=gateThresholdLinSmoothed.getNextValue(),closeThreshold=openThreshold*0.70710678f;const float rangeLin=gateRangeLinSmoothed.getNextValue();
   const float x=juce::jmax(std::abs(b.getSample(0,i)),std::abs(b.getSample(1,i)));
   const float attackMs=gateAttackSmoothed.getNextValue(),releaseMs=gateReleaseSmoothed.getNextValue();
   const float attackCoef=std::exp(-1.0f/(sr*juce::jmax(0.0001f,attackMs/1000.0f)));
   const float releaseCoef=std::exp(-1.0f/(sr*juce::jmax(0.005f,releaseMs/1000.0f)));
   const float coef=x>env?attackCoef:releaseCoef;env=coef*env+(1.0f-coef)*x;
   const int autoHoldSamples=(int)(sr*0.060f);
   if(!gateOpen[0]&&env>=openThreshold){gateOpen[0]=true;gateHoldSamples[0]=autoHoldSamples;}
   else if(gateOpen[0]){
    if(env<closeThreshold){if(gateHoldSamples[0]>0)--gateHoldSamples[0];else gateOpen[0]=false;}
    else gateHoldSamples[0]=autoHoldSamples;
   }
   const float targetGain=gateOpen[0]?1.0f:rangeLin;
   const float gainTimeMs=targetGain>gateGain?attackMs:releaseMs;
   const float gainCoef=std::exp(-1.0f/(sr*juce::jmax(0.0001f,gainTimeMs/1000.0f)));
   gateGain=gainCoef*gateGain+(1.0f-gainCoef)*targetGain;
   b.getWritePointer(0)[i]*=gateGain;b.getWritePointer(1)[i]*=gateGain;
  }
  gateEnvelope[0]=gateEnvelope[1]=env;gateGainState[0]=gateGainState[1]=gateGain;gateOpen[1]=gateOpen[0];
 }else{
  for(int c=0;c<channels;++c){
   const int ch=juce::jmin(c,1);float env=gateEnvelope[ch],gateGain=gateGainState[ch];auto* data=b.getWritePointer(c);
   for(int i=0;i<samples;++i){
    const float openThreshold=gateThresholdLinSmoothed.getNextValue(),closeThreshold=openThreshold*0.70710678f;const float rangeLin=gateRangeLinSmoothed.getNextValue();
    const float x=std::abs(data[i]);
    const float attackMs=gateAttackSmoothed.getNextValue(),releaseMs=gateReleaseSmoothed.getNextValue();
    const float attackCoef=std::exp(-1.0f/(sr*juce::jmax(0.0001f,attackMs/1000.0f)));
    const float releaseCoef=std::exp(-1.0f/(sr*juce::jmax(0.005f,releaseMs/1000.0f)));
    const float coef=x>env?attackCoef:releaseCoef;env=coef*env+(1.0f-coef)*x;
    const int autoHoldSamples=(int)(sr*0.060f);
    if(!gateOpen[ch]&&env>=openThreshold){gateOpen[ch]=true;gateHoldSamples[ch]=autoHoldSamples;}
    else if(gateOpen[ch]){
     if(env<closeThreshold){if(gateHoldSamples[ch]>0)--gateHoldSamples[ch];else gateOpen[ch]=false;}
     else gateHoldSamples[ch]=autoHoldSamples;
    }
    const float targetGain=gateOpen[ch]?1.0f:rangeLin;
    const float gainTimeMs=targetGain>gateGain?attackMs:releaseMs;
    const float gainCoef=std::exp(-1.0f/(sr*juce::jmax(0.0001f,gainTimeMs/1000.0f)));
    gateGain=gainCoef*gateGain+(1.0f-gainCoef)*targetGain;
    data[i]*=gateGain;
   }
   gateEnvelope[ch]=env;gateGainState[ch]=gateGain;
  }
 }

}
if(!parameters.getRawParameterValue("bypassSpoton")->load()){
 // Stage 2: SPOTON V703 persistent YIN pitch analysis. Detection runs independently of correction Amount.
 // A normalized 16-tap FIR low-pass precedes 4:1 decimation; rolling 1024-sample
 // history gives the detector enough context for low vocal fundamentals and small host blocks.
 const float tuneAmount=parameters.getRawParameterValue("tune")->load()/100.0f;
 const float tuneSpeed=parameters.getRawParameterValue("tuneSpeed")->load();
 const bool keyLockNow=parameters.getRawParameterValue("tuneKeyLock")->load()>0.5f;
 const int requestedKey=juce::jlimit(0,11,juce::roundToInt(parameters.getRawParameterValue("tuneKey")->load()));
 const int requestedScale=juce::jlimit(0,2,juce::roundToInt(parameters.getRawParameterValue("tuneScale")->load()));
 // Latch key AND scale together on the lock edge. While locked, host automation
 // or accidental selector changes cannot move the tuning reference.
 if(keyLockNow&&!spotonWasKeyLocked){spotonLockedKey=requestedKey;spotonLockedScale=requestedScale;}
 spotonWasKeyLocked=keyLockNow;
 const int activeKey=keyLockNow?spotonLockedKey:requestedKey;
 const int activeScale=keyLockNow?spotonLockedScale:requestedScale;
 const float keyVal=(float)activeKey;
 bool pitchValid=false,analysisUpdated=false;
 float measuredHz=0.0f,measuredCorrection=0.0f,measuredTarget=0.0f;
 if(channels>0){ // Detection remains active at zero correction amount; Amount controls processing only.
  for(int i=0;i<samples;++i){
   float mono=0.0f;for(int ch=0;ch<channels;++ch)mono+=b.getSample(ch,i)/(float)channels;
   // 16-tap windowed-sinc low-pass before 4:1 decimation.
   static constexpr float decimatorCoefficients[16]={
    -0.0030484805f,-0.0057679034f,-0.0082998035f,0.0008907616f,
    0.0356410736f,0.0975763248f,0.1678884369f,0.2151195905f,
    0.2151195905f,0.1678884369f,0.0975763248f,0.0356410736f,
    0.0008907616f,-0.0082998035f,-0.0057679034f,-0.0030484805f};
   spotonDecimatorHistory[spotonDecimatorWrite]=mono;
   spotonDecimatorWrite=(spotonDecimatorWrite+1)%spotonDecimatorTaps;
   if(++spotonDecimationPhase>=4){
    float filteredMono=0.0f;
    for(int tap=0;tap<spotonDecimatorTaps;++tap){
     const int index=(spotonDecimatorWrite-1-tap+spotonDecimatorTaps)%spotonDecimatorTaps;
     filteredMono+=spotonDecimatorHistory[index]*decimatorCoefficients[tap];
    }
    spotonAnalysisBuffer[spotonAnalysisWrite]=filteredMono;
    spotonAnalysisWrite=(spotonAnalysisWrite+1)%spotonAnalysisSize;
    spotonAnalysisCount=juce::jmin(spotonAnalysisSize,spotonAnalysisCount+1);
    spotonDecimationPhase=0;
    if(++spotonAnalysisHop>=128&&spotonAnalysisCount>=spotonAnalysisSize){
     spotonAnalysisHop=0;analysisUpdated=true;
     float frame[spotonAnalysisSize];double mean=0.0;
     for(int n=0;n<spotonAnalysisSize;++n){
      const int index=(spotonAnalysisWrite+n)%spotonAnalysisSize;
      frame[n]=spotonAnalysisBuffer[index];mean+=frame[n];
     }
     mean/=spotonAnalysisSize;double energy=0.0;
     for(int n=0;n<spotonAnalysisSize;++n){
      const float window=0.5f-0.5f*std::cos(juce::MathConstants<float>::twoPi*(float)n/(float)(spotonAnalysisSize-1));
      frame[n]=(frame[n]-(float)mean)*window;energy+=(double)frame[n]*frame[n];
     }
     const float analysisRate=sr*0.25f;
     const int lagMin=juce::jmax(2,(int)(analysisRate/900.0f));
     const int lagMax=juce::jmin(spotonAnalysisSize/2,(int)(analysisRate/60.0f));
     // YIN difference function + cumulative-mean normalized difference (CMND).
     // The first convincing valley favors the fundamental over later octave-related dips.
     float cmnd[spotonAnalysisSize/2+1];
     for(int lag=0;lag<=spotonAnalysisSize/2;++lag)cmnd[lag]=1.0f;
     double cumulativeDifference=0.0;
     if(energy>1.0e-9&&lagMax>lagMin){
      for(int lag=1;lag<=lagMax;++lag){
       double sum=0.0;
       for(int n=lag;n<spotonAnalysisSize;++n){
        const double delta=(double)frame[n]-(double)frame[n-lag];
        sum+=delta*delta;
       }
       cumulativeDifference+=sum;
       cmnd[lag]=cumulativeDifference>1.0e-18
        ? (float)((sum*(double)lag)/cumulativeDifference) : 1.0f;
      }
     }
     int bestLag=0;
     float bestCmnd=1.0f;
     // Select the first local minimum below the YIN confidence threshold.
     for(int lag=lagMin+1;lag<lagMax;++lag){
      if(cmnd[lag]<0.18f&&cmnd[lag]<=cmnd[lag-1]&&cmnd[lag]<=cmnd[lag+1]){
       bestLag=lag;
       while(bestLag+1<lagMax&&cmnd[bestLag+1]<cmnd[bestLag])++bestLag;
       bestCmnd=cmnd[bestLag];
       break;
      }
     }
     // No clear threshold crossing: accept only a strong global minimum.
     if(bestLag==0){
      for(int lag=lagMin;lag<=lagMax;++lag){
       if(cmnd[lag]<bestCmnd){bestCmnd=cmnd[lag];bestLag=lag;}
      }
      if(bestCmnd>0.22f)bestLag=0;
     }
     if(bestLag>0&&bestCmnd<=0.22f){
      float refinedLag=(float)bestLag;
      if(bestLag>lagMin&&bestLag<lagMax){
       const float left=cmnd[bestLag-1],center=cmnd[bestLag],right=cmnd[bestLag+1];
       const float denom=left-2.0f*center+right;
       if(std::abs(denom)>1.0e-6f)
        refinedLag+=juce::jlimit(-0.5f,0.5f,0.5f*(left-right)/denom);
      }
      measuredHz=analysisRate/refinedLag;
      // V702: suppress an ambiguous one-octave detector flip when the alternative
      // octave has almost the same YIN score. Require three consecutive frames
      // before accepting a persistent octave change, so real octave leaps remain possible.
      if(spotonDetectedHz>=60.0f&&spotonDetectedHz<=900.0f){
       const float octaveRatio=measuredHz/spotonDetectedHz;
       const bool octaveJump=(octaveRatio>1.90f&&octaveRatio<2.10f)||(octaveRatio>0.476f&&octaveRatio<0.526f);
       if(octaveJump){
        const int alternateLag=octaveRatio>1.0f?bestLag*2:(int)std::round((float)bestLag*0.5f);
        if(alternateLag>=lagMin&&alternateLag<=lagMax&&cmnd[alternateLag]<=bestCmnd+0.05f&&cmnd[alternateLag]<=0.25f){
         if(spotonOctaveCandidateHz>0.0f&&std::abs(1200.0f*std::log2(measuredHz/spotonOctaveCandidateHz))<35.0f)
          ++spotonOctaveCandidateCount;
         else {spotonOctaveCandidateHz=measuredHz;spotonOctaveCandidateCount=1;}
         if(spotonOctaveCandidateCount<3){
          float alternateRefined=(float)alternateLag;
          if(alternateLag>lagMin&&alternateLag<lagMax){
           const float left=cmnd[alternateLag-1],center=cmnd[alternateLag],right=cmnd[alternateLag+1];
           const float denom=left-2.0f*center+right;
           if(std::abs(denom)>1.0e-6f)
            alternateRefined+=juce::jlimit(-0.5f,0.5f,0.5f*(left-right)/denom);
          }
          measuredHz=analysisRate/alternateRefined;
          bestCmnd=cmnd[alternateLag];
         }else{
          // The new octave persisted: accept the singer's genuine register change.
          spotonOctaveCandidateHz=0.0f;spotonOctaveCandidateCount=0;
         }
        }else {spotonOctaveCandidateHz=0.0f;spotonOctaveCandidateCount=0;}
       }else {spotonOctaveCandidateHz=0.0f;spotonOctaveCandidateCount=0;}
      }else {spotonOctaveCandidateHz=0.0f;spotonOctaveCandidateCount=0;}
      // Reject weak/noisy frames and pitches outside the configured analysis band.
      const float confidence=1.0f-bestCmnd;
      if(std::isfinite(measuredHz)&&confidence>=0.78f&&measuredHz>=60.0f&&measuredHz<=900.0f){
       const float midi=69.0f+12.0f*std::log2(measuredHz/440.0f);
       const int nearest=(int)std::round(midi),key=((int)std::round(keyVal)%12+12)%12;
       const int scale=activeScale;
       static constexpr bool major[12]={true,false,true,false,true,true,false,true,false,true,false,true};
       static constexpr bool naturalMinor[12]={true,false,true,true,false,true,false,true,true,false,true,false};
       float targetMidi=(float)nearest,bestDistance=1000.0f;
       for(int note=nearest-12;note<=nearest+12;++note){
        const int pc=((note-key)%12+12)%12;
        const bool inScale=scale==2?true:(scale==1?naturalMinor[pc]:major[pc]);
        if(inScale){const float distance=std::abs(midi-(float)note);if(distance<bestDistance){bestDistance=distance;targetMidi=(float)note;}}
       }
       measuredTarget=440.0f*std::pow(2.0f,(targetMidi-69.0f)/12.0f);
       measuredCorrection=(targetMidi-midi)*100.0f*tuneAmount;
       pitchValid=std::isfinite(measuredTarget)&&std::isfinite(measuredCorrection);
      }
     }
    }
   }
  }
 }else{
  // Force a fresh analysis warm-up after SPOTON is re-enabled.
  spotonAnalysisCount=spotonAnalysisHop=spotonDecimationPhase=0;spotonDecimatorWrite=0;juce::zeromem(spotonDecimatorHistory,sizeof(spotonDecimatorHistory));
 }
 // A failed analysis frame breaks the octave-candidate sequence; only truly consecutive voiced frames count.
 if(analysisUpdated&&!pitchValid){spotonOctaveCandidateHz=0.0f;spotonOctaveCandidateCount=0;}
 // Preserve the last valid pitch through brief unvoiced blocks.
 // V701: update the correction target on analysis frames, but slew the applied
 // correction sample-by-sample so response is independent of host block size.
 float correctionTarget=spotonCorrectionState;
 if(pitchValid){
  correctionTarget=measuredCorrection;
  spotonDetectedHz=measuredHz;spotonTargetHz=measuredTarget;
  spotonUnvoicedSamples=0;
 }else if(tuneAmount<=0.001f){
  correctionTarget=0.0f;
  spotonDetectedHz=spotonTargetHz=0.0f;spotonUnvoicedSamples=0;spotonOctaveCandidateHz=0.0f;spotonOctaveCandidateCount=0;
 }else if(analysisUpdated){
  spotonUnvoicedSamples+=512;
  // Hold through short consonants; release stale correction after 120 ms.
  if(spotonUnvoicedSamples>(int)(sr*0.12f))correctionTarget=0.0f;
 }
 // SPOTON V701: sample-rate-based correction smoothing.
 const float correctionTimeMs=juce::jmap(juce::jlimit(1.0f,100.0f,tuneSpeed),1.0f,100.0f,350.0f,12.0f);
 const float correctionAlpha=1.0f-std::exp(-1.0f/(juce::jmax(1.0f,sr*correctionTimeMs*0.001f)));
 const int pitchWindow=juce::jlimit(64,juce::jmin(4096,spotonBufferSize/4),(int)(sr*0.020f));
 auto readPitch=[&](int channel,float delaySamples){
  float readPos=(float)spotonWriteIndex-delaySamples;
  while(readPos<0.0f)readPos+=(float)spotonBufferSize;
  while(readPos>=(float)spotonBufferSize)readPos-=(float)spotonBufferSize;
  const int i0=(int)readPos,i1=(i0+1)%spotonBufferSize;
  const float frac=readPos-(float)i0;
  return spotonPitchBuffer[channel][i0]+(spotonPitchBuffer[channel][i1]-spotonPitchBuffer[channel][i0])*frac;
 };
 for(int i=0;i<samples;++i){
  const float inL=b.getSample(0,i),inR=channels>1?b.getSample(1,i):inL;
  spotonPitchBuffer[0][spotonWriteIndex]=inL;
  if(channels>1)spotonPitchBuffer[1][spotonWriteIndex]=inR;
  if(tuneAmount>0.001f){
   spotonCorrectionState+=correctionAlpha*(correctionTarget-spotonCorrectionState);
   const float pitchCents=juce::jlimit(-1200.0f,1200.0f,spotonCorrectionState);
   if(std::abs(pitchCents)>0.5f&&pitchWindow>0){
    const float pitchRatio=std::pow(2.0f,pitchCents/1200.0f);
    const float pitchPhaseStep=juce::jlimit(0.0f,0.01f,std::abs(1.0f-pitchRatio)/(float)pitchWindow);
    const float phaseA=spotonPitchPhase;
    const float phaseB=phaseA<0.5f?phaseA+0.5f:phaseA-0.5f;
    const float delayA=1.0f+(pitchRatio>=1.0f?(1.0f-phaseA):phaseA)*(float)pitchWindow;
    const float delayB=1.0f+(pitchRatio>=1.0f?(1.0f-phaseB):phaseB)*(float)pitchWindow;
    const float weightA=0.5f-0.5f*std::cos(juce::MathConstants<float>::twoPi*phaseA);
    const float weightB=0.5f-0.5f*std::cos(juce::MathConstants<float>::twoPi*phaseB);
    const float weightSum=juce::jmax(1.0e-5f,weightA+weightB);
    const float shiftedL=(readPitch(0,delayA)*weightA+readPitch(0,delayB)*weightB)/weightSum;
    const float shiftedR=channels>1?(readPitch(1,delayA)*weightA+readPitch(1,delayB)*weightB)/weightSum:shiftedL;
    b.setSample(0,i,shiftedL);if(channels>1)b.setSample(1,i,shiftedR);
    spotonPitchPhase+=pitchPhaseStep;
    if(spotonPitchPhase>=1.0f)spotonPitchPhase-=1.0f;
   }
  }else{
   spotonCorrectionState=0.0f;
  }
  spotonWriteIndex=(spotonWriteIndex+1)%spotonBufferSize;
 }
 spotonCorrectionCents=spotonCorrectionState;

}
if(!parameters.getRawParameterValue("bypassEQ")->load()){
 // Stage 3: high/low-pass filters plus output gain controlled by EQ Gain.
 juce::dsp::ProcessContextReplacing<float> context{juce::dsp::AudioBlock<float>(b)};hpFilter.process(context);lpFilter.process(context);
 // Four parametric EQ bands are driven by the four graph dots; no master gain knob.
 for(int band=0;band<4;++band){auto& fs=eqBandFrequencySmoothed[(size_t)band];auto& gs=eqBandGainSmoothed[(size_t)band];fs.setTargetValue(juce::jlimit(20.0f,nyquistSafe,bandFreqTargets[band]));gs.setTargetValue(juce::jlimit(-12.0f,12.0f,bandGainTargets[band]));const float f=juce::jlimit(20.0f,nyquistSafe,fs.skip(samples));const float g=gs.skip(samples);eqBandFilters[band].coefficients=juce::dsp::IIR::Coefficients<float>::makePeakFilter(sr,f,0.8f,juce::Decibels::decibelsToGain(g));eqBandFilters[band].process(context);}
 (void)eqGain; // hidden legacy parameter retained for session compatibility.

}
if(!parameters.getRawParameterValue("bypassComp")->load()){
 // Stage 4: AJERRY serial vocal compression — gentle leveler followed by a fast peak catcher.
 // Measure compressor gain reduction from the actual block RMS before/after the stages.
 // Stereo-linked leveler. The meter reports the exact gain applied by this stage,
 // before the separate peak catcher; it is not a block-RMS estimate.
 const float attackMs=juce::jmax(1.0f,compressorAttackSmoothed.getCurrentValue()),releaseMs=juce::jmax(5.0f,compressorReleaseSmoothed.getCurrentValue());
 const float attackCoef=std::exp(-1.0f/(sr*attackMs*0.001f)),releaseCoef=std::exp(-1.0f/(sr*releaseMs*0.001f));
 const float thresholdDb=juce::jlimit(-60.0f,0.0f,smoothedThreshold),ratioSafe=juce::jlimit(1.0f,20.0f,smoothedRatio);float maxAppliedReduction=0.0f;
 for(int i=0;i<samples;++i){float detectorPower=0.0f;for(int ch=0;ch<channels;++ch){const float sample=b.getSample(ch,i);detectorPower+=sample*sample;}const float detector=std::sqrt(detectorPower/(float)juce::jmax(1,channels));const float detectorCoef=detector>compressorEnvelope?attackCoef:releaseCoef;compressorEnvelope=detectorCoef*compressorEnvelope+(1.0f-detectorCoef)*detector;const float levelDb=juce::Decibels::gainToDecibels(juce::jmax(compressorEnvelope,1.0e-9f),-120.0f);const float reductionDb=juce::jmax(0.0f,(levelDb-thresholdDb)*(1.0f-1.0f/ratioSafe));const float targetGain=juce::Decibels::decibelsToGain(-reductionDb);const float gainCoef=targetGain<compressorGainState?attackCoef:releaseCoef;compressorGainState=gainCoef*compressorGainState+(1.0f-gainCoef)*targetGain;const float appliedReduction=juce::jmax(0.0f,-juce::Decibels::gainToDecibels(juce::jmax(compressorGainState,1.0e-9f)));maxAppliedReduction=juce::jmax(maxAppliedReduction,appliedReduction);for(int ch=0;ch<channels;++ch)b.getWritePointer(ch)[i]*=compressorGainState;}
 meterGR=std::isfinite(maxAppliedReduction)?maxAppliedReduction:0.0f;
 // Stage 4b: the peak catcher is serial protection, but is deliberately excluded from compressor GR metering.
 peakCatcher.process(context);
 if(!std::isfinite(meterGR)) meterGR=0.0f;
 meterGRSmoothed.setTargetValue(juce::jlimit(0.0f,60.0f,meterGR));for(int i=0;i<samples;++i)meterGR=meterGRSmoothed.getNextValue();meterGRPublished.store(meterGR,std::memory_order_relaxed);

}else{
 // A bypassed compressor must not leave a stale gain-reduction reading on screen.
 meterGR=0.0f;
 meterGRPublished.store(0.0f,std::memory_order_relaxed);
}
// Compressor output gain is independent of compressor bypass and is applied
// immediately after Stage 4, before Soften, Doubler, Delay and Reverb.
outputGainSmoothed.setTargetValue(juce::Decibels::decibelsToGain(juce::jlimit(-12.0f,12.0f,gain)));
for(int i=0;i<samples;++i){const float smoothedGain=outputGainSmoothed.getNextValue();for(int c=0;c<channels;++c)b.getWritePointer(c)[i]*=smoothedGain;}
if(!parameters.getRawParameterValue("bypassSoften")->load()){
 // Stage 5: blend the low-passed signal toward the dry signal to tame harshness.
 softenBlendSmoothed.setTargetValue(juce::jlimit(0.0f,1.0f,softenAmt*softenMix));
 for(int i=0;i<samples;++i){const float blend=softenBlendSmoothed.getNextValue();for(int c=0;c<channels;++c){auto* data=b.getWritePointer(c);const float dry=data[i],filtered=softenFilter[juce::jmin(c,1)].processSample(dry);data[i]=dry+(filtered-dry)*blend;}}

}
{
 // Stage 6: keep the delay line advancing while bypassed so its state never freezes.
 const bool doublerBypassed=parameters.getRawParameterValue("bypassDoubler")->load()>0.5f;
 doublerAmountSmoothed.setTargetValue(doublerBypassed?0.0f:juce::jlimit(0.0f,1.0f,doublerAmt));doublerWidthSmoothed.setTargetValue(juce::jlimit(0.0f,1.0f,doublerWidth));doublerDelaySmoothed.setTargetValue(juce::jlimit(5.0f,40.0f,doublerMs));
 for(int i=0;i<samples;++i){const float amount=doublerAmountSmoothed.getNextValue(),widen=doublerWidthSmoothed.getNextValue();doublerLine.setDelay(juce::jlimit(1.0f,sr-1.0f,doublerDelaySmoothed.getNextValue()*sr/1000.0f));const float inL=b.getSample(0,i),inR=channels>1?b.getSample(1,i):inL;const float dl=doublerLine.popSample(0),dr=channels>1?doublerLine.popSample(1):dl;doublerLine.pushSample(0,inL);if(channels>1)doublerLine.pushSample(1,inR);const float wet=amount*0.35f,dL=channels>1?dl*(1.0f-widen)+dr*widen:dl,dR=channels>1?dr*(1.0f-widen)+dl*widen:dr;b.setSample(0,i,inL+dL*wet);if(channels>1)b.setSample(1,i,inR+dR*wet);}

}
{
 // Stage 7: continue processing feedback while bypassed; mute only the wet output.
 const bool delayBypassed=parameters.getRawParameterValue("bypassDelay")->load()>0.5f;
 delayMixSmoothed.setTargetValue(delayBypassed?0.0f:juce::jlimit(0.0f,1.0f,delayMix));delayFeedbackSmoothed.setTargetValue(juce::jlimit(0.0f,0.85f,feedback));
 // Per-channel feedback remains isolated; clamp feedback signal and delay output to limit runaway peaks.
 for(int i=0;i<samples;++i){const float mix=delayMixSmoothed.getNextValue(),fb=delayFeedbackSmoothed.getNextValue();delayLine.setDelay(juce::jlimit(1.0f,sr-1.0f,delayTimeSmoothed.getNextValue()*sr/1000.0f));for(int c=0;c<channels;++c){auto* data=b.getWritePointer(c);const float dry=data[i],echo=delayLine.popSample(c);delayFeedbackState[c]=0.72f*delayFeedbackState[c]+0.28f*echo;const float fbInput=juce::jlimit(-4.0f,4.0f,dry+delayFeedbackState[c]*fb);delayLine.pushSample(c,fbInput);data[i]=dry*(1.0f-mix)+echo*mix;}}

}
{
 // Stage 8: keep the reverb network running while bypassed to preserve natural tail state.
 const bool reverbBypassed=parameters.getRawParameterValue("bypassReverb")->load()>0.5f;
 for(int ch=0;ch<channels;++ch)reverbDryBuffer.copyFrom(ch,0,b,ch,0,samples);
 if(channels==2||channels==1)reverb.process(context);
 for(int i=0;i<samples;++i){const float wet=reverbBypassed?0.0f:reverbMixSmoothed.getNextValue(),dry=1.0f-wet;for(int ch=0;ch<channels;++ch){const float drySample=reverbDryBuffer.getSample(ch,i),wetSample=b.getSample(ch,i);b.setSample(ch,i,drySample*dry+wetSample*wet);}}

}
 // Final stereo-linked soft peak guard: one gain value per sample preserves the stereo image.
 // Smooth bypass blends processed output to the untouched input without an abrupt switch.
 // Final safety: contain any non-finite value generated by downstream DSP before peak detection.
 for(int ch=0;ch<channels;++ch){auto* data=b.getWritePointer(ch);for(int i=0;i<samples;++i)if(!std::isfinite(data[i]))data[i]=0.0f;}
 for(int i=0;i<samples;++i){const float bypass=bypassSmoothed.getNextValue();float peak=0.0f;for(int ch=0;ch<channels;++ch)peak=juce::jmax(peak,std::abs(b.getSample(ch,i)));const float limitedPeak=peak>0.95f?0.95f+0.05f*std::tanh((peak-0.95f)/0.05f):peak;const float linkedGain=peak>1.0e-9f?limitedPeak/peak:1.0f;for(int ch=0;ch<channels;++ch){auto* p=b.getWritePointer(ch);const float guarded=p[i]*linkedGain;const float dry=ch<bypassDryBuffer.getNumChannels()?bypassDryBuffer.getSample(ch,i):0.0f;p[i]=guarded+(dry-guarded)*bypass;}}
}
juce::AudioProcessorEditor* AjerryVST3AudioProcessor::createEditor(){return new AjerryVST3AudioProcessorEditor(*this);}
void AjerryVST3AudioProcessor::getStateInformation(juce::MemoryBlock& dest){auto state=parameters.copyState();std::unique_ptr<juce::XmlElement> xml(state.createXml());copyXmlToBinary(*xml,dest);}
void AjerryVST3AudioProcessor::setStateInformation(const void* data,int size){std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data,size));if(xml&&xml->hasTagName(parameters.state.getType()))parameters.replaceState(juce::ValueTree::fromXml(*xml));}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new AjerryVST3AudioProcessor();}
