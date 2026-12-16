# SPOT predictive-PSOLA latency audit

Date: 2026-12-07
Branch: main
Audited baseline: SpotProEngine.h at blob 6633ed06afc49d39a9d8f07969d00c6672e446a1
PluginProcessor.cpp inspected from main.

## Decision: do not lower reactive latency

The current reactive engine calculates its fixed delay in SpotProEngine::prepare() from the 45 Hz minimum period and epoch-search radius. The result is reported by AJERRYAudioProcessor::prepareToPlay() using setLatencySamples(spotProEngine.getLatencySamples()).

Do not replace this value with 576 samples as a standalone change. The existing reactive scheduler searches waveform epochs in the input history, validates source availability, schedules output into the OLA ring, and delays dry audio by the same latency. Changing only the reported/dry delay would violate those timing guarantees.

A predictive wet path with a dry/reactive fallback has a further host-alignment problem: the plugin currently reports one latency during prepare. If first-note fallback needs about 61 ms but steady prediction is 12 ms, reporting 12 ms is false during fallback. Reporting 61 ms is truthful but host PDC still aligns the plugin as a 61 ms processor, so the user does not receive a true 12 ms end-to-end path. Dynamically changing plugin latency mid-stream is host-dependent and can cause playback/PDC discontinuities; it is not an acceptable unproven workaround.

## Verified code observations

- prepare() computes latencySamples_ from the 45 Hz period and +/- epoch-search radius.
- processBlock() reads delayed dry audio using sampleClock_ - latencySamples_ and consumes already scheduled OLA audio on the corresponding output clock.
- updatePitchMarksAndSchedule() waits until expectedAnalysisMark_ + radius + 1 is available before waveform epoch detection.
- validateGrain() rejects non-finite/inverted spans, source samples not yet available (including interpolation guard), samples older than the input ring, late output starts, and output spans outside the OLA ring.
- scheduleGrain() currently uses a 1.5-period Hann grain with a half-period overlap at a one-period hop.
- Catch-up can advance nextSynthesisSourceTime_ past an output deadline. Such skipped epochs are not replaced with a guaranteed coverage-preserving grain. The current output path may therefore encounter an OLA hole; any repair must preserve exact dry/wet alignment and avoid clicks.
- Unvoiced/local-periodicity failure clears analysis/source mark state, but the periodicity detector and transitions need adversarial noise/onset tests.

## Required independent design review before implementation

Review the actual current main-branch code, especially:
- Source/DSP/SpotProEngine.h: prepare(), processBlock(), hasLocalPeriodicity(), findWaveformEpoch(), updatePitchMarksAndSchedule(), validateGrain(), scheduleGrain()
- Source/PluginProcessor.cpp: prepareToPlay() and the SPOT processBlock call
- Tests/DSPFoundationTests.cpp: existing SPOT pitch, low-F0, latency, transient, reset, stereo and grain-validation tests

Propose a causal predictive PSOLA implementation, not pseudocode alone. It must prove:
1. Every source sample read (including interpolation guard samples) has already been written and remains resident in the input ring.
2. Every OLA output sample is scheduled strictly before its output emission deadline and remains within the output ring.
3. Prediction uses a robust median of the last eight accepted periods, rejects >12% outliers, and limits period movement to +/-5% per processing block without block-size-dependent behaviour.
4. A 220 Hz steady input followed by a 440 Hz outlier for five blocks remains within +/-10 Hz without adopting the outlier as the period.
5. Unvoiced white noise clears predictor history, produces dry output, and cannot create pitched buzz or stale predicted grains.
6. Onset with no predictor history creates no grain until validateGrain() accepts all source/output bounds; transition to/from dry is click-free.
7. Rapid genuine pitch changes have a defined fallback and recovery policy.
8. Skipped synthesis epochs cannot create uncovered OLA holes or phase-discontinuous substitutions.
9. Wet and dry paths are aligned to the same host-reported latency in every state.

