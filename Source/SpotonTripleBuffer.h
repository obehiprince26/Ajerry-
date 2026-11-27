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
    std::int64_t sampleTimestamp = 0;
    float detectedHz = 0.0f;
    float voicedConfidence = 0.0f;
    std::int64_t anchorSample = 0;
    float periodSamples = 0.0f;
};

static_assert(std::is_trivially_copyable_v<SpotonPitchSnapshot>,
              "Snapshot must be trivially copyable.");

static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
              "SPOTON state must always be lock-free.");

inline constexpr std::uint32_t kSpotonNewDataFlag = 0x4u;
inline constexpr std::uint32_t kSpotonIndexMask   = 0x3u;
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
    // Must only be called when both the worker producer thread and the audio
    // consumer thread are stopped.
    void reset() noexcept
    {
        for (auto& slot : spotonSlots)
        {
            slot.data = SpotonPitchSnapshot{};
        }

        spotonAudioReadIdx   = 0u;
        spotonWorkerWriteIdx = 2u;
        spotonTripleState.store(1u, std::memory_order_release);
    }

    // ------------------------------------------------------------------------
    // Worker Thread (Producer) — Lock-free, non-blocking publication
    // ------------------------------------------------------------------------
    // Single-producer contract: must only be called from the single SPOTON
    // background worker thread.
    void publish(const SpotonPitchSnapshot& snapshot) noexcept
    {
        // Write exclusively to the worker-owned slot.
        spotonSlots[spotonWorkerWriteIdx].data = snapshot;

        // Publish the completed slot into the middle position with the
        // new-data flag set, and acquire the previous middle slot for the
        // next write cycle.
        // - release: makes the snapshot write above visible to the audio thread.
        // - acquire: observes completion of any prior audio read on the reclaimed slot.
        const std::uint32_t nextState = (spotonWorkerWriteIdx & kSpotonIndexMask) | kSpotonNewDataFlag;
        const std::uint32_t prevState = spotonTripleState.exchange(nextState, std::memory_order_acq_rel);

        spotonWorkerWriteIdx = (prevState & kSpotonIndexMask);
    }

    // ------------------------------------------------------------------------
    // Audio Thread (Consumer) — Lock-free, non-blocking, allocation-free
    // ------------------------------------------------------------------------
    // Single-consumer contract: must only be called from the single real-time
    // audio thread.
    // Claims a published slot strictly through a successful CAS loop. Because
    // compare_exchange_weak can fail spuriously or contend with a concurrent
    // publish(), the loop may retry; it is lock-free and non-blocking, not
    // bounded to a fixed attempt count.
    // Returns true if a new snapshot was acquired and copied into outSnapshot.
    // Returns false immediately if no new data has been published.
    [[nodiscard]] bool consume(SpotonPitchSnapshot& outSnapshot) noexcept
    {
        std::uint32_t expectedState = spotonTripleState.load(std::memory_order_relaxed);
        const std::uint32_t nextState = (spotonAudioReadIdx & kSpotonIndexMask);

        // Claim a published slot only when compare_exchange_weak succeeds with
        // kSpotonNewDataFlag set, atomically placing our outgoing audio slot
        // into the middle position with the flag cleared.
        // - release: signals to the worker that our previous read slot is free.
        // - acquire: synchronizes-with the worker's release exchange so all
        //   writes to the newly acquired slot are visible before we read it.
        while ((expectedState & kSpotonNewDataFlag) != 0u)
        {
            if (spotonTripleState.compare_exchange_weak(expectedState,
                                                        nextState,
                                                        std::memory_order_acq_rel,
                                                        std::memory_order_relaxed))
            {
                spotonAudioReadIdx = (expectedState & kSpotonIndexMask);
                outSnapshot = spotonSlots[spotonAudioReadIdx].data;
                return true;
            }
        }

        return false;
    }

    // WARNING — Slot Ownership & Data-Race Restriction:
    // Returns a direct const reference to the slot currently owned by the audio
    // thread. Although the underlying SpotonAlignedSlot storage remains alive
    // for the lifetime of SpotonTripleBuffer, exclusive audio-thread ownership of
    // that slot ends as soon as a successful consume() transfers ownership to
    // another slot, or when reset() is called. Once ownership is released, the
    // worker thread may reclaim and overwrite that slot concurrently. Do NOT
    // retain, cache, or access the returned reference after a successful
    // consume() or after reset(); copy by value if persistence is needed.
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
    // Bit 2     = Dirty / New-data flag (initially 0 / clear)
    alignas(kSpotonCacheLineSize) std::atomic<std::uint32_t> spotonTripleState{1u};

    // Exclusive thread-local indices isolated on separate cache lines
    alignas(kSpotonCacheLineSize) std::uint32_t spotonWorkerWriteIdx = 2u;
    alignas(kSpotonCacheLineSize) std::uint32_t spotonAudioReadIdx   = 0u;
};