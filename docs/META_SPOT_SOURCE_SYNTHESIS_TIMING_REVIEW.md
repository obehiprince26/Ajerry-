# META REVIEW — AJERRY SPOT PRO SOURCE/SYNTHESIS TIMING CORRECTION

**Repository:** `obehiprince26/Ajerry-`  
**Branch:** `main` only  
**Current instrumentation commit:** `92a5c5c51d136cce90db344bd6549c0edf8c6948`  
**Engine instrumentation commit:** `9428198b356eee6daca09a8e6bc6d15bd595a949`  
**Status:** Diagnostic code committed; production DSP correction NOT implemented; CI was still running when this note was written.

## 1. Your task

Independently review the new timing telemetry and the production scheduling/source-read path. Then propose and implement the smallest correct production correction for any proven timing defect.

Do not accept a mathematically zero source-to-synthesis offset as proof of correct PSOLA. Do not change the production source-mark selection until you have proved that the replacement preserves waveform-cycle alignment, pitch accuracy, formants, causal reads, and output continuity.

## 2. What changed

Only test telemetry and its reporting were changed:

- `TestTelemetry` now maintains Welford minimum, maximum, mean, and sample standard deviation for source-to-synthesis offset.
- It separately measures output synthesis-centre hop (not source-mark hop).
- It stores a fixed 1,024-entry synthesis-time trace alongside the existing offset trace.
- Aggregates continue updating after the fixed trace fills; no dynamic allocation was introduced.
- The DSP test prints the first 20 offset/synthesis-time pairs and aggregate statistics from the test thread.

These changes do not alter grain selection, scheduling, OLA, latency, windows, or GUI.

## 3. Important source facts to verify

The current production scheduler in `Source/DSP/SpotProEngine.h`:

1. Generates synthesis epochs from `nextSynthesisSourceTime_`.
2. Selects an observed source waveform epoch using `selectSourceMarkForSynthesisEpoch(synthesisTime, previousSourceMark_, latestSourceMark_)`.
3. Calls `scheduleGrain(selectedSourceMark, grainPeriod, nextSynthesisSourceTime_ + latencySamples_)`.
4. Advances the synthesis cursor by the bounded synthesis period after an accepted grain.

Inside `scheduleGrain()`:

- Source samples are read around `sourceMark`.
- Output placement is centred from `synthesisCentre`.
- The reported offset is `(synthesisCentre - latencySamples_) - sourceMark`.

Thus source-cycle selection and output synthesis placement are intentionally separate. A proposal that simply sets `sourceMark = nextSynthesisSourceTime_` must demonstrate that the selected source coordinate remains a valid pitch-synchronous waveform epoch. Do not assume this.

## 4. Required independent measurements

Run the timing diagnostics at 44.1 kHz and 48 kHz, including:

- 46.2493 Hz, the known failing continuity case.
- 105 Hz prepared Live Vocal range.
- 110 Hz and 220 Hz steady tones.
- Upward and downward correction, glide, vibrato, and reacquisition.

Report for every case:

- accepted grain count;
- source-to-synthesis offset min/max/mean/sample-SD;
- first 20 offset/synthesis-time pairs;
- output synthesis-centre hop min/max/mean/sample-SD;
- source-mark hop separately (do not label it synthesis hop);
- accepted output-start spacing and actual rounded OLA intervals;
- zero/nonzero wet fallback and scheduler deadline-skip counts;
- measured wet group delay and envelope correlation aligned by measured delay;
- formant measurements at both sample rates.

The fixed trace is capped at 1,024 entries, but aggregates must continue to include all accepted grains. Explicitly verify this behavior.

## 5. Required design proof before changing source selection

Explain and prove:

