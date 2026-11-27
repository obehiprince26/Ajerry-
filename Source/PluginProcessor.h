// ============================================================================
// Source/PluginProcessor.h — AJERRY CHANNEL STRIP – Compact
// FRESH BUILD — COMPLETE ASSEMBLED HEADER
// ============================================================================
#pragma once

#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

namespace AjerryParamIDs
{
    inline constexpr const char* gateThreshold     = "gate_threshold";
    inline constexpr const char* gateRange         = "gate_range";
    inline constexpr const char* gateBypass        = "gate_bypass";

    inline constexpr const char* spotonAmount      = "spoton_amount";
    inline constexpr const char* spotonSpeed       = "spoton_speed";
    inline constexpr const char* spotonKey         = "spoton_key";
    inline constexpr const char* spotonScale       = "spoton_scale";
    inline constexpr const char* spotonKeyLock     = "spoton_key_lock";
    inline constexpr const char* spotonBypass      = "spoton_bypass";

    inline constexpr const char* eqHpFreq          = "eq_hp_freq";
    inline constexpr const char* eqLpFreq          = "eq_lp_freq";
    inline constexpr const char* eqLowGain         = "eq_low_gain";
    inline constexpr const char* eqLowFreq         = "eq_low_freq";
    inline constexpr const char* eqLowQ            = "eq_low_q";
    inline constexpr const char* eqLowMidGain      = "eq_lowmid_gain";
    inline constexpr const char* eqLowMidFreq      = "eq_lowmid_freq";
    inline constexpr const char* eqLowMidQ         = "eq_lowmid_q";
    inline constexpr const char* eqMidGain         = "eq_mid_gain";
    inline constexpr const char* eqMidFreq         = "eq_mid_freq";
    inline constexpr const char* eqMidQ            = "eq_mid_q";
    inline constexpr const char* eqHighGain        = "eq_high_gain";
    inline constexpr const char* eqHighFreq        = "eq_high_freq";
    inline constexpr const char* eqHighQ           = "eq_high_q";
    inline constexpr const char* eqBypass          = "eq_bypass";

    inline constexpr const char* compThreshold     = "comp_threshold";
    inline constexpr const char* compRatio         = "comp_ratio";
    inline constexpr const char* compGain          = "comp_gain";
    inline constexpr const char* compBypass        = "comp_bypass";

    inline constexpr const char* softenMode        = "soften_mode";
    inline constexpr const char* softenAmount      = "soften_amount";
    inline constexpr const char* softenBypass      = "soften_bypass";

    inline constexpr const char* doublerMode       = "doubler_mode";
    inline constexpr const char* doublerMix        = "doubler_mix";
    inline constexpr const char* doublerBypass     = "doubler_bypass";

    inline constexpr const char* delayTimeMs       = "delay_time_ms";
    inline constexpr const char* delayMix          = "delay_mix";
    inline constexpr const char* delayBypass       = "delay_bypass";

    inline constexpr const char* reverbTimeMs      = "reverb_time_ms";
    inline constexpr const char* reverbMix         = "reverb_mix";
    inline constexpr const char* reverbBypass      = "reverb_bypass";
}

struct SpotOnDetectionState
{
    int key          = -1;
    int scale        = -1;
    float bpm        = 0.0f;
    float confidence = 0.0f;
    bool valid       = false;
    bool autoApplied = false;
};

class SpotOnAtomicSnapshot
{
public:
    static_assert(std::atomic<uint64_t>::is_always_lock_free,
                  "64-bit atomic integer must be lock-free on all supported 64-bit VST3/AAX targets");

