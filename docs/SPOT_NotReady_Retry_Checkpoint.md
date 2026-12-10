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