1. What coordinate is a valid source pitch mark in this engine?
2. How is the selected source cycle related to the synthesis centre during pitch-up, pitch-down, and 1:1 operation?
3. Does the current nearest-observed-mark policy cause the measured delay variation, or is the measured variation actually an intended PSOLA source-cycle displacement?
4. If a continuous source mapping is proposed, show its phase continuity across each newly detected waveform epoch and across predictor updates.
5. Prove all source interpolation taps are resident before reading them.
6. Prove rounded output windows cover every rendered sample and that OLA weights remain finite and bounded.
7. Prove the correction does not increase actual measured group delay beyond the declared latency or alter host PDC.
8. Explain how the correction preserves formants and transients.

Do not use `resolveMappedSourceMark()` unless you prove its source mapping and causal lookback. Do not connect it merely because its name sounds appropriate.

## 6. State invalidation review

Do not add `invalidatePendingOla()` and provisional-state clearing to every error path mechanically.

Trace each transition separately: stale analysis window, epoch miss, invalid interval, predictor rejection, scheduler deadline skip, `NotReady`, `TooLate`, `OutOfRange`, bypass, unvoiced input, range change, and reset.

For each, state whether pending OLA is valid, whether phase lock remains valid, and whether provisional epochs remain valid. Preserve the existing `NotReady` retry contract: it must not consume the pending synthesis epoch or discard valid pending OLA.

## 7. Regression requirements

Add or extend tests without weakening existing thresholds:

- source-cycle alignment is independently verified, not inferred from a zero offset;
- synthesis-centre hop is checked against the requested synthesis period;
- source-mark hop is measured separately;
- no duplicate or backward source-cycle selection except where a documented PSOLA reuse policy explicitly permits it;
- exact rounded OLA coverage and minimum weight are measured;
- no voiced dry fallbacks or scheduler deadline skips in the required steady-state cases;
- envelope correlation remains greater than 0.85 after alignment by measured delay;
- group delay is measured by cross-correlation in the specified narrow window around declared latency;
- formant envelope tests pass at 44.1 and 48 kHz;
- `NotReady` retains cursor, lock, and valid pending OLA;
- all tests remain registered exactly once.

Do not invent measurements. Clearly label each result PROVED, DISPROVED, UNPROVEN, or NOT RUN.

## 8. Hard project constraints

- Work on `main` only; no feature branches.
- Do not modify `PluginEditor.cpp` or `PluginEditor.h`.
- Do not change the master reference document.
- Do not change declared latency without measured group-delay and PDC evidence.
- No audio-thread allocation, locks, blocking, logging, or unbounded loops.
- Do not remove or weaken existing tests.
- Do not claim studio readiness until CI and listening/DAW checks pass.

## 9. Deliverables

Return:

1. Exact source and test file/line references for every finding.
2. A corrected implementation diff, not pseudocode.
3. A test diff with assertions that fail when required conditions are not reached.
4. CI results for 44.1 and 48 kHz.
5. Before/after timing, continuity, formant, and latency measurements.
6. A final verdict: APPROVE, APPROVE WITH CORRECTIONS, or REJECT.

**Important:** The current commits add measurement capability only. They are not the DSP fix and are not evidence that the 0.785 envelope-correlation failure has been corrected.


---

## Addendum — independent timeline telemetry committed; production mapping remains HELD

**Source revision:** `main` after telemetry commits `d7a35d6198479b3e44cb74276e69327043ae7e4e` and `8926e6e94984ea3daf9eae1faeb252b032b744c9`.  
**Test revision:** `b2ba1089e72a9a6415bb59042ee24695ab1b1481`.  
**No production source-selection change was made.**

### A. Actual scheduleGrain caller table

Inspection of the current engine source finds one production call site (excluding the function definition):

| Path | Calls scheduleGrain? | Source mark | Synthesis centre |
|---|---:|---|---|
| First anchor detection | No | Stores `detectedEpoch` in source-mark state and initializes `nextSynthesisSourceTime_` | None |
| Reacquisition observations 1–5 | No | Updates confirmed previous/latest detected epochs | None |
| Sixth observation / lock completion | No | Re-anchors synthesis cursor to `latestSourceMark_` | None |
| Production scheduler | Yes — only call site | `selectSourceMarkForSynthesisEpoch(nextSynthesisSourceTime_, previousSourceMark_, latestSourceMark_)` | `nextSynthesisSourceTime_ + latencySamples_` |
| Other callers | None found | — | — |

