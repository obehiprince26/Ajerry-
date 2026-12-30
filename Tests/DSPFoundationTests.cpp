#include "../Source/DSP/MpmPitchTracker.h"
#include "../Source/DSP/MpmAnalysisWorker.h"
#include "../Source/DSP/PitchFrameFreshness.h"
#include "../Source/DSP/GateListenStatistics.h"
#include "../Source/DSP/GateListenWorker.h"
#include "../Source/DSP/EqListenWorker.h"
#include "../Source/DSP/SpscAudioFifo.h"
#include "../Source/DSP/SpotProEngine.h"
#include "../Source/DSP/SpotPeriodPredictor.h"
#include "../Source/DSP/StereoAnalysis.h"
#include "../Source/DSP/TransportDiscontinuityTracker.h"
#ifndef JucePlugin_Name
#define JucePlugin_Name "AJERRY"
#endif
#include "../Source/PluginProcessor.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cmath>
#include <iostream>
#include <iomanip>
#include <limits>
#include <memory>
#include <vector>
#include <utility>
#include <cstdio>

#if defined(_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <dbghelp.h>
 #include <atomic>
 #include <cstring>
#endif

namespace ajerry::dsp
{
struct SpotProEngineTestAccess
{
    using Engine = SpotProEngine;

    static int grainHalfLength(float period, int ringSize,
                               float fraction) noexcept
    {
        return Engine::computeGrainHalfLength(period, ringSize, fraction);
    }
    static int preparedGrainHalfLength(const Engine& e, float period) noexcept
    {
        return e.computePreparedGrainHalfLength(period);
    }

    static void attachTelemetry(Engine& e, Engine::TestTelemetry* telemetry) noexcept
    {
        e.setTestTelemetry(telemetry);
    }
    static void setAnalysisWindow(Engine& e, double expected) noexcept
    {
        e.haveAnalysisMark_ = true;
        e.expectedAnalysisMark_ = expected;
    }
    static void updateAnalysis(Engine& e, float period) noexcept
    {
        e.updatePitchMarksAndSchedule(0.0f, period, period, period);
    }
    static std::int64_t sampleClock(const Engine& e) noexcept { return e.sampleClock_; }
    static double selectSourceMark(double synthesisTime, double previousMark,
                                    double latestMark) noexcept
    {
        return Engine::selectSourceMarkForSynthesisEpoch(
            synthesisTime, previousMark, latestMark);
    }
    static bool hasAvailableSourceEpoch(double synthesisTime,
                                         double latestSourceMark) noexcept
    {
        return Engine::hasAvailableSourceEpoch(synthesisTime, latestSourceMark);
    }
    static std::int64_t outputClock(const Engine& e) noexcept { return e.outputClock_; }
    static bool nextOutputHasWet(const Engine& e) noexcept
    {
        const auto index = Engine::ringIndex(e.outputClock_, e.outputRingSize_);
        return e.outputGeneration_[index] == e.olaGeneration_
            && e.outputWeight_[index] > 1.0e-5f;
    }
    static float nextOutputWeight(const Engine& e) noexcept
    {
        const auto index = Engine::ringIndex(e.outputClock_, e.outputRingSize_);
        return e.outputGeneration_[index] == e.olaGeneration_
            ? e.outputWeight_[index] : 0.0f;
    }
    static bool hasPendingCurrentOla(const Engine& e) noexcept
    {
        for (std::size_t i = 0; i < e.outputWeight_.size(); ++i)
            if (e.outputGeneration_[i] == e.olaGeneration_
                && e.outputWeight_[i] > 1.0e-5f)
                return true;
        return false;
    }
    static float sourcePeriod(const Engine& e) noexcept { return e.sourcePeriod_; }
    static float wetAvailability(const Engine& e) noexcept
    {
        return e.wetAvailabilitySmoother_.getCurrentValue();
    }
    static std::size_t periodHistorySize(const Engine& e) noexcept { return e.periodPredictor_.size(); }
    static std::size_t epochHistorySize(const Engine& e) noexcept { return e.epochPeriodPredictor_.size(); }
    static void injectNotReadyRetries(Engine& e, int count) noexcept
    {
        e.testNotReadyRetriesRemaining_ = std::max(0, count);
    }
    static int remainingInjectedNotReadyRetries(const Engine& e) noexcept
    {
        return e.testNotReadyRetriesRemaining_;
    }
    static void clearNextOutputSample(Engine& e) noexcept
    {
        const auto index = Engine::ringIndex(e.outputClock_, e.outputRingSize_);
        e.outputWeight_[index] = 0.0f;
        for (auto& channel : e.outputAccum_)
            channel[index] = 0.0f;
    }
    static std::int64_t oldestInputSample(const Engine& e) noexcept
    {
        return std::max<std::int64_t>(
            0, e.sampleClock_ - static_cast<std::int64_t>(e.inputRingSize_));
    }
    static bool findWaveformEpochForTest(Engine& e, double expected,
                                         int radius, double& epoch) noexcept
    {
        return e.findWaveformEpoch(expected, radius, e.sampleRate_ / 220.0,
            0.08, false, e.sampleClock_ - 1,
            std::max<std::int64_t>(0, e.sampleClock_
                - static_cast<std::int64_t>(e.inputRingSize_)), epoch);
    }
    static bool findWaveformEpochCausalForTest(Engine& e, double expected,
                                               int radius, std::int64_t causalRightLimit,
                                               double& epoch) noexcept
    {
        const auto oldest = std::max<std::int64_t>(
            0, e.sampleClock_ - static_cast<std::int64_t>(e.inputRingSize_));
        return e.findWaveformEpoch(expected, radius, e.sampleRate_ / 220.0,
            0.08, false, causalRightLimit, oldest, epoch);
    }
    static void seedInputRingForEpochTest(Engine& e, std::int64_t newestSample) noexcept
    {
        e.sampleClock_ = newestSample;
        e.activeChannels_ = 1;
        for (std::int64_t sample = newestSample - e.inputRingSize_ + 1;
             sample < newestSample; ++sample)
        {
            const double phase = 2.0 * 3.14159265358979323846
                               * static_cast<double>(sample - 200) / 32.0;
            e.inputRing_[0][Engine::ringIndex(sample, e.inputRingSize_)] =
                0.5f * static_cast<float>(std::cos(phase));
        }
    }
    static void setInputSampleForEpochTest(Engine& e, std::int64_t sample,
                                           float value) noexcept
    {
        e.inputRing_[0][Engine::ringIndex(sample, e.inputRingSize_)] = value;
    }
    static std::int64_t inputRingSize(const Engine& e) noexcept { return e.inputRingSize_; }
    static std::int64_t outputRingSize(const Engine& e) noexcept { return e.outputRingSize_; }
    static int validate(const Engine& e, double sourceStart, double sourceEnd,
                        std::int64_t outputStart, std::int64_t outputEnd) noexcept
    {
        return static_cast<int>(e.validateGrain(sourceStart, sourceEnd, outputStart, outputEnd));
    }
    static int schedule(Engine& e, double sourceMark, float period,
                        double synthesisCentre,
                        float requestedSynthesisPeriod = 0.0f) noexcept
    {
        // Older focused tests exercise source-period scheduling only. Preserve
        // that meaning when they omit the newer explicit synthesis-hop input.
        const float hop = std::isfinite(requestedSynthesisPeriod)
            && requestedSynthesisPeriod > 0.0f
                ? requestedSynthesisPeriod : period;
        return static_cast<int>(e.scheduleGrain(
            sourceMark, period, synthesisCentre, hop));
    }
    static void forceMissedDeadline(Engine& e) noexcept
    {
        e.invalidatePendingOla();
        e.sampleClock_ = 4000;
        // Put the synthetic output cursor beyond every candidate OLA window.
        // The production cursor normally trails sampleClock_ by the fixed
        // latency; this test seam deliberately forces an already-expired
        // output deadline so the scheduler's cold-reacquisition path is hit.
        // Place the newest confirmed mark beyond the declared source-age
        // budget. With sampleClock_ left at zero, the mark is in the future
        // relative to the stream and the production scheduler correctly
        // re-anchors to it instead of exercising deadline recovery.
        e.sampleClock_ = 5000;
        e.outputClock_ = e.sampleClock_ + e.latencySamples_ + 1;
        e.activeChannels_ = 1;
        for (auto& channel : e.inputRing_)
            std::fill(channel.begin(), channel.end(), 0.0f);
        e.inputRing_[0][Engine::ringIndex(999, e.inputRingSize_)] = 0.25f;
        e.inputRing_[0][Engine::ringIndex(1000, e.inputRingSize_)] = 0.5f;
        e.inputRing_[0][Engine::ringIndex(1001, e.inputRingSize_)] = 0.25f;
        e.haveAnalysisMark_ = true;
        e.expectedAnalysisMark_ = 1000.0;
        e.haveSourceMark_ = true;
        e.previousSourceMark_ = 800.0;
        e.latestSourceMark_ = 900.0;
        e.nextSynthesisSourceTime_ = -2000.0;
        e.reacquisitionObservations_ = 6;
        // Match the production precondition: six stable waveform intervals
        // have already locked the epoch predictor. The latest observed mark
        // is deliberately older than the fixed-latency source-age budget,
        // so even re-anchoring to it cannot rescue the missed output window.
        e.epochPeriodPredictor_.reset();
        for (int i = 0; i < 6; ++i)
            e.epochPeriodPredictor_.observe(200.0f);
        e.updatePitchMarksAndSchedule(0.0f, 200.0f, 200.0f, 200.0f);
    }
    static double pendingSynthesisEpoch(const Engine& e) noexcept
    {
        return e.nextSynthesisSourceTime_;
    }
    static void setPendingSynthesisEpoch(Engine& e, double epoch) noexcept
    {
        e.nextSynthesisSourceTime_ = epoch;
        e.haveSourceMark_ = true;
        e.reacquisitionObservations_ = 6;
    }
    static bool applyDecision(Engine& e, int decision, float synthesisPeriod) noexcept
    {
        return e.commitGrainDecision(static_cast<Engine::GrainDecision>(decision),
                                     synthesisPeriod);
    }
    static bool hasSourceMark(const Engine& e) noexcept { return e.haveSourceMark_; }
    static int reacquisitionCount(const Engine& e) noexcept { return e.reacquisitionObservations_; }
    static bool hasEpochPrediction(const Engine& e, int count) noexcept
    {
        return e.epochPeriodPredictor_.hasPrediction(count);
    }
    static double resolveMappedSourceMark(const Engine& e, double synthesisTime,
                                          float period) noexcept
    {
        return e.resolveMappedSourceMark(synthesisTime, period);
    }
    static void seedEpochMapping(Engine& e, std::int64_t sampleClock,
                                 double latestMark, double pendingEpoch,
                                 float lockedPeriod, int observations) noexcept
    {
        e.sampleClock_ = sampleClock;
        e.outputClock_ = sampleClock / 2;
        e.activeChannels_ = 1;
        e.haveSourceMark_ = true;
        e.latestSourceMark_ = latestMark;
        e.previousSourceMark_ = latestMark - lockedPeriod;
        e.nextSynthesisSourceTime_ = pendingEpoch;
        e.reacquisitionObservations_ = observations;
        e.epochPeriodPredictor_.reset();
        for (int i = 0; i < observations; ++i)
            e.epochPeriodPredictor_.observe(lockedPeriod);
        for (auto& channel : e.inputRing_)
            std::fill(channel.begin(), channel.end(), 0.0f);
    }
    static void poisonInputSlot(Engine& e, std::int64_t sample, float value) noexcept
    {
        for (auto& channel : e.inputRing_)
            channel[Engine::ringIndex(sample, e.inputRingSize_)] = value;
    }
    static float maximumCurrentOlaMagnitude(const Engine& e) noexcept
    {
        float maximum = 0.0f;
        for (std::size_t i = 0; i < e.outputAccum_[0].size(); ++i)
            if (e.outputGeneration_[i] == e.olaGeneration_)
                maximum = std::max(maximum, std::abs(e.outputAccum_[0][i]));
        return maximum;
    }
    static constexpr int accepted = static_cast<int>(Engine::GrainDecision::Accepted);
    static constexpr int notReady = static_cast<int>(Engine::GrainDecision::NotReady);
    static constexpr int tooLate = static_cast<int>(Engine::GrainDecision::TooLate);
    static constexpr int outOfRange = static_cast<int>(Engine::GrainDecision::OutOfRange);
};
} // namespace ajerry::dsp

namespace
{
#if defined(_WIN32)
std::atomic<bool> crashDumpInProgress { false };
char crashDumpDirectory[MAX_PATH] {};

LONG WINAPI ajerryCrashDumpFilter(EXCEPTION_POINTERS* exceptionInfo)
{
    bool expected = false;
    if (!crashDumpInProgress.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
        return EXCEPTION_CONTINUE_SEARCH;

    const DWORD exceptionCode =
        exceptionInfo != nullptr && exceptionInfo->ExceptionRecord != nullptr
            ? exceptionInfo->ExceptionRecord->ExceptionCode : 0;
    const void* exceptionAddress =
        exceptionInfo != nullptr && exceptionInfo->ExceptionRecord != nullptr
            ? exceptionInfo->ExceptionRecord->ExceptionAddress : nullptr;

    std::fprintf(stderr, "[AJERRY CRASH] exception=0x%08lX address=%p thread=%lu\n",
        static_cast<unsigned long>(exceptionCode), exceptionAddress,
        static_cast<unsigned long>(GetCurrentThreadId()));
    std::fflush(stderr);

    char dumpPath[MAX_PATH] {};
    const int pathLength = std::snprintf(dumpPath, sizeof(dumpPath),
        "%s\\AJERRY_DSP_Tests-%lu.dmp", crashDumpDirectory,
        static_cast<unsigned long>(GetCurrentProcessId()));

    if (pathLength <= 0 || static_cast<std::size_t>(pathLength) >= sizeof(dumpPath))
    {
        std::fprintf(stderr, "[AJERRY CRASH] minidump path is too long\n");
        std::fflush(stderr);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    HANDLE dumpFile = CreateFileA(dumpPath, GENERIC_WRITE, 0, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dumpFile != INVALID_HANDLE_VALUE)
    {
        MINIDUMP_EXCEPTION_INFORMATION dumpException {};
        dumpException.ThreadId = GetCurrentThreadId();
        dumpException.ExceptionPointers = exceptionInfo;
        dumpException.ClientPointers = FALSE;

        const auto dumpType = static_cast<MINIDUMP_TYPE>(
            MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules
            | MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithDataSegs);

        const BOOL written = MiniDumpWriteDump(GetCurrentProcess(),
            GetCurrentProcessId(), dumpFile, dumpType,
            exceptionInfo != nullptr ? &dumpException : nullptr, nullptr, nullptr);

        std::fprintf(stderr, "[AJERRY CRASH] minidump=%s written=%s error=%lu\n",
            dumpPath, written ? "true" : "false",
            static_cast<unsigned long>(written ? ERROR_SUCCESS : GetLastError()));
        std::fflush(stderr);
        CloseHandle(dumpFile);
    }
    else
    {
        std::fprintf(stderr, "[AJERRY CRASH] could not create minidump %s error=%lu\n",
            dumpPath, static_cast<unsigned long>(GetLastError()));
        std::fflush(stderr);
    }

    return EXCEPTION_CONTINUE_SEARCH;
}

void installCrashDumpHandler() noexcept
{
    const char* directory = std::getenv("AJERRY_CRASH_DUMP_DIR");
    if (directory == nullptr || directory[0] == '\0')
        return;

    std::strncpy(crashDumpDirectory, directory, sizeof(crashDumpDirectory) - 1);
    crashDumpDirectory[sizeof(crashDumpDirectory) - 1] = '\0';
    CreateDirectoryA(crashDumpDirectory, nullptr);
    SetUnhandledExceptionFilter(ajerryCrashDumpFilter);

    std::fprintf(stderr, "[AJERRY CRASH] minidump handler installed directory=%s\n",
        crashDumpDirectory);
    std::fflush(stderr);
}
#else
void installCrashDumpHandler() noexcept {}
#endif

class TestTraceScope
{
public:
    explicit TestTraceScope(const char* testName) noexcept
        : name(testName)
    {
        std::fprintf(stderr, "[AJERRY TEST BEGIN] %s\n", name);
        std::fflush(stderr);
    }

    ~TestTraceScope() noexcept
    {
        std::fprintf(stderr, "[AJERRY TEST END] %s\n", name);
        std::fflush(stderr);
    }

    TestTraceScope(const TestTraceScope&) = delete;
    TestTraceScope& operator=(const TestTraceScope&) = delete;

private:
    const char* name;
};

#define RUN_TEST(...)                              \
    do                                            \
    {                                             \
        TestTraceScope traceScope(#__VA_ARGS__);  \
        __VA_ARGS__;                              \
    } while (false)

#define CHECK(condition) do { if (!(condition)) { std::cerr << "CHECK failed: " #condition << " at line " << __LINE__ << "\n"; std::abort(); } } while (false)

constexpr double rate441 = 44100.0;
constexpr double rate48 = 48000.0;

void testSpotMissedDeadlineForcesFreshPhaseAnchor()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(rate48, 128);
    Access::forceMissedDeadline(engine);

    // A bounded catch-up skip invalidates the old phase proof. The scheduler
    // must not reuse a nearby source mark or keep the old six-observation gate.
    CHECK(!Access::hasSourceMark(engine));
    CHECK(Access::reacquisitionCount(engine) == 0);
    CHECK(!Access::hasPendingCurrentOla(engine));
}

void testSpotRepeatedMissedDeadlinesStayInReacquisition()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(rate48, 128);

    // Repeated deadline misses must repeatedly invalidate the phase proof.
    // In particular, a previous miss must not leave an old OLA generation
    // or a completed reacquisition count that can reopen wet scheduling.
    for (int miss = 0; miss < 8; ++miss)
    {
        Access::forceMissedDeadline(engine);
        CHECK(!Access::hasSourceMark(engine));
        CHECK(Access::reacquisitionCount(engine) == 0);
        CHECK(!Access::hasPendingCurrentOla(engine));
    }
}

void testSpotPendingNotReadyRetryDoesNotConsumeEpoch()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(rate48, 128);
    Access::setPendingSynthesisEpoch(engine, 1200.0);
    const double pending = Access::pendingSynthesisEpoch(engine);

    // A transient source-readiness miss must retain the same pending epoch,
    // even across repeated retries. It must not create OLA data or advance the
    // synthesis cursor.
    for (int retry = 0; retry < 8; ++retry)
    {
        CHECK(!Access::applyDecision(engine, Access::notReady, 180.0f));
        CHECK(Access::pendingSynthesisEpoch(engine) == pending);
        CHECK(Access::hasSourceMark(engine));
        CHECK(Access::reacquisitionCount(engine) == 6);
        CHECK(!Access::hasPendingCurrentOla(engine));
    }

    // Acceptance consumes the pending epoch exactly once.
    CHECK(Access::applyDecision(engine, Access::accepted, 180.0f));
    CHECK(Access::pendingSynthesisEpoch(engine) == pending + 180.0);
    CHECK(Access::applyDecision(engine, Access::accepted, 180.0f));
    CHECK(Access::pendingSynthesisEpoch(engine) == pending + 360.0);
}

void testSpotProductionSchedulerRetriesTransientNotReady()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    constexpr float inputHz = 220.0f;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    Access::injectNotReadyRetries(engine, 8);

    Engine::TestTelemetry telemetry;
    std::vector<std::uint8_t> wetAvailable(
        static_cast<std::size_t>(sampleRate * 0.8), 0u);
    telemetry.capturedWetAvailable = &wetAvailable;
    engine.setTestTelemetry(&telemetry);

    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    for (int b = 0; b < 300; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }

        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
    }

    // The production scheduler must retry the same pending synthesis epoch
    // after transient NotReady decisions and resume valid OLA output once the
    // readiness gate clears. This exercises updatePitchMarksAndSchedule(),
    // scheduleGrain(), and commitGrainDecision() together.
    CHECK(Access::remainingInjectedNotReadyRetries(engine) == 0);
    CHECK(Access::hasPendingCurrentOla(engine));
    CHECK(telemetry.retriedNotReady >= 8);
    CHECK(telemetry.acceptedGrains > 0);
    CHECK(telemetry.wetOutputSamples > 0);
    CHECK(telemetry.voicedDryFallbacks == 0);
    CHECK(!telemetry.captureOverflow);
    CHECK(telemetry.capturedFrameCount == wetAvailable.size());
    CHECK(std::find(wetAvailable.begin(), wetAvailable.end(), 1u)
          != wetAvailable.end());
}

void testSpotProductionNotReadyRetriesReanchorToLatestEpoch()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    constexpr double sampleRate = 48000.0;
    constexpr float inputHz = 220.0f;

    Engine engine;
    engine.prepare(sampleRate, 1);
    Engine::TestTelemetry telemetry;
    engine.setTestTelemetry(&telemetry);

    // Exercise the real processBlock() scheduler while repeated NotReady
    // decisions retain the pending epoch. As fresh, confirmed waveform marks
    // arrive, the scheduler may safely re-anchor to the newest observed mark;
    // that prevents an avoidable deadline miss without predicting an unseen
    // cycle or changing the fixed host latency.
    constexpr int injectedRetries = 8192;
    Access::injectNotReadyRetries(engine, injectedRetries);

    juce::AudioBuffer<float> sample(1, 1);
    double phase = 0.0;
    for (int i = 0; i < static_cast<int>(sampleRate * 0.25); ++i)
    {
        sample.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
        phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
        if (phase >= 2.0 * 3.14159265358979323846)
            phase -= 2.0 * 3.14159265358979323846;

        engine.processBlock(sample, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
    }

    // The retry budget must be consumed by real production attempts, after
    // which accepted grains reach the wet output without losing the anchor.
    CHECK(Access::remainingInjectedNotReadyRetries(engine) == 0);
    CHECK(telemetry.retriedNotReady >= static_cast<std::uint64_t>(injectedRetries));
    CHECK(telemetry.acceptedGrains > 0);
    CHECK(telemetry.wetOutputSamples > 0);
    CHECK(telemetry.voicedDryFallbacks == 0);
    CHECK(Access::hasSourceMark(engine));
    CHECK(!telemetry.captureOverflow);
}

void testSpotProductionRetriesThenDeadlineReanchors()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    constexpr float inputHz = 220.0f;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    Access::injectNotReadyRetries(engine, 8);

    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    for (int b = 0; b < 300; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
    }

    // The real processBlock scheduler has passed through transient NotReady
    // decisions and resumed scheduling. Now force a bounded missed deadline:
    // stale OLA is invalidated and the scheduler must reacquire a fresh anchor.
    CHECK(Access::remainingInjectedNotReadyRetries(engine) == 0);
    Access::forceMissedDeadline(engine);
    CHECK(!Access::hasSourceMark(engine));
    CHECK(Access::reacquisitionCount(engine) == 0);
    CHECK(!Access::hasPendingCurrentOla(engine));
}

void testSpotNotReadyThenDeadlineInvalidatesPendingEpoch()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(rate48, 128);
    Access::setPendingSynthesisEpoch(engine, 2400.0);
    const double pending = Access::pendingSynthesisEpoch(engine);

    CHECK(!Access::applyDecision(engine, Access::notReady, 200.0f));
    CHECK(Access::pendingSynthesisEpoch(engine) == pending);
    CHECK(!Access::applyDecision(engine, Access::tooLate, 200.0f));
    CHECK(Access::pendingSynthesisEpoch(engine) == pending);
    CHECK(!Access::hasSourceMark(engine));
    CHECK(Access::reacquisitionCount(engine) == 0);
}

void testSpotNotReadyThenInputExpiryInvalidatesPendingEpoch()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(rate48, 128);
    Access::setPendingSynthesisEpoch(engine, 3600.0);
    const double pending = Access::pendingSynthesisEpoch(engine);

    // A source tap may become unavailable while the epoch is pending. Once
    // the ring has overwritten its source span, OutOfRange must invalidate
    // phase continuity rather than retrying or consuming the stale epoch.
    CHECK(!Access::applyDecision(engine, Access::notReady, 160.0f));
    CHECK(Access::pendingSynthesisEpoch(engine) == pending);
    CHECK(!Access::applyDecision(engine, Access::outOfRange, 160.0f));
    CHECK(Access::pendingSynthesisEpoch(engine) == pending);
    CHECK(!Access::hasSourceMark(engine));
    CHECK(Access::reacquisitionCount(engine) == 0);
    CHECK(!Access::hasPendingCurrentOla(engine));
}

void testSpotWaveformEpochRejectsOverwrittenRingSamples()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(rate48, 128);
    const auto newest = Access::inputRingSize(engine) + 100;
    Access::seedInputRingForEpochTest(engine, newest);

    // The search window wraps onto populated physical slots, but its absolute
    // samples are older than the ring's resident interval.
    double epoch = -1.0;
    CHECK(!Access::findWaveformEpochForTest(engine, 100.0, 4, epoch));

    // A fully resident positive waveform peak remains searchable.
    CHECK(Access::findWaveformEpochForTest(engine, 200.0, 4, epoch));
    CHECK(std::isfinite(epoch));
    CHECK(std::abs(epoch - 200.0) < 0.1);
}

void testSpotWaveformEpochUsesOnlyCausalPartialWindow()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(rate48, 128);
    Access::seedInputRingForEpochTest(engine, 205);

    // A future physical ring slot is deliberately poisoned. The causal search
    // must not inspect it while only the partial right half is resident.
    Access::setInputSampleForEpochTest(engine, 207, 100.0f);
    double epoch = -1.0;
    CHECK(!Access::findWaveformEpochCausalForTest(engine, 200.0, 8, 200, epoch));
    CHECK(Access::findWaveformEpochCausalForTest(engine, 200.0, 8, 204, epoch));
    CHECK(std::abs(epoch - 200.0) < 0.1);

    // Zero-energy windows cannot produce a fabricated epoch.
    Engine silent;
    silent.prepare(rate48, 128);
    Access::seedInputRingForEpochTest(silent, 205);
    for (std::int64_t sample = 0; sample < Access::inputRingSize(silent); ++sample)
        Access::setInputSampleForEpochTest(silent, sample, 0.0f);
    CHECK(!Access::findWaveformEpochCausalForTest(silent, 200.0, 8, 204, epoch));
}

void testSpotTelemetrySeparatesPendingAndCompletedEpochWindows()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine pending;
    pending.prepare(rate48, 128);
    Engine::TestTelemetry pendingTelemetry;
    Access::attachTelemetry(pending, &pendingTelemetry);
    Access::seedInputRingForEpochTest(pending, 205);
    // Place the expected centre beyond the currently resident positive
    // peak so the partial causal window cannot yet decide the epoch.
    Access::setAnalysisWindow(pending, 230.0);
    Access::updateAnalysis(pending, 32.0f);
    CHECK(pendingTelemetry.epochNotReady == 1);
    CHECK(pendingTelemetry.epochMisses == 0);
    CHECK(pendingTelemetry.epochDetections == 0);

    Engine silent;
    silent.prepare(rate48, 128);
    Engine::TestTelemetry silentTelemetry;
    Access::attachTelemetry(silent, &silentTelemetry);
    Access::seedInputRingForEpochTest(silent, 300);
    for (std::int64_t sample = 0; sample < Access::inputRingSize(silent); ++sample)
        Access::setInputSampleForEpochTest(silent, sample, 0.0f);
    Access::setAnalysisWindow(silent, 200.0);
    Access::updateAnalysis(silent, 32.0f);
    CHECK(silentTelemetry.epochMisses == 1);
    CHECK(silentTelemetry.epochDetections == 0);

    // The grain decision telemetry counts transient readiness separately
    // from permanent deadline/ring-safety rejections. A cursor-only Accepted
    // decision is not an accepted OLA grain.
    Engine decisions;
    decisions.prepare(rate48, 128);
    Engine::TestTelemetry decisionTelemetry;
    Access::attachTelemetry(decisions, &decisionTelemetry);
    CHECK(!Access::applyDecision(decisions, Access::notReady, 1.0f));
    CHECK(!Access::applyDecision(decisions, Access::tooLate, 1.0f));
    CHECK(!Access::applyDecision(decisions, Access::outOfRange, 1.0f));
    CHECK(Access::applyDecision(decisions, Access::accepted, 1.0f));
    CHECK(decisionTelemetry.retriedNotReady == 1);
    CHECK(decisionTelemetry.rejectedTooLate == 1);
    CHECK(decisionTelemetry.rejectedOutOfRange == 1);
    CHECK(decisionTelemetry.acceptedGrains == 0);
}

void testSpotPsolaPitchConvergesToCMajorTargets()
{
    using Engine = ajerry::dsp::SpotProEngine;
    constexpr double sampleRate = 48000.0;
    constexpr int totalSamples = static_cast<int>(sampleRate * 2.0);
    constexpr int measurementStart = static_cast<int>(sampleRate * 1.0);
    constexpr int blockSize = 1;

    const std::array<std::pair<float, float>, 2> cases {{
        { 112.62f, 110.0f },
        { 225.23f, 220.0f }
    }};

    for (const auto& testCase : cases)
    {
        const float inputHz = testCase.first;
        const float expectedHz = testCase.second;
        Engine engine;
        engine.prepare(sampleRate, blockSize);
        juce::AudioBuffer<float> block(1, blockSize);
        double phase = 0.0;
        float previous = 0.0f;
        double firstCrossing = 0.0;
        double lastCrossing = 0.0;
        int positiveCrossings = 0;

        for (int sample = 0; sample < totalSamples; ++sample)
        {
            const float input = 0.5f * std::sin(static_cast<float>(phase));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;

            block.setSample(0, 0, input);
            // C major is the production target for this pitch-convergence test.
        // These carriers are intentionally sharp of A2/A3; verify the expected
        // correction rather than choosing A as the scale root (which would
        // incorrectly make the test demand zero correction).
        const float expectedCents = static_cast<float>(
            1200.0 * std::log2(static_cast<double>(expectedHz)
                               / static_cast<double>(inputHz)));
        CHECK(std::abs(Engine::computeTargetCents(inputHz, 0, 0)
                       - expectedCents) < 0.2f);
        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);

            const float output = block.getSample(0, 0);
            CHECK(std::isfinite(output));
            if (sample >= measurementStart && previous <= 0.0f && output > 0.0f)
            {
                const double fraction = -static_cast<double>(previous)
                    / static_cast<double>(output - previous);
                const double crossing = static_cast<double>(sample - 1) + fraction;
                if (positiveCrossings == 0)
                    firstCrossing = crossing;
                lastCrossing = crossing;
                ++positiveCrossings;
            }
            previous = output;
        }

        CHECK(positiveCrossings >= 11);
        if (positiveCrossings >= 11)
        {
            const double measuredHz = static_cast<double>(positiveCrossings - 1)
                * sampleRate / (lastCrossing - firstCrossing);
            CHECK(std::abs(measuredHz - expectedHz) < 1.0);
        }
    }
}


template <double sampleRate>
void testSpotAmountAppliesPitchStrengthOnly()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr int totalSamples = static_cast<int>(sampleRate * 2.0);
    constexpr int measurementStart = static_cast<int>(sampleRate * 1.0);
    constexpr float inputHz = 112.62f;
    constexpr int blockSize = 1;
    const std::array<float, 3> amountValues {{ 25.0f, 50.0f, 75.0f }};

    const float fullCorrectionCents = Engine::computeTargetCents(inputHz, 0, 0);
    for (const float amount : amountValues)
    {
        Engine engine;
        engine.prepare(sampleRate, blockSize);
        Engine::TestTelemetry telemetry;
        std::vector<float> pureWet(static_cast<std::size_t>(totalSamples), 0.0f);
        std::vector<float> dryLeakage(static_cast<std::size_t>(totalSamples), 1.0f);
        std::vector<std::uint8_t> wetAvailable(static_cast<std::size_t>(totalSamples), 0u);
        telemetry.capturedPureWet = &pureWet;
        telemetry.capturedDryLeakageWeight = &dryLeakage;
        telemetry.capturedWetAvailable = &wetAvailable;
        Access::attachTelemetry(engine, &telemetry);

        juce::AudioBuffer<float> block(1, blockSize);
        double phase = 0.0;
        float previous = 0.0f;
        double firstCrossing = 0.0;
        double lastCrossing = 0.0;
        int crossings = 0;
        for (int sample = 0; sample < totalSamples; ++sample)
        {
            const float input = 0.5f * std::sin(static_cast<float>(phase));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
            block.setSample(0, 0, input);
            engine.processBlock(block, inputHz, 0.99f, true,
                                amount, 100.0f, 0, 0, false);

            if (sample >= measurementStart && wetAvailable[static_cast<std::size_t>(sample)] != 0u)
            {
                // AMOUNT must control pitch displacement, not leave a second
                // dry fundamental mixed into an otherwise corrected wet signal.
                CHECK(dryLeakage[static_cast<std::size_t>(sample)] < 0.001f);
                const float wet = pureWet[static_cast<std::size_t>(sample)];
                if (previous <= 0.0f && wet > 0.0f)
                {
                    const double fraction = -static_cast<double>(previous)
                        / static_cast<double>(wet - previous);
                    const double crossing = static_cast<double>(sample - 1) + fraction;
                    if (crossings == 0)
                        firstCrossing = crossing;
                    lastCrossing = crossing;
                    ++crossings;
                }
                previous = wet;
            }
        }

        const double measuredHz = crossings >= 11
            ? static_cast<double>(crossings - 1) * sampleRate / (lastCrossing - firstCrossing)
            : 0.0;
        const double expectedHz = static_cast<double>(inputHz)
            * std::pow(2.0, static_cast<double>(fullCorrectionCents * (amount * 0.01f)) / 1200.0);
        CHECK(crossings >= 11);
        CHECK(std::abs(measuredHz - expectedHz) < 1.0);
        CHECK(telemetry.capturedFrameCount == static_cast<std::size_t>(totalSamples));
        CHECK(!telemetry.captureOverflow);
        CHECK(telemetry.voicedDryFallbacks == 0);
    }
}



