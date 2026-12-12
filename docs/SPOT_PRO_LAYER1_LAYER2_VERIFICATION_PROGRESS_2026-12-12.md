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


## Latest approved Layer 2 guarded pitch measurement

The reviewed Layer 2 test uses these unambiguous C-major pitch cases:
- 112.62 Hz -> 110.00 Hz
- 225.23 Hz -> 220.00 Hz

Before measuring pitch, the test must:
- Assert `rejectedZeroWindow == 0`.
- Assert `firstWetOutputSample >= 0` and `firstWetOutputSample < totalSamples`.
- Validate `measureStart` / `measureEnd` against the captured output vector before indexing it.
- Require at least 11 positive zero crossings and `lastCross > firstCross`.
- Skip the frequency calculation when any guard fails.
- Compare the measured frequency with the expected target within the agreed tolerance.

The measurement reports first wet activation delay. It is not a substitute for a separate input/output alignment measurement of host-compensated latency.

## Additional integration blocker found during latest inspection

The existing `Tests/DSPFoundationTests.cpp` defines `ajerry::dsp::SpotProEngineTestAccess` already, and `SpotProEngine.h` already declares it as a friend. The accessor methods should be added to that existing test-side struct rather than defining a conflicting second struct.

The current CMake test executable links the `AJERRY` plugin target. Defining `AJERRY_ENABLE_TEST_INSTRUMENTATION` only on `AJERRY_DSP_Tests` while the same inline `SpotProEngine` class is compiled into the plugin target without that macro may create differing class definitions across translation units (an ODR / class-layout risk). Before adding a conditional data member to the class, resolve this build-architecture issue. Do not assume a test-only compile definition alone is automatically safe.

The actual engine uses `GrainDecision::{Accepted, NotReady, TooLate, OutOfRange}`. The proposed rejection enum names are not present. Instrument the existing decision semantics or introduce distinct reasons only if the validation flow is deliberately refactored and all call sites/tests are updated. `NotReady` is a retry state, not a permanent rejection.

## Latest save boundary

The Layer 2 guarded measurement design is approved for integration, not yet integrated or executed. The Layer 1 telemetry design is conditionally approved, but its member layout and compile-definition strategy remain blocked by the ODR concern above. No production source, CMake, or test source was changed in this save. GUI files and declared latency remain untouched. No build or test result is claimed.


## Progress saved — predictive scheduler patch review

Reviewed the latest proposed changes for `SpotPeriodPredictor.h`, `SpotProEngine.h`, and `Tests/DSPFoundationTests.cpp`.

### Accepted direction
- Add predictor reliability queries based on the real `historyCount_` member: `observationCount()` and `hasPrediction(minObservations)`.
- Keep the fixed prepared `latencySamples_`; no host latency reduction is authorized by this patch.
- Preserve the locked GUI files unchanged.
- A bounded, causal partial-window epoch search is the right direction for earlier predictive scheduling, provided it never reads samples beyond the current input clock and respects the engine's stereo/mono read path.

### Corrections required before source integration
- The proposed predictor accessors referenced `count_`; the actual member is `historyCount_`.
- The proposed telemetry uses `TestTelemetry` and `telemetrySink_` without defining their type, storage, lifecycle, or accessors. It is incomplete and must not be committed as-is.
- The proposed epoch search reads `inputRing_` directly. It must use the engine's supported sample-read path so channel handling and ring bounds remain consistent.
- The existing test accessor still calls the old three-argument `findWaveformEpoch`; update it and every affected call site together if the signature changes.
- Add tests for causal partial-window bounds, no future-sample reads, predictor reliability progression, and reacquisition behavior. The predictor reliability test alone does not verify the scheduler.
- Inspect the full scheduler against existing engine state and tests before integrating. In particular, preserve OLA coverage and prove that skipped or late grains cannot create unhandled holes.

### Saved status boundary
This commit records review findings and the safe implementation sequence only. The proposed source patch has **not** been merged into the production files. No source code, test code, CMake file, GUI file, or latency declaration was changed by this save. No build, CTest, wet-latency measurement, or DAW-host result is claimed.

### Next implementation sequence
1. Add and test predictor reliability accessors using `historyCount_`.
2. Implement causal partial-window epoch search using the existing ring-read abstraction; update test accessors and all call sites.
3. Integrate predictive reacquisition only after the partial-window behavior is covered by focused tests.
4. Prove continuous OLA coverage and source/output deadline safety; retain the reactive fallback on any uncertainty.
5. Complete Layer 1/Layer 2 telemetry and measured wet-output tests, resolving the previously recorded ODR issue before introducing conditional class members.
6. Run the full build and CTest at the end of the completed implementation batch.

## Session checkpoint — 2026-12-12

The latest user-submitted scheduler patch was reviewed against the current engine and test interfaces. The review confirmed that it is not safe to merge verbatim: predictor member naming must match `historyCount_`; telemetry declarations and lifecycle are missing; the epoch-search implementation must use the existing ring-read abstraction; and test accessors/call sites must be updated together. Scheduler coverage must include causal partial-window behavior, reacquisition, and OLA continuity—not only predictor reliability.

**Checkpoint outcome:** this progress document is saved on `main`. No production source or test implementation was changed in this checkpoint. Fixed host latency and the locked GUI remain unchanged. No build, CTest, wet-latency measurement, or DAW-host verification is claimed.