    static SpotOnDetectionState sanitize(const SpotOnDetectionState& raw) noexcept
    {
        SpotOnDetectionState clean {};
        const bool keyOk   = (raw.key >= 0 && raw.key <= 11);
        const bool scaleOk = (raw.scale >= 0 && raw.scale <= 2);
        const bool bpmOk   = std::isfinite(raw.bpm) && (raw.bpm >= 40.0f && raw.bpm <= 260.0f);
        const bool confOk  = std::isfinite(raw.confidence) && (raw.confidence >= 0.0f && raw.confidence <= 100.0f);

        if (!raw.valid || !keyOk || !scaleOk || !bpmOk || !confOk)
            return clean;

        clean.key         = raw.key;
        clean.scale       = raw.scale;
        clean.bpm         = raw.bpm;
        clean.confidence  = raw.confidence;
        clean.valid       = true;
        clean.autoApplied = raw.autoApplied;
        return clean;
    }

    void store(const SpotOnDetectionState& nextRaw) noexcept
    {
        packed.store(pack(sanitize(nextRaw)), std::memory_order_release);
    }

    SpotOnDetectionState load() const noexcept
    {
        return sanitize(unpack(packed.load(std::memory_order_acquire)));
    }

private:
    static constexpr uint64_t pack(const SpotOnDetectionState& s) noexcept
    {
        if (!s.valid) return 0ull;
        const uint64_t encKey   = static_cast<uint64_t>(s.key + 1) & 0xFFull;
        const uint64_t encScale = static_cast<uint64_t>(s.scale + 1) & 0xFFull;
        const uint64_t encBpm   = static_cast<uint64_t>(s.bpm * 100.0f + 0.5f) & 0xFFFFull;
        const uint64_t encConf  = static_cast<uint64_t>(s.confidence * 100.0f + 0.5f) & 0xFFFFull;
        return encKey | (encScale << 8) | (encBpm << 16) | (encConf << 32)
             | (1ull << 48) | (s.autoApplied ? (1ull << 49) : 0ull);
    }

    static constexpr SpotOnDetectionState unpack(uint64_t word) noexcept
    {
        SpotOnDetectionState out {};
        if ((word & (1ull << 48)) == 0ull) return out;
        out.key         = static_cast<int>(word & 0xFFull) - 1;
        out.scale       = static_cast<int>((word >> 8) & 0xFFull) - 1;
        out.bpm         = static_cast<float>((word >> 16) & 0xFFFFull) * 0.01f;
        out.confidence  = static_cast<float>((word >> 32) & 0xFFFFull) * 0.01f;
        out.valid       = true;
        out.autoApplied = ((word & (1ull << 49)) != 0ull);
        return out;
    }

    std::atomic<uint64_t> packed { 0ull };
};

struct AjerryTelemetry
{
    static constexpr int kWaveformPoints = 128;

    AjerryTelemetry() noexcept
    {
        for (auto& pt : softenWaveform)  pt.store(0.0f, std::memory_order_relaxed);
        for (auto& pt : doublerWaveform) pt.store(0.0f, std::memory_order_relaxed);
        for (auto& pt : delayWaveform)   pt.store(0.0f, std::memory_order_relaxed);
        for (auto& pt : reverbWaveform)  pt.store(0.0f, std::memory_order_relaxed);
    }

    std::atomic<bool>  gateIsOpen            { false };
    std::atomic<bool>  gateListening         { false };
    std::atomic<float> gateListenProgress    { 0.0f };
    std::atomic<bool>  gateHasSuggestion     { false };
    std::atomic<float> gateSuggestedThreshDb { -45.0f };
    std::atomic<float> gateSuggestedRangeDb  { 24.0f };

    std::atomic<bool>  spotonListening       { false };
    std::atomic<float> spotonListenProgress  { 0.0f };
    SpotOnAtomicSnapshot spotonDetection;
    std::atomic<float> spotonDetectedMidi    { -1.0f };
    std::atomic<int>   spotonCorrectedNote   { -1 };

    SpotOnDetectionState loadSpotOnDetection() const noexcept { return spotonDetection.load(); }

    void publishSpotOnDetection(int key, int scale, float bpm, float conf, bool valid, bool autoApplied) noexcept
    {
        SpotOnDetectionState next {};
        next.key = key; next.scale = scale; next.bpm = bpm;
        next.confidence = conf; next.valid = valid; next.autoApplied = autoApplied;
        spotonDetection.store(next);
    }