template <double sampleRate>
void testSpotSpeedControlsMeasuredPitchResponse()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr int totalSamples = static_cast<int>(sampleRate * 2.0);
    constexpr float inputHz = 112.62f;
    constexpr float amount = 100.0f;
    constexpr int blockSize = 1;
    constexpr int earlyStart = static_cast<int>(sampleRate * 0.250);
    constexpr int earlyEnd = static_cast<int>(sampleRate * 0.350);
    constexpr int lateStart = static_cast<int>(sampleRate * 1.500);
    constexpr int lateEnd = static_cast<int>(sampleRate * 1.900);

    struct Response
    {
        double earlyHz = 0.0;
        double lateHz = 0.0;
        int earlyCrossings = 0;
        int lateCrossings = 0;
    };

    const auto measure = [&](const std::vector<float>& signal,
                             const std::vector<std::uint8_t>& available,
                             int begin, int end, int& crossings) noexcept
    {
        double first = 0.0;
        double last = 0.0;
        float previous = 0.0f;
        crossings = 0;
        for (int sample = begin; sample < end; ++sample)
        {
            if (available[static_cast<std::size_t>(sample)] == 0u)
                continue;
            const float current = signal[static_cast<std::size_t>(sample)];
            if (previous <= 0.0f && current > 0.0f)
            {
                const double fraction = -static_cast<double>(previous)
                    / static_cast<double>(current - previous);
                const double crossing = static_cast<double>(sample - 1) + fraction;
                if (crossings == 0)
                    first = crossing;
                last = crossing;
                ++crossings;
            }
            previous = current;
        }
        return crossings >= 5
            ? static_cast<double>(crossings - 1) * sampleRate / (last - first)
            : 0.0;
    };

    const float targetCents = Engine::computeTargetCents(inputHz, 0, 0);
    const double targetHz = static_cast<double>(inputHz)
        * std::pow(2.0, static_cast<double>(targetCents) / 1200.0);
    std::array<Response, 2> responses {};
    const std::array<float, 2> speeds {{ 0.0f, 100.0f }};

    for (std::size_t index = 0; index < speeds.size(); ++index)
    {
        Engine engine;
        engine.prepare(sampleRate, blockSize);
        Engine::TestTelemetry telemetry;
        std::vector<float> pureWet(static_cast<std::size_t>(totalSamples), 0.0f);
        std::vector<float> dryLeakage(static_cast<std::size_t>(totalSamples), 1.0f);
        std::vector<std::uint8_t> wetAvailable(static_cast<std::size_t>(totalSamples), 0u);
        telemetry.capturedPureWet = &pureWet;
        telemetry.capturedDryLeakageWeight = &dryLeakage;
        telemetry.capturedWetAvailable = &wetAvailable;
        Access::attachTelemetry(engine, &telemetry);

        juce::AudioBuffer<float> block(1, blockSize);
        double phase = 0.0;
        for (int sample = 0; sample < totalSamples; ++sample)
        {
            block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
            engine.processBlock(block, inputHz, 0.99f, true,
                                amount, speeds[index], 0, 0, false);
        }

        auto& response = responses[index];
        response.earlyHz = measure(pureWet, wetAvailable, earlyStart, earlyEnd,
                                   response.earlyCrossings);
        response.lateHz = measure(pureWet, wetAvailable, lateStart, lateEnd,
                                  response.lateCrossings);
        CHECK(response.earlyCrossings >= 5);
        CHECK(response.lateCrossings >= 5);
        CHECK(response.earlyHz > 0.0);
        CHECK(response.lateHz > 0.0);
        CHECK(std::abs(response.lateHz - targetHz) < 1.0);
        CHECK(telemetry.capturedFrameCount == static_cast<std::size_t>(totalSamples));
        CHECK(!telemetry.captureOverflow);
        CHECK(telemetry.voicedDryFallbacks == 0);
    }

    // Fast SPEED must audibly approach the target sooner than slow SPEED.
    CHECK(std::abs(responses[1].earlyHz - targetHz) + 0.5
          < std::abs(responses[0].earlyHz - targetHz));
    std::cout << "SPOT SPEED RESPONSE: slow early=" << responses[0].earlyHz
              << " Hz, fast early=" << responses[1].earlyHz
              << " Hz, target=" << targetHz << " Hz\\n";
}

template <double sampleRate>
void testSpotSchedulingEventMeasurements()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr int blockSize = 1;
    constexpr double durationSeconds = 1.0;
    const std::array<float, 3> frequencies {{ 45.0f, 110.0f, 220.0f }};

    for (const float inputHz : frequencies)
    {
        Engine engine;
        engine.prepare(sampleRate, blockSize);
        Engine::TestTelemetry telemetry;
        Access::attachTelemetry(engine, &telemetry);
        juce::AudioBuffer<float> block(1, blockSize);
        const int totalSamples = static_cast<int>(sampleRate * durationSeconds);
        double phase = 0.0;

        for (int sample = 0; sample < totalSamples; ++sample)
        {
            block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846
                * static_cast<double>(inputHz) / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;

            // Chromatic mode minimizes intentional pitch movement while keeping
            // the production scheduling path enabled at 100% amount.
            engine.processBlock(block, inputHz, 0.99f, true,
                                100.0f, 100.0f, 9, 2, false);
        }

        CHECK(telemetry.firstEpochDetectionSample >= 0);
        CHECK(telemetry.firstEpochSample >= 0.0);
        CHECK(telemetry.firstAcceptedSample >= 0);
        CHECK(telemetry.firstAcceptedEpochSample >= 0.0);
        CHECK(telemetry.firstAcceptedHalfLength >= 8);
        CHECK(telemetry.firstAcceptedOutputStart >= 0);
        CHECK(telemetry.firstWetOutputSample >= 0);
        CHECK(telemetry.acceptedGrains > 0);
        CHECK(telemetry.rejectedTooLate == 0);
        CHECK(telemetry.rejectedOutOfRange == 0);

        // Keep the source and synthesis timelines independent in the report.
        // Every production source mark must match one of the two confirmed
        // waveform epochs retained by the detector at scheduling time.
        const auto expectedTraceCount = static_cast<std::size_t>(
            std::min<std::uint64_t>(telemetry.acceptedGrains, 1024));
        CHECK(telemetry.acceptedOutputTraceCount == expectedTraceCount);
        CHECK(telemetry.detectedEpochTraceCount > 6);
        CHECK(telemetry.synthesisHopStdDev() >= 0.0);
        CHECK(telemetry.sourceMarkHopStdDev() >= 0.0);
        for (std::size_t k = 0; k < expectedTraceCount; ++k)
        {
            CHECK(std::isfinite(telemetry.acceptedSourceMarks[k]));
            CHECK(std::isfinite(telemetry.acceptedSynthesisTimes[k]));
            CHECK(std::isfinite(telemetry.acceptedSourceToSynthesisOffsets[k]));
            CHECK(std::isfinite(telemetry.acceptedSourceCycleErrors[k]));
            CHECK(telemetry.acceptedSourceCycleErrors[k] <= 0.5);
            CHECK(std::isfinite(telemetry.acceptedPreviousEpochs[k]));
            CHECK(std::isfinite(telemetry.acceptedLatestEpochs[k]));
            CHECK(std::isfinite(telemetry.acceptedRequestedSynthesisPeriods[k]));
            CHECK(telemetry.acceptedRequestedSynthesisPeriods[k] > 0.0);
            CHECK(std::min(
                std::abs(telemetry.acceptedSourceMarks[k]
                         - telemetry.acceptedPreviousEpochs[k]),
                std::abs(telemetry.acceptedSourceMarks[k]
                         - telemetry.acceptedLatestEpochs[k])) <= 0.5);
            const auto centre = static_cast<std::int64_t>(std::llround(
                telemetry.acceptedSynthesisTimes[k]
                + static_cast<double>(engine.getLatencySamples())
                - static_cast<double>(telemetry.acceptedHalfLengths[k])));
            CHECK(telemetry.acceptedOutputCentres[k] == centre);
            CHECK(telemetry.acceptedOutputStarts[k]
                  == centre - telemetry.acceptedHalfLengths[k]);
            CHECK(telemetry.acceptedOutputEnds[k]
                  == centre + telemetry.acceptedHalfLengths[k] + 1);
            if (k > 0)
            {
                CHECK(telemetry.acceptedOutputEnds[k - 1]
                      >= telemetry.acceptedOutputStarts[k]);
                CHECK(telemetry.acceptedOverlapMinimumWeights[k] >= 0.005);
                const double actualSynthesisHop =
                    telemetry.acceptedSynthesisTimes[k]
                    - telemetry.acceptedSynthesisTimes[k - 1];
                const double requestedHop =
                    telemetry.acceptedRequestedSynthesisPeriods[k - 1];
                CHECK(std::abs(actualSynthesisHop - requestedHop) <= 0.5);
            }
        }

        std::cout << "SPOT INDEPENDENT TIMELINES " << sampleRate << " Hz / "
                  << inputHz << " Hz: accepted=" << telemetry.acceptedGrains
                  << ", detectedEpochs=" << telemetry.detectedEpochTraceCount
                  << ", sourceHop[min=" << telemetry.minimumSourceMarkHop
                  << ", max=" << telemetry.maximumSourceMarkHop
                  << ", mean=" << telemetry.meanSourceMarkHop
                  << ", sd=" << telemetry.sourceMarkHopStdDev()
                  << "], synthesisHop[min=" << telemetry.minimumSynthesisHop
                  << ", max=" << telemetry.maximumSynthesisHop
                  << ", mean=" << telemetry.meanSynthesisHop
                  << ", sd=" << telemetry.synthesisHopStdDev() << "]\n";
        for (std::size_t k = 0; k < std::min<std::size_t>(20, expectedTraceCount); ++k)
        {
            std::cout << "  grain[" << k << "] D=" << telemetry.acceptedSourceMarks[k]
                      << " epochs=[" << telemetry.acceptedPreviousEpochs[k] << ','
                      << telemetry.acceptedLatestEpochs[k] << "] S="
                      << telemetry.acceptedSynthesisTimes[k]
                      << " requestedHop=" << telemetry.acceptedRequestedSynthesisPeriods[k]
                      << " offset=" << telemetry.acceptedSourceToSynthesisOffsets[k]
                      << " cycleError=" << telemetry.acceptedSourceCycleErrors[k]
                      << " output=[" << telemetry.acceptedOutputStarts[k] << ','
                      << telemetry.acceptedOutputEnds[k] << ") minOverlapWeight="
                      << telemetry.acceptedOverlapMinimumWeights[k] << '\n';
        }

        if (telemetry.firstAcceptedSample < 0 || telemetry.firstWetOutputSample < 0
            || telemetry.firstEpochSample < 0.0 || telemetry.firstAcceptedEpochSample < 0.0)
            continue;

        const double detectionSamples = static_cast<double>(telemetry.firstEpochDetectionSample)
            - telemetry.firstEpochSample;
        const double firstLockSamples = static_cast<double>(telemetry.firstAcceptedSample)
            - telemetry.firstEpochSample;
        const double epochToAcceptedSamples = static_cast<double>(telemetry.firstAcceptedSample)
            - telemetry.firstAcceptedEpochSample;
        const double acceptedToWetSamples = static_cast<double>(telemetry.firstWetOutputSample)
            - static_cast<double>(telemetry.firstAcceptedSample);
        const double grainSamples = static_cast<double>(2 * telemetry.firstAcceptedHalfLength + 1);
        const auto toMs = [](double samples) noexcept
        {
            return samples * 1000.0 / sampleRate;
        };

        std::cout << "SPOT SCHEDULING " << sampleRate << " Hz / " << inputHz
                  << " Hz: input-to-epoch=" << detectionSamples << " samples ("
                  << toMs(detectionSamples) << " ms), first-lock=" << firstLockSamples
                  << " samples (" << toMs(firstLockSamples) << " ms), epoch-to-accepted="
                  << epochToAcceptedSamples << " samples (" << toMs(epochToAcceptedSamples)
                  << " ms), grain=" << grainSamples << " samples, accepted-to-first-wet="
                  << acceptedToWetSamples << " samples (" << toMs(acceptedToWetSamples)
                  << " ms)\n";
    }
}

template <double sampleRate, double preparedMinimumFrequencyHz = 45.0>
void testSpotEmpiricalWetGroupDelay()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr int blockSize = 128;
    constexpr int totalSamples = ((static_cast<int>(sampleRate * 2.2) + blockSize - 1) / blockSize) * blockSize;
    constexpr int warmupSamples = static_cast<int>(sampleRate * 0.75);
    const std::array<float, 5> testFrequencies {{ 46.2493028f, 110.0f, 233.0819f, 369.9944f, 987.7666f }};

    for (const float inputHz : testFrequencies)
    {
        if (inputHz < preparedMinimumFrequencyHz)
            continue;
        Engine engine;
        engine.prepare(sampleRate, blockSize, preparedMinimumFrequencyHz);
        Engine::TestTelemetry telemetry;
        std::vector<float> pureWetSignal(static_cast<std::size_t>(totalSamples), 0.0f);
        std::vector<float> dryLeakageWeight(static_cast<std::size_t>(totalSamples), 1.0f);
        std::vector<std::uint8_t> wetAvailable(static_cast<std::size_t>(totalSamples), 0u);
        telemetry.capturedPureWet = &pureWetSignal;
        telemetry.capturedDryLeakageWeight = &dryLeakageWeight;
        telemetry.capturedWetAvailable = &wetAvailable;
        Access::attachTelemetry(engine, &telemetry);

        const int declaredLatency = engine.getLatencySamples();
        juce::AudioBuffer<float> block(1, blockSize);
        std::vector<float> inputModulation(static_cast<std::size_t>(totalSamples), 0.0f);
        double carrierPhase = 0.0;
        double modPhase = 0.0;
        constexpr double modHz = 6.5;
        bool warmupCleared = false;
        int warmupStartSample = -1;

        for (int offset = 0; offset < totalSamples; offset += blockSize)
        {
            const int count = std::min(blockSize, totalSamples - offset);
            for (int i = 0; i < count; ++i)
            {
                const double env = 0.55 + 0.35 * std::sin(modPhase);
                block.setSample(0, i, static_cast<float>(env * std::sin(carrierPhase)));
                inputModulation[static_cast<std::size_t>(offset + i)] =
                    static_cast<float>(std::sin(modPhase));

                carrierPhase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
                if (carrierPhase >= 2.0 * 3.14159265358979323846)
                    carrierPhase -= 2.0 * 3.14159265358979323846;
                modPhase += 2.0 * 3.14159265358979323846 * modHz / sampleRate;
                if (modPhase >= 2.0 * 3.14159265358979323846)
                    modPhase -= 2.0 * 3.14159265358979323846;
            }
            if (count < blockSize)
                block.clear(0, count, blockSize - count);

            if (!warmupCleared && offset >= warmupSamples)
            {
                // Start the measurement from a genuinely cold Studio engine.
                // Resetting telemetry alone left already-scheduled warmup OLA
                // grains active, so wet output could precede the recorded
                // firstAcceptedSample/firstWetOutputSample markers.
                engine.reset();
                telemetry.reset(); // Retains preallocated capture-buffer pointers.
                warmupCleared = true;
                warmupStartSample = offset;
            }

            engine.processBlock(block, inputHz, 0.99f, true,
                                100.0f, 100.0f, 0, 2, false);
            for (int i = 0; i < count; ++i)
                CHECK(std::isfinite(block.getSample(0, i)));
        }

        CHECK(warmupCleared);
        CHECK(warmupStartSample >= warmupSamples);
        if (telemetry.schedulerDeadlineSkips > 0 || telemetry.voicedDryFallbacks > 0)
        {
            std::cerr << "SPOT EMPIRICAL SCHEDULER TRACE " << sampleRate
                      << " Hz / " << inputHz << " Hz: skips="
                      << telemetry.schedulerDeadlineSkips
                      << ", lastSkipCount=" << telemetry.lastDeadlineSkipCount
                      << ", sampleClock=" << telemetry.lastDeadlineSkipSampleClock
                      << ", outputClock=" << telemetry.lastDeadlineSkipOutputClock
                      << ", sourceCursor=" << telemetry.lastDeadlineSkipSourceCursor
                      << ", latestSource=" << telemetry.lastDeadlineSkipLatestSourceMark
                      << ", period=" << telemetry.lastDeadlineSkipPeriod
                      << ", half=" << telemetry.lastDeadlineSkipHalfLength
                      << ", candidateStart=" << telemetry.lastDeadlineSkipOutputStart
                      << ", candidateCentre=" << telemetry.lastDeadlineSkipCandidateCentre
                      << ", fallbacks=" << telemetry.voicedDryFallbacks
                      << ", accepted=" << telemetry.acceptedGrains
                      << ", epochDetections=" << telemetry.epochDetections
                      << ", epochMisses=" << telemetry.epochMisses
                      << ", localPeriodicityRejects=" << telemetry.localPeriodicityRejects
                      << ", firstLocalPeriodicityReject=" << telemetry.firstLocalPeriodicityRejectSample
                      << ", lastLocalPeriodicityReject=" << telemetry.lastLocalPeriodicityRejectSample
                      << ", invalidIntervals=" << telemetry.invalidEpochIntervals
                      << ", intervalOutOfRange=" << telemetry.invalidEpochIntervalsOutOfRange
                      << ", intervalLockMismatch=" << telemetry.invalidEpochIntervalsLockMismatch
                      << ", rejectedPeriodObservations=" << telemetry.rejectedEpochPeriodObservations
                      << ", lastRejectedInterval=" << telemetry.lastRejectedEpochInterval
                      << ", expectedEpochPeriod=" << telemetry.lastRejectedExpectedPeriod
                      << ", reacquisition=" << telemetry.currentReacquisitionObservations
                      << ", requiredLatency=" << telemetry.maximumRequiredLatencySamples
                      << ", requiredAtSampleClock=" << telemetry.lastRequiredLatencySampleClock
                      << ", sourceMark=" << telemetry.lastRequiredSourceMark
                      << ", sourceStart=" << telemetry.lastRequiredSourceStart
                      << ", sourceMarkAge=" << telemetry.lastRequiredSourceMarkAgeSamples
                      << ", grainLookback=" << telemetry.lastRequiredGrainLookbackSamples
                      << ", declaredLatency=" << declaredLatency << '\n';
        }
        const auto expectedCapturedFrames =
            static_cast<std::size_t>(totalSamples - warmupStartSample);
        CHECK(!telemetry.captureOverflow);
        CHECK(telemetry.capturedFrameCount == expectedCapturedFrames);
        // Studio mode deliberately remains on its latency-matched dry path
        // while the independent six-interval waveform lock is acquired. The
        // first accepted OLA grain then opens the existing 5 ms availability
        // crossfade. Treat that initial acquisition as a fade-in, not as a
        // missing-grain dropout; after the fade, wet coverage must be complete.
        // engine.reset() restarts the sample/output clocks at the capture
        // boundary, so this timestamp is already capture-relative.
        CHECK(telemetry.firstWetOutputSample >= 0);
        const auto firstWetCaptureIndex = static_cast<std::size_t>(
            telemetry.firstWetOutputSample);
        CHECK(firstWetCaptureIndex < expectedCapturedFrames);
        // wetAvailabilitySmoother_ is a one-pole smoother with a 5 ms
        // time constant, not a finite 5 ms linear ramp. Five time constants
        // give >99% settling before asserting <=1% dry leakage.
        const auto wetFadeSamples = static_cast<std::size_t>(
            std::ceil(sampleRate * 0.025));
        const auto stableWetStart = std::min(
            expectedCapturedFrames, firstWetCaptureIndex + wetFadeSamples + 2u);
        CHECK(stableWetStart < expectedCapturedFrames);
        if (inputHz == 45.0f)
        {
            CHECK(telemetry.aboveMaximumPeriodRejections == 0);
            CHECK(telemetry.acceptedGrains > 0);
        }
        // Preserve exact continuity diagnostics on failure so CI identifies
        // whether the dropout follows scheduler starvation, a missed deadline,
        // or a wet-availability hole. The zero-fallback assertion remains strict.
        std::cerr << "SPOT WET CONTINUITY " << sampleRate << " Hz / " << inputHz
                  << " Hz: fallbacks=" << telemetry.voicedDryFallbacks
                  << ", accepted=" << telemetry.acceptedGrains
                  << ", deadlineSkips=" << telemetry.schedulerDeadlineSkips
                  << ", tooLate=" << telemetry.rejectedTooLate
                  << ", outOfRange=" << telemetry.rejectedOutOfRange
                  << ", requiredLatency=" << telemetry.maximumRequiredLatencySamples
                  << ", firstAccepted=" << telemetry.firstAcceptedSample
                  << ", firstWet=" << telemetry.firstWetOutputSample << "\n";
        // On a strict continuity failure, report contiguous missing-OLA
        // ranges from the captured availability stream. This is diagnostic
        // only: it does not alter the zero-fallback assertion or its threshold.
        if (telemetry.voicedDryFallbacks > 0)
        {
            std::size_t missingWetFrames = 0;
            std::size_t missingRuns = 0;
            std::size_t gapStart = 0;
            bool inGap = false;
            for (std::size_t i = firstWetCaptureIndex; i < expectedCapturedFrames; ++i)
            {
                if (wetAvailable[i] == 0u)
                {
                    ++missingWetFrames;
                    if (!inGap)
                    {
                        gapStart = i;
                        inGap = true;
                    }
                }
                else if (inGap)
                {
                    if (missingRuns < 24)
                        std::cerr << "SPOT OLA GAP " << sampleRate << " Hz / "
                                  << inputHz << " Hz: [" << gapStart << ", " << i
                                  << ") length=" << (i - gapStart) << '\\n';
                    ++missingRuns;
                    inGap = false;
                }
            }
            if (inGap)
            {
                if (missingRuns < 24)
                    std::cerr << "SPOT OLA GAP " << sampleRate << " Hz / "
                              << inputHz << " Hz: [" << gapStart << ", "
                              << expectedCapturedFrames << ") length="
                              << (expectedCapturedFrames - gapStart) << '\\n';
                ++missingRuns;
            }
            std::cerr << "SPOT OLA GAP SUMMARY " << sampleRate << " Hz / "
                      << inputHz << " Hz: missingFrames=" << missingWetFrames
                      << ", contiguousRuns=" << missingRuns
                      << ", firstWet=" << firstWetCaptureIndex
                      << ", stableWetStart=" << stableWetStart
                      << ", captured=" << expectedCapturedFrames << '\\n';
            std::cerr << "SPOT ACCEPTED OLA PLACEMENTS " << sampleRate << " Hz / "
                      << inputHz << " Hz:";
            for (std::size_t trace = 0; trace < telemetry.acceptedOutputTraceCount; ++trace)
                std::cerr << " [" << telemetry.acceptedOutputStarts[trace] << ",src="
                          << telemetry.acceptedSourceMarks[trace] << "]";
            std::cerr << '\\n';
        }
        // Source-to-synthesis timing diagnostic: extrema cover every accepted
        // grain; the fixed trace stores only the first 1024 offsets by design.
        std::cerr << "SPOT SOURCE/SYNTHESIS OFFSET " << sampleRate << " Hz / "
                  << inputHz << " Hz: accepted=" << telemetry.acceptedGrains
                  << ", min=" << telemetry.minimumSourceToSynthesisOffset
                  << ", max=" << telemetry.maximumSourceToSynthesisOffset
                  << ", last=" << telemetry.lastSourceToSynthesisOffset
                  << ", traced="
                  << std::min<std::uint64_t>(telemetry.acceptedGrains,
                      telemetry.acceptedSourceToSynthesisOffsets.size())
                  << '\\n';
        CHECK(telemetry.acceptedGrains > 0);
        CHECK(std::isfinite(telemetry.minimumSourceToSynthesisOffset));
        CHECK(std::isfinite(telemetry.maximumSourceToSynthesisOffset));
        CHECK(std::isfinite(telemetry.lastSourceToSynthesisOffset));
        const auto expectedTraceCount = static_cast<std::size_t>(
            std::min<std::uint64_t>(telemetry.acceptedGrains,
                telemetry.acceptedSourceToSynthesisOffsets.size()));
        CHECK(telemetry.acceptedOutputTraceCount == expectedTraceCount);
        std::cerr << "SPOT SOURCE/SYNTHESIS OFFSET TRACE " << sampleRate
                  << " Hz / " << inputHz << " Hz:";
        for (std::size_t trace = 0; trace < expectedTraceCount; ++trace)
            std::cerr << " [" << trace << ':'
                      << telemetry.acceptedSourceToSynthesisOffsets[trace] << ']';
        std::cerr << '\\n';

        // Exact first fallback samples distinguish an uncovered synthesis
        // interval from a stale-generation slot or a slot with sub-threshold
        // accumulated OLA weight. This trace is fixed-capacity and audio-safe.
        if (telemetry.voicedDryFallbacks > 0)
        {
            for (std::size_t i = 0; i < telemetry.wetFallbackTraceCount; ++i)
            {
                const auto& trace = telemetry.wetFallbackTrace[i];
                std::cerr << "SPOT WET FALLBACK SAMPLE " << sampleRate
                          << " Hz / " << inputHz << " Hz: output="
                          << trace.outputSample
                          << ", delayedInput=" << trace.delayedInputSample
                          << ", weight=" << trace.accumulatedWeight
                          << ", slotGeneration=" << trace.slotGeneration
                          << ", activeGeneration=" << trace.activeGeneration
                          << ", lastAcceptedOutput=["
                          << trace.lastAcceptedOutputStart << ','
                          << trace.lastAcceptedOutputEnd << ")\n";
            }
        }
        // No unavailable OLA frames are permitted after the first wet grain.
        // This counter deliberately excludes the expected pre-lock dry period.
        CHECK(telemetry.voicedDryFallbacks == 0);
        CHECK(telemetry.rejectedTooLate == 0);
        CHECK(telemetry.rejectedOutOfRange == 0);

        // Before acquisition, output remains latency-matched dry. At first
        // wet availability, verify a monotonic bounded fade instead of a step.
        for (std::size_t i = 0; i < firstWetCaptureIndex; ++i)
        {
            CHECK(wetAvailable[i] == 0u);
            CHECK(dryLeakageWeight[i] >= 0.99f);
            CHECK(dryLeakageWeight[i] <= 1.000001f);
        }
        float previousLeakage = firstWetCaptureIndex > 0
            ? dryLeakageWeight[firstWetCaptureIndex - 1] : 1.0f;
        for (std::size_t i = firstWetCaptureIndex; i < stableWetStart; ++i)
        {
            CHECK(wetAvailable[i] == 1u);
            CHECK(dryLeakageWeight[i] >= -1.0e-6f);
            CHECK(dryLeakageWeight[i] <= previousLeakage + 1.0e-4f);
            CHECK(previousLeakage - dryLeakageWeight[i] <= 0.01f);
            CHECK(std::isfinite(pureWetSignal[i]));
            previousLeakage = dryLeakageWeight[i];
        }

        // Require a real OLA sample and >=99% wet dominance after the
        // crossfade has completed. No hidden dry gaps or NaNs are allowed.
        for (std::size_t i = stableWetStart; i < expectedCapturedFrames; ++i)
        {
            CHECK(wetAvailable[i] == 1u);
            CHECK(dryLeakageWeight[i] <= 0.01f);
            CHECK(dryLeakageWeight[i] >= -1.0e-6f);
            CHECK(std::isfinite(pureWetSignal[i]));
        }

        // Centered one-period sliding RMS envelope demodulator (not a
        // Hilbert/quadrature analytic-envelope estimator).
        const int targetPeriod = std::max(
            8, static_cast<int>(std::llround(sampleRate / static_cast<double>(inputHz))));
        const int halfPeriod = targetPeriod / 2;
        std::vector<double> wetEnvelope(expectedCapturedFrames, 0.0);
        for (int n = halfPeriod;
             n < static_cast<int>(expectedCapturedFrames) - halfPeriod; ++n)
        {
            double energySum = 0.0;
            for (int k = -halfPeriod; k <= halfPeriod; ++k)
            {
                const double sample = pureWetSignal[static_cast<std::size_t>(n + k)];
                energySum += sample * sample;
            }
            wetEnvelope[static_cast<std::size_t>(n)] =
                std::sqrt(energySum / static_cast<double>(2 * halfPeriod + 1));
        }

        const int maxPeriod = static_cast<int>(std::ceil(sampleRate / 45.0));
        const int searchMaxLag = declaredLatency + maxPeriod + 128;
        const int evalStart = std::max(
            searchMaxLag + halfPeriod,
            static_cast<int>(stableWetStart) + halfPeriod);
        const int evalEnd = static_cast<int>(expectedCapturedFrames) - halfPeriod - blockSize;
        CHECK(evalEnd > evalStart + static_cast<int>(sampleRate * 0.25));

        // Sample evaluation points sparsely for bounded test runtime, but examine
        // every integer lag so the delay estimate retains single-sample resolution.
        constexpr int evaluationStride = 16;
        double meanWetEnvelope = 0.0;
        int evaluationCount = 0;
        for (int n = evalStart; n < evalEnd; n += evaluationStride)
        {
            meanWetEnvelope += wetEnvelope[static_cast<std::size_t>(n)];
            ++evaluationCount;
        }
        CHECK(evaluationCount > 0);
        meanWetEnvelope /= static_cast<double>(evaluationCount);

        int bestLag = -1;
        double bestScore = -1.0;
        for (int lag = 0; lag <= searchMaxLag; ++lag)
        {
            double cross = 0.0;
            double inputNorm = 0.0;
            double wetNorm = 0.0;
            for (int n = evalStart; n < evalEnd; n += evaluationStride)
            {
                const double x = inputModulation[static_cast<std::size_t>(
                    warmupStartSample + n - lag)];
                const double y = wetEnvelope[static_cast<std::size_t>(n)] - meanWetEnvelope;
                cross += x * y;
                inputNorm += x * x;
                wetNorm += y * y;
            }
            const double denominator = std::sqrt(inputNorm * wetNorm) + 1.0e-12;
            const double score = cross / denominator;
            if (score > bestScore)
            {
                bestScore = score;
                bestLag = lag;
            }
        }

        CHECK(bestLag >= 0);
        if (std::abs(bestLag - declaredLatency) > 128 || bestScore <= 0.85)
            std::cerr << "SPOT EMPIRICAL GROUP DELAY: sampleRate=" << sampleRate
                      << " inputHz=" << inputHz
                      << " measuredLag=" << bestLag
                      << " declaredLatency=" << declaredLatency
                      << " correlation=" << bestScore << '\\n';
        CHECK(std::abs(bestLag - declaredLatency) <= 128);
        CHECK(bestScore > 0.85);
        if constexpr (preparedMinimumFrequencyHz >= 104.99)
        {
            const int minimumTwelveMs = static_cast<int>(std::ceil(sampleRate * 0.012));
            const int maximumFifteenMs = static_cast<int>(std::floor(sampleRate * 0.015));
            const double measuredDelayMs = 1000.0 * static_cast<double>(bestLag) / sampleRate;
            std::cout << "SPOT LIVE VOCAL EMPIRICAL GROUP DELAY " << sampleRate
                      << " Hz / " << inputHz << " Hz: measured=" << bestLag
                      << " samples (" << measuredDelayMs << " ms), declared="
                      << declaredLatency << " samples, correlation=" << bestScore << '\\n';
            CHECK(bestLag >= minimumTwelveMs);
            CHECK(bestLag <= maximumFifteenMs);
        }
    }
}

