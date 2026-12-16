# META REVIEW — AJERRY SPOT PRO SOURCE/SYNTHESIS TIMING

**Repository:** `obehiprince26/Ajerry-`  
**Branch:** `main` only  
**Review baseline commit:** `c2b8ebce80926124246b35f491f9012f46c12f09`  
**Engine blob:** `8fb48628bf8806720053edfd9532585008499d03`  
**Test blob:** `b363a3c038d7176cb4eb6cd0a48e3b64df7fe592`  
**Status:** Independent timeline instrumentation and tests committed. Production source-selection correction remains HELD. CI was queued when this brief was prepared. No measured results are claimed.

## 1. Decision boundary

The previous proposal to set `sourceMark = nextSynthesisSourceTime_` (§4.4 of the earlier proposal) is rejected as implementation-ready. It makes the diagnostic offset zero by construction, but does not establish pitch-synchronous source-cycle alignment.

Do not implement that change. Do not implement a new `sourceCursor_` plus controlled-slip algorithm merely because it appears conceptually attractive. That algorithm also requires a proof of phase continuity, source-cycle reuse/skip policy, bounded real-time source age, causal tap residency, and overlap continuity.

The next task is to complete and inspect the independent measurements, then prove the mapping before any production change.

## 2. Exact production caller audit

Current `Source/DSP/SpotProEngine.h` has exactly one production call to `scheduleGrain()`:

| Path | Calls `scheduleGrain()`? | Source mark | Synthesis centre |
|---|---:|---|---|
| First anchor detection | No | Stores `detectedEpoch` in `previousSourceMark_` and `latestSourceMark_`; initializes the synthesis cursor | None |
| Reacquisition observations 1–5 | No | Updates the confirmed detected-epoch pair | None |
| Sixth observation / lock completion | No | Re-anchors `nextSynthesisSourceTime_` to `latestSourceMark_` | None |
| Production scheduler | **Yes — sole production caller** | `selectSourceMarkForSynthesisEpoch(nextSynthesisSourceTime_, previousSourceMark_, latestSourceMark_)` | `nextSynthesisSourceTime_ + latencySamples_` |
| Provisional / anchor grain | No such caller exists in this source revision | — | — |
| Other production callers | None found | — | — |

References in this baseline:
- Production call: `scheduleAvailableGrains()`, approximately lines 1229–1287.
- Anchor: approximately lines 1435–1446.
- Lock completion: approximately lines 1552–1555.
- Function definition: approximately line 1724.
- The other textual occurrence of `scheduleGrain(` is the function definition, not another caller.

**Important correction to the earlier handoff:** do not describe anchor, confirmation, or sixth-epoch grains as provisional grains being passed to `scheduleGrain()`. They are not. The current source has no such call path.

## 3. Synthesis cursor audit

The current production source contains these state transitions for `nextSynthesisSourceTime_`:

- Reset: `= 0.0` (approximately line 281).
- Deadline-recovery re-anchor: `= latestSourceMark_` (approximately line 1184).
- Deadline catch-up: `+= boundedSynthesisPeriod` (approximately line 1202).
- Stale-source-age re-anchor: `= latestSourceMark_` (approximately line 1256).
- Startup deferral: `+= boundedSynthesisPeriod` (approximately line 1274).
- First waveform anchor: `= detectedEpoch` (approximately line 1452).
- Sixth-observation lock completion: `= latestSourceMark_` (approximately line 1562).
- Accepted grain: `+= max(1, synthesisPeriod)` inside `commitGrainDecision()` (approximately line 1596).

These are not interchangeable. In particular, the recovery re-anchors and startup deferral must be included in any proposed two-cursor proof. A new source cursor must define what happens at every one of these transitions.

## 4. Independent timing telemetry now committed

The engine now records the detector's actual waveform epochs in a bounded fixed array in both active tracking and the below-minimum analysis path. Active tracking's epoch trace is recorded around lines 1422–1441.

For accepted grains, the engine independently records:
- source mark passed to `scheduleGrain()`;
- synthesis mark `synthesisCentre - latencySamples_`;
- source-to-synthesis offset;
- rounded output centre, start, and exclusive end;
- grain half-length;
- source-cycle error relative to the two most recent confirmed detector epochs;
- minimum accumulated OLA weight over the actual intersection with the preceding accepted output window.

It separately maintains Welford statistics for source-mark hop and synthesis-centre hop. The trace is fixed at 1,024 entries; aggregate statistics continue to update after the trace is full.

The test thread also recomputes each traced source mark's nearest-epoch error against the independently captured detector-epoch history. This is stronger than checking only against the selector's two arguments. It still proves proximity to a detected epoch, not every aspect of perceptual phase alignment or vocal-cycle identity.

Relevant source locations:
- Telemetry fields: approximately lines 25–115.
- Active detector history: approximately lines 1422–1441.
- Source mark, synthesis mark, offset and hop statistics: approximately lines 1823–1950.
- Actual rounded output bounds and overlap weight trace: approximately lines 1951–1980.
- Window function: approximately lines 1782–1804.

## 5. Current test coverage added or extended

The test suite now includes:
- independent source/synthesis timeline reporting for 44.1 and 48 kHz at 45, 110, and 220 Hz;
- independent detector-epoch history and source-cycle error checks;
- exact rounded output-centre/start/end checks;
- consecutive actual output-window intersection and measured overlap-weight checks;
- first-20 source mark / synthesis mark / offset / cycle-error / OLA records;
- 46.2493 Hz diagnostics at 44.1 and 48 kHz;
- 105 Hz prepared Live Vocal diagnostics at 44.1 and 48 kHz;
- a production `NotReady` retry test that now requires the retry counter to advance, accepted grains to occur, wet samples to be emitted, captured wet availability to become true, and zero voiced dry fallbacks.