The production call is at the current engine line approximately 1264; the function definition is approximately 1699. Re-fetch line numbers after subsequent edits.

### B. Cursor assignment audit

The current source contains these distinct cursor operations; do not summarize them as only three assignments:

- Anchor initialization: `nextSynthesisSourceTime_ = detectedEpoch`.
- Lock completion: `nextSynthesisSourceTime_ = latestSourceMark_`.
- Cold-acquisition / stale-cursor recovery: `nextSynthesisSourceTime_ = latestSourceMark_` (two separate recovery sites).
- Deadline catch-up: increments by `boundedSynthesisPeriod`.
- Startup deferral: increments by `boundedSynthesisPeriod`.
- Accepted production grain: increments in `commitGrainDecision()` by the passed synthesis period.

These are separate state transitions and must be assessed individually before proposing a second cursor.

### C. Independent telemetry now recorded

For each accepted grain, the fixed 1,024-entry trace now independently records:

- source mark passed to `scheduleGrain()`;
- synthesis mark `synthesisCentre - latencySamples_`;
- source-to-synthesis offset;
- rounded output centre, output start, and exclusive output end;
- grain half-length;
- distance from the selected source mark to the nearer of the two confirmed waveform epochs retained by the detector;
- minimum accumulated OLA weight over the actual intersection with the preceding accepted output window.

The engine also maintains bounded Welford statistics for source-mark hop separately from synthesis-centre hop. The test checks source-cycle proximity independently, verifies actual rounded output boundaries, checks consecutive output-window intersection, and prints the first 20 source/synthesis/offset/error/OLA records from the test thread.

**Interpretation caveat:** the current source-cycle-error metric is proximity to the detector's two retained confirmed epochs, not a full historical nearest-epoch search. It is an independent check of the current two-candidate selector, not a universal source-phase proof. A stronger source-cycle phase metric may require retaining a bounded epoch history or generating an independent reference epoch sequence in the test.

### D. Current review boundary

- `sourceMark = nextSynthesisSourceTime_` is NOT implemented.
- The proposed `sourceCursor_` plus controlled-slip model is NOT implemented.
- No production scheduling, OLA window, latency, host PDC, or GUI behavior was changed by these telemetry commits.
- The two-cursor proposal is a candidate model, not yet a proved correction. Meta must prove its slip policy, source-cycle phase continuity, and causal source availability before implementation.
- CI/test measurements remain NOT RUN until workflow results are returned. No measured offsets, cycle errors, overlap weights, group delay, or formant results are asserted here.


### E. Diagnostic coverage update

The diagnostic test now runs four deterministic cases in the same registered test:

- 44.1 kHz, 46.2493 Hz, Extended preparation (45 Hz minimum);
- 48 kHz, 46.2493 Hz, Extended preparation;
- 44.1 kHz, 105 Hz, Live Vocal preparation (105 Hz minimum);
- 48 kHz, 105 Hz, Live Vocal preparation.

It retains detector epoch history from warm-up, then computes each accepted source mark's nearest-epoch error on the test thread against that independent captured history. The test separately checks the synthesis-mark sequence, actual rounded output centres/starts/ends, adjacent output-window intersection, and measured minimum accumulated OLA weight in each actual overlap. It requires more than ten accepted grains and prints the first twenty records.

**Current latest test commit:** `8789d4e07de536818659b686d91f375ab48ed6a9`.  
**Current latest engine commit:** `78a21cdba9235fb1606e10b9483c12bbada786ef`.

No CI run has yet been returned for these commits by the GitHub workflow-run lookup. Therefore every numerical diagnostic and every test outcome remains **NOT RUN**. Do not infer success from the presence of assertions.