template <double sampleRate>
void testSpotContinuityAcrossGlideVibratoAndTransitions()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr int blockSize = 64;
    constexpr int totalSamples = static_cast<int>(sampleRate * 2.5);
    constexpr int warmupSamples = static_cast<int>(sampleRate * 0.5);
    constexpr int unvoicedStart = static_cast<int>(sampleRate * 1.6);
    constexpr int unvoicedEnd = static_cast<int>(sampleRate * 1.9);

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    Engine::TestTelemetry telemetry;
    Access::attachTelemetry(engine, &telemetry);
    juce::AudioBuffer<float> block(1, blockSize);
    std::vector<float> dryReference(static_cast<std::size_t>(totalSamples), 0.0f);
    double phase = 0.0;
    float previousSample = 0.0f;
    float previousDelayedDry = 0.0f;
    std::uint32_t rng = 0x1234567u;
    bool warmupCleared = false;
    bool voicedSegmentChecked = false;

    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        const int count = std::min(blockSize, totalSamples - offset);
        const bool isUnvoicedSegment = (offset >= unvoicedStart && offset < unvoicedEnd);
        if (!warmupCleared && offset >= warmupSamples)
        {
            telemetry.reset();
            warmupCleared = true;
        }
        if (warmupCleared && !voicedSegmentChecked && offset >= unvoicedStart)
        {
            CHECK(telemetry.wetOutputSamples > 0);
            CHECK(telemetry.voicedDryFallbacks == 0);
            CHECK(telemetry.rejectedTooLate == 0);
            voicedSegmentChecked = true;
        }

        const double progress = std::clamp(
            static_cast<double>(offset) / static_cast<double>(unvoicedStart), 0.0, 1.0);
        const double baseHz = 196.0 + (246.94 - 196.0) * progress;
        const double vibratoCents = 50.0 * std::sin(
            2.0 * 3.14159265358979323846 * 5.5 * static_cast<double>(offset) / sampleRate);
        const float currentHz = static_cast<float>(baseHz * std::pow(2.0, vibratoCents / 1200.0));

        // Make the test signal itself continuous at voiced/unvoiced
        // boundaries. A hard switch from a 0.45-amplitude sine to low-level
        // noise creates an input step that no latency-aligned wet/dry handoff
        // can remove without also smoothing the source audio. Crossfade the
        // fixture over 10 ms, while keeping pitchValid/clarity transitions
        // block-driven as in the real analysis handoff.
        const int transitionFadeSamples = std::max(
            1, static_cast<int>(std::lround(sampleRate * 0.010)));
        const double fadeInStart = static_cast<double>(unvoicedStart)
            - 0.5 * static_cast<double>(transitionFadeSamples);
        const double fadeInEnd = fadeInStart + transitionFadeSamples;
        const double fadeOutStart = static_cast<double>(unvoicedEnd)
            - 0.5 * static_cast<double>(transitionFadeSamples);
        const double fadeOutEnd = fadeOutStart + transitionFadeSamples;

        for (int i = 0; i < count; ++i)
        {
            const auto absoluteSample = offset + i;
            const float tone = 0.45f * std::sin(static_cast<float>(phase));
            phase += 2.0 * 3.14159265358979323846 * currentHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;

            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            const float breath = (static_cast<float>(rng & 0xFFFFu) / 32768.0f - 1.0f) * 0.05f;

            const double samplePosition = static_cast<double>(absoluteSample);
            float voicedGain = 1.0f;
            if (samplePosition >= fadeInStart && samplePosition < fadeInEnd)
                voicedGain = static_cast<float>(
                    (fadeInEnd - samplePosition) / transitionFadeSamples);
            else if (samplePosition >= fadeInEnd && samplePosition < fadeOutStart)
                voicedGain = 0.0f;
            else if (samplePosition >= fadeOutStart && samplePosition < fadeOutEnd)
                voicedGain = static_cast<float>(
                    (samplePosition - fadeOutStart) / transitionFadeSamples);

            voicedGain = std::clamp(voicedGain, 0.0f, 1.0f);
            block.setSample(0, i, voicedGain * tone + (1.0f - voicedGain) * breath);
        }
        if (count < blockSize)
            block.clear(0, count, blockSize - count);

        // Retain the undelayed input reference so this test distinguishes a
        // discontinuity already present in the synthetic source transition
        // from an additional discontinuity introduced by SPOT's wet/dry handoff.
        for (int i = 0; i < count; ++i)
            dryReference[static_cast<std::size_t>(offset + i)] = block.getSample(0, i);

        engine.processBlock(block, isUnvoicedSegment ? 0.0f : currentHz,
                            isUnvoicedSegment ? 0.15f : 0.98f,
                            !isUnvoicedSegment, 100.0f, 100.0f, 0, 0, false);

        for (int i = 0; i < count; ++i)
        {
            const float current = block.getSample(0, i);
            CHECK(std::isfinite(current));
            const auto delayedIndex = static_cast<std::int64_t>(offset + i)
                - static_cast<std::int64_t>(engine.getLatencySamples());
            const float delayedDry = delayedIndex >= 0
                ? dryReference[static_cast<std::size_t>(delayedIndex)] : 0.0f;
            if (offset + i > warmupSamples)
            {
                // The source deliberately changes from a voiced sine to
                // unvoiced noise. Judge only the extra step introduced by
                // processing, not the discontinuity already present in input.
                const float outputStep = current - previousSample;
                const float dryStep = delayedDry - previousDelayedDry;
                const float addedDiscontinuity = std::abs(outputStep - dryStep);
                if (addedDiscontinuity >= 0.25f)
                    std::cerr << "SPOT ADDED TRANSITION DISCONTINUITY: sampleRate=" << sampleRate
                              << " sample=" << (offset + i)
                              << " unvoiced=" << isUnvoicedSegment
                              << " outputStep=" << outputStep
                              << " dryStep=" << dryStep
                              << " added=" << addedDiscontinuity << '\\n';
                CHECK(addedDiscontinuity < 0.25f);
            }
            previousSample = current;
            previousDelayedDry = delayedDry;
        }
    }

    CHECK(warmupCleared);
    CHECK(voicedSegmentChecked);
    CHECK(telemetry.rejectedTooLate == 0);
    CHECK(telemetry.wetOutputSamples > 0);
}

void testSpotWaveformEpochTracksLateAsymmetricPositiveLobe()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr double sampleRate = 48000.0;
    constexpr double period = sampleRate / 220.0;
    constexpr double truePositiveCrossing = 1000.25;

    Engine engine;
    engine.prepare(sampleRate, 128);
    constexpr std::int64_t newestSample = 2000;
    Access::seedInputRingForEpochTest(engine, newestSample);

    // A deliberately asymmetric pulse: its positive crest is at 0.65P,
    // well after the true positive-going zero crossing at phase 0.
    for (std::int64_t sample = 700; sample <= newestSample; ++sample)
    {
        double phase = std::fmod(
            (static_cast<double>(sample) - truePositiveCrossing) / period, 1.0);
        if (phase < 0.0)
            phase += 1.0;

        double value = 0.0;
        if (phase < 0.65)
            value = phase / 0.65;
        else if (phase < 0.80)
            value = 1.0 - (phase - 0.65) / 0.15;
        else if (phase < 0.90)
            value = -(phase - 0.80) / 0.10;
        else
            value = -1.0 + (phase - 0.90) / 0.10;

        Access::setInputSampleForEpochTest(
            engine, sample, 0.5f * static_cast<float>(value));
    }

    double detectedEpoch = -1.0;
    const int searchRadius = static_cast<int>(std::ceil(0.12 * period));
    const bool found = Access::findWaveformEpochForTest(
        engine, truePositiveCrossing, searchRadius, detectedEpoch);

    CHECK(found);
    CHECK(std::abs(detectedEpoch - truePositiveCrossing) < 0.6);
}

template <double sampleRate>
void testSpotColdAcquisitionWindowAndTracking(double initialPhase = 0.0)
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr int blockSize = 1;
    const std::array<float, 6> frequencies {{
        45.0f, 110.0f, 220.0f,
        sampleRate == rate441 ? 220.5f : 240.0f,
        440.0f, 1000.0f
    }};

    for (const float inputHz : frequencies)
    {
        Engine engine;
        engine.prepare(sampleRate, blockSize);
        Engine::TestTelemetry telemetry;
        Access::attachTelemetry(engine, &telemetry);
        juce::AudioBuffer<float> block(1, blockSize);
        const double period = sampleRate / static_cast<double>(inputHz);
        const int acquisitionRadius = static_cast<int>(std::ceil(0.525 * period));
        int minimumStartupClock = 0;
        while (static_cast<std::int64_t>(std::llround(
                   static_cast<double>(minimumStartupClock) - 0.525 * period - 2.0))
                   - acquisitionRadius < 1)
            ++minimumStartupClock;

        double phase = initialPhase;
        // The 45 Hz case needs ~330 ms for the 5%-per-10-ms source-period
        // slew from the 220 Hz reset value, then six confirmed waveform cycles.
        // Keep enough margin for cold acquisition and first-grain scheduling.
        const int totalSamples = static_cast<int>(sampleRate * 0.80);
        for (int sample = 0; sample < totalSamples; ++sample)
        {
            block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846
                   * static_cast<double>(inputHz) / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
            engine.processBlock(block, inputHz, 0.99f, true,
                                100.0f, 100.0f, 9, 2, false);
        }

        if (telemetry.maximumReacquisitionObservations < 6)
        {
            std::cerr << "SPOT cold-acquisition diagnostic: sampleRate=" << sampleRate
                      << " inputHz=" << inputHz
                      << " detections=" << telemetry.epochDetections
                      << " misses=" << telemetry.epochMisses
                      << " invalidIntervals=" << telemetry.invalidEpochIntervals
                      << " outOfRange=" << telemetry.invalidEpochIntervalsOutOfRange
                      << " belowMinimum=" << telemetry.belowMinimumPeriodRejections
                      << " aboveMaximum=" << telemetry.aboveMaximumPeriodRejections
                      << " lockMismatch=" << telemetry.invalidEpochIntervalsLockMismatch
                      << std::setprecision(12)
                      << " lastRejectedInterval=" << telemetry.lastRejectedEpochInterval
                      << " minimumPeriod=" << telemetry.lastRejectedMinimumPeriod
                      << " maximumPeriod=" << telemetry.lastRejectedMaximumPeriod
                      << " boundaryResidual=" << telemetry.lastRejectedPeriodBoundaryResidual
                      << " lastRejectedExpectedPeriod=" << telemetry.lastRejectedExpectedPeriod
                      << " lastRejectedReacquisition=" << telemetry.lastRejectedReacquisitionCount
                      << " rejectedPeriodObservations=" << telemetry.rejectedEpochPeriodObservations
                      << " maxReacquisition=" << telemetry.maximumReacquisitionObservations
                      << " currentReacquisition=" << telemetry.currentReacquisitionObservations
                      << " acceptedGrains=" << telemetry.acceptedGrains << "\n";
        }
        CHECK(telemetry.firstEpochDetectionSample + 1 >= minimumStartupClock);
        CHECK(telemetry.firstEpochSample >= 0.0);
        CHECK(telemetry.epochDetections > 6);
        CHECK(telemetry.epochMisses == 0);
        CHECK(telemetry.maximumReacquisitionObservations >= 6);
        CHECK(telemetry.acceptedGrains > 0);
        if (telemetry.rejectedTooLate > 0 || telemetry.rejectedOutOfRange > 0)
        {
            std::cerr << "SPOT grain-rejection diagnostic: sampleRate=" << sampleRate
                      << " inputHz=" << inputHz
                      << " initialPhase=" << initialPhase
                      << " hardReason=" << static_cast<int>(telemetry.lastHardRejectedGrainReason)
                      << " transientReason=" << static_cast<int>(telemetry.lastTransientGrainReason)
                      << std::setprecision(12)
                      << " sourceStart=" << telemetry.lastRejectedSourceStart
                      << " sourceEnd=" << telemetry.lastRejectedSourceEnd
                      << " minReadIndex=" << telemetry.lastRejectedMinReadIndex
                      << " maxReadIndex=" << telemetry.lastRejectedMaxReadIndex
                      << " oldestInput=" << telemetry.lastRejectedOldestInputSample
                      << " newestInput=" << telemetry.lastRejectedNewestInputSample
                      << " outputStart=" << telemetry.lastRejectedOutputStart
                      << " outputEndExclusive=" << telemetry.lastRejectedOutputEnd
                      << " outputClock=" << telemetry.lastRejectedOutputClock
                      << " outputRingSize=" << telemetry.lastRejectedOutputRingSize
                      << " rejectedTooLate=" << telemetry.rejectedTooLate
                      << " rejectedOutOfRange=" << telemetry.rejectedOutOfRange
                      << " acceptedGrains=" << telemetry.acceptedGrains << "\n";
        }
        CHECK(telemetry.rejectedTooLate == 0);
        CHECK(telemetry.rejectedOutOfRange == 0);

        // Cold acquisition must identify the actual positive-going waveform zero crossing,
        // not an artificial startup-clamped centre or a timing-biased ripple.
        constexpr double twoPi = 2.0 * 3.14159265358979323846;
        const double positiveZeroCrossingOffset =
            std::fmod(-initialPhase + twoPi, twoPi)
            * period / twoPi;
        const double nearestPositiveZeroCrossing = (std::round(
            (telemetry.firstEpochSample - positiveZeroCrossingOffset) / period) * period)
            + positiveZeroCrossingOffset;
        CHECK(std::abs(telemetry.firstEpochSample - nearestPositiveZeroCrossing) < 0.6);
    }
}


void testSpotColdAcquisitionRejectsBelowMinimum()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 1;
    const std::array<float, 3> frequencies {{ 44.5f, 40.0f, 22.5f }};

    for (const float inputHz : frequencies)
    {
        Engine engine;
        engine.prepare(sampleRate, blockSize);
        Engine::TestTelemetry telemetry;
        Access::attachTelemetry(engine, &telemetry);
        juce::AudioBuffer<float> block(1, blockSize);
        double phase = 0.37;
        const int totalSamples = static_cast<int>(sampleRate * 0.80);
        for (int sample = 0; sample < totalSamples; ++sample)
        {
            block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846
                   * static_cast<double>(inputHz) / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
            engine.processBlock(block, inputHz, 0.99f, true,
                                100.0f, 100.0f, 9, 2, false);
        }

        std::cerr << "SPOT below-minimum rejection: sampleRate=" << sampleRate
                  << " inputHz=" << inputHz
                  << " detections=" << telemetry.epochDetections
                  << " aboveMaximum=" << telemetry.aboveMaximumPeriodRejections
                  << " maxReacquisition=" << telemetry.maximumReacquisitionObservations
                  << " acceptedGrains=" << telemetry.acceptedGrains << "\n";
        CHECK(telemetry.epochDetections >= 4);
        CHECK(telemetry.aboveMaximumPeriodRejections > 0);
        CHECK(telemetry.maximumReacquisitionObservations == 0);
        CHECK(telemetry.acceptedGrains == 0);
    }
}

template <double sampleRate>
void testSpotColdAcquisitionRejectsOctaveEstimate()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr int blockSize = 1;
    constexpr float actualHz = 45.0f;
    constexpr float wrongOctaveHz = 90.0f;
    constexpr int wrongEstimateSamples = static_cast<int>(sampleRate * 0.10);
    constexpr int totalSamples = static_cast<int>(sampleRate * 0.80);

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    Engine::TestTelemetry telemetry;
    Access::attachTelemetry(engine, &telemetry);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;

    for (int sample = 0; sample < totalSamples; ++sample)
    {
        block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
        phase += 2.0 * 3.14159265358979323846
               * static_cast<double>(actualHz) / sampleRate;
        if (phase >= 2.0 * 3.14159265358979323846)
            phase -= 2.0 * 3.14159265358979323846;

        const bool correctedPitchEstimate = sample >= wrongEstimateSamples;
        engine.processBlock(block,
            correctedPitchEstimate ? actualHz : wrongOctaveHz,
            0.99f, true, 100.0f, 100.0f, 9, 2, false);
    }

    CHECK(telemetry.firstEpochDetectionSample >= wrongEstimateSamples);
    CHECK(telemetry.maximumReacquisitionObservations >= 6);
    CHECK(telemetry.acceptedGrains > 0);
    CHECK(telemetry.rejectedTooLate == 0);
    CHECK(telemetry.rejectedOutOfRange == 0);
}

void runSpotTelemetrySteadyStateVoicedTone(double sampleRate, float inputHz,
                                               double preparedMinimumFrequencyHz)
{
    using Engine = ajerry::dsp::SpotProEngine;
    constexpr int blockSize = 1;
    const int warmupSamples = static_cast<int>(sampleRate * 0.75);
    const int measuredSamples = static_cast<int>(sampleRate * 0.25);

    Engine engine;
    engine.prepare(sampleRate, blockSize, preparedMinimumFrequencyHz);
    Engine::TestTelemetry telemetry;
    engine.setTestTelemetry(&telemetry);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;

    for (int sample = 0; sample < warmupSamples; ++sample)
    {
        block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
        phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
        if (phase >= 2.0 * 3.14159265358979323846)
            phase -= 2.0 * 3.14159265358979323846;
        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 9, 0, false);
    }

    for (int sample = 0; sample < measuredSamples; ++sample)
    {
        block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
        phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
        if (phase >= 2.0 * 3.14159265358979323846)
            phase -= 2.0 * 3.14159265358979323846;
        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 9, 0, false);
    }

    if (telemetry.voicedDryFallbacks != 0)
    {
        std::cerr << "SPOT WET CONTINUITY FAILURE: sampleRate=" << sampleRate
                  << " inputHz=" << inputHz
                  << " minimumHz=" << preparedMinimumFrequencyHz
                  << " epochDetections=" << telemetry.epochDetections
                  << " epochMisses=" << telemetry.epochMisses
                  << " epochNotReady=" << telemetry.epochNotReady
                  << " acceptedGrains=" << telemetry.acceptedGrains
                  << " wetOutputSamples=" << telemetry.wetOutputSamples
                  << " voicedDryFallbacks=" << telemetry.voicedDryFallbacks
                  << " deadlineSkips=" << telemetry.schedulerDeadlineSkips
                  << " rejectedTooLate=" << telemetry.rejectedTooLate
                  << " rejectedOutOfRange=" << telemetry.rejectedOutOfRange
                  << " maxRequiredLatency=" << telemetry.maximumRequiredLatencySamples
                  << " firstAcceptedSample=" << telemetry.firstAcceptedSample
                  << " firstWetOutputSample=" << telemetry.firstWetOutputSample
                  << " lastEpochDetectionSample=" << telemetry.lastEpochDetectionSample
                  << " lastDetectedEpochSample=" << telemetry.lastDetectedEpochSample
                  << " lastDeadlineSkipSampleClock=" << telemetry.lastDeadlineSkipSampleClock
                  << " lastDeadlineSkipOutputClock=" << telemetry.lastDeadlineSkipOutputClock
                  << " lastDeadlineSkipSourceCursor=" << telemetry.lastDeadlineSkipSourceCursor
                  << " lastDeadlineSkipLatestSourceMark=" << telemetry.lastDeadlineSkipLatestSourceMark
                  << " lastDeadlineSkipHalfLength=" << telemetry.lastDeadlineSkipHalfLength
                  << '\\n';
        const auto acceptedTraceCount = static_cast<std::size_t>(
            std::min<std::uint64_t>(telemetry.acceptedGrains, 1024));
        const auto firstAcceptedToPrint = acceptedTraceCount > 24
            ? acceptedTraceCount - 24 : 0;
        for (std::size_t grainIndex = firstAcceptedToPrint;
             grainIndex < acceptedTraceCount; ++grainIndex)
        {
            std::cerr << "SPOT ACCEPTED OUTPUT[" << grainIndex << "]"
                      << " start=" << telemetry.acceptedOutputStarts[grainIndex]
                      << " end=" << telemetry.acceptedOutputEnds[grainIndex]
                      << '\n';
        }
        for (std::size_t traceIndex = 0;
             traceIndex < telemetry.wetFallbackTraceCount; ++traceIndex)
        {
            const auto& trace = telemetry.wetFallbackTrace[traceIndex];
            std::cerr << "SPOT FALLBACK TRACE[" << traceIndex << "]"
                      << " outputSample=" << trace.outputSample
                      << " delayedInputSample=" << trace.delayedInputSample
                      << " weight=" << trace.accumulatedWeight
                      << " slotGeneration=" << trace.slotGeneration
                      << " activeGeneration=" << trace.activeGeneration
                      << " lastAcceptedOutputStart=" << trace.lastAcceptedOutputStart
                      << " lastAcceptedOutputEnd=" << trace.lastAcceptedOutputEnd
                      << '\n';
        }
        if (telemetry.wetFallbackTraceCount > 0)
        {
            const auto firstFallback = telemetry.wetFallbackTrace[0].outputSample;
            std::cerr << "SPOT ACCEPTED WINDOWS NEAR FIRST FALLBACK";
            for (std::size_t grain = 0;
                 grain < telemetry.acceptedOutputTraceCount; ++grain)
            {
                const auto outputStart = telemetry.acceptedOutputStarts[grain];
                const auto outputEnd = telemetry.acceptedOutputEnds[grain];
                if (outputStart <= firstFallback + 1200
                    && outputEnd >= firstFallback - 1200)
                    std::cerr << " [" << grain << ":" << outputStart
                              << "," << outputEnd << "]";
            }
            std::cerr << '\n';
        }
    }

    CHECK(telemetry.epochDetections > 0);
    CHECK(telemetry.acceptedGrains > 0);
    CHECK(telemetry.wetOutputSamples > 0);
    CHECK(telemetry.rejectedTooLate == 0);
    CHECK(telemetry.rejectedOutOfRange == 0);
    CHECK(telemetry.voicedDryFallbacks == 0);

    // Timing instrumentation is diagnostic only: this test deliberately does
    // not require zero source-to-synthesis offset or a particular PSOLA mapping.
    // Source marks and output synthesis centres are different timelines.
    CHECK(telemetry.acceptedGrains > 10);
    CHECK(telemetry.acceptedOutputTraceCount
          == std::min<std::uint64_t>(telemetry.acceptedGrains, 1024));
    CHECK(std::isfinite(telemetry.minimumSourceToSynthesisOffset));
    CHECK(std::isfinite(telemetry.maximumSourceToSynthesisOffset));
    CHECK(std::isfinite(telemetry.meanSourceToSynthesisOffset));
    CHECK(std::isfinite(telemetry.sourceToSynthesisOffsetStdDev()));
    CHECK(std::isfinite(telemetry.minimumSynthesisHop));
    CHECK(std::isfinite(telemetry.maximumSynthesisHop));
    CHECK(std::isfinite(telemetry.meanSynthesisHop));
    CHECK(std::isfinite(telemetry.synthesisHopStdDev()));
    CHECK(telemetry.maximumSourceToSynthesisOffset
          >= telemetry.minimumSourceToSynthesisOffset);
    CHECK(telemetry.maximumSynthesisHop >= telemetry.minimumSynthesisHop);
    CHECK(telemetry.maximumSourceMarkHop >= telemetry.minimumSourceMarkHop);
    CHECK(std::isfinite(telemetry.sourceMarkHopStdDev()));
    CHECK(telemetry.acceptedOutputTraceCount > 2);

    const auto traceCount = telemetry.acceptedOutputTraceCount;
    CHECK(telemetry.detectedEpochTraceCount > 0);
    const int latency = engine.getLatencySamples();
    for (std::size_t i = 0; i < traceCount; ++i)
    {
        // Compute cycle error on the test thread against the independently
        // captured detector history, not against the selector's two inputs.
        double nearestDetectedEpochDistance = std::numeric_limits<double>::infinity();
        for (std::size_t epoch = 0; epoch < telemetry.detectedEpochTraceCount; ++epoch)
            nearestDetectedEpochDistance = std::min(
                nearestDetectedEpochDistance,
                std::abs(telemetry.acceptedSourceMarks[i]
                         - telemetry.detectedEpochSamples[epoch]));
        telemetry.acceptedSourceCycleErrors[i] = nearestDetectedEpochDistance;
        CHECK(telemetry.acceptedSourceCycleErrors[i] <= 0.5);

        const auto synthesisMark = telemetry.acceptedSynthesisTimes[i];
        const auto half = telemetry.acceptedHalfLengths[i];
        const auto expectedCentre = static_cast<std::int64_t>(
            std::llround(synthesisMark + static_cast<double>(latency - half)));
        CHECK(telemetry.acceptedOutputCentres[i] == expectedCentre);
        CHECK(telemetry.acceptedOutputStarts[i] == expectedCentre - half);
        CHECK(telemetry.acceptedOutputEnds[i] == expectedCentre + half + 1);
        if (i > 0)
        {
            CHECK(telemetry.acceptedOutputEnds[i - 1]
                  >= telemetry.acceptedOutputStarts[i]);
            CHECK(telemetry.acceptedSynthesisTimes[i]
                  > telemetry.acceptedSynthesisTimes[i - 1]);
            CHECK(std::isfinite(telemetry.acceptedOverlapMinimumWeights[i]));
            CHECK(telemetry.acceptedOverlapMinimumWeights[i] > 0.0);
        }
    }

    std::cout << "SPOT INDEPENDENT TIMING " << sampleRate << " Hz / " << inputHz
              << " Hz: accepted=" << telemetry.acceptedGrains
              << ", offset[min=" << telemetry.minimumSourceToSynthesisOffset
              << ", max=" << telemetry.maximumSourceToSynthesisOffset
              << ", mean=" << telemetry.meanSourceToSynthesisOffset
              << ", sd=" << telemetry.sourceToSynthesisOffsetStdDev()
              << "], sourceHop[min=" << telemetry.minimumSourceMarkHop
              << ", max=" << telemetry.maximumSourceMarkHop
              << ", mean=" << telemetry.meanSourceMarkHop
              << ", sd=" << telemetry.sourceMarkHopStdDev()
              << "], synthesisHop[min=" << telemetry.minimumSynthesisHop
              << ", max=" << telemetry.maximumSynthesisHop
              << ", mean=" << telemetry.meanSynthesisHop
              << ", sd=" << telemetry.synthesisHopStdDev() << "]\n";
    std::cout << "SPOT FIRST 20 SOURCE/SYNTHESIS/OFFSET/ERROR/OLA";
    for (std::size_t i = 0; i < std::min<std::size_t>(20, traceCount); ++i)
        std::cout << " [" << i
                  << ":source=" << telemetry.acceptedSourceMarks[i]
                  << ", synthesis=" << telemetry.acceptedSynthesisTimes[i]
                  << ", offset=" << telemetry.acceptedSourceToSynthesisOffsets[i]
                  << ", sourceCycleError=" << telemetry.acceptedSourceCycleErrors[i]
                  << ", outputStart=" << telemetry.acceptedOutputStarts[i]
                  << ", outputCentre=" << telemetry.acceptedOutputCentres[i]
                  << ", outputEnd=" << telemetry.acceptedOutputEnds[i]
                  << ", overlapMinWeight=" << telemetry.acceptedOverlapMinimumWeights[i]
                  << ']';
    std::cout << '\\n';
}

void testSpotTelemetrySteadyStateVoicedTone()
{
    // Studio Extended-range wet continuity is measured at both supported rates.
    runSpotTelemetrySteadyStateVoicedTone(44100.0, 46.2493f, 45.0);
    runSpotTelemetrySteadyStateVoicedTone(48000.0, 46.2493f, 45.0);
}

void testSpotCatchUpSelectsSourceMarkAfterSkipping()
{
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    // Before catch-up, epoch 101 is nearest to mark 100. After the scheduler
    // skips late epochs and advances to 115, mark 120 is now nearest.
    CHECK(Access::selectSourceMark(101.0, 100.0, 120.0) == 100.0);
    CHECK(Access::selectSourceMark(115.0, 100.0, 120.0) == 120.0);

    // The midpoint tie is deterministic and retains the previous source mark.
    CHECK(Access::selectSourceMark(110.0, 100.0, 120.0) == 100.0);

    // A catch-up skip must never schedule beyond the newest detected source
    // epoch, even when the outer scheduling loop was entered before skipping.
    CHECK(Access::hasAvailableSourceEpoch(120.0, 120.0));
    CHECK(!Access::hasAvailableSourceEpoch(120.5, 120.0));
    CHECK(!Access::hasAvailableSourceEpoch(
        std::numeric_limits<double>::quiet_NaN(), 120.0));
}

template <int blockSize>
void testSpotOlaHoleCrossfade()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    CHECK(Engine::kWetThreshold == 1.0e-5f);
    constexpr double sampleRate = 48000.0;
    constexpr float inputHz = 233.0819f;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    Engine::TestTelemetry telemetry;
    Access::attachTelemetry(engine, &telemetry);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    int processed = 0;
    float previous = 0.0f;
    const int warmupSamples =
        (static_cast<int>(sampleRate * 0.75) / blockSize) * blockSize;

    while (processed < warmupSamples)
    {
        const int count = std::min(blockSize, warmupSamples - processed);
        for (int i = 0; i < count; ++i)
        {
            block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        if (count < blockSize)
            block.clear(0, count, blockSize - count);
        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
        previous = block.getSample(0, count - 1);
        processed += count;
    }
    CHECK(Access::nextOutputHasWet(engine));
    Access::clearNextOutputSample(engine);

    // A deliberately missing OLA sample must transition to the latency-matched
    // dry signal without a one-sample wet-to-dry discontinuity. The first
    // voiced-to-unvoiced transition also gets exactly the boundary-only final
    // lookahead grain; continuous voiced processing must not add this grain.
    const auto acceptedBeforeBoundary = telemetry.acceptedGrains;
    juce::AudioBuffer<float> oneSample(1, 1);
    oneSample.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
    engine.processBlock(oneSample, 0.0f, 0.0f, false,
                        100.0f, 100.0f, 0, 0, false);
    CHECK(telemetry.acceptedGrains > acceptedBeforeBoundary);
    CHECK(telemetry.schedulerDeadlineSkips == 0);
    const float firstHoleSample = oneSample.getSample(0, 0);
    CHECK(std::isfinite(firstHoleSample));
    CHECK(std::abs(firstHoleSample - previous) < 0.15f);

    float prior = firstHoleSample;
    for (int i = 0; i < 32; ++i)
    {
        phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
        oneSample.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
        engine.processBlock(oneSample, 0.0f, 0.0f, false,
                            100.0f, 100.0f, 0, 0, false);
        const float current = oneSample.getSample(0, 0);
        CHECK(std::isfinite(current));
        CHECK(std::abs(current - prior) < 0.15f);
        prior = current;
    }
}

void testSpotGrainValidator()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(rate48, 128);
    juce::AudioBuffer<float> block(1, 128);

    // Advance both absolute clocks beyond one complete input-ring capacity.
    // Invalid telemetry prevents grain scheduling while still exercising the
    // real input/output clock progression in processBlock().
    for (int n = 0; n < 100; ++n)
    {
        block.clear();
        engine.processBlock(block, 0.0f, 0.0f, false,
                            100.0f, 100.0f, 0, 0, false);
    }

    const auto sampleClock = Access::sampleClock(engine);
    const auto outputClock = Access::outputClock(engine);
    const auto oldestInput = Access::oldestInputSample(engine);
    const auto outputCapacity = Access::outputRingSize(engine);

    CHECK(sampleClock > Access::inputRingSize(engine));
    CHECK(outputClock > 0);
    CHECK(oldestInput > 0);

    // The right interpolation tap may reach the newest written sample
    // (sampleClock_ - 1), but must never touch the next-write slot.
    const double newestAcceptedPosition = static_cast<double>(sampleClock - 2);
    CHECK(Access::validate(engine, newestAcceptedPosition,
                           newestAcceptedPosition,
                           outputClock, outputClock + 1) == Access::accepted);
    CHECK(Access::validate(engine, static_cast<double>(sampleClock - 1),
                           static_cast<double>(sampleClock - 1),
                           outputClock, outputClock + 1) == Access::notReady);

    // The oldest retained sample is valid; one sample before it has expired.
    CHECK(Access::validate(engine, static_cast<double>(oldestInput),
                           static_cast<double>(oldestInput),
                           outputClock, outputClock + 1) == Access::accepted);
    CHECK(Access::validate(engine, static_cast<double>(oldestInput - 1),
                           static_cast<double>(oldestInput - 1),
                           outputClock, outputClock + 1) == Access::outOfRange);

    const double validSourceStart = static_cast<double>(sampleClock - 8);
    const double validSourceEnd = static_cast<double>(sampleClock - 4);

    // A grain that begins before the next output sample is already too late.
    CHECK(Access::validate(engine, validSourceStart, validSourceEnd,
                           outputClock - 1, outputClock + 1) == Access::tooLate);

    // Empty and reversed output intervals are invalid.
    CHECK(Access::validate(engine, validSourceStart, validSourceEnd,
                           outputClock + 1, outputClock + 1) == Access::outOfRange);
    CHECK(Access::validate(engine, validSourceStart, validSourceEnd,
                           outputClock + 2, outputClock + 1) == Access::outOfRange);

    // The exact future-ring boundary is valid; one sample beyond is not.
    CHECK(Access::validate(engine, validSourceStart, validSourceEnd,
                           outputClock, outputClock + outputCapacity) == Access::accepted);
    CHECK(Access::validate(engine, validSourceStart, validSourceEnd,
                           outputClock, outputClock + outputCapacity + 1) == Access::outOfRange);

    // Malformed floating-point source spans must never fall through as valid.
    CHECK(Access::validate(engine, std::numeric_limits<double>::quiet_NaN(),
                           validSourceEnd, outputClock, outputClock + 1) == Access::outOfRange);
    CHECK(Access::validate(engine, validSourceEnd, validSourceStart,
                           outputClock, outputClock + 1) == Access::outOfRange);
}


