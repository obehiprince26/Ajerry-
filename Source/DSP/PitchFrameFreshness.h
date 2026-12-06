#pragma once

#include <cstdint>

namespace ajerry::dsp
{

// A worker result is usable only while it remains close to the live audio
// timeline. Unsigned subtraction is guarded against a future/stale epoch.
constexpr bool isPitchFrameFresh(std::uint64_t currentSamplePosition,
                                 std::uint64_t resultSamplePosition,
                                 std::uint64_t maximumAgeSamples) noexcept
{
    return currentSamplePosition >= resultSamplePosition
        && currentSamplePosition - resultSamplePosition <= maximumAgeSamples;
}

// Require a worker result to belong to the same stream epoch on both sides
// of the audio-thread snapshot read.
constexpr bool isAnalysisGenerationCurrent(std::uint32_t generationBefore,
                                          std::uint32_t publishedGeneration,
                                          std::uint32_t generationAfter) noexcept
{
    return generationBefore == generationAfter
        && publishedGeneration == generationBefore;
}

} // namespace ajerry::dsp