## Host latency requirement

The design must state one truthful host latency for the entire lifetime of the prepared processing configuration. If the first-note path still requires 61 ms, a 12 ms report is not acceptable. If the host reports 61 ms, predictive synthesis may reduce internal look-ahead but does not by itself provide 12 ms host-compensated end-to-end latency. Any proposal relying on runtime latency changes must explain and test behaviour across supported DAWs and transport changes.

## GUI

GUI is locked. No GUI edits are permitted as part of this work.

## Status

This is an engineering audit/decision record, not a claim that predictive PSOLA has been implemented or that new DSP tests/builds have passed. Keep the existing reactive latency until a complete implementation passes the gates above.


## Work-session engineering checkpoint — 2026-12-10 (coverage/recovery batch)

### Re-audit result
- Re-read the live `main` versions of `SpotProEngine.h`, `DSPFoundationTests.cpp`, and this audit before proposing a scheduler change.
- The scheduler retries `NotReady`, invalidates predictor continuity for `OutOfRange`, and consumes `TooLate` by advancing `nextSynthesisSourceTime_`. The latter is the remaining coverage/recovery gap: a missed wet grain is not replaced by another causal grain.
- `processBlock()` has a latency-matched dry sample available and applies the wet-availability smoother when OLA weight is absent. This protects the audible output from an uninitialized OLA read, but it is a dry fallback, not proof of uninterrupted wet OLA coverage.
- The current design must not manufacture a replacement grain from a guessed source epoch. A safe grain requires (a) every source tap plus interpolation guard already written and still resident, (b) the complete output interval strictly at or after `outputClock_`, and (c) a phase anchor whose relation to the latest accepted waveform marks is known.

### Coverage contract for the next implementation
1. Define two separate properties in tests and telemetry: **output continuity** (every emitted sample has a finite, latency-aligned dry or wet value) and **wet OLA coverage** (the OLA accumulator has valid positive weight for the sample). Do not call dry fallback “hole-free OLA.”
2. Preserve the current single fixed host latency and the exact dry delay. No runtime latency changes and no 12 ms claim.
3. On `Accepted`, commit the grain and advance the synthesis cursor. On `NotReady`, retain the same pending epoch and retry without advancing. On `OutOfRange`, invalidate phase/predictor continuity and reacquire from a fresh causal anchor. On `TooLate`, record a deadline miss, do not write behind `outputClock_`, and enter/continue the aligned dry fallback until a fresh valid wet schedule is established.
4. A recovery grain may be emitted only after a fresh phase anchor and period history satisfy the reacquisition rule, and only if the authoritative grain validator accepts its entire source and output spans. Do not select a nearest old mark after a missed deadline unless a phase-continuity proof is added.
5. Bound all retry/recovery work per sample/block. No allocation, locks, unbounded loops, or audio-thread logging.
6. Keep stereo channels on the same accepted source mark, output interval, and OLA weight; preserve the existing linked stereo analysis/polarity behaviour.

### Required adversarial regression matrix before scheduler edits are accepted
- Repeated `TooLate` decisions: output remains finite and latency-aligned; no write touches an emitted OLA slot; wet is not re-enabled until a validated recovery grain is scheduled.
- Repeated `NotReady` decisions: the same synthesis epoch remains pending; it is neither consumed nor duplicated after readiness.
- Input-ring wrap while a grain is pending: the validator rejects an expired source span and forces reacquisition without reading overwritten samples.
- Onset/transient bursts and unvoiced white noise: no fabricated epochs, stale wet grain, or pitched buzz; dry fallback remains aligned.
- Rapid genuine period leap and five-block octave-like outliers: preserve the predictor's existing rejection/confirmation policy and prove phase recovery separately from period estimation.
- Stereo in-phase and anti-phase signals: no channel-skewed coverage or polarity-induced discontinuity.
- Sample rates 44.1/48 kHz and block sizes 64/128/256/512: exact reported latency and dry/PDC alignment remain unchanged.