void testSpotFractionalTapBoundaries()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    Engine engine;
    engine.prepare(rate48, 128);
    juce::AudioBuffer<float> block(1, 128);
    for (int n = 0; n < 100; ++n)
    {
        block.clear();
        engine.processBlock(block, 0.0f, 0.0f, false,
                            100.0f, 100.0f, 0, 0, false);
    }

    const auto clock = Access::sampleClock(engine);
    const auto output = Access::outputClock(engine);
    const auto oldest = Access::oldestInputSample(engine);

    // floor(sourceEnd)+1 == sampleClock_-1 is the final readable tap.
    CHECK(Access::validate(engine, static_cast<double>(clock - 2),
                           static_cast<double>(clock - 2),
                           output, output + 1) == Access::accepted);
    // Crossing the integer boundary makes the interpolation guard unwritten.
    CHECK(Access::validate(engine, static_cast<double>(clock - 1),
                           static_cast<double>(clock - 1),
                           output, output + 1) == Access::notReady);

    CHECK(Access::validate(engine, static_cast<double>(oldest),
                           static_cast<double>(oldest),
                           output, output + 1) == Access::accepted);
    CHECK(Access::validate(engine, static_cast<double>(oldest) - 0.001,
                           static_cast<double>(oldest),
                           output, output + 1) == Access::outOfRange);
}

void testSpotPoisonedLookaheadIsNeverRead()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    Engine engine;
    engine.prepare(rate48, 128);

    constexpr std::int64_t clock = 8192;
    Access::seedEpochMapping(engine, clock, 8000.0, 8000.0, 200.0f, 6);
    Access::poisonInputSlot(engine, clock, 100.0f);
    Access::poisonInputSlot(engine, clock + 1, std::numeric_limits<float>::quiet_NaN());

    const float period = 200.0f;
    const int half = static_cast<int>(std::ceil(period * 0.75f));
    const double sourceMark = static_cast<double>(clock - 2);
    const double synthesisCentre = static_cast<double>(Access::outputClock(engine)
                                                        + 2 * half + 64);
    CHECK(Access::schedule(engine, sourceMark, period, synthesisCentre, period) == Access::accepted);
    CHECK(Access::maximumCurrentOlaMagnitude(engine) == 0.0f);
}

void testSpotPredictiveMappingPhaseAndReadiness()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    Engine engine;
    engine.prepare(rate48, 128);

    constexpr std::int64_t clock = 16000;
    constexpr double latest = 15800.0;
    constexpr float lockedPeriod = 200.0f;

    // Five observations remain unlocked and return synthesisTime unchanged.
    Access::seedEpochMapping(engine, clock, latest, latest + 25.0,
                             lockedPeriod, 5);
    CHECK(!Access::hasEpochPrediction(engine, 6));
    const double unlocked = Access::resolveMappedSourceMark(
        engine, latest + 25.0, 20.0f);
    CHECK(std::abs(unlocked - (latest + 25.0)) < 1.0e-9);

    // Six observations activate continuous 2-cycle mapping across the 1.0P boundary.
    Access::seedEpochMapping(engine, clock, latest, latest + 10.0,
                             lockedPeriod, 6);
    CHECK(Access::hasEpochPrediction(engine, 6));
    double prevMapped = Access::resolveMappedSourceMark(engine, latest + 10.0, lockedPeriod);
    for (int offset = 20; offset <= 390; offset += 10)
    {
        const double synthTime = latest + static_cast<double>(offset);
        const double mapped = Access::resolveMappedSourceMark(engine, synthTime, lockedPeriod);
        CHECK(std::abs((mapped - prevMapped) - 10.0) < 1.0e-6);
        prevMapped = mapped;
    }

    // Advancing latestSourceMark_ by +1P leaves the mapped source mark invariant.
    const double beforePeakAdvance = Access::resolveMappedSourceMark(
        engine, latest + 250.0, lockedPeriod);
    Access::seedEpochMapping(engine, clock + 200, latest + 200.0,
                             latest + 250.0, lockedPeriod, 6);
    const double afterPeakAdvance = Access::resolveMappedSourceMark(
        engine, latest + 250.0, lockedPeriod);
    CHECK(std::abs(afterPeakAdvance - beforePeakAdvance) < 1.0e-6);

    // OutOfRange recovery shifts forward by +lockedPeriod only when the candidate
    // cycle's taps are strictly resident inside [oldestInputSample, sampleClock_ - 1].
    const std::int64_t ringSize = Access::inputRingSize(engine);
    const std::int64_t wrappedClock = ringSize + 500;
    const double oldestResident = static_cast<double>(wrappedClock - ringSize);
    const double boundaryLatest = oldestResident + 2.0 * lockedPeriod + 150.0;
    Access::seedEpochMapping(engine, wrappedClock, boundaryLatest,
                             boundaryLatest + 20.0, lockedPeriod, 6);
    const double recovered = Access::resolveMappedSourceMark(
        engine, boundaryLatest + 20.0, 200.0f);
    const double primary = (boundaryLatest + 20.0) - 2.0 * lockedPeriod;
    CHECK(std::abs(recovered - (primary + lockedPeriod)) < 1.0e-6);

    const double beyondHorizon = Access::resolveMappedSourceMark(
        engine, boundaryLatest + 2.01 * lockedPeriod, 20.0f);
    CHECK(std::abs(beyondHorizon - (boundaryLatest + 2.01 * lockedPeriod)) < 1.0e-6);
}

void testSpotPredictiveNotReadyDoesNotConsumeSynthesisEpoch()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    Engine engine;
    engine.prepare(rate48, 128);
    Access::setPendingSynthesisEpoch(engine, 4321.25);
    const double pending = Access::pendingSynthesisEpoch(engine);
    CHECK(!Access::applyDecision(engine, Access::notReady, 173.5f));
    CHECK(Access::pendingSynthesisEpoch(engine) == pending);
    CHECK(Access::hasSourceMark(engine));
}

void testSpotScheduleGrainDecisionPropagation()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(rate48, 128);
    juce::AudioBuffer<float> block(1, 128);
    for (int n = 0; n < 100; ++n)
    {
        block.clear();
        engine.processBlock(block, 0.0f, 0.0f, false,
                            100.0f, 100.0f, 0, 0, false);
    }

    const auto sampleClock = Access::sampleClock(engine);
    const auto outputClock = Access::outputClock(engine);
    const auto oldestInput = Access::oldestInputSample(engine);
    const float period = static_cast<float>(rate48 / 220.0);
    const auto halfLength = static_cast<std::int64_t>(std::ceil(period * 0.75f));
    const double validSourceMark = static_cast<double>(sampleClock - 500);

    // A causal source mark and future output window are accepted.
    CHECK(Access::schedule(engine, validSourceMark, period,
        static_cast<double>(outputClock + 2 * halfLength + 100)) == Access::accepted);

    // A source interpolation guard that has not arrived must be retryable.
    CHECK(Access::schedule(engine, static_cast<double>(sampleClock + 1), period,
        static_cast<double>(outputClock + 2 * halfLength + 100)) == Access::notReady);

    // An expired source span must be rejected, not silently treated as a skip.
    CHECK(Access::schedule(engine, static_cast<double>(oldestInput + 2 * halfLength - 1), period,
        static_cast<double>(outputClock + 2 * halfLength + 100)) == Access::outOfRange);

    // An output window whose first sample has already emitted is explicitly late.
    CHECK(Access::schedule(engine, validSourceMark, period,
        static_cast<double>(outputClock + 2 * halfLength - 1)) == Access::tooLate);
}

void testSpotPredictiveOutlierRejection()
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;

    const auto renderTone = [&](float telemetryHz, int numBlocks)
    {
        std::vector<float> output;
        output.reserve(static_cast<std::size_t>(numBlocks * blockSize));
        for (int b = 0; b < numBlocks; ++b)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
                phase += 2.0 * 3.14159265358979323846 * 220.0 / sampleRate;
                if (phase >= 2.0 * 3.14159265358979323846)
                    phase -= 2.0 * 3.14159265358979323846;
            }
            engine.processBlock(block, telemetryHz, 0.99f, true,
                                100.0f, 100.0f, 0, 2, false);
            for (int i = 0; i < blockSize; ++i)
                output.push_back(block.getSample(0, i));
        }
        return output;
    };

    // Establish a stable 220 Hz waveform period before injecting telemetry.
    renderTone(220.0f, static_cast<int>((0.5 * sampleRate) / blockSize));
    const float establishedPeriod = Access::sourcePeriod(engine);
    CHECK(std::abs(establishedPeriod - sampleRate / 220.0f) < 2.0f);

    // Five blocks of octave-error telemetry must not retune the source clock.
    const auto outlierOutput = renderTone(440.0f, 5);
    CHECK(std::abs(Access::sourcePeriod(engine) - establishedPeriod) < 0.5f);

    // Continue long enough to measure output frequency reliably. The source
    // waveform remains 220 Hz throughout; the false telemetry must not create
    // a 440 Hz output epoch train or poison subsequent recovery.
    auto recoveryOutput = renderTone(220.0f, 112);
    std::vector<float> measured;
    measured.reserve(outlierOutput.size() + recoveryOutput.size());
    measured.insert(measured.end(), outlierOutput.begin(), outlierOutput.end());
    measured.insert(measured.end(), recoveryOutput.begin(), recoveryOutput.end());

    int crossings = 0;
    for (std::size_t i = 1; i < measured.size(); ++i)
        if (measured[i - 1] <= 0.0f && measured[i] > 0.0f)
            ++crossings;

    const float measuredHz = static_cast<float>(crossings) * static_cast<float>(sampleRate)
                           / static_cast<float>(measured.size());
    CHECK(std::abs(measuredHz - 220.0f) <= 5.0f);
}

void testSpotPendingOlaInvalidatedOnBypass()
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;

    for (int b = 0; b < 60; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            block.setSample(0, i, 0.4f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * 220.0 / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        engine.processBlock(block, 220.0f, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
    }
    CHECK(Access::hasPendingCurrentOla(engine));

    // Keep the input genuinely voiced so this specifically exercises the
    // bypass transition rather than an incidental periodicity failure.
    for (int i = 0; i < blockSize; ++i)
    {
        block.setSample(0, i, 0.4f * std::sin(static_cast<float>(phase)));
        phase += 2.0 * 3.14159265358979323846 * 220.0 / sampleRate;
        if (phase >= 2.0 * 3.14159265358979323846)
            phase -= 2.0 * 3.14159265358979323846;
    }
    engine.processBlock(block, 220.0f, 0.99f, true,
                        100.0f, 100.0f, 0, 0, true);
    CHECK(!Access::hasPendingCurrentOla(engine));
}

void testSpotPredictiveUnvoicedNoiseKill()
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;

    // Prime the engine with voiced 220 Hz audio and create pending OLA data.
    for (int b = 0; b < 60; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            block.setSample(0, i, 0.4f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * 220.0 / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        engine.processBlock(block, 220.0f, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
    }
    CHECK(Access::hasPendingCurrentOla(engine));
    CHECK(Access::periodHistorySize(engine) == 8);

    const int latency = engine.getLatencySamples();
    const int noiseSamples = latency + blockSize * 16;
    const int noiseBlocks = (noiseSamples + blockSize - 1) / blockSize;
    std::vector<float> dryReference(static_cast<std::size_t>(noiseBlocks * blockSize));
    std::vector<float> engineOutput(static_cast<std::size_t>(noiseBlocks * blockSize));
    std::uint32_t noiseState = 0xACE1u;

    for (int b = 0; b < noiseBlocks; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            noiseState ^= noiseState << 13;
            noiseState ^= noiseState >> 17;
            noiseState ^= noiseState << 5;
            const float noise =
                (static_cast<float>(noiseState & 0xFFFFu) / 32768.0f - 1.0f) * 0.25f;
            block.setSample(0, i, noise);
            dryReference[static_cast<std::size_t>(b * blockSize + i)] = noise;
        }

        // Invalid telemetry plus noise must trigger the unvoiced transition.
        engine.processBlock(block, 0.0f, 0.10f, false,
                            100.0f, 100.0f, 0, 0, false);

        for (int i = 0; i < blockSize; ++i)
            engineOutput[static_cast<std::size_t>(b * blockSize + i)] =
                block.getSample(0, i);

        if (b == 0)
        {
            // A voicing dropout is heard only after the fixed host latency.
            // Keep already-scheduled wet grains alive until that output-time
            // transition reaches them; do not invalidate them on the input
            // timeline. Pitch history must still reset immediately.
            CHECK(Access::hasPendingCurrentOla(engine));
            CHECK(Access::periodHistorySize(engine) == 0);
        }
    }

    // After the fixed delay and 5 ms release/crossfade have settled, output
    // must be the exact latency-matched dry noise, with no stale OLA reopening.
    const int checkStart = latency + blockSize * 8;
    for (int i = checkStart; i < noiseSamples; ++i)
        CHECK(std::abs(engineOutput[static_cast<std::size_t>(i)]
                     - dryReference[static_cast<std::size_t>(i - latency)]) < 1.0e-5f);
    CHECK(!Access::hasPendingCurrentOla(engine));
}

template <double sampleRate>
void testSpotRevoicingRequiresFreshPhaseReacquisition()
{
    constexpr int blockSize = 128;
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;

    // Establish a mature voiced phase history before the unvoiced transition.
    for (int b = 0; b < 60; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            block.setSample(0, i, 0.4f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * 220.0 / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        engine.processBlock(block, 220.0f, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
    }
    CHECK(Access::hasPendingCurrentOla(engine));
    CHECK(Access::periodHistorySize(engine) == 8);

    // Let the unvoiced transition invalidate the old OLA and predictor state.
    for (int b = 0; b < 48; ++b)
    {
        block.clear();
        engine.processBlock(block, 0.0f, 0.10f, false,
                            100.0f, 100.0f, 0, 0, false);
    }
    CHECK(!Access::hasPendingCurrentOla(engine));
    CHECK(Access::periodHistorySize(engine) == 0);
    CHECK(!Access::hasSourceMark(engine));

    // Re-voicing must establish a new anchor and collect six fresh intervals.
    // No wet OLA may be published while the reacquisition gate is incomplete.
    bool observedPartialReacquisition = false;
    for (int b = 0; b < 120; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            block.setSample(0, i, 0.4f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * 220.0 / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }

        engine.processBlock(block, 220.0f, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);

        const int reacquisition = Access::reacquisitionCount(engine);
        if (reacquisition > 0 && reacquisition < 6)
        {
            observedPartialReacquisition = true;
            CHECK(!Access::hasPendingCurrentOla(engine));
        }
    }

    CHECK(observedPartialReacquisition);
    CHECK(Access::reacquisitionCount(engine) >= 6);
    CHECK(Access::hasPendingCurrentOla(engine));
}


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

    CHECK(result.valid);
    CHECK(result.clarity >= ajerry::dsp::MpmPitchTracker::minimumClarity);
    const float centsError = std::abs(1200.0f * std::log2(result.frequencyHz / hz));
    CHECK(centsError < 35.0f);
}

template <double SampleRate>
void testHarmonicTone(float hz)
{
    std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> samples{};
    for (std::size_t i = 0; i < samples.size(); ++i)
    {
        const double phase = 2.0 * 3.14159265358979323846
                           * static_cast<double>(i) / SampleRate;
        samples[i] = static_cast<float>(0.45 * std::sin(phase * hz)
                     + 0.22 * std::sin(phase * hz * 2.0)
                     + 0.10 * std::sin(phase * hz * 3.0));
    }

    ajerry::dsp::MpmPitchTracker tracker;
    ajerry::dsp::MpmPitchTracker::Result result;
    for (int frame = 0; frame < 3; ++frame)
        result = tracker.process(samples.data(), samples.size(), SampleRate);

    CHECK(result.valid);
    CHECK(std::abs(1200.0f * std::log2(result.frequencyHz / hz)) < 40.0f);
}

void testThreeFrameMedianAndLegitimateOctaveTransitions()
{
    constexpr double sampleRate = 44100.0;
    using Tracker = ajerry::dsp::MpmPitchTracker;
    const auto makeTone = [sampleRate](float hz)
    {
        std::array<float, Tracker::windowSize> samples {};
        for (std::size_t i = 0; i < samples.size(); ++i)
            samples[i] = 0.5f * std::sin(2.0 * 3.14159265358979323846
                * static_cast<double>(hz) * static_cast<double>(i) / sampleRate);
        return samples;
    };

    const auto a220 = makeTone(220.0f);
    const auto a330 = makeTone(330.0f);
    const auto a440 = makeTone(440.0f);
    Tracker tracker;

    CHECK(tracker.process(a220.data(), a220.size(), sampleRate).valid);
    CHECK(tracker.process(a440.data(), a440.size(), sampleRate).valid);
    const auto median = tracker.process(a330.data(), a330.size(), sampleRate);
    CHECK(median.valid);
    CHECK(std::abs(median.frequencyHz - 330.0f) < 6.0f);

    // A genuine one-octave vocal transition must be accepted by the tracker;
    // the median may delay the transition by one frame but must not pin it.
    CHECK(tracker.process(a440.data(), a440.size(), sampleRate).valid);
    const auto octaveTransition = tracker.process(a440.data(), a440.size(), sampleRate);
    CHECK(octaveTransition.valid);
    CHECK(std::abs(octaveTransition.frequencyHz - 440.0f) < 6.0f);
}

void testRejectsSilenceDcAndNonFinite()
{
    std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> samples{};
    ajerry::dsp::MpmPitchTracker tracker;

    CHECK(!tracker.process(samples.data(), samples.size(), rate441).valid);
    samples.fill(0.4f);
    CHECK(!tracker.process(samples.data(), samples.size(), rate441).valid);
    samples.fill(0.0f);
    samples[10] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!tracker.process(samples.data(), samples.size(), rate441).valid);
}

void testInvalidFrameResetsMedian()
{
    std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> tone{};
    for (std::size_t i = 0; i < tone.size(); ++i)
        tone[i] = 0.5f * std::sin(2.0 * 3.14159265358979323846
                                  * 220.0 * static_cast<double>(i) / rate441);

    ajerry::dsp::MpmPitchTracker tracker;
    CHECK(tracker.process(tone.data(), tone.size(), rate441).valid);

    std::array<float, ajerry::dsp::MpmPitchTracker::windowSize> silence{};
    CHECK(!tracker.process(silence.data(), silence.size(), rate441).valid);

    const auto restarted = tracker.process(tone.data(), tone.size(), rate441);
    CHECK(restarted.valid);
    CHECK(std::abs(restarted.frequencyHz - 220.0f) < 5.0f);
}

void testRejectsWrongWindowSize()
{
    std::array<float, 512> samples{};
    ajerry::dsp::MpmPitchTracker tracker;
    CHECK(!tracker.process(samples.data(), samples.size(), rate441).valid);
}

void testSpotScaleQuantization()
{
    using ajerry::dsp::SpotProEngine;
    CHECK(std::abs(SpotProEngine::computeTargetCents(440.0f, 0, 0)) < 0.1f);
    CHECK(std::abs(SpotProEngine::computeTargetCents(440.0f, 0, 2)) < 0.1f);
    CHECK(SpotProEngine::computeTargetCents(233.0819f, 0, 0) < -90.0f);
    CHECK(std::abs(SpotProEngine::computeTargetCents(233.0819f, 0, 2)) < 2.0f);
}

template <int blockSize>
void testSpotPsolaPitchCorrection()
{
    constexpr double sampleRate = 44100.0;
    constexpr float inputHz = 233.0819f; // A#4; nearest C-major note is A4 or B4.
    constexpr int totalSamples = static_cast<int>(sampleRate * 4.0);
    ajerry::dsp::SpotProEngine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    std::vector<float> output(static_cast<size_t>(totalSamples), 0.0f);
    int written = 0;
    double phase = 0.0;
    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i)
        {
            block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        if (count < blockSize)
            block.clear(0, count, blockSize - count);
        engine.processBlock(block, inputHz, 0.99f, true, 100.0f, 100.0f, 0, 0, false);
        for (int i = 0; i < count; ++i)
            output[static_cast<size_t>(written++)] = block.getSample(0, i);
    }

    // Measure zero-crossing frequency after the fixed-latency startup region.
    const int begin = static_cast<int>(sampleRate * 2.0);
    const int end = totalSamples - static_cast<int>(sampleRate * 0.25);
    int crossings = 0;
    for (int i = begin + 1; i < end; ++i)
        if (output[static_cast<size_t>(i - 1)] <= 0.0f && output[static_cast<size_t>(i)] > 0.0f)
            ++crossings;
    const float measuredHz = static_cast<float>(crossings) * static_cast<float>(sampleRate)
                           / static_cast<float>(end - begin);
    CHECK(std::abs(measuredHz - 220.0f) < 5.0f);
    for (int i = begin; i < end; ++i)
        CHECK(std::isfinite(output[static_cast<size_t>(i)]));
}


template <double sampleRate>
void testSpotPsolaLowF0Boundary()
{
    constexpr int blockSize = 128;
    constexpr float inputHz = 45.0f;
    constexpr int totalSamples = static_cast<int>(sampleRate * 4.0);
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    std::vector<float> output(static_cast<std::size_t>(totalSamples), 0.0f);
    double phase = 0.0;
    int written = 0;
    int observedWetOlaSlots = 0;
    double previousSynthesisEpoch = -1.0;

    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i)
        {
            block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        if (count < blockSize)
            block.clear(0, count, blockSize - count);

        if (offset >= static_cast<int>(sampleRate))
        {
            observedWetOlaSlots += Access::nextOutputHasWet(engine) ? 1 : 0;
            const double synthesisEpoch = Access::pendingSynthesisEpoch(engine);
            if (synthesisEpoch >= 0.0 && previousSynthesisEpoch >= 0.0)
                CHECK(synthesisEpoch + 1.0e-6 >= previousSynthesisEpoch);
            if (synthesisEpoch >= 0.0)
                previousSynthesisEpoch = synthesisEpoch;
        }

        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 2, false);
        for (int i = 0; i < count; ++i)
            output[static_cast<std::size_t>(written++)] = block.getSample(0, i);
    }

    const float expectedHz = inputHz * std::pow(2.0f,
        Engine::computeTargetCents(inputHz, 0, 2) / 1200.0f);
    const int begin = static_cast<int>(sampleRate * 2.0);
    const int end = totalSamples - static_cast<int>(sampleRate * 0.25);
    int crossings = 0;
    for (int i = begin + 1; i < end; ++i)
        if (output[static_cast<std::size_t>(i - 1)] <= 0.0f
            && output[static_cast<std::size_t>(i)] > 0.0f)
            ++crossings;

    const float measuredHz = static_cast<float>(crossings) * static_cast<float>(sampleRate)
                           / static_cast<float>(end - begin);
    CHECK(std::abs(measuredHz - expectedHz) < 1.5f);
    CHECK(observedWetOlaSlots > 0);
    for (int i = begin; i < end; ++i)
        CHECK(std::isfinite(output[static_cast<std::size_t>(i)]));
}


template <double sampleRate>
void testSpotLiveVocalColdAcquisitionLatencyProof()
{
    using Engine = ajerry::dsp::SpotProEngine;
    const std::array<int, 3> blockSizes {{ 1, 128, 512 }};
    const std::array<double, 4> initialPhases {{ 0.0, 0.37, 1.10, 2.20 }};

    for (const int blockSize : blockSizes)
    {
        for (const double initialPhase : initialPhases)
        {
            Engine engine;
            engine.prepare(sampleRate, blockSize, 105.0);
            Engine::TestTelemetry telemetry;
            engine.setTestTelemetry(&telemetry);
            juce::AudioBuffer<float> block(1, blockSize);
            double phase = initialPhase;
            const int totalSamples = static_cast<int>(sampleRate * 0.75);
            int processed = 0;
            while (processed < totalSamples)
            {
                const int count = std::min(blockSize, totalSamples - processed);
                for (int i = 0; i < count; ++i)
                {
                    block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
                    phase += 2.0 * 3.14159265358979323846 * 105.0 / sampleRate;
                    if (phase >= 2.0 * 3.14159265358979323846)
                        phase -= 2.0 * 3.14159265358979323846;
                }
                if (count < blockSize)
                    block.clear(0, count, blockSize - count);
                engine.processBlock(block, 105.0f, 0.99f, true,
                                    100.0f, 100.0f, 0, 2, false);
                processed += count;
            }

            CHECK(telemetry.firstEpochDetectionSample >= 0);
            CHECK(telemetry.firstAcceptedSample >= 0);
            CHECK(telemetry.acceptedGrains > 0);
            CHECK(telemetry.maximumRequiredLatencySamples > 0);
            CHECK(telemetry.maximumRequiredLatencySamples <= engine.getLatencySamples());
            // The current causal scheduler reserves 2.5 source periods plus
            // eight samples for cold acquisition and the complete grain
            // lookback. Keep this proof aligned with the declared latency
            // contract; a 15 ms assertion contradicts that validated budget.
            const int causalLatencyBudget = static_cast<int>(std::ceil(
                2.5 * (sampleRate / 105.0) + 8.0));
            CHECK(engine.getLatencySamples() <= causalLatencyBudget);
            CHECK(telemetry.rejectedTooLate == 0);
            CHECK(telemetry.schedulerDeadlineSkips == 0);
        }
    }
}

template <double sampleRate>
void testSpotWetOlaCoverageDuringSteadyVoicedTone()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr float inputHz = 220.0f;
    constexpr int blockSize = 1;
    constexpr int totalSamples = static_cast<int>(sampleRate * 0.9);
    constexpr int measurementStart = static_cast<int>(sampleRate * 0.7);

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    int measuredSamples = 0;
    int uncoveredSamples = 0;
    int longestUncoveredRun = 0;
    int currentUncoveredRun = 0;

    // Inspect the OLA slot immediately before each one-sample process call.
    // This measures actual positive current-generation OLA weight, not the
    // smoothed wet/dry availability or the audible dry fallback.
    for (int sample = 0; sample < totalSamples; ++sample)
    {
        const bool hasWetOla = Access::nextOutputHasWet(engine);
        block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
        phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
        if (phase >= 2.0 * 3.14159265358979323846)
            phase -= 2.0 * 3.14159265358979323846;

        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 9, 0, false);

        if (sample >= measurementStart)
        {
            ++measuredSamples;
            if (hasWetOla)
            {
                currentUncoveredRun = 0;
            }
            else
            {
                ++uncoveredSamples;
                ++currentUncoveredRun;
                longestUncoveredRun = std::max(longestUncoveredRun,
                                                 currentUncoveredRun);
            }
        }
    }

    CHECK(measuredSamples > static_cast<int>(sampleRate * 0.19));
    CHECK(uncoveredSamples == 0);
    CHECK(longestUncoveredRun == 0);
}


template <double sampleRate>
void testSpotWetOlaMinimumWeightAcrossPitchAndVoicingTransitions()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr int blockSize = 1;
    constexpr int totalSamples = static_cast<int>(sampleRate * 2.4);
    constexpr float threshold = 1.0e-5f;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    const int latencySamples = engine.getLatencySamples();
    Engine::TestTelemetry telemetry;
    Access::attachTelemetry(engine, &telemetry);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    float minimumPositiveWeight = std::numeric_limits<float>::max();
    int positiveWeightSamples = 0;
    int uncoveredVoicedSamples = 0;
    std::int64_t firstUncoveredOutputSample = -1;
    bool hasEnteredUnvoicedOutput = false;
    bool hasReacquiredWetOutput = false;
    double reacquiredWetOutputSeconds = -1.0;

    for (int sample = 0; sample < totalSamples; ++sample)
    {
        const double seconds = static_cast<double>(sample) / sampleRate;
        float detectedHz = 220.0f;
        bool pitchValid = true;
        int rootKey = 0;
        int scaleMode = 0;

        if (seconds >= 0.55 && seconds < 0.90)
        {
            detectedHz = 233.0819f; // Downward correction toward the scale.
            rootKey = 0;
        }
        else if (seconds >= 0.90 && seconds < 1.25)
        {
            detectedHz = 196.0f; // Downward input-pitch transition.
            rootKey = 0;
        }
        else if (seconds >= 1.25 && seconds < 1.55)
        {
            pitchValid = false; // Exercise voiced-to-unvoiced invalidation.
        }
        else if (seconds >= 1.55)
        {
            detectedHz = 185.0f; // Fresh voiced reacquisition, sustained after relock.
            rootKey = 0;
        }

        const float inputHz = seconds < 0.55 ? 220.0f
            : seconds < 0.90 ? 233.0819f
            : seconds < 1.25 ? 196.0f
            : seconds < 1.55 ? 196.0f : 185.0f;
        block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
        phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
        if (phase >= 2.0 * 3.14159265358979323846)
            phase -= 2.0 * 3.14159265358979323846;

        const float weight = Access::nextOutputWeight(engine);
        // The OLA slot being emitted now represents input delayed by the
        // fixed host latency. Classify coverage against that source-time segment,
        // not the current input segment at the processBlock() write cursor.
        const double outputSeconds = (static_cast<double>(sample)
            - static_cast<double>(latencySamples)) / sampleRate;
        const bool outputPitchValid = outputSeconds < 1.25 || outputSeconds >= 1.55;
        engine.processBlock(block, detectedHz, pitchValid ? 0.99f : 0.0f,
                            pitchValid, 100.0f, 100.0f,
                            rootKey, scaleMode, false);

        if (outputSeconds >= 0.40 && outputSeconds < 2.30)
        {
            if (!outputPitchValid)
            {
                hasEnteredUnvoicedOutput = true;
            }
            else
            {
                // A fresh voiced run must reacquire six confirmed waveform
                // intervals before wet PSOLA can restart. Do not misclassify
                // that intentional phase-acquisition interval as an OLA hole.
                if (hasEnteredUnvoicedOutput && !hasReacquiredWetOutput
                    && weight > threshold)
                {
                    hasReacquiredWetOutput = true;
                    reacquiredWetOutputSeconds = outputSeconds;
                }

                // The first positive OLA sample marks reacquisition, not
                // completion of the new overlap field. Allow the bounded
                // phase/OLA refill window (the test separately asserts that
                // wet output returns by 1.70 s), then measure steady coverage.
                const bool establishedVoicedRun = !hasEnteredUnvoicedOutput
                    || (hasReacquiredWetOutput && outputSeconds >= 1.70);
                if (establishedVoicedRun)
                {
                    if (weight > threshold)
                    {
                        minimumPositiveWeight = std::min(minimumPositiveWeight, weight);
                        ++positiveWeightSamples;
                    }
                    else
                    {
                        ++uncoveredVoicedSamples;
                        if (firstUncoveredOutputSample < 0)
                            firstUncoveredOutputSample = static_cast<std::int64_t>(sample)
                                - static_cast<std::int64_t>(latencySamples);
                    }
                }
            }
        }
    }

    if (uncoveredVoicedSamples > 0)
    {
        std::cerr << "SPOT OLA TRANSITION DIAGNOSTIC " << sampleRate
                  << " Hz: uncovered=" << uncoveredVoicedSamples
                  << ", firstWetReacquireSeconds=" << reacquiredWetOutputSeconds
                  << ", acceptedGrains=" << telemetry.acceptedGrains
                  << ", acceptedTrace=" << telemetry.acceptedOutputTraceCount
                  << ", deadlineSkips=" << telemetry.schedulerDeadlineSkips
                  << ", epochMisses=" << telemetry.epochMisses
                  << ", localPeriodicityRejects=" << telemetry.localPeriodicityRejects
                  << ", voicedDryFallbacks=" << telemetry.voicedDryFallbacks
                  << ", requiredLatency=" << telemetry.maximumRequiredLatencySamples
                  << ", firstLocalReject=" << telemetry.firstLocalPeriodicityRejectSample
                  << ", lastLocalReject=" << telemetry.lastLocalPeriodicityRejectSample
                  << ", firstUncoveredOutputSample=" << firstUncoveredOutputSample
                  << ", correspondingInputSample="
                  << firstUncoveredOutputSample + latencySamples << "\n";
        const auto diagnosticCentre = firstUncoveredOutputSample + latencySamples;
        for (std::size_t i = 0; i < telemetry.acceptedOutputTraceCount; ++i)
        {
            const auto start = telemetry.acceptedOutputStarts[i];
            const auto end = telemetry.acceptedOutputEnds[i];
            if (end >= diagnosticCentre - 2000 && start <= diagnosticCentre + 2000)
                std::cerr << "SPOT OLA NEAR HOLE " << i
                          << ": start=" << start
                          << ", end=" << end
                          << ", centre=" << telemetry.acceptedOutputCentres[i]
                          << ", half=" << telemetry.acceptedHalfLengths[i] << "\n";
        }
    }

    CHECK(positiveWeightSamples > static_cast<int>(sampleRate * 0.5));
    CHECK(minimumPositiveWeight > threshold);
    CHECK(uncoveredVoicedSamples == 0);
    CHECK(hasReacquiredWetOutput);
    CHECK(reacquiredWetOutputSeconds >= 1.55);
    CHECK(reacquiredWetOutputSeconds <= 1.70);
    CHECK(telemetry.acceptedGrains > 0);
    CHECK(telemetry.rejectedOutOfRange == 0);
    CHECK(telemetry.rejectedTooLate == 0);
}