Key test locations:
- `testSpotProductionSchedulerRetriesTransientNotReady()`: approximately lines 309–344.
- `testSpotSchedulingEventMeasurements()`: approximately lines 653 onward.
- `runSpotTelemetrySteadyStateVoicedTone()`: approximately lines 1467 onward.
- The four required diagnostic invocations: approximately lines 1597–1600.
- Test registrations: `main()`, approximately lines 5048 and 5063.

Do not weaken any existing assertion or remove duplicate-registration checks.

## 6. Window and OLA facts to verify

The current implementation is not a Hann window in the grain-writing loop. It uses a flat-top region with a cosine edge taper:
- `edgeTaperSamples = max(1, 2 * halfLength - ceil(period))`;
- the window is 1.0 in the flat region;
- the edge uses a half-cosine taper.

The actual window is at approximately lines 1775–1804. Do not quote a theoretical Hann minimum weight for this code. The telemetry measures the accumulated weight over the actual rounded overlap. Meta must inspect the exact 105 Hz overlap geometry and returned measurements before accepting a minimum-weight threshold.

## 7. Required source-mapping proof before any DSP correction

Meta must independently establish:

1. Which waveform feature constitutes a valid source pitch mark (the detector currently uses positive-going zero crossings when available, with a peak fallback).
2. How selected source epochs relate to the synthesis centre during pitch-up, pitch-down, unity ratio, glide, vibrato, and reacquisition.
3. Whether the observed source-to-synthesis offset variation is an intended PSOLA source-cycle displacement, a harmful time-varying output delay, or both.
4. Whether the current nearest-of-two-epochs selector is phase-continuous when the pair advances.
5. Whether the proposed two-cursor model has a mathematically consistent cycle-slip policy. State exactly when it skips or repeats a source cycle and how the selected waveform phase remains continuous through that event.
6. Whether a source cursor can remain causally readable within the existing latency budget over long-running pitch shifts. A bounded offset alone is not proof of causal tap residency.
7. Whether all interpolation taps are resident before reads and whether rounded OLA windows cover every output sample.
8. Whether source-cycle slips require a dedicated crossfade. Do not assume the existing wet-availability/dry fallback smoother crossfades between two wet source phases; it does not establish that.
9. Whether formants and transients remain preserved, using objective tests and listening evidence.

Do not connect `resolveMappedSourceMark()` without a separate mapping and causal-lookback proof.

## 8. Invalidation audit — path-specific

Do not apply blanket OLA invalidation. Audit each path separately:
- `NotReady`: retain cursor, lock, and valid pending OLA; later retry must render wet output.
- production `TooLate` / `OutOfRange`: determine whether phase lock is invalid and whether stale OLA must be invalidated.
- stale analysis window / epoch miss;
- invalid interval / predictor rejection;
- scheduler deadline skip;
- bypass / unvoiced;
- range change;
- reset.

The current `commitGrainDecision()` resets source lock/predictor/count for `TooLate` and `OutOfRange`, but does not itself call `invalidatePendingOla()`. Trace its caller and the scheduler's deadline-skip path before deciding whether this is a defect. There are no provisional grain callers in the current source revision, so do not invent provisional-only state transitions.

## 9. Required CI and measured results

Run and report separate 44.1 kHz and 48 kHz outcomes for:
- 46.2493 Hz Extended continuity case;
- 105 Hz Live Vocal preparation;
- 110 Hz and 220 Hz steady tones;
- pitch-up / pitch-down, glide, vibrato, and reacquisition.

Report:
- accepted grain count;
- source mark and synthesis mark sequences independently;
- source-mark hop and synthesis-centre hop min/max/mean/sample-SD;
- source-to-synthesis offset min/max/mean/sample-SD;
- source-cycle error sequence;
- rounded output starts/ends and overlap-weight minimum;
- voiced dry fallbacks and scheduler deadline skips;
- measured wet group delay, cross-correlation alignment, and envelope correlation;
- formant RMSE/correlation at both rates;
- full DSP CTest and VST3 verification.

All measurements are **NOT RUN** until the corresponding CI output is available. Do not invent or infer a pass from committed assertions.

## 10. Hard constraints and deliverables

- Work on `main` only; no feature branches.
- Do not modify `PluginEditor.cpp` or `PluginEditor.h`.
- Do not change the master reference document.
- Do not change declared latency or host PDC without empirical group-delay and PDC evidence.
- No audio-thread allocation, locks, blocking, logging, or unbounded loops.
- Do not weaken or delete tests.
- Do not claim studio readiness until all objective checks and listening/DAW checks pass.

Return:
1. Exact source/test line references for each finding.
2. A corrected production diff only after the mapping proof.
3. Regression-test diffs that independently prove source-cycle alignment, synthesis-hop regularity, actual OLA coverage, and successful `NotReady` rendering.
4. Separate CI outcomes for both sample rates.
5. Before/after timing, continuity, formant, and latency measurements.
6. Final verdict: **APPROVE**, **APPROVE WITH CORRECTIONS**, or **REJECT**.

**Current decision:** investigation and independent telemetry are approved; production mapping changes remain **HELD**. No zero-offset shortcut, no speculative source-cursor implementation, no studio-readiness claim.
