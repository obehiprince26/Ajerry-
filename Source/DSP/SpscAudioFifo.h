#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>

namespace ajerry::dsp
{

// Single-producer/single-consumer bounded FIFO. The audio thread is the
// producer; one analysis worker is the consumer. Overflow drops newest data.
template <typename Sample, std::size_t Capacity>
class SpscAudioFifo final
{
    static_assert(Capacity >= 2, "FIFO capacity must be at least two");
    static_assert((Capacity & (Capacity - 1)) == 0, "FIFO capacity must be a power of two");
    static_assert(std::is_trivially_copyable_v<Sample>, "FIFO samples must be trivially copyable");

public:
    bool push(const Sample& value) noexcept
    {
        const auto write = writeIndex_.load(std::memory_order_relaxed);
        const auto next = (write + 1) & mask;
        if (next == readIndex_.load(std::memory_order_acquire))
            return false;

        storage_[write] = value;
        writeIndex_.store(next, std::memory_order_release);
        return true;
    }

    bool pop(Sample& value) noexcept
    {
        const auto read = readIndex_.load(std::memory_order_relaxed);
        if (read == writeIndex_.load(std::memory_order_acquire))
            return false;

        value = storage_[read];
        readIndex_.store((read + 1) & mask, std::memory_order_release);
        return true;
    }

    void resetWhenStopped() noexcept
    {
        // Only call while producer and consumer are stopped.
        readIndex_.store(0, std::memory_order_relaxed);
        writeIndex_.store(0, std::memory_order_relaxed);
    }

    static constexpr std::size_t capacity() noexcept { return Capacity - 1; }

private:
    static constexpr std::size_t mask = Capacity - 1;
    alignas(64) std::array<Sample, Capacity> storage_ {};
    alignas(64) std::atomic<std::size_t> writeIndex_ { 0 };
    alignas(64) std::atomic<std::size_t> readIndex_ { 0 };
};

} // namespace ajerry::dsp
