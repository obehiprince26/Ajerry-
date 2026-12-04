#pragma once

#include <algorithm>
#include <cmath>

namespace ajerry::dsp
{
/**
    Small allocation-free linear parameter ramp.

    Configure/reset it outside the audio callback. setTargetValue() is safe
    for real-time use when called by the audio thread; it performs no
    allocation, locking, or I/O. For cross-thread parameter delivery, publish
    targets atomically and consume them on the audio thread.
*/
class SmoothedParameter final
{
public:
    void reset(double sampleRate, double rampSeconds) noexcept
    {
        const double safeRate = std::isfinite(sampleRate) && sampleRate > 0.0
                              ? sampleRate : 44100.0;
        const double safeSeconds = std::isfinite(rampSeconds)
                                 ? std::max(0.0, rampSeconds) : 0.0;

        rampLength = static_cast<int>(safeRate * safeSeconds);
        rampLength = std::max(0, rampLength);
        remaining = 0;
        step = 0.0;
        current = target;
    }

    void setCurrentAndTargetValue(double value) noexcept
    {
        if (!std::isfinite(value))
            return;

        current = value;
        target = value;
        step = 0.0;
        remaining = 0;
    }

    void setTargetValue(double value) noexcept
    {
        if (!std::isfinite(value))
            return;

        target = value;
        remaining = rampLength;

        if (remaining <= 0)
        {
            current = target;
            step = 0.0;
            remaining = 0;
            return;
        }

        step = (target - current) / static_cast<double>(remaining);
    }

    [[nodiscard]] double getNextValue() noexcept
    {
        if (remaining > 0)
        {
            current += step;
            --remaining;

            if (remaining == 0)
                current = target;
        }

        return current;
    }

    [[nodiscard]] double getCurrentValue() const noexcept
    {
        return current;
    }

    [[nodiscard]] double getTargetValue() const noexcept
    {
        return target;
    }

    [[nodiscard]] bool isSmoothing() const noexcept
    {
        return remaining > 0;
    }

    void skip(int numSamples) noexcept
    {
        if (numSamples <= 0 || remaining <= 0)
            return;

        if (numSamples >= remaining)
        {
            current = target;
            remaining = 0;
            step = 0.0;
            return;
        }

        current += step * static_cast<double>(numSamples);
        remaining -= numSamples;
    }

private:
    double current { 0.0 };
    double target { 0.0 };
    double step { 0.0 };
    int rampLength { 0 };
    int remaining { 0 };
};
} // namespace ajerry::dsp
