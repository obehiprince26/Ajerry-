#include "../Source/DSP/MpmPitchTracker.h"
#include "../Source/DSP/SpscAudioFifo.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <limits>

namespace
{
    bool check(bool condition, const char* message)
    {
        if (!condition)
            std::fprintf(stderr, "FAIL: %s\n", message);
        return condition;
    }

    bool testSine(float frequency, double sampleRate)
    {
        std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> samples {};
        constexpr double twoPi = 6.2831853071795864769;
        for (std::size_t i = 0; i < samples.size(); ++i)
            samples[i] = 0.5f * static_cast<float>(
                std::sin(twoPi * static_cast<double>(frequency) * i / sampleRate));

        ajerry::dsp::MpmPitchTracker tracker;
        const auto result = tracker.process(samples.data(), samples.size(), sampleRate);
        const float cents = 1200.0f * std::log2(result.frequencyHz / frequency);
        const bool passed = result.valid && result.clarity >= 0.80f
                         && std::abs(cents) <= 20.0f;
        if (!passed)
            std::fprintf(stderr, "FAIL: %.1f Hz sine -> %.3f Hz, clarity %.3f, valid %d\n",
                         frequency, result.frequencyHz, result.clarity, result.valid ? 1 : 0);
        return passed;
    }
}

int main()
{
    bool ok = true;
    ok &= testSine(110.0f, 44100.0);
    ok &= testSine(220.0f, 44100.0);
    ok &= testSine(440.0f, 44100.0);
    ok &= testSine(220.0f, 48000.0);

    ajerry::dsp::MpmPitchTracker tracker;
    std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> silence {};
    const auto silent = tracker.process(silence.data(), silence.size(), 44100.0);
    ok &= check(!silent.valid, "silence must not produce a pitch");

    silence.fill(0.1f);
    silence[12] = std::numeric_limits<float>::quiet_NaN();
    const auto invalid = tracker.process(silence.data(), silence.size(), 44100.0);
    ok &= check(!invalid.valid, "non-finite input must be rejected");

    ajerry::dsp::SpscAudioFifo<float, 8> fifo;
    for (int i = 0; i < 7; ++i)
        ok &= check(fifo.push(static_cast<float>(i)), "FIFO accepts up to capacity");
    ok &= check(!fifo.push(99.0f), "FIFO rejects newest sample when full");
    for (int i = 0; i < 7; ++i)
    {
        float value = -1.0f;
        ok &= check(fifo.pop(value) && value == static_cast<float>(i),
                    "FIFO preserves sample order");
    }
    float unused = 0.0f;
    ok &= check(!fifo.pop(unused), "empty FIFO reports no sample");

    if (ok)
        std::puts("AJERRY DSP tests passed");
    return ok ? 0 : 1;
}
