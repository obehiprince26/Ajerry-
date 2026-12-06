#pragma once

#include <cstdint>

namespace ajerry::dsp
{

// Small, allocation-free state machine for host transport continuity.
// It is driven only from the audio callback and has no JUCE dependency.
class TransportDiscontinuityTracker final
{
public:
    bool observe(bool playing, bool looping,
                 bool hasSamplePosition, std::int64_t samplePosition,
                 int blockSize) noexcept
    {
        bool discontinuity = false;

        if (stateKnown_)
        {
            if (playing != previousPlaying_ || looping != previousLooping_)
                discontinuity = true;

            if (previousPositionValid_ && !hasSamplePosition)
                discontinuity = true;

            if (playing && previousPlaying_ && hasSamplePosition
                && previousPositionValid_)
            {
                const auto expected = previousSamplePosition_
                    + static_cast<std::int64_t>(previousBlockSize_);
                if (samplePosition > expected + 1 || samplePosition < expected - 1)
                    discontinuity = true;
            }
        }

        stateKnown_ = true;
        previousPlaying_ = playing;
        previousLooping_ = looping;
        previousPositionValid_ = hasSamplePosition;
        if (hasSamplePosition)
            previousSamplePosition_ = samplePosition;
        previousBlockSize_ = blockSize > 0 ? blockSize : 0;
        return discontinuity;
    }

    // Called when the host temporarily supplies no position object. If valid
    // sample timing was previously available, invalidate that timeline once.
    bool observeUnavailable() noexcept
    {
        const bool lostTimeline = stateKnown_ && previousPositionValid_;
        previousPositionValid_ = false;
        return lostTimeline;
    }

    void reset() noexcept
    {
        stateKnown_ = false;
        previousPlaying_ = false;
        previousLooping_ = false;
        previousPositionValid_ = false;
        previousSamplePosition_ = 0;
        previousBlockSize_ = 0;
    }

private:
    bool stateKnown_ = false;
    bool previousPlaying_ = false;
    bool previousLooping_ = false;
    bool previousPositionValid_ = false;
    std::int64_t previousSamplePosition_ = 0;
    int previousBlockSize_ = 0;
};

} // namespace ajerry::dsp