### Current decision and scope
- This checkpoint deliberately changes no scheduler source and adds no claim of completed latency/quality acceptance. The available source evidence is insufficient to choose a replacement source mark safely after a missed deadline.
- The next code change must be a separately reviewed state-machine implementation plus focused tests for the contract above. Keep GUI, CMake, Catch2 configuration, signal-chain order, and the approximately 61 ms host latency unchanged.
- Full project build and CTest remain deferred to final validation; Actions must first allocate a real runner and provide actual logs. Compilation, CTest, plugin packaging, visual GUI, and DAW-host acceptance remain NOT VERIFIED.


## Work-session engineering checkpoint — 2026-12-10 (missed-deadline recovery change)

### Source change committed to main
- Updated `SpotProEngine::updatePitchMarksAndSchedule()` so any bounded catch-up skip caused by an already-passed output deadline invalidates the current source-phase anchor and exits scheduling. It no longer advances the synthesis cursor and then selects a nearby old source mark as if phase continuity were proven.
- Updated grain-decision handling so both `OutOfRange` and `TooLate` invalidate source-mark continuity and restart the six-interval reacquisition path. `NotReady` still retains the same pending synthesis epoch for retry; `Accepted` remains the only decision that commits a grain and advances the synthesis cursor.
- The existing dry path, wet-availability crossfade, OLA generation tagging, fixed host latency, GUI, CMake, Catch2 configuration, and signal-chain order were not changed.
- Commits on `main`: catch-up deadline re-anchor `e7f924ecf290780dcb165c00b5045e977f7a6ce3`; explicit `TooLate` phase-loss handling `457c20da933deaf2b62f61de44eebe0d1d2cf6a7`.

### Validation and remaining gates
- Source change is committed; it has **not** yet been compiled or exercised by DSP tests. Do not treat this as a verified runtime fix.
- Add/run focused adversarial tests for repeated deadline misses, `NotReady` retry without duplicate/consumed epochs, ring-wrap expiry, fresh-anchor reacquisition, and stereo coherence.
- Full project build and CTest remain deferred to final validation. Existing hosted Actions runner-allocation failures remain a separate infrastructure blocker; inspect the workflow for the new source commits before claiming any result.

- Added deterministic regression `testSpotMissedDeadlineForcesFreshPhaseAnchor()` in `Tests/DSPFoundationTests.cpp`. It forces the bounded catch-up deadline path and asserts that the prior source mark is invalidated, the six-observation reacquisition count is cleared, and no current-generation wet OLA contribution is left pending.
- Test commit: `94651c4d2f172d1cbd48995ccd33225e930f30df`. The test is committed but has not executed yet.


## Work-session engineering checkpoint — 2026-12-10 (repeated deadline regression)

- Added `testSpotRepeatedMissedDeadlinesStayInReacquisition()` to `Tests/DSPFoundationTests.cpp`. It drives eight consecutive forced missed-deadline recoveries and checks that the source-phase anchor remains invalid, the six-observation reacquisition count remains cleared, and no current-generation OLA contribution survives each miss.
- Test commit: `82502a52ec7baac7aa2a5f7d895c118af502d3af`. The test is committed and the file was re-fetched from `main`; execution is still NOT VERIFIED because no build/test runner has been available in this session.
- Existing tests already cover grain-validator classification at input-ring wrap boundaries, single-call `NotReady` decision propagation, stereo anti-phase correction, and unvoiced OLA invalidation. The next focused gap is scheduler-level proof that a pending `NotReady` synthesis epoch is retained without being consumed or duplicated, followed by repeated `NotReady`/deadline interleaving.
- Do not claim hole-free wet OLA coverage from the dry fallback. Keep the fixed approximately 61 ms host latency, dry/PDC alignment, and GUI lock unchanged. Full build and CTest remain deferred to final validation.