    std::atomic<bool>  eqListening           { false };
    std::atomic<float> eqListenProgress      { 0.0f };
    std::atomic<bool>  eqHasSuggestion       { false };
    std::atomic<float> eqSuggestedHpHz       { 80.0f };
    std::atomic<float> eqSuggestedLpHz       { 16000.0f };
    std::atomic<float> eqLearningMeterDb     { 0.0f };

    std::atomic<bool>  compListening         { false };
    std::atomic<float> compListenProgress    { 0.0f };
    std::atomic<float> compSuggestedThreshDb { -18.0f };
    std::atomic<float> compSuggestedRatio    { 3.0f };
    std::atomic<float> compGainReductionDb   { 0.0f };

    std::atomic<bool>  softenListening       { false };
    std::atomic<float> softenListenProgress  { 0.0f };
    std::atomic<float> softenLearningMeterDb { 0.0f };
    std::array<std::atomic<float>, kWaveformPoints> softenWaveform;

    std::atomic<bool>  doublerListening      { false };
    std::atomic<float> doublerListenProgress { 0.0f };
    std::atomic<float> doublerLearningMeterDb{ 0.0f };
    std::array<std::atomic<float>, kWaveformPoints> doublerWaveform;

    std::array<std::atomic<float>, kWaveformPoints> delayWaveform;
    std::array<std::atomic<float>, kWaveformPoints> reverbWaveform;
};

class AjerryAnalysisFifo
{
public:
    static constexpr int kCapacity = 65536;

    // Reset ONLY when both producer and consumer are stopped or positively quiesced.
    void reset() noexcept { abstractFifo.reset(); buffer.fill(0.0f); }

    int push(const float* samples, int numSamples) noexcept
    {
        if (samples == nullptr || numSamples <= 0) return 0;
        const int toWrite = std::min(numSamples, abstractFifo.getFreeSpace());
        if (toWrite <= 0) return 0;

        const auto scope = abstractFifo.write(toWrite);
        if (scope.blockSize1 > 0) std::copy_n(samples, scope.blockSize1, buffer.data() + scope.startIndex1);
        if (scope.blockSize2 > 0) std::copy_n(samples + scope.blockSize1, scope.blockSize2, buffer.data() + scope.startIndex2);
        return scope.blockSize1 + scope.blockSize2;
    }

    int pop(float* dest, int maxSamples) noexcept
    {
        if (dest == nullptr || maxSamples <= 0) return 0;
        const int toRead = std::min(maxSamples, abstractFifo.getNumReady());
        if (toRead <= 0) return 0;

        const auto scope = abstractFifo.read(toRead);
        if (scope.blockSize1 > 0)
            std::copy_n(buffer.data() + scope.startIndex1, scope.blockSize1, dest);
        if (scope.blockSize2 > 0)
            std::copy_n(buffer.data() + scope.startIndex2, scope.blockSize2, dest + scope.blockSize1);
        return scope.blockSize1 + scope.blockSize2;
    }

private:
    juce::AbstractFifo abstractFifo { kCapacity };
    std::array<float, kCapacity> buffer {};
};

class AjerryChannelStripProcessor final : public juce::AudioProcessor
{
public:
    enum class ListenTarget : int
    {
        None = 0, GateNoise1Min, SpotOnDetect1Min, EqSuggest,
        CompListen1Min, SoftenListen1Min, DoublerListen1Min
    };

    AjerryChannelStripProcessor();
    ~AjerryChannelStripProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override
    {
        return juce::String::fromUTF8("AJERRY CHANNEL STRIP \xE2\x80\x93 Compact");
    }

    bool acceptsMidi() const override  { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 3.0; }

