# SPOT pending NotReady retry checkpoint — 2026-12-10

## Implemented on main
- Centralized the PSOLA grain-decision transition in `SpotProEngine::commitGrainDecision()`.
- `NotReady` now has an explicit no-consume transition: the pending synthesis cursor and phase/reacquisition state remain unchanged.
- `Accepted` advances the pending synthesis cursor exactly once.
- `TooLate` and `OutOfRange` invalidate the source-phase anchor and clear reacquisition progress without consuming the pending cursor.
- Added deterministic regressions for repeated NotReady retries, exactly-once acceptance advancement, and NotReady followed by TooLate invalidation.
- No GUI files, CMake, predictor policy, latency calculation, dry path, stereo path, or signal-chain order were changed.

## Validation
- Changes are committed to `main`; source-level inspection only.
- Compilation and execution of DSP tests are NOT VERIFIED. The latest hosted Actions runs fail before useful build/test evidence is available.
- This test seam validates the scheduler decision-state contract deterministically; it does not by itself prove naturally occurring production NotReady timing or continuous wet OLA coverage.
- Full build and CTest remain deferred to final validation.

## Next batch
- Add a scheduler-level controlled fixture that exercises a pending epoch through repeated NotReady, later Accepted, and input-ring expiry without bypassing the production causal-readiness invariant.
- Then test NotReady/deadline interleaving and stereo OLA coherence.

## Follow-on expiry regression — 2026-12-10
- Added a deterministic transition regression for NotReady followed by OutOfRange (source-ring expiry): the pending synthesis cursor is not consumed, phase continuity is invalidated, reacquisition resets, and no current-generation OLA data is introduced.
- Test source is committed; execution remains NOT VERIFIED.
- Next unresolved work is a production-scheduler fixture that can model retry timing without injecting impossible future source marks or weakening causal source-readiness checks.


## Production-scheduler fixture investigation — 2026-12-10
- Inspected the production path from `processBlock()` through `updatePitchMarksAndSchedule()`, `findWaveformEpoch()`, `scheduleGrain()`, and `validateGrain()`.
- The current production scheduler selects source marks only from detected waveform epochs. The epoch search is gated by `sampleClock_ >= expectedAnalysisMark_ + radius + 1`; its search upper bound is `expectedAnalysisMark_ + radius`, therefore every detected mark is at most `sampleClock_ - 1`.
- `scheduleGrain()` uses that selected mark as `sourceEnd`. Consequently its interpolation guard (`floor(sourceEnd) + 1`) is already resident when validation runs. A naturally produced `NotReady` from this scheduler path is therefore unreachable under the current causal-readiness invariant; the existing test that directly supplies `NotReady` only tests the decision transition, not production scheduling.
- Do not manufacture a future source mark, falsify `sampleClock_`, or weaken validation to force this state. Those approaches would make the fixture test an impossible production state.
- Safe next implementation: introduce a narrowly scoped, deterministic test seam at the source-readiness boundary (without changing the production default or allowing future reads), then exercise retry/accept/expiry transitions through the same pending-epoch scheduling routine. In parallel, add real-processBlock coverage for deadline interleaving and stereo OLA coherence. Full build/CTest remain deferred to final validation.
- No DSP or GUI source changed in this investigation; no execution is claimed.


## Main-branch resume — 2026-12-10 (scheduler retry batch)

