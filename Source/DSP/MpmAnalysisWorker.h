#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "MpmPitchTracker.h"
#include "SpscAudioFifo.h"

namespace ajerry::dsp
{

class MpmAnalysisWorker final : private juce::Thread
{
public:
    static constexpr std::size_t hopSize = MpmPitchTracker::windowSize / 3; // 512 samples at the 1536-sample window.
    static constexpr std::size_t bpmHistorySize = 6000; // 60 s at 100 x 10 ms frames.

    MpmAnalysisWorker() : juce::Thread("AJERRY MPM analysis") {}
    ~MpmAnalysisWorker() override { stop(); }

    void start()
    {
        if (!isThreadRunning())
            startThread();
    }

    // The SPSC indices may only be reset after both producer and consumer
    // have stopped. Never leave a timed-out worker alive across a prepare or
    // release cycle, and never carry stale queued audio into the next session.
    void stop()
    {
        if (isThreadRunning())
            stopThread(-1);
        fifo_.resetWhenStopped();
    }

    // True stream discontinuity/sample-rate reinitialisation only. LISTEN does
    // not reset the continuous MPM tracker.
    void resetSession() noexcept
    {
        const auto newGeneration = sessionGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
        lastConsumedSamplePosition_.store(0, std::memory_order_relaxed);
        lastConsumedGeneration_.store(newGeneration, std::memory_order_release);
        activeCaptureSession_.store(0, std::memory_order_release);
        // The worker is stopped by prepareToPlay before resetSession(). Keep
        // all pitch-result fields inside one sequence-protected publication.
        pitchSequence_.fetch_add(1, std::memory_order_seq_cst); // odd: write in progress
        frequencyHz_.store(0.0f, std::memory_order_seq_cst);
        clarity_.store(0.0f, std::memory_order_seq_cst);
        hasPitch_.store(false, std::memory_order_seq_cst);
        pitchSamplePosition_.store(0, std::memory_order_seq_cst);
        pitchGeneration_.store(newGeneration, std::memory_order_seq_cst);
        pitchSequence_.fetch_add(1, std::memory_order_seq_cst); // even: snapshot published
        maximumQueueLagSamples_.store(0, std::memory_order_release);
        failedCaptureSession_.store(0, std::memory_order_release);
        completedCaptureSession_.store(0, std::memory_order_release);
        clearKeyCandidate();
    }

    // Audio-thread-safe stream invalidation. The worker remains the sole live
    // publisher of the pitch-result tuple; it observes the new generation on
    // the next accepted sample and clears its own publication under the
    // sequence protocol. Until then, readers reject the old tuple because its
    // published generation no longer matches sessionGeneration().
    void invalidateSession() noexcept
    {
        const auto newGeneration =
            sessionGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
        lastConsumedSamplePosition_.store(0, std::memory_order_relaxed);
        lastConsumedGeneration_.store(newGeneration, std::memory_order_release);
        activeCaptureSession_.store(0, std::memory_order_release);
        maximumQueueLagSamples_.store(0, std::memory_order_release);
        failedCaptureSession_.store(0, std::memory_order_release);
        completedCaptureSession_.store(0, std::memory_order_release);
        clearKeyCandidate();
    }

    void beginKeyCapture(std::uint32_t session) noexcept
    {
        activeCaptureSession_.store(session, std::memory_order_release);
        failedCaptureSession_.store(0, std::memory_order_release);
        clearKeyCandidate();
    }

    bool finishCapture(std::uint32_t session, bool complete) noexcept
    {
        QueuedSample marker;
        marker.generation = sessionGeneration_.load(std::memory_order_acquire);
        marker.captureSession = session;
        marker.captureEnd = true;
        marker.captureComplete = complete;

        const bool accepted = fifo_.push(marker);
        if (!accepted)
            failedCaptureSession_.store(session, std::memory_order_release);

        // Cancellation invalidates queued partial evidence immediately. A
        // complete capture keeps its session active until the worker consumes
        // the ordered end marker after all captured samples.
        if (!complete || !accepted)
            activeCaptureSession_.store(0, std::memory_order_release);
        return accepted;
    }

