#pragma once

#include <algorithm>
#include <cmath>

namespace ajerry::dsp
{

// Select a stable polarity for mono analysis of a stereo pair. This affects
// analysis only; the original left/right channels remain untouched in audio.
inline int updateStereoAnalysisPolarity(double crossEnergy,
                                        double leftEnergy,
                                        double rightEnergy,
                                        int previousPolarity) noexcept
{
    const int previous = previousPolarity < 0 ? -1 : 1;
    if (!std::isfinite(crossEnergy) || !std::isfinite(leftEnergy)
        || !std::isfinite(rightEnergy) || leftEnergy < 1.0e-12
        || rightEnergy < 1.0e-12)
        return previous;

    const double correlation = crossEnergy / std::sqrt(leftEnergy * rightEnergy);
    constexpr double polarityThreshold = 0.15;
    if (correlation <= -polarityThreshold)
        return -1;
    if (correlation >= polarityThreshold)
        return 1;
    return previous;
}

} // namespace ajerry::dsp