## Work-session engineering checkpoint — 2026-12-10 (next batch: pending NotReady retry)

- Resumed from main at `80b4ca742bb1d7d07470843975041179987a306e`. The previous checkpoint's repeated missed-deadline regression is present in `Tests/DSPFoundationTests.cpp`; its execution remains unverified.
- Re-inspected the live scheduler and grain validator. The scheduler's normal epoch-search readiness gate waits until `expectedAnalysisMark_ + radius + 1` is no later than the current sample clock, while the detected source mark is selected from that completed search interval. Therefore a natural scheduler-produced source mark should already have its interpolation guard written. A test that simply injects a future source mark would violate this invariant and would not prove a realistic scheduler retry.
- Next implementation must introduce a narrow deterministic test seam (or equivalent controlled scheduler fixture) that can make the grain decision return `NotReady` after a valid pending synthesis epoch has been formed, without weakening the production causal-readiness checks. Assert the pending cursor is unchanged on every retry, advances exactly once after `Accepted`, and is invalidated on a subsequent deadline/expiry event. Include repeated `NotReady` then `TooLate` interleaving and input-ring wrap.
- No speculative production scheduler change was made in this checkpoint. The fixed host latency, dry/PDC alignment, predictor policy, stereo linkage, GUI, CMake, and signal-chain order remain locked.
- GitHub Actions push runs for the current head (`48547352545`, GUI verification; `48547352648`, VST3/DSP build) both report failure. The associated job-log blobs currently return 404, so the failure cause cannot be established from available logs. Build, CTest, packaging, GUI, and DAW acceptance remain NOT VERIFIED.
- Next batch is still open; do not mark it complete until the focused scheduler regression is implemented and executable validation is available. Full build and CTest remain deferred to final validation.


## Batch 3 — latency and quality regression coverage — 2026-12-10
- Preserved the fixed reactive host latency. At 48 kHz, the 45 Hz minimum period is 1066.67 samples, the rounded 12% search radius is 128 samples, and `ceil(2.5P + 2R + 4)` reports 2934 samples (61.125 ms). At 44.1 kHz the same contract reports 2690 samples (about 61.0 ms).
- Confirmed `AJERRYAudioProcessor::prepareToPlay()` reports exactly `spotProEngine.getLatencySamples()` through `setLatencySamples()`; no dynamic latency change or 12 ms claim was introduced.
- Added `testSpotWetAndDryShareReportedLatency()` for 44.1 and 48 kHz. It runs a unity-ratio A3 wet PSOLA signal, verifies wet availability is reached, and checks correlation against the input delayed by the exact reported latency.
- Added `testSpotWetPeakStaysWithinInputHeadroom()` for 44.1 and 48 kHz. It verifies finite wet output and that normalized OLA/dry fallback does not exceed the 0.95 input peak beyond a small floating-point tolerance.
- Existing coverage remains in place for 45 Hz low-F0 operation, pitch correction, formant envelope, transient pass-through, stereo anti-phase preservation, fixed dry impulse latency across 44.1/48 kHz and block sizes 64/128/256/512, and finite bypass/invalid-control output.
- Test source committed on `main` as `5ade9124a967b87d003d9d3e226649b180d49fbb` (wet/dry latency alignment) and `53846483d1fbeb3a0824117bfc3ac3880fd4fed5` (headroom quality coverage).
- Validation is source-level only. No compilation or DSP test execution is claimed; full JUCE/VST3 build and CTest remain deferred to final validation. The new correlation/headroom thresholds must be confirmed by that execution before Batch 3 can be marked runtime-verified.