    bool push(float sample, std::uint32_t captureSession = 0,
              std::uint64_t samplePosition = 0) noexcept
    {
        const QueuedSample queued {
            sample,
            sessionGeneration_.load(std::memory_order_acquire),
            captureSession,
            false,
            false,
            samplePosition
        };
        const bool accepted = fifo_.push(queued);
        if (accepted)
            recordQueueLag(samplePosition);
        if (!accepted)
        {
            droppedSamples_.fetch_add(1, std::memory_order_relaxed);

            // A completed LISTEN end marker can still be waiting in this FIFO
            // while subsequent untagged live-pitch samples are published. If
            // one of those pushes overflows, invalidate that pending capture
            // too; otherwise its ordered end marker becomes stale when the
            // generation advances and the processor can wait forever.
            const auto pendingCapture = captureSession != 0
                ? captureSession
                : activeCaptureSession_.load(std::memory_order_acquire);
            if (pendingCapture != 0)
                failedCaptureSession_.store(pendingCapture, std::memory_order_release);

            const auto newGeneration =
                sessionGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
            lastConsumedSamplePosition_.store(0, std::memory_order_relaxed);
            lastConsumedGeneration_.store(newGeneration, std::memory_order_release);
            maximumQueueLagSamples_.store(0, std::memory_order_release);
            activeCaptureSession_.store(0, std::memory_order_release);
            // The generation change makes the previous pitch publication
            // unusable. Do not write pitch-result fields here: this is the
            // audio-thread producer, while the worker is their sole publisher.
            // Keeping one writer is required by the sequence-snapshot protocol.
            clearKeyCandidate();
        }
        return accepted;
    }

    float frequencyHz() const noexcept { return frequencyHz_.load(std::memory_order_seq_cst); }
    float clarity() const noexcept { return clarity_.load(std::memory_order_seq_cst); }
    bool hasPitch() const noexcept { return hasPitch_.load(std::memory_order_seq_cst); }
    std::uint64_t pitchSamplePosition() const noexcept
    {
        return pitchSamplePosition_.load(std::memory_order_seq_cst);
    }
    std::uint32_t sessionGeneration() const noexcept
    {
        return sessionGeneration_.load(std::memory_order_acquire);
    }
    // Published last, after the pitch values and sample timestamp. The audio
    // thread can reject a worker result that raced with an epoch reset.
    std::uint32_t pitchGeneration() const noexcept
    {
        return pitchGeneration_.load(std::memory_order_seq_cst);
    }
    // Even values denote a stable result snapshot; odd values mean the worker
    // is publishing a new frequency/clarity/timestamp tuple.
    std::uint64_t pitchSequence() const noexcept
    {
        return pitchSequence_.load(std::memory_order_seq_cst);
    }
    std::uint64_t droppedSamples() const noexcept { return droppedSamples_.load(std::memory_order_relaxed); }
    std::uint64_t lastConsumedSamplePosition() const noexcept
    {
        return lastConsumedSamplePosition_.load(std::memory_order_acquire);
    }
    std::uint64_t maximumQueueLagSamples() const noexcept
    {
        return maximumQueueLagSamples_.load(std::memory_order_relaxed);
    }
    void setSampleRate(double rate) noexcept { sampleRate_.store(rate, std::memory_order_relaxed); }

    int candidateKey() const noexcept { return candidateKey_.load(std::memory_order_relaxed); }
    int candidateScale() const noexcept { return candidateScale_.load(std::memory_order_relaxed); }
    float keyConfidence() const noexcept { return keyConfidence_.load(std::memory_order_relaxed); }
    bool hasKeyCandidate() const noexcept { return hasKeyCandidate_.load(std::memory_order_acquire); }
    std::uint32_t candidateCaptureSession() const noexcept
    {
        return candidateCaptureSession_.load(std::memory_order_acquire);
    }
    std::uint32_t candidateGeneration() const noexcept
    {
        return candidateGeneration_.load(std::memory_order_acquire);
    }