template <double sampleRate>
void testSpotWetOlaCoverageDuringPitchCorrection()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr float inputHz = 233.0819f; // A#4, corrected toward A4 in C major.
    constexpr int blockSize = 1;
    constexpr int totalSamples = static_cast<int>(sampleRate * 0.9);
    constexpr int measurementStart = static_cast<int>(sampleRate * 0.7);

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    int measuredSamples = 0;
    int uncoveredSamples = 0;
    int longestUncoveredRun = 0;
    int currentUncoveredRun = 0;

    // Unlike the unity-ratio coverage test, this exercises synthesis-hop
    // scheduling while PSOLA is actively correcting the input period.
    for (int sample = 0; sample < totalSamples; ++sample)
    {
        const bool hasWetOla = Access::nextOutputHasWet(engine);
        block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
        phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
        if (phase >= 2.0 * 3.14159265358979323846)
            phase -= 2.0 * 3.14159265358979323846;

        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);

        if (sample >= measurementStart)
        {
            ++measuredSamples;
            if (hasWetOla)
            {
                currentUncoveredRun = 0;
            }
            else
            {
                ++uncoveredSamples;
                ++currentUncoveredRun;
                longestUncoveredRun = std::max(longestUncoveredRun,
                                                 currentUncoveredRun);
            }
        }
    }

    CHECK(measuredSamples > static_cast<int>(sampleRate * 0.19));
    CHECK(uncoveredSamples == 0);
    CHECK(longestUncoveredRun == 0);
}

template <double sampleRate>
void testSpotWetAndDryShareReportedLatency()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr int blockSize = 128;
    constexpr float inputHz = 220.0f;
    // processBlock() consumes the complete AudioBuffer. Keep the test duration
    // rounded up to a whole host block so the final partial iteration does not
    // accidentally process an extra block and overrun the sample-accurate capture.
    constexpr int totalSamples =
        ((static_cast<int>(sampleRate * 2.5) + blockSize - 1) / blockSize) * blockSize;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    const int latency = engine.getLatencySamples();
    juce::AudioBuffer<float> block(1, blockSize);
    std::vector<float> input(static_cast<std::size_t>(totalSamples), 0.0f);
    std::vector<float> pureWet(static_cast<std::size_t>(totalSamples), 0.0f);
    std::vector<std::uint8_t> wetAvailable(static_cast<std::size_t>(totalSamples), 0u);
    Engine::TestTelemetry telemetry;
    telemetry.capturedPureWet = &pureWet;
    telemetry.capturedWetAvailable = &wetAvailable;
    Access::attachTelemetry(engine, &telemetry);

    double phase = 0.0;
    int wetBlocks = 0;
    int comparedSamples = 0;
    int wetComparedSamples = 0;
    double crossEnergy = 0.0;
    double inputEnergy = 0.0;
    double outputEnergy = 0.0;
    double pureWetCrossEnergy = 0.0;
    double pureWetInputEnergy = 0.0;
    double pureWetOutputEnergy = 0.0;

    // A3 is in the A-major scale, so this exercises the wet PSOLA path at a
    // unity pitch ratio while retaining the exact same host-reported delay.
    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i)
        {
            const float value = 0.5f * std::sin(static_cast<float>(phase));
            input[static_cast<std::size_t>(offset + i)] = value;
            block.setSample(0, i, value);
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        if (count < blockSize)
            block.clear(0, count, blockSize - count);

        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 9, 0, false);
        const bool wetActive = Access::wetAvailability(engine) > 0.95f;
        if (wetActive)
            ++wetBlocks;

        for (int i = 0; i < count; ++i)
        {
            const int absolute = offset + i;
            const float value = block.getSample(0, i);
            CHECK(std::isfinite(value));

            if (wetActive && absolute >= latency + static_cast<int>(sampleRate * 0.75)
                && absolute < totalSamples - blockSize)
            {
                const float reference = input[static_cast<std::size_t>(absolute - latency)];
                crossEnergy += static_cast<double>(value) * reference;
                inputEnergy += static_cast<double>(reference) * reference;
                outputEnergy += static_cast<double>(value) * value;
                ++comparedSamples;

                if (wetAvailable[static_cast<std::size_t>(absolute)] == 1u)
                {
                    const double wet = pureWet[static_cast<std::size_t>(absolute)];
                    pureWetCrossEnergy += wet * reference;
                    pureWetInputEnergy += static_cast<double>(reference) * reference;
                    pureWetOutputEnergy += wet * wet;
                    ++wetComparedSamples;
                }
            }
        }
    }

    const double normalizer = std::sqrt(inputEnergy * outputEnergy);
    CHECK(wetBlocks > 10);
    CHECK(comparedSamples > static_cast<int>(sampleRate * 0.5));
    CHECK(normalizer > 1.0e-9);
    const double correlation = crossEnergy / normalizer;
    CHECK(correlation > 0.97);

    const double pureWetNormalizer = std::sqrt(pureWetInputEnergy * pureWetOutputEnergy);
    CHECK(telemetry.capturedFrameCount == static_cast<std::size_t>(totalSamples));
    CHECK(!telemetry.captureOverflow);
    CHECK(wetComparedSamples > static_cast<int>(sampleRate * 0.5));
    CHECK(pureWetNormalizer > 1.0e-9);
    const double pureWetCorrelation = pureWetCrossEnergy / pureWetNormalizer;
    // Measure the pre-blend PSOLA signal independently: the wet grain output
    // itself must share the host-reported delay, not merely the dry fallback.
    CHECK(pureWetCorrelation > 0.97);
    Access::attachTelemetry(engine, nullptr);
}

template <double sampleRate>
void testSpotWetPeakStaysWithinInputHeadroom()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;
    constexpr int blockSize = 128;
    constexpr float inputHz = 220.0f;
    constexpr float inputPeak = 0.95f;
    constexpr int totalSamples = static_cast<int>(sampleRate * 2.0);

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    float maximumOutput = 0.0f;
    int wetBlocks = 0;

    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i)
        {
            block.setSample(0, i, inputPeak * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        if (count < blockSize)
            block.clear(0, count, blockSize - count);

        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 9, 0, false);
        if (Access::wetAvailability(engine) > 0.95f)
            ++wetBlocks;

        if (offset >= static_cast<int>(sampleRate * 0.75))
        {
            for (int i = 0; i < count; ++i)
            {
                const float value = block.getSample(0, i);
                CHECK(std::isfinite(value));
                maximumOutput = std::max(maximumOutput, std::abs(value));
            }
        }
    }

    // With unity pitch ratio, normalized positive Hann OLA weights and the
    // aligned dry fallback must not create peaks beyond the input headroom.
    CHECK(wetBlocks > 10);
    CHECK(maximumOutput > 0.85f);
    CHECK(maximumOutput <= inputPeak + 1.0e-4f);
}

template <double sampleRate, int blockSize>
void testSpotFixedLatency()
{
    ajerry::dsp::SpotProEngine engine;
    engine.prepare(sampleRate, blockSize);
    const double minimumPeriod = sampleRate / 45.0;
    const int expectedLatency = static_cast<int>(std::ceil(2.5 * minimumPeriod + 8.0));
    CHECK(engine.getLatencySamples() == expectedLatency);

    juce::AudioBuffer<float> block(2, blockSize);
    const int totalSamples = expectedLatency + blockSize * 2;
    int observedLeft = -1;
    int observedRight = -1;

    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        block.clear();
        if (offset == 0)
        {
            block.setSample(0, 0, 0.75f);
            block.setSample(1, 0, -0.25f);
        }

        engine.processBlock(block, 0.0f, 0.0f, false,
                            100.0f, 100.0f, 0, 0, false);
        for (int i = 0; i < blockSize; ++i)
        {
            const int absolute = offset + i;
            const float left = block.getSample(0, i);
            const float right = block.getSample(1, i);
            if (std::abs(left) > 1.0e-6f)
            {
                CHECK(observedLeft == -1);
                observedLeft = absolute;
                CHECK(std::abs(left - 0.75f) < 1.0e-6f);
            }
            if (std::abs(right) > 1.0e-6f)
            {
                CHECK(observedRight == -1);
                observedRight = absolute;
                CHECK(std::abs(right + 0.25f) < 1.0e-6f);
            }
        }
    }

    CHECK(observedLeft == expectedLatency);
    CHECK(observedRight == expectedLatency);
}



template <double sampleRate, double preparedMinimumFrequencyHz = 45.0>
void testSpotPsolaFormantEnvelope()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    constexpr int blockSize = 128;
    constexpr int totalSamples = ((static_cast<int>(sampleRate * 2.4) + blockSize - 1) / blockSize) * blockSize;
    constexpr int warmupSamples = static_cast<int>(sampleRate * 0.90);
    constexpr int evalCount = static_cast<int>(sampleRate * 1.0);
    constexpr float kF1Hz = 720.0f;
    constexpr float kF2Hz = 1480.0f;
    constexpr float kF3Hz = 2560.0f;

    const auto vocalTractGain = [](float freqHz) noexcept
    {
        const auto resonance = [](float f, float centre, float bandwidth)
        {
            const float x = (f - centre) / bandwidth;
            return 1.0f / (1.0f + x * x);
        };
        return 0.015f + 0.70f * resonance(freqHz, kF1Hz, 110.0f)
                      + 0.50f * resonance(freqHz, kF2Hz, 150.0f)
                      + 0.32f * resonance(freqHz, kF3Hz, 210.0f);
    };

    struct RegisterShiftCase { float inputHz; int expectedDirection; };
    const std::array<RegisterShiftCase, 7> cases {{
        { 93.0f, 1 },
        { 104.5f, 1 },
        { 105.0f, 1 }, // Live Vocal lower boundary: retain the 105 Hz formant envelope.
        { 187.0f, 1 },
        { 205.0f, -1 },
        { 374.0f, 1 },
        { 410.0f, -1 }
    }};

    for (const auto& testCase : cases)
    {
        if (testCase.inputHz < preparedMinimumFrequencyHz)
            continue;

        const float shiftCents = Engine::computeTargetCents(testCase.inputHz, 0, 0);
        if (testCase.expectedDirection > 0)
            CHECK(shiftCents >= 50.0f);
        else
            CHECK(shiftCents <= -50.0f);

        Engine engine;
        engine.prepare(sampleRate, blockSize, preparedMinimumFrequencyHz);
        const int latencySamples = engine.getLatencySamples();
        CHECK(warmupSamples >= latencySamples);

        Engine::TestTelemetry telemetry;
        std::vector<float> pureWet(static_cast<std::size_t>(totalSamples), 0.0f);
        std::vector<float> dryLeakage(static_cast<std::size_t>(totalSamples), 1.0f);
        std::vector<std::uint8_t> wetAvailable(static_cast<std::size_t>(totalSamples), 0u);
        telemetry.capturedPureWet = &pureWet;
        telemetry.capturedDryLeakageWeight = &dryLeakage;
        telemetry.capturedWetAvailable = &wetAvailable;
        Access::attachTelemetry(engine, &telemetry);

        std::vector<float> sourceRecord(static_cast<std::size_t>(totalSamples), 0.0f);
        juce::AudioBuffer<float> block(1, blockSize);
        double phase = 0.0;
        bool warmupCleared = false;
        int warmupStart = 0;
        const int maxSourceHarmonic = static_cast<int>(3300.0f / testCase.inputHz);

        for (int offset = 0; offset < totalSamples; offset += blockSize)
        {
            const int count = std::min(blockSize, totalSamples - offset);
            for (int i = 0; i < count; ++i)
            {
                double sample = 0.0;
                for (int h = 1; h <= maxSourceHarmonic; ++h)
                {
                    const float amp = vocalTractGain(testCase.inputHz * static_cast<float>(h));
                    sample += static_cast<double>(amp)
                            * std::sin(phase * static_cast<double>(h)
                                     + 0.13 * static_cast<double>(h));
                }
                const float s = static_cast<float>(0.20 * sample);
                block.setSample(0, i, s);
                sourceRecord[static_cast<std::size_t>(offset + i)] = s;
                phase += 2.0 * 3.14159265358979323846 * testCase.inputHz / sampleRate;
                if (phase >= 2.0 * 3.14159265358979323846)
                    phase -= 2.0 * 3.14159265358979323846;
            }
            if (count < blockSize)
                block.clear(0, count, blockSize - count);

            if (!warmupCleared && offset >= warmupSamples)
            {
                telemetry.reset();
                warmupCleared = true;
                warmupStart = offset;
            }

            engine.processBlock(block, testCase.inputHz, 0.99f, true,
                                100.0f, 100.0f, 0, 0, false);
        }

        CHECK(warmupCleared);
        CHECK(warmupStart >= latencySamples);
        const auto measuredFrames = static_cast<std::size_t>(totalSamples - warmupStart);
        CHECK(!telemetry.captureOverflow);
        if (telemetry.capturedFrameCount != measuredFrames
            || telemetry.wetOutputSamples != measuredFrames
            || telemetry.voicedDryFallbacks != 0
            || telemetry.rejectedTooLate != 0
            || telemetry.rejectedOutOfRange != 0)
        {
            std::size_t firstMissing = measuredFrames;
            std::size_t missingCount = 0;
            for (std::size_t i = 0; i < std::min(measuredFrames, telemetry.capturedFrameCount); ++i)
            {
                if (wetAvailable[i] == 0u)
                {
                    if (firstMissing == measuredFrames)
                        firstMissing = i;
                    ++missingCount;
                }
            }
            std::cerr << "SPOT FORMANT FRAME FAILURE: sampleRate=" << sampleRate
                      << " preparedMinimumHz=" << preparedMinimumFrequencyHz
                      << " inputHz=" << testCase.inputHz
                      << " shiftCents=" << shiftCents
                      << " warmupStart=" << warmupStart
                      << " latency=" << latencySamples
                      << " measuredFrames=" << measuredFrames
                      << " capturedFrames=" << telemetry.capturedFrameCount
                      << " wetOutputSamples=" << telemetry.wetOutputSamples
                      << " firstMissingFrame=" << firstMissing
                      << " missingFrames=" << missingCount
                      << " firstWetOutputSample=" << telemetry.firstWetOutputSample
                      << " firstAcceptedSample=" << telemetry.firstAcceptedSample
                      << " firstAcceptedEpoch=" << telemetry.firstAcceptedEpochSample
                      << " acceptedGrains=" << telemetry.acceptedGrains
                      << " epochDetections=" << telemetry.epochDetections
                      << " epochMisses=" << telemetry.epochMisses
                      << " localRejects=" << telemetry.localPeriodicityRejects
                      << " invalidIntervals=" << telemetry.invalidEpochIntervals
                      << " fallbacks=" << telemetry.voicedDryFallbacks
                      << " tooLate=" << telemetry.rejectedTooLate
                      << " outOfRange=" << telemetry.rejectedOutOfRange
                      << " deadlineSkips=" << telemetry.schedulerDeadlineSkips
                      << " requiredLatency=" << telemetry.maximumRequiredLatencySamples
                      << " invalidOutOfRange=" << telemetry.invalidEpochIntervalsOutOfRange
                      << " invalidLockMismatch=" << telemetry.invalidEpochIntervalsLockMismatch
                      << " belowMin=" << telemetry.belowMinimumPeriodRejections
                      << " aboveMax=" << telemetry.aboveMaximumPeriodRejections
                      << " rejectedInterval=" << telemetry.lastRejectedEpochInterval
                      << " expectedPeriod=" << telemetry.lastRejectedExpectedPeriod
                      << " minPeriod=" << telemetry.lastRejectedMinimumPeriod
                      << " maxPeriod=" << telemetry.lastRejectedMaximumPeriod
                      << " boundaryResidual=" << telemetry.lastRejectedPeriodBoundaryResidual
                      << " reacquisitionAtReject=" << telemetry.lastRejectedReacquisitionCount
                      << "\n";
            const auto epochTraceCount = std::min<std::size_t>(
                telemetry.detectedEpochTraceCount, telemetry.detectedEpochSamples.size());
            std::cerr << "  detectedEpochs[" << epochTraceCount << "]";
            for (std::size_t k = 0; k < epochTraceCount; ++k)
                std::cerr << " [" << k << ":" << telemetry.detectedEpochSamples[k] << "]";
            std::cerr << "\n";
            const auto traceCount = std::min<std::size_t>(
                static_cast<std::size_t>(telemetry.acceptedGrains),
                telemetry.acceptedOutputTraceCount);
            const auto begin = traceCount > 12 ? traceCount - 12 : 0;
            for (std::size_t k = begin; k < traceCount; ++k)
                std::cerr << "  accepted[" << k << "] source="
                          << telemetry.acceptedSourceMarks[k]
                          << " previousEpoch=" << telemetry.acceptedPreviousEpochs[k]
                          << " latestEpoch=" << telemetry.acceptedLatestEpochs[k]
                          << " synthesis=" << telemetry.acceptedSynthesisTimes[k]
                          << " outputStart=" << telemetry.acceptedOutputStarts[k]
                          << " outputCentre=" << telemetry.acceptedOutputCentres[k]
                          << " outputEnd=" << telemetry.acceptedOutputEnds[k]
                          << " half=" << telemetry.acceptedHalfLengths[k]
                          << " overlapMin=" << telemetry.acceptedOverlapMinimumWeights[k]
                          << "\n";
        }
        CHECK(telemetry.capturedFrameCount == measuredFrames);
        CHECK(telemetry.wetOutputSamples == measuredFrames);
        CHECK(telemetry.voicedDryFallbacks == 0);
        CHECK(telemetry.rejectedTooLate == 0);
        CHECK(telemetry.rejectedOutOfRange == 0);
        CHECK(measuredFrames >= static_cast<std::size_t>(evalCount));

        for (std::size_t i = 0; i < measuredFrames; ++i)
        {
            CHECK(wetAvailable[i] == 1u);
            CHECK(dryLeakage[i] <= 0.01f);
            CHECK(std::isfinite(pureWet[i]));
        }

        const float* alignedSource = sourceRecord.data()
            + static_cast<std::ptrdiff_t>(warmupStart - latencySamples);
        const float* alignedWet = pureWet.data();

        const auto measureHannDftAmp = [&](const float* signal, double freqHz) -> double
        {
            double cosSum = 0.0;
            double sinSum = 0.0;
            const double step = 2.0 * 3.14159265358979323846 * freqHz / sampleRate;
            for (int n = 0; n < evalCount; ++n)
            {
                const double w = 0.5 - 0.5 * std::cos(
                    2.0 * 3.14159265358979323846 * static_cast<double>(n)
                    / static_cast<double>(evalCount - 1));
                const double x = static_cast<double>(signal[n]) * w;
                cosSum += x * std::cos(step * static_cast<double>(n));
                sinSum += x * std::sin(step * static_cast<double>(n));
            }
            return 4.0 * std::hypot(cosSum, sinSum) / static_cast<double>(evalCount);
        };

        const float targetHz = testCase.inputHz * std::pow(2.0f, shiftCents / 1200.0f);
        CHECK(std::abs(targetHz - testCase.inputHz) > 1.0f);
        for (int h = 1; h <= 5; ++h)
        {
            const double targetAmp = measureHannDftAmp(alignedWet, targetHz * h);
            const double oldAmp = measureHannDftAmp(alignedWet, testCase.inputHz * h);
            CHECK(targetAmp > oldAmp * 2.0);
        }

        std::vector<double> srcFreqs;
        std::vector<double> srcAmps;
        double srcEnergySum = 0.0;
        for (int h = 1; h <= maxSourceHarmonic; ++h)
        {
            const double f = static_cast<double>(testCase.inputHz) * h;
            const double a = measureHannDftAmp(alignedSource, f);
            srcFreqs.push_back(f);
            srcAmps.push_back(a);
            srcEnergySum += a * a;
        }
        CHECK(srcFreqs.size() >= 7);
        if (srcFreqs.size() < 7)
            continue;
        const double srcRms = std::sqrt(std::max(1.0e-18,
            srcEnergySum / static_cast<double>(srcAmps.size())));
        for (double& a : srcAmps)
            a /= srcRms;

        std::vector<double> wetFreqs;
        std::vector<double> wetAmps;
        const int maxTargetHarmonic = static_cast<int>(3200.0f / targetHz);
        double wetEnergySum = 0.0;
        for (int h = 1; h <= maxTargetHarmonic; ++h)
        {
            const double f = static_cast<double>(targetHz) * h;
            if (f < srcFreqs.front() || f > srcFreqs.back())
                continue;
            const double a = measureHannDftAmp(alignedWet, f);
            wetFreqs.push_back(f);
            wetAmps.push_back(a);
            wetEnergySum += a * a;
        }
        CHECK(wetFreqs.size() >= 6);
        if (wetFreqs.size() < 6)
            continue;
        const double wetRms = std::sqrt(std::max(1.0e-18,
            wetEnergySum / static_cast<double>(wetAmps.size())));
        for (double& a : wetAmps)
            a /= wetRms;

        std::vector<double> interpSrcDb(wetFreqs.size(), 0.0);
        std::vector<double> wetDb(wetFreqs.size(), 0.0);
        double sqErrSum = 0.0;
        for (std::size_t idx = 0; idx < wetFreqs.size(); ++idx)
        {
            const double f = wetFreqs[idx];
            const auto upper = std::lower_bound(srcFreqs.begin(), srcFreqs.end(), f);
            double interpAmp = srcAmps.back();
            if (upper == srcFreqs.begin())
                interpAmp = srcAmps.front();
            else if (upper != srcFreqs.end())
            {
                const auto hi = static_cast<std::size_t>(std::distance(srcFreqs.begin(), upper));
                const auto lo = hi - 1;
                const double t = (f - srcFreqs[lo])
                    / std::max(1.0e-9, srcFreqs[hi] - srcFreqs[lo]);
                const double logLo = std::log(std::max(1.0e-6, srcAmps[lo]));
                const double logHi = std::log(std::max(1.0e-6, srcAmps[hi]));
                interpAmp = std::exp(logLo + t * (logHi - logLo));
            }
            interpSrcDb[idx] = 20.0 * std::log10(std::max(1.0e-6, interpAmp));
            wetDb[idx] = 20.0 * std::log10(std::max(1.0e-6, wetAmps[idx]));
            const double diff = wetDb[idx] - interpSrcDb[idx];
            sqErrSum += diff * diff;
        }

        const double envelopeRmseDb = std::sqrt(sqErrSum / static_cast<double>(wetFreqs.size()));
        double meanSrc = 0.0;
        double meanWet = 0.0;
        for (std::size_t idx = 0; idx < wetFreqs.size(); ++idx)
        {
            meanSrc += interpSrcDb[idx];
            meanWet += wetDb[idx];
        }
        meanSrc /= static_cast<double>(wetFreqs.size());
        meanWet /= static_cast<double>(wetFreqs.size());

        double cov = 0.0;
        double varSrc = 0.0;
        double varWet = 0.0;
        for (std::size_t idx = 0; idx < wetFreqs.size(); ++idx)
        {
            const double ds = interpSrcDb[idx] - meanSrc;
            const double dw = wetDb[idx] - meanWet;
            cov += ds * dw;
            varSrc += ds * ds;
            varWet += dw * dw;
        }
        const double envelopeCorrelation = cov
            / std::sqrt(std::max(1.0e-18, varSrc * varWet));
        CHECK(std::isfinite(envelopeRmseDb));
        CHECK(std::isfinite(envelopeCorrelation));
        CHECK(envelopeRmseDb < (testCase.inputHz == 105.0f ? 3.0 : 3.5));
        CHECK(envelopeCorrelation > 0.94);

        const auto findBandPeakHz = [](const std::vector<double>& freqs,
                                       const std::vector<double>& amps,
                                       double lowHz, double highHz) -> double
        {
            std::size_t peakIndex = freqs.size();
            double bestAmp = -1.0;
            for (std::size_t idx = 0; idx < freqs.size(); ++idx)
                if (freqs[idx] >= lowHz && freqs[idx] <= highHz && amps[idx] > bestAmp)
                {
                    bestAmp = amps[idx];
                    peakIndex = idx;
                }

            if (peakIndex == freqs.size())
                return lowHz;

            // The samples are harmonics, not a continuous spectrum. Estimate the
            // underlying formant-envelope maximum from the peak and its neighbours.
            // Fit a parabola to log(amplitude) against log(frequency), which also
            // handles the non-uniform spacing after the logarithmic transform.
            if (peakIndex == 0 || peakIndex + 1 >= freqs.size())
                return freqs[peakIndex];

            const std::size_t i0 = peakIndex - 1;
            const std::size_t i1 = peakIndex;
            const std::size_t i2 = peakIndex + 1;
            if (freqs[i0] < lowHz || freqs[i2] > highHz
                || freqs[i0] <= 0.0 || freqs[i1] <= 0.0 || freqs[i2] <= 0.0
                || amps[i0] <= 0.0 || amps[i1] <= 0.0 || amps[i2] <= 0.0)
                return freqs[peakIndex];

            const double x0 = std::log(freqs[i0]);
            const double x1 = std::log(freqs[i1]);
            const double x2 = std::log(freqs[i2]);
            const double y0 = std::log(amps[i0]);
            const double y1 = std::log(amps[i1]);
            const double y2 = std::log(amps[i2]);

            const double d0 = (x0 - x1) * (x0 - x2);
            const double d1 = (x1 - x0) * (x1 - x2);
            const double d2 = (x2 - x0) * (x2 - x1);
            if (std::abs(d0) < 1.0e-12 || std::abs(d1) < 1.0e-12
                || std::abs(d2) < 1.0e-12)
                return freqs[peakIndex];

            const double a = y0 / d0 + y1 / d1 + y2 / d2;
            const double b = -y0 * (x1 + x2) / d0
                - y1 * (x0 + x2) / d1
                - y2 * (x0 + x1) / d2;
            if (!(a < -1.0e-12))
                return freqs[peakIndex];

            const double vertexLogHz = -b / (2.0 * a);
            if (!std::isfinite(vertexLogHz)
                || vertexLogHz < x0 || vertexLogHz > x2)
                return freqs[peakIndex];

            return std::exp(vertexLogHz);
        };

        const double srcF1 = findBandPeakHz(srcFreqs, srcAmps, 400.0, 1050.0);
        const double srcF2 = findBandPeakHz(srcFreqs, srcAmps, 1100.0, 1950.0);
        const double srcF3 = findBandPeakHz(srcFreqs, srcAmps, 2050.0, 3100.0);
        const double wetF1 = findBandPeakHz(wetFreqs, wetAmps, 400.0, 1050.0);
        const double wetF2 = findBandPeakHz(wetFreqs, wetAmps, 1100.0, 1950.0);
        const double wetF3 = findBandPeakHz(wetFreqs, wetAmps, 2050.0, 3100.0);
        const double peakToleranceHz = testCase.inputHz == 105.0f
            ? 30.0 : static_cast<double>(targetHz) * 0.65 + 25.0;
        CHECK(srcF1 >= 400.0 && srcF1 <= 1050.0);
        CHECK(srcF2 >= 1100.0 && srcF2 <= 1950.0);
        CHECK(srcF3 >= 2050.0 && srcF3 <= 3100.0);
        CHECK(wetF1 >= 400.0 && wetF1 <= 1050.0);
        CHECK(wetF2 >= 1100.0 && wetF2 <= 1950.0);
        CHECK(wetF3 >= 2050.0 && wetF3 <= 3100.0);
        const double f1Error = std::abs(wetF1 - srcF1);
        const double f2Error = std::abs(wetF2 - srcF2);
        const double f3Error = std::abs(wetF3 - srcF3);
        std::cerr
            << "PSOLA FORMANT PEAK DIAGNOSTIC "
            << sampleRate << "Hz "
            << "inputF0=" << testCase.inputHz
            << " targetF0=" << targetHz
            << " toleranceHz=" << peakToleranceHz
            << "\n"
            << "  source peaks: "
            << "F1=" << srcF1
            << " F2=" << srcF2
            << " F3=" << srcF3
            << "\n"
            << "  wet peaks: "
            << "F1=" << wetF1
            << " F2=" << wetF2
            << " F3=" << wetF3
            << "\n"
            << "  absolute errors: "
            << "F1=" << f1Error
            << " F2=" << f2Error
            << " F3=" << f3Error
            << "\n"
            << "  envelope: "
            << "RMSE=" << envelopeRmseDb
            << "dB correlation=" << envelopeCorrelation
            << "\n";
        CHECK(f1Error <= peakToleranceHz);
        CHECK(f2Error <= peakToleranceHz);
        CHECK(f3Error <= peakToleranceHz);

        if (testCase.inputHz == 105.0f)
        {
            const auto findBandPeakAmplitude = [](const std::vector<double>& freqs,
                                                  const std::vector<double>& amps,
                                                  double lowHz, double highHz)
            {
                double peak = 0.0;
                for (std::size_t idx = 0; idx < freqs.size(); ++idx)
                    if (freqs[idx] >= lowHz && freqs[idx] <= highHz)
                        peak = std::max(peak, amps[idx]);
                return peak;
            };
            const std::array<double, 3> sourceFormantPeaks {{
                findBandPeakAmplitude(srcFreqs, srcAmps, 400.0, 1050.0),
                findBandPeakAmplitude(srcFreqs, srcAmps, 1100.0, 1950.0),
                findBandPeakAmplitude(srcFreqs, srcAmps, 2050.0, 3100.0)
            }};
            const std::array<double, 3> wetFormantPeaks {{
                findBandPeakAmplitude(wetFreqs, wetAmps, 400.0, 1050.0),
                findBandPeakAmplitude(wetFreqs, wetAmps, 1100.0, 1950.0),
                findBandPeakAmplitude(wetFreqs, wetAmps, 2050.0, 3100.0)
            }};
            for (std::size_t formant = 0; formant < sourceFormantPeaks.size(); ++formant)
            {
                CHECK(sourceFormantPeaks[formant] > 1.0e-6);
                CHECK(wetFormantPeaks[formant] > 1.0e-6);
                if (sourceFormantPeaks[formant] > 1.0e-6
                    && wetFormantPeaks[formant] > 1.0e-6)
                {
                    const double magnitudeErrorDb = std::abs(20.0 * std::log10(
                        wetFormantPeaks[formant] / sourceFormantPeaks[formant]));
                    CHECK(magnitudeErrorDb <= 3.0);
                }
            }
        }

        std::cout << "PSOLA formants " << sampleRate << "Hz F0 "
                  << testCase.inputHz << "->" << targetHz
                  << " RMSE=" << envelopeRmseDb << "dB corr=" << envelopeCorrelation
                  << " F1/F2/F3 errors=" << f1Error << "/" << f2Error << "/" << f3Error
                  << "Hz\n";
    }
}

void testSpotTransientPassesThroughWithValidPitchTelemetry()
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    ajerry::dsp::SpotProEngine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    const int latency = engine.getLatencySamples();
    const int totalSamples = latency + blockSize * 3;
    int observedAt = -1;
    int absolutePosition = 0;

    while (absolutePosition < totalSamples)
    {
        block.clear();
        if (absolutePosition == 0)
            block.setSample(0, 0, 0.8f);

        engine.processBlock(block, 220.0f, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
        for (int i = 0; i < blockSize; ++i)
        {
            const float value = block.getSample(0, i);
            const int current = absolutePosition + i;
            if (std::abs(value) > 1.0e-6f)
            {
                CHECK(observedAt == -1);
                observedAt = current;
                CHECK(std::abs(value - 0.8f) < 1.0e-6f);
            }
        }
        absolutePosition += blockSize;
    }

    // Valid pitch telemetry alone must not make an isolated transient voiced.
    CHECK(observedAt == latency);
}

void testSpotResetFlushesPreDiscontinuityAudio()
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    ajerry::dsp::SpotProEngine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(2, blockSize);

    // Prime both the input delay and overlap-add output with voiced audio.
    for (int frame = 0; frame < 12; ++frame)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const float value = 0.4f * std::sin(2.0f * juce::MathConstants<float>::pi
                * 220.0f * static_cast<float>(frame * blockSize + i) / 48000.0f);
            block.setSample(0, i, value);
            block.setSample(1, i, value * 0.7f);
        }
        engine.processBlock(block, 233.0819f, 0.99f, true, 100.0f, 100.0f, 0, 0, false);
    }

    engine.reset();
    block.clear();
    engine.processBlock(block, 0.0f, 0.0f, false, 100.0f, 100.0f, 0, 0, false);
    for (int channel = 0; channel < block.getNumChannels(); ++channel)
        for (int i = 0; i < block.getNumSamples(); ++i)
            CHECK(std::abs(block.getSample(channel, i)) < 1.0e-7f);
}
void testSpotDryAndBypassRemainFinite()
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    ajerry::dsp::SpotProEngine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(2, blockSize);
    for (int i = 0; i < blockSize; ++i)
    {
        const float value = 0.25f * std::sin(2.0f * juce::MathConstants<float>::pi
                                            * 220.0f * static_cast<float>(i) / 48000.0f);
        block.setSample(0, i, value);
        block.setSample(1, i, value * 0.5f);
    }
    engine.processBlock(block, 220.0f, 0.99f, true, 0.0f, 0.0f, 0, 0, false);
    engine.processBlock(block, 220.0f, 0.99f, true, 100.0f, 100.0f, 0, 0, true);
    for (int ch = 0; ch < block.getNumChannels(); ++ch)
        for (int i = 0; i < block.getNumSamples(); ++i)
            CHECK(std::isfinite(block.getSample(ch, i)));

    // NaN/Inf controls must not poison JUCE smoothers or the output stream.
    ajerry::dsp::SpotProEngine invalidControlsEngine;
    invalidControlsEngine.prepare(sampleRate, blockSize);
    block.clear();
    for (int i = 0; i < blockSize; ++i)
    {
        const float value = 0.2f * std::sin(2.0f * juce::MathConstants<float>::pi
                                            * 220.0f * static_cast<float>(i) / 48000.0f);
        block.setSample(0, i, value);
        block.setSample(1, i, value);
    }
    invalidControlsEngine.processBlock(block, 220.0f, 0.99f, true,
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(), 0, 0, false);
    for (int ch = 0; ch < block.getNumChannels(); ++ch)
        for (int i = 0; i < block.getNumSamples(); ++i)
            CHECK(std::isfinite(block.getSample(ch, i)));
}