## Next DSP batch — transport bounds and GATE capture-rate safety — 2026-12-10
- Hardened `TransportDiscontinuityTracker::observe()` against signed 64-bit overflow when computing the expected next sample position and its ±1 tolerance. The expected position and tolerance bounds now saturate at `int64_t` limits. Added minimum/maximum boundary regressions in `testTransportDiscontinuityTracker()`.
- Hardened `GateListenStatistics::captureSamples()` and `samplesPerFrame()`: reject non-positive, NaN, infinite, and out-of-representable-range sample rates before converting floating-point values to unsigned integers. The calculation uses a `long double` intermediate and explicit destination bounds.
- Added `testGateListenSampleRateConversionBounds()` for normal 44.1/48 kHz values, zero/negative rates, NaN, infinity, and oversized rates.
- Transport changes were committed on `main` in the preceding transport-boundary update; GATE rate conversion changes committed as `23e9096ac7ba0ba29c4086640386c59a0049acfa` and its regression as `68240a3be409ec652cadfc92f374744017adad34`.
- Source-level checks only; compilation and test execution remain NOT VERIFIED. No GUI, CMake, Catch2 configuration, host latency, or DSP signal-chain changes were made. Continue with the next small DSP utility/worker checks; run full build and CTest only once at final validation.


## Work-session engineering checkpoint — 2026-12-16 (prepared-range latency)

### Implemented on main
- SPOT preparation now accepts the selected minimum-F0 boundary and calculates its fixed host latency from that prepared range, instead of always reserving the 45 Hz Extended range.
- Live Vocal (105 Hz) therefore uses the existing causal latency formula at its actual prepared period. At 48 kHz this is approximately 1,257 samples / 26.2 ms; at 44.1 kHz it is approximately 1,154 samples / 26.2 ms. This is a genuine reduction from the former approximately 61 ms configuration, but it is not yet the 10–15 ms target.
- Extended (45 Hz) retains the original approximately 61 ms latency.
- Runtime range automation is constrained by the prepared minimum-F0 envelope. Switching from Live Vocal to a wider, lower-F0 Extended range while processing is active is deferred until the host prepares the processor again; this prevents the engine from accepting lower pitches than its reported PDC can safely support. No audio-thread host-latency changes are made.
- Updated the range regression to verify Live Vocal and Extended latency calculations and the runtime widening guard.

### Not yet verified
- These changes are source-level only in this checkpoint. No compilation, CTest execution, host PDC test, or DAW test is claimed.
- The current 26.2 ms Live Vocal result is an intermediate safe reduction, not the final low-latency target. Further look-ahead reduction requires a separate causal proof for acquisition timing, grain support, OLA coverage under correction transitions, and measured wet group delay.


## Work-session engineering checkpoint — 2026-12-16 (corrected scheduler deadline and latency reduction)

### Correction to the preceding feasibility note

The previous note used an incorrect output-clock relationship and an incorrect worst-case synthesis-period assumption. The live code increments `sampleClock_` and `outputClock_` together from zero, so `outputClock_ == sampleClock_`; it is not `sampleClock_ - latency`. Also, `boundedSynthesisPeriod` is clamped to the prepared maximum period, so a -12-semitone request cannot increase the synthesis hop beyond the prepared period. The actual maximum grain period is therefore the prepared period (P), not (2P).

For each grain:
- (H = \lceil 0.75P \rceil).
- The first output sample is `synthesisCursor + L - 2H`.
- The deadline is `outputStart >= outputClock_ == sampleClock_`.
- Therefore the exact deadline inequality is (L \ge (sampleClock - synthesisCursor) + 2H).

The detected mark can be at most two such radii plus the causal guard behind the current sample clock, giving mark age `<= 0.5P + 6` samples. Since `H <= ceil(0.75P)`, the grain span is `2H <= 1.5P + 2`. Together these give `L >= 2P + 8` samples. The implementation reserves `ceil(2P + 8)`; the integer allowances already include the confirmation-radius, interpolation, and rounding guards.

### Implemented on main

