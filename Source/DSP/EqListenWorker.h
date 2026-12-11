#pragma once

#include <juce_core/juce_core.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "SpscAudioFifo.h"

namespace ajerry::dsp
{

// Read-only EQ LISTEN analyser. The audio thread publishes a bounded stream
// of pre-processing mono samples; windowing, FFT and suggestion decisions run
// exclusively on this worker. No APVTS parameter is ever written here.
class EqListenWorker final : private juce::Thread
{
public:
    static constexpr int fftSize = 4096;
    static constexpr int hopSize = fftSize / 2;
    static constexpr std::uint64_t captureSeconds = 4;

    EqListenWorker() : juce::Thread("AJERRY EQ spectrum analysis")
    {
        for (int i = 0; i < fftSize; ++i)
            window_[static_cast<std::size_t>(i)] = 0.5f - 0.5f * std::cos(
                2.0f * juce::MathConstants<float>::pi * static_cast<float>(i)
                / static_cast<float>(fftSize - 1));
    }

    ~EqListenWorker() override { stop(); }

    void setSampleRate(double sampleRate) noexcept
    {
        sampleRate_.store(std::isfinite(sampleRate) ? std::clamp(sampleRate, 8000.0, 192000.0)
                                                    : 44100.0,
                          std::memory_order_relaxed);
    }

    void start()
    {
        if (!isThreadRunning())
            startThread();
    }

    void stop()
    {
        if (isThreadRunning())
            stopThread(-1);
        fifo_.resetWhenStopped();
    }

    void resetSession() noexcept
    {
        generation_.fetch_add(1, std::memory_order_acq_rel);
        activeSession_.store(0, std::memory_order_release);
        failedSession_.store(0, std::memory_order_release);
        completedSession_.store(0, std::memory_order_release);
    }

    bool beginCapture(std::uint32_t session) noexcept
    {
        if (session == 0)
            return false;

        std::uint32_t expectedSession = 0;
        if (!activeSession_.compare_exchange_strong(expectedSession, session,
                                                     std::memory_order_acq_rel))
            return false; // A previous completed capture is still draining.

        failedSession_.store(0, std::memory_order_release);
        Event event;
        event.type = EventType::begin;
        event.session = session;
        event.generation = generation_.load(std::memory_order_acquire);
        if (fifo_.push(event))
            return true;
        failedSession_.store(session, std::memory_order_release);
        std::uint32_t expected = session;
        activeSession_.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
        return false;
    }

    bool pushSample(std::uint32_t session, float sample) noexcept
    {
        if (session == 0 || session != activeSession_.load(std::memory_order_acquire))
            return false;
        Event event;
        event.type = EventType::sample;
        event.session = session;
        event.generation = generation_.load(std::memory_order_acquire);
        event.sample = std::isfinite(sample) ? sample : 0.0f;
        if (fifo_.push(event))
            return true;
        failedSession_.store(session, std::memory_order_release);
        activeSession_.store(0, std::memory_order_release);
        return false;
    }

    bool finishCapture(std::uint32_t session, bool complete) noexcept
    {
        if (session == 0 || session != activeSession_.load(std::memory_order_acquire))
            return false;
        Event event;
        event.type = EventType::finish;
        event.session = session;
        event.generation = generation_.load(std::memory_order_acquire);
        event.complete = complete;
        if (fifo_.push(event))
        {
            if (!complete)
            {
                std::uint32_t expected = session;
                activeSession_.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
            }
            return true;
        }
        failedSession_.store(session, std::memory_order_release);
        std::uint32_t expected = session;
        activeSession_.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
        return false;
    }

    std::uint32_t completedSession() const noexcept
    {
        return completedSession_.load(std::memory_order_acquire);
    }
    std::uint32_t failedSession() const noexcept
    {
        return failedSession_.load(std::memory_order_acquire);
    }
    float suggestedHighPassHz() const noexcept
    {
        return suggestedHighPassHz_.load(std::memory_order_relaxed);
    }
    float suggestedLowPassHz() const noexcept
    {
        return suggestedLowPassHz_.load(std::memory_order_relaxed);
    }
    float measuredHarshnessRatio() const noexcept
    {
        return measuredHarshnessRatio_.load(std::memory_order_relaxed);
    }

private:
    enum class EventType : std::uint8_t { begin, sample, finish };

    struct Event
    {
        EventType type = EventType::sample;
        std::uint32_t session = 0;
        std::uint32_t generation = 0;
        float sample = 0.0f;
        bool complete = false;
    };

    void clearAnalysis() noexcept
    {
        inputWindow_.fill(0.0f);
        real_.fill(0.0f);
        imaginary_.fill(0.0f);
        powerSum_.fill(0.0);
        windowWrite_ = 0;
        samplesSeen_ = 0;
        validFrames_ = 0;
        clippedFrames_ = 0;
        clippedWindow_.fill(false);
        clippedCount_ = 0;
        measuredHarshnessRatio_.store(0.0f, std::memory_order_relaxed);
    }