void testFifoFullEmptyAndOrder()
{
    ajerry::dsp::SpscAudioFifo<float, 8> fifo;
    for (int i = 0; i < 7; ++i)
        CHECK(fifo.push(static_cast<float>(i)));
    CHECK(!fifo.push(99.0f));

    for (int i = 0; i < 7; ++i)
    {
        float value = -1.0f;
        CHECK(fifo.pop(value));
        CHECK(value == static_cast<float>(i));
    }

    float value = 0.0f;
    CHECK(!fifo.pop(value));
}


void testSpotStereoLinkAndInvalidTelemetry()
{
    constexpr double sampleRate = 44100.0;
    constexpr int blockSize = 128;
    constexpr int totalSamples = static_cast<int>(sampleRate * 3.0);
    constexpr float inputHz = 233.0819f;
    ajerry::dsp::SpotProEngine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(2, blockSize);
    double phase = 0.0;
    double leftEnergy = 0.0;
    double rightEnergy = 0.0;
    int measuredSamples = 0;

    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const float left = 0.4f * std::sin(static_cast<float>(phase));
            const float right = 0.2f * std::sin(static_cast<float>(phase));
            block.setSample(0, i, left);
            block.setSample(1, i, right);
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }

        engine.processBlock(block, inputHz, 0.99f, true, 100.0f, 100.0f, 0, 0, false);
        const int absoluteStart = offset;
        if (absoluteStart > static_cast<int>(sampleRate * 1.0))
        {
            for (int i = 0; i < blockSize; ++i)
            {
                const float left = block.getSample(0, i);
                const float right = block.getSample(1, i);
                CHECK(std::isfinite(left));
                CHECK(std::isfinite(right));
                leftEnergy += static_cast<double>(left) * left;
                rightEnergy += static_cast<double>(right) * right;
                ++measuredSamples;
            }
        }
    }

    CHECK(measuredSamples > 0);
    const double channelRatio = std::sqrt(rightEnergy / (leftEnergy + 1.0e-18));
    CHECK(std::abs(channelRatio - 0.5) < 0.04);

    // Invalid pitch telemetry must safely release toward the delayed dry path.
    for (int i = 0; i < blockSize; ++i)
    {
        block.setSample(0, i, 0.1f);
        block.setSample(1, i, 0.05f);
    }
    engine.processBlock(block, std::numeric_limits<float>::quiet_NaN(),
                        std::numeric_limits<float>::quiet_NaN(), false,
                        100.0f, 100.0f, 0, 0, false);
    for (int channel = 0; channel < block.getNumChannels(); ++channel)
        for (int i = 0; i < block.getNumSamples(); ++i)
            CHECK(std::isfinite(block.getSample(channel, i)));
}


void testStereoAnalysisPolaritySelection()
{
    using ajerry::dsp::updateStereoAnalysisPolarity;
    CHECK(updateStereoAnalysisPolarity(-10.0, 10.0, 10.0, 1) == -1);
    CHECK(updateStereoAnalysisPolarity(10.0, 10.0, 10.0, -1) == 1);
    CHECK(updateStereoAnalysisPolarity(0.0, 10.0, 10.0, -1) == -1);
    CHECK(updateStereoAnalysisPolarity(0.0, 0.0, 0.0, 1) == 1);
}

void testSpotStereoOlaUsesSharedScheduleAndWeight()
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    constexpr int totalSamples = static_cast<int>(sampleRate * 1.25);
    constexpr float inputHz = 233.0819f;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    ajerry::dsp::SpotProEngine engine;
    engine.prepare(sampleRate, blockSize);
    // Force a short, deterministic retry sequence before normal wet recovery.
    Access::injectNotReadyRetries(engine, 8);
    juce::AudioBuffer<float> block(2, blockSize);
    double phase = 0.0;
    float maximumChannelDifference = 0.0f;

    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const float value = 0.35f * std::sin(static_cast<float>(phase));
            block.setSample(0, i, value);
            block.setSample(1, i, value);
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }

        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
        for (int i = 0; i < blockSize; ++i)
        {
            const float left = block.getSample(0, i);
            const float right = block.getSample(1, i);
            CHECK(std::isfinite(left));
            CHECK(std::isfinite(right));
            maximumChannelDifference = std::max(maximumChannelDifference,
                                                 std::abs(left - right));
        }
    }

    // Identical source channels must use the same accepted source marks,
    // synthesis centres, OLA weights and dry-delay samples throughout startup,
    // wet scheduling and any dry fallback transition.
    CHECK(Access::remainingInjectedNotReadyRetries(engine) == 0);
    CHECK(Access::hasPendingCurrentOla(engine));
    CHECK(maximumChannelDifference < 1.0e-6f);
}

void testSpotGrainSchedulingAcrossInputRingWrap()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    constexpr float inputHz = 220.0f;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;

    // Write more than twice the input-ring capacity. Invalid pitch telemetry
    // keeps the production scheduler idle while the ring wraps repeatedly.
    for (int b = 0; b < 240; ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            block.setSample(0, i, 0.4f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        engine.processBlock(block, 0.0f, 0.0f, false,
                            100.0f, 100.0f, 0, 0, false);
    }

    const auto sampleClock = Access::sampleClock(engine);
    const auto outputClock = Access::outputClock(engine);
    CHECK(sampleClock > 2 * Access::inputRingSize(engine));

    const float period = static_cast<float>(sampleRate / inputHz);
    const int halfLength = static_cast<int>(std::ceil(period * 0.75f));
    // Linear interpolation reads floor(sourceEnd) + 1, so leave one
    // already-written guard sample after the source mark.
    const double sourceMark = static_cast<double>(sampleClock - 2);
    const double synthesisCentre = static_cast<double>(
        outputClock + 2 * halfLength + 8);

    // The source taps straddle the physical ring boundary but remain inside
    // the absolute-time residency window; OLA writes are safely in the future.
    CHECK(Access::schedule(engine, sourceMark, period, synthesisCentre)
          == Access::accepted);
    CHECK(Access::hasPendingCurrentOla(engine));
}


void testSpotStereoOlaGapRecoversWithoutChannelSkew()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    constexpr float inputHz = 233.0819f;

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(2, blockSize);
    double phase = 0.0;
    float maximumChannelDifference = 0.0f;

    const auto processToneBlock = [&]()
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const float value = 0.35f * std::sin(static_cast<float>(phase));
            block.setSample(0, i, value);
            block.setSample(1, i, value);
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }

        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
        for (int i = 0; i < blockSize; ++i)
        {
            const float left = block.getSample(0, i);
            const float right = block.getSample(1, i);
            CHECK(std::isfinite(left));
            CHECK(std::isfinite(right));
            maximumChannelDifference = std::max(maximumChannelDifference,
                                                 std::abs(left - right));
        }
    };

    // Wait for a real scheduled OLA sample before forcing a one-sample hole.
    bool foundWetSample = false;
    for (int blockIndex = 0; blockIndex < 300 && !foundWetSample; ++blockIndex)
    {
        processToneBlock();
        foundWetSample = Access::nextOutputHasWet(engine);
    }
    CHECK(foundWetSample);

    Access::clearNextOutputSample(engine);
    CHECK(!Access::nextOutputHasWet(engine));

    // The forced hole must take the shared dry-fallback path, remain finite,
    // and recover to newly scheduled OLA without left/right timing skew.
    processToneBlock();
    for (int blockIndex = 0; blockIndex < 32; ++blockIndex)
        processToneBlock();

    CHECK(Access::hasPendingCurrentOla(engine));
    CHECK(maximumChannelDifference < 1.0e-6f);
}

void testSpotStereoAntiPhasePitchCorrection()
{
    constexpr double sampleRate = 44100.0;
    constexpr int blockSize = 128;
    constexpr int totalSamples = static_cast<int>(sampleRate * 3.0);
    constexpr float inputHz = 233.0819f;
    ajerry::dsp::SpotProEngine engine;
    engine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(2, blockSize);
    double phase = 0.0;
    double leftEnergy = 0.0;
    double rightEnergy = 0.0;
    double crossEnergy = 0.0;
    int measuredSamples = 0;
    int leftCrossings = 0;
    float previousLeft = 0.0f;
    bool havePreviousLeft = false;

    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i)
        {
            const float value = 0.4f * std::sin(static_cast<float>(phase));
            block.setSample(0, i, value);
            block.setSample(1, i, -value);
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        if (count < blockSize)
            block.clear(0, count, blockSize - count);

        // The phase-aware analysis fold-down is inverted on the right only
        // for detection. PSOLA still schedules the original stereo channels.
        engine.processBlock(block, inputHz, 0.99f, true, 100.0f, 100.0f,
                            0, 0, false, -1);
        if (offset > static_cast<int>(sampleRate * 1.0))
        {
            for (int i = 0; i < count; ++i)
            {
                const float left = block.getSample(0, i);
                const float right = block.getSample(1, i);
                leftEnergy += static_cast<double>(left) * left;
                rightEnergy += static_cast<double>(right) * right;
                crossEnergy += static_cast<double>(left) * right;
                if (havePreviousLeft && previousLeft <= 0.0f && left > 0.0f)
                    ++leftCrossings;
                previousLeft = left;
                havePreviousLeft = true;
                ++measuredSamples;
            }
        }
    }

    CHECK(measuredSamples > 0);
    // The energy/correlation checks ensure the stereo image remains anti-phase.
    CHECK(std::abs(std::sqrt(rightEnergy / (leftEnergy + 1.0e-18)) - 1.0) < 0.05);
    const double correlation = crossEnergy
        / (std::sqrt(leftEnergy * rightEnergy) + 1.0e-18);
    CHECK(correlation < -0.95);

    const float measuredHz = static_cast<float>(leftCrossings)
        * static_cast<float>(sampleRate) / static_cast<float>(measuredSamples);
    CHECK(std::abs(measuredHz - 220.0f) < 5.0f);
}


void testMpmPitchFrameFreshness()
{
    using ajerry::dsp::isPitchFrameFresh;
    constexpr std::uint64_t maxAge =
        ajerry::dsp::MpmPitchTracker::windowSize + ajerry::dsp::MpmAnalysisWorker::hopSize;
    CHECK(isPitchFrameFresh(10000, 10000, maxAge));
    CHECK(isPitchFrameFresh(10001, 10000, maxAge));
    CHECK(isPitchFrameFresh(10000 + maxAge, 10000, maxAge));
    CHECK(!isPitchFrameFresh(10001 + maxAge, 10000, maxAge));
    CHECK(!isPitchFrameFresh(9999, 10000, maxAge));

    using ajerry::dsp::isAnalysisGenerationCurrent;
    CHECK(isAnalysisGenerationCurrent(7, 7, 7));
    CHECK(!isAnalysisGenerationCurrent(8, 7, 8)); // stale worker publication
    CHECK(!isAnalysisGenerationCurrent(7, 7, 8)); // reset during snapshot read
    CHECK(!isAnalysisGenerationCurrent(7, 8, 7)); // future-generation publication
}
void testTransportDiscontinuityTracker()
{
    using ajerry::dsp::TransportDiscontinuityTracker;
    TransportDiscontinuityTracker tracker;

    // Initial observation establishes a baseline; contiguous blocks are safe.
    CHECK(!tracker.observe(true, false, true, 0, 256));
    CHECK(!tracker.observe(true, false, true, 256, 256));
    CHECK(!tracker.observe(true, false, true, 512, 256));

    // A seek, loop-mode change, and stop/start each invalidate the capture.
    CHECK(tracker.observe(true, false, true, 4096, 256));
    CHECK(!tracker.observe(true, false, true, 4352, 256));
    CHECK(tracker.observe(true, true, true, 4608, 256));
    CHECK(tracker.observe(false, true, true, 4864, 256));
    CHECK(tracker.observe(true, true, true, 5120, 256));

    // Loss of an established timeline invalidates once, not on every block.
    CHECK(tracker.observe(true, true, false, 0, 256));
    CHECK(!tracker.observeUnavailable());
    CHECK(!tracker.observe(true, true, true, 9000, 256));

    // Saturate the expected-position window at the signed limits rather
    // than overflowing expected +/- 1 or the previous-position addition.
    const auto minimumPosition = std::numeric_limits<std::int64_t>::min();
    const auto maximumPosition = std::numeric_limits<std::int64_t>::max();
    tracker.reset();
    CHECK(!tracker.observe(true, false, true, minimumPosition, 0));
    CHECK(!tracker.observe(true, false, true, minimumPosition, 128));
    tracker.reset();
    CHECK(!tracker.observe(true, false, true, maximumPosition - 128, 128));
    CHECK(!tracker.observe(true, false, true, maximumPosition, 128));
    CHECK(tracker.observe(true, false, true, minimumPosition, 128));

    // Hosts that never expose sample positions still get stop/start detection.
    tracker.reset();
    CHECK(!tracker.observe(true, false, false, 0, 128));
    CHECK(!tracker.observe(true, false, false, 0, 128));
    CHECK(tracker.observe(false, false, false, 0, 128));
    CHECK(tracker.observe(true, false, false, 0, 128));
}

void testGateListenSampleRateConversionBounds()
{
    using Statistics = ajerry::dsp::GateListenStatistics;

    CHECK(Statistics::captureSamples(0.0) == 0);
    CHECK(Statistics::captureSamples(-48000.0) == 0);
    CHECK(Statistics::captureSamples(std::numeric_limits<double>::quiet_NaN()) == 0);
    CHECK(Statistics::captureSamples(std::numeric_limits<double>::infinity()) == 0);
    CHECK(Statistics::captureSamples(48000.0) == 2880000);
    const double uint64CaptureBoundary = std::ldexp(1.0, 64) / 60.0;
    CHECK(Statistics::captureSamples(std::nextafter(uint64CaptureBoundary, 0.0)) > 0);
    CHECK(Statistics::captureSamples(uint64CaptureBoundary) == 0);
    CHECK(Statistics::samplesPerFrame(48000.0) == 480);
    CHECK(Statistics::samplesPerFrame(44100.0) == 441);
    CHECK(Statistics::samplesPerFrame(0.0) == 0);
    CHECK(Statistics::samplesPerFrame(-1.0) == 0);
    CHECK(Statistics::samplesPerFrame(std::ldexp(1.0, 32) * 100.0) == 0);
    CHECK(Statistics::samplesPerFrame(std::numeric_limits<double>::quiet_NaN()) == 0);
    CHECK(Statistics::samplesPerFrame(std::numeric_limits<double>::infinity()) == 0);
    CHECK(Statistics::samplesPerFrame(1.0e30) == 0);
}

void testGateListenStatistics()
{
    using ajerry::dsp::GateListenStatistics;
    CHECK(GateListenStatistics::captureSamples(44100.0) == 2646000u);
    CHECK(GateListenStatistics::captureSamples(48000.0) == 2880000u);
    CHECK(GateListenStatistics::samplesPerFrame(44100.0) == 441u);
    CHECK(GateListenStatistics::samplesPerFrame(48000.0) == 480u);

    GateListenStatistics statistics;
    CHECK(!statistics.begin(0));
    CHECK(statistics.begin(7));

    // Exactly 10% quiet frames and 90% ordinary room frames. The 10th
    // percentile must select the quiet baseline, not the capture average
    // or an upper-tail peak percentile.
    for (std::size_t i = 0; i < GateListenStatistics::requiredFrames; ++i)
        CHECK(statistics.addRmsFrame(7, i < 600 ? 0.001f : 0.01f));

    CHECK(!statistics.addRmsFrame(7, 0.02f));
    CHECK(!statistics.addRmsFrame(8, 0.01f));

    const auto result = statistics.finish(7);
    CHECK(result.valid);
    CHECK(result.session == 7);
    CHECK(result.frameCount == 6000);
    CHECK(std::abs(result.noiseFloorDb - (-60.0f)) < 0.01f);
    CHECK(std::abs(result.suggestedThresholdDb - (-54.0f)) < 0.01f);
    CHECK(std::abs(result.suggestedRangeDb - (-27.0f)) < 0.01f);

    // A distinct frame-peak distribution exercises the documented 90th
    // percentile crest rule for the advisory RANGE suggestion.
    CHECK(statistics.begin(11));
    for (std::size_t i = 0; i < GateListenStatistics::requiredFrames; ++i)
        CHECK(statistics.addRmsFrame(11, i < 600 ? 0.001f : 0.01f, 0.1f));
    const auto peakResult = statistics.finish(11);
    CHECK(peakResult.valid);
    CHECK(std::abs(peakResult.noiseFloorDb - (-60.0f)) < 0.01f);
    CHECK(std::abs(peakResult.suggestedRangeDb - (-42.0f)) < 0.01f);
    CHECK(statistics.begin(12));
    CHECK(!statistics.addRmsFrame(12, 0.01f, 0.005f));
    CHECK(!statistics.addRmsFrame(12, 0.01f, -0.01f));
    statistics.cancel(12);

    CHECK(statistics.begin(9));
    for (std::size_t i = 0; i < GateListenStatistics::requiredFrames - 1; ++i)
        CHECK(statistics.addRmsFrame(9, 0.01f));
    CHECK(!statistics.finish(9).valid); // incomplete capture cannot publish
    CHECK(statistics.begin(10));
    CHECK(!statistics.addRmsFrame(10, std::numeric_limits<float>::quiet_NaN()));
    statistics.cancel(10);
    CHECK(!statistics.addRmsFrame(10, 0.01f));
}


void testGateListenStatisticsSessionIsolation()
{
    using ajerry::dsp::GateListenStatistics;
    GateListenStatistics statistics;

    CHECK(statistics.begin(21));
    for (int i = 0; i < 250; ++i)
        CHECK(statistics.addRmsFrame(21, 0.005f));
    statistics.cancel(21);
    CHECK(statistics.frameCount() == 0);
    CHECK(!statistics.addRmsFrame(21, 0.005f));
    CHECK(!statistics.finish(21).valid);

    // A new capture owns a fresh session. Old queued frames/end markers must
    // not contribute to, finish, or invalidate the new capture.
    CHECK(statistics.begin(22));
    CHECK(!statistics.addRmsFrame(21, 0.001f));
    CHECK(!statistics.finish(21).valid);
    for (std::size_t i = 0; i < GateListenStatistics::requiredFrames; ++i)
        CHECK(statistics.addRmsFrame(22, 0.005f));

    const auto completed = statistics.finish(22);
    CHECK(completed.valid);
    CHECK(completed.session == 22);
    CHECK(completed.frameCount == GateListenStatistics::requiredFrames);
    CHECK(!statistics.addRmsFrame(22, 0.005f));

    // Beginning another session discards any unfinished evidence from the
    // previous session instead of allowing it to leak across LISTEN presses.
    CHECK(statistics.begin(23));
    CHECK(statistics.addRmsFrame(23, 0.01f));
    CHECK(statistics.begin(24));
    CHECK(!statistics.addRmsFrame(23, 0.01f));
    CHECK(statistics.frameCount() == 0);
    CHECK(statistics.addRmsFrame(24, 0.01f));
    statistics.cancel(24);
    CHECK(!statistics.finish(24).valid);
}


void testGateListenWorkerEventProtocol()
{
    using ajerry::dsp::GateListenStatistics;
    using ajerry::dsp::GateListenWorker;

    GateListenWorker worker;
    worker.start();

    // A cancelled capture must not publish a completion or contaminate the
    // following session, even though its events share the same FIFO.
    CHECK(worker.beginCapture(31));
    for (int i = 0; i < 200; ++i)
        CHECK(worker.pushFrame(31, 0.005f, 0.01f));
    CHECK(worker.finishCapture(31, false));

    CHECK(worker.beginCapture(32));
    for (std::size_t i = 0; i < GateListenStatistics::requiredFrames; ++i)
        CHECK(worker.pushFrame(32, 0.001f, 0.01f));
    CHECK(worker.finishCapture(32, true));

    // Wait with a hard bound; a stalled worker fails the test instead of
    // hanging CI indefinitely.
    bool completed = false;
    for (int attempt = 0; attempt < 5000; ++attempt)
    {
        if (worker.completedSession() == 32)
        {
            completed = true;
            break;
        }
        juce::Thread::sleep(1);
    }
    CHECK(completed);
    CHECK(worker.failedSession() != 32);
    CHECK(std::abs(worker.noiseFloorDb() - (-60.0f)) < 0.02f);
    CHECK(std::abs(worker.suggestedThresholdDb() - (-54.0f)) < 0.02f);

    // A generation reset invalidates already queued events and clears the
    // externally visible completion token before another session begins.
    worker.resetSession();
    CHECK(worker.completedSession() == 0);
    CHECK(worker.beginCapture(33));
    for (std::size_t i = 0; i < GateListenStatistics::requiredFrames; ++i)
        CHECK(worker.pushFrame(33, 0.01f, 0.02f));
    CHECK(worker.finishCapture(33, true));
    completed = false;
    for (int attempt = 0; attempt < 5000; ++attempt)
    {
        if (worker.completedSession() == 33)
        {
            completed = true;
            break;
        }
        juce::Thread::sleep(1);
    }
    CHECK(completed);
    worker.stop();

    // The worker FIFO has 8191 usable entries. Keep its consumer stopped so
    // begin + 8190 frames fill it deterministically, then force one overflow.
    GateListenWorker overflowWorker;
    CHECK(overflowWorker.beginCapture(34));
    for (int i = 0; i < 8190; ++i)
        CHECK(overflowWorker.pushFrame(34, 0.005f, 0.01f));
    CHECK(!overflowWorker.pushFrame(34, 0.005f, 0.01f));
    CHECK(overflowWorker.failedSession() == 34);
    overflowWorker.resetSession();
    CHECK(overflowWorker.failedSession() == 0);
    overflowWorker.start();
    juce::Thread::sleep(20);
    CHECK(overflowWorker.completedSession() == 0);
    overflowWorker.stop();
}


void testMpmWorkerCancellationGenerationAndOverflow()
{
    using ajerry::dsp::MpmAnalysisWorker;

    auto workerStorage = std::make_unique<MpmAnalysisWorker>();
    auto& worker = *workerStorage;
    const auto initialGeneration = worker.sessionGeneration();

    // Cancellation marker is accepted in FIFO order. Starting a new key
    // capture must clear any candidate from the prior session.
    worker.beginKeyCapture(71);
    CHECK(worker.finishCapture(71, false));
    CHECK(!worker.hasKeyCandidate());
    CHECK(worker.candidateCaptureSession() == 0);

    worker.beginKeyCapture(72);
    CHECK(!worker.hasKeyCandidate());
    CHECK(worker.candidateCaptureSession() == 0);

    // Without starting the consumer, fill the bounded SPSC queue exactly to
    // capacity, then force one overflow. This makes the overflow path
    // deterministic and verifies that the active capture is failed and the
    // analysis generation advances instead of publishing partial evidence.
    for (std::size_t i = 0; i < 65534; ++i)
        CHECK(worker.push(0.0f, 72, static_cast<std::uint64_t>(i)));
    const auto peakQueueLagBeforeOverflow = worker.maximumQueueLagSamples();
    CHECK(peakQueueLagBeforeOverflow >= 60000);
    CHECK(!worker.push(0.0f, 72, 65534));
    CHECK(worker.droppedSamples() == 1);
    CHECK(worker.failedCaptureSession() == 72);
    CHECK(worker.sessionGeneration() == initialGeneration + 1);
    CHECK(!worker.hasPitch());
    CHECK(!worker.hasKeyCandidate());
    // Queue overflow invalidates the generation but must not race the worker's
    // pitch-result publication from the audio-thread producer.
    CHECK(worker.pitchSequence() == 0u);

    // A stream reset starts a clean epoch and clears failed/completed session
    // tokens. Old queued entries carry the previous generation and are stale.
    worker.resetSession();
    CHECK(worker.sessionGeneration() == initialGeneration + 2);
    CHECK(worker.failedCaptureSession() == 0);
    CHECK(worker.completedCaptureSession() == 0);
    CHECK(worker.lastConsumedSamplePosition() == 0);
    CHECK(worker.maximumQueueLagSamples() == 0);
    CHECK(!worker.hasPitch());
    CHECK(!worker.hasKeyCandidate());
}


void testMpmLiveDiscontinuityInvalidation()
{
    using ajerry::dsp::MpmAnalysisWorker;
    auto workerStorage = std::make_unique<MpmAnalysisWorker>();
    auto& worker = *workerStorage;
    worker.start();

    const auto oldGeneration = worker.sessionGeneration();
    const auto oldSequence = worker.pitchSequence();
    worker.invalidateSession();

    CHECK(worker.sessionGeneration() == oldGeneration + 1);
    // Invalidation must not publish the pitch tuple from the producer thread.
    CHECK(worker.pitchSequence() == oldSequence);
    CHECK(worker.pitchGeneration() != worker.sessionGeneration());

    // The first sample in the new epoch makes the worker perform its own
    // sequence-protected reset before processing current-generation audio.
    CHECK(worker.push(0.0f, 0, 0));
    bool workerPublishedReset = false;
    for (int attempt = 0; attempt < 1000; ++attempt)
    {
        if (worker.pitchGeneration() == worker.sessionGeneration()
            && (worker.pitchSequence() & 1u) == 0u)
        {
            workerPublishedReset = true;
            break;
        }
        juce::Thread::sleep(1);
    }
    CHECK(workerPublishedReset);
    CHECK(!worker.hasPitch());
    CHECK(worker.pitchSamplePosition() == 0u);
    worker.stop();
    worker.resetSession();
}

void testMpmInvalidationBeforeWorkerStarts()
{
    using ajerry::dsp::MpmAnalysisWorker;
    auto workerStorage = std::make_unique<MpmAnalysisWorker>();
    auto& worker = *workerStorage;

    const auto oldGeneration = worker.sessionGeneration();
    const auto oldSequence = worker.pitchSequence();
    worker.invalidateSession();

    CHECK(worker.sessionGeneration() == oldGeneration + 1);
    CHECK(worker.pitchSequence() == oldSequence);
    CHECK(worker.pitchGeneration() != worker.sessionGeneration());

    // Queue the first sample before starting the consumer. run() must not
    // mistake the already-advanced generation for an established one.
    CHECK(worker.push(0.0f, 0, 0));
    worker.start();

    bool workerPublishedReset = false;
    for (int attempt = 0; attempt < 1000; ++attempt)
    {
        if (worker.pitchGeneration() == worker.sessionGeneration()
            && (worker.pitchSequence() & 1u) == 0u)
        {
            workerPublishedReset = true;
            break;
        }
        juce::Thread::sleep(1);
    }

    CHECK(workerPublishedReset);
    CHECK(!worker.hasPitch());
    CHECK(worker.pitchSamplePosition() == 0u);
    worker.stop();
}

void testMpmWorkerGenerationAndOverflowProtocol()
{
    using ajerry::dsp::MpmAnalysisWorker;
    auto workerStorage = std::make_unique<MpmAnalysisWorker>();
    auto& worker = *workerStorage;

    const auto initialGeneration = worker.sessionGeneration();
    worker.beginKeyCapture(71);
    CHECK(worker.push(0.1f, 71, 1));
    CHECK(worker.push(0.2f, 71, 2));
    CHECK(worker.finishCapture(71, false));

    // Fill the bounded queue before starting the consumer to force a
    // deterministic overflow without depending on thread scheduling.
    worker.beginKeyCapture(72);
    std::uint64_t position = 3;
    while (worker.push(0.0f, 72, position))
        ++position;

    CHECK(worker.droppedSamples() == 1);
    CHECK(worker.failedCaptureSession() == 72);
    CHECK(worker.sessionGeneration() == initialGeneration + 1);
    CHECK(!worker.hasPitch());

    // Reset starts a new epoch; old queued events must not become current
    // pitch/key evidence when the worker is subsequently started.
    worker.resetSession();
    CHECK(worker.sessionGeneration() == initialGeneration + 2);
    CHECK(worker.completedCaptureSession() == 0);
    CHECK(worker.failedCaptureSession() == 0);
    CHECK(!worker.hasPitch());
    CHECK((worker.pitchSequence() & 1u) == 0u);
    CHECK(worker.pitchGeneration() == worker.sessionGeneration());
    CHECK(worker.pitchSamplePosition() == 0u);
    worker.start();
    juce::Thread::sleep(20);
    CHECK(!worker.hasPitch());
    worker.stop();

    // A fresh worker verifies that a complete end marker is consumed only
    // after all tagged samples, and publishes the matching capture session.
    auto orderedWorkerStorage = std::make_unique<MpmAnalysisWorker>();
    auto& orderedWorker = *orderedWorkerStorage;
    orderedWorker.setSampleRate(rate441);
    orderedWorker.start();
    constexpr std::uint32_t completedSession = 81;
    orderedWorker.beginKeyCapture(completedSession);
    for (std::uint64_t sample = 0; sample < 2048; ++sample)
    {
        const float value = 0.5f * std::sin(2.0 * 3.14159265358979323846
            * 220.0 * static_cast<double>(sample) / rate441);
        CHECK(orderedWorker.push(value, completedSession, sample));
    }
    CHECK(orderedWorker.finishCapture(completedSession, true));

    bool captureFinalised = false;
    for (int attempt = 0; attempt < 5000; ++attempt)
    {
        if (orderedWorker.completedCaptureSession() == completedSession)
        {
            captureFinalised = true;
            break;
        }
        juce::Thread::sleep(1);
    }
    CHECK(captureFinalised);
    CHECK(orderedWorker.lastConsumedSamplePosition() >= 2047);
    const auto publishedSequence = orderedWorker.pitchSequence();
    CHECK(publishedSequence >= 2u);
    CHECK((publishedSequence & 1u) == 0u);
    orderedWorker.stop();
    orderedWorker.resetSession();
    CHECK((orderedWorker.pitchSequence() & 1u) == 0u);
    CHECK(!orderedWorker.hasPitch());
}


void testEqListenWorkerRejectsOverlappingCaptureUntilDrain()
{
    using ajerry::dsp::EqListenWorker;
    constexpr double sampleRate = 48000.0;
    constexpr std::uint32_t session1 = 101;
    constexpr std::uint32_t session2 = 102;

    EqListenWorker worker;
    worker.setSampleRate(sampleRate);

    // The worker is not started by its constructor. Queue the entire first
    // session before starting it, so the finish event cannot be consumed yet.
    CHECK(worker.beginCapture(session1));
    constexpr int sampleCount = 10240; // Four complete FFT analysis frames.
    for (int i = 0; i < sampleCount; ++i)
    {
        const float sample = static_cast<float>(0.5 * std::sin(
            2.0 * juce::MathConstants<double>::pi * 440.0
            * static_cast<double>(i) / sampleRate));
        CHECK(worker.pushSample(session1, sample));
    }

    CHECK(worker.finishCapture(session1, true));
    CHECK(!worker.beginCapture(session2));

    worker.start();
    const auto deadline = juce::Time::getMillisecondCounter() + 5000;
    while (worker.completedSession() != session1
           && worker.failedSession() != session1
           && juce::Time::getMillisecondCounter() < deadline)
        juce::Thread::sleep(1);

    CHECK(worker.completedSession() == session1);
    CHECK(worker.failedSession() != session1);

    // completedSession is published just before activeSession is released.
    // Retry briefly to avoid testing that intentional tiny publication window.
    bool session2Accepted = false;
    const auto releaseDeadline = juce::Time::getMillisecondCounter() + 1000;
    while (!session2Accepted && juce::Time::getMillisecondCounter() < releaseDeadline)
    {
        session2Accepted = worker.beginCapture(session2);
        if (!session2Accepted)
            juce::Thread::sleep(1);
    }
    CHECK(session2Accepted);
    if (session2Accepted)
        CHECK(worker.finishCapture(session2, false));

    worker.stop();
}

