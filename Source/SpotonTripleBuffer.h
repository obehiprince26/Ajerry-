#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

// ============================================================================
// AJERRY CHANNEL STRIP — Compact SPOTON Lock-Free Triple-Buffer
// ============================================================================

struct SpotonPitchSnapshot
{
    int64_t sampleTimestamp = 0;
    float detectedHz = 0.0f;
    float voicedConfidence = 0.0f;
    int64_t anchorSample = 0;
    float periodSamples = 0.0f;
};

static_assert(std::is_trivially_copyable_v<SpotonPitchSnapshot>,
              "Snapshot must be trivially copyable.");

static_assert(std::atomic<uint32_t>::is_always_lock_free,
              "SPOTON state must always be lock-free.");

inline constexpr uint32_t kSpotonNewDataFlag = 0x4u;
inline constexpr uint32_t kSpotonIndexMask   = 0x3u;
inline constexpr std::size_t kSpotonCacheLineSize = 64u;

// Isolates each snapshot on its own 64-byte cache line without altering
// the approved SpotonPitchSnapshot layout.
struct alignas(kSpotonCacheLineSize) SpotonAlignedSlot
{
    SpotonPitchSnapshot data{};
};

static_assert(sizeof(SpotonAlignedSlot) == kSpotonCacheLineSize,
              "Each SPOTON slot must occupy an isolated 64-byte cache line.");

class SpotonTripleBuffer
{
public:
    SpotonTripleBuffer() noexcept = default;

    SpotonTripleBuffer(const SpotonTripleBuffer&) = delete;
    SpotonTripleBuffer& operator=(const SpotonTripleBuffer&) = delete;
    SpotonTripleBuffer(SpotonTripleBuffer&&) = delete;
    SpotonTripleBuffer& operator=(SpotonTripleBuffer&&) = delete;

    // Resets ownership back to initial state when DSP is idle/stopped.
    // Must only be called when neither worker nor audio thread is actively running.
    void reset() noexcept
    {
        for (auto& slot : spotonSlots)
        {
            slot.data = SpotonPitchSnapshot{};
        }

        spotonAudioReadIdx   = 0u;
        spotonWorkerWriteIdx = 2u;
        spotonTripleState.store(1u, std::memory_order_relaxed);
    }

    // ------------------------------------------------------------------------
    // Worker Thread (Producer) — Non-blocking publication
    // ------------------------------------------------------------------------
    void publish(const SpotonPitchSnapshot& snapshot) noexcept
    {
        // Write exclusively to the worker-owned slot.
        spotonSlots[spotonWorkerWriteIdx].data = snapshot;

        // Publish the completed slot into the middle position with the
        // new-data flag set, and acquire the previous middle slot for the
        // next write cycle.
        const uint32_t nextState = (spotonWorkerWriteIdx & kSpotonIndexMask) | kSpotonNewDataFlag;
        const uint32_t prevState = spotonTripleState.exchange(nextState, std::memory_order_acq_rel);

        spotonWorkerWriteIdx = (prevState & kSpotonIndexMask);
    }

    // ------------------------------------------------------------------------
    // Audio Thread (Consumer) — Wait-free, lock-free, allocation-free
    // ------------------------------------------------------------------------
    // Returns true if a new snapshot was acquired and copied into `outSnapshot`.
    // Returns false immediately if no new data has been published.
    [[nodiscard]] bool consume(SpotonPitchSnapshot& outSnapshot) noexcept
    {
        const uint32_t currentState = spotonTripleState.load(std::memory_order_relaxed);
        if ((currentState & kSpotonNewDataFlag) == 0u)
        {
            return false;
        }

        // Hand our current audio read slot back to the middle position (with
        // the new-data flag cleared) and claim the freshly published slot.
        const uint32_t nextState = (spotonAudioReadIdx & kSpotonIndexMask);
        const uint32_t prevState = spotonTripleState.exchange(nextState, std::memory_order_acq_rel);

        spotonAudioReadIdx = (prevState & kSpotonIndexMask);
        outSnapshot = spotonSlots[spotonAudioReadIdx].data;
        return true;
    }

    // Read-only access to the slot currently owned by the audio thread.
    [[nodiscard]] const SpotonPitchSnapshot& currentAudioSnapshot() const noexcept
    {
        return spotonSlots[spotonAudioReadIdx].data;
    }

private:
    // Three cache-line-isolated slots:
    // Slot 0 = initial Audio slot
    // Slot 1 = initial Middle slot
    // Slot 2 = initial Worker slot
    alignas(kSpotonCacheLineSize) std::array<SpotonAlignedSlot, 3> spotonSlots{};

    // Shared atomic state:
    // Bits [0..1] = Middle slot index (initially 1)
    // Bit  [2]    = Dirty / New-data flag (initially 0 / clear)
    alignas(kSpotonCacheLineSize) std::atomic<uint32_t> spotonTripleState{1u};

    // Exclusive thread-local indices isolated on separate cache lines
    alignas(kSpotonCacheLineSize) uint32_t spotonWorkerWriteIdx = 2u;
    alignas(kSpotonCacheLineSize) uint32_t spotonAudioReadIdx   = 0u;
};
