#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace ajerry::dsp
{
/**
    Allocation-free, transposed direct-form II biquad.

    Coefficients use the normalized convention:
        y[n] = b0*x[n] + b1*x[n-1] + b2*x[n-2]
                         - a1*y[n-1] - a2*y[n-2]

    Call setCoefficients() when preparing or changing a filter, not from
    processBlock(). The caller is responsible for smoothing coefficient
    changes or crossfading filter instances when click-free modulation is
    required.
*/
class Biquad final
{
public:
    struct Coefficients
    {
        double b0 { 1.0 };
        double b1 { 0.0 };
        double b2 { 0.0 };
        double a1 { 0.0 };
        double a2 { 0.0 };
    };

    Biquad() = default;

    void reset() noexcept
    {
        z1 = 0.0;
        z2 = 0.0;
    }

    [[nodiscard]] bool setCoefficients(const Coefficients& c) noexcept
    {
        if (!isFinite(c.b0) || !isFinite(c.b1) || !isFinite(c.b2)
            || !isFinite(c.a1) || !isFinite(c.a2))
            return false;

        // Reject unstable or degenerate denominator coefficients.
        // For a normalized biquad, both poles must lie inside the unit circle.
        const double discriminant = c.a1 * c.a1 - 4.0 * c.a2;
        if (!isFinite(discriminant) || std::abs(c.a2) >= 1.0
            || 1.0 + c.a1 + c.a2 <= 0.0
            || 1.0 - c.a1 + c.a2 <= 0.0)
            return false;

        coefficients = c;
        return true;
    }

    [[nodiscard]] const Coefficients& getCoefficients() const noexcept
    {
        return coefficients;
    }

    [[nodiscard]] float processSample(float input) noexcept
    {
        const double x = static_cast<double>(input);
        const double output = coefficients.b0 * x + z1;
        z1 = coefficients.b1 * x - coefficients.a1 * output + z2;
        z2 = coefficients.b2 * x - coefficients.a2 * output;

        if (!isFinite(output) || !isFinite(z1) || !isFinite(z2))
        {
            reset();
            return 0.0f;
        }

        return static_cast<float>(output);
    }

    void processBlock(float* const* channels,
                      int numChannels,
                      int numSamples) noexcept
    {
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
            return;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            if (channels[channel] == nullptr)
                continue;

            for (int sample = 0; sample < numSamples; ++sample)
                channels[channel][sample] = processSample(channels[channel][sample]);
        }
    }

private:
    [[nodiscard]] static bool isFinite(double value) noexcept
    {
        return std::isfinite(value);
    }

    Coefficients coefficients {};
    double z1 { 0.0 };
    double z2 { 0.0 };
};
} // namespace ajerry::dsp