    int getNumPrograms() override    { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    void startListening(ListenTarget target);
    void stopListening();
    void applyEqSuggestionToParameters();
    void lockDetectedSpotOnKey();
    void unlockDetectedSpotOnKey();

    juce::AudioProcessorValueTreeState& getAPVTS() noexcept { return apvts; }
    const AjerryTelemetry& getTelemetry() const noexcept   { return telemetry; }

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

private:
    class AnalysisWorkerThread final : public juce::Thread
    {
    public:
        explicit AnalysisWorkerThread(AjerryChannelStripProcessor& ownerRef)
            : juce::Thread("AjerryAnalysisWorker"), owner(ownerRef) {}
        void run() override { owner.runAnalysisWorkerLoop(); }
    private:
        AjerryChannelStripProcessor& owner;
    };

    void startAnalysisWorker();
    void stopAnalysisWorker();
    void runAnalysisWorkerLoop();
    void resetAnalysisAccumulators();
    void processAnalysisFrame(const float* monoSamples, int numSamples);

    juce::AudioProcessorValueTreeState apvts;

    AjerryTelemetry telemetry;
    AjerryAnalysisFifo analysisFifo;
    AnalysisWorkerThread analysisWorker { *this };
    juce::WaitableEvent workerWakeEvent;

    std::atomic<bool>     resetInProgress        { false };
    std::atomic<uint32_t> activeProducerCount    { 0u };
    std::atomic<uint32_t> requestedResetEpoch    { 0u };
    std::atomic<uint32_t> completedResetEpoch    { 0u };
    std::atomic<uint32_t> droppedAnalysisSamples { 0u };
    std::atomic<int32_t>  activeListenTarget     { static_cast<int32_t>(ListenTarget::None) };
    std::atomic<uint32_t> listenSamplesElapsed   { 0u };
    std::atomic<uint32_t> listenSamplesTarget    { 0u };

    static_assert(std::atomic<bool>::is_always_lock_free,     "bool atomic must be lock-free");
    static_assert(std::atomic<uint32_t>::is_always_lock_free, "uint32_t atomic must be lock-free");
    static_assert(std::atomic<int32_t>::is_always_lock_free,  "int32_t atomic must be lock-free");

    std::atomic<double> currentSampleRate { 44100.0 };
    std::atomic<int> maxBlockSize { 512 };
    juce::dsp::ProcessSpec stereoSpec {};
    juce::dsp::ProcessSpec monoSpec {};
    juce::AudioBuffer<float> dryScratchBuffer;
    std::array<float, 4096> analysisScratch {};

    std::atomic<float>* pGateThreshold    = nullptr;
    std::atomic<float>* pGateRange        = nullptr;
    std::atomic<float>* pGateBypass       = nullptr;
    std::atomic<float>* pSpotonAmount     = nullptr;
    std::atomic<float>* pSpotonSpeed      = nullptr;
    std::atomic<float>* pSpotonKey        = nullptr;
    std::atomic<float>* pSpotonScale      = nullptr;
    std::atomic<float>* pSpotonKeyLock    = nullptr;
    std::atomic<float>* pSpotonBypass     = nullptr;
    std::atomic<float>* pEqHpFreq         = nullptr;
    std::atomic<float>* pEqLpFreq         = nullptr;
    std::atomic<float>* pEqLowGain        = nullptr;
    std::atomic<float>* pEqLowFreq        = nullptr;
    std::atomic<float>* pEqLowQ           = nullptr;
    std::atomic<float>* pEqLowMidGain     = nullptr;
    std::atomic<float>* pEqLowMidFreq     = nullptr;
    std::atomic<float>* pEqLowMidQ        = nullptr;
    std::atomic<float>* pEqMidGain        = nullptr;
    std::atomic<float>* pEqMidFreq        = nullptr;
    std::atomic<float>* pEqMidQ           = nullptr;
    std::atomic<float>* pEqHighGain       = nullptr;
    std::atomic<float>* pEqHighFreq       = nullptr;
    std::atomic<float>* pEqHighQ          = nullptr;
    std::atomic<float>* pEqBypass         = nullptr;
    std::atomic<float>* pCompThreshold    = nullptr;
    std::atomic<float>* pCompRatio        = nullptr;
    std::atomic<float>* pCompGain         = nullptr;
    std::atomic<float>* pCompBypass       = nullptr;
    std::atomic<float>* pSoftenMode       = nullptr;
    std::atomic<float>* pSoftenAmount     = nullptr;
    std::atomic<float>* pSoftenBypass     = nullptr;
    std::atomic<float>* pDoublerMode      = nullptr;
    std::atomic<float>* pDoublerMix       = nullptr;
    std::atomic<float>* pDoublerBypass    = nullptr;
    std::atomic<float>* pDelayTimeMs      = nullptr;
    std::atomic<float>* pDelayMix         = nullptr;
    std::atomic<float>* pDelayBypass      = nullptr;
    std::atomic<float>* pReverbTimeMs     = nullptr;
    std::atomic<float>* pReverbMix        = nullptr;
    std::atomic<float>* pReverbBypass     = nullptr;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothGateGain;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothCompOutGain;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothDoublerMix;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothDelayTime;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothDelayMix;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothReverbMix;

    float gateEnvelope = 0.0f;
    int gateHoldSamplesRemaining = 0;

    static constexpr float kMinSupportedPitchHz = 60.0f;
    static constexpr float kMaxSupportedPitchHz = 1200.0f;
    static constexpr int kMaxSupportedSampleRate = 192000;
    static constexpr int kMaxPitchPeriodSamples = kMaxSupportedSampleRate / static_cast<int>(kMinSupportedPitchHz);
    static constexpr int kPitchLookaheadGuardSamples = 512;
    static constexpr int kRequiredPitchCapacity = (2 * kMaxPitchPeriodSamples) + kPitchLookaheadGuardSamples;
    static constexpr int kPitchBufferSize = 8192;
    static constexpr int kPitchBufferMask = kPitchBufferSize - 1;
    static_assert((kPitchBufferSize & kPitchBufferMask) == 0, "kPitchBufferSize must be a power of two");
    static_assert(kPitchBufferSize >= kRequiredPitchCapacity, "Pitch buffer too small for 60 Hz @ 192 kHz");
    std::array<std::array<float, kPitchBufferSize>, 2> pitchDelayLine {};
    int pitchWritePos = 0;
    float pitchReadPhase = 0.0f;
    float smoothedPitchRatio = 1.0f;

    using IIRFilter = juce::dsp::ProcessorDuplicator<juce::dsp::IIR::Filter<float>,
                                                     juce::dsp::IIR::Coefficients<float>>;
    IIRFilter eqHighPass, eqLowPass, eqLowBand, eqLowMidBand, eqMidBand, eqHighBand;

    float la2aEnvelopeDb = 0.0f;
    float fet1176EnvelopeDb = 0.0f;

    IIRFilter softenDetectBandPass, softenDynamicBell;
    float softenEnvelope = 0.0f;

    static constexpr int kDoublerBufferSize = 8192;
    static constexpr int kDoublerBufferMask = kDoublerBufferSize - 1;
    static_assert((kDoublerBufferSize & kDoublerBufferMask) == 0, "kDoublerBufferSize must be a power of two");
    std::array<std::array<float, kDoublerBufferSize>, 2> doublerBuffer {};
    int doublerWritePos = 0;
    float doublerLfoPhase = 0.0f;

    static constexpr float kMaxDelayTimeSeconds = 2.0f;
    static constexpr int kDelayInterpolationGuardSamples = 64;
    int delayBufferCapacity = 0;
    std::array<std::vector<float>, 2> delayBuffer;
    int delayWritePos = 0;

    juce::dsp::Reverb reverbEngine;
    juce::dsp::Reverb::Parameters reverbParams {};

    static constexpr size_t kMaxBpmOnsetFrames = 8192;
    static constexpr size_t kPitchAnalysisWindowSize = 4096;
    double noiseFloorSumSq = 0.0;
    int64_t noiseFloorCount = 0;
    std::array<double, 12> pitchClassHistogram {};
    std::vector<float> bpmOnsetEnvelope;
    std::vector<float> pitchWindowBuffer;
    double lowBandEnergy = 0.0;
    double highBandEnergy = 0.0;
    double totalBandEnergy = 0.0;
    float lastOnsetEnergy = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AjerryChannelStripProcessor)
};
