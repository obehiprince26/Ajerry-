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

} // namespace ajerry::dsp