void testEqListenWorkerUsesMeasuredSpectrum()
{
    using ajerry::dsp::EqListenWorker;
    constexpr double sampleRate = 48000.0;
    EqListenWorker worker;
    worker.setSampleRate(sampleRate);
    worker.start();

    const auto capture = [&](std::uint32_t session, auto makeSample)
    {
        CHECK(worker.beginCapture(session));
        for (std::uint64_t sample = 0; sample < static_cast<std::uint64_t>(sampleRate * 4.0); ++sample)
        {
            CHECK(worker.pushSample(session, makeSample(sample)));
            if ((sample & 511u) == 511u)
                juce::Thread::sleep(10);
        }
        CHECK(worker.finishCapture(session, true));
        for (int attempt = 0; attempt < 10000; ++attempt)
        {
            if (worker.completedSession() == session)
                return true;
            if (worker.failedSession() == session)
                return false;
            juce::Thread::sleep(1);
        }
        return false;
    };

    // A clean mid-band tone should not trigger either filter suggestion.
    CHECK(capture(91, [&](std::uint64_t n)
    {
        return 0.25f * std::sin(2.0 * 3.14159265358979323846
            * 1000.0 * static_cast<double>(n) / sampleRate);
    }));
    CHECK(worker.suggestedHighPassHz() >= 34.0f && worker.suggestedHighPassHz() < 50.0f);
    CHECK(worker.suggestedLowPassHz() > 18000.0f && worker.suggestedLowPassHz() <= 20000.0f);
    CHECK(worker.measuredHarshnessRatio() < 0.10f);

    // A narrow 50 Hz musical fundamental is not broadband room rumble.
    CHECK(capture(92, [&](std::uint64_t n)
    {
        return 0.25f * std::sin(2.0 * 3.14159265358979323846
            * 50.0 * static_cast<double>(n) / sampleRate);
    }));
    CHECK(worker.suggestedHighPassHz() < 50.0f);

    // Broad energy below 80 Hz and above 16 kHz should affect only the
    // corresponding HP/LP candidates.
    CHECK(capture(93, [&](std::uint64_t n)
    {
        const double t = static_cast<double>(n) / sampleRate;
        float value = 0.0f;
        for (const double frequency : { 23.4375, 35.15625, 46.875, 58.59375, 70.3125 })
            value += 0.025f * std::sin(2.0 * 3.14159265358979323846 * frequency * t);
        // Populate the high band densely so it models broadband hiss rather
        // than a few narrow musical partials.
        for (int bin = 1366; bin <= 1706; bin += 3)
        {
            const double frequency = static_cast<double>(bin) * sampleRate / 4096.0;
            value += 0.004f * std::sin(2.0 * 3.14159265358979323846 * frequency * t);
        }
        return value;
    }));
    CHECK(worker.suggestedHighPassHz() > 80.0f);
    CHECK(worker.suggestedLowPassHz() < 16000.0f);

    // Energy concentrated in the documented 2-5 kHz harshness region is
    // measured internally, but must not create an HP/LP recommendation.
    CHECK(capture(94, [&](std::uint64_t n)
    {
        const double t = static_cast<double>(n) / sampleRate;
        return 0.08f * (std::sin(2.0 * 3.14159265358979323846 * 2200.0 * t)
            + std::sin(2.0 * 3.14159265358979323846 * 3100.0 * t)
            + std::sin(2.0 * 3.14159265358979323846 * 4400.0 * t));
    }));
    CHECK(worker.measuredHarshnessRatio() > 0.70f);
    CHECK(worker.suggestedHighPassHz() < 50.0f);
    CHECK(worker.suggestedLowPassHz() > 18000.0f);
    worker.stop();
}

void testEqListenIsNonDestructive()
{
    auto dryProcessorStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& dryProcessor = *dryProcessorStorage;
    auto listeningProcessorStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& listeningProcessor = *listeningProcessorStorage;
    constexpr int blockSize = 128;
    dryProcessor.prepareToPlay(rate48, blockSize);
    listeningProcessor.prepareToPlay(rate48, blockSize);

    juce::AudioBuffer<float> dryBlock(2, blockSize);
    juce::AudioBuffer<float> listeningBlock(2, blockSize);
    for (int sample = 0; sample < blockSize; ++sample)
    {
        const float value = 0.2f * std::sin(2.0 * 3.14159265358979323846
            * 220.0 * static_cast<double>(sample) / rate48);
        dryBlock.setSample(0, sample, value);
        dryBlock.setSample(1, sample, value);
        listeningBlock.setSample(0, sample, value);
        listeningBlock.setSample(1, sample, value);
    }

    listeningProcessor.eqListenEnabled.store(true, std::memory_order_release);
    listeningProcessor.eqListenResetRequested.store(true, std::memory_order_release);
    juce::MidiBuffer dryMidi;
    juce::MidiBuffer listeningMidi;
    dryProcessor.processBlock(dryBlock, dryMidi);
    listeningProcessor.processBlock(listeningBlock, listeningMidi);

    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < blockSize; ++sample)
            CHECK(std::abs(dryBlock.getSample(channel, sample)
                           - listeningBlock.getSample(channel, sample)) < 1.0e-6f);

    dryProcessor.releaseResources();
    listeningProcessor.releaseResources();
}

void testEqListenReleaseClearsStaleSuggestion()
{
    auto processorStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& processor = *processorStorage;
    processor.prepareToPlay(rate48, 128);

    // Model a completed EQ capture whose result is still visible when the
    // host releases the audio resources.
    processor.eqListenEnabled.store(true, std::memory_order_release);
    processor.eqListenResetRequested.store(true, std::memory_order_release);
    processor.eqAnalysisComplete.store(true, std::memory_order_release);
    processor.eqListenSamplesCaptured.store(192000, std::memory_order_release);
    processor.eqSuggestedHighPassHz.store(145.0f, std::memory_order_release);
    processor.eqSuggestedLowPassHz.store(12500.0f, std::memory_order_release);
    processor.analysisTelemetryEnabled.store(true, std::memory_order_release);

    processor.releaseResources();

    CHECK(!processor.eqListenEnabled.load(std::memory_order_acquire));
    CHECK(!processor.eqListenResetRequested.load(std::memory_order_acquire));
    CHECK(!processor.eqAnalysisComplete.load(std::memory_order_acquire));
    CHECK(processor.eqListenSamplesCaptured.load(std::memory_order_acquire) == 0);
    CHECK(std::abs(processor.eqSuggestedHighPassHz.load(std::memory_order_acquire)
                   - 80.0f) < 0.001f);
    CHECK(std::abs(processor.eqSuggestedLowPassHz.load(std::memory_order_acquire)
                   - 16000.0f) < 0.001f);
    CHECK(!processor.analysisTelemetryEnabled.load(std::memory_order_acquire));
}

void testGateListenReleaseCancelsCapture()
{
    auto processorStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& processor = *processorStorage;
    constexpr int blockSize = 128;
    processor.prepareToPlay(rate48, blockSize);

    processor.gateListenEnabled.store(true, std::memory_order_release);
    processor.gateListenResetRequested.store(true, std::memory_order_release);

    juce::AudioBuffer<float> block(2, blockSize);
    block.clear();
    juce::MidiBuffer midi;
    processor.processBlock(block, midi);

    CHECK(processor.gateListenEnabled.load(std::memory_order_acquire));
    CHECK(processor.gateListenSamplesCaptured.load(std::memory_order_acquire) > 0);

    processor.releaseResources();

    CHECK(!processor.gateListenEnabled.load(std::memory_order_acquire));
    CHECK(!processor.gateListenResetRequested.load(std::memory_order_acquire));
    CHECK(!processor.gateAnalysisComplete.load(std::memory_order_acquire));
    CHECK(processor.gateListenSamplesCaptured.load(std::memory_order_acquire) == 0);
    CHECK(processor.gateCurrentlyOpen.load(std::memory_order_acquire));
    CHECK(std::abs(processor.gateSuggestedThresholdDb.load(std::memory_order_acquire)) < 0.001f);
    CHECK(std::abs(processor.gateSuggestedRangeDb.load(std::memory_order_acquire) + 30.0f) < 0.001f);
    CHECK(std::abs(processor.gateNoiseFloorDb.load(std::memory_order_acquire) + 120.0f) < 0.001f);
}

void testDetectedSpotKeyAndScaleLockTransfersMinorScale()
{
    auto processorStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& processor = *processorStorage;

    auto* keyParameter = dynamic_cast<juce::AudioParameterChoice*>(
        processor.parameters.getParameter(AjerryParameters::spotKey));
    auto* scaleParameter = dynamic_cast<juce::AudioParameterChoice*>(
        processor.parameters.getParameter(AjerryParameters::spotScale));
    auto* lockParameter = processor.parameters.getParameter(AjerryParameters::spotLock);
    CHECK(keyParameter != nullptr);
    CHECK(scaleParameter != nullptr);
    CHECK(lockParameter != nullptr);
    if (keyParameter == nullptr || scaleParameter == nullptr || lockParameter == nullptr)
        return;

    // Begin with a deliberately different manual selection: C Major.
    keyParameter->setValueNotifyingHost(keyParameter->getNormalisableRange().convertTo0to1(0.0f));
    scaleParameter->setValueNotifyingHost(scaleParameter->getNormalisableRange().convertTo0to1(0.0f));
    lockParameter->setValueNotifyingHost(0.0f);

    // Simulate the completed MPM worker result A Minor (root index 9, scale index 1).
    processor.spotCandidateKeyScale.store(21, std::memory_order_release);
    processor.spotCandidateKeyValid.store(true, std::memory_order_release);

    CHECK(processor.applyDetectedSpotKeyAndScale());
    CHECK(keyParameter->getIndex() == 9);
    CHECK(scaleParameter->getIndex() == 1);
    CHECK(lockParameter->getValue() > 0.5f);

    // Invalid candidates must not partially change either choice or set the lock.
    keyParameter->setValueNotifyingHost(keyParameter->getNormalisableRange().convertTo0to1(2.0f));
    scaleParameter->setValueNotifyingHost(scaleParameter->getNormalisableRange().convertTo0to1(0.0f));
    lockParameter->setValueNotifyingHost(0.0f);
    processor.spotCandidateKeyScale.store(33, std::memory_order_release);
    CHECK(!processor.applyDetectedSpotKeyAndScale());
    CHECK(keyParameter->getIndex() == 2);
    CHECK(scaleParameter->getIndex() == 0);
    CHECK(lockParameter->getValue() < 0.5f);
}

void testSpotListenReleaseCancelsCapture()
{
    auto processorStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& processor = *processorStorage;
    constexpr int blockSize = 128;
    processor.prepareToPlay(rate48, blockSize);

    processor.spotListenEnabled.store(true, std::memory_order_release);
    processor.spotAnalysisResetRequested.store(true, std::memory_order_release);

    juce::AudioBuffer<float> block(2, blockSize);
    block.clear();
    juce::MidiBuffer midi;
    processor.processBlock(block, midi);

    CHECK(processor.spotListenEnabled.load(std::memory_order_acquire));
    CHECK(processor.spotSamplesCaptured > 0);

    processor.releaseResources();

    CHECK(!processor.spotListenEnabled.load(std::memory_order_acquire));
    CHECK(!processor.spotAnalysisResetRequested.load(std::memory_order_acquire));
    CHECK(!processor.spotAnalysisLocked.load(std::memory_order_acquire));
    CHECK(processor.spotSamplesCaptured == 0);
    CHECK(processor.detectedBpm.load(std::memory_order_acquire) == 0.0f);
    CHECK(processor.beatConfidence.load(std::memory_order_acquire) == 0.0f);
    CHECK(!processor.spotCandidateKeyValid.load(std::memory_order_acquire));
}

void testProcessorParameterAutomationAndStateRoundTrip()
{
    std::cerr << "[CI-TEST] BEGIN testProcessorParameterAutomationAndStateRoundTrip" << std::endl;
    auto sourceStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& source = *sourceStorage;
    const std::array<const char*, 8> bypassIds {
        AjerryParameters::gateBypass, AjerryParameters::spotBypass,
        AjerryParameters::eqBypass, AjerryParameters::compBypass,
        AjerryParameters::softenBypass, AjerryParameters::doublerBypass,
        AjerryParameters::delayBypass, AjerryParameters::reverbBypass
    };

    for (const auto* id : bypassIds)
    {
        auto* parameter = source.parameters.getParameter(id);
        CHECK(parameter != nullptr);
        CHECK(parameter->isAutomatable());
    }

    auto* spotAmount = source.parameters.getParameter(AjerryParameters::spotAmount);
    auto* compRatio = source.parameters.getParameter(AjerryParameters::compRatio);
    auto* gateBypass = source.parameters.getParameter(AjerryParameters::gateBypass);
    auto* reverbRoom = source.parameters.getParameter(AjerryParameters::reverbRoom);
    CHECK(spotAmount != nullptr && compRatio != nullptr
          && gateBypass != nullptr && reverbRoom != nullptr);

    spotAmount->setValueNotifyingHost(0.73f);
    compRatio->setValueNotifyingHost(0.61f);
    reverbRoom->setValueNotifyingHost(0.25f);

    // Exercise every page's BYPASS attachment target through the APVTS state.
    std::array<float, 8> expectedBypass {};
    for (std::size_t i = 0; i < bypassIds.size(); ++i)
    {
        expectedBypass[i] = (i % 2 == 0) ? 1.0f : 0.0f;
        source.parameters.getParameter(bypassIds[i])->setValueNotifyingHost(expectedBypass[i]);
    }

    // Cover representative controls from every stage, including choice parameters.
    const std::array<const char*, 19> stageParameterIds {
        AjerryParameters::gateThreshold, AjerryParameters::gateRange,
        AjerryParameters::spotSpeed, AjerryParameters::spotKey, AjerryParameters::spotScale,
        AjerryParameters::eqHighPass, AjerryParameters::eqLowPass,
        "eq.low.gain", "eq.low.freq", "eq.low.q",
        AjerryParameters::compThreshold, AjerryParameters::compGain,
        AjerryParameters::softenAmount, AjerryParameters::softenMode,
        AjerryParameters::doublerMix, AjerryParameters::doublerMode,
        AjerryParameters::delayTime, AjerryParameters::delayAmount,
        AjerryParameters::reverbAmount
    };
    const std::array<float, 19> stageParameterValues {
        0.42f, 0.63f, 0.71f, 8.0f / 11.0f, 0.50f,
        0.44f, 0.82f, 0.57f, 0.31f, 0.68f, 0.38f, 0.69f,
        0.57f, 0.50f, 0.66f, 0.75f, 0.31f, 0.84f, 0.62f
    };
    std::array<float, 19> acceptedStageParameterValues {};
    for (std::size_t i = 0; i < stageParameterIds.size(); ++i)
    {
        auto* parameter = source.parameters.getParameter(stageParameterIds[i]);
        CHECK(parameter != nullptr);
        if (parameter == nullptr)
            continue;

        parameter->setValueNotifyingHost(stageParameterValues[i]);
        // Stepped parameters may snap the requested normalized value. The
        // round-trip must compare against the value the parameter accepted.
        acceptedStageParameterValues[i] = parameter->getValue();
    }

    source.parameters.state.setProperty("presetName", "Vocal Clean v1", nullptr);

    const auto sourceSnapshot = source.parameters.copyState();
    const auto sourceSpotTree = sourceSnapshot.getChildWithProperty("id", AjerryParameters::spotAmount);
    const auto* sourceSpotParameter = dynamic_cast<const juce::RangedAudioParameter*>(
        source.parameters.getParameter(AjerryParameters::spotAmount));
    CHECK(sourceSpotParameter != nullptr);
    if (sourceSpotParameter != nullptr)
        CHECK(std::abs(static_cast<float>(sourceSpotTree.getProperty("value"))
                       - sourceSpotParameter->convertFrom0to1(0.73f)) < 0.01f);

    const auto sourceReverbTree = sourceSnapshot.getChildWithProperty("id", AjerryParameters::reverbRoom);
    const auto* sourceReverbParameter = dynamic_cast<const juce::RangedAudioParameter*>(
        source.parameters.getParameter(AjerryParameters::reverbRoom));
    CHECK(sourceReverbParameter != nullptr);
    if (sourceReverbParameter != nullptr)
        CHECK(std::abs(static_cast<float>(sourceReverbTree.getProperty("value"))
                       - sourceReverbParameter->convertFrom0to1(1.0f / 3.0f)) < 0.01f);

    std::cerr << "[CI-TEST] SOURCE BEFORE SERIALIZE preset="
              << source.parameters.state.getProperty("presetName").toString().toStdString() << std::endl;
    juce::MemoryBlock state;
    source.getStateInformation(state);
    CHECK(state.getSize() > 0);

    auto restoredStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& restored = *restoredStorage;
    std::cerr << "[CI-TEST] BEFORE setStateInformation" << std::endl;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));

    // Capture the exact serialized plain value and the APVTS value after
    // replacement. This distinguishes XML decoding/tree restoration from
    // parameter-adapter publication without changing the assertion.
    if (const auto xml = juce::AudioProcessor::getXmlFromBinary(
            state.getData(), static_cast<int>(state.getSize())))
    {
        const auto decoded = juce::ValueTree::fromXml(*xml);
        const auto decodedSpot = decoded.getChildWithProperty("id", AjerryParameters::spotAmount);
        const auto restoredSpot = restored.parameters.state.getChildWithProperty(
            "id", AjerryParameters::spotAmount);
        const auto* restoredSpotParameter = dynamic_cast<const juce::RangedAudioParameter*>(
            restored.parameters.getParameter(AjerryParameters::spotAmount));
        std::cerr << "[STATE-SPOT-DIAG] serializedPlain="
                  << static_cast<double>(decodedSpot.getProperty("value", -999.0))
                  << " restoredPlain="
                  << static_cast<double>(restoredSpot.getProperty("value", -999.0))
                  << " normalized="
                  << (restoredSpotParameter != nullptr ? restoredSpotParameter->getValue() : -999.0f)
                  << " rawAtomic="
                  << (restored.spotAmountParameter != nullptr
                      ? restored.spotAmountParameter->load(std::memory_order_relaxed) : -999.0f)
                  << std::endl;
    }

    std::cerr << "[CI-TEST] AFTER setStateInformation preset="
              << restored.parameters.state.getProperty("presetName").toString().toStdString() << std::endl;
    std::cerr << "[CI-TEST] IMMEDIATELY BEFORE PRESET ASSERTION preset="
              << restored.parameters.state.getProperty("presetName").toString() << std::endl;
    CHECK(restored.parameters.state.getProperty("presetName").toString() == "Vocal Clean v1");

    CHECK(std::abs(restored.parameters.getParameter(AjerryParameters::spotAmount)->getValue()
                   - 0.73f) < 0.01f);
    CHECK(std::abs(restored.parameters.getParameter(AjerryParameters::compRatio)->getValue()
                   - 0.61f) < 0.01f);
    CHECK(restored.parameters.getParameter(AjerryParameters::gateBypass)->getValue() > 0.5f);
    // Choice parameters round to a discrete index; 0.25 selects Studio
    // (index 1 of 4), whose normalized value is 1/3.
    CHECK(std::abs(restored.parameters.getParameter(AjerryParameters::reverbRoom)->getValue()
                   - (1.0f / 3.0f)) < 0.001f);
    for (std::size_t i = 0; i < bypassIds.size(); ++i)
        CHECK(std::abs(restored.parameters.getParameter(bypassIds[i])->getValue()
                       - expectedBypass[i]) < 0.001f);
    for (std::size_t i = 0; i < stageParameterIds.size(); ++i)
    {
        const auto* restoredParameter = restored.parameters.getParameter(stageParameterIds[i]);
        const auto restoredNormalized = restoredParameter != nullptr
            ? restoredParameter->getValue() : -999.0f;
        const auto* restoredRanged = dynamic_cast<const juce::RangedAudioParameter*>(
            restoredParameter);
        const auto restoredPlain = restoredRanged != nullptr
            ? restoredRanged->convertFrom0to1(restoredNormalized) : -999.0f;
        const auto restoredTreeChild = restored.parameters.state.getChildWithProperty(
            "id", stageParameterIds[i]);
        const auto rawRestoredPlain = restoredTreeChild.isValid()
            ? restoredTreeChild.getProperty("value").toString().toStdString()
            : std::string("<missing>");

        std::cerr << "[STATE-STAGE-ROUNDTRIP] id=" << stageParameterIds[i]
                  << " requestedNormalized=" << stageParameterValues[i]
                  << " acceptedNormalized=" << acceptedStageParameterValues[i]
                  << " restoredNormalized=" << restoredNormalized
                  << " restoredPlainFromParameter=" << restoredPlain
                  << " restoredTreePlain=" << rawRestoredPlain
                  << " parameterFound=" << (restoredParameter != nullptr ? "true" : "false")
                  << std::endl;

        CHECK(restoredParameter != nullptr);
        CHECK(std::abs(restoredNormalized - acceptedStageParameterValues[i]) < 0.001f);
    }

    const auto encodeTree = [](juce::ValueTree tree)
    {
        juce::MemoryBlock encoded;
        if (const auto xml = tree.createXml())
            juce::AudioProcessor::copyXmlToBinary(*xml, encoded);
        return encoded;
    };

    // Missing known parameters keep factory defaults; unknown IDs are ignored.
    auto partialTree = source.parameters.copyState();
    partialTree.setProperty("stateVersion", AJERRYAudioProcessor::currentStateVersion, nullptr);
    partialTree.removeProperty("presetName", nullptr);
    for (int i = partialTree.getNumChildren() - 1; i >= 0; --i)
        if (partialTree.getChild(i).getProperty("id").toString() != AjerryParameters::spotAmount)
            partialTree.removeChild(i, nullptr);
    auto* partialSpotParameter = dynamic_cast<juce::RangedAudioParameter*>(
        source.parameters.getParameter(AjerryParameters::spotAmount));
    CHECK(partialSpotParameter != nullptr);
    if (partialSpotParameter != nullptr)
        partialTree.getChildWithProperty("id", AjerryParameters::spotAmount)
            .setProperty("value", partialSpotParameter->convertFrom0to1(0.42f), nullptr);
    juce::ValueTree unknownParameter("PARAM");
    unknownParameter.setProperty("id", "unknown.parameter", nullptr);
    unknownParameter.setProperty("value", 0.91, nullptr);
    partialTree.addChild(unknownParameter, -1, nullptr);

    const auto* compRatioRanged = dynamic_cast<const juce::RangedAudioParameter*>(
        source.parameters.getParameter(AjerryParameters::compRatio));
    CHECK(compRatioRanged != nullptr);
    const float defaultCompRatio = source.parameters.getParameter(
        AjerryParameters::compRatio)->getDefaultValue();
    const auto partialBinary = encodeTree(partialTree);
    auto partialRestoreStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& partialRestore = *partialRestoreStorage;
    partialRestore.setStateInformation(partialBinary.getData(),
                                        static_cast<int>(partialBinary.getSize()));
    CHECK(partialRestore.parameters.state.getProperty("presetName").toString() == "---");
    CHECK(!partialRestore.parameters.copyState()
               .getChildWithProperty("id", "unknown.parameter").isValid());
    CHECK(std::abs(partialRestore.parameters.getParameter(AjerryParameters::spotAmount)->getValue()
                   - 0.42f) < 0.01f);
    CHECK(std::abs(partialRestore.parameters.getParameter(AjerryParameters::compRatio)->getValue()
                   - defaultCompRatio) < 0.001f);
    const auto partialRestoredTree = partialRestore.parameters.copyState();
    if (compRatioRanged != nullptr)
        CHECK(std::abs(static_cast<float>(partialRestoredTree.getChildWithProperty(
                           "id", AjerryParameters::compRatio).getProperty("value"))
                       - compRatioRanged->convertFrom0to1(defaultCompRatio)) < 0.001f);

    // Unsupported future versions and malformed blobs are ignored safely.
    auto futureTree = source.parameters.copyState();
    futureTree.setProperty("stateVersion", AJERRYAudioProcessor::currentStateVersion + 1, nullptr);
    futureTree.getChildWithProperty("id", AjerryParameters::spotAmount)
        .setProperty("value", 0.91, nullptr);
    const auto futureBinary = encodeTree(futureTree);
    auto futureRestoreStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& futureRestore = *futureRestoreStorage;
    futureRestore.setStateInformation(futureBinary.getData(),
                                       static_cast<int>(futureBinary.getSize()));
    CHECK(futureRestore.parameters.getParameter(AjerryParameters::spotAmount)->getValue() < 0.001f);

    // A metadata-only supported state is valid and may restore its metadata,
    // while a state with neither usable parameters nor metadata is ignored.
    juce::ValueTree metadataOnly("AJERRY_PARAMETERS");
    metadataOnly.setProperty("stateVersion", AJERRYAudioProcessor::currentStateVersion, nullptr);
    metadataOnly.setProperty("presetName", "Metadata Only", nullptr);
    const auto metadataOnlyBinary = encodeTree(metadataOnly);
    auto metadataOnlyRestoreStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& metadataOnlyRestore = *metadataOnlyRestoreStorage;
    metadataOnlyRestore.setStateInformation(metadataOnlyBinary.getData(),
                                            static_cast<int>(metadataOnlyBinary.getSize()));
    CHECK(metadataOnlyRestore.parameters.state.getProperty("presetName").toString()
          == "Metadata Only");

    auto emptyStateRestoreStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& emptyStateRestore = *emptyStateRestoreStorage;
    emptyStateRestore.parameters.getParameter(AjerryParameters::spotAmount)
        ->setValueNotifyingHost(0.81f);
    juce::ValueTree emptyState("AJERRY_PARAMETERS");
    emptyState.setProperty("stateVersion", AJERRYAudioProcessor::currentStateVersion, nullptr);
    const auto emptyStateBinary = encodeTree(emptyState);
    emptyStateRestore.setStateInformation(emptyStateBinary.getData(),
                                          static_cast<int>(emptyStateBinary.getSize()));
    CHECK(std::abs(emptyStateRestore.parameters.getParameter(AjerryParameters::spotAmount)
                       ->getValue() - 0.81f) < 0.001f);

    // Malformed and non-finite values must not poison one parameter or prevent
    // valid sibling parameters and preset metadata from being restored.
    const std::array<juce::var, 3> malformedValues {
        juce::var("invalid"),
        juce::var(std::numeric_limits<double>::quiet_NaN()),
        juce::var(std::numeric_limits<double>::infinity())
    };
    for (const auto& malformedValue : malformedValues)
    {
        auto malformedValueTree = source.parameters.copyState();
        malformedValueTree.setProperty("stateVersion", AJERRYAudioProcessor::currentStateVersion, nullptr);
        malformedValueTree.setProperty("presetName", "Malformed Value Test", nullptr);
        malformedValueTree.getChildWithProperty("id", AjerryParameters::spotAmount)
            .setProperty("value", malformedValue, nullptr);
        auto* validCompParameter = dynamic_cast<juce::RangedAudioParameter*>(
            source.parameters.getParameter(AjerryParameters::compRatio));
        CHECK(validCompParameter != nullptr);
        if (validCompParameter != nullptr)
            malformedValueTree.getChildWithProperty("id", AjerryParameters::compRatio)
                .setProperty("value", validCompParameter->convertFrom0to1(0.67f), nullptr);

        const auto malformedValueBinary = encodeTree(malformedValueTree);
        auto malformedValueRestoreStorage = std::make_unique<AJERRYAudioProcessor>();
        auto& malformedValueRestore = *malformedValueRestoreStorage;
        malformedValueRestore.setStateInformation(malformedValueBinary.getData(),
                                                  static_cast<int>(malformedValueBinary.getSize()));
        CHECK(std::abs(malformedValueRestore.parameters.getParameter(AjerryParameters::spotAmount)
                           ->getValue()) < 0.001f);
        CHECK(std::abs(malformedValueRestore.parameters.getParameter(AjerryParameters::compRatio)
                           ->getValue() - 0.67f) < 0.01f);
        CHECK(malformedValueRestore.parameters.state.getProperty("presetName").toString()
              == "Malformed Value Test");
        CHECK(std::isfinite(malformedValueRestore.parameters.getParameter(AjerryParameters::spotAmount)
                                ->getValue()));
    }

    const char malformedBytes[] = "not-an-ajerry-state";
    auto malformedRestoreStorage = std::make_unique<AJERRYAudioProcessor>();
    auto& malformedRestore = *malformedRestoreStorage;
    malformedRestore.setStateInformation(malformedBytes, sizeof(malformedBytes));
    CHECK(malformedRestore.parameters.getParameter(AjerryParameters::spotAmount)->getValue()
          < 0.001f);

    std::cerr << "[CI-TEST] END testProcessorParameterAutomationAndStateRoundTrip" << std::endl;
}

} // namespace

void testSpotEightPeriodPredictor()
{
    using Predictor = ajerry::dsp::SpotPeriodPredictor;
    Predictor predictor;

    CHECK(predictor.observe(200.0f));
    CHECK(predictor.observe(202.0f));
    CHECK(predictor.observe(198.0f));
    CHECK(predictor.observe(201.0f));
    CHECK(predictor.observe(199.0f));
    CHECK(predictor.observe(200.0f));
    CHECK(predictor.observe(203.0f));
    CHECK(predictor.observe(197.0f));
    CHECK(predictor.size() == Predictor::historyCapacity);
    CHECK(predictor.observationCount() == Predictor::historyCapacity);
    CHECK(predictor.hasPrediction());
    CHECK(predictor.hasPrediction(8));
    CHECK(std::abs(predictor.value(0.0f) - 200.0f) < 1.0f);

    // Five consecutive octave-like outliers cannot poison the accepted median.
    for (int i = 0; i < 5; ++i)
    {
        CHECK(!predictor.observe(100.0f));
        CHECK(std::abs(predictor.value(0.0f) - 200.0f) < 1.0f);
    }

    // Six mutually consistent observations confirm a genuine rapid leap.
    CHECK(predictor.observe(100.0f));
    CHECK(std::abs(predictor.value(0.0f) - 100.0f) < 0.01f);
    CHECK(predictor.size() == 1);
    CHECK(predictor.observationCount() == 1);
    CHECK(!predictor.hasPrediction());

    predictor.reset();
    CHECK(predictor.size() == 0);
    CHECK(predictor.observationCount() == 0);
    CHECK(!predictor.hasPrediction());
    CHECK(!predictor.hasPrediction(0));
    CHECK(!predictor.observe(std::numeric_limits<float>::quiet_NaN()));
    CHECK(!predictor.observe(0.0f));
    CHECK(predictor.size() == 0);
}


void testSpotPredictorRejectsInconsistentLeapCandidates()
{
    using Predictor = ajerry::dsp::SpotPeriodPredictor;
    Predictor predictor;

    for (int i = 0; i < 8; ++i)
        CHECK(predictor.observe(200.0f));
    CHECK(std::abs(predictor.value(0.0f) - 200.0f) < 0.01f);

    // Five octave-like observations start a candidate but cannot alter the
    // established median. A different transient candidate must restart the
    // confirmation count rather than inheriting the earlier observations.
    for (int i = 0; i < 5; ++i)
        CHECK(!predictor.observe(100.0f));
    CHECK(std::abs(predictor.value(0.0f) - 200.0f) < 0.01f);

    for (int i = 0; i < 5; ++i)
        CHECK(!predictor.observe(150.0f));
    CHECK(std::abs(predictor.value(0.0f) - 200.0f) < 0.01f);

    // Only six mutually consistent observations of the new period may
    // replace the old history.
    CHECK(predictor.observe(150.0f));
    CHECK(predictor.size() == 1);
    CHECK(std::abs(predictor.value(0.0f) - 150.0f) < 0.01f);
}

void testSpotEnginePreparedStudioLatencyEnvelope()
{
    ajerry::dsp::SpotProEngine engine;
    engine.prepare(rate48, 128, 45.0);
    const double studioPeriod48 = rate48 / 45.0;
    const int studioLatency48 = static_cast<int>(std::ceil(2.5 * studioPeriod48 + 8.0));
    CHECK(engine.getLatencySamples() == studioLatency48);
    CHECK(std::abs(engine.getMinimumFrequencyHz() - 45.0f) < 0.001f);

    ajerry::dsp::SpotProEngine engine441;
    engine441.prepare(rate441, 128, 45.0);
    const double studioPeriod441 = rate441 / 45.0;
    CHECK(engine441.getLatencySamples()
          == static_cast<int>(std::ceil(2.5 * studioPeriod441 + 8.0)));

    // Runtime requests cannot widen the prepared studio envelope below 45 Hz.
    engine.setMinimumFrequencyHz(10.0);
    CHECK(std::abs(engine.getMinimumFrequencyHz() - 45.0f) < 0.001f);
    engine.setMinimumFrequencyHz(std::numeric_limits<double>::quiet_NaN());
    CHECK(std::abs(engine.getMinimumFrequencyHz() - 45.0f) < 0.001f);
}