    void analyseWindow() noexcept
    {
        if (clippedCount_ > 0)
            return;

        double energy = 0.0;
        for (int i = 0; i < fftSize; ++i)
        {
            const int index = (windowWrite_ + i) % fftSize;
            const float sample = inputWindow_[static_cast<std::size_t>(index)];
            real_[static_cast<std::size_t>(i)] = sample * window_[static_cast<std::size_t>(i)];
            imaginary_[static_cast<std::size_t>(i)] = 0.0f;
            energy += static_cast<double>(sample) * sample;
        }

        // In-place radix-2 Cooley-Tukey FFT. This runs only on the worker.
        int j = 0;
        for (int i = 1; i < fftSize; ++i)
        {
            int bit = fftSize >> 1;
            for (; (j & bit) != 0; bit >>= 1)
                j ^= bit;
            j ^= bit;
            if (i < j)
            {
                std::swap(real_[static_cast<std::size_t>(i)], real_[static_cast<std::size_t>(j)]);
                std::swap(imaginary_[static_cast<std::size_t>(i)], imaginary_[static_cast<std::size_t>(j)]);
            }
        }

        for (int length = 2; length <= fftSize; length <<= 1)
        {
            const float angle = -2.0f * juce::MathConstants<float>::pi / static_cast<float>(length);
            const float stepReal = std::cos(angle);
            const float stepImaginary = std::sin(angle);
            for (int base = 0; base < fftSize; base += length)
            {
                float twiddleReal = 1.0f;
                float twiddleImaginary = 0.0f;
                const int half = length / 2;
                for (int k = 0; k < half; ++k)
                {
                    const int even = base + k;
                    const int odd = even + half;
                    const float oddReal = real_[static_cast<std::size_t>(odd)] * twiddleReal
                        - imaginary_[static_cast<std::size_t>(odd)] * twiddleImaginary;
                    const float oddImaginary = real_[static_cast<std::size_t>(odd)] * twiddleImaginary
                        + imaginary_[static_cast<std::size_t>(odd)] * twiddleReal;
                    const float evenReal = real_[static_cast<std::size_t>(even)];
                    const float evenImaginary = imaginary_[static_cast<std::size_t>(even)];
                    real_[static_cast<std::size_t>(even)] = evenReal + oddReal;
                    imaginary_[static_cast<std::size_t>(even)] = evenImaginary + oddImaginary;
                    real_[static_cast<std::size_t>(odd)] = evenReal - oddReal;
                    imaginary_[static_cast<std::size_t>(odd)] = evenImaginary - oddImaginary;
                    const float nextReal = twiddleReal * stepReal - twiddleImaginary * stepImaginary;
                    twiddleImaginary = twiddleReal * stepImaginary + twiddleImaginary * stepReal;
                    twiddleReal = nextReal;
                }
            }
        }

        const double sampleRate = sampleRate_.load(std::memory_order_relaxed);
        const double binWidth = sampleRate / static_cast<double>(fftSize);
        for (int bin = 1; bin <= fftSize / 2; ++bin)
        {
            const double frequency = static_cast<double>(bin) * binWidth;
            if (frequency < 20.0 || frequency > 20000.0)
                continue;
            const auto index = static_cast<std::size_t>(bin);
            const double re = real_[index];
            const double im = imaginary_[index];
            powerSum_[index] += re * re + im * im;
        }
        if (energy / static_cast<double>(fftSize) > 1.0e-8)
            ++validFrames_;
    }

