#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "SpotPeriodPredictor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace ajerry::dsp
{

// Streaming, pitch-synchronous overlap-add shifter for monophonic vocals.
//
// MPM supplies F0 and clarity. This class independently finds waveform
// epochs, extracts causal 1.5-period Hann-windowed grains, and overlap-adds
// them at the corrected synthesis period. Grain samples are copied without
// time-resampling; pitch changes come from synthesis-epoch spacing (PSOLA), which
// helps preserve the source spectral envelope. Objective vocal/formant testing
// is still required before any product claim is made.
//
// All storage is allocated in prepare(). processBlock() is bounded and does
// not allocate, lock, wait, or perform I/O.
class SpotProEngine final
{
public:
    enum class GrainRejectionReason : std::uint8_t
    {
        None,
        InvalidSourceSpan,
        InputRingExpired,
        InputRingNotReady,
        InvalidOutputSpan,
        OutputDeadlineMissed,
        OutputRingOverflow
    };

    struct TestTelemetry
    {
        struct WetFallbackTrace
        {
            std::int64_t outputSample = -1;
            std::int64_t delayedInputSample = -1;
            std::int64_t lastAcceptedOutputStart = -1;
            std::int64_t lastAcceptedOutputEnd = -1;
            float accumulatedWeight = 0.0f;
            std::uint32_t slotGeneration = 0;
            std::uint32_t activeGeneration = 0;
        };
        // First 64 post-acquisition dry fallbacks, captured without allocation.
        std::array<WetFallbackTrace, 64> wetFallbackTrace {};
        std::size_t wetFallbackTraceCount = 0;
        std::uint64_t epochNotReady = 0;
        std::uint64_t epochDetections = 0;
        std::uint64_t epochMisses = 0;
        std::uint64_t localPeriodicityRejects = 0;
        std::int64_t firstLocalPeriodicityRejectSample = -1;
        std::int64_t lastLocalPeriodicityRejectSample = -1;
        std::uint64_t acceptedGrains = 0;
        // Fixed-capacity test trace of accepted OLA placement; written by index only.
        std::array<std::int64_t, 1024> acceptedOutputStarts {};
        std::array<double, 1024> acceptedSourceMarks {};
        std::array<double, 1024> acceptedSourceToSynthesisOffsets {};
        double minimumSourceToSynthesisOffset = 0.0;
        double maximumSourceToSynthesisOffset = 0.0;
        double meanSourceToSynthesisOffset = 0.0;
        double m2SourceToSynthesisOffset = 0.0;
        double lastSourceToSynthesisOffset = 0.0;
        // Synthesis-time trace and hop statistics are deliberately distinct
        // from source-mark spacing: PSOLA source-cycle selection may reuse or
        // skip source epochs while the output synthesis clock remains regular.
        // Independent accepted-grain timelines and actual rounded OLA bounds.
        std::array<double, 1024> acceptedSynthesisTimes {};
        std::array<std::int64_t, 1024> acceptedOutputCentres {};
        std::array<std::int64_t, 1024> acceptedOutputEnds {};
        std::array<int, 1024> acceptedHalfLengths {};
        std::array<double, 1024> acceptedSourceCycleErrors {};
        // Exact detector state and requested output hop at each accepted grain.
        // These traces are test-only and are written by index on the audio thread.
        std::array<double, 1024> acceptedPreviousEpochs {};
        std::array<double, 1024> acceptedLatestEpochs {};
        std::array<double, 1024> acceptedRequestedSynthesisPeriods {};
        std::array<double, 1024> detectedEpochSamples {};
        std::size_t detectedEpochTraceCount = 0;
        std::array<double, 1024> acceptedOverlapMinimumWeights {};
        double minimumSourceMarkHop = 0.0;
        double maximumSourceMarkHop = 0.0;
        double meanSourceMarkHop = 0.0;
        double m2SourceMarkHop = 0.0;
        double lastSourceMarkHop = 0.0;
        double previousAcceptedSourceMark = 0.0;
        bool hasPreviousAcceptedSourceMark = false;
        std::int64_t previousAcceptedOutputStart = 0;
        std::int64_t previousAcceptedOutputEnd = 0;
        bool hasPreviousAcceptedOutputBounds = false;
        double minimumSynthesisHop = 0.0;
        double maximumSynthesisHop = 0.0;
        double meanSynthesisHop = 0.0;
        double m2SynthesisHop = 0.0;
        double lastSynthesisHop = 0.0;
        double previousAcceptedSynthesisTime = 0.0;
        bool hasPreviousAcceptedSynthesisTime = false;
        std::size_t acceptedOutputTraceCount = 0;

        double sourceToSynthesisOffsetStdDev() const noexcept
        {
            if (acceptedGrains < 2)
                return 0.0;
            const double variance = m2SourceToSynthesisOffset
                / static_cast<double>(acceptedGrains - 1);
            return std::sqrt(std::max(0.0, variance));
        }

        double sourceMarkHopStdDev() const noexcept
        {
            if (acceptedGrains < 3)
                return 0.0;
            const double count = static_cast<double>(acceptedGrains - 1);
            return std::sqrt(std::max(0.0, m2SourceMarkHop / (count - 1.0)));
        }

        double synthesisHopStdDev() const noexcept
        {
            // There is one fewer hop observation than accepted grains.
            if (acceptedGrains < 3)
                return 0.0;
            const double hopCount = static_cast<double>(acceptedGrains - 1);
            const double variance = m2SynthesisHop / (hopCount - 1.0);
            return std::sqrt(std::max(0.0, variance));
        }
        std::uint64_t retriedNotReady = 0;
        std::uint64_t rejectedTooLate = 0;
        std::int64_t maximumRequiredLatencySamples = 0;
        // Exact decomposition of the grain that most recently raised the
        // measured causal lookback; test-only POD diagnostics.
        std::int64_t lastRequiredLatencySampleClock = -1;
        double lastRequiredSourceMark = -1.0;
        double lastRequiredSourceStart = -1.0;
        std::int64_t lastRequiredSourceMarkAgeSamples = -1;
        std::int64_t lastRequiredGrainLookbackSamples = -1;
        std::uint64_t schedulerDeadlineSkips = 0;
        // Exact state at the most recent scheduler catch-up deadline skip.
        // POD-only diagnostics; written only when test telemetry is attached.
        std::int64_t lastDeadlineSkipSampleClock = -1;
        std::int64_t lastDeadlineSkipOutputClock = -1;
        std::int64_t lastDeadlineSkipOutputStart = -1;
        std::int64_t lastDeadlineSkipCandidateCentre = -1;
        double lastDeadlineSkipSourceCursor = -1.0;
        double lastDeadlineSkipLatestSourceMark = -1.0;
        double lastDeadlineSkipPeriod = -1.0;
        int lastDeadlineSkipHalfLength = 0;
        int lastDeadlineSkipCount = 0;
        std::uint64_t rejectedOutOfRange = 0;
        // Last hard grain rejection and exact bounds; POD-only test diagnostics.
        GrainRejectionReason lastHardRejectedGrainReason = GrainRejectionReason::None;
        GrainRejectionReason lastTransientGrainReason = GrainRejectionReason::None;
        double lastRejectedSourceStart = -1.0;
        double lastRejectedSourceEnd = -1.0;
        std::int64_t lastRejectedMinReadIndex = -1;
        std::int64_t lastRejectedMaxReadIndex = -1;
        std::int64_t lastRejectedOldestInputSample = -1;
        std::int64_t lastRejectedNewestInputSample = -1;
        std::int64_t lastRejectedOutputStart = -1;
        std::int64_t lastRejectedOutputEnd = -1;
        std::int64_t lastRejectedOutputClock = -1;
        std::int64_t lastRejectedOutputRingSize = -1;

        std::uint64_t wetOutputSamples = 0;
        std::uint64_t voicedDryFallbacks = 0;
        std::uint64_t invalidEpochIntervals = 0;
        std::uint64_t invalidEpochIntervalsOutOfRange = 0;
        std::uint64_t invalidEpochIntervalsLockMismatch = 0;
        std::uint64_t belowMinimumPeriodRejections = 0;
        std::uint64_t aboveMaximumPeriodRejections = 0;
        std::uint64_t rejectedEpochPeriodObservations = 0;
        double lastRejectedEpochInterval = -1.0;
        double lastRejectedExpectedPeriod = -1.0;
        double lastRejectedMinimumPeriod = -1.0;
        double lastRejectedMaximumPeriod = -1.0;
        double lastRejectedPeriodBoundaryResidual = 0.0;
        int lastRejectedReacquisitionCount = -1;
        int currentReacquisitionObservations = 0;
        int maximumReacquisitionObservations = 0;

        // First-event timestamps used only by deterministic DSP measurement tests.
        double firstEpochSample = -1.0;
        std::int64_t firstEpochDetectionSample = -1;
        double lastDetectedEpochSample = -1.0;
        std::int64_t lastEpochDetectionSample = -1;
        std::int64_t firstAcceptedSample = -1;
        double firstAcceptedEpochSample = -1.0;
        int firstAcceptedHalfLength = 0;
        std::int64_t firstAcceptedOutputStart = -1;
        std::int64_t firstWetOutputSample = -1;

        // Optional, preallocated test capture. processBlock writes by index only:
        // no push_back, allocation, or capacity growth is permitted on the audio thread.
        std::vector<float>* capturedPureWet = nullptr;
        std::vector<float>* capturedDryLeakageWeight = nullptr;
        std::vector<std::uint8_t>* capturedWetAvailable = nullptr;
        std::size_t capturedFrameCount = 0;
        bool captureOverflow = false;

        void reset() noexcept
        {
            auto* wetBuffer = capturedPureWet;
            auto* leakageBuffer = capturedDryLeakageWeight;
            auto* availabilityBuffer = capturedWetAvailable;
            *this = TestTelemetry {};
            capturedPureWet = wetBuffer;
            capturedDryLeakageWeight = leakageBuffer;
            capturedWetAvailable = availabilityBuffer;
        }
    };

    void setTestTelemetry(TestTelemetry* telemetry) noexcept { telemetry_ = telemetry; }
    static constexpr float minimumClarity = 0.80f;
    static constexpr float minimumFrequencyHz = 45.0f;
    static constexpr float maximumFrequencyHz = 1000.0f;
    static constexpr float kWetThreshold = 1.0e-5f;

    void prepare(double sampleRate, int /*maxBlockSize*/,
                 double preparedMinimumFrequencyHz = minimumFrequencyHz)
    {
        sampleRate_ = std::isfinite(sampleRate) ? std::max(8000.0, sampleRate) : 44100.0;
        preparedMinimumFrequencyHz_ = static_cast<float>(std::clamp(
            std::isfinite(preparedMinimumFrequencyHz)
                ? preparedMinimumFrequencyHz : static_cast<double>(minimumFrequencyHz),
            static_cast<double>(minimumFrequencyHz), 200.0));
        minimumFrequencyHz_ = preparedMinimumFrequencyHz_;
        inputRingSize_ = std::max(4096, static_cast<int>(std::ceil(sampleRate_ * 0.25)));
        outputRingSize_ = std::max(4096, static_cast<int>(std::ceil(sampleRate_ * 0.25)));
        const double minimumPeriod = sampleRate_ / static_cast<double>(preparedMinimumFrequencyHz_);
        // Both prepared ranges use H=ceil(0.75P). The full support keeps
        // adjacent PSOLA grains overlapped across acquisition and correction;
        // the 2.5P host delay already budgets up to one source period of mark
        // age plus the complete 1.5P source lookback. Do not shorten support
        // for the 105 Hz prepared range: its prior compact window produced
        // uncovered OLA intervals despite accepted grains and zero deadline
        // skips.
        const double latencyPeriods = 2.5;
        latencySamples_ = static_cast<int>(std::ceil(latencyPeriods * minimumPeriod + 8.0));

        for (int ch = 0; ch < kMaxChannels; ++ch)
        {
            inputRing_[static_cast<size_t>(ch)].assign(static_cast<size_t>(inputRingSize_), 0.0f);
            outputAccum_[static_cast<size_t>(ch)].assign(static_cast<size_t>(outputRingSize_), 0.0f);
        }

        outputWeight_.assign(static_cast<size_t>(outputRingSize_), 0.0f);
        outputGeneration_.assign(static_cast<size_t>(outputRingSize_), 0u);
        olaGeneration_ = 1u;
        voicedDelay_.assign(static_cast<size_t>(inputRingSize_), 0.0f);

        amountSmoother_.reset(sampleRate_, 0.015);
        amountSmoother_.setCurrentAndTargetValue(0.0f);
        activeSmoother_.reset(sampleRate_, 0.010);
        activeSmoother_.setCurrentAndTargetValue(1.0f);
        // Studio processing may crossfade between phase-shifted wet PSOLA audio
        // and the latency-matched dry signal. A 5 ms gate release can expose that
        // phase difference as a transient at an unvoiced boundary. Use a 20 ms
        // linear transition in both directions so the handoff remains click-resistant.
        voicedSmoother_.reset(sampleRate_, 0.020);
        voicedSmoother_.setCurrentAndTargetValue(0.0f);
        wetAvailabilitySmoother_.reset(sampleRate_, 0.005);
        wetAvailabilitySmoother_.setCurrentAndTargetValue(0.0f);
        wetFallbackCoefficient_ = 1.0f - std::exp(
            -1.0f / static_cast<float>(sampleRate_ * 0.005));
        reset();
    }

    void reset() noexcept
    {
        for (auto& channel : inputRing_)
            std::fill(channel.begin(), channel.end(), 0.0f);
        for (auto& channel : outputAccum_)
            std::fill(channel.begin(), channel.end(), 0.0f);
        std::fill(outputWeight_.begin(), outputWeight_.end(), 0.0f);
        std::fill(outputGeneration_.begin(), outputGeneration_.end(), 0u);
        olaGeneration_ = 1u;
        std::fill(voicedDelay_.begin(), voicedDelay_.end(), 0.0f);
        lastWetOutput_.fill(0.0f);

        sampleClock_ = 0;
        outputClock_ = 0;
        centsSmoothed_ = 0.0f;
        sourcePeriod_ = sampleRate_ / 220.0f;
        periodPredictor_.reset();
        epochPeriodPredictor_.reset();
        reacquisitionObservations_ = 0;
        expectedAnalysisMark_ = 0.0;
        previousSourceMark_ = 0.0;
        latestSourceMark_ = 0.0;
        nextSynthesisSourceTime_ = 0.0;
        haveAnalysisMark_ = false;
        haveSourceMark_ = false;
        wasScheduling_ = false;
        inputWritePosition_ = 0;
        amountSmoother_.setCurrentAndTargetValue(0.0f);
        activeSmoother_.setCurrentAndTargetValue(1.0f);
        voicedSmoother_.setCurrentAndTargetValue(0.0f);
        wetAvailabilitySmoother_.setCurrentAndTargetValue(0.0f);
        testNotReadyRetriesRemaining_ = 0;
    }

    int getLatencySamples() const noexcept { return latencySamples_; }

    // The prepared range defines the host-reported latency for this processing
    // configuration. A request to widen below that boundary is deferred until
    // the host prepares the processor again; never accept a lower F0 than the
    // currently reported latency can safely support.
    void setMinimumFrequencyHz(double minimumHz) noexcept
    {
        const float selected = static_cast<float>(std::clamp(
            std::isfinite(minimumHz) ? minimumHz : static_cast<double>(preparedMinimumFrequencyHz_),
            static_cast<double>(preparedMinimumFrequencyHz_), 200.0));
        if (std::abs(selected - minimumFrequencyHz_) <= 0.01f)
            return;
        minimumFrequencyHz_ = selected;
        invalidatePendingOla();
        periodPredictor_.reset();
        epochPeriodPredictor_.reset();
        haveAnalysisMark_ = false;
        haveSourceMark_ = false;
        reacquisitionObservations_ = 0;
    }

    float getMinimumFrequencyHz() const noexcept { return minimumFrequencyHz_; }

    // Scale modes: 0 = Major, 1 = Natural Minor, 2 = Chromatic.
    static float computeTargetCents(float hz, int rootKey, int scaleMode) noexcept
    {
        if (!(std::isfinite(hz) && hz >= minimumFrequencyHz && hz <= maximumFrequencyHz))
            return 0.0f;

        rootKey = std::clamp(rootKey, 0, 11);
        scaleMode = std::clamp(scaleMode, 0, 2);

        const float midi = 69.0f + 12.0f * std::log2(hz / 440.0f);
        if (scaleMode == 2)
        {
            const float nearest = std::round(midi);
            return std::clamp((nearest - midi) * 100.0f, -1200.0f, 1200.0f);
        }

        static constexpr std::array<int, 7> major { 0, 2, 4, 5, 7, 9, 11 };
        static constexpr std::array<int, 7> minor { 0, 2, 3, 5, 7, 8, 10 };
        const auto& scale = scaleMode == 1 ? minor : major;

        const int centre = static_cast<int>(std::round(midi));
        float bestNote = static_cast<float>(centre);
        float bestDistance = 1000.0f;

        for (int note = centre - 12; note <= centre + 12; ++note)
        {
            const int pitchClass = ((note - rootKey) % 12 + 12) % 12;
            if (std::find(scale.begin(), scale.end(), pitchClass) == scale.end())
                continue;

            const float distance = std::abs(midi - static_cast<float>(note));
            if (distance < bestDistance)
            {
                bestDistance = distance;
                bestNote = static_cast<float>(note);
            }
        }

        return std::clamp((bestNote - midi) * 100.0f, -1200.0f, 1200.0f);
    }

    void processBlock(juce::AudioBuffer<float>& buffer,
                      float detectedHz,
                      float clarity,
                      bool pitchValid,
                      float amountPercent,
                      float speedPercent,
                      int rootKey,
                      int scaleMode,
                      bool bypass,
                      int stereoAnalysisPolarity = 1) noexcept
    {
        const int channels = std::min(buffer.getNumChannels(), kMaxChannels);
        activeChannels_ = std::max(1, channels);
        stereoAnalysisPolarity_ = stereoAnalysisPolarity < 0 ? -1 : 1;
        const int samples = buffer.getNumSamples();
        if (channels <= 0 || samples <= 0 || inputRingSize_ <= 0 || outputRingSize_ <= 0)
            return;

        const bool validPitchFrame = pitchValid && std::isfinite(detectedHz)
            && std::isfinite(clarity) && clarity >= minimumClarity
            && detectedHz > 0.0f && detectedHz <= maximumFrequencyHz;
        const bool belowMinimumAnalysisOnly = validPitchFrame && detectedHz < minimumFrequencyHz_;
        const bool voiced = validPitchFrame && detectedHz >= minimumFrequencyHz_;
        if (belowMinimumAnalysisOnly != belowMinimumAnalysisOnly_)
        {
            haveAnalysisMark_ = false;
            haveSourceMark_ = false;
            reacquisitionObservations_ = 0;
            epochPeriodPredictor_.reset();
            periodPredictor_.reset();
            belowMinimumAnalysisOnly_ = belowMinimumAnalysisOnly;
        }

        if (!voiced)
            periodPredictor_.reset();

        // Parameter automation/state restoration can supply non-finite values.
        // std::clamp does not sanitize NaN, so validate before smoothing.
        const float amountTarget = std::isfinite(amountPercent)
            ? std::clamp(amountPercent * 0.01f, 0.0f, 1.0f) : 0.0f;
        amountSmoother_.setTargetValue(amountTarget);
        activeSmoother_.setTargetValue(bypass ? 0.0f : 1.0f);

        const float speed = std::isfinite(speedPercent)
            ? std::clamp(speedPercent * 0.01f, 0.0f, 1.0f) : 0.0f;
        // Master semantics: 0% is slow/transparent, 100% is fast correction.
        const float responseSeconds = 0.004f + (1.0f - speed) * (1.0f - speed) * 0.346f;
        const float correctionCoefficient = 1.0f - std::exp(
            -1.0f / static_cast<float>(sampleRate_ * responseSeconds));
        const float releaseCoefficient = 1.0f - std::exp(
            -1.0f / static_cast<float>(sampleRate_ * 0.035));

        float targetCents = 0.0f;
        float targetSourcePeriod = sourcePeriod_;
        if (validPitchFrame)
        {
            if (voiced)
                targetCents = computeTargetCents(detectedHz, rootKey, scaleMode);
            const float requestedPeriod = static_cast<float>(sampleRate_) / detectedHz;
            if (std::isfinite(requestedPeriod))
                targetSourcePeriod = requestedPeriod;
        }
        else
        {
            // Invalid/unvoiced frames are never used to create new grains.
            // Defer clearing the last confirmed source epoch until the first
            // sample in the block has handled the voiced->unvoiced boundary.
            // That sample may still need one causal, validated tail grain for
            // the already latency-delayed voiced output. The per-sample path
            // below then clears the phase state before processing later samples.
        }

        // Period observations are taken on a fixed 10 ms sample-clock cadence,
        // independent of the host's processBlock() size.
        const auto periodObservationInterval = std::max<std::int64_t>(
            1, static_cast<std::int64_t>(std::llround(sampleRate_ * 0.010)));

        for (int i = 0; i < samples; ++i)
        {
            const float amount = amountSmoother_.getNextValue();
            const float active = activeSmoother_.getNextValue();

            float mono = 0.0f;
            for (int ch = 0; ch < kMaxChannels; ++ch)
            {
                const float input = ch < channels ? buffer.getSample(ch, i) : 0.0f;
                const float safeInput = std::isfinite(input) ? input : 0.0f;
                inputRing_[static_cast<size_t>(ch)][static_cast<size_t>(inputWritePosition_)] = safeInput;
                if (ch == 0)
                    mono += safeInput;
                else if (ch == 1)
                    mono += static_cast<float>(stereoAnalysisPolarity_) * safeInput;
            }
            mono /= static_cast<float>(channels);
            // Validate the telemetry period against the waveform itself before
            // allowing it to steer either the pitch correction or PSOLA clock.
            // A half-period octave error on a sine wave has negative correlation
            // at the proposed lag and is rejected instead of poisoning sourcePeriod_.
            // A pitch tracker can report the new F0 before the previous-period
            // waveform history has fully left the local periodicity window. Test
            // the detected period first, then a bounded midpoint between the
            // detected and slew-limited periods. This treats a continuous voiced
            // pitch transition as voiced instead of repeatedly clearing both
            // predictors and starving the OLA scheduler. The normal detected-period
            // check remains authoritative whenever it already matches the waveform.
            const float transitionPeriod = 0.5f * (targetSourcePeriod + sourcePeriod_);
            const float periodDifference = std::abs(targetSourcePeriod - sourcePeriod_);
            const bool locallyVoiced = voiced
                && (hasLocalPeriodicityAtPeriod(targetSourcePeriod)
                    || (periodDifference > 0.02f * std::max(targetSourcePeriod, sourcePeriod_)
                        && hasLocalPeriodicityAtPeriod(transitionPeriod)));
            voicedDelay_[static_cast<size_t>(inputWritePosition_)] = locallyVoiced ? 1.0f : 0.0f;

            if (locallyVoiced)
            {
                centsSmoothed_ += (targetCents - centsSmoothed_) * correctionCoefficient;

                // Observe at the fixed sample-clock cadence above, independent
                // of host block boundaries. The estimator uses the median of
                // eight accepted observations and confirms genuine leaps.
                if (sampleClock_ % periodObservationInterval == 0)
                    periodPredictor_.observe(targetSourcePeriod);

                const float predictedPeriod = periodPredictor_.value(sourcePeriod_);
                // Limit movement to 5% per 10 ms of audio, expressed as a
                // per-sample bound so changing DAW block sizes cannot change
                // the predictor's response rate.
                const float maximumStep = sourcePeriod_
                    * (std::pow(1.05f, 1.0f / static_cast<float>(sampleRate_ * 0.010)) - 1.0f);
                const float delta = std::clamp(predictedPeriod - sourcePeriod_,
                                               -maximumStep, maximumStep);
                sourcePeriod_ += delta;
            }
            else
            {
                if (voiced && telemetry_ != nullptr)
                {
                    ++telemetry_->localPeriodicityRejects;
                    if (telemetry_->firstLocalPeriodicityRejectSample < 0)
                        telemetry_->firstLocalPeriodicityRejectSample = sampleClock_;
                    telemetry_->lastLocalPeriodicityRejectSample = sampleClock_;
                }
                // A waveform-level unvoiced decision invalidates predictor
                // history as well as epoch continuity; stale pitch periods
                // must not survive noise, silence, or a transient dropout.
                periodPredictor_.reset();
                if (!belowMinimumAnalysisOnly)
                    epochPeriodPredictor_.reset();
                centsSmoothed_ += (0.0f - centsSmoothed_) * releaseCoefficient;
            }

            const bool shouldSchedule = locallyVoiced && !bypass && amountTarget > 0.0001f;
            if (!shouldSchedule)
            {
                // Complete the last latency-aligned voiced interval only when
                // the pitch tracker itself reports an unvoiced boundary. A local
                // waveform-periodicity rejection can occur transiently on a still-
                // voiced, amplitude-modulated note; treating every such rejection
                // as a real boundary schedules an extra source cycle and adds one
                // full period to measured wet group delay. Do not tail-schedule
                // those reacquisition events. Never do this for bypass or zero amount.
                if (wasScheduling_ && !voiced && !bypass && amountTarget > 0.0001f
                    && !belowMinimumAnalysisOnly && haveSourceMark_)
                {
                    const float boundaryPeriod = getSelectedPeriod();
                    const float boundaryRatio = std::pow(2.0f,
                        std::clamp(centsSmoothed_ * amount, -1200.0f, 1200.0f) / 1200.0f);
                    const float boundarySynthesisPeriod = boundaryPeriod
                        / std::max(0.5f, boundaryRatio);
                    scheduleAvailableGrains(boundaryPeriod,
                                            boundarySynthesisPeriod, true);
                }

                // Explicit bypass/zero-amount transitions invalidate queued
                // wet grains. A voicing dropout instead drains them on the
                // latency-aligned output timeline (see the transition below).
                // The generation tag makes intentional invalidation O(1).
                // A voicing dropout is observed at input time, but its audio
                // reaches the output only after the fixed host latency. Keep
                // already-scheduled grains alive so the delayed voiced gate and
                // wet-availability crossfade can close on that same output
                // timeline. Invalidating here would erase wet audio roughly one
                // latency interval before the corresponding dry/unvoiced samples.
                // Explicit bypass/zero-amount transitions still invalidate stale
                // grains because those are intentional effect-state changes.
                if (wasScheduling_ && (bypass || amountTarget <= 0.0001f))
                    invalidatePendingOla();
                if (!belowMinimumAnalysisOnly)
                {
                    haveAnalysisMark_ = false;
                    haveSourceMark_ = false;
                    epochPeriodPredictor_.reset();
                    reacquisitionObservations_ = 0;
                }
                periodPredictor_.reset();
            }
            wasScheduling_ = shouldSchedule;

            const float ratio = std::pow(2.0f, std::clamp(centsSmoothed_ * amount,
                                                         -1200.0f, 1200.0f) / 1200.0f);
            // Select the authoritative source period once for this sample;
            // use that same value for both the synthesis hop and epoch search.
            const float selectedPeriod = getSelectedPeriod();
            const float synthesisPeriod = selectedPeriod / std::max(0.5f, ratio);

            if (shouldSchedule)
                updatePitchMarksAndSchedule(mono, selectedPeriod, synthesisPeriod,
                                            targetSourcePeriod);
            else if (belowMinimumAnalysisOnly)
                updateBelowMinimumAnalysis(targetSourcePeriod);

            // Read the fixed-latency dry path and the already scheduled OLA
            // output at the same output time. This keeps bypass transitions
            // phase/time aligned with the wet path.
            const std::int64_t delayedInputTime = sampleClock_ - latencySamples_;
            const float delayedVoiced = delayedInputTime >= 0
                ? voicedDelay_[ringIndex(delayedInputTime, inputRingSize_)] : 0.0f;
            voicedSmoother_.setTargetValue(delayedVoiced);
            const float voicedMix = voicedSmoother_.getNextValue();

            float wet[kMaxChannels] { 0.0f, 0.0f };
            const size_t outputIndex = ringIndex(outputClock_, outputRingSize_);
            const float weight = outputWeight_[outputIndex];
            const bool hasWet = outputGeneration_[outputIndex] == olaGeneration_
                             && weight > kWetThreshold;
            if (hasWet && telemetry_ != nullptr
                && telemetry_->firstAcceptedSample >= 0
                && telemetry_->firstWetOutputSample < 0)
                telemetry_->firstWetOutputSample = outputClock_;

            // A skipped/late grain can leave an OLA hole. Crossfade the wet
            // contribution back to the latency-matched dry path instead of
            // hard-switching the mix to zero for one sample (which clicks).
            // Retain the last wet value briefly and decay it toward dry while
            // the availability smoother closes; reopen smoothly when OLA data
            // returns. Both paths retain the exact same fixed host delay.
            wetAvailabilitySmoother_.setTargetValue(hasWet ? 1.0f : 0.0f);
            const float wetAvailability = wetAvailabilitySmoother_.getNextValue();

            for (int ch = 0; ch < kMaxChannels; ++ch)
            {
                const float dry = delayedInputTime >= 0 && ch < channels
                    ? inputRing_[static_cast<size_t>(ch)][ringIndex(delayedInputTime, inputRingSize_)]
                    : 0.0f;
                if (hasWet)
                    wet[ch] = outputAccum_[static_cast<size_t>(ch)][outputIndex] / weight;
                else
                {
                    lastWetOutput_[static_cast<size_t>(ch)] +=
                        (dry - lastWetOutput_[static_cast<size_t>(ch)]) * wetFallbackCoefficient_;
                    wet[ch] = lastWetOutput_[static_cast<size_t>(ch)];
                }

                if (hasWet)
                    lastWetOutput_[static_cast<size_t>(ch)] = wet[ch];

                if (ch < channels)
                {
                    const float mix = amount * active * voicedMix * wetAvailability;
                    if (ch == 0 && telemetry_ != nullptr)
                    {
                        if (hasWet && mix > 0.001f)
                            ++telemetry_->wetOutputSamples;
                        // The initial acquisition interval is intentionally
                        // latency-matched dry. Count only holes after wet output
                        // has begun; those are genuine continuity regressions.
                        if (delayedInputTime >= 0
                            && amount * active * voicedMix > 0.001f && !hasWet
                            && telemetry_->firstWetOutputSample >= 0)
                        {
                            ++telemetry_->voicedDryFallbacks;
                            if (telemetry_->wetFallbackTraceCount
                                < telemetry_->wetFallbackTrace.size())
                            {
                                auto& trace = telemetry_->wetFallbackTrace[
                                    telemetry_->wetFallbackTraceCount++];
                                trace.outputSample = outputClock_;
                                trace.delayedInputSample = delayedInputTime;
                                trace.accumulatedWeight = weight;
                                trace.slotGeneration = outputGeneration_[outputIndex];
                                trace.activeGeneration = olaGeneration_;
                                trace.lastAcceptedOutputStart =
                                    telemetry_->previousAcceptedOutputStart;
                                trace.lastAcceptedOutputEnd =
                                    telemetry_->previousAcceptedOutputEnd;
                            }
                        }
                    }
                    buffer.setSample(ch, i, dry + mix * (wet[ch] - dry));

                    // Sample-accurate test capture of the pre-blend wet signal and
                    // actual dry leakage weight. Buffers must be pre-sized by tests;
                    // bounded indexed writes preserve processBlock's no-allocation rule.
                    if (ch == 0 && telemetry_ != nullptr
                        && (telemetry_->capturedPureWet != nullptr
                            || telemetry_->capturedDryLeakageWeight != nullptr
                            || telemetry_->capturedWetAvailable != nullptr))
                    {
                        const auto captureIndex = telemetry_->capturedFrameCount;
                        if (telemetry_->capturedPureWet != nullptr)
                        {
                            auto& capture = *telemetry_->capturedPureWet;
                            if (captureIndex < capture.size())
                                capture[captureIndex] = hasWet ? wet[0] : 0.0f;
                            else
                                telemetry_->captureOverflow = true;
                        }
                        if (telemetry_->capturedDryLeakageWeight != nullptr)
                        {
                            auto& capture = *telemetry_->capturedDryLeakageWeight;
                            if (captureIndex < capture.size())
                                capture[captureIndex] = 1.0f - mix;
                            else
                                telemetry_->captureOverflow = true;
                        }
                        if (telemetry_->capturedWetAvailable != nullptr)
                        {
                            auto& capture = *telemetry_->capturedWetAvailable;
                            if (captureIndex < capture.size())
                                capture[captureIndex] = hasWet ? 1u : 0u;
                            else
                                telemetry_->captureOverflow = true;
                        }
                        ++telemetry_->capturedFrameCount;
                    }
                }
                outputAccum_[static_cast<size_t>(ch)][outputIndex] = 0.0f;
            }
            outputWeight_[outputIndex] = 0.0f;
            outputGeneration_[outputIndex] = 0u;

            inputWritePosition_ = (inputWritePosition_ + 1) % inputRingSize_;
            ++sampleClock_;
            ++outputClock_;
        }
    }

private:
    friend struct SpotProEngineTestAccess;

    static constexpr int kMaxChannels = 2;

    enum class GrainDecision
    {
        Accepted,
        NotReady,
        TooLate,
        OutOfRange
    };

    static int computeGrainHalfLength(float period, int inputRingSize,
                                       float supportFraction = 0.75f) noexcept
    {
        // Accept only the two support modes used by the prepared engine.
        // Invalid values must not be silently clamped into a valid mode.
        if (!std::isfinite(period) || period <= 0.0f
            || inputRingSize < 24
            || !std::isfinite(supportFraction)
            || (supportFraction != 0.515f && supportFraction != 0.75f))
            return 0;

        // Preserve the original valid-input float multiplication/ceil result.
        // Promote only after multiplication so boundary rounding is unchanged.
        const float requestedProduct = period * supportFraction;
        const double requested = std::ceil(static_cast<double>(requestedProduct));
        const int maximumHalfLength = inputRingSize / 3;

        // Check the product, conversion range, and clamp bounds before casting.
        if (!std::isfinite(requestedProduct) || !std::isfinite(requested)
            || requested > static_cast<double>(std::numeric_limits<int>::max())
            || maximumHalfLength < 8)
            return 0;

        return std::clamp(static_cast<int>(requested), 8, maximumHalfLength);
    }

    int computePreparedGrainHalfLength(float period) const noexcept
    {
        // Use the same full support at every prepared minimum frequency.
        // The fixed 2.5-period latency covers source-mark age plus 2H lookback;
        // reducing H for the 105 Hz range caused measurable OLA coverage holes.
        return computeGrainHalfLength(period, inputRingSize_, 0.75f);
    }

    static size_t ringIndex(std::int64_t absoluteSample, int size) noexcept
    {
        const auto modulus = static_cast<std::int64_t>(size);
        auto index = absoluteSample % modulus;
        if (index < 0)
            index += modulus;
        return static_cast<size_t>(index);
    }

    float readInputLinear(int channel, double absolutePosition) const noexcept
    {
        if (absolutePosition < 0.0 || !std::isfinite(absolutePosition))
            return 0.0f;

        const auto base = static_cast<std::int64_t>(std::floor(absolutePosition));
        const float fraction = static_cast<float>(absolutePosition - static_cast<double>(base));
        const size_t indexA = ringIndex(base, inputRingSize_);
        const size_t indexB = ringIndex(base + 1, inputRingSize_);
        const auto& ring = inputRing_[static_cast<size_t>(channel)];
        return ring[indexA] + fraction * (ring[indexB] - ring[indexA]);
    }

    float readMonoAt(std::int64_t absoluteSample) const noexcept
    {
        if (absoluteSample < 0)
            return 0.0f;
        const size_t index = ringIndex(absoluteSample, inputRingSize_);
        const float left = inputRing_[0][index];
        if (activeChannels_ < 2)
            return left;
        const float right = inputRing_[1][index];
        return 0.5f * (left + static_cast<float>(stereoAnalysisPolarity_) * right);
    }
    bool hasLocalPeriodicityAtPeriod(float candidatePeriod) const noexcept
    {
        constexpr int windowSize = 24;
        if (!std::isfinite(candidatePeriod) || inputRingSize_ <= 0)
            return false;
        const int lag = static_cast<int>(std::lround(candidatePeriod));
        // hasLocalPeriodicityAtPeriod() runs after writing the current sample at
        // sampleClock_ and before ++sampleClock_, so sampleClock_ is inclusive.
        const auto isLagResident = [this, windowSize](int candidateLag) noexcept -> bool
        {
            if (candidateLag < 8)
                return false;
            const std::int64_t oldestResident = std::max<std::int64_t>(
                0, (sampleClock_ + 1) - static_cast<std::int64_t>(inputRingSize_));
            const std::int64_t earliestTap = sampleClock_
                - static_cast<std::int64_t>(windowSize - 1)
                    * static_cast<std::int64_t>(candidateLag)
                    / static_cast<std::int64_t>(windowSize - 1)
                - static_cast<std::int64_t>(candidateLag);
            return earliestTap >= oldestResident;
        };
        if (!isLagResident(lag))
            return false;

        // Spread a fixed number of taps across one complete candidate period.
        // A contiguous 24-sample window contains almost no waveform variation
        // at low F0/high sample rates (e.g. 45 Hz at 96 kHz), so its demeaned
        // energy collapses near waveform peaks and falsely marks voiced audio
        // unvoiced. Period-spaced taps retain bounded O(24) audio-thread work.
        const auto periodOffset = [lag, windowSize](int tap) noexcept -> std::int64_t
        {
            return static_cast<std::int64_t>(tap) * static_cast<std::int64_t>(lag)
                / static_cast<std::int64_t>(windowSize - 1);
        };

        double meanA = 0.0;
        double meanB = 0.0;
        for (int i = 0; i < windowSize; ++i)
        {
            const auto offset = periodOffset(i);
            meanA += readMonoAt(sampleClock_ - offset);
            meanB += readMonoAt(sampleClock_ - offset - lag);
        }
        meanA /= windowSize;
        meanB /= windowSize;

        double covariance = 0.0;
        double energyA = 0.0;
        double energyB = 0.0;
        for (int i = 0; i < windowSize; ++i)
        {
            const auto offset = periodOffset(i);
            const double a = readMonoAt(sampleClock_ - offset) - meanA;
            const double b = readMonoAt(sampleClock_ - offset - lag) - meanB;
            covariance += a * b;
            energyA += a * a;
            energyB += b * b;
        }
        const double normalizer = std::sqrt(energyA * energyB);
        if (normalizer < 1.0e-12 || energyA < 1.0e-8)
            return false;
        const double periodicity = covariance / normalizer;
        const double rms = std::sqrt(energyA / static_cast<double>(windowSize));
        if (periodicity < 0.55 || rms < 1.0e-4)
            return false;

        // Reject octave-down subharmonic locks when the optional half-lag window
        // is resident: if correlation at lag / 2 matches the full lag, candidatePeriod
        // is 2x the true fundamental period.
        const int halfLag = lag / 2;
        const auto oldestResident = std::max<std::int64_t>(
            0, (sampleClock_ + 1) - static_cast<std::int64_t>(inputRingSize_));
        const auto earliestHalfLagTap = sampleClock_
            - static_cast<std::int64_t>(lag) - static_cast<std::int64_t>(halfLag);
        if (halfLag >= 8 && earliestHalfLagTap >= oldestResident)
        {
            // Use the same period-spaced tap positions as the full-period
            // correlation. A contiguous half-lag window would reintroduce the
            // short-window energy failure this check is intended to avoid.
            double meanH = 0.0;
            for (int i = 0; i < windowSize; ++i)
                meanH += readMonoAt(sampleClock_ - periodOffset(i) - halfLag);
            meanH /= static_cast<double>(windowSize);

            double covH = 0.0;
            double energyH = 0.0;
            for (int i = 0; i < windowSize; ++i)
            {
                const double a = readMonoAt(sampleClock_ - periodOffset(i)) - meanA;
                const double h = readMonoAt(sampleClock_ - periodOffset(i) - halfLag) - meanH;
                covH += a * h;
                energyH += h * h;
            }
            const double normH = std::sqrt(energyA * energyH);
            if (normH >= 1.0e-12)
            {
                const double halfPeriodicity = covH / normH;
                if (halfPeriodicity > 0.85 * periodicity && halfPeriodicity >= 0.55)
                    return false;
            }
        }

        return true;
    }

    bool findWaveformEpoch(double expected, int radius, double boundedPeriod,
                           double timingSigmaFraction, bool useTimingWeight,
                           std::int64_t causalRightLimit,
                           std::int64_t minAllowedMark,
                           double& epoch,
                           double maximumSearchPeriods = 1.05,
                           int rightRadius = -1,
                           double fundamentalPeriod = -1.0) const noexcept
    {
        if (!std::isfinite(expected) || !std::isfinite(boundedPeriod)
            || boundedPeriod <= 0.0 || radius < 1 || rightRadius == 0
            || rightRadius < -1 || inputRingSize_ <= 0)
            return false;

        const auto centre = static_cast<std::int64_t>(std::llround(expected));
        const auto effectiveRightRadius = rightRadius < 0 ? radius : rightRadius;
        const auto requestedFirst = std::max<std::int64_t>(
            1, centre - static_cast<std::int64_t>(radius));
        const auto first = std::max(requestedFirst, minAllowedMark);
        // Tracking is intentionally asymmetric: retain the full historical
        // left search for phase tolerance, but limit right-side lookahead so
        // a confirmed epoch is available to the grain scheduler sooner.
        // The right interpolation tap must already have been written.
        const auto last = std::min(
            centre + static_cast<std::int64_t>(effectiveRightRadius),
            causalRightLimit - 1);
        const auto maximumSearchWidth = static_cast<std::int64_t>(std::ceil(
            maximumSearchPeriods * sampleRate_ / static_cast<double>(minimumFrequencyHz))) + 4;
        if (last <= first || last - first > maximumSearchWidth)
            return false;

        // Do not silently clip a requested epoch window at the ring's oldest
        // resident sample. Searching only its surviving tail can select a
        // different cycle and disguise an expired phase anchor as a valid hit.
        // The physical ring may still contain stale values in the overwritten
        // prefix, so reject the whole search before reading any candidate.
        const auto oldestInputSample = std::max<std::int64_t>(
            0, sampleClock_ - static_cast<std::int64_t>(inputRingSize_));
        const auto newestWrittenSample = sampleClock_ - 1;
        if (requestedFirst < oldestInputSample || first < oldestInputSample
            || last + 1 > newestWrittenSample || last + 1 > causalRightLimit)
            return false;

        const double trackingSigma = std::max(2.0, timingSigmaFraction * boundedPeriod);

        // Estimate the phase of the fundamental component directly instead of
        // choosing among every positive-going crossing in the composite waveform.
        // A harmonic-rich voice can cross zero several times per F0 cycle; ranking
        // those crossings by lobe height or proximity can lock to a formant
        // harmonic and then fail the independent period validator. A one-cycle
        // Fourier projection rejects integer harmonics and returns the phase of
        // the F0 component itself. The fixed tap count bounds audio-thread work;
        // fractional reads keep the estimate stable when the period is non-integer.
        constexpr int kFundamentalPhaseTapCount = 128;
        const double phaseProjectionPeriod = std::isfinite(fundamentalPeriod)
            && fundamentalPeriod > 0.0 ? fundamentalPeriod : boundedPeriod;
        // causalRightLimit is exclusive: the newest readable sample is one before it.
        // Fractional interpolation reads floor(position) + 1, so ending the
        // projection at the exclusive limit would read one sample too far.
        const double latestSample = static_cast<double>(causalRightLimit - 1);
        const double phaseWindowStart = latestSample - phaseProjectionPeriod;
        // A phase estimate is valid only when a complete F0 cycle is resident.
        // Do not fall through to a partial-window peak/crossing search: that can
        // read a different harmonic lobe and fabricate an epoch from incomplete
        // causal evidence. Production acquisition waits for a complete window.
        // Use the projection only when the complete causal F0 cycle is resident.
        // During a partial startup window, retain the established causal crossing
        // search below; never inspect a future sample or reject a valid partial window.
        if (phaseWindowStart >= static_cast<double>(oldestInputSample)
            && latestSample <= static_cast<double>(newestWrittenSample))

        {
            std::array<double, kFundamentalPhaseTapCount> phaseSamples {};
            double mean = 0.0;
            for (int tap = 0; tap < kFundamentalPhaseTapCount; ++tap)
            {
                const double position = phaseWindowStart
                    + phaseProjectionPeriod * static_cast<double>(tap)
                        / static_cast<double>(kFundamentalPhaseTapCount);
                const auto base = static_cast<std::int64_t>(std::floor(position));
                const double fraction = position - static_cast<double>(base);
                const double left = static_cast<double>(readMonoAt(base));
                const double right = static_cast<double>(readMonoAt(base + 1));
                const double value = left + fraction * (right - left);
                phaseSamples[static_cast<std::size_t>(tap)] = value;
                mean += value;
            }
            mean /= static_cast<double>(kFundamentalPhaseTapCount);

            double cosineProjection = 0.0;
            double sineProjection = 0.0;
            double energy = 0.0;
            constexpr double twoPi = 6.283185307179586476925286766559;
            for (int tap = 0; tap < kFundamentalPhaseTapCount; ++tap)
            {
                const double position = phaseWindowStart
                    + phaseProjectionPeriod * static_cast<double>(tap)
                        / static_cast<double>(kFundamentalPhaseTapCount);
                const double relativePhase = twoPi * (position - latestSample)
                                           / phaseProjectionPeriod;
                const double value = phaseSamples[static_cast<std::size_t>(tap)] - mean;
                cosineProjection += value * std::cos(relativePhase);
                sineProjection += value * std::sin(relativePhase);
                energy += value * value;
            }

            const double rms = std::sqrt(
                energy / static_cast<double>(kFundamentalPhaseTapCount));
            const double fundamentalMagnitude = std::hypot(
                cosineProjection, sineProjection);
            const double minimumFundamentalMagnitude = std::max(
                1.0e-8, rms * static_cast<double>(kFundamentalPhaseTapCount) * 1.0e-5);
            if (std::isfinite(fundamentalMagnitude)
                && fundamentalMagnitude > minimumFundamentalMagnitude)
            {
                double fundamentalPhase = std::atan2(
                    cosineProjection, sineProjection);
                if (fundamentalPhase < 0.0)
                    fundamentalPhase += twoPi;

                // The phase projection gives the most recent positive-going
                // zero crossing of the fundamental. Move by whole F0 periods
                // to the crossing nearest the expected source epoch, then
                // enforce the same complete-window and ring-residency bounds
                // as the legacy waveform detector.
                double candidate = latestSample
                    - fundamentalPhase * phaseProjectionPeriod / twoPi;
                candidate += std::round((expected - candidate) / phaseProjectionPeriod)
                           * phaseProjectionPeriod;
                if (std::isfinite(candidate) && candidate >= static_cast<double>(first)
                    && candidate <= static_cast<double>(last)
                    && candidate >= static_cast<double>(minAllowedMark)
                    && candidate <= static_cast<double>(causalRightLimit))
                {
                    epoch = candidate;
                    return true;
                }
            }
        }




        // Epochs are positive-going zero crossings, not waveform crests.
        // Search directly in the predicted epoch window so asymmetric glottal
        // pulses do not depend on a guessed crest phase. Rank crossings by the
        // energy of their following positive lobe, with timing preference when
        // tracking has an established phase anchor.
        const auto maxLobeLookahead = static_cast<std::int64_t>(
            std::ceil(0.85 * boundedPeriod));
        const double invTwoSigmaSq = 0.5 / (trackingSigma * trackingSigma);
        double bestZeroCrossScore = -1.0;
        double bestZeroCrossEpoch = 0.0;
        for (auto index = first + 1; index <= last; ++index)
        {
            const double previous = static_cast<double>(readMonoAt(index - 1));
            const double current = static_cast<double>(readMonoAt(index));
            if (!(std::isfinite(previous) && std::isfinite(current)
                  && previous <= 0.0 && current > 0.0))
                continue;

            const double denominator = current - previous;
            if (denominator <= 1.0e-12)
                continue;
            const double candidate = static_cast<double>(index - 1)
                + std::clamp(-previous / denominator, 0.0, 1.0);
            const auto lobeEnd = std::min(causalRightLimit, index + maxLobeLookahead);
            double lobePeak = current;
            for (auto scan = index + 1; scan <= lobeEnd; ++scan)
            {
                const double value = static_cast<double>(readMonoAt(scan));
                if (std::isfinite(value))
                    lobePeak = std::max(lobePeak, value);
            }
            if (!(lobePeak > 1.0e-5))
                continue;

            double score = lobePeak * lobePeak;
            if (useTimingWeight)
            {
                const double delta = candidate - expected;
                score *= std::exp(-delta * delta * invTwoSigmaSq);
            }
            if (score > bestZeroCrossScore)
            {
                bestZeroCrossScore = score;
                bestZeroCrossEpoch = candidate;
            }
        }
        if (bestZeroCrossScore > 0.0)
        {
            epoch = bestZeroCrossEpoch;
            return true;
        }

        // Signals without a positive-going crossing (for example deliberately
        // unipolar test fixtures) retain the established parabolic-peak fallback.
        double bestScore = -1.0;
        std::int64_t bestIndex = -1;
        double energy = 0.0;
        for (auto index = first; index <= last; ++index)
        {
            const float value = readMonoAt(index);
            energy += static_cast<double>(value) * static_cast<double>(value);
            if (!(std::isfinite(value) && value > 0.0f))
                continue;

            double score = static_cast<double>(value) * static_cast<double>(value);
            if (useTimingWeight)
            {
                const double distance = (static_cast<double>(index) - expected)
                                      / trackingSigma;
                score *= std::exp(-0.5 * distance * distance);
            }
            if (score > bestScore)
            {
                bestScore = score;
                bestIndex = index;
            }
        }

        // Silence and flat/DC windows are not waveform epochs. A strict
        // interior maximum with negative curvature is required for a peak.
        if (bestIndex <= first || bestIndex >= last || energy < 1.0e-10)
            return false;

        // The ring stores float samples, but evaluate the small second
        // difference in double: near a low-F0 peak its curvature is tiny,
        // so float subtraction can discard significant mantissa bits.
        const double left = static_cast<double>(readMonoAt(bestIndex - 1));
        const double centreValue = static_cast<double>(readMonoAt(bestIndex));
        const double right = static_cast<double>(readMonoAt(bestIndex + 1));
        const double denominator = left - 2.0 * centreValue + right;
        if (centreValue < 1.0e-5 || denominator >= -1.0e-8)
            return false;

        double fractional = 0.5 * (left - right) / denominator;
        fractional = std::clamp(fractional, -0.5, 0.5);

        // Preserve the original peak estimate for signals without a
        // usable positive-going crossing in the predicted epoch window.
        epoch = static_cast<double>(bestIndex) + fractional;
        return true;
    }

    void invalidatePendingOla() noexcept
    {
        // Generation tagging invalidates all future OLA contributions in O(1)
        // on the audio thread. Old ring contents are ignored and lazily cleared
        // when a new grain next writes to each slot.
        ++olaGeneration_;
        if (olaGeneration_ == 0u)
        {
            std::fill(outputGeneration_.begin(), outputGeneration_.end(), 0u);
            olaGeneration_ = 1u;
        }
    }

    static double selectSourceMarkForSynthesisEpoch(double synthesisTime,
                                                    double previousMark,
                                                    double latestMark) noexcept
    {
        const double distanceToPrevious = std::abs(synthesisTime - previousMark);
        const double distanceToLatest = std::abs(synthesisTime - latestMark);
        return distanceToPrevious <= distanceToLatest ? previousMark : latestMark;
    }

    static bool hasAvailableSourceEpoch(double synthesisTime,
                                        double latestSourceMark) noexcept
    {
        return std::isfinite(synthesisTime) && std::isfinite(latestSourceMark)
            && synthesisTime <= latestSourceMark;
    }

    double resolveMappedSourceMark(double synthesisTime, float period) const noexcept
    {
        if (synthesisTime <= latestSourceMark_
            || !epochPeriodPredictor_.hasPrediction(6))
            return synthesisTime;

        const double lockedPeriod = static_cast<double>(epochPeriodPredictor_.value(0.0f));
        const double offset = synthesisTime - latestSourceMark_;
        if (!(std::isfinite(lockedPeriod) && lockedPeriod > 0.0
              && std::isfinite(offset) && offset > 0.0
              && offset <= 2.0 * lockedPeriod))
            return synthesisTime;

        // Continuous 2-cycle predictive mapping: avoids modulo phase wrap across
        // 1.0 * lockedPeriod and stays invariant when latestSourceMark_ advances
        // by +lockedPeriod upon real peak arrival.
        double mappedSourceMark = synthesisTime - 2.0 * lockedPeriod;

        const int halfLength = computePreparedGrainHalfLength(period);
        if (halfLength <= 0)
            return std::numeric_limits<double>::quiet_NaN();
        const double span = 2.0 * static_cast<double>(halfLength);
        const double sourceStart = mappedSourceMark - span;

        // If the oldest tap fell behind the input ring's resident window, retry
        // one locked cycle forward only when all taps in that cycle are resident.
        if (checkInputTapBounds(sourceStart, mappedSourceMark) == GrainDecision::OutOfRange)
        {
            const double candidateMark = mappedSourceMark + lockedPeriod;
            if (checkInputTapBounds(candidateMark - span, candidateMark) == GrainDecision::Accepted)
                mappedSourceMark = candidateMark;
        }

        return mappedSourceMark;
    }

    float getSelectedPeriod() const noexcept
    {
        return std::clamp(sourcePeriod_,
            static_cast<float>(sampleRate_ / maximumFrequencyHz),
            static_cast<float>(sampleRate_ / minimumFrequencyHz_));
    }

    void updateBelowMinimumAnalysis(float inputPeriod) noexcept
    {
        if (!(std::isfinite(inputPeriod) && inputPeriod > 0.0f))
            return;
        const double period = static_cast<double>(inputPeriod);
        const int radius = std::max(1, static_cast<int>(std::ceil(0.525 * period)));
        const auto causalRightLimit = sampleClock_ - 1;
        const auto oldestInputSample = std::max<std::int64_t>(
            0, sampleClock_ - static_cast<std::int64_t>(inputRingSize_));
        if (!haveAnalysisMark_)
        {
            const double expected = static_cast<double>(sampleClock_) - 0.525 * period - 2.0;
            if (static_cast<std::int64_t>(std::llround(expected)) - radius < 1)
                return;
            expectedAnalysisMark_ = expected;
            haveAnalysisMark_ = true;
        }
        const auto centre = static_cast<std::int64_t>(std::llround(expectedAnalysisMark_));
        const auto completeRight = centre + static_cast<std::int64_t>(radius) + 1;
        double detectedEpoch = 0.0;
        if (!findWaveformEpoch(expectedAnalysisMark_, radius, period, 0.16, false,
                               causalRightLimit, oldestInputSample, detectedEpoch, 2.1))
        {
            if (causalRightLimit >= completeRight)
            {
                haveAnalysisMark_ = false;
                haveSourceMark_ = false;
                expectedAnalysisMark_ = static_cast<double>(sampleClock_) - 0.525 * period - 2.0;
            }
            return;
        }
        if (telemetry_ != nullptr)
        {
            ++telemetry_->epochDetections;
            if (telemetry_->firstEpochDetectionSample < 0)
            {
                telemetry_->firstEpochSample = detectedEpoch;
                telemetry_->firstEpochDetectionSample = sampleClock_;
            }
            telemetry_->lastDetectedEpochSample = detectedEpoch;
            telemetry_->lastEpochDetectionSample = sampleClock_;
            if (telemetry_->detectedEpochTraceCount
                < telemetry_->detectedEpochSamples.size())
            {
                telemetry_->detectedEpochSamples[
                    telemetry_->detectedEpochTraceCount++] = detectedEpoch;
            }
        }
        if (haveSourceMark_)
        {
            const double interval = detectedEpoch - latestSourceMark_;
            const double maximumPeriod = sampleRate_ / static_cast<double>(minimumFrequencyHz_);
            if (std::isfinite(interval) && interval > maximumPeriod + 0.05 && telemetry_ != nullptr)
            {
                ++telemetry_->invalidEpochIntervals;
                ++telemetry_->invalidEpochIntervalsOutOfRange;
                ++telemetry_->aboveMaximumPeriodRejections;
                telemetry_->lastRejectedEpochInterval = interval;
                telemetry_->lastRejectedMinimumPeriod = sampleRate_ / static_cast<double>(maximumFrequencyHz);
                telemetry_->lastRejectedMaximumPeriod = maximumPeriod;
                telemetry_->lastRejectedPeriodBoundaryResidual = interval - maximumPeriod;
                telemetry_->lastRejectedReacquisitionCount = 0;
            }
        }
        previousSourceMark_ = latestSourceMark_;
        latestSourceMark_ = detectedEpoch;
        haveSourceMark_ = true;
        expectedAnalysisMark_ = detectedEpoch + period;
    }

    // Retry retained source epochs every audio sample. A newly detected
    // epoch can be one interpolation tap short; waiting for the next waveform
    // detection would make it a full period late despite the tap becoming
    // resident on the following sample.
    bool scheduleAvailableGrains(float /*period*/, float synthesisPeriod,
                                  bool allowFinalBoundaryLookahead = false) noexcept
    {
        const double minimumPeriod = sampleRate_ / static_cast<double>(maximumFrequencyHz);
        const double maximumPeriod = sampleRate_ / static_cast<double>(minimumFrequencyHz_);
        // Grain support must follow the same slew-limited source-period state
        // that drives the synthesis clock. The raw per-frame pitch estimate can
        // jump between analysis frames; using it here moves the causal OLA
        // window boundary independently of nextSynthesisSourceTime_, creating
        // uncovered output intervals even when every grain is accepted.
        // Confirmed waveform epochs define source-cycle support. The
        // slew-limited pitch-tracker period can lag during F0 acquisition or
        // octave correction; using it alone can make early grains too short
        // for the observed source cycle and leave uncovered OLA intervals.
        const float confirmedSourcePeriod =
            (reacquisitionObservations_ >= 6 && epochPeriodPredictor_.hasPrediction(1))
                ? epochPeriodPredictor_.value(sourcePeriod_) : sourcePeriod_;
        const double boundedPeriod = std::clamp(
            static_cast<double>(confirmedSourcePeriod), minimumPeriod, maximumPeriod);
        // Normal scheduling remains on confirmed waveform epochs. The only
        // permitted lookahead is the single, explicit voiced-boundary tail call
        // below; its horizon is capped to one corrected synthesis period.
        // The output hop grows during downward correction. Size the Hann
        // support from the larger of the source and synthesis periods so
        // adjacent synthesis grains retain overlap. Cap it at the engine's
        // 45 Hz design period so the past-only source span remains within the
        // already-declared fixed-latency budget.
        const float preparedMinPeriod = static_cast<float>(
            sampleRate_ / static_cast<double>(maximumFrequencyHz));
        const float preparedMaxPeriod = static_cast<float>(
            sampleRate_ / static_cast<double>(minimumFrequencyHz_));
        const float boundedSynthesisPeriod = std::clamp(
            synthesisPeriod, preparedMinPeriod, preparedMaxPeriod);
        const float grainPeriod = static_cast<float>(std::max(
            boundedPeriod, static_cast<double>(boundedSynthesisPeriod)));

        // Generate synthesis epochs at the corrected period. For upward
        // correction a source grain can be reused; for downward correction
        // some source epochs are skipped. Source grains themselves remain
        // un-resampled, preserving their local spectral envelope.
        int scheduled = 0;
        // updatePitchMarksAndSchedule() runs once per input sample. Bound
        // startup-only deferrals independently from accepted-grain scheduling.
        int startupDeferrals = 0;
        // During continuous voicing, schedule only confirmed waveform epochs.
        // A single extra hop is permitted only on the input-side voiced->unvoiced
        // transition, to cover the already latency-delayed voiced tail. Scheduling
        // that reused epoch continuously would add one full pitch period to the
        // measured wet group delay. The boundary-only grain still passes the
        // ordinary source-tap and output-deadline validators.
        const double permittedLookahead = allowFinalBoundaryLookahead
            ? static_cast<double>(boundedSynthesisPeriod) : 0.0;
        while (scheduled < 4 && startupDeferrals < 4 && haveSourceMark_
               && nextSynthesisSourceTime_
                    <= latestSourceMark_ + permittedLookahead)
        {
            // If a correction jump makes a synthesis epoch too old to emit, skip
            // that epoch rather than writing into already-consumed OLA memory.
            // The bounded catch-up keeps processBlock deterministic.
            int skipped = 0;
            while (skipped < 4)
            {
                const int candidateHalf = computePreparedGrainHalfLength(grainPeriod);
                if (candidateHalf <= 0)
                    return false;

                const auto candidateCentre = static_cast<std::int64_t>(std::llround(
                    nextSynthesisSourceTime_ + static_cast<double>(latencySamples_)
                    - static_cast<double>(candidateHalf)));
                if (candidateCentre - candidateHalf >= outputClock_)
                    break;

                // The synthesis cursor can legitimately trail the newest
                // confirmed source epoch by one waveform period when a
                // previous grain was deferred during cold acquisition. Do
                // not count that stale epoch as a deadline miss: first test
                // whether re-anchoring to the newest confirmed waveform mark
                // restores a future output window. This preserves the phase
                // lock and uses a real, already-observed source cycle; it does
                // not predict an unobserved epoch or increase host latency.
                if (latestSourceMark_ > nextSynthesisSourceTime_)
                {
                    const auto latestCandidateCentre =
                        static_cast<std::int64_t>(std::llround(
                            latestSourceMark_ + static_cast<double>(latencySamples_)
                            - static_cast<double>(candidateHalf)));
                    if (latestCandidateCentre - candidateHalf >= outputClock_)
                    {
                        nextSynthesisSourceTime_ = latestSourceMark_;
                        break;
                    }
                }

                // Capture the candidate that actually missed its deadline,
                // before advancing the synthesis cursor for bounded recovery.
                if (telemetry_ != nullptr)
                {
                    telemetry_->lastDeadlineSkipSampleClock = sampleClock_;
                    telemetry_->lastDeadlineSkipOutputClock = outputClock_;
                    telemetry_->lastDeadlineSkipSourceCursor = nextSynthesisSourceTime_;
                    telemetry_->lastDeadlineSkipLatestSourceMark = latestSourceMark_;
                    telemetry_->lastDeadlineSkipPeriod = grainPeriod;
                    telemetry_->lastDeadlineSkipHalfLength = candidateHalf;
                    telemetry_->lastDeadlineSkipCandidateCentre = candidateCentre;
                    telemetry_->lastDeadlineSkipOutputStart = candidateCentre - candidateHalf;
                }
                nextSynthesisSourceTime_ += boundedSynthesisPeriod;
                ++skipped;
            }
            if (telemetry_ != nullptr && skipped > 0)
            {
                telemetry_->schedulerDeadlineSkips += static_cast<std::uint64_t>(skipped);
                telemetry_->lastDeadlineSkipCount = skipped;
            }

            // A deadline miss is not an ordinary synthesis-hop skip: the
            // phase relationship between the pending cursor and the source
            // marks is no longer proven. Do not substitute the nearest old
            // mark or resume wet output from the advanced cursor. Re-anchor
            // from a newly detected waveform epoch and complete the normal
            // six-interval reacquisition before scheduling again.
            if (skipped > 0)
            {
                // A deadline miss invalidates both the synthesis/source phase
                // relationship and the analysis search window that led to it.
                // Return now: do not let this same sample re-detect an epoch
                // inside the stale window and immediately recreate the anchor.
                // The next audio sample starts a genuinely cold, causal search.
                haveAnalysisMark_ = false;
                haveSourceMark_ = false;
                previousSourceMark_ = 0.0;
                latestSourceMark_ = 0.0;
                epochPeriodPredictor_.reset();
                reacquisitionObservations_ = 0;
                return true;
            }

            // Keep output timing on the corrected synthesis clock, but
            // extract from the nearest *observed* waveform epoch. This avoids
            // reading a fractional-cycle-shifted source window while retaining
            // causal source taps and the same declared output timeline.
            double selectedSourceMark = selectSourceMarkForSynthesisEpoch(
                nextSynthesisSourceTime_, previousSourceMark_, latestSourceMark_);

            // A synthesis cursor can remain close to the previous observed
            // epoch while the newest observed epoch is already available. The
            // nearest-mark choice is phase-safe, but using that old mark can
            // make source age + grain lookback exceed the fixed host delay.
            // In that case, re-anchor to the newest *observed* epoch only when
            // its complete source span is resident within the declared delay
            // and its corresponding OLA window is still in the future. This
            // discards stale synthesis time rather than emitting wet audio
            // whose source is older than the latency-matched dry path.
            const int halfLength = computePreparedGrainHalfLength(grainPeriod);
            if (halfLength <= 0)
                return false;
            const double maximumSourceMarkAge =
                static_cast<double>(latencySamples_)
                - 2.0 * static_cast<double>(halfLength);
            if (static_cast<double>(sampleClock_) - selectedSourceMark
                    > maximumSourceMarkAge
                && static_cast<double>(sampleClock_) - latestSourceMark_
                    <= maximumSourceMarkAge)
            {
                const auto latestCandidateCentre =
                    static_cast<std::int64_t>(std::llround(
                        latestSourceMark_ + static_cast<double>(latencySamples_)
                        - static_cast<double>(halfLength)));
                if (latestCandidateCentre - halfLength >= outputClock_)
                {
                    nextSynthesisSourceTime_ = latestSourceMark_;
                    selectedSourceMark = latestSourceMark_;
                }
            }

            // Defer only a source span that begins before stream sample zero.
            // Use the exact shared half-length calculation and source-start
            // expression used by scheduleGrain(); genuine ring expiry after
            // the stream has advanced remains the validator's responsibility.
            const double candidateSourceStart =
                selectedSourceMark - 2.0 * static_cast<double>(halfLength);
            const auto minReadIndex =
                static_cast<std::int64_t>(std::floor(candidateSourceStart));
            const auto oldestInputSample = std::max<std::int64_t>(
                0, sampleClock_ - static_cast<std::int64_t>(inputRingSize_));

            if (oldestInputSample == 0 && minReadIndex < 0)
            {
                nextSynthesisSourceTime_ +=
                    static_cast<double>(boundedSynthesisPeriod);
                ++startupDeferrals;
                continue;
            }

            const auto decision = scheduleGrain(
                selectedSourceMark, grainPeriod,
                nextSynthesisSourceTime_ + static_cast<double>(latencySamples_),
                boundedSynthesisPeriod);

            // The decision transition owns cursor advancement: NotReady
            // retains the exact epoch, Accepted consumes it once, and an
            // expired/late span invalidates phase continuity.
            if (!commitGrainDecision(decision, boundedSynthesisPeriod))
                break;

            ++scheduled;
        }

        return false;
    }
    void updatePitchMarksAndSchedule(float /*mono*/, float period,
                                      float synthesisPeriod,
                                      float acquisitionPeriod) noexcept
    {

        const double minimumPeriod = sampleRate_ / static_cast<double>(maximumFrequencyHz);
        const double maximumPeriod = sampleRate_ / static_cast<double>(minimumFrequencyHz_);
        const double boundedPeriod = std::clamp(static_cast<double>(period),
                                                minimumPeriod, maximumPeriod);
        // Incoming pitch guides phase acquisition only; it never changes the
        // slew-limited synthesis period or counts as a waveform confirmation.
        const double boundedAcquisitionPeriod = std::clamp(
            std::isfinite(acquisitionPeriod) && acquisitionPeriod > 0.0f
                ? static_cast<double>(acquisitionPeriod) : boundedPeriod,
            minimumPeriod, maximumPeriod);
        // Retry a retained epoch before waiting for another waveform detection.
        if (haveSourceMark_ && reacquisitionObservations_ >= 6
            && epochPeriodPredictor_.hasPrediction(1)
            && scheduleAvailableGrains(period, synthesisPeriod))
            return;
        const bool coldAcquisition = !haveAnalysisMark_ || !haveSourceMark_;
        const bool waveformPeriodLocked = haveSourceMark_
            && reacquisitionObservations_ >= 6
            && epochPeriodPredictor_.hasPrediction(1);
        const bool confirmationPhase = haveSourceMark_ && !waveformPeriodLocked;
        const double measuredSearchPeriod = epochPeriodPredictor_.value(
            static_cast<float>(boundedAcquisitionPeriod));
        const double activeSearchPeriod = coldAcquisition
            || (confirmationPhase && reacquisitionObservations_ == 0)
                ? boundedAcquisitionPeriod : measuredSearchPeriod;
        const int acquisitionRadius = std::max(1, static_cast<int>(
            std::ceil(0.525 * boundedAcquisitionPeriod)));
        const int confirmationRadius = std::max(1, static_cast<int>(
            std::ceil(0.25 * activeSearchPeriod)));
        const int trackingRadius = std::clamp(
            static_cast<int>(std::lround(0.12 * activeSearchPeriod)), 2, 256);
        // A real, locally periodic F0 transition can move the next waveform
        // epoch outside the steady-state +/-12% tracking window. Expand only
        // around the tracker-reported new period, with a hard 35% cap so an
        // octave/subharmonic candidate cannot pull the phase search a full cycle.
        const double acquisitionPeriodDelta =
            std::abs(boundedAcquisitionPeriod - activeSearchPeriod);
        const bool detectedPitchTransition = waveformPeriodLocked
            && acquisitionPeriodDelta > 0.12 * activeSearchPeriod;
        const int maximumTransitionRadius = std::max(
            trackingRadius, static_cast<int>(std::ceil(0.35 * activeSearchPeriod)));
        const int transitionRadius = std::clamp(
            static_cast<int>(std::ceil(acquisitionPeriodDelta + 2.0)),
            trackingRadius, maximumTransitionRadius);
        const int radius = coldAcquisition ? acquisitionRadius
            : (confirmationPhase ? confirmationRadius
                : (detectedPitchTransition ? transitionRadius : trackingRadius));
        // Keep the locked epoch search symmetric. The previous 1%-period
        // right-hand cap made the detector brittle when the vocal waveform's
        // positive peak shifted with its amplitude envelope; a missed or
        // displaced epoch creates an OLA hole even when the scheduler itself
        // records no deadline skip. The measured Live Vocal source lookback
        // is 417 samples against 651 declared, leaving room for the bounded
        // tracking radius without increasing host latency. Cold acquisition,
        // confirmation, and locked tracking all use their selected radius.
        const int searchRightRadius = radius;
        const double timingSigmaFraction = detectedPitchTransition ? 0.20
            : (waveformPeriodLocked ? 0.08 : 0.16);
        const bool useTimingWeight = !coldAcquisition;

        if (!haveAnalysisMark_)
        {
            // Wait until the complete cold-acquisition window, including its
            // interpolation guard, is resident. Do not clamp a negative startup
            // centre to an artificial sample because that biases phase selection.
            const double startupExpected = static_cast<double>(sampleClock_)
                                          - 0.525 * boundedAcquisitionPeriod - 2.0;
            const auto startupCentre = static_cast<std::int64_t>(
                std::llround(startupExpected));
            if (startupCentre - static_cast<std::int64_t>(acquisitionRadius) < 1)
            {
                if (telemetry_ != nullptr)
                    ++telemetry_->epochNotReady;
                return;
            }
            expectedAnalysisMark_ = startupExpected;
            haveAnalysisMark_ = true;
        }

        // Search only causal samples. A cold acquisition uses a broad window;
        // once a source phase is established, tracking narrows to +/-12%.
        const auto causalRightLimit = sampleClock_ - 1;
        const auto oldestInputSample = std::max<std::int64_t>(
            0, sampleClock_ - static_cast<std::int64_t>(inputRingSize_));
        // expectedAnalysisMark_ is maintained in positive-going
        // zero-crossing coordinates. Keep the search window in that same
        // coordinate system for cold acquisition and locked tracking.
        const auto expectedCentre = static_cast<std::int64_t>(
            std::llround(expectedAnalysisMark_));
        const auto completeWindowLeftLimit =
            expectedCentre - static_cast<std::int64_t>(radius);
        const auto completeWindowRightLimit =
            expectedCentre + static_cast<std::int64_t>(searchRightRadius) + 1;
        // Cold acquisition has no reliable phase anchor; confirmation and
        // locked tracking retain a timing preference, with a wider sigma until
        // the independent six-interval waveform lock is complete.
        const auto minimumResidentSample = std::max<std::int64_t>(1, oldestInputSample);
        if (completeWindowLeftLimit < minimumResidentSample)
        {
            // The expected window has fallen behind the resident ring. Do not
            // wait for its right edge: discard the stale phase and reacquire.
            if (telemetry_ != nullptr)
                ++telemetry_->epochMisses;
            haveSourceMark_ = false;
            epochPeriodPredictor_.reset();
            reacquisitionObservations_ = 0;
            expectedAnalysisMark_ = std::max(
                static_cast<double>(acquisitionRadius + 1),
                static_cast<double>(sampleClock_) - 0.525 * boundedAcquisitionPeriod - 2.0);
            return;
        }

        double detectedEpoch = 0.0;
        if (!findWaveformEpoch(expectedAnalysisMark_, radius, activeSearchPeriod,
                               timingSigmaFraction, useTimingWeight, causalRightLimit,
                               oldestInputSample, detectedEpoch, 1.05,
                               searchRightRadius, boundedAcquisitionPeriod))
        {
            // A partial right-hand window is not a miss; retain its expected
            // phase until the interpolation guard becomes causally available.
            if (causalRightLimit < completeWindowRightLimit)
            {
                if (telemetry_ != nullptr)
                    ++telemetry_->epochNotReady;
                return;
            }

            if (telemetry_ != nullptr)
                ++telemetry_->epochMisses;
            haveSourceMark_ = false;
            epochPeriodPredictor_.reset();
            reacquisitionObservations_ = 0;
            expectedAnalysisMark_ = std::max(
                static_cast<double>(acquisitionRadius + 1),
                static_cast<double>(sampleClock_) - 0.525 * boundedAcquisitionPeriod - 2.0);
            return;
        }

        if (telemetry_ != nullptr)
            ++telemetry_->epochDetections;
        if (telemetry_ != nullptr)
        {
            if (telemetry_->firstEpochDetectionSample < 0)
            {
                telemetry_->firstEpochSample = detectedEpoch;
                telemetry_->firstEpochDetectionSample = sampleClock_;
            }
            telemetry_->lastDetectedEpochSample = detectedEpoch;
            telemetry_->lastEpochDetectionSample = sampleClock_;
            // Keep an independent trace of waveform epochs detected by the
            // production acquisition/tracking path. This is not reconstructed
            // from accepted source marks, so tests can compare the two streams.
            if (telemetry_->detectedEpochTraceCount
                < telemetry_->detectedEpochSamples.size())
            {
                telemetry_->detectedEpochSamples[
                    telemetry_->detectedEpochTraceCount++] = detectedEpoch;
            }
        }

        if (!haveSourceMark_)
        {
            // The first epoch is only a phase anchor, never a period
            // measurement. Six subsequent waveform-to-waveform observations
            // are required before the scheduler is allowed to emit wet grains.
            epochPeriodPredictor_.reset();
            previousSourceMark_ = detectedEpoch;
            latestSourceMark_ = detectedEpoch;
            nextSynthesisSourceTime_ = detectedEpoch;
            haveSourceMark_ = true;
            reacquisitionObservations_ = 0;
            expectedAnalysisMark_ = detectedEpoch + boundedAcquisitionPeriod;
            return;
        }

        // Feed only intervals between strictly increasing, confirmed waveform
        // peaks. Any discontinuity starts a fresh run; pitch-tracker estimates
        // never enter this independent waveform phase/period history.
        const double measuredInterval = detectedEpoch - latestSourceMark_;
        const double minimumPeriodSamples =
            sampleRate_ / static_cast<double>(maximumFrequencyHz);
        const double maximumPeriodSamples =
            sampleRate_ / static_cast<double>(minimumFrequencyHz_);
        // Epoch peak spacing includes a small amplitude-envelope-dependent
        // timing shift even when the carrier is exactly at the configured
        // minimum frequency. Permit at most one sample of excess period at
        // this upper boundary (0.102% at 45 Hz / 44.1 kHz); retain the tighter
        // lower-bound guard so short intervals and octave errors stay rejected.
        constexpr double kMinimumPeriodBoundaryEpsilonSamples = 0.05;
        constexpr double kMaximumPeriodMeasurementToleranceSamples = 1.0;
        const bool validInterval = std::isfinite(measuredInterval)
            && detectedEpoch > latestSourceMark_
            && measuredInterval >= minimumPeriodSamples - kMinimumPeriodBoundaryEpsilonSamples
            && measuredInterval <= maximumPeriodSamples + kMaximumPeriodMeasurementToleranceSamples;
        const double activeEpochPeriod = epochPeriodPredictor_.value(
            static_cast<float>(measuredInterval));
        const bool matchesEstablishedEpochPeriod =
            std::isfinite(activeEpochPeriod) && activeEpochPeriod > 0.0
            && std::abs(measuredInterval - activeEpochPeriod)
                <= 0.15 * activeEpochPeriod;
        // The MPM period is independently waveform-validated by the local
        // periodicity gate before this function runs. During a genuine pitch
        // transition, allow the observed epoch interval to enter the predictor's
        // six-observation leap-confirmation path instead of resetting it.
        const bool matchesDetectedPitchPeriod =
            std::isfinite(boundedAcquisitionPeriod) && boundedAcquisitionPeriod > 0.0
            && std::abs(measuredInterval - boundedAcquisitionPeriod)
                <= 0.15 * boundedAcquisitionPeriod;
        // During acquisition/reacquisition there is no trusted waveform-period
        // history yet. Never seed that history with an arbitrary harmonic crossing:
        // the interval must agree with the independently validated MPM period.
        // Once a waveform period exists, retain the established-period lock while
        // still allowing a separately validated pitch transition to be confirmed.
        const bool withinActiveEpochLock = epochPeriodPredictor_.hasPrediction(1)
            ? (matchesEstablishedEpochPeriod || matchesDetectedPitchPeriod)
            : matchesDetectedPitchPeriod;

        if (!validInterval || !withinActiveEpochLock)
        {
            if (telemetry_ != nullptr)
            {
                ++telemetry_->invalidEpochIntervals;
                telemetry_->lastRejectedEpochInterval = measuredInterval;
                telemetry_->lastRejectedExpectedPeriod = activeEpochPeriod;
                telemetry_->lastRejectedMinimumPeriod = minimumPeriodSamples;
                telemetry_->lastRejectedMaximumPeriod = maximumPeriodSamples;
                telemetry_->lastRejectedPeriodBoundaryResidual =
                    measuredInterval > maximumPeriodSamples
                        ? measuredInterval - maximumPeriodSamples
                        : (measuredInterval < minimumPeriodSamples
                            ? measuredInterval - minimumPeriodSamples : 0.0);
                telemetry_->lastRejectedReacquisitionCount = reacquisitionObservations_;
                if (!validInterval)
                {
                    ++telemetry_->invalidEpochIntervalsOutOfRange;
                    if (std::isfinite(measuredInterval))
                    {
                        if (measuredInterval < minimumPeriodSamples)
                            ++telemetry_->belowMinimumPeriodRejections;
                        else if (measuredInterval > maximumPeriodSamples)
                            ++telemetry_->aboveMaximumPeriodRejections;
                    }
                }
                else
                    ++telemetry_->invalidEpochIntervalsLockMismatch;
            }
            epochPeriodPredictor_.reset();
            reacquisitionObservations_ = 0;
            if (telemetry_ != nullptr)
                telemetry_->currentReacquisitionObservations = 0;
            if (detectedEpoch > latestSourceMark_)
            {
                previousSourceMark_ = detectedEpoch;
                latestSourceMark_ = detectedEpoch;
            }
            expectedAnalysisMark_ = detectedEpoch + boundedAcquisitionPeriod;
            return;
        }

        if (!epochPeriodPredictor_.observe(static_cast<float>(measuredInterval)))
        {
            if (telemetry_ != nullptr)
                ++telemetry_->rejectedEpochPeriodObservations;

            // A six-observation leap candidate is deliberately rejected until
            // it is confirmed. Preserve the old locked predictor and synthesis
            // cursor during that bounded confirmation window; resetting here
            // would erase candidateCount on every sample and make a genuine
            // pitch transition impossible to confirm. The next expected epoch
            // follows the independently validated MPM period while the old
            // phase lock continues to cover the output timeline.
            if (reacquisitionObservations_ >= 6
                && epochPeriodPredictor_.hasPrediction(6))
            {
                previousSourceMark_ = latestSourceMark_;
                latestSourceMark_ = detectedEpoch;
                expectedAnalysisMark_ = detectedEpoch + boundedAcquisitionPeriod;
                return;
            }

            epochPeriodPredictor_.reset();
            reacquisitionObservations_ = 0;
            if (telemetry_ != nullptr)
                telemetry_->currentReacquisitionObservations = 0;
            previousSourceMark_ = detectedEpoch;
            latestSourceMark_ = detectedEpoch;
            expectedAnalysisMark_ = detectedEpoch + boundedAcquisitionPeriod;
            return;
        }

        previousSourceMark_ = latestSourceMark_;
        latestSourceMark_ = detectedEpoch;
        const bool completingReacquisition = (reacquisitionObservations_ == 5);
        if (reacquisitionObservations_ < 6)
            ++reacquisitionObservations_;
        if (telemetry_ != nullptr)
        {
            telemetry_->currentReacquisitionObservations = reacquisitionObservations_;
            telemetry_->maximumReacquisitionObservations = std::max(
                telemetry_->maximumReacquisitionObservations, reacquisitionObservations_);
        }
        if (reacquisitionObservations_ < 6)
        {
            expectedAnalysisMark_ = detectedEpoch
                + static_cast<double>(epochPeriodPredictor_.value(
                    static_cast<float>(boundedAcquisitionPeriod)));
            return;
        }
        if (completingReacquisition)
        {
            // The waveform tracker has now confirmed six consecutive source
            // intervals. Use that measured period to seed the Studio synthesis
            // clock instead of carrying the reset-time 220 Hz period through a
            // long 5%-per-10-ms slew. That startup slew made early accepted
            // grains hop at the wrong cadence even after waveform lock, which
            // shifted the measured wet envelope and reduced modulation
            // correlation. Preserve the already-computed pitch-correction
            // ratio while replacing only its source-period reference.
            const float lockedSourcePeriod = epochPeriodPredictor_.value(
                static_cast<float>(boundedAcquisitionPeriod));
            if (std::isfinite(lockedSourcePeriod) && lockedSourcePeriod > 0.0f
                && std::isfinite(sourcePeriod_) && sourcePeriod_ > 0.0f
                && std::isfinite(synthesisPeriod) && synthesisPeriod > 0.0f)
            {
                const float synthesisRatio = synthesisPeriod / sourcePeriod_;
                sourcePeriod_ = std::clamp(lockedSourcePeriod,
                    static_cast<float>(minimumPeriod),
                    static_cast<float>(maximumPeriod));
                synthesisPeriod = sourcePeriod_ * synthesisRatio;
            }
            nextSynthesisSourceTime_ = latestSourceMark_;
        }

        scheduleAvailableGrains(period, synthesisPeriod);

        expectedAnalysisMark_ = detectedEpoch
            + static_cast<double>(epochPeriodPredictor_.value(
                static_cast<float>(boundedAcquisitionPeriod)));
    }

    bool commitGrainDecision(GrainDecision decision, float synthesisPeriod) noexcept
    {
        if (decision == GrainDecision::NotReady)
        {
            if (telemetry_ != nullptr)
                ++telemetry_->retriedNotReady;
            return false;
        }

        if (decision == GrainDecision::TooLate
            || decision == GrainDecision::OutOfRange)
        {
            if (telemetry_ != nullptr)
            {
                if (decision == GrainDecision::TooLate)
                    ++telemetry_->rejectedTooLate;
                else
                    ++telemetry_->rejectedOutOfRange;
            }
            haveSourceMark_ = false;
            epochPeriodPredictor_.reset();
            reacquisitionObservations_ = 0;
            return false;
        }

        nextSynthesisSourceTime_ += std::max(1.0f, synthesisPeriod);
        return true;
    }

    GrainDecision checkInputTapBounds(double sourceStart,
                                      double sourceEnd) const noexcept
    {
        if (!std::isfinite(sourceStart) || !std::isfinite(sourceEnd)
            || sourceEnd < sourceStart || sourceStart < 0.0)
            return GrainDecision::OutOfRange;

        // sampleClock_ is the next-write cursor: [oldest, newest] is resident.
        const auto oldestInputSample = std::max<std::int64_t>(
            0, sampleClock_ - static_cast<std::int64_t>(inputRingSize_));
        const auto newestInputSample = sampleClock_ - 1;

        // readInputLinear() accesses floor(position) and floor(position) + 1.
        const auto minReadIndex = static_cast<std::int64_t>(std::floor(sourceStart));
        const auto maxReadIndex = static_cast<std::int64_t>(std::floor(sourceEnd)) + 1;

        if (minReadIndex < oldestInputSample)
            return GrainDecision::OutOfRange;
        if (maxReadIndex > newestInputSample)
            return GrainDecision::NotReady;
        return GrainDecision::Accepted;
    }

    GrainDecision validateGrain(double sourceStart,
                                 double sourceEnd,
                                 std::int64_t outputStart,
                                 std::int64_t outputEnd) const noexcept
    {
        const auto recordHardRejection = [this, sourceStart, sourceEnd,
                                          outputStart, outputEnd](
            GrainRejectionReason reason,
            std::int64_t minReadIndex,
            std::int64_t maxReadIndex,
            std::int64_t oldestInputSample,
            std::int64_t newestInputSample) noexcept
        {
            if (telemetry_ == nullptr)
                return;
            telemetry_->lastHardRejectedGrainReason = reason;
            telemetry_->lastRejectedSourceStart = sourceStart;
            telemetry_->lastRejectedSourceEnd = sourceEnd;
            telemetry_->lastRejectedMinReadIndex = minReadIndex;
            telemetry_->lastRejectedMaxReadIndex = maxReadIndex;
            telemetry_->lastRejectedOldestInputSample = oldestInputSample;
            telemetry_->lastRejectedNewestInputSample = newestInputSample;
            telemetry_->lastRejectedOutputStart = outputStart;
            telemetry_->lastRejectedOutputEnd = outputEnd;
            telemetry_->lastRejectedOutputClock = outputClock_;
            telemetry_->lastRejectedOutputRingSize = outputRingSize_;
        };

        // Preserve the existing scheduler decision while identifying malformed
        // source geometry before any floating-point to integer conversion.
        if (!std::isfinite(sourceStart) || !std::isfinite(sourceEnd)
            || sourceEnd < sourceStart || sourceStart < 0.0)
        {
            recordHardRejection(GrainRejectionReason::InvalidSourceSpan,
                                -1, -1, -1, sampleClock_ - 1);
            return GrainDecision::OutOfRange;
        }

        const auto oldestInputSample = std::max<std::int64_t>(
            0, sampleClock_ - static_cast<std::int64_t>(inputRingSize_));
        const auto newestInputSample = sampleClock_ - 1;

        // Include exactly the two taps read by linear interpolation:
        // floor(position), floor(position) + 1. No extra left-hand tap exists.
        const double minTap = std::floor(sourceStart);
        const double maxTap = std::floor(sourceEnd) + 1.0;
        if (minTap < 0.0
            || maxTap > static_cast<double>(std::numeric_limits<std::int64_t>::max())
            || minTap > static_cast<double>(std::numeric_limits<std::int64_t>::max()))
        {
            recordHardRejection(GrainRejectionReason::InvalidSourceSpan,
                                -1, -1, oldestInputSample, newestInputSample);
            return GrainDecision::OutOfRange;
        }
        const auto minReadIndex = static_cast<std::int64_t>(minTap);
        const auto maxReadIndex = static_cast<std::int64_t>(maxTap);

        if (minReadIndex < oldestInputSample)
        {
            recordHardRejection(GrainRejectionReason::InputRingExpired,
                                minReadIndex, maxReadIndex,
                                oldestInputSample, newestInputSample);
            return GrainDecision::OutOfRange;
        }
        if (maxReadIndex > newestInputSample)
        {
            // NotReady is a transient causal wait, not a hard rejection.
            // Track it separately so it cannot overwrite the last hard failure.
            if (telemetry_ != nullptr)
                telemetry_->lastTransientGrainReason = GrainRejectionReason::InputRingNotReady;
            return GrainDecision::NotReady;
        }

        if (outputEnd <= outputStart)
        {
            recordHardRejection(GrainRejectionReason::InvalidOutputSpan,
                                minReadIndex, maxReadIndex,
                                oldestInputSample, newestInputSample);
            return GrainDecision::OutOfRange;
        }
        if (outputStart < outputClock_)
        {
            recordHardRejection(GrainRejectionReason::OutputDeadlineMissed,
                                minReadIndex, maxReadIndex,
                                oldestInputSample, newestInputSample);
            return GrainDecision::TooLate;
        }

        // outputEnd is exclusive: preserve '>' (not '>='), so a grain whose
        // exclusive end equals the ring horizon remains valid.
        if (outputEnd > outputClock_ + static_cast<std::int64_t>(outputRingSize_))
        {
            recordHardRejection(GrainRejectionReason::OutputRingOverflow,
                                minReadIndex, maxReadIndex,
                                oldestInputSample, newestInputSample);
            return GrainDecision::OutOfRange;
        }

        return GrainDecision::Accepted;
    }

    GrainDecision scheduleGrain(double sourceMark, float period, double synthesisCentre,
                                float requestedSynthesisPeriod) noexcept
    {
        // Deterministic test seam for the transient source-readiness decision.
        // It is zero in production and never changes causal validation.
        if (testNotReadyRetriesRemaining_ > 0)
        {
            --testNotReadyRetriesRemaining_;
            return GrainDecision::NotReady;
        }

        const int halfLength = computePreparedGrainHalfLength(period);
        if (halfLength <= 0)
            return GrainDecision::OutOfRange;

        // Every prepared range uses H=ceil(0.75P), preserving overlap under
        // the full synthesis-hop envelope while remaining inside the fixed
        // 2.5-period source-lookback/PDC budget.
        const double sourceCentre = sourceMark - static_cast<double>(halfLength);
        const auto outputCentre = static_cast<std::int64_t>(std::llround(
            synthesisCentre - static_cast<double>(halfLength)));

        // Use the same authoritative validator as the scheduler contract.
        // outputEnd is exclusive; the window loop writes through +halfLength.
        const double sourceStart = sourceMark - 2.0 * static_cast<double>(halfLength);
        const double sourceEnd = sourceMark;
        const auto outputStart = outputCentre - halfLength;
        const auto outputEnd = outputCentre + halfLength + 1;

        // Record the actual source lookback demanded by every scheduled grain,
        // including cold acquisition and reacquisition. This is the causal
        // latency requirement (next input write cursor minus earliest source tap),
        // not merely the latency of grains that happened to miss a deadline.
        if (telemetry_ != nullptr && std::isfinite(sourceStart))
        {
            const double required = std::ceil(
                static_cast<double>(sampleClock_) - sourceStart);
            if (required > 0.0
                && required <= static_cast<double>(std::numeric_limits<std::int64_t>::max()))
            {
                const auto requiredSamples = static_cast<std::int64_t>(required);
                if (requiredSamples > telemetry_->maximumRequiredLatencySamples)
                {
                    telemetry_->maximumRequiredLatencySamples = requiredSamples;
                    telemetry_->lastRequiredLatencySampleClock = sampleClock_;
                    telemetry_->lastRequiredSourceMark = sourceMark;
                    telemetry_->lastRequiredSourceStart = sourceStart;
                    telemetry_->lastRequiredSourceMarkAgeSamples =
                        static_cast<std::int64_t>(std::ceil(
                            static_cast<double>(sampleClock_) - sourceMark));
                    telemetry_->lastRequiredGrainLookbackSamples =
                        static_cast<std::int64_t>(std::ceil(sourceMark - sourceStart));
                }
            }
        }

        const auto decision = validateGrain(sourceStart, sourceEnd, outputStart, outputEnd);
        if (decision != GrainDecision::Accepted)
            return decision;

        const auto extractionBounds = checkInputTapBounds(sourceStart, sourceEnd);
        if (extractionBounds != GrainDecision::Accepted)
            return extractionBounds;

        // Use a flat-top window with a cosine edge taper whose width is
        // the minimum overlap at a one-period synthesis hop. For equal
        // adjacent hops, the two edge tapers are complementary (their weights
        // sum to one); for shorter hops, the flat regions overlap instead of
        // creating a narrow Hann trough. The scheduler passes max(source,
        // synthesis) period, so the available support is never shorter than
        // the synthesis hop.
        const int edgeTaperSamples = std::max(
            1, 2 * halfLength - static_cast<int>(std::ceil(period)));
        for (int offset = -halfLength; offset <= halfLength; ++offset)
        {
            const int distanceToEdge = halfLength - std::abs(offset);
            const float taperPosition = std::clamp(
                static_cast<float>(distanceToEdge)
                    / static_cast<float>(edgeTaperSamples),
                0.0f, 1.0f);
            const float window = distanceToEdge >= edgeTaperSamples
                ? 1.0f
                : 0.5f - 0.5f * std::cos(
                    juce::MathConstants<float>::pi * taperPosition);
            if (window <= 0.0f)
                continue;

            const auto outputSample = outputCentre + offset;
            const size_t outputIndex = ringIndex(outputSample, outputRingSize_);
            if (outputGeneration_[outputIndex] != olaGeneration_)
            {
                outputWeight_[outputIndex] = 0.0f;
                for (int ch = 0; ch < kMaxChannels; ++ch)
                    outputAccum_[static_cast<size_t>(ch)][outputIndex] = 0.0f;
                outputGeneration_[outputIndex] = olaGeneration_;
            }
            outputWeight_[outputIndex] += window;
            for (int ch = 0; ch < kMaxChannels; ++ch)
            {
                const float source = readInputLinear(ch, sourceCentre + static_cast<double>(offset));
                outputAccum_[static_cast<size_t>(ch)][outputIndex] += source * window;
            }
        }
        if (telemetry_ != nullptr)
        {
            if (telemetry_->acceptedGrains == 0)
            {
                telemetry_->firstAcceptedSample = sampleClock_;
                telemetry_->firstAcceptedEpochSample = telemetry_->lastDetectedEpochSample;
                telemetry_->firstAcceptedHalfLength = halfLength;
                telemetry_->firstAcceptedOutputStart = outputStart;
            }
            const double synthesisTime = synthesisCentre
                - static_cast<double>(latencySamples_);
            const double sourceToSynthesisOffset = synthesisTime - sourceMark;
            const auto acceptedIndex = telemetry_->acceptedGrains;
            telemetry_->lastSourceToSynthesisOffset = sourceToSynthesisOffset;

            // Welford online statistics: bounded O(1), allocation-free, and
            // updated for every accepted grain even after fixed traces fill.
            if (acceptedIndex == 0)
            {
                telemetry_->minimumSourceToSynthesisOffset = sourceToSynthesisOffset;
                telemetry_->maximumSourceToSynthesisOffset = sourceToSynthesisOffset;
                telemetry_->meanSourceToSynthesisOffset = sourceToSynthesisOffset;
                telemetry_->m2SourceToSynthesisOffset = 0.0;
            }
            else
            {
                telemetry_->minimumSourceToSynthesisOffset = std::min(
                    telemetry_->minimumSourceToSynthesisOffset, sourceToSynthesisOffset);
                telemetry_->maximumSourceToSynthesisOffset = std::max(
                    telemetry_->maximumSourceToSynthesisOffset, sourceToSynthesisOffset);
                const double n = static_cast<double>(acceptedIndex + 1);
                const double delta = sourceToSynthesisOffset
                    - telemetry_->meanSourceToSynthesisOffset;
                telemetry_->meanSourceToSynthesisOffset += delta / n;
                const double delta2 = sourceToSynthesisOffset
                    - telemetry_->meanSourceToSynthesisOffset;
                telemetry_->m2SourceToSynthesisOffset += delta * delta2;
            }

            if (acceptedIndex < telemetry_->acceptedSourceToSynthesisOffsets.size())
            {
                telemetry_->acceptedSourceToSynthesisOffsets[acceptedIndex] =
                    sourceToSynthesisOffset;
                telemetry_->acceptedSynthesisTimes[acceptedIndex] = synthesisTime;
                telemetry_->acceptedOutputCentres[acceptedIndex] = outputCentre;
                telemetry_->acceptedOutputEnds[acceptedIndex] = outputEnd;
                telemetry_->acceptedHalfLengths[acceptedIndex] = halfLength;

                // Compare sourceMark independently with the two confirmed
                // waveform epochs retained by the detector at acceptance time.
            }

            // Measure source-mark spacing independently of synthesis-clock spacing.
            if (telemetry_->hasPreviousAcceptedSourceMark)
            {
                const double sourceHop = sourceMark
                    - telemetry_->previousAcceptedSourceMark;
                telemetry_->lastSourceMarkHop = sourceHop;
                if (acceptedIndex == 1)
                {
                    telemetry_->minimumSourceMarkHop = sourceHop;
                    telemetry_->maximumSourceMarkHop = sourceHop;
                    telemetry_->meanSourceMarkHop = sourceHop;
                    telemetry_->m2SourceMarkHop = 0.0;
                }
                else
                {
                    telemetry_->minimumSourceMarkHop = std::min(
                        telemetry_->minimumSourceMarkHop, sourceHop);
                    telemetry_->maximumSourceMarkHop = std::max(
                        telemetry_->maximumSourceMarkHop, sourceHop);
                    const double count = static_cast<double>(acceptedIndex);
                    const double delta = sourceHop - telemetry_->meanSourceMarkHop;
                    telemetry_->meanSourceMarkHop += delta / count;
                    telemetry_->m2SourceMarkHop += delta
                        * (sourceHop - telemetry_->meanSourceMarkHop);
                }
            }
            telemetry_->previousAcceptedSourceMark = sourceMark;
            telemetry_->hasPreviousAcceptedSourceMark = true;

            // Measure accumulated OLA weight over the actual intersection with
            // the preceding accepted output window, using rounded boundaries.
            double overlapMinimumWeight = 0.0;
            if (telemetry_->hasPreviousAcceptedOutputBounds)
            {
                const auto overlapStart = std::max(
                    outputStart, telemetry_->previousAcceptedOutputStart);
                const auto overlapEnd = std::min(
                    outputEnd, telemetry_->previousAcceptedOutputEnd);
                if (overlapEnd > overlapStart)
                {
                    overlapMinimumWeight = std::numeric_limits<double>::infinity();
                    for (auto sample = overlapStart; sample < overlapEnd; ++sample)
                    {
                        const auto index = ringIndex(sample, outputRingSize_);
                        const double weight = outputGeneration_[index] == olaGeneration_
                            ? static_cast<double>(outputWeight_[index]) : 0.0;
                        overlapMinimumWeight = std::min(overlapMinimumWeight, weight);
                    }
                }
            }
            telemetry_->previousAcceptedOutputStart = outputStart;
            telemetry_->previousAcceptedOutputEnd = outputEnd;
            telemetry_->hasPreviousAcceptedOutputBounds = true;

            // Measure output synthesis-clock spacing independently of source
            // mark spacing. Do not call this source-mark hop: those are
            // intentionally selected from observed waveform epochs.
            if (telemetry_->hasPreviousAcceptedSynthesisTime)
            {
                const double hop = synthesisTime
                    - telemetry_->previousAcceptedSynthesisTime;
                telemetry_->lastSynthesisHop = hop;
                if (acceptedIndex == 1)
                {
                    telemetry_->minimumSynthesisHop = hop;
                    telemetry_->maximumSynthesisHop = hop;
                    telemetry_->meanSynthesisHop = hop;
                    telemetry_->m2SynthesisHop = 0.0;
                }
                else
                {
                    telemetry_->minimumSynthesisHop = std::min(
                        telemetry_->minimumSynthesisHop, hop);
                    telemetry_->maximumSynthesisHop = std::max(
                        telemetry_->maximumSynthesisHop, hop);
                    const double hopCount = static_cast<double>(acceptedIndex);
                    const double delta = hop - telemetry_->meanSynthesisHop;
                    telemetry_->meanSynthesisHop += delta / hopCount;
                    const double delta2 = hop - telemetry_->meanSynthesisHop;
                    telemetry_->m2SynthesisHop += delta * delta2;
                }
            }
            telemetry_->previousAcceptedSynthesisTime = synthesisTime;
            telemetry_->hasPreviousAcceptedSynthesisTime = true;

            ++telemetry_->acceptedGrains;
            if (telemetry_->acceptedOutputTraceCount < telemetry_->acceptedOutputStarts.size())
            {
                const auto traceIndex = telemetry_->acceptedOutputTraceCount++;
                telemetry_->acceptedOutputStarts[traceIndex] = outputStart;
                telemetry_->acceptedSourceMarks[traceIndex] = sourceMark;
                telemetry_->acceptedPreviousEpochs[traceIndex] = previousSourceMark_;
                telemetry_->acceptedLatestEpochs[traceIndex] = latestSourceMark_;
                telemetry_->acceptedRequestedSynthesisPeriods[traceIndex] =
                    static_cast<double>(requestedSynthesisPeriod);
                telemetry_->acceptedOutputCentres[traceIndex] = outputCentre;
                telemetry_->acceptedOutputEnds[traceIndex] = outputEnd;
                telemetry_->acceptedHalfLengths[traceIndex] = halfLength;
                // Compare the independently passed source mark against the
                // detector's two most recent confirmed waveform epochs.
                // A zero error is meaningful only alongside this separate
                // detector history; it is not inferred from the synthesis mark.
                telemetry_->acceptedSourceCycleErrors[traceIndex] = std::min(
                    std::abs(sourceMark - previousSourceMark_),
                    std::abs(sourceMark - latestSourceMark_));
                telemetry_->acceptedOverlapMinimumWeights[traceIndex] =
                    overlapMinimumWeight;
            }
        }
        return GrainDecision::Accepted;
    }

    double sampleRate_ = 44100.0;
    float minimumFrequencyHz_ = minimumFrequencyHz;
    float preparedMinimumFrequencyHz_ = minimumFrequencyHz;
    int inputRingSize_ = 0;
    int outputRingSize_ = 0;
    int latencySamples_ = 0;
    int inputWritePosition_ = 0;
    std::int64_t sampleClock_ = 0; // next input sample write position; newest is sampleClock_ - 1
    std::int64_t outputClock_ = 0; // next OLA output sample to be emitted

    std::array<std::vector<float>, kMaxChannels> inputRing_;
    std::array<std::vector<float>, kMaxChannels> outputAccum_;
    std::vector<float> outputWeight_;
    std::vector<std::uint32_t> outputGeneration_;
    std::uint32_t olaGeneration_ = 1u;
    std::vector<float> voicedDelay_;
    std::array<float, kMaxChannels> lastWetOutput_ {};

    int testNotReadyRetriesRemaining_ = 0;
    TestTelemetry* telemetry_ = nullptr;
    float sourcePeriod_ = 200.0f;
    SpotPeriodPredictor periodPredictor_;
    SpotPeriodPredictor epochPeriodPredictor_;
    float centsSmoothed_ = 0.0f;
    double expectedAnalysisMark_ = 0.0;
    double previousSourceMark_ = 0.0;
    double latestSourceMark_ = 0.0;
    double nextSynthesisSourceTime_ = 0.0;
    bool haveAnalysisMark_ = false;
    bool haveSourceMark_ = false;
    bool wasScheduling_ = false;
    bool belowMinimumAnalysisOnly_ = false;
    int reacquisitionObservations_ = 0;
    int activeChannels_ = 2;
    int stereoAnalysisPolarity_ = 1;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> amountSmoother_;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> activeSmoother_;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> voicedSmoother_;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> wetAvailabilitySmoother_;
    float wetFallbackCoefficient_ = 0.0f;
};

} // namespace ajerry::dsp
