#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace ajerry::dsp
{

// Fixed-storage McLeod Pitch Method tracker.
// Call from the analysis worker, never from processBlock().
class MpmPitchTracker final
{
public:
    static constexpr std::size_t windowSize = 1024;
    static constexpr float minimumClarity = 0.80f;

    struct Result
    {
        float frequencyHz = 0.0f;
        float clarity = 0.0f;
        bool valid = false;
    };

    void reset() noexcept
    {
        medianHistory_.fill(0.0f);
        medianCount_ = 0;
        medianWrite_ = 0;
    }

    Result process(const float* samples, std::size_t count, double sampleRate) noexcept
    {
        Result result;
        if (samples == nullptr || count != windowSize ||
            !std::isfinite(sampleRate) || sampleRate <= 0.0)
        {
            resetMedian();
            return result;
        }

        // Remove DC and reject non-finite input without allocating.
        double mean = 0.0;
        for (std::size_t i = 0; i < windowSize; ++i)
        {
            if (!std::isfinite(samples[i]))
            {
                resetMedian();
                return result;
            }
            mean += samples[i];
        }
        mean /= static_cast<double>(windowSize);

        double energy = 0.0;
        for (std::size_t i = 0; i < windowSize; ++i)
        {
            window_[i] = static_cast<float>(samples[i] - mean);
            energy += static_cast<double>(window_[i]) * window_[i];
        }

        if (energy < 1.0e-10)
        {
            resetMedian();
            return result;
        }

        // Normalized Square Difference Function (NSDF).
        // Prefix energy makes each lag denominator O(1), avoiding a second
        // inner-loop accumulation for every lag. The correlation numerator
        // remains the exact fixed-window MPM calculation.
        energyPrefix_[0] = 0.0;
        for (std::size_t i = 0; i < windowSize; ++i)
        {
            const double value = window_[i];
            energyPrefix_[i + 1] = energyPrefix_[i] + value * value;
        }

        for (std::size_t lag = 0; lag < windowSize; ++lag)
        {
            double numerator = 0.0;
            const std::size_t length = windowSize - lag;
            for (std::size_t i = 0; i < length; ++i)
                numerator += 2.0 * static_cast<double>(window_[i]) * window_[i + lag];

            const double denominator = energyPrefix_[length]
                                     + energyPrefix_[windowSize]
                                     - energyPrefix_[lag];
            nsdf_[lag] = denominator > 1.0e-20
                ? static_cast<float>(numerator / denominator) : 0.0f;
        }

        // Find positive NSDF local maxima. Select the strongest peak after
        // the first positive-going zero crossing, as in the MPM peak-picking step.
        std::size_t firstPositive = 1;
        while (firstPositive < windowSize && nsdf_[firstPositive] <= 0.0f)
            ++firstPositive;

        if (firstPositive >= windowSize - 2)
        {
            resetMedian();
            return result;
        }

        // Find the strongest positive local peak, then choose the earliest
        // peak within 90% of it. Choosing only the absolute maximum can prefer
        // a later period multiple and create a one-octave-low result.
        float globalPeak = -1.0f;
        for (std::size_t lag = firstPositive + 1; lag + 1 < windowSize; ++lag)
        {
            if (nsdf_[lag] >= nsdf_[lag - 1] && nsdf_[lag] > nsdf_[lag + 1])
                globalPeak = std::max(globalPeak, nsdf_[lag]);
        }

        const float peakCutoff = globalPeak * 0.90f;
        float bestValue = -1.0f;
        std::size_t bestLag = 0;
        for (std::size_t lag = firstPositive + 1; lag + 1 < windowSize; ++lag)
        {
            if (nsdf_[lag] >= nsdf_[lag - 1] && nsdf_[lag] > nsdf_[lag + 1]
                && nsdf_[lag] >= peakCutoff)
            {
                bestValue = nsdf_[lag];
                bestLag = lag;
                break;
            }
        }

        if (bestLag == 0 || bestValue < minimumClarity)
        {
            resetMedian();
            return result;
        }

        // Three-point parabolic interpolation around the selected NSDF peak.
        const float left = nsdf_[bestLag - 1];
        const float centre = nsdf_[bestLag];
        const float right = nsdf_[bestLag + 1];
        const float curvature = left - 2.0f * centre + right;
        float offset = 0.0f;
        if (std::abs(curvature) > 1.0e-12f)
            offset = 0.5f * (left - right) / curvature;
        offset = std::clamp(offset, -0.5f, 0.5f);

        const float refinedLag = static_cast<float>(bestLag) + offset;
        if (!(refinedLag > 0.0f))
        {
            resetMedian();
            return result;
        }

        const float rawFrequency = static_cast<float>(sampleRate) / refinedLag;
        if (!std::isfinite(rawFrequency))
        {
            resetMedian();
            return result;
        }

        medianHistory_[medianWrite_] = rawFrequency;
        medianWrite_ = (medianWrite_ + 1) % medianHistory_.size();
        medianCount_ = std::min(medianCount_ + 1, medianHistory_.size());

        result.frequencyHz = medianValue();
        result.clarity = std::clamp(centre, 0.0f, 1.0f);
        result.valid = true;
        return result;
    }

private:
    void resetMedian() noexcept
    {
        medianHistory_.fill(0.0f);
        medianCount_ = 0;
        medianWrite_ = 0;
    }

    float medianValue() const noexcept
    {
        if (medianCount_ == 0)
            return 0.0f;
        if (medianCount_ == 1)
            return medianHistory_[0];
        if (medianCount_ == 2)
            return 0.5f * (medianHistory_[0] + medianHistory_[1]);

        auto values = medianHistory_;
        std::sort(values.begin(), values.end());
        return values[1];
    }

    std::array<float, windowSize> window_ {};
    std::array<double, windowSize + 1> energyPrefix_ {};
    std::array<float, windowSize> nsdf_ {};
    std::array<float, 3> medianHistory_ {};
    std::size_t medianCount_ = 0;
    std::size_t medianWrite_ = 0;
};

} // namespace ajerry::dsp
