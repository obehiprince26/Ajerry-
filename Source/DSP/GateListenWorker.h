#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <cstdint>

#include "GateListenStatistics.h"
#include "SpscAudioFifo.h"

namespace ajerry::dsp
{

// Dedicated GATE worker. The audio thread publishes one compact RMS/peak
// feature per 10 ms frame; percentile sorting and dB decisions stay here.
class GateListenWorker final : private juce::Thread
{
public:
    GateListenWorker() : juce::Thread("AJERRY GATE analysis") {}
    ~GateListenWorker() override { stop(); }

    void start()
    {
        if (!isThreadRunning())
            startThread();
    }

    void stop()
    {
        if (isThreadRunning())
            stopThread(-1); // Wait until the consumer has fully stopped.
        fifo_.resetWhenStopped();
    }

    // Epoch invalidation is safe while the worker is running: queued events
    // from older epochs are ignored rather than resetting the SPSC indices.
    void resetSession() noexcept
    {
        sessionGeneration_.fetch_add(1, std::memory_order_acq_rel);
        activeSession_.store(0, std::memory_order_release);
        failedSession_.store(0, std::memory_order_release);
        completedSession_.store(0, std::memory_order_release);
    }

    bool beginCapture(std::uint32_t session) noexcept
    {
        if (session == 0)
            return false;
        failedSession_.store(0, std::memory_order_release);
        activeSession_.store(session, std::memory_order_release);
        Event event;
        event.type = EventType::begin;
        event.session = session;
        event.generation = sessionGeneration_.load(std::memory_order_acquire);
        if (!fifo_.push(event))
        {
            failedSession_.store(session, std::memory_order_release);
            activeSession_.store(0, std::memory_order_release);
            return false;
        }
        return true;
    }

    bool pushFrame(std::uint32_t session, float rms, float peak) noexcept
    {
        if (session == 0 || session != activeSession_.load(std::memory_order_acquire))
            return false;
        Event event;
        event.type = EventType::frame;
        event.session = session;
        event.generation = sessionGeneration_.load(std::memory_order_acquire);
        event.rms = rms;
        event.peak = peak;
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
        event.generation = sessionGeneration_.load(std::memory_order_acquire);
        event.complete = complete;
        if (fifo_.push(event))
        {
            if (!complete)
                activeSession_.store(0, std::memory_order_release);
            return true;
        }
        failedSession_.store(session, std::memory_order_release);
        activeSession_.store(0, std::memory_order_release);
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
    float noiseFloorDb() const noexcept { return noiseFloorDb_.load(std::memory_order_relaxed); }
    float suggestedThresholdDb() const noexcept { return suggestedThresholdDb_.load(std::memory_order_relaxed); }
    float suggestedRangeDb() const noexcept { return suggestedRangeDb_.load(std::memory_order_relaxed); }

private:
    enum class EventType : std::uint8_t { begin, frame, finish };

    struct Event
    {
        EventType type = EventType::frame;
        std::uint32_t session = 0;
        float rms = 0.0f;
        float peak = 0.0f;
        bool complete = false;
        std::uint32_t generation = 0;
    };

    void run() override
    {
        GateListenStatistics statistics;
        Event event;
        while (!threadShouldExit())
        {
            if (!fifo_.pop(event))
            {
                wait(1);
                continue;
            }

            if (event.generation != sessionGeneration_.load(std::memory_order_acquire))
                continue;

            if (event.type == EventType::begin)
            {
                statistics.begin(event.session);
                continue;
            }

            if (event.type == EventType::frame)
            {
                if (failedSession_.load(std::memory_order_acquire) != event.session)
                    statistics.addRmsFrame(event.session, event.rms, event.peak);
                continue;
            }

            if (!event.complete || failedSession_.load(std::memory_order_acquire) == event.session)
            {
                statistics.cancel(event.session);
                if (activeSession_.load(std::memory_order_acquire) == event.session)
                    activeSession_.store(0, std::memory_order_release);
                continue;
            }

            const auto result = statistics.finish(event.session);
            if (result.valid && failedSession_.load(std::memory_order_acquire) != event.session)
            {
                noiseFloorDb_.store(result.noiseFloorDb, std::memory_order_relaxed);
                suggestedThresholdDb_.store(result.suggestedThresholdDb, std::memory_order_relaxed);
                suggestedRangeDb_.store(result.suggestedRangeDb, std::memory_order_relaxed);
                if (event.generation == sessionGeneration_.load(std::memory_order_acquire))
                    completedSession_.store(event.session, std::memory_order_release);
            }
            else if (event.generation == sessionGeneration_.load(std::memory_order_acquire))
            {
                // A consumed end marker that fails statistics validation must
                // be observable by the processor; otherwise it can wait forever
                // for a completion that the worker will never publish.
                failedSession_.store(event.session, std::memory_order_release);
            }
            if (activeSession_.load(std::memory_order_acquire) == event.session)
                activeSession_.store(0, std::memory_order_release);
        }
    }

    SpscAudioFifo<Event, 8192> fifo_;
    std::atomic<std::uint32_t> sessionGeneration_ { 0 };
    std::atomic<std::uint32_t> activeSession_ { 0 };
    std::atomic<std::uint32_t> completedSession_ { 0 };
    std::atomic<std::uint32_t> failedSession_ { 0 };
    std::atomic<float> noiseFloorDb_ { -120.0f };
    std::atomic<float> suggestedThresholdDb_ { 0.0f };
    std::atomic<float> suggestedRangeDb_ { -30.0f };
};

} // namespace ajerry::dsp
