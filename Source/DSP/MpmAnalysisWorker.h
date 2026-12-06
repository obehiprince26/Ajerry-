#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>
#include "MpmPitchTracker.h"
#include "SpscAudioFifo.h"

namespace ajerry::dsp
{
class MpmAnalysisWorker final : private juce::Thread
{
public:
    static constexpr std::size_t hopSize = MpmPitchTracker::windowSize / 4;

    MpmAnalysisWorker() : juce::Thread("AJERRY MPM analysis") {}
    ~MpmAnalysisWorker() override { stopThread(1000); }

    void start() { if (!isThreadRunning()) startThread(); }
    void stop() { if (isThreadRunning()) stopThread(1000); }

    // Advance the session generation instead of clearing the FIFO concurrently.
    // Samples already queued retain the previous generation and are discarded
    // by the consumer; samples pushed after this call belong to the new session.
    void resetSession() noexcept
    {
        sessionGeneration_.fetch_add(1, std::memory_order_acq_rel);
        frequencyHz_.store(0.0f, std::memory_order_release);
        clarity_.store(0.0f, std::memory_order_release);
        hasPitch_.store(false, std::memory_order_release);
    }

    bool push(float sample) noexcept
    {
        const QueuedSample queued { sample, sessionGeneration_.load(std::memory_order_acquire) };
        const bool accepted = fifo_.push(queued);
        if (!accepted)
        {
            droppedSamples_.fetch_add(1, std::memory_order_relaxed);

            // A dropped sample breaks the contiguous audio stream. Advance the
            // generation so the consumer discards queued pre-gap samples and
            // starts a fresh MPM frame after the next accepted sample. Never
            // concatenate audio from opposite sides of a FIFO overflow.
            sessionGeneration_.fetch_add(1, std::memory_order_acq_rel);
            frequencyHz_.store(0.0f, std::memory_order_release);
            clarity_.store(0.0f, std::memory_order_release);
            hasPitch_.store(false, std::memory_order_release);
        }
        return accepted;
    }

    float frequencyHz() const noexcept { return frequencyHz_.load(std::memory_order_relaxed); }
    float clarity() const noexcept { return clarity_.load(std::memory_order_relaxed); }
    bool hasPitch() const noexcept { return hasPitch_.load(std::memory_order_acquire); }
    std::uint64_t droppedSamples() const noexcept { return droppedSamples_.load(std::memory_order_relaxed); }
    void setSampleRate(double rate) noexcept { sampleRate_.store(rate, std::memory_order_relaxed); }

private:
    struct QueuedSample
    {
        float value = 0.0f;
        std::uint32_t generation = 0;
    };

    void run() override
    {
        std::array<float, MpmPitchTracker::windowSize> frame {};
        std::size_t filled = 0;
        MpmPitchTracker tracker;
        auto activeGeneration = sessionGeneration_.load(std::memory_order_acquire);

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
                continue; // stale audio from a previous LISTEN session

            if (sample.generation != activeGeneration)
            {
                tracker.reset();
                filled = 0;
                activeGeneration = sample.generation;
                frequencyHz_.store(0.0f, std::memory_order_relaxed);
                clarity_.store(0.0f, std::memory_order_relaxed);
                hasPitch_.store(false, std::memory_order_release);
            }

            frame[filled++] = sample.value;
            if (filled == frame.size())
            {
                const auto result = tracker.process(frame.data(), frame.size(),
                                                    sampleRate_.load(std::memory_order_relaxed));
                // Do not publish a result if a new session began during analysis.
                if (activeGeneration == sessionGeneration_.load(std::memory_order_acquire))
                {
                    frequencyHz_.store(result.frequencyHz, std::memory_order_relaxed);
                    clarity_.store(result.clarity, std::memory_order_relaxed);
                    hasPitch_.store(result.valid, std::memory_order_release);
                }
                // Keep a 1024-sample analysis window but advance by 256 samples.
                // This gives a fresh estimate every ~5.8 ms at 44.1 kHz without
                // increasing the audio-thread workload or allocating memory.
                std::move(frame.begin() + static_cast<std::ptrdiff_t>(hopSize),
                          frame.end(), frame.begin());
                filled = frame.size() - hopSize;
            }
        }
    }

    SpscAudioFifo<QueuedSample, 65536> fifo_;
    std::atomic<double> sampleRate_ { 44100.0 };
    std::atomic<std::uint32_t> sessionGeneration_ { 0 };
    std::atomic<float> frequencyHz_ { 0.0f };
    std::atomic<float> clarity_ { 0.0f };
    std::atomic<bool> hasPitch_ { false };
    std::atomic<std::uint64_t> droppedSamples_ { 0 };
};
} // namespace ajerry::dsp