    void publishSuggestions(std::uint32_t session) noexcept
    {
        if (validFrames_ < 4)
        {
            failedSession_.store(session, std::memory_order_release);
            return;
        }

        const double sampleRate = sampleRate_.load(std::memory_order_relaxed);
        const double binWidth = sampleRate / static_cast<double>(fftSize);
        double total = 0.0;
        double low = 0.0;
        double high = 0.0;
        double harsh = 0.0;
        double lowLogPower = 0.0;
        double highLogPower = 0.0;
        int lowBinCount = 0;
        int highBinCount = 0;
        for (int bin = 1; bin <= fftSize / 2; ++bin)
        {
            const double frequency = static_cast<double>(bin) * binWidth;
            if (frequency < 20.0 || frequency > 20000.0)
                continue;
            const double power = powerSum_[static_cast<std::size_t>(bin)];
            total += power;
            if (frequency < 80.0)
            {
                low += power;
                lowLogPower += std::log(power + 1.0e-20);
                ++lowBinCount;
            }
            if (frequency > 16000.0)
            {
                high += power;
                highLogPower += std::log(power + 1.0e-20);
                ++highBinCount;
            }
            if (frequency >= 2000.0 && frequency <= 5000.0)
                harsh += power;
        }
        if (!(total > 1.0e-12) || !std::isfinite(total))
        {
            failedSession_.store(session, std::memory_order_release);
            return;
        }

        // These are conservative advisory starting points derived from measured
        // spectral energy, not automatic rules for removing musical content.
        const double lowRatio = low / total;
        const double highRatio = high / total;
        const double lowFlatness = lowBinCount > 0
            ? std::exp(lowLogPower / static_cast<double>(lowBinCount))
                / std::max(low / static_cast<double>(lowBinCount), 1.0e-20)
            : 0.0;
        const double highFlatness = highBinCount > 0
            ? std::exp(highLogPower / static_cast<double>(highBinCount))
                / std::max(high / static_cast<double>(highBinCount), 1.0e-20)
            : 0.0;
        // Spectral flatness prevents a strong musical fundamental or narrow
        // high note from being mistaken for broadband rumble or hiss.
        const double lowFlatnessGate = std::clamp((lowFlatness - 0.25) / 0.75, 0.0, 1.0);
        const double highFlatnessGate = std::clamp((highFlatness - 0.25) / 0.75, 0.0, 1.0);
        const double lowEvidence = lowRatio * lowFlatnessGate;
        const double highEvidence = highRatio * highFlatnessGate;
        // Harshness energy is measured in the documented 2-5 kHz region, but
        // this LISTEN control publishes HP/LP suggestions only.
        const double harshnessRatio = harsh / total;
        measuredHarshnessRatio_.store(static_cast<float>(harshnessRatio),
                                       std::memory_order_relaxed);
        const float hp = static_cast<float>(std::clamp(
            35.0 + std::max(0.0, lowEvidence - 0.01) * 900.0, 35.0, 140.0));
        const float nyquistSafe = static_cast<float>(std::max(20.0, std::min(20000.0, sampleRate * 0.45)));
        const float lpMinimum = std::min(12000.0f, nyquistSafe);
        const float lp = std::clamp(static_cast<float>(
            19500.0 - std::max(0.0, highEvidence - 0.005) * 50000.0), lpMinimum, nyquistSafe);
        suggestedHighPassHz_.store(hp, std::memory_order_relaxed);
        suggestedLowPassHz_.store(lp, std::memory_order_relaxed);
        completedSession_.store(session, std::memory_order_release);
    }

    void run() override
    {
        Event event;
        while (!threadShouldExit())
        {
            if (!fifo_.pop(event))
            {
                wait(1);
                continue;
            }
            if (event.generation != generation_.load(std::memory_order_acquire))
                continue;

            if (event.type == EventType::begin)
            {
                clearAnalysis();
                workerSession_ = event.session;
                continue;
            }
            if (event.session != workerSession_)
                continue;
            if (event.type == EventType::sample)
            {
                const auto writeIndex = static_cast<std::size_t>(windowWrite_);
                if (clippedWindow_[writeIndex] && clippedCount_ > 0)
                    --clippedCount_;
                const bool clipped = std::abs(event.sample) >= 0.999f;
                clippedWindow_[writeIndex] = clipped;
                if (clipped)
                    ++clippedCount_;
                inputWindow_[writeIndex] = event.sample;
                windowWrite_ = (windowWrite_ + 1) % fftSize;
                ++samplesSeen_;
                if (samplesSeen_ >= fftSize
                    && (samplesSeen_ - fftSize) % hopSize == 0)
                    analyseWindow();
                continue;
            }

            if (event.complete && failedSession_.load(std::memory_order_acquire) != event.session)
                publishSuggestions(event.session);
            else
                clearAnalysis();

            // Keep completed sessions reserved until all finish-event work is
            // done. Compare-exchange prevents an old event clearing a newer
            // session after reset/cancellation.
            std::uint32_t expectedSession = event.session;
            activeSession_.compare_exchange_strong(expectedSession, 0,
                                                    std::memory_order_acq_rel);
            workerSession_ = 0;
        }
    }

    SpscAudioFifo<Event, 32768> fifo_;
    std::atomic<std::uint32_t> generation_ { 0 };
    std::atomic<std::uint32_t> activeSession_ { 0 };
    std::atomic<std::uint32_t> completedSession_ { 0 };
    std::atomic<std::uint32_t> failedSession_ { 0 };
    std::atomic<float> suggestedHighPassHz_ { 80.0f };
    std::atomic<float> suggestedLowPassHz_ { 16000.0f };
    std::atomic<float> measuredHarshnessRatio_ { 0.0f };
    std::atomic<double> sampleRate_ { 44100.0 };
    std::array<float, fftSize> window_ {};
    std::array<float, fftSize> inputWindow_ {};
    std::array<bool, fftSize> clippedWindow_ {};
    std::array<float, fftSize> real_ {};
    std::array<float, fftSize> imaginary_ {};
    std::array<double, fftSize / 2 + 1> powerSum_ {};
    int windowWrite_ = 0;
    std::uint64_t samplesSeen_ = 0;
    std::uint32_t workerSession_ = 0;
    std::uint32_t validFrames_ = 0;
    std::uint32_t clippedCount_ = 0;
};

} // namespace ajerry::dsp
