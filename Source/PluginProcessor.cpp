#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <algorithm>
#include <cmath>

namespace
{
struct SpotKeyCandidate { int key = -1; int scale = 0; float confidence = 0.0f; bool valid = false; };

SpotKeyCandidate estimateSpotKey(const std::array<double, 12>& chroma, int evidenceFrames) noexcept
{
    static constexpr double majorProfile[12] { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    static constexpr double minorProfile[12] { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
    double total = 0.0, chromaMean = 0.0;
    for (const auto value : chroma) { total += value; chromaMean += value; }
    if (evidenceFrames < 24 || total < 12.0) return {};
    chromaMean /= 12.0;
    double bestScore = -2.0, secondScore = -2.0;
    int bestKey = -1, bestScale = 0;
    for (int scale = 0; scale < 2; ++scale)
    {
        const auto* profile = scale == 0 ? majorProfile : minorProfile;
        double profileMean = 0.0;
        for (int i = 0; i < 12; ++i) profileMean += profile[i];
        profileMean /= 12.0;
        for (int key = 0; key < 12; ++key)
        {
            double covariance = 0.0, chromaEnergy = 0.0, profileEnergy = 0.0;
            for (int pc = 0; pc < 12; ++pc)
            {
                const double x = chroma[static_cast<size_t>(pc)] - chromaMean;
                const double y = profile[(pc - key + 12) % 12] - profileMean;
                covariance += x * y; chromaEnergy += x * x; profileEnergy += y * y;
            }
            const double score = covariance / (std::sqrt(chromaEnergy * profileEnergy) + 1.0e-12);
            if (score > bestScore) { secondScore = bestScore; bestScore = score; bestKey = key; bestScale = scale; }
            else if (score > secondScore) secondScore = score;
        }
    }
    const double separation = bestScore - secondScore;
    if (bestKey < 0 || bestScore < 0.12 || separation < 0.012) return {};
    const double evidenceFactor = std::min(1.0, static_cast<double>(evidenceFrames) / 120.0);
    const float confidence = static_cast<float>(std::clamp((0.55 * bestScore + 2.5 * separation) * evidenceFactor, 0.0, 1.0));
    return { bestKey, bestScale, confidence, confidence >= 0.10f };
}
} // namespace

AJERRYAudioProcessor::AJERRYAudioProcessor()
    : AudioProcessor(BusesProperties()
#if ! JucePlugin_IsMidiEffect
#if ! JucePlugin_IsSynth
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
#endif
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)
#endif
      ),
      parameters(*this, nullptr, "AJERRY_PARAMETERS", AjerryParameters::createLayout())
{
    spotAmountParameter = parameters.getRawParameterValue(AjerryParameters::spotAmount);
    spotSpeedParameter = parameters.getRawParameterValue(AjerryParameters::spotSpeed);
    spotKeyParameter = parameters.getRawParameterValue(AjerryParameters::spotKey);
    spotScaleParameter = parameters.getRawParameterValue(AjerryParameters::spotScale);
    spotBypassParameter = parameters.getRawParameterValue(AjerryParameters::spotBypass);
    eqHighPassParameter = parameters.getRawParameterValue(AjerryParameters::eqHighPass);
    eqLowPassParameter = parameters.getRawParameterValue(AjerryParameters::eqLowPass);
    gateThresholdParameter = parameters.getRawParameterValue(AjerryParameters::gateThreshold);
    gateRangeParameter = parameters.getRawParameterValue(AjerryParameters::gateRange);
    gateBypassParameter = parameters.getRawParameterValue(AjerryParameters::gateBypass);
    eqBypassParameter = parameters.getRawParameterValue(AjerryParameters::eqBypass);
    compThresholdParameter = parameters.getRawParameterValue(AjerryParameters::compThreshold);
    compRatioParameter = parameters.getRawParameterValue(AjerryParameters::compRatio);
    compGainParameter = parameters.getRawParameterValue(AjerryParameters::compGain);
    compBypassParameter = parameters.getRawParameterValue(AjerryParameters::compBypass);
    softenAmountParameter = parameters.getRawParameterValue(AjerryParameters::softenAmount);
    softenModeParameter = parameters.getRawParameterValue(AjerryParameters::softenMode);
    softenBypassParameter = parameters.getRawParameterValue(AjerryParameters::softenBypass);
    delayTimeParameter = parameters.getRawParameterValue(AjerryParameters::delayTime);
    delayAmountParameter = parameters.getRawParameterValue(AjerryParameters::delayAmount);
    delayBypassParameter = parameters.getRawParameterValue(AjerryParameters::delayBypass);
    doublerMixParameter = parameters.getRawParameterValue(AjerryParameters::doublerMix);
    doublerModeParameter = parameters.getRawParameterValue(AjerryParameters::doublerMode);
    doublerBypassParameter = parameters.getRawParameterValue(AjerryParameters::doublerBypass);
    reverbRoomParameter = parameters.getRawParameterValue(AjerryParameters::reverbRoom);
    reverbAmountParameter = parameters.getRawParameterValue(AjerryParameters::reverbAmount);
    reverbBypassParameter = parameters.getRawParameterValue(AjerryParameters::reverbBypass);

    constexpr const char* bandNames[4] { "low", "lowmid", "mid", "high" };
    constexpr const char* suffixes[3] { ".gain", ".freq", ".q" };
    for (int band = 0; band < 4; ++band)
        for (int parameter = 0; parameter < 3; ++parameter)
        {
            const juce::String id = juce::String("eq.") + bandNames[band] + suffixes[parameter];
            eqBandParameters[band][parameter] = parameters.getRawParameterValue(id);
        }
}

void AJERRYAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    activeSampleRate = juce::jmax(1.0, sampleRate);
    mpmWorker.setSampleRate(activeSampleRate);
    mpmWorker.resetSession();
    mpmWorker.start();
    spotProEngine.prepare(activeSampleRate, samplesPerBlock);
    setLatencySamples(spotProEngine.getLatencySamples());
    const int delayCapacity = juce::jmax(2, static_cast<int>(std::ceil(activeSampleRate)) + samplesPerBlock + 1);
    delayBuffer.setSize(2, delayCapacity, false, true, true);
    delayBuffer.clear();
    delayWritePosition = 0;
    delaySamplesSmoothed = static_cast<float>(activeSampleRate * 0.300);
    const int doublerCapacity = juce::jmax(2, static_cast<int>(std::ceil(activeSampleRate * 0.080)) + samplesPerBlock + 1);
    doublerBuffer.setSize(2, doublerCapacity, false, true, true);
    doublerBuffer.clear();
    doublerWritePosition = 0;
    reverbProcessor.reset();
    for (int channel = 0; channel < 2; ++channel)
    {
        eqHighPassFilters[channel].reset();
        eqLowPassFilters[channel].reset();
        for (int band = 0; band < 4; ++band)
            eqPeakFilters[band][channel].reset();
    }
    gateEnvelope = 0.0f;
    gateGain = 1.0f;
    compressorEnvelopeDb = -120.0f;
    compressorPeakEnvelopeDb = -120.0f;
    compressorGain = 1.0f;
    compressorPeakGain = 1.0f;
    compressorMakeupSmoothed = juce::Decibels::decibelsToGain(
        compGainParameter != nullptr ? compGainParameter->load(std::memory_order_relaxed) : 4.0f);
    delayWetSmoothed = (delayAmountParameter != nullptr
        ? delayAmountParameter->load(std::memory_order_relaxed) : 30.0f) * 0.01f;
    doublerWetSmoothed = (doublerMixParameter != nullptr
        ? doublerMixParameter->load(std::memory_order_relaxed) : 60.0f) * 0.01f;
    reverbWetSmoothed = (reverbAmountParameter != nullptr
        ? reverbAmountParameter->load(std::memory_order_relaxed) : 40.0f) * 0.01f;
    gainReductionDb.store(0.0f, std::memory_order_relaxed);
    inputPeakLinear.store(0.0f, std::memory_order_relaxed);
    outputPeakLinear.store(0.0f, std::memory_order_relaxed);
    inputSignalPresent.store(false, std::memory_order_relaxed);
    detectedBpm.store(0.0f, std::memory_order_relaxed);
    spotListenEnabled.store(false, std::memory_order_relaxed);
    spotAnalysisResetRequested.store(false, std::memory_order_relaxed);
    spotAnalysisLocked.store(false, std::memory_order_relaxed);
    spotSamplesCaptured = 0;
    beatConfidence.store(0.0f, std::memory_order_relaxed);
    beatOnsetHistory.fill(0.0f);
    spotChromaHistogram.fill(0.0);
    spotChromaEvidenceFrames = 0;
    spotKeyAnalysisCountdown = 0;
    spotCandidateKey.store(-1, std::memory_order_relaxed);
    spotCandidateScale.store(0, std::memory_order_relaxed);
    spotKeyConfidence.store(0.0f, std::memory_order_relaxed);
    spotCandidateKeyValid.store(false, std::memory_order_relaxed);
    beatOnsetWritePosition = 0;
    beatOnsetFramesCollected = 0;
    beatOnsetAnalysisCountdown = 0;
    beatFrameSampleCount = 0;
    beatFrameSquareSum = 0.0;
    previousBeatFrameEnergy = 0.0f;
}

