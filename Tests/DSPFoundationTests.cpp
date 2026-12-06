#include "../Source/DSP/MpmPitchTracker.h"
#include "../Source/DSP/SpscAudioFifo.h"
#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

namespace {
constexpr double rate = 44100.0;

void testTone(float hz) {
    std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> x{};
    for (std::size_t i=0; i<x.size(); ++i)
        x[i]=0.5f*std::sin(2.0*3.14159265358979323846*hz*static_cast<double>(i)/rate);
    ajerry::dsp::MpmPitchTracker tracker;
    ajerry::dsp::MpmPitchTracker::Result r;
    // Exercise the specified three-frame median path, not only first-frame startup.
    for (int frame=0; frame<3; ++frame)
        r=tracker.process(x.data(),x.size(),rate);
    assert(r.valid && r.clarity>=ajerry::dsp::MpmPitchTracker::minimumClarity);
    assert(std::abs(1200.0f*std::log2(r.frequencyHz/hz))<35.0f);
}
void testRejectsSilenceAndDc() {
    std::array<float,ajerry::dsp::MpmPitchTracker::windowSize> x{};
    ajerry::dsp::MpmPitchTracker t;
    assert(!t.process(x.data(),x.size(),rate).valid);
    x.fill(0.4f);
    assert(!t.process(x.data(),x.size(),rate).valid);
}
void testRejectsNan() {
    std::array<float,ajerry::dsp::MpmPitchTracker::windowSize> x{};
    x[10]=std::numeric_limits<float>::quiet_NaN();
    ajerry::dsp::MpmPitchTracker t;
    assert(!t.process(x.data(),x.size(),rate).valid);
}
void testFifo() {
    ajerry::dsp::SpscAudioFifo<float,8> q;
    for(int i=0;i<7;++i) assert(q.push(static_cast<float>(i)));
    assert(!q.push(9.0f));
    for(int i=0;i<7;++i) { float v=-1; assert(q.pop(v)); assert(v==static_cast<float>(i)); }
    float v=0; assert(!q.pop(v));
}
}
int main() {
    // 55 Hz probes the low-register edge of a 1024-sample window at 44.1 kHz.
    testTone(55); testTone(110); testTone(220); testTone(440); testTone(880);
    testRejectsSilenceAndDc(); testRejectsNan(); testFifo();
    std::cout << "AJERRY DSP foundation tests passed\\n";
}
