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
