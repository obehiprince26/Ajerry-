#include "../Source/DSP/MpmPitchTracker.h"
#include "../Source/DSP/SpscAudioFifo.h"

#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

namespace
{
constexpr double rate441 = 44100.0;
constexpr double rate48 = 48000.0;

template <double SampleRate>
void testTone(float hz)
{
    std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> samples{};
    for (std::size_t i = 0; i < samples.size(); ++i)
        samples[i] = 0.5f * std::sin(2.0 * 3.14159265358979323846
                                    * hz * static_cast<double>(i) / SampleRate);

    ajerry::dsp::MpmPitchTracker tracker;
    ajerry::dsp::MpmPitchTracker::Result result;
    for (int frame = 0; frame < 3; ++frame)
        result = tracker.process(samples.data(), samples.size(), SampleRate);

    assert(result.valid);
    assert(result.clarity >= ajerry::dsp::MpmPitchTracker::minimumClarity);
    const float centsError = std::abs(1200.0f * std::log2(result.frequencyHz / hz));
    assert(centsError < 35.0f);
}

void testRejectsSilenceDcAndNonFinite()
{
    std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> samples{};
    ajerry::dsp::MpmPitchTracker tracker;

    assert(!tracker.process(samples.data(), samples.size(), rate441).valid);
    samples.fill(0.4f);
    assert(!tracker.process(samples.data(), samples.size(), rate441).valid);
    samples.fill(0.0f);
    samples[10] = std::numeric_limits<float>::quiet_NaN();
    assert(!tracker.process(samples.data(), samples.size(), rate441).valid);
}

void testInvalidFrameResetsMedian()
{
    std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> tone{};
    for (std::size_t i = 0; i < tone.size(); ++i)
        tone[i] = 0.5f * std::sin(2.0 * 3.14159265358979323846
                                  * 220.0 * static_cast<double>(i) / rate441);

    ajerry::dsp::MpmPitchTracker tracker;
    assert(tracker.process(tone.data(), tone.size(), rate441).valid);

    std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> silence{};
    assert(!tracker.process(silence.data(), silence.size(), rate441).valid);

    const auto restarted = tracker.process(tone.data(), tone.size(), rate441);
    assert(restarted.valid);
    assert(std::abs(restarted.frequencyHz - 220.0f) < 5.0f);
}

void testRejectsWrongWindowSize()
{
    std::array<float, 512> samples{};
    ajerry::dsp::MpmPitchTracker tracker;
    assert(!tracker.process(samples.data(), samples.size(), rate441).valid);
}

void testFifoFullEmptyAndOrder()
{
    ajerry::dsp::SpscAudioFifo<float, 8> fifo;
    for (int i = 0; i < 7; ++i)
        assert(fifo.push(static_cast<float>(i)));
    assert(!fifo.push(99.0f));

    for (int i = 0; i < 7; ++i)
    {
        float value = -1.0f;
        assert(fifo.pop(value));
        assert(value == static_cast<float>(i));
    }

    float value = 0.0f;
    assert(!fifo.pop(value));
}

} // namespace

int main()
{
    // 1024 samples at 44.1/48 kHz are an initial configuration.
    // These tests cover common vocal fundamentals, not the full low-register limit.
    testTone<rate441>(45.0f); // Near the 1024-sample low-frequency boundary.
    testTone<rate441>(55.0f);
    testTone<rate441>(65.41f);
    testTone<rate441>(110.0f);
    testTone<rate441>(220.0f);
    testTone<rate441>(440.0f);
    testTone<rate441>(880.0f);
    testTone<rate441>(1000.0f);
    testTone<rate48>(50.0f); // Near the 1024-sample low-frequency boundary.
    testTone<rate48>(55.0f);
    testTone<rate48>(65.41f);
    testTone<rate48>(110.0f);
    testTone<rate48>(220.0f);
    testTone<rate48>(440.0f);
    testTone<rate48>(1000.0f);
    testRejectsSilenceDcAndNonFinite();
    testInvalidFrameResetsMedian();
    testRejectsWrongWindowSize();
    testFifoFullEmptyAndOrder();

    std::cout << "AJERRY DSP foundation tests passed\\n";
    return 0;
}