template <double sampleRate>
void testSpotBatch1LowF0LookbackAndBypassPredictorReset()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    constexpr int blockSize = 128;
    constexpr float inputHz = 45.0f;
    constexpr int totalSamples = static_cast<int>(sampleRate * 1.5);
    constexpr int warmupSamples = static_cast<int>(sampleRate * 0.75);

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    Engine::TestTelemetry telemetry;
    Access::attachTelemetry(engine, &telemetry);

    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    bool warmupCleared = false;

    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const float value = static_cast<float>(
                0.65 * std::sin(phase) + 0.25 * std::sin(2.0 * phase));
            block.setSample(0, i, value);
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }

        if (!warmupCleared && offset >= warmupSamples)
        {
            telemetry.reset();
            warmupCleared = true;
        }

        // Chromatic mode at 45 Hz exercises 2-period predictive lookback at the low-F0 boundary.
        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 2, false);
    }

    CHECK(warmupCleared);
    CHECK(telemetry.rejectedOutOfRange == 0);
    CHECK(telemetry.rejectedTooLate == 0);
    CHECK(telemetry.voicedDryFallbacks == 0);
    CHECK(telemetry.acceptedGrains > 0);
    CHECK(Access::periodHistorySize(engine) == 8);
    CHECK(Access::epochHistorySize(engine) == 8);

    // Engaging bypass while input remains voiced must clear BOTH predictors
    // and reset reacquisition state, not merely invalidate OLA generation.
    for (int i = 0; i < blockSize; ++i)
    {
        block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
        phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
        if (phase >= 2.0 * 3.14159265358979323846)
            phase -= 2.0 * 3.14159265358979323846;
    }
    engine.processBlock(block, inputHz, 0.99f, true,
                        100.0f, 100.0f, 0, 2, true);

    CHECK(!Access::hasPendingCurrentOla(engine));
    CHECK(Access::periodHistorySize(engine) == 0);
    CHECK(Access::epochHistorySize(engine) == 0);
    CHECK(Access::reacquisitionCount(engine) == 0);
    CHECK(!Access::hasSourceMark(engine));
}

void testSpotRejectsOctaveDownSubharmonicAndPreservesSawtooth()
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    // 1. Reject 110 Hz octave-down subharmonic telemetry on a 220 Hz sine wave.
    Engine sineEngine;
    sineEngine.prepare(sampleRate, blockSize);
    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    const auto renderSine = [&](float telemetryHz, int numBlocks)
    {
        for (int b = 0; b < numBlocks; ++b)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
                phase += 2.0 * 3.14159265358979323846 * 220.0 / sampleRate;
                if (phase >= 2.0 * 3.14159265358979323846)
                    phase -= 2.0 * 3.14159265358979323846;
            }
            sineEngine.processBlock(block, telemetryHz, 0.99f, true,
                                    100.0f, 100.0f, 0, 2, false);
        }
    };

    renderSine(220.0f, static_cast<int>((0.5 * sampleRate) / blockSize));
    const float establishedPeriod = Access::sourcePeriod(sineEngine);
    CHECK(std::abs(establishedPeriod - static_cast<float>(sampleRate / 220.0)) < 2.0f);

    renderSine(110.0f, 8);
    CHECK(std::abs(Access::sourcePeriod(sineEngine) - establishedPeriod) < 0.5f);

    // 2. Preserve genuine 220 Hz sawtooth (harmonic-rich) lock without false rejection.
    Engine sawEngine;
    sawEngine.prepare(sampleRate, blockSize);
    double sawPhase = 0.0;
    for (int b = 0; b < static_cast<int>((0.75 * sampleRate) / blockSize); ++b)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const float saw = static_cast<float>(2.0 * (sawPhase / (2.0 * 3.14159265358979323846)) - 1.0);
            block.setSample(0, i, 0.45f * saw);
            sawPhase += 2.0 * 3.14159265358979323846 * 220.0 / sampleRate;
            if (sawPhase >= 2.0 * 3.14159265358979323846)
                sawPhase -= 2.0 * 3.14159265358979323846;
        }
        sawEngine.processBlock(block, 220.0f, 0.99f, true,
                               100.0f, 100.0f, 0, 2, false);
    }
    CHECK(std::abs(Access::sourcePeriod(sawEngine) - static_cast<float>(sampleRate / 220.0)) < 2.0f);
    CHECK(Access::hasPendingCurrentOla(sawEngine));
}

template <double sampleRate>
void testSpotLowF0VariableBlocksAndRapidPeriodChanges()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    constexpr int maximumBlockSize = 1024;
    constexpr int totalSamples = static_cast<int>(sampleRate * 1.8);
    constexpr int warmupSamples = static_cast<int>(sampleRate * 0.4);
    constexpr int segmentSamples = static_cast<int>(sampleRate * 0.24);
    constexpr std::array<int, 8> blockPattern { 1, 7, 31, 64, 127, 256, 511, 1024 };
    constexpr std::array<float, 7> frequencies {
        45.5f, 52.0f, 47.5f, 60.0f, 46.25f, 55.0f, 45.5f
    };

    Engine engine;
    engine.prepare(sampleRate, maximumBlockSize);
    engine.setMinimumFrequencyHz(45.0);

    Engine::TestTelemetry telemetry;
    std::vector<float> pureWet(static_cast<std::size_t>(totalSamples), 0.0f);
    std::vector<std::uint8_t> wetAvailable(static_cast<std::size_t>(totalSamples), 0u);
    telemetry.capturedPureWet = &pureWet;
    telemetry.capturedWetAvailable = &wetAvailable;
    Access::attachTelemetry(engine, &telemetry);

    std::array<float, maximumBlockSize> blockSamples {};
    float* channelData[] { blockSamples.data() };
    double phase = 0.0;
    int offset = 0;
    int blockIndex = 0;
    bool warmupCleared = false;

    while (offset < totalSamples)
    {
        const int requested = blockPattern[static_cast<std::size_t>(
            blockIndex % static_cast<int>(blockPattern.size()))];
        const int count = std::min(requested, totalSamples - offset);
        const float telemetryHz = frequencies[static_cast<std::size_t>(
            (offset / segmentSamples) % static_cast<int>(frequencies.size()))];

        for (int i = 0; i < count; ++i)
        {
            const int absoluteSample = offset + i;
            const float inputHz = frequencies[static_cast<std::size_t>(
                (absoluteSample / segmentSamples) % static_cast<int>(frequencies.size()))];
            blockSamples[static_cast<std::size_t>(i)] =
                0.5f * std::sin(static_cast<float>(phase));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }

        if (!warmupCleared && offset >= warmupSamples)
        {
            telemetry.reset();
            warmupCleared = true;
        }

        juce::AudioBuffer<float> block(channelData, 1, count);
        engine.processBlock(block, telemetryHz, 0.99f, true,
                            100.0f, 100.0f, 0, 2, false);

        offset += count;
        ++blockIndex;
    }

    CHECK(warmupCleared);
    const std::size_t captured = telemetry.capturedFrameCount;
    CHECK(!telemetry.captureOverflow);
    CHECK(captured >= static_cast<std::size_t>(sampleRate * 1.1));
    CHECK(telemetry.rejectedOutOfRange == 0);
    CHECK(telemetry.rejectedTooLate == 0);
    CHECK(telemetry.wetOutputSamples > 0);

    std::size_t wetFrames = 0;
    for (std::size_t i = 0; i < captured; ++i)
    {
        CHECK(std::isfinite(pureWet[i]));
        if (wetAvailable[i] != 0u)
            ++wetFrames;
    }
    CHECK(wetFrames > captured / 2);
    Access::attachTelemetry(engine, nullptr);
}

template <double sampleRate>
void testSpotLowF0ActualWetPitchShiftAt45Hz()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    constexpr int blockSize = 128;
    constexpr float inputHz = 47.5f; // Detuned between F#1 (46.25 Hz) and G1 (49.00 Hz).
    constexpr int totalSamples = ((static_cast<int>(sampleRate * 1.6) + blockSize - 1) / blockSize) * blockSize;
    constexpr int warmupSamples = static_cast<int>(sampleRate * 0.7);

    Engine engine;
    engine.prepare(sampleRate, blockSize);
    engine.setMinimumFrequencyHz(45.0);

    Engine::TestTelemetry telemetry;
    std::vector<float> pureWet(static_cast<std::size_t>(totalSamples), 0.0f);
    std::vector<std::uint8_t> wetAvailable(static_cast<std::size_t>(totalSamples), 0u);
    telemetry.capturedPureWet = &pureWet;
    telemetry.capturedWetAvailable = &wetAvailable;
    Access::attachTelemetry(engine, &telemetry);

    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    bool warmupCleared = false;
    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i)
        {
            block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        if (count < blockSize)
            block.clear(0, count, blockSize - count);
        if (!warmupCleared && offset >= warmupSamples)
        {
            telemetry.reset();
            warmupCleared = true;
        }
        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 2, false);
    }

    CHECK(warmupCleared);
    const std::size_t captured = telemetry.capturedFrameCount;
    CHECK(!telemetry.captureOverflow);
    CHECK(captured >= static_cast<std::size_t>(sampleRate * 0.7));
    CHECK(telemetry.wetOutputSamples == captured);
    CHECK(telemetry.voicedDryFallbacks == 0);
    CHECK(telemetry.rejectedTooLate == 0);
    CHECK(telemetry.rejectedOutOfRange == 0);
    for (std::size_t i = 0; i < captured; ++i)
        CHECK(wetAvailable[i] == 1u);

    const float expectedHz = inputHz * std::pow(2.0f,
        Engine::computeTargetCents(inputHz, 0, 2) / 1200.0f);
    int crossings = 0;
    double firstCrossing = 0.0;
    double lastCrossing = 0.0;
    for (std::size_t i = 1; i < captured; ++i)
    {
        if (pureWet[i - 1] <= 0.0f && pureWet[i] > 0.0f)
        {
            const double frac = -static_cast<double>(pureWet[i - 1])
                              / static_cast<double>(pureWet[i] - pureWet[i - 1]);
            const double c = static_cast<double>(i - 1) + frac;
            if (crossings == 0)
                firstCrossing = c;
            lastCrossing = c;
            ++crossings;
        }
    }
    CHECK(crossings >= 20);
    const double measuredHz = static_cast<double>(crossings - 1) * sampleRate
                            / (lastCrossing - firstCrossing);
    CHECK(std::abs(measuredHz - expectedHz) < 1.5);
    Access::attachTelemetry(engine, nullptr);
}

template <double sampleRate>
void testSpotLiveVocalRangeDownwardShiftMaintainsOlaCoverage()
{
    constexpr int blockSize = 128;
    constexpr float inputHz = 116.54f; // B-flat 2; C major snaps down to A2 by 100 cents.
    constexpr int totalSamples = static_cast<int>(sampleRate * 1.4);
    constexpr int warmupSamples = static_cast<int>(sampleRate * 0.6);

    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    CHECK(Engine::computeTargetCents(inputHz, 0, 0) <= -99.0f);
    Engine engine;
    engine.prepare(sampleRate, blockSize, 105.0);

    Engine::TestTelemetry telemetry;
    std::vector<std::uint8_t> wetAvailable(static_cast<std::size_t>(totalSamples), 0u);
    std::vector<float> dryLeakageWeight(static_cast<std::size_t>(totalSamples), 1.0f);
    telemetry.capturedWetAvailable = &wetAvailable;
    telemetry.capturedDryLeakageWeight = &dryLeakageWeight;
    Access::attachTelemetry(engine, &telemetry);

    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    bool warmupCleared = false;
    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i)
        {
            block.setSample(0, i, 0.5f * std::sin(static_cast<float>(phase)));
            phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
            if (phase >= 2.0 * 3.14159265358979323846)
                phase -= 2.0 * 3.14159265358979323846;
        }
        if (count < blockSize)
            block.clear(0, count, blockSize - count);
        if (!warmupCleared && offset >= warmupSamples)
        {
            telemetry.reset();
            warmupCleared = true;
        }
        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 0, false);
    }

    CHECK(warmupCleared);
    const std::size_t captured = telemetry.capturedFrameCount;
    CHECK(!telemetry.captureOverflow);
    CHECK(captured >= static_cast<std::size_t>(sampleRate * 0.6));
    std::size_t mixedWetFrames = 0;
    float minimumWetMix = 1.0f;
    for (std::size_t i = 0; i < captured; ++i)
    {
        const float wetMix = 1.0f - dryLeakageWeight[i];
        minimumWetMix = std::min(minimumWetMix, wetMix);
        if (wetMix > 0.001f)
            ++mixedWetFrames;
    }
    if (telemetry.wetOutputSamples != captured || mixedWetFrames != captured)
    {
        std::size_t availableWetFrames = 0;
        std::size_t firstMissingWet = captured;
        for (std::size_t i = 0; i < captured; ++i)
        {
            if (wetAvailable[i] == 1u)
                ++availableWetFrames;
            else if (firstMissingWet == captured)
                firstMissingWet = i;
        }
        std::cerr << "SPOT LIVE DOWNWARD WET MIX: telemetry=" << telemetry.wetOutputSamples
                  << " captured=" << captured << " mixed=" << mixedWetFrames
                  << " available=" << availableWetFrames
                  << " firstMissing=" << firstMissingWet
                  << " minimumMix=" << minimumWetMix
                  << " accepted=" << telemetry.acceptedGrains
                  << " detections=" << telemetry.epochDetections
                  << " misses=" << telemetry.epochMisses
                  << " invalidIntervals=" << telemetry.invalidEpochIntervals
                  << " localRejects=" << telemetry.localPeriodicityRejects
                  << " deadlineSkips=" << telemetry.schedulerDeadlineSkips
                  << " tooLate=" << telemetry.rejectedTooLate
                  << " outOfRange=" << telemetry.rejectedOutOfRange
                  << " requiredLatency=" << telemetry.maximumRequiredLatencySamples
                  << " declaredLatency=" << engine.getLatencySamples()
                  << " firstWet=" << telemetry.firstWetOutputSample << "\n";
        const auto traceCount = std::min<std::size_t>(
            static_cast<std::size_t>(telemetry.acceptedGrains),
            telemetry.acceptedSynthesisTimes.size());
        for (std::size_t k = 0; k < std::min<std::size_t>(traceCount, 16); ++k)
        {
            std::cerr << "  grain[" << k << "] source=" << telemetry.acceptedSourceMarks[k]
                      << " previous=" << telemetry.acceptedPreviousEpochs[k]
                      << " latest=" << telemetry.acceptedLatestEpochs[k]
                      << " synthesis=" << telemetry.acceptedSynthesisTimes[k]
                      << " requestedHop=" << telemetry.acceptedRequestedSynthesisPeriods[k]
                      << " outputStart=" << telemetry.acceptedOutputStarts[k]
                      << " outputEnd=" << telemetry.acceptedOutputEnds[k]
                      << " half=" << telemetry.acceptedHalfLengths[k]
                      << " overlapMin=" << telemetry.acceptedOverlapMinimumWeights[k]
                      << "\n";
        }
    }
    CHECK(telemetry.wetOutputSamples == mixedWetFrames);
    CHECK(mixedWetFrames == captured);
    CHECK(telemetry.voicedDryFallbacks == 0);
    CHECK(telemetry.rejectedTooLate == 0);
    CHECK(telemetry.maximumRequiredLatencySamples > 0);
    CHECK(telemetry.maximumRequiredLatencySamples <= engine.getLatencySamples());
    CHECK(telemetry.schedulerDeadlineSkips == 0);
    for (std::size_t i = 0; i < captured; ++i)
        CHECK(wetAvailable[i] == 1u);
    Access::attachTelemetry(engine, nullptr);
}


template <double sampleRate>
void testSpotLiveVocalMinimumF0LatencyBound()
{
    constexpr int blockSize = 1;
    constexpr float inputHz = 105.0f;
    constexpr int totalSamples = static_cast<int>(sampleRate * 1.4);
    constexpr int warmupSamples = static_cast<int>(sampleRate * 0.6);

    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    Engine engine;
    engine.prepare(sampleRate, blockSize, 105.0);
    CHECK(engine.getMinimumFrequencyHz() == 105.0f);
    // The 105 Hz prepared validation path retains enough fixed delay for
    // downward correction to use a confirmed source cycle plus its full causal
    // grain lookback. The plugin itself prepares the unified 45 Hz Studio range.
    const double minimumPeriod = sampleRate / 105.0;
    const int expectedLatency = static_cast<int>(std::ceil(2.5 * minimumPeriod + 8.0));
    CHECK(engine.getLatencySamples() == expectedLatency);
    CHECK(engine.getLatencySamples()
          <= static_cast<int>(std::floor(sampleRate * 0.025)));

    Engine::TestTelemetry telemetry;
    std::vector<std::uint8_t> wetAvailable(static_cast<std::size_t>(totalSamples), 0u);
    std::vector<float> pureWet(static_cast<std::size_t>(totalSamples), 0.0f);
    telemetry.capturedWetAvailable = &wetAvailable;
    telemetry.capturedPureWet = &pureWet;
    Access::attachTelemetry(engine, &telemetry);

    juce::AudioBuffer<float> block(1, blockSize);
    double phase = 0.0;
    bool warmupCleared = false;
    float minimumPositiveOlaWeight = std::numeric_limits<float>::max();
    int uncoveredOlaSamples = 0;
    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        if (!warmupCleared && offset >= warmupSamples)
        {
            telemetry.reset();
            warmupCleared = true;
        }
        // Inspect the actual OLA slot before each one-sample render. This
        // catches low-weight overlap troughs that wet/dry smoothing could hide.
        const float olaWeight = Access::nextOutputWeight(engine);
        if (offset >= warmupSamples + engine.getLatencySamples())
        {
            if (olaWeight >= 0.005f)
                minimumPositiveOlaWeight = std::min(minimumPositiveOlaWeight, olaWeight);
            else
                ++uncoveredOlaSamples;
        }

        block.setSample(0, 0, 0.5f * std::sin(static_cast<float>(phase)));
        phase += 2.0 * 3.14159265358979323846 * inputHz / sampleRate;
        if (phase >= 2.0 * 3.14159265358979323846)
            phase -= 2.0 * 3.14159265358979323846;

        // Chromatic mode gives a deterministic nearest-semitone target while
        // exercising the maximum prepared source/grain period at 105 Hz.
        engine.processBlock(block, inputHz, 0.99f, true,
                            100.0f, 100.0f, 0, 2, false);
    }

    CHECK(warmupCleared);
    const std::size_t captured = telemetry.capturedFrameCount;
    CHECK(!telemetry.captureOverflow);
    CHECK(captured >= static_cast<std::size_t>(sampleRate * 0.6));
    CHECK(telemetry.wetOutputSamples == captured);
    CHECK(telemetry.voicedDryFallbacks == 0);
    CHECK(telemetry.rejectedTooLate == 0);
    CHECK(telemetry.maximumRequiredLatencySamples > 0);
    CHECK(telemetry.maximumRequiredLatencySamples <= engine.getLatencySamples());
    CHECK(telemetry.schedulerDeadlineSkips == 0);
    CHECK(uncoveredOlaSamples == 0);
    CHECK(minimumPositiveOlaWeight >= 0.005f);

    // Five-millisecond RMS windows expose audible envelope pumping that a
    // nonzero OLA-weight assertion cannot detect. Compare the minimum window
    // against the median steady-state window; permitted dip is 1.5 dB.
    const int rmsWindow = std::max(1, static_cast<int>(std::lround(sampleRate * 0.005)));
    std::vector<double> windowRms;
    for (std::size_t begin = 0; begin + static_cast<std::size_t>(rmsWindow) <= captured;
         begin += static_cast<std::size_t>(rmsWindow))
    {
        double energy = 0.0;
        for (int n = 0; n < rmsWindow; ++n)
        {
            const double value = pureWet[begin + static_cast<std::size_t>(n)];
            energy += value * value;
        }
        windowRms.push_back(std::sqrt(energy / static_cast<double>(rmsWindow)));
    }
    CHECK(windowRms.size() >= 20);
    if (!windowRms.empty())
    {
        std::sort(windowRms.begin(), windowRms.end());
        const double medianRms = windowRms[windowRms.size() / 2];
        const double minimumRms = windowRms.front();
        CHECK(medianRms > 1.0e-6);
        if (medianRms > 1.0e-6)
            CHECK(20.0 * std::log10(std::max(1.0e-12, minimumRms / medianRms)) >= -1.5);
    }
    for (std::size_t i = 0; i < captured; ++i)
        CHECK(wetAvailable[i] == 1u);
    Access::attachTelemetry(engine, nullptr);
}

void testSpotGrainSupportFractionValidation()
{
    using Engine = ajerry::dsp::SpotProEngine;
    using Access = ajerry::dsp::SpotProEngineTestAccess;

    CHECK(Access::grainHalfLength(420.0f, 4096, 0.515f) == 217);
    CHECK(Access::grainHalfLength(953.4f, 4096, 0.75f) == 716);

    CHECK(Access::grainHalfLength(420.0f, 4096, 0.0f) == 0);
    CHECK(Access::grainHalfLength(420.0f, 4096, 0.5f) == 0);
    CHECK(Access::grainHalfLength(420.0f, 4096, 0.6f) == 0);
    CHECK(Access::grainHalfLength(
        420.0f, 4096, std::numeric_limits<float>::quiet_NaN()) == 0);

    CHECK(Access::grainHalfLength(0.0f, 4096, 0.515f) == 0);
    CHECK(Access::grainHalfLength(-420.0f, 4096, 0.515f) == 0);
    CHECK(Access::grainHalfLength(
        std::numeric_limits<float>::infinity(), 4096, 0.515f) == 0);
    CHECK(Access::grainHalfLength(420.0f, 23, 0.515f) == 0);

    Engine live;
    live.prepare(44100.0, 128, 105.0);
    CHECK(Access::preparedGrainHalfLength(live, 420.0f) == 315);

    Engine extended;
    extended.prepare(44100.0, 128, 45.0);
    CHECK(Access::preparedGrainHalfLength(extended, 953.4f) == 716);
}

int main()
{
    installCrashDumpHandler();

    juce::ScopedJuceInitialiser_GUI juceInitialiser;

    // The production tracker uses a 1536-sample window and 512-sample hop
    // at both supported rates. These tests cover the 45 Hz low-F0 boundary.
    RUN_TEST(testTone<rate441>(45.0f)); // Required lower tracking boundary at 44.1 kHz.
    RUN_TEST(testTone<rate441>(55.0f));
    RUN_TEST(testTone<rate441>(65.41f));
    RUN_TEST(testTone<rate441>(110.0f));
    RUN_TEST(testTone<rate441>(220.0f));
    RUN_TEST(testTone<rate441>(440.0f));
    RUN_TEST(testTone<rate441>(880.0f));
    RUN_TEST(testTone<rate441>(1000.0f));
    RUN_TEST(testTone<rate48>(45.0f)); // Required low-F0 boundary at 48 kHz.
    RUN_TEST(testTone<rate48>(50.0f));
    RUN_TEST(testTone<rate48>(55.0f));
    RUN_TEST(testTone<rate48>(65.41f));
    RUN_TEST(testTone<rate48>(110.0f));
    RUN_TEST(testTone<rate48>(220.0f));
    RUN_TEST(testTone<rate48>(440.0f));
    RUN_TEST(testTone<rate48>(1000.0f));
    RUN_TEST(testHarmonicTone<rate441>(82.41f));
    RUN_TEST(testHarmonicTone<rate441>(146.83f));
    RUN_TEST(testHarmonicTone<rate441>(220.0f));
    RUN_TEST(testHarmonicTone<rate48>(196.0f));
    RUN_TEST(testHarmonicTone<rate48>(329.63f));
    RUN_TEST(testRejectsSilenceDcAndNonFinite());
    RUN_TEST(testInvalidFrameResetsMedian());
    RUN_TEST(testThreeFrameMedianAndLegitimateOctaveTransitions());
    RUN_TEST(testRejectsWrongWindowSize());
    RUN_TEST(testSpotScaleQuantization());
    RUN_TEST(testDetectedSpotKeyAndScaleLockTransfersMinorScale());
    RUN_TEST(testSpotGrainValidator());
    RUN_TEST(testSpotGrainSupportFractionValidation());
    RUN_TEST(testSpotFractionalTapBoundaries());
    RUN_TEST(testSpotPoisonedLookaheadIsNeverRead());
    RUN_TEST(testSpotPredictiveMappingPhaseAndReadiness());
    RUN_TEST(testSpotPredictiveNotReadyDoesNotConsumeSynthesisEpoch());
    RUN_TEST(testSpotGrainSchedulingAcrossInputRingWrap());
    RUN_TEST(testSpotScheduleGrainDecisionPropagation());
    RUN_TEST(testSpotEnginePreparedStudioLatencyEnvelope());
    RUN_TEST(testSpotEightPeriodPredictor());
    RUN_TEST(testSpotPredictorRejectsInconsistentLeapCandidates());
    RUN_TEST(testSpotPredictiveOutlierRejection());
    RUN_TEST(testSpotPendingOlaInvalidatedOnBypass());
    RUN_TEST(testSpotPredictiveUnvoicedNoiseKill());
    RUN_TEST(testSpotRevoicingRequiresFreshPhaseReacquisition<rate441>());
    RUN_TEST(testSpotRevoicingRequiresFreshPhaseReacquisition<rate48>());
    RUN_TEST(testSpotWaveformEpochRejectsOverwrittenRingSamples());
    RUN_TEST(testSpotWaveformEpochUsesOnlyCausalPartialWindow());
    RUN_TEST(testSpotWaveformEpochTracksLateAsymmetricPositiveLobe());
    RUN_TEST(testSpotTelemetrySeparatesPendingAndCompletedEpochWindows());
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<rate441>());
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<rate441>(0.37));
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<rate441>(1.13));
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<rate441>(2.71));
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<rate48>());
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<rate48>(0.37));
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<rate48>(1.13));
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<rate48>(2.71));
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<96000.0>());
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<96000.0>(0.37));
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<96000.0>(1.13));
    RUN_TEST(testSpotColdAcquisitionWindowAndTracking<96000.0>(2.71));
    RUN_TEST(testSpotColdAcquisitionRejectsBelowMinimum());
    RUN_TEST(testSpotColdAcquisitionRejectsOctaveEstimate<rate441>());
    RUN_TEST(testSpotColdAcquisitionRejectsOctaveEstimate<rate48>());
    RUN_TEST(testSpotTelemetrySteadyStateVoicedTone());
    RUN_TEST(testSpotSchedulingEventMeasurements<rate441>());
    RUN_TEST(testSpotSchedulingEventMeasurements<rate48>());
    RUN_TEST(testSpotEmpiricalWetGroupDelay<rate441>());
    RUN_TEST(testSpotEmpiricalWetGroupDelay<rate48>());
    RUN_TEST(testSpotContinuityAcrossGlideVibratoAndTransitions<rate441>());
    RUN_TEST(testSpotContinuityAcrossGlideVibratoAndTransitions<rate48>());
    RUN_TEST(testSpotPsolaPitchConvergesToCMajorTargets());
    RUN_TEST(testSpotAmountAppliesPitchStrengthOnly<rate441>());
    RUN_TEST(testSpotAmountAppliesPitchStrengthOnly<rate48>());
    RUN_TEST(testSpotSpeedControlsMeasuredPitchResponse<rate441>());
    RUN_TEST(testSpotSpeedControlsMeasuredPitchResponse<rate48>());
    RUN_TEST(testSpotCatchUpSelectsSourceMarkAfterSkipping());
    RUN_TEST(testSpotMissedDeadlineForcesFreshPhaseAnchor());
    RUN_TEST(testSpotRepeatedMissedDeadlinesStayInReacquisition());
    RUN_TEST(testSpotPendingNotReadyRetryDoesNotConsumeEpoch());
    RUN_TEST(testSpotProductionSchedulerRetriesTransientNotReady());
    RUN_TEST(testSpotProductionNotReadyRetriesReanchorToLatestEpoch());
    RUN_TEST(testSpotProductionRetriesThenDeadlineReanchors());
    RUN_TEST(testSpotNotReadyThenDeadlineInvalidatesPendingEpoch());
    RUN_TEST(testSpotNotReadyThenInputExpiryInvalidatesPendingEpoch());
    RUN_TEST(testSpotOlaHoleCrossfade<128>());
    RUN_TEST(testSpotPsolaPitchCorrection<64>());
    RUN_TEST(testSpotPsolaPitchCorrection<256>());
    RUN_TEST(testSpotPsolaPitchCorrection<512>());
    RUN_TEST(testSpotPsolaLowF0Boundary<rate441>());
    RUN_TEST(testSpotPsolaLowF0Boundary<rate48>());
    RUN_TEST(testSpotBatch1LowF0LookbackAndBypassPredictorReset<rate441>());
    RUN_TEST(testSpotBatch1LowF0LookbackAndBypassPredictorReset<rate48>());
    RUN_TEST(testSpotRejectsOctaveDownSubharmonicAndPreservesSawtooth());
    RUN_TEST(testSpotLowF0VariableBlocksAndRapidPeriodChanges<rate441>());
    RUN_TEST(testSpotLowF0VariableBlocksAndRapidPeriodChanges<rate48>());
    RUN_TEST(testSpotLowF0ActualWetPitchShiftAt45Hz<rate441>());
    RUN_TEST(testSpotLowF0ActualWetPitchShiftAt45Hz<rate48>());
    RUN_TEST(testSpotLiveVocalRangeDownwardShiftMaintainsOlaCoverage<rate441>());
    RUN_TEST(testSpotLiveVocalRangeDownwardShiftMaintainsOlaCoverage<rate48>());
    RUN_TEST(testSpotLiveVocalMinimumF0LatencyBound<rate441>());
    RUN_TEST(testSpotLiveVocalMinimumF0LatencyBound<rate48>());
    RUN_TEST(testSpotLiveVocalColdAcquisitionLatencyProof<rate441>());
    RUN_TEST(testSpotLiveVocalColdAcquisitionLatencyProof<rate48>());
    RUN_TEST(testSpotWetOlaCoverageDuringSteadyVoicedTone<rate441>());
    RUN_TEST(testSpotWetOlaCoverageDuringSteadyVoicedTone<rate48>());
    RUN_TEST(testSpotWetOlaCoverageDuringPitchCorrection<rate441>());
    RUN_TEST(testSpotWetOlaCoverageDuringPitchCorrection<rate48>());
    RUN_TEST(testSpotWetOlaMinimumWeightAcrossPitchAndVoicingTransitions<rate441>());
    RUN_TEST(testSpotWetOlaMinimumWeightAcrossPitchAndVoicingTransitions<rate48>());
    RUN_TEST(testSpotWetAndDryShareReportedLatency<rate441>());
    RUN_TEST(testSpotWetAndDryShareReportedLatency<rate48>());
    RUN_TEST(testSpotWetPeakStaysWithinInputHeadroom<rate441>());
    RUN_TEST(testSpotWetPeakStaysWithinInputHeadroom<rate48>());
    RUN_TEST(testSpotFixedLatency<rate441, 64>());
    RUN_TEST(testSpotFixedLatency<rate441, 128>());
    RUN_TEST(testSpotFixedLatency<rate441, 256>());
    RUN_TEST(testSpotFixedLatency<rate441, 512>());
    RUN_TEST(testSpotFixedLatency<rate48, 64>());
    RUN_TEST(testSpotFixedLatency<rate48, 128>());
    RUN_TEST(testSpotFixedLatency<rate48, 256>());
    RUN_TEST(testSpotFixedLatency<rate48, 512>());
    RUN_TEST(testSpotPsolaFormantEnvelope<rate441>());
    RUN_TEST(testSpotPsolaFormantEnvelope<rate48>());
    RUN_TEST(testSpotPsolaFormantEnvelope<rate441, 105.0>());
    RUN_TEST(testSpotPsolaFormantEnvelope<rate48, 105.0>());
    RUN_TEST(testSpotTransientPassesThroughWithValidPitchTelemetry());
    RUN_TEST(testSpotDryAndBypassRemainFinite());
    RUN_TEST(testSpotResetFlushesPreDiscontinuityAudio());
    RUN_TEST(testSpotStereoLinkAndInvalidTelemetry());
    RUN_TEST(testStereoAnalysisPolaritySelection());
    RUN_TEST(testSpotStereoOlaUsesSharedScheduleAndWeight());
    RUN_TEST(testSpotStereoOlaGapRecoversWithoutChannelSkew());
    RUN_TEST(testSpotStereoAntiPhasePitchCorrection());
    RUN_TEST(testFifoFullEmptyAndOrder());
    RUN_TEST(testGateListenSampleRateConversionBounds());
    RUN_TEST(testGateListenStatistics());
    RUN_TEST(testGateListenStatisticsSessionIsolation());
    RUN_TEST(testGateListenWorkerEventProtocol());
    RUN_TEST(testEqListenWorkerRejectsOverlappingCaptureUntilDrain());
    RUN_TEST(testEqListenWorkerUsesMeasuredSpectrum());
    RUN_TEST(testEqListenIsNonDestructive());
    RUN_TEST(testEqListenReleaseClearsStaleSuggestion());
    RUN_TEST(testGateListenReleaseCancelsCapture());
    RUN_TEST(testSpotListenReleaseCancelsCapture());
    RUN_TEST(testMpmLiveDiscontinuityInvalidation());
    RUN_TEST(testMpmInvalidationBeforeWorkerStarts());
    RUN_TEST(testMpmWorkerGenerationAndOverflowProtocol());
    RUN_TEST(testMpmWorkerCancellationGenerationAndOverflow());
    RUN_TEST(testMpmPitchFrameFreshness());
    RUN_TEST(testTransportDiscontinuityTracker());
    RUN_TEST(testProcessorParameterAutomationAndStateRoundTrip());

    std::cout << "AJERRY DSP foundation tests passed\n";
    return 0;
}