    std::uint32_t completedCaptureSession() const noexcept
    {
        return completedCaptureSession_.load(std::memory_order_acquire);
    }
    std::uint32_t failedCaptureSession() const noexcept
    {
        return failedCaptureSession_.load(std::memory_order_acquire);
    }
    float completedBpm() const noexcept { return completedBpm_.load(std::memory_order_relaxed); }
    float completedBeatConfidence() const noexcept
    {
        return completedBeatConfidence_.load(std::memory_order_relaxed);
    }

    void clearKeyCandidate() noexcept
    {
        candidateKey_.store(-1, std::memory_order_relaxed);
        candidateScale_.store(0, std::memory_order_relaxed);
        keyConfidence_.store(0.0f, std::memory_order_relaxed);
        hasKeyCandidate_.store(false, std::memory_order_release);
        candidateCaptureSession_.store(0, std::memory_order_relaxed);
        candidateGeneration_.store(0, std::memory_order_release);
    }

private:
    struct QueuedSample
    {
        float value = 0.0f;
        std::uint32_t generation = 0;
        std::uint32_t captureSession = 0;
        bool captureEnd = false;
        bool captureComplete = false;
        std::uint64_t samplePosition = 0;
    };

    void recordQueueLag(std::uint64_t queuedPosition) noexcept
    {
        const auto generation = sessionGeneration_.load(std::memory_order_acquire);
        const auto consumedGeneration = lastConsumedGeneration_.load(std::memory_order_acquire);
        const auto consumed = consumedGeneration == generation
            ? lastConsumedSamplePosition_.load(std::memory_order_acquire) : 0;
        const auto lag = queuedPosition >= consumed ? queuedPosition - consumed : 0;
        const auto maximum = maximumQueueLagSamples_.load(std::memory_order_relaxed);
        // The audio thread is the sole live writer; resetSession() runs only
        // after the worker has stopped. A single store is therefore sufficient
        // and keeps this telemetry update strictly bounded on the producer.
        if (lag > maximum)
            maximumQueueLagSamples_.store(lag, std::memory_order_relaxed);
    }

    struct KeyCandidate
    {
        int key = -1;
        int scale = 0; // 0 = Major, 1 = Natural Minor
        float confidence = 0.0f;
        bool valid = false;
    };

    struct BpmResult
    {
        float bpm = 0.0f;
        float confidence = 0.0f;
    };

    static KeyCandidate estimateKey(const std::array<double, 12>& chroma,
                                    int evidenceFrames) noexcept
    {
        static constexpr double majorProfile[12] {
            6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88
        };
        static constexpr double minorProfile[12] {
            6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17
        };

        double total = 0.0;
        double chromaMean = 0.0;
        int occupiedPitchClasses = 0;
        for (const auto value : chroma)
        {
            total += value;
            chromaMean += value;
            if (value > 1.0e-6)
                ++occupiedPitchClasses;
        }
        if (evidenceFrames < 40 || total < 20.0 || occupiedPitchClasses < 3)
            return {};
        chromaMean /= 12.0;

        double bestScore = -2.0;
        double secondScore = -2.0;
        int bestKey = -1;
        int bestScale = 0;

        for (int scale = 0; scale < 2; ++scale)
        {
            const auto* profile = scale == 0 ? majorProfile : minorProfile;
            double profileMean = 0.0;
            for (int i = 0; i < 12; ++i)
                profileMean += profile[i];
            profileMean /= 12.0;

            for (int key = 0; key < 12; ++key)
            {
                double covariance = 0.0;
                double chromaEnergy = 0.0;
                double profileEnergy = 0.0;
                for (int pc = 0; pc < 12; ++pc)
                {
                    const double x = chroma[static_cast<size_t>(pc)] - chromaMean;
                    const double y = profile[(pc - key + 12) % 12] - profileMean;
                    covariance += x * y;
                    chromaEnergy += x * x;
                    profileEnergy += y * y;
                }

                const double score = covariance
                    / (std::sqrt(chromaEnergy * profileEnergy) + 1.0e-12);
                if (score > bestScore)
                {
                    secondScore = bestScore;
                    bestScore = score;
                    bestKey = key;
                    bestScale = scale;
                }
                else if (score > secondScore)
                {
                    secondScore = score;
                }
            }
        }

        const double separation = bestScore - secondScore;
        if (bestKey < 0 || bestScore < 0.18 || separation < 0.020)
            return {};

        const double evidenceFactor = std::min(1.0,
            static_cast<double>(evidenceFrames) / 120.0);
        const float confidence = static_cast<float>(std::clamp(
            (0.55 * bestScore + 2.5 * separation) * evidenceFactor, 0.0, 1.0));
        return { bestKey, bestScale, confidence, confidence >= 0.15f };
    }

