#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace ajerry::dsp
{

// Worker-owned statistics for the GATE room-noise LISTEN capture.
// Audio-thread code publishes one RMS/linked-peak pair per complete 10 ms
// frame; percentile sorting and dB conversion belong on the analysis worker.
class GateListenStatistics final
{
public:
    static constexpr std::size_t framesPerSecond = 100;
    static constexpr std::size_t captureSeconds = 60;
    static constexpr std::size_t requiredFrames = framesPerSecond * captureSeconds;

    struct Result
    {
        std::uint32_t session = 0;
        std::size_t frameCount = 0;
        float noiseFloorDb = -120.0f;
        float suggestedThresholdDb = 0.0f;
        float suggestedRangeDb = -30.0f;
        bool valid = false;
    };

    static constexpr std::uint64_t captureSamples(double sampleRate) noexcept
    {
        if (!(sampleRate > 0.0))
            return 0;

        // Compare in the input double domain before widening. The largest
        // representable double below 2^64 / 60 is safely below the uint64
        // sample-count limit, while the boundary value itself must be rejected.
        // This avoids an extended-precision product rounding just below 2^64
        // on platforms where long double has more precision than double.
        constexpr double uint64Exclusive = 18446744073709551616.0;
        constexpr double maximumSampleRateExclusive =
            uint64Exclusive / static_cast<double>(captureSeconds);
        if (sampleRate >= maximumSampleRateExclusive)
            return 0;

        const long double rounded = static_cast<long double>(sampleRate)
            * static_cast<long double>(captureSeconds) + 0.5L;
        // Compare with the exclusive upper bound. On MSVC, long double
        // has double precision and UINT64_MAX rounds to 2^64; on platforms
        // with extended precision, UINT64_MAX itself is still a valid value.
        // In both cases 2^64 is exactly representable and must be rejected.
        const long double upperExclusive = static_cast<long double>(
            std::numeric_limits<std::uint64_t>::max()) + 1.0L;
        if (rounded >= upperExclusive)
            return 0;
        return static_cast<std::uint64_t>(rounded);
    }

    static constexpr std::uint32_t samplesPerFrame(double sampleRate) noexcept
    {
        if (!(sampleRate > 0.0))
            return 0;

        const long double rounded = static_cast<long double>(sampleRate) / 100.0L + 0.5L;
        // Compare against max + 1, not max: on MSVC long double has
        // double precision, so UINT32_MAX rounds up to 2^32. The exclusive
        // bound remains exactly representable on both MSVC and IEEE doubles.
        const long double upperExclusive = static_cast<long double>(
            std::numeric_limits<std::uint32_t>::max()) + 1.0L;
        if (rounded >= upperExclusive)
            return 0;
        return static_cast<std::uint32_t>(rounded);
    }

    bool begin(std::uint32_t session) noexcept
    {
        if (session == 0)
            return false;
        activeSession_ = session;
        frameCount_ = 0;
        return true;
    }

    bool addRmsFrame(std::uint32_t session, float rms) noexcept
    {
        return addRmsFrame(session, rms, rms);
    }

    bool addRmsFrame(std::uint32_t session, float rms, float peak) noexcept
    {
        if (session == 0 || session != activeSession_ || frameCount_ >= requiredFrames
            || !std::isfinite(rms) || rms < 0.0f
            || !std::isfinite(peak) || peak < rms)
            return false;

        frames_[frameCount_] = rms;
        peaks_[frameCount_] = peak;
        ++frameCount_;
        return true;
    }

    Result finish(std::uint32_t session) noexcept
    {
        Result result;
        result.session = session;
        result.frameCount = frameCount_;

        if (session == 0 || session != activeSession_ || frameCount_ != requiredFrames)
        {
            if (session == activeSession_)
                activeSession_ = 0;
            return result;
        }

        auto sortedRms = frames_;
        auto sortedPeaks = peaks_;
        std::sort(sortedRms.begin(), sortedRms.end());
        std::sort(sortedPeaks.begin(), sortedPeaks.end());

        // Nearest-rank 10th percentile of frame RMS estimates the quiet
        // room-noise baseline; a 90th-percentile frame peak captures typical
        // transient/crest behaviour without allowing one click to dominate.
        constexpr std::size_t noiseRank = (requiredFrames + 9) / 10;
        constexpr std::size_t peakRank = (requiredFrames * 9 + 9) / 10;
        const float percentileRms = sortedRms[noiseRank - 1];
        const float percentilePeak = sortedPeaks[peakRank - 1];
        result.noiseFloorDb = 20.0f * std::log10(std::max(percentileRms, 1.0e-6f));
        const float peakDb = 20.0f * std::log10(std::max(percentilePeak, 1.0e-6f));
        result.suggestedThresholdDb = std::clamp(result.noiseFloorDb + 6.0f, -60.0f, 0.0f);

        // Documented RANGE rule: begin with 12 dB attenuation and add 0.75
        // times the measured 90th-percentile peak-to-noise crest, bounded by
        // the existing parameter range. This remains advisory only.
        const float crestDb = std::max(0.0f, peakDb - result.noiseFloorDb);
        result.suggestedRangeDb = std::clamp(-12.0f - 0.75f * crestDb, -60.0f, -12.0f);
        result.valid = std::isfinite(result.noiseFloorDb)
            && std::isfinite(result.suggestedThresholdDb)
            && std::isfinite(result.suggestedRangeDb);

        activeSession_ = 0;
        return result;
    }

    void cancel(std::uint32_t session) noexcept
    {
        if (session == activeSession_)
        {
            activeSession_ = 0;
            frameCount_ = 0;
        }
    }

    std::size_t frameCount() const noexcept { return frameCount_; }

private:
    std::array<float, requiredFrames> frames_ {};
    std::array<float, requiredFrames> peaks_ {};
    std::size_t frameCount_ = 0;
    std::uint32_t activeSession_ = 0;
};

} // namespace ajerry::dsp
