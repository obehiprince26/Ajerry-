#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace ajerry::dsp
{

// Fixed-storage robust period estimator for the SPOT waveform scheduler.
// A discontinuous candidate must persist for six observations before it
// replaces the established eight-observation history.
class SpotPeriodPredictor final
{
public:
    static constexpr std::size_t historyCapacity = 8;
    static constexpr int leapConfirmationObservations = 6;
    static constexpr float outlierFraction = 0.12f;

    void reset() noexcept
    {
        history_.fill(0.0f);
        historyCount_ = 0;
        historyWrite_ = 0;
        candidatePeriod_ = 0.0f;
        candidateCount_ = 0;
    }

    bool observe(float period) noexcept
    {
        if (!std::isfinite(period) || period <= 0.0f)
            return false;

        if (historyCount_ == 0)
        {
            push(period);
            candidateCount_ = 0;
            return true;
        }

        const float established = median();
        if (relativeDistance(period, established) <= outlierFraction)
        {
            push(period);
            candidateCount_ = 0;
            candidatePeriod_ = 0.0f;
            return true;
        }

        // A real rapid pitch change is distinguished from a transient outlier
        // by six mutually consistent observations. The first five do not
        // contaminate the established period history.
        if (candidateCount_ == 0
            || relativeDistance(period, candidatePeriod_) > outlierFraction)
        {
            candidatePeriod_ = period;
            candidateCount_ = 1;
            return false;
        }

        candidatePeriod_ += (period - candidatePeriod_)
                          / static_cast<float>(candidateCount_ + 1);
        ++candidateCount_;
        if (candidateCount_ < leapConfirmationObservations)
            return false;

        history_.fill(0.0f);
        historyCount_ = 0;
        historyWrite_ = 0;
        push(period);
        candidatePeriod_ = 0.0f;
        candidateCount_ = 0;
        return true;
    }

    float value(float fallback) const noexcept
    {
        return historyCount_ == 0 ? fallback : median();
    }

    std::size_t size() const noexcept { return historyCount_; }

    // The scheduler may use a period estimate only after enough accepted
    // observations have populated the robust history. Always require at least
    // one observation, even if a caller passes zero or a negative threshold.
    std::size_t observationCount() const noexcept { return historyCount_; }

    bool hasPrediction(int minObservations = 3) const noexcept
    {
        const auto required = static_cast<std::size_t>(std::max(1, minObservations));
        return historyCount_ >= required;
    }

private:
    static float relativeDistance(float a, float b) noexcept
    {
        return std::abs(a - b) / std::max(std::abs(b), 1.0e-6f);
    }

    void push(float period) noexcept
    {
        history_[historyWrite_] = period;
        historyWrite_ = (historyWrite_ + 1) % historyCapacity;
        historyCount_ = std::min(historyCount_ + 1, historyCapacity);
    }

    float median() const noexcept
    {
        auto sorted = history_;
        std::sort(sorted.begin(), sorted.begin()
            + static_cast<std::ptrdiff_t>(historyCount_));
        const std::size_t middle = historyCount_ / 2;
        if ((historyCount_ & 1u) != 0u)
            return sorted[middle];
        return 0.5f * (sorted[middle - 1] + sorted[middle]);
    }

    std::array<float, historyCapacity> history_ {};
    std::size_t historyCount_ = 0;
    std::size_t historyWrite_ = 0;
    float candidatePeriod_ = 0.0f;
    int candidateCount_ = 0;
};

} // namespace ajerry::dsp