    static BpmResult estimateBpm(const std::array<float, bpmHistorySize>& history,
                                 int writePosition, int framesCollected) noexcept
    {
        if (framesCollected < 400)
            return {};

        double mean = 0.0;
        for (int i = 0; i < framesCollected; ++i)
        {
            const int index = (writePosition - 1 - i
                + static_cast<int>(bpmHistorySize)) % static_cast<int>(bpmHistorySize);
            mean += history[static_cast<size_t>(index)];
        }
        mean /= static_cast<double>(framesCollected);

        double bestScore = 0.0;
        double secondBestScore = 0.0;
        int bestLag = 0;
        std::array<double, 101> lagScores {};
        for (int lag = 30; lag <= 100; ++lag) // 60..200 BPM at 100 frames/second.
        {
            double cross = 0.0;
            double energyA = 0.0;
            double energyB = 0.0;
            const int count = framesCollected - lag;
            for (int i = 0; i < count; ++i)
            {
                const int indexA = (writePosition - 1 - i
                    + static_cast<int>(bpmHistorySize)) % static_cast<int>(bpmHistorySize);
                const int indexB = (writePosition - 1 - i - lag
                    + static_cast<int>(bpmHistorySize) * 2) % static_cast<int>(bpmHistorySize);
                const double a = history[static_cast<size_t>(indexA)] - mean;
                const double b = history[static_cast<size_t>(indexB)] - mean;
                cross += a * b;
                energyA += a * a;
                energyB += b * b;
            }

            const double denominator = std::sqrt(energyA * energyB) + 1.0e-12;
            const double score = cross / denominator;
            lagScores[static_cast<size_t>(lag)] = score;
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

        // Refine the integer-frame autocorrelation peak with a bounded
        // three-point parabola. This improves tempo resolution while keeping
        // the same 60-second capture and 60..200 BPM search range.
        double refinedLag = static_cast<double>(bestLag);
        if (bestLag > 30 && bestLag < 100)
        {
            const double left = lagScores[static_cast<size_t>(bestLag - 1)];
            const double centre = lagScores[static_cast<size_t>(bestLag)];
            const double right = lagScores[static_cast<size_t>(bestLag + 1)];
            const double curvature = left - 2.0 * centre + right;
            if (std::abs(curvature) > 1.0e-12)
                refinedLag += std::clamp(0.5 * (left - right) / curvature, -0.5, 0.5);
        }

        const double prominence = std::clamp(
            (bestScore - secondBestScore) / (std::abs(bestScore) + 1.0e-9), 0.0, 1.0);
        const float confidence = static_cast<float>(std::clamp(
            bestScore * (0.65 + 0.35 * prominence), 0.0, 1.0));
        if (bestLag > 0 && confidence >= 0.12f)
            return { static_cast<float>(6000.0 / refinedLag), confidence };
        return { 0.0f, confidence };
    }

    static void appendBpmFrame(float frameEnergy,
                               std::array<float, bpmHistorySize>& history,
                               int& writePosition,
                               int& framesCollected,
                               float& previousEnergy) noexcept
    {
        const float onset = std::max(0.0f, frameEnergy - previousEnergy);
        previousEnergy = frameEnergy * 0.92f;
        history[static_cast<size_t>(writePosition)] = onset;
        writePosition = (writePosition + 1) % static_cast<int>(bpmHistorySize);
        framesCollected = std::min(static_cast<int>(bpmHistorySize), framesCollected + 1);
    }

    void accumulateKeyEvidence(const MpmPitchTracker::Result& result,
                               std::uint32_t frameSession,
                               std::uint32_t frameGeneration,
                               std::uint32_t& activeKeySession,
                               std::array<double, 12>& histogram,
                               int& evidenceFrames) noexcept
    {
        const auto requestedSession = activeCaptureSession_.load(std::memory_order_acquire);
        if (frameSession == 0 || frameSession != requestedSession)
            return;

        if (frameSession != activeKeySession)
        {
            histogram.fill(0.0);
            evidenceFrames = 0;
            activeKeySession = frameSession;
            clearKeyCandidate();
        }

        if (!result.valid || result.clarity < MpmPitchTracker::minimumClarity
            || !(result.frequencyHz >= 45.0f && result.frequencyHz <= 1000.0f))
            return;

        const float midi = 69.0f + 12.0f * std::log2(result.frequencyHz / 440.0f);
        const int note = static_cast<int>(std::lround(midi));
        const int pitchClass = ((note % 12) + 12) % 12;
        const double weight = static_cast<double>(result.clarity) * result.clarity;
        histogram[static_cast<size_t>(pitchClass)] += weight;
        ++evidenceFrames;

        const auto candidate = estimateKey(histogram, evidenceFrames);
        if (activeCaptureSession_.load(std::memory_order_acquire) != frameSession
            || sessionGeneration_.load(std::memory_order_acquire) != frameGeneration)
            return;
        candidateKey_.store(candidate.key, std::memory_order_relaxed);
        candidateScale_.store(candidate.scale, std::memory_order_relaxed);
        keyConfidence_.store(candidate.confidence, std::memory_order_relaxed);
        candidateCaptureSession_.store(frameSession, std::memory_order_relaxed);
        candidateGeneration_.store(frameGeneration, std::memory_order_release);
        hasKeyCandidate_.store(candidate.valid, std::memory_order_release);
    }

    void run() override
    {
        std::array<float, MpmPitchTracker::windowSize> frame {};
        std::array<std::uint32_t, MpmPitchTracker::windowSize> frameCaptureSession {};
        std::size_t filled = 0;
        MpmPitchTracker tracker;
        std::array<double, 12> chromaHistogram {};
        int chromaEvidenceFrames = 0;
        std::uint32_t activeKeySession = 0;

        std::array<float, bpmHistorySize> onsetHistory {};
        int onsetWritePosition = 0;
        int onsetFramesCollected = 0;
        int beatFrameSampleCount = 0;
        int beatFrameLength = 441;
        double beatFrameSquareSum = 0.0;
        float previousBeatFrameEnergy = 0.0f;
        std::uint32_t activeBpmSession = 0;

        // No generation is established until this worker consumes a sample.
        // startThread() may schedule run() after an invalidation has already
        // advanced sessionGeneration_, so snapshotting it here can skip the
        // first worker-owned reset publication.
        std::uint32_t activeGeneration = 0;
        bool haveActiveGeneration = false;

        while (!threadShouldExit())
        {
            QueuedSample sample;
            if (!fifo_.pop(sample))
            {
                wait(1);
                continue;
            }

            const auto currentGeneration = sessionGeneration_.load(std::memory_order_acquire);
            if (sample.generation != currentGeneration)
                continue;

            if (!sample.captureEnd
                && sample.generation == sessionGeneration_.load(std::memory_order_acquire))
            {
                lastConsumedSamplePosition_.store(sample.samplePosition, std::memory_order_relaxed);
                lastConsumedGeneration_.store(sample.generation, std::memory_order_release);
            }

            if (!haveActiveGeneration || sample.generation != activeGeneration)
            {
                tracker.reset();
                filled = 0;
                activeGeneration = sample.generation;
                haveActiveGeneration = true;
                chromaHistogram.fill(0.0);
                chromaEvidenceFrames = 0;
                activeKeySession = 0;
                onsetHistory.fill(0.0f);
                onsetWritePosition = 0;
                onsetFramesCollected = 0;
                beatFrameSampleCount = 0;
                beatFrameSquareSum = 0.0;
                previousBeatFrameEnergy = 0.0f;
                activeBpmSession = 0;
                // Publish generation invalidation as one coherent tuple.
                // The audio thread must never observe cleared fields with the
                // previous even sequence value.
                pitchSequence_.fetch_add(1, std::memory_order_seq_cst); // odd
                frequencyHz_.store(0.0f, std::memory_order_seq_cst);
                clarity_.store(0.0f, std::memory_order_seq_cst);
                hasPitch_.store(false, std::memory_order_seq_cst);
                pitchSamplePosition_.store(0, std::memory_order_seq_cst);
                pitchGeneration_.store(activeGeneration, std::memory_order_seq_cst);
                pitchSequence_.fetch_add(1, std::memory_order_seq_cst); // even
                clearKeyCandidate();
            }

            if (sample.captureEnd)
            {
                if (sample.captureSession == activeBpmSession)
                {
                    if (sample.captureComplete
                        && activeCaptureSession_.load(std::memory_order_acquire) == sample.captureSession
                        && failedCaptureSession_.load(std::memory_order_acquire) != sample.captureSession)
                    {
                        if (beatFrameSampleCount > 0)
                        {
                            const float frameEnergy = static_cast<float>(
                                std::sqrt(beatFrameSquareSum / static_cast<double>(beatFrameSampleCount)));
                            appendBpmFrame(frameEnergy, onsetHistory, onsetWritePosition,
                                           onsetFramesCollected, previousBeatFrameEnergy);
                        }

                        const auto result = estimateBpm(onsetHistory, onsetWritePosition,
                                                        onsetFramesCollected);
                        completedBpm_.store(result.bpm, std::memory_order_relaxed);
                        completedBeatConfidence_.store(result.confidence, std::memory_order_relaxed);
                        completedCaptureSession_.store(sample.captureSession, std::memory_order_release);
                    }

                    if (activeCaptureSession_.load(std::memory_order_acquire) == sample.captureSession)
                        activeCaptureSession_.store(0, std::memory_order_release);

                    onsetHistory.fill(0.0f);
                    onsetWritePosition = 0;
                    onsetFramesCollected = 0;
                    beatFrameSampleCount = 0;
                    beatFrameSquareSum = 0.0;
                    previousBeatFrameEnergy = 0.0f;
                    activeBpmSession = 0;
                }
                continue;
            }

            if (sample.captureSession != 0
                && sample.captureSession == activeCaptureSession_.load(std::memory_order_acquire))
            {
                if (sample.captureSession != activeBpmSession)
                {
                    onsetHistory.fill(0.0f);
                    onsetWritePosition = 0;
                    onsetFramesCollected = 0;
                    beatFrameSampleCount = 0;
                    beatFrameSquareSum = 0.0;
                    previousBeatFrameEnergy = 0.0f;
                    beatFrameLength = std::max(1, static_cast<int>(std::lround(
                        sampleRate_.load(std::memory_order_relaxed) * 0.01)));
                    activeBpmSession = sample.captureSession;
                }

                const double value = std::isfinite(sample.value) ? sample.value : 0.0f;
                beatFrameSquareSum += value * value;
                ++beatFrameSampleCount;
                if (beatFrameSampleCount >= beatFrameLength)
                {
                    const float frameEnergy = static_cast<float>(
                        std::sqrt(beatFrameSquareSum / static_cast<double>(beatFrameSampleCount)));
                    appendBpmFrame(frameEnergy, onsetHistory, onsetWritePosition,
                                   onsetFramesCollected, previousBeatFrameEnergy);
                    beatFrameSampleCount = 0;
                    beatFrameSquareSum = 0.0;
                }
            }

            frame[filled] = sample.value;
            frameCaptureSession[filled] = sample.captureSession;
            ++filled;

            if (filled == frame.size())
            {
                const auto result = tracker.process(frame.data(), frame.size(),
                                                    sampleRate_.load(std::memory_order_relaxed));
                if (activeGeneration == sessionGeneration_.load(std::memory_order_acquire))
                {
                    pitchSequence_.fetch_add(1, std::memory_order_seq_cst); // odd
                    frequencyHz_.store(result.frequencyHz, std::memory_order_seq_cst);
                    clarity_.store(result.clarity, std::memory_order_seq_cst);
                    hasPitch_.store(result.valid, std::memory_order_seq_cst);
                    pitchSamplePosition_.store(sample.samplePosition, std::memory_order_seq_cst);
                    pitchGeneration_.store(activeGeneration, std::memory_order_seq_cst);
                    pitchSequence_.fetch_add(1, std::memory_order_seq_cst); // even
                }

                const std::uint32_t frameSession = frameCaptureSession[0];
                bool oneCaptureSession = frameSession != 0;
                for (size_t i = 1; i < frameCaptureSession.size(); ++i)
                    if (frameCaptureSession[i] != frameSession)
                    {
                        oneCaptureSession = false;
                        break;
                    }

                if (oneCaptureSession
                    && activeGeneration == sessionGeneration_.load(std::memory_order_acquire))
                    accumulateKeyEvidence(result, frameSession, activeGeneration,
                                          activeKeySession, chromaHistogram, chromaEvidenceFrames);

                std::move(frame.begin() + static_cast<std::ptrdiff_t>(hopSize),
                          frame.end(), frame.begin());
                std::move(frameCaptureSession.begin() + static_cast<std::ptrdiff_t>(hopSize),
                          frameCaptureSession.end(), frameCaptureSession.begin());
                filled = frame.size() - hopSize;
            }
        }
    }

    SpscAudioFifo<QueuedSample, 65536> fifo_;
    std::atomic<double> sampleRate_ { 44100.0 };
    std::atomic<std::uint32_t> sessionGeneration_ { 0 };
    std::atomic<std::uint32_t> activeCaptureSession_ { 0 };
    std::atomic<std::uint32_t> completedCaptureSession_ { 0 };
    std::atomic<std::uint32_t> failedCaptureSession_ { 0 };
    std::atomic<float> completedBpm_ { 0.0f };
    std::atomic<float> completedBeatConfidence_ { 0.0f };
    std::atomic<float> frequencyHz_ { 0.0f };
    std::atomic<float> clarity_ { 0.0f };
    std::atomic<bool> hasPitch_ { false };
    std::atomic<std::uint64_t> pitchSamplePosition_ { 0 };
    std::atomic<std::uint64_t> lastConsumedSamplePosition_ { 0 };
    std::atomic<std::uint32_t> lastConsumedGeneration_ { 0 };
    std::atomic<std::uint64_t> maximumQueueLagSamples_ { 0 };
    std::atomic<std::uint32_t> pitchGeneration_ { 0 };
    std::atomic<std::uint64_t> pitchSequence_ { 0 };
    std::atomic<int> candidateKey_ { -1 };
    std::atomic<int> candidateScale_ { 0 };
    std::atomic<float> keyConfidence_ { 0.0f };
    std::atomic<bool> hasKeyCandidate_ { false };
    std::atomic<std::uint32_t> candidateCaptureSession_ { 0 };
    std::atomic<std::uint32_t> candidateGeneration_ { 0 };
    std::atomic<std::uint64_t> droppedSamples_ { 0 };
};

} // namespace ajerry::dsp