void AJERRYAudioProcessor::releaseResources()
{
    mpmWorker.stop();
    inputPeakLinear.store(0.0f, std::memory_order_relaxed);
    outputPeakLinear.store(0.0f, std::memory_order_relaxed);
}

bool AJERRYAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    if (output != juce::AudioChannelSet::mono() && output != juce::AudioChannelSet::stereo())
        return false;

#if ! JucePlugin_IsSynth
    if (output != layouts.getMainInputChannelSet())
        return false;
#endif
    return true;
}

void AJERRYAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    float inputPeak = 0.0f;
    const int inputChannels = getTotalNumInputChannels();
    const int outputChannels = getTotalNumOutputChannels();
    const int samples = buffer.getNumSamples();

    // Contain invalid host/input samples at the processor boundary. A single
    // NaN must not poison a whole filter state, compressor envelope or reverb.
    for (int channel = 0; channel < inputChannels; ++channel)
    {
        auto* data = buffer.getWritePointer(channel);
        for (int sample = 0; sample < samples; ++sample)
        {
            if (!std::isfinite(data[sample]))
                data[sample] = 0.0f;
        }
        inputPeak = juce::jmax(inputPeak, buffer.getMagnitude(channel, 0, samples));
    }

    // Analyse the untouched input before any processing so the learning meter
    // reports source integrity, not changes introduced by the GATE or later DSP.
    double dcSum = 0.0;
    int validSamples = 0;
    int clippedSamples = 0;
    for (int channel = 0; channel < inputChannels; ++channel)
    {
        const auto* data = buffer.getReadPointer(channel);
        for (int sample = 0; sample < samples; ++sample)
        {
            const float value = data[sample];
            if (!std::isfinite(value))
                continue;
            dcSum += static_cast<double>(value);
            ++validSamples;
            if (std::abs(value) >= 0.999f)
                ++clippedSamples;
        }
    }

    const bool signalPresent = validSamples > 0 && inputPeak > 1.0e-5f;
    float quality = 0.5f; // neutral until there is enough signal to estimate integrity
    if (signalPresent)
    {
        const double dcOffset = std::abs(dcSum / static_cast<double>(validSamples));
        const double clippedRatio = static_cast<double>(clippedSamples) /
                                    static_cast<double>(validSamples);
        quality = static_cast<float>(juce::jlimit(0.0, 1.0,
            1.0 - (clippedRatio * 4.0) - (dcOffset * 2.0)));
    }
    inputQuality.store(quality, std::memory_order_relaxed);
    inputSignalPresent.store(signalPresent, std::memory_order_relaxed);

    // SPOT beat detector: analyse only while LISTEN is active. Reset is consumed
    // on the audio thread so history is never concurrently mutated by the GUI.
    const bool spotListening = spotListenEnabled.load(std::memory_order_relaxed);
    if (spotAnalysisResetRequested.exchange(false, std::memory_order_acq_rel))
    {
        beatOnsetHistory.fill(0.0f);
        spotChromaHistogram.fill(0.0);
        spotChromaEvidenceFrames = 0;
        spotKeyAnalysisCountdown = 0;
        spotCandidateKey.store(-1, std::memory_order_relaxed);
        spotCandidateScale.store(0, std::memory_order_relaxed);
        spotKeyConfidence.store(0.0f, std::memory_order_relaxed);
        spotCandidateKeyValid.store(false, std::memory_order_release);
        beatOnsetWritePosition = 0;
        beatOnsetFramesCollected = 0;
        beatOnsetAnalysisCountdown = 0;
        beatFrameSampleCount = 0;
        beatFrameSquareSum = 0.0;
        previousBeatFrameEnergy = 0.0f;
        pendingDetectedBpm = 0.0f;
        pendingBeatConfidence = 0.0f;
        detectedBpm.store(0.0f, std::memory_order_relaxed);
        beatConfidence.store(0.0f, std::memory_order_relaxed);
        spotSamplesCaptured = 0;
        spotAnalysisLocked.store(false, std::memory_order_relaxed);
        // Keep MPM continuous across LISTEN sessions; the master requires live
        // pitch tracking/correction before, during and after the 60-second capture.
        spotPitchHz.store(0.0f, std::memory_order_relaxed);
        spotPitchClarity.store(0.0f, std::memory_order_relaxed);
    }
    // Stopping LISTEN must retain the completed result and lock. A fresh LISTEN
    // request performs the reset above on the audio thread before capturing again.
    const bool spotCaptureActive = spotListening
        && !spotAnalysisLocked.load(std::memory_order_relaxed);
    const int beatFrameLength = juce::jmax(1, static_cast<int>(std::round(activeSampleRate * 0.01)));
    const auto captureLimit = static_cast<std::uint64_t>(std::max(1.0, activeSampleRate * 60.0));
    const int spotSamplesThisBlock = spotCaptureActive
        ? static_cast<int>(std::min<std::uint64_t>(static_cast<std::uint64_t>(samples),
            captureLimit - std::min(spotSamplesCaptured, captureLimit))) : 0;

    // MPM pitch tracking is continuous, independently of the 60-second
    // BPM/confidence LISTEN capture. This keeps pitch analysis alive before,
    // during and after LISTEN as required by the master reference. The worker
    // owns the fixed-window analysis; processBlock only performs bounded FIFO pushes.
    if (inputChannels > 0)
    {
        for (int sample = 0; sample < samples; ++sample)
        {
            float mono = 0.0f;
            for (int channel = 0; channel < inputChannels; ++channel)
                mono += buffer.getReadPointer(channel)[sample];
            mpmWorker.push(mono / static_cast<float>(inputChannels));
        }
    }
    if (spotCaptureActive)
    for (int sample = 0; sample < spotSamplesThisBlock; ++sample)
    {
        double monoSquare = 0.0;
        for (int channel = 0; channel < inputChannels; ++channel)
        {
            const float value = buffer.getReadPointer(channel)[sample];
            monoSquare += static_cast<double>(value) * static_cast<double>(value);
        }
        if (inputChannels > 0)
            beatFrameSquareSum += monoSquare / static_cast<double>(inputChannels);
        ++beatFrameSampleCount;

        if (beatFrameSampleCount >= beatFrameLength)
        {
            const float frameEnergy = inputChannels > 0
                ? static_cast<float>(std::sqrt(beatFrameSquareSum / beatFrameSampleCount)) : 0.0f;
            const float onset = juce::jmax(0.0f, frameEnergy - previousBeatFrameEnergy);
            previousBeatFrameEnergy = frameEnergy * 0.92f;
            beatOnsetHistory[static_cast<size_t>(beatOnsetWritePosition)] = onset;
            beatOnsetWritePosition = (beatOnsetWritePosition + 1) % static_cast<int>(beatOnsetHistory.size());
            beatOnsetFramesCollected = juce::jmin(static_cast<int>(beatOnsetHistory.size()),
                                                   beatOnsetFramesCollected + 1);
            beatFrameSampleCount = 0;
            beatFrameSquareSum = 0.0;

            const bool finalCaptureFrame = spotSamplesCaptured
                + static_cast<std::uint64_t>(sample + 1) >= captureLimit;
            if (++beatOnsetAnalysisCountdown >= 50 || finalCaptureFrame)
            {
                beatOnsetAnalysisCountdown = 0;
                if (beatOnsetFramesCollected >= 400) // Evaluate the complete captured history, not only this block's level.
                {
                    double mean = 0.0;
                    for (int i = 0; i < beatOnsetFramesCollected; ++i)
                    {
                        const int index = (beatOnsetWritePosition - 1 - i
                            + static_cast<int>(beatOnsetHistory.size())) % static_cast<int>(beatOnsetHistory.size());
                        mean += beatOnsetHistory[static_cast<size_t>(index)];
                    }
                    mean /= static_cast<double>(beatOnsetFramesCollected);

                    double bestScore = 0.0;
                    double secondBestScore = 0.0;
                    int bestLag = 0;
                    for (int lag = 30; lag <= 100; ++lag) // 60..200 BPM at 100 frames/sec
                    {
                        double cross = 0.0;
                        double energyA = 0.0;
                        double energyB = 0.0;
                        const int count = beatOnsetFramesCollected - lag;
                        for (int i = 0; i < count; ++i)
                        {
                            const int indexA = (beatOnsetWritePosition - 1 - i
                                + static_cast<int>(beatOnsetHistory.size())) % static_cast<int>(beatOnsetHistory.size());
                            const int indexB = (beatOnsetWritePosition - 1 - i - lag
                                + static_cast<int>(beatOnsetHistory.size()) * 2) % static_cast<int>(beatOnsetHistory.size());
                            const double a = beatOnsetHistory[static_cast<size_t>(indexA)] - mean;
                            const double b = beatOnsetHistory[static_cast<size_t>(indexB)] - mean;
                            cross += a * b;
                            energyA += a * a;
                            energyB += b * b;
                        }
                        const double denominator = std::sqrt(energyA * energyB) + 1.0e-12;
                        const double score = cross / denominator;
                        if (score > bestScore)
                        {
                            secondBestScore = bestScore;
                            bestScore = score;
                            bestLag = lag;
                        }
                        else if (std::abs(lag - bestLag) > 2 && score > secondBestScore)
                        {
                            secondBestScore = score;
                        }
                    }

                    const double prominence = juce::jlimit(0.0, 1.0,
                        (bestScore - secondBestScore) / (std::abs(bestScore) + 1.0e-9));
                    const float confidence = static_cast<float>(juce::jlimit(0.0, 1.0,
                        bestScore * (0.65 + 0.35 * prominence)));
                    if (bestLag > 0 && confidence >= 0.12f)
                    {
                        pendingDetectedBpm = 6000.0f / static_cast<float>(bestLag);
                        pendingBeatConfidence = confidence;
                    }
                    else
                    {
                        pendingDetectedBpm = 0.0f;
                        pendingBeatConfidence = confidence;
                    }
                }
                else
                {
                    pendingDetectedBpm = 0.0f;
                    pendingBeatConfidence = 0.0f;
                }
            }
        }
    }
    if (spotCaptureActive)
    {
        spotSamplesCaptured += static_cast<std::uint64_t>(spotSamplesThisBlock);
        if (spotSamplesCaptured >= captureLimit)
        {
            // Complete one 60-second capture, freeze its final BPM/confidence,
            // and release LISTEN so the next press starts a fresh session.
            // Publish only after the complete 60-second listening window.
            detectedBpm.store(pendingDetectedBpm, std::memory_order_release);
            beatConfidence.store(pendingBeatConfidence, std::memory_order_release);
            spotAnalysisLocked.store(true, std::memory_order_release);
            spotListenEnabled.store(false, std::memory_order_release);
        }
    }

    const float livePitchHz = mpmWorker.frequencyHz();
    const float livePitchClarity = mpmWorker.clarity();
    const bool livePitchValid = mpmWorker.hasPitch()
        && livePitchClarity >= ajerry::dsp::SpotProEngine::minimumClarity
        && std::isfinite(livePitchHz) && livePitchHz >= ajerry::dsp::SpotProEngine::minimumFrequencyHz
        && livePitchHz <= ajerry::dsp::SpotProEngine::maximumFrequencyHz;
    spotPitchHz.store(livePitchHz, std::memory_order_relaxed);
    spotPitchClarity.store(livePitchClarity, std::memory_order_relaxed);
    // Fixed 12-bin pitch-class evidence from actual MPM F0 during this LISTEN capture.
    // It never changes the user's KEY selection; only LOCK THIS KEY can transfer it.
    if (spotCaptureActive && spotSamplesThisBlock > 0 && livePitchValid)
    {
        const float midi = 69.0f + 12.0f * std::log2(livePitchHz / 440.0f);
        const int note = static_cast<int>(std::lround(midi));
        const int pitchClass = ((note % 12) + 12) % 12;
        const double weight = static_cast<double>(livePitchClarity) * livePitchClarity;
        spotChromaHistogram[static_cast<size_t>(pitchClass)] += weight;
        ++spotChromaEvidenceFrames;
    }
    if (spotCaptureActive && (++spotKeyAnalysisCountdown >= 50
        || spotSamplesCaptured + static_cast<std::uint64_t>(spotSamplesThisBlock) >= captureLimit))
    {
        spotKeyAnalysisCountdown = 0;
        const auto candidate = estimateSpotKey(spotChromaHistogram, spotChromaEvidenceFrames);
        spotCandidateKey.store(candidate.key, std::memory_order_relaxed);
        spotCandidateScale.store(candidate.scale, std::memory_order_relaxed);
        spotKeyConfidence.store(candidate.confidence, std::memory_order_relaxed);
        spotCandidateKeyValid.store(candidate.valid, std::memory_order_release);
    }

    // First live DSP stage: GATE threshold and range are read lock-free from APVTS.
    // Attack/release are automatic as specified by the master reference.
    const auto* thresholdParameter = gateThresholdParameter;
    const auto* rangeParameter = gateRangeParameter;
    const auto* bypassParameter = gateBypassParameter;
    const bool gateBypassed = bypassParameter != nullptr && bypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float thresholdDb = thresholdParameter != nullptr
        ? thresholdParameter->load(std::memory_order_relaxed) : 0.0f;
    const float rangeDb = rangeParameter != nullptr
        ? rangeParameter->load(std::memory_order_relaxed) : 0.0f;
    const float thresholdLinear = juce::Decibels::decibelsToGain(thresholdDb);
    const float closedGain = juce::Decibels::decibelsToGain(rangeDb);
    const double sampleRate = juce::jmax(1.0, getSampleRate());
    const float attackCoefficient = static_cast<float>(std::exp(-1.0 / (0.010 * sampleRate)));
    const float releaseCoefficient = static_cast<float>(std::exp(-1.0 / (0.100 * sampleRate)));
    const float gainSmoothingCoefficient = static_cast<float>(std::exp(-1.0 / (0.005 * sampleRate)));

    for (int sample = 0; sample < samples; ++sample)
    {
        float linkedPeak = 0.0f;
        for (int channel = 0; channel < inputChannels; ++channel)
            linkedPeak = juce::jmax(linkedPeak, std::abs(buffer.getReadPointer(channel)[sample]));

        const float envelopeCoefficient = linkedPeak > gateEnvelope
            ? attackCoefficient : releaseCoefficient;
        gateEnvelope = envelopeCoefficient * gateEnvelope
                     + (1.0f - envelopeCoefficient) * linkedPeak;

        const float targetGain = (!gateBypassed && gateEnvelope < thresholdLinear)
            ? closedGain : 1.0f;
        gateGain = gainSmoothingCoefficient * gateGain
                 + (1.0f - gainSmoothingCoefficient) * targetGain;

        if (!gateBypassed)
            for (int channel = 0; channel < inputChannels; ++channel)
                buffer.getWritePointer(channel)[sample] *= gateGain;
    }

    // SPOT PRO is the second stage. MPM supplies F0/clarity telemetry only;
    // the separate preallocated TD-PSOLA engine performs the actual correction.
    // Its 50 ms latency is retained in dry, bypass and wet states.
    const float spotHz = mpmWorker.frequencyHz();
    const float spotClarity = mpmWorker.clarity();
    const bool spotPitchValid = mpmWorker.hasPitch()
        && spotClarity >= ajerry::dsp::SpotProEngine::minimumClarity;
    spotPitchHz.store(spotHz, std::memory_order_relaxed);
    spotPitchClarity.store(spotClarity, std::memory_order_relaxed);
    const float spotAmount = spotAmountParameter != nullptr
        ? spotAmountParameter->load(std::memory_order_relaxed) : 0.0f;
    const float spotSpeed = spotSpeedParameter != nullptr
        ? spotSpeedParameter->load(std::memory_order_relaxed) : 0.0f;
    const int spotKey = spotKeyParameter != nullptr
        ? static_cast<int>(spotKeyParameter->load(std::memory_order_relaxed)) : 0;
    const int spotScale = spotScaleParameter != nullptr
        ? static_cast<int>(spotScaleParameter->load(std::memory_order_relaxed)) : 0;
    const bool spotBypassed = spotBypassParameter != nullptr
        && spotBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    spotProEngine.processBlock(buffer, spotHz, spotClarity, spotPitchValid,
                               spotAmount, spotSpeed, spotKey, spotScale, spotBypassed);
    // EQ filter stage: HP and LP controls now shape the live signal.
    // Coefficients are calculated once per block; the audio loop performs no allocation.
    const auto* hpParameter = eqHighPassParameter;
    const auto* lpParameter = eqLowPassParameter;
    const auto* eqBypassParameter = this->eqBypassParameter;
    const bool eqBypassed = eqBypassParameter != nullptr
        && eqBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float nyquistSafeMaximum = static_cast<float>(activeSampleRate * 0.45);
    const float hpFrequency = juce::jlimit(20.0f, nyquistSafeMaximum,
        hpParameter != nullptr ? hpParameter->load(std::memory_order_relaxed) : 80.0f);
    const float lpFrequency = juce::jlimit(20.0f, nyquistSafeMaximum,
        lpParameter != nullptr ? lpParameter->load(std::memory_order_relaxed) : 16000.0f);

    if (!eqBypassed)
    {
        for (int channel = 0; channel < juce::jmin(inputChannels, 2); ++channel)
        {
            eqHighPassFilters[channel].setCoefficients(
                juce::IIRCoefficients::makeHighPass(activeSampleRate, hpFrequency));
            eqLowPassFilters[channel].setCoefficients(
                juce::IIRCoefficients::makeLowPass(activeSampleRate, lpFrequency));
            auto* channelData = buffer.getWritePointer(channel);
            for (int band = 0; band < 4; ++band)
            {
                const auto* gainParameter = eqBandParameters[band][0];
                const auto* frequencyParameter = eqBandParameters[band][1];
                const auto* qParameter = eqBandParameters[band][2];
                const float gainDb = gainParameter != nullptr
                    ? gainParameter->load(std::memory_order_relaxed) : 0.0f;
                const float frequency = juce::jlimit(20.0f, nyquistSafeMaximum,
                    frequencyParameter != nullptr
                        ? frequencyParameter->load(std::memory_order_relaxed) : 1000.0f);
                const float q = juce::jlimit(0.1f, 10.0f,
                    qParameter != nullptr ? qParameter->load(std::memory_order_relaxed) : 0.8f);
                const float gain = juce::Decibels::decibelsToGain(gainDb);
                eqPeakFilters[band][channel].setCoefficients(
                    juce::IIRCoefficients::makePeakFilter(activeSampleRate, frequency, q, gain));
            }
            for (int sample = 0; sample < samples; ++sample)
            {
                float value = eqLowPassFilters[channel].processSingleSampleRaw(
                    eqHighPassFilters[channel].processSingleSampleRaw(channelData[sample]));
                for (int band = 0; band < 4; ++band)
                    value = eqPeakFilters[band][channel].processSingleSampleRaw(value);
                channelData[sample] = value;
            }
        }
    }

    // COMP stage: linked detector, smooth gain reduction, and makeup gain.
    const auto* compThresholdParameter = this->compThresholdParameter;
    const auto* compRatioParameter = this->compRatioParameter;
    const auto* compGainParameter = this->compGainParameter;
    const auto* compBypassParameter = this->compBypassParameter;
    const bool compBypassed = compBypassParameter != nullptr
        && compBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float compThresholdDb = compThresholdParameter != nullptr
        ? compThresholdParameter->load(std::memory_order_relaxed) : -18.0f;
    const float compRatio = juce::jmax(1.0f, compRatioParameter != nullptr
        ? compRatioParameter->load(std::memory_order_relaxed) : 4.0f);
    const float makeupGain = juce::Decibels::decibelsToGain(compGainParameter != nullptr
        ? compGainParameter->load(std::memory_order_relaxed) : 4.0f);
    const float compAttackCoefficient = static_cast<float>(
        std::exp(-1.0 / (0.010 * juce::jmax(1.0, activeSampleRate))));
    const float compReleaseCoefficient = static_cast<float>(
        std::exp(-1.0 / (0.100 * juce::jmax(1.0, activeSampleRate))));
    // A second, faster peak-catching envelope complements the slower optical-style
    // leveler. Both are fixed-state and sample-smoothed; no callback allocation.
    const float peakAttackCoefficient = static_cast<float>(
        std::exp(-1.0 / (0.0005 * juce::jmax(1.0, activeSampleRate))));
    const float peakReleaseCoefficient = static_cast<float>(
        std::exp(-1.0 / (0.050 * juce::jmax(1.0, activeSampleRate))));
    const float compGainSmoothing = static_cast<float>(
        std::exp(-1.0 / (0.005 * juce::jmax(1.0, activeSampleRate))));
    const float peakGainSmoothing = static_cast<float>(
        std::exp(-1.0 / (0.002 * juce::jmax(1.0, activeSampleRate))));
    const float makeupSmoothing = compGainSmoothing;
    if (!compBypassed)
    {
        for (int sample = 0; sample < samples; ++sample)
        {
            float detectorPeak = 0.0f;
            for (int channel = 0; channel < inputChannels; ++channel)
                detectorPeak = juce::jmax(detectorPeak,
                    std::abs(buffer.getReadPointer(channel)[sample]));

            const float detectorDb = juce::Decibels::gainToDecibels(
                juce::jmax(detectorPeak, 1.0e-6f), -120.0f);
            const float detectorCoefficient = detectorDb > compressorEnvelopeDb
                ? compAttackCoefficient : compReleaseCoefficient;
            compressorEnvelopeDb = detectorCoefficient * compressorEnvelopeDb
                                  + (1.0f - detectorCoefficient) * detectorDb;

            const float peakCoefficient = detectorDb > compressorPeakEnvelopeDb
                ? peakAttackCoefficient : peakReleaseCoefficient;
            compressorPeakEnvelopeDb = peakCoefficient * compressorPeakEnvelopeDb
                                     + (1.0f - peakCoefficient) * detectorDb;

            // Stage 1: smooth optical-style compression. Stage 2: faster,
            // gentler FET-style peak catcher to control transients between
            // the slower detector's updates without changing the GUI controls.
            const float levelerOverDb = juce::jmax(0.0f, compressorEnvelopeDb - compThresholdDb);
            const float levelerReductionDb = levelerOverDb * (1.0f / compRatio - 1.0f);
            const float levelerTargetGain = juce::Decibels::decibelsToGain(levelerReductionDb);
            compressorGain = compGainSmoothing * compressorGain
                           + (1.0f - compGainSmoothing) * levelerTargetGain;

            const float peakOverDb = juce::jmax(0.0f, compressorPeakEnvelopeDb - compThresholdDb);
            const float peakRatio = juce::jmax(2.0f, compRatio * 0.5f);
            const float peakReductionDb = peakOverDb * (1.0f / peakRatio - 1.0f);
            const float peakTargetGain = juce::Decibels::decibelsToGain(peakReductionDb);
            compressorPeakGain = peakGainSmoothing * compressorPeakGain
                               + (1.0f - peakGainSmoothing) * peakTargetGain;

            compressorMakeupSmoothed = makeupSmoothing * compressorMakeupSmoothed
                                       + (1.0f - makeupSmoothing) * makeupGain;
            const float appliedGain = compressorGain * compressorPeakGain * compressorMakeupSmoothed;
            for (int channel = 0; channel < inputChannels; ++channel)
                buffer.getWritePointer(channel)[sample] *= appliedGain;
        }
    }

    gainReductionDb.store(compBypassed ? 0.0f : juce::jlimit(0.0f, 12.0f,
        -juce::Decibels::gainToDecibels(
            juce::jmax(compressorGain * compressorPeakGain, 1.0e-6f), -120.0f)),
        std::memory_order_relaxed);

    // SOFTEN stage: gentle, mode-scaled saturation with level normalization.
    // This is a lightweight real-time soft-knee stage; no allocation or locking occurs here.
    const auto* softenAmountParameter = this->softenAmountParameter;
    const auto* softenModeParameter = this->softenModeParameter;
    const auto* softenBypassParameter = this->softenBypassParameter;
    const bool softenBypassed = softenBypassParameter != nullptr
        && softenBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float softenAmount = juce::jlimit(0.0f, 1.0f,
        (softenAmountParameter != nullptr ? softenAmountParameter->load(std::memory_order_relaxed) : 50.0f) * 0.01f);
    const int softenMode = softenModeParameter != nullptr
        ? static_cast<int>(softenModeParameter->load(std::memory_order_relaxed)) : 1;
    const float modeDrive = softenMode == 0 ? 2.2f : softenMode == 2 ? 1.45f : 1.8f;
    const float softenDrive = 1.0f + softenAmount * (modeDrive - 1.0f);
    // Unity small-signal gain: dividing by drive avoids the quiet-vocal
    // level lift caused by normalising against tanh(drive).
    const float softenNormaliser = softenDrive;
    if (!softenBypassed && softenAmount > 0.0f)
    {
        for (int channel = 0; channel < inputChannels; ++channel)
        {
            auto* channelData = buffer.getWritePointer(channel);
            for (int sample = 0; sample < samples; ++sample)
            {
                const float dry = channelData[sample];
                const float softened = std::tanh(dry * softenDrive) / softenNormaliser;
                channelData[sample] = dry + (softened - dry) * softenAmount;
            }
        }
    }

    // DELAY stage: preallocated circular buffer, adjustable 10-1000 ms tap,
    // wet/dry mix, and a conservative fixed feedback path for audible repeats.
    const auto* delayTimeParameter = this->delayTimeParameter;
    const auto* delayAmountParameter = this->delayAmountParameter;
    const auto* delayBypassParameter = this->delayBypassParameter;
    const bool delayBypassed = delayBypassParameter != nullptr
        && delayBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float delayTimeMs = juce::jlimit(10.0f, 1000.0f,
        delayTimeParameter != nullptr ? delayTimeParameter->load(std::memory_order_relaxed) : 300.0f);
    const float delayWet = juce::jlimit(0.0f, 1.0f,
        (delayAmountParameter != nullptr ? delayAmountParameter->load(std::memory_order_relaxed) : 30.0f) * 0.01f);
    const int delayLength = delayBuffer.getNumSamples();
    const float delaySamplesTarget = juce::jlimit(1.0f, static_cast<float>(delayLength - 2),
        activeSampleRate * delayTimeMs * 0.001f);
    const int delayChannels = juce::jmin(inputChannels, delayBuffer.getNumChannels());
    constexpr float delayFeedback = 0.25f;
    const float delayWetTarget = delayBypassed ? 0.0f : delayWet;
    const float delayWetSmoothing = static_cast<float>(
        std::exp(-1.0 / (0.020 * juce::jmax(1.0, activeSampleRate))));
    const float delayTimeSmoothing = static_cast<float>(
        std::exp(-1.0 / (0.050 * juce::jmax(1.0, activeSampleRate))));

    if (delayChannels > 0 && delayLength > 2)
    {
        for (int sample = 0; sample < samples; ++sample)
        {
            // Smooth tap movement and interpolate between adjacent ring-buffer
            // samples. This prevents zippering/clicks when TIME is automated.
            delaySamplesSmoothed = delayTimeSmoothing * delaySamplesSmoothed
                                 + (1.0f - delayTimeSmoothing) * delaySamplesTarget;
            float readPosition = static_cast<float>(delayWritePosition) - delaySamplesSmoothed;
            while (readPosition < 0.0f)
                readPosition += static_cast<float>(delayLength);
            while (readPosition >= static_cast<float>(delayLength))
                readPosition -= static_cast<float>(delayLength);
            const int readIndexA = static_cast<int>(readPosition);
            const int readIndexB = (readIndexA + 1) % delayLength;
            const float fraction = readPosition - static_cast<float>(readIndexA);
            delayWetSmoothed = delayWetSmoothing * delayWetSmoothed
                             + (1.0f - delayWetSmoothing) * delayWetTarget;
            for (int channel = 0; channel < delayChannels; ++channel)
            {
                const float dry = buffer.getReadPointer(channel)[sample];
                const float tapA = delayBuffer.getSample(channel, readIndexA);
                const float tapB = delayBuffer.getSample(channel, readIndexB);
                const float delayed = tapA + (tapB - tapA) * fraction;
                const float feedback = delayBypassed ? 0.0f : delayFeedback;
                delayBuffer.setSample(channel, delayWritePosition, dry + delayed * feedback);
                buffer.getWritePointer(channel)[sample] = dry * (1.0f - delayWetSmoothed)
                                                           + delayed * delayWetSmoothed;
            }
            delayWritePosition = (delayWritePosition + 1) % delayLength;
        }
    }

    // DOUBLER stage: short stereo offsets create width without changing pitch.
    // The selected mode adjusts the two delay taps; all storage is preallocated.
    const auto* doublerMixParameter = this->doublerMixParameter;
    const auto* doublerModeParameter = this->doublerModeParameter;
    const auto* doublerBypassParameter = this->doublerBypassParameter;
    const bool doublerBypassed = doublerBypassParameter != nullptr
        && doublerBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float doublerWet = juce::jlimit(0.0f, 1.0f,
        (doublerMixParameter != nullptr ? doublerMixParameter->load(std::memory_order_relaxed) : 60.0f) * 0.01f);
    const int doublerMode = doublerModeParameter != nullptr
        ? static_cast<int>(doublerModeParameter->load(std::memory_order_relaxed)) : 1;
    const float modeScale = doublerMode == 0 ? 0.85f : doublerMode == 2 ? 1.0f
                             : doublerMode == 3 ? 1.12f : doublerMode == 4 ? 1.2f : 1.0f;
    const int doublerLength = doublerBuffer.getNumSamples();
    const int delayLeft = juce::jlimit(1, doublerLength - 1,
        static_cast<int>(activeSampleRate * 0.017f * modeScale));
    const int delayRight = juce::jlimit(1, doublerLength - 1,
        static_cast<int>(activeSampleRate * 0.023f * modeScale));
    const int doublerChannels = juce::jmin(inputChannels, doublerBuffer.getNumChannels());
    const float doublerWetTarget = doublerBypassed ? 0.0f : doublerWet;
    const float doublerWetSmoothing = static_cast<float>(
        std::exp(-1.0 / (0.030 * juce::jmax(1.0, activeSampleRate))));
    if (doublerLength > 1)
    {
        for (int sample = 0; sample < samples; ++sample)
        {
            doublerWetSmoothed = doublerWetSmoothing * doublerWetSmoothed
                               + (1.0f - doublerWetSmoothing) * doublerWetTarget;
            const int readLeft = (doublerWritePosition - delayLeft + doublerLength) % doublerLength;
            const int readRight = (doublerWritePosition - delayRight + doublerLength) % doublerLength;
            for (int channel = 0; channel < doublerChannels; ++channel)
            {
                const float dry = buffer.getReadPointer(channel)[sample];
                const int readPosition = channel == 0 ? readLeft : readRight;
                const float delayed = doublerBuffer.getSample(channel, readPosition);
                doublerBuffer.setSample(channel, doublerWritePosition, dry);
                buffer.getWritePointer(channel)[sample] = dry * (1.0f - doublerWetSmoothed)
                                                           + delayed * doublerWetSmoothed;
            }
            doublerWritePosition = (doublerWritePosition + 1) % doublerLength;
        }
    }
    else if (doublerLength > 1)
    {
        for (int sample = 0; sample < samples; ++sample)
        {
            for (int channel = 0; channel < doublerChannels; ++channel)
                doublerBuffer.setSample(channel, doublerWritePosition,
                                        buffer.getReadPointer(channel)[sample]);
            doublerWritePosition = (doublerWritePosition + 1) % doublerLength;
        }
    }

    // REVERB stage: JUCE's stereo reverb with room-dependent decay and damping.
    const auto* reverbRoomParameter = this->reverbRoomParameter;
    const auto* reverbAmountParameter = this->reverbAmountParameter;
    const auto* reverbBypassParameter = this->reverbBypassParameter;
    const bool reverbBypassed = reverbBypassParameter != nullptr
        && reverbBypassParameter->load(std::memory_order_relaxed) > 0.5f;
    const float reverbWet = juce::jlimit(0.0f, 1.0f,
        (reverbAmountParameter != nullptr ? reverbAmountParameter->load(std::memory_order_relaxed) : 40.0f) * 0.01f);
    const int reverbRoom = reverbRoomParameter != nullptr
        ? static_cast<int>(reverbRoomParameter->load(std::memory_order_relaxed)) : 2;
    juce::Reverb::Parameters reverbSettings;
    reverbSettings.roomSize = reverbRoom == 0 ? 0.22f : reverbRoom == 1 ? 0.38f
                              : reverbRoom == 3 ? 0.92f : 0.68f;
    reverbSettings.damping = reverbRoom == 0 ? 0.72f : reverbRoom == 3 ? 0.28f : 0.5f;
    const float reverbWetTarget = reverbBypassed ? 0.0f : reverbWet;
    const float reverbBlockSmoothing = static_cast<float>(1.0 - std::exp(
        -static_cast<double>(samples) / (0.050 * juce::jmax(1.0, activeSampleRate))));
    reverbWetSmoothed += (reverbWetTarget - reverbWetSmoothed) * reverbBlockSmoothing;
    reverbSettings.wetLevel = reverbWetSmoothed;
    reverbSettings.dryLevel = 1.0f - reverbWetSmoothed;
    reverbSettings.width = 1.0f;
    reverbSettings.freezeMode = 0.0f;
    reverbProcessor.setParameters(reverbSettings);
    if (reverbWetSmoothed > 1.0e-5f || reverbWetTarget > 1.0e-5f)
    {
        if (inputChannels >= 2)
            reverbProcessor.processStereo(buffer.getWritePointer(0), buffer.getWritePointer(1), samples);
        else if (inputChannels == 1)
            reverbProcessor.processMono(buffer.getWritePointer(0), samples);
    }

    for (int channel = inputChannels; channel < outputChannels; ++channel)
        buffer.clear(channel, 0, samples);

    float outputPeak = 0.0f;
    for (int channel = 0; channel < outputChannels; ++channel)
        outputPeak = juce::jmax(outputPeak, buffer.getMagnitude(channel, 0, samples));

    const float previousInput = inputPeakLinear.load(std::memory_order_relaxed);
    const float previousOutput = outputPeakLinear.load(std::memory_order_relaxed);
    inputPeakLinear.store(juce::jmax(inputPeak, previousInput * 0.88f), std::memory_order_relaxed);
    outputPeakLinear.store(juce::jmax(outputPeak, previousOutput * 0.88f), std::memory_order_relaxed);

    // Publish real input/output block levels for the editor's scrolling analysis traces.
    // Atomic slots keep the audio and message threads independent without locks or allocation.
    const int historyPosition = levelHistoryWritePosition.load(std::memory_order_relaxed);
    inputLevelHistory[static_cast<size_t>(historyPosition)].store(inputPeak, std::memory_order_relaxed);
    outputLevelHistory[static_cast<size_t>(historyPosition)].store(outputPeak, std::memory_order_relaxed);
    levelHistoryWritePosition.store((historyPosition + 1) % waveformHistorySize, std::memory_order_relaxed);
}

void AJERRYAudioProcessor::getStateInformation(juce::MemoryBlock& destinationData)
{
    auto state = parameters.copyState();
    state.setProperty("stateVersion", currentStateVersion, nullptr);

    if (const auto xml = state.createXml())
        copyXmlToBinary(*xml, destinationData);
}

void AJERRYAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName(parameters.state.getType()))
        return;

    auto restoredState = juce::ValueTree::fromXml(*xml);
    const auto stateVersion = static_cast<int>(restoredState.getProperty("stateVersion", 1));
    if (stateVersion == currentStateVersion)
        parameters.replaceState(restoredState);
}

juce::AudioProcessorEditor* AJERRYAudioProcessor::createEditor()
{
    return new AJERRYAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AJERRYAudioProcessor();
}