- Re-fetched the current `main` versions of `SpotProEngine.h`, `DSPFoundationTests.cpp`, and this checkpoint. The latest main commits are `9817a8bec75f667b09d686b39fa165886d44dec5` (deterministic retry seam) and `db92d62ca2bfcd1466abd6ad41cc111291e75e36` (production-scheduler transient retry regression).
- The test suite now drives `processBlock()` with a steady 220 Hz signal, injects eight transient `NotReady` decisions, and checks that the injected retries are exhausted and valid OLA data is subsequently scheduled. Existing focused tests also cover repeated no-consume transitions, exactly-once cursor advancement, `NotReady` followed by `TooLate`, and `NotReady` followed by source expiry (`OutOfRange`).
- Important test boundary: the deterministic injection currently returns `NotReady` at the start of `scheduleGrain()`, before `validateGrain()` executes. The real scheduler loop and decision-commit path are exercised, but this does not simulate a naturally occurring validator-level future-source condition; under the current epoch-search gate, such a condition appears unreachable. Do not describe this as proof that the validator naturally retries a future source span.
- Batch status: implementation and regression source are present on `main`; code inspection completed. Compilation, DSP test execution, full build, CTest, packaging, GUI and DAW acceptance remain NOT VERIFIED. No full build was run mid-batch, per the agreed workflow.
- Constraints preserved: GUI untouched; fixed host latency and dry/PDC alignment unchanged; predictor policy, stereo analysis linkage, CMake, Catch2 configuration and signal-chain order unchanged.

## Next batch — stereo OLA coherence and recovery interleaving

- Add focused production-`processBlock()` tests proving left/right channels share the same OLA schedule and weight through wet scheduling, a forced OLA gap, and recovery; cover in-phase and anti-phase input without channel skew.
- Add a bounded production-scheduler interleaving regression for transient `NotReady` retries followed by a missed output deadline, asserting no emitted OLA slot is overwritten and wet output remains disabled until fresh-anchor reacquisition.
- Keep all test seams deterministic and disabled by default. Do not weaken `validateGrain()`, invent source marks, change host latency, or claim hole-free wet OLA from dry fallback.
- After the remaining small fixes are consolidated, run the full build and CTest once at the final validation stage. Record actual Actions/build logs; do not infer a failure cause from unavailable logs.


## Next-batch progress — stereo OLA coherence

- Added `testSpotStereoOlaUsesSharedScheduleAndWeight()` to `Tests/DSPFoundationTests.cpp` and registered it in `main()`. It feeds identical left/right source channels through the real `SpotProEngine::processBlock()` path at 48 kHz / 128-sample blocks, checks every output sample is finite, and asserts the channel outputs remain equal within `1e-6` across startup, wet scheduling and fallback.
- Test commit on `main`: `cf0cdaa602f7f473cf2a2c9ecd851e51fbf211f2`. This is source added, not executed; it does not replace the existing anti-phase and unequal-channel-ratio tests.
- Remaining small fixes in this batch: add stereo recovery/forced-OLA-gap coverage and production-scheduler `NotReady`/deadline interleaving assertions. Then final build + CTest once, with actual logs.

- Follow-up: extended the stereo regression to inject eight deterministic transient `NotReady` decisions before wet recovery. It now also asserts the retry injection is exhausted and current-generation OLA data is pending, while identical channels remain sample-aligned. Follow-up test commit: `54faa295250fdd06de398c4ed7a729443edb662d`.


## Stereo OLA gap and retry/deadline regressions — 2026-12-10
- Added `testSpotStereoOlaGapRecoversWithoutChannelSkew()`: waits for a real scheduled wet sample, clears the next shared OLA slot to force a deterministic one-sample hole, then checks finite/equal stereo output and renewed current-generation OLA scheduling.
- Added `testSpotProductionRetriesThenDeadlineReanchors()`: exercises transient retry injection through `processBlock()`, then forces a bounded missed deadline and asserts stale OLA is invalidated and phase reacquisition is required.
- The deadline test seam now invalidates the current OLA generation before constructing its deterministic late-epoch fixture, preventing stale scheduled samples from masking the assertion.
- Test source committed on `main` as `d64c3f11c3376fbad9a59f37c7b7a5159705447f`.
- Validation is source-level only (insertion anchors, registrations, and test-seam wiring inspected). Compilation and execution remain NOT VERIFIED. Hosted Actions have previously failed before runner execution; no cause is inferred. Full JUCE/VST3 build and CTest remain deferred to the final validation stage.
- Stereo OLA recovery/retry small-fix checklist is now implemented in source. Next work moves to the next DSP batch; preserve GUI, CMake, and Catch2 locks.