- Replaced the former `ceil(2.5P + 2R + 4)` latency formula with `ceil(2.0P + 8)`.
- Updated `testSpotEnginePreparedRangeControlsLatencyEnvelope()` to assert the new exact formula for Live Vocal and Extended preparation.
- No grain length, synthesis-hop clamp, pitch-correction range, source mapping, OLA window, dry path, host PDC call, GUI, or signal-chain behaviour was changed.
- The reduction is derived from the actual output clock and six-interval reacquisition sequence; it is not a change to the reported number alone.

### New calculated latency envelope

| Prepared range | 48 kHz | 44.1 kHz |
|---|---:|---:|
| Live Vocal, 105 Hz | 923 samples / 19.23 ms | 848 samples / 19.23 ms |
| Extended, 45 Hz | 2142 samples / 44.63 ms | 1968 samples / 44.63 ms |

The current 1.5-period causal grain plus the final confirmation-window age means 10–15 ms is not supported by this scheduler at the full prepared F0 range. Approximately 19.2 ms is the new source-derived Live Vocal candidate. Reaching 12–15 ms would require changing grain support/acquisition architecture and re-proving OLA coverage; it must not be attempted by reducing the host delay alone.

### Validation status

These are source-level changes and a mathematical deadline bound. Compilation, CTest, measured wet group delay, host PDC, and DAW playback remain NOT VERIFIED. The next required verification is the existing empirical wet-group-delay and continuous-OLA test suite at 44.1/48 kHz, followed by a targeted boundary test at the prepared minimum F0 with maximum downward correction. Do not describe the new latency as runtime-verified until those tests execute.


## Work-session engineering checkpoint — 2026-12-16 (direct scheduler-cursor deadline measurement)

- Re-examined the reduced `ceil(2P + 8)` argument against the live scheduling path. The output deadline is governed by `nextSynthesisSourceTime_` (the synthesis cursor), not directly by `latestSourceMark_`. A bound on detected-mark age alone is therefore insufficient to prove the host latency.
- Added test telemetry `maximumRequiredLatencySamples`, measured from the exact cursor, current `outputClock_`, and the same rounded output-centre calculation used by `scheduleGrain()`. It records the minimum integer latency needed for each scheduler candidate to place the first OLA output sample at or after its emission deadline.
- Strengthened `testSpotLiveVocalRangeDownwardShiftMaintainsOlaCoverage()` to assert that the observed maximum requirement is positive and does not exceed the prepared host latency, alongside its existing continuous-wet/no-late-grain checks.
- This is a targeted source-level regression, not a runtime result. It still requires compilation and execution. If the measured requirement exceeds the current 923-sample Live Vocal latency, the latency formula must be revised or the scheduler architecture changed before further reduction.
- No latency value, grain geometry, host PDC, GUI, or signal-chain behaviour was changed. Build, CTest, measured wet group delay, and DAW acceptance remain NOT VERIFIED.


## Work-session engineering checkpoint — 2026-12-16 (105 Hz Live Vocal boundary regression)

- Added `testSpotLiveVocalMinimumF0LatencyBound()` for both 44.1 and 48 kHz. It prepares the engine at exactly 105 Hz, drives a sustained 105 Hz tone, and measures the scheduler's maximum required latency after warm-up.
- The regression requires continuous wet availability throughout the captured interval, zero voiced dry fallbacks, zero late-grain rejections, zero scheduler deadline skips, and a measured required latency no greater than the prepared host latency.
- This complements the existing 116.54 Hz downward-correction test: the new case exercises the maximum prepared source period and its full grain support at the Live Vocal lower boundary.
- The new test is registered once per sample rate in the existing test entry point. No production DSP, host PDC, GUI, or signal-chain code changed in this batch.
- Commit: `0730d6883dc61d875b4f6ef5fd628a00e6f80aa3`; follow-up comment clarification: `21f4b4017a9ebce8c57790946347fadb0521b4a7`.
- Source-level only. GitHub returned no push workflow runs for the test commit at inspection time; compilation, CTest, measured wet group delay, host PDC, and DAW playback remain NOT VERIFIED.