**Next code batch:** implement the predictor reliability accessors and focused tests; then implement causal partial-window epoch search with matching test accessors and boundary tests. Only after those pass should predictive reacquisition and OLA continuity changes be integrated. Keep the existing reactive fallback and declared latency until end-to-end measurements prove the predictive path safe.


## 2026-12-12 implementation update — causal epoch search

- Confirmed `SpotPeriodPredictor::observationCount()` and `hasPrediction()` already exist on `main`, backed by `historyCount_`, with predictor reliability assertions in `DSPFoundationTests.cpp`.
- Updated `SpotProEngine::findWaveformEpoch` to accept an explicit causal right limit and minimum resident sample, read through `readMonoAt()`, require an already-written interpolation guard sample, and reject silence/flat windows.
- Updated the scheduler to search the currently available partial window. If no peak is found before the complete right boundary arrives, it retains the same expected epoch rather than advancing prematurely. A miss is declared only after the complete search window is available.
- Added regression coverage for a partial causal window, a poisoned future ring slot, zero-energy input, and the overwritten-ring case. Test input now uses a waveform peak rather than a constant/DC buffer.
- Source commits: `69e4e9aab6aa2f41a1fdfccb95befcdfde20bddb`, `6e37b65f6b35fdf8f619ef54f04c59c6716390f6`, `3ffc61dec635dd4e7f577993a4e4475107e8df00`.
- Test commit: `df99e53b78f89af623f4bdb4be1bb6641a338a45`.
- Final verified blobs: `SpotProEngine.h` = `1275741df5701768c64c05e0d61907d7701af05b`; `DSPFoundationTests.cpp` = `cef6e14579505a3a202465c12ee8e84b5b921717`; `SpotPeriodPredictor.h` = `97c96fdde8428146e1d502e6050754d806de934d`.
- Verification limitation: GitHub Actions runs triggered by the final source commit ended in `startup_failure` before jobs started. No successful compile or CTest result is claimed.
- Not yet implemented: the test telemetry interface/counters, guarded Layer 1 telemetry assertions, Layer 2 wet-output pitch-accuracy tests, predictive scheduler changes, and measured OLA continuity work.
- Locked GUI files were not edited. Prepared host latency calculation was not changed.


## 2026-12-12 implementation update — telemetry and pitch tests committed

- Added an unconditional, null-initialized `SpotProEngine::TestTelemetry*` sink and a public telemetry struct with `reset()`. The class layout is identical in plugin and test translation units; no test-only conditional member or compile definition was introduced.
- Added `epochNotReady` for incomplete causal search windows, `epochDetections` for successful epoch searches, and `epochMisses` only for completed windows with no valid peak. An incomplete search does not advance `expectedAnalysisMark_`.
- Added grain counters at the scheduler decision boundary: `retriedNotReady`, `rejectedTooLate`, and `rejectedOutOfRange`. `acceptedGrains` increments only after the OLA accumulation loop completes.
- Added output counters once per sample on channel 0. `wetOutputSamples` requires `hasWet` and an actual wet blend above 0.001; `voicedDryFallbacks` requires valid delayed output time, a requested voiced blend above 0.001, and no current wet OLA sample.
- Added Layer 1 tests for a pending partial window, a completed silent window, and steady-state voiced-tone telemetry after a 750 ms warm-up and telemetry reset.
- Added a Layer 2 C-major pitch convergence test for 112.62 Hz -> 110 Hz and 225.23 Hz -> 220 Hz. It measures positive zero crossings from actual processBlock output and requires at least 11 crossings before calculating frequency.
- Source commit: `0ccc3b1f80f274a160c5b3d8af48aa2c45e8ef60`.
- Layer 1 tests commit: `85ad01cdd7d978bcbe57249dc187a582a088edc1`.
- Layer 2 test commit: `8570feae487d99b683166b79a0deff15e0fb01b5`.
- Test include follow-up commit: `e0e65e0535d534b8951700e98b5984364a454af4`.
- Verified current `main` head: `e0e65e0535d534b8951700e98b5984364a454af4`.
- Verification status: the workflows triggered by the source/test commits returned `startup_failure` before jobs ran. GitHub rejected a retry request for the latest failed run with HTTP 403 ("This workflow run cannot be retried"). Therefore **no successful compile or CTest result is claimed**. The newly added tests have been committed but remain unexecuted.
- Locked GUI files and the prepared host-latency calculation were not edited. No latency reduction is claimed.


### Telemetry test follow-up

- Tightened the pending-window fixture so the expected epoch lies beyond the currently resident positive peak; the incomplete partial window must increment `epochNotReady`, not `epochDetections` or `epochMisses`.
- Added direct decision-transition assertions proving `NotReady`, `TooLate`, and `OutOfRange` update their own counters, while a cursor-only `Accepted` transition does not increment `acceptedGrains` (that counter is reserved for a completed OLA write).
- Follow-up test commit: `713c99ec87316c6cac2b968c5fbb901fb8439773`.
- GitHub Actions runs for this commit: build run `48976530848` and locked-GUI verification run `48976531749`; both ended in `startup_failure` with zero jobs created. This is an infrastructure/startup failure, not a compiler or test result.
