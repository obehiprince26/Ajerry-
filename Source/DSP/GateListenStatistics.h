#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace ajerry::dsp
{

// Worker-owned statistics for the GATE room-noise LISTEN capture.
// Audio-thread code must publish one RMS value per complete 10 ms frame;
// percentile sorting and dB conversion belong on the analysis worker.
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
        bool valid = false;
    };

    static constexpr std::uint64_t captureSamples(double sampleRate) noexcept
    {
        return sampleRate > 0.0
            ? static_cast<std::uint64_t>(sampleRate * static_cast<double>(captureSeconds) + 0.5)
            : 0;
    }

    static constexpr std::uint32_t samplesPerFrame(double sampleRate) noexcept
    {
        return sampleRate > 0.0
            ? static_cast<std::uint32_t>(sampleRate / 100.0 + 0.5)
            : 0;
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
        if (session == 0 || session != activeSession_ || frameCount_ >= requiredFrames
            || !std::isfinite(rms) || rms < 0.0f)
            return false;

        frames_[frameCount_++] = rms;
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

        auto sorted = frames_;
        std::sort(sorted.begin(), sorted.end());

        // Nearest-rank 10th percentile: rank = ceil(0.10 * N), converted
        // to a zero-based index. This rejects isolated louder events without
        // allowing a whole-capture mean to hide the quiet baseline.
        constexpr std::size_t percentileRank = (requiredFrames + 9) / 10;
        const float percentileRms = sorted[percentileRank - 1];
        result.noiseFloorDb = 20.0f * std::log10(std::max(percentileRms, 1.0e-6f));
        result.suggestedThresholdDb = std::clamp(result.noiseFloorDb + 6.0f, -60.0f, 0.0f);
        result.valid = std::isfinite(result.noiseFloorDb)
            && std::isfinite(result.suggestedThresholdDb);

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
    std::size_t frameCount_ = 0;
    std::uint32_t activeSession_ = 0;
};

} // namespace ajerry::dsp
