# SPOT PRO Layer 1 / Layer 2 Verification Progress — 2026-12-12

Repository: https://github.com/obehiprince26/Ajerry-
Target branch: main

## Saved design decisions

- Preserve the locked GUI. Do not modify Source/PluginEditor.cpp or Source/PluginEditor.h.
- Do not change SpotProEngine::latencySamples_ or the host-declared latency during telemetry work.
- Keep test instrumentation conditional and enabled only for AJERRY_DSP_Tests.
- Layer 2 uses unambiguous detuned inputs: 112.62 Hz -> 110 Hz and 225.23 Hz -> 220 Hz in C Major.
- Layer 2 pitch measurement must validate firstWetOutputSample, the measurement window, and at least 11 positive zero crossings before calculating measuredHz.
- Assert rejectedZeroWindow == 0 in addition to the other grain rejection counters.
- Wet onset delay is not, by itself, proof of host-compensated input/output alignment. A separate alignment test remains necessary.

## Inspection of current main branch

Inspected Source/DSP/SpotProEngine.h on main.

- reset() sets sampleClock_ = 0 and outputClock_ = 0.
- In processBlock(), each processed sample reads the OLA slot using outputClock_, then increments both sampleClock_ and outputClock_ exactly once.
- outputClock_ is documented as the next OLA output sample to be emitted. In a single continuous capture beginning immediately after reset, it can correspond to the concatenated output-buffer sample index, but this must be confirmed against test setup and any resets/block discontinuities.
- The current GrainDecision enum is Accepted, NotReady, TooLate, OutOfRange. It does not currently contain RejectedInvalidSourceRange, RejectedLateOutput, or RejectedZeroWindow. The proposed telemetry switch therefore cannot be pasted unchanged; the actual validation outcomes must be mapped deliberately, and NotReady must not be counted as a permanent rejection.
- commitGrainDecision() currently advances the synthesis cursor for Accepted, retains it for NotReady, and breaks source-mark continuity for TooLate / OutOfRange.
- The per-sample synthesis path uses hasWet based on OLA generation and weight, but the final buffer output is blended using amount, active, voicedMix, and wetAvailability. Telemetry should distinguish an available OLA contribution from a nonzero wet contribution actually reaching the output.
- The delayed voiced state is read from voicedDelay_ at delayedInputTime and smoothed into voicedMix. Dry-fallback/dropout telemetry should use the output-time voiced state and count once per sample, outside the per-channel loop. Do not count intentional bypass, unvoiced output, or zero-amount operation as a dropout.
- The current header has a friend declaration for SpotProEngineTestAccess, but the proposed TestTelemetry type/member/accessor are not yet present in the inspected file.
- The current CMakeLists.txt defines AJERRY_DSP_Tests and does not yet define AJERRY_ENABLE_TEST_INSTRUMENTATION for that target.

## Remaining work

1. Implement the conditional TestTelemetry type/member/reset and accessor using the actual GrainDecision enum and validation semantics.
2. Add exact-once grain decision counters. Keep NotReady separate from permanent safety rejection counters.
3. Record first/last wet output using the verified output timeline and a clearly defined threshold for actual wet contribution.
4. Count actual voiced dry fallback once per output sample, using delayed output-time voiced state and excluding intentional bypass/unvoiced/zero-amount cases.
5. Integrate the guarded Layer 2 test into Tests/DSPFoundationTests.cpp, including all bounds and crossing guards.
6. Add AJERRY_ENABLE_TEST_INSTRUMENTATION=1 only to AJERRY_DSP_Tests in CMakeLists.txt.
7. Run targeted DSP tests first. Run full build and CTest only after the implementation batch is complete.
8. Keep latency unchanged until separate end-to-end alignment measurements and host verification support any change.

## Verification status

This file records reviewed design and repository findings only. No source implementation was changed by this progress save. No build, CTest, DAW-host verification, or wet-latency measurement is claimed.
