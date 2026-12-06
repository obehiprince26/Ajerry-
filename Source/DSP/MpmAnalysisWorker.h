#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include "MpmPitchTracker.h"
#include "SpscAudioFifo.h"

namespace ajerry::dsp
{
class MpmAnalysisWorker final : private juce::Thread
{
public:
    MpmAnalysisWorker() : juce::Thread("AJERRY MPM analysis") {}
    ~MpmAnalysisWorker() override { stopThread(1000); }

    void start() { if (!isThreadRunning()) startThread(); }
    void stop() { if (isThreadRunning()) stopThread(1000); }
    void resetSession() noexcept { resetRequested_.store(true, std::memory_order_release); }
    bool push(float sample) noexcept { const bool accepted = fifo_.push(sample); if (!accepted) droppedSamples_.fetch_add(1, std::memory_order_relaxed); return accepted; }

    float frequencyHz() const noexcept { return frequencyHz_.load(std::memory_order_relaxed); }
    float clarity() const noexcept { return clarity_.load(std::memory_order_relaxed); }
    bool hasPitch() const noexcept { return hasPitch_.load(std::memory_order_relaxed); }
    std::uint64_t droppedSamples() const noexcept { return droppedSamples_.load(std::memory_order_relaxed); }

private:
    void run() override
    {
        std::array<float, MpmPitchTracker::windowSize> frame {};
        std::size_t filled = 0;
        MpmPitchTracker tracker;

        while (!threadShouldExit())
        {
            if (resetRequested_.exchange(false, std::memory_order_acq_rel))
            {
                float discarded = 0.0f;
                while (fifo_.pop(discarded)) {}
                filled = 0;
                tracker.reset();
                frequencyHz_.store(0.0f, std::memory_order_relaxed);
                clarity_.store(0.0f, std::memory_order_relaxed);
                hasPitch_.store(false, std::memory_order_relaxed);
            }

            float sample = 0.0f;
            if (!fifo_.pop(sample))
            {
                wait(1);
                continue;
            }

            frame[filled++] = sample;
            if (filled == frame.size())
            {
                const auto result = tracker.process(frame.data(), frame.size(), sampleRate_.load(std::memory_order_relaxed));
                frequencyHz_.store(result.frequencyHz, std::memory_order_relaxed);
                clarity_.store(result.clarity, std::memory_order_relaxed);
                hasPitch_.store(result.valid, std::memory_order_release);
                filled = 0;
            }
        }
    }

public:
    void setSampleRate(double rate) noexcept { sampleRate_.store(rate, std::memory_order_relaxed); }

private:
    SpscAudioFifo<float, 65536> fifo_;
    std::atomic<double> sampleRate_ { 44100.0 };
    std::atomic<bool> resetRequested_ { false };
    std::atomic<float> frequencyHz_ { 0.0f };
    std::atomic<float> clarity_ { 0.0f };
    std::atomic<bool> hasPitch_ { false };
    std::atomic<std::uint64_t> droppedSamples_ { 0 };
};
} // namespace ajerry::dsp
