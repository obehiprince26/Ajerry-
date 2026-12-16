# META IMPLEMENTATION BRIEF — AJERRY SPOT PRO PRODUCTION PSOLA TIMING

**Repository:** `obehiprince26/Ajerry-`  
**Branch:** `main` only  
**Reviewed HEAD:** `16a9b73706a1fe86f2a297e7d8290a7ca4e68411`  
**Engine blob:** `8fb48628bf8806720053edfd9532585008499d03`  
**Tests blob:** `b363a3c038d7176cb4eb6cd0a48e3b64df7fe592`  
**Purpose:** Give Meta a code-level implementation/review path for the remaining major DSP task.  
**Decision:** Production mapping correction remains **HELD** until the source/synthesis relationship is derived and validated. This document is not evidence of a passing patch.

---

## 0. The task in one sentence

Correct the production PSOLA mapping so that each output grain is placed on the intended synthesis timeline while its input window remains aligned to a valid, observed vocal cycle, with bounded causal lookback and continuous weighted overlap-add through pitch changes.

Do not “fix” the offset diagnostic by setting sourceMark equal to the synthesis cursor. That makes the diagnostic zero by construction and removes the source-cycle guarantee.

Do not implement a new source cursor plus skip/repeat cycle slips until Meta proves the state transitions, phase relationship, causal read bounds, and transition crossfade.

## 1. Current code facts from this exact main revision

### 1.1 Production scheduler

In `Source/DSP/SpotProEngine.h`, `scheduleAvailableGrains()`:
- calculates a support period as the maximum of bounded confirmed source period and bounded synthesis period;
- selects a source mark with `selectSourceMarkForSynthesisEpoch(nextSynthesisSourceTime_, previousSourceMark_, latestSourceMark_)`;
- may re-anchor `nextSynthesisSourceTime_` to `latestSourceMark_` when the selected source mark would exceed the available source-age budget;
- calls `scheduleGrain(selectedSourceMark, grainPeriod, nextSynthesisSourceTime_ + latencySamples_)`;
- advances the synthesis cursor only after an accepted grain via `commitGrainDecision()`.

This is the production behaviour to analyse. Keep the distinction explicit:
- sourceMark determines the source read centre/window;
- synthesisCentre determines the output placement;
- `offset = (synthesisCentre - latencySamples_) - sourceMark`.

### 1.2 Grain writer and telemetry

`scheduleGrain()` validates source taps and output bounds, reads the source window around `sourceMark`, and writes it around the rounded output centre derived from `synthesisCentre`.

The existing telemetry already records:
- accepted source marks and synthesis times separately;
- offset statistics;
- source-mark hops and synthesis-time hops separately;
- output centres, starts, ends and half-lengths;
- overlap minimum weight from actual accumulated output weights;
- a source-cycle error against the two current detector epochs.

However, the current source-cycle error is only a scalar minimum distance. It does not preserve the exact active previous/latest epoch pair for each accepted grain. The current tests check that the scalar error is <= 0.5; they do not show which active epoch matched.

The current telemetry does not record the exact requested synthesis period per accepted grain. Therefore the test cannot yet prove that each observed synthesis hop matches the scheduler's requested period.

### 1.3 Current window

The writer uses a flat-top region with cosine edge taper, not a Hann window. The edge taper width is derived from `2 * halfLength - ceil(period)`. Any overlap floor must be calculated from the actual window samples and actual rounded output bounds. Do not quote Hann/Tukey estimates for this code.

### 1.4 Current invalidation concern

The production deadline-skip branch resets source lock, predictor and reacquisition count, then exits. It does not visibly invalidate pending OLA in that branch. Trace the lifecycle of already-written pending grains and establish whether they are still valid after the phase reset. Do not blindly add invalidation to every rejection path: `NotReady` must retain valid work.

## 2. First deliverable: make the current evidence independently auditable

This is a telemetry/test-only patch. It must not change audio, source selection, latency, host PDC, window, or GUI.

### 2.1 Add exact active detector-pair snapshots

In `TestTelemetry`, beside the existing 1024-entry accepted-grain arrays, add:

```cpp
std::array<double, 1024> acceptedPreviousEpochs {};
std::array<double, 1024> acceptedLatestEpochs {};
std::array<double, 1024> acceptedRequestedSynthesisPeriods {};
```

The requested synthesis period is stored per accepted grain. It must be the exact bounded/slew-limited value passed to `commitGrainDecision()`, not a value inferred from the observed output hop.

### 2.2 Pass the requested period to the grain writer explicitly

Change the private helper signature from:

```cpp
GrainDecision scheduleGrain(
    double sourceMark, float period, double synthesisCentre) noexcept;
```

to:

```cpp
GrainDecision scheduleGrain(
    double sourceMark,
    float grainSupportPeriod,
    double synthesisCentre,
    float requestedSynthesisPeriod) noexcept;
```

At the sole production call site in `scheduleAvailableGrains()`, pass the same exact `boundedSynthesisPeriod` value that is passed to `commitGrainDecision()`:

```cpp
const auto decision = scheduleGrain(
    selectedSourceMark,
    grainPeriod,
    nextSynthesisSourceTime_ + static_cast<double>(latencySamples_),
    boundedSynthesisPeriod);

if (!commitGrainDecision(decision, boundedSynthesisPeriod))
    break;
```

Do not silently recompute or clamp a second time inside `scheduleGrain()`. The recorded expected hop must be the exact value used by the cursor update.

If test access or another internal caller invokes `scheduleGrain()`, update that call explicitly and document the expected period. Do not add a fake default that hides missing call-site intent.

### 2.3 Record snapshots only for accepted grains

Inside `scheduleGrain()`, after validation and after the grain has been written, use the accepted trace index consistently:

```cpp
const auto acceptedIndex = telemetry_->acceptedGrains;

if (acceptedIndex < telemetry_->acceptedSourceMarks.size())
{
    const auto traceIndex = static_cast<std::size_t>(acceptedIndex);

    telemetry_->acceptedSourceMarks[traceIndex] = sourceMark;
    telemetry_->acceptedSynthesisTimes[traceIndex] =
        synthesisCentre - static_cast<double>(latencySamples_);

    // Snapshot the exact detector pair active for this accepted grain.
    telemetry_->acceptedPreviousEpochs[traceIndex] = previousSourceMark_;
    telemetry_->acceptedLatestEpochs[traceIndex] = latestSourceMark_;

    // Store the exact value that commitGrainDecision() will add to the cursor.
    telemetry_->acceptedRequestedSynthesisPeriods[traceIndex] =
        static_cast<double>(requestedSynthesisPeriod);
}
```

Merge this with the existing trace-writing block. Do not create a second trace index or increment acceptedGrains twice. Preserve the current bounded capacity and Welford aggregates beyond the trace capacity.

### 2.4 Replace weak assertions with independent assertions

For every trace entry with a following entry:

```cpp
const double sourceMark = telemetry.acceptedSourceMarks[k];
const double previous = telemetry.acceptedPreviousEpochs[k];
const double latest = telemetry.acceptedLatestEpochs[k];

CHECK(std::isfinite(sourceMark));
CHECK(std::isfinite(previous));
CHECK(std::isfinite(latest));
CHECK(std::min(std::abs(sourceMark - previous),
               std::abs(sourceMark - latest)) <= 0.5);

const double actualSynthesisHop =
    telemetry.acceptedSynthesisTimes[k + 1]
    - telemetry.acceptedSynthesisTimes[k];

const double expectedSynthesisHop =
    telemetry.acceptedRequestedSynthesisPeriods[k];

CHECK(std::abs(actualSynthesisHop - expectedSynthesisHop) <= 0.5);
```

The source-cycle assertion and synthesis-hop assertion must remain separate. Do not replace either with an offset-only assertion.

Important: source mark membership in the active detector pair proves only that the selector chose a currently confirmed epoch. It does not prove perceptual phase continuity. Keep that distinction in the test comments and report.

For output coverage, retain the existing actual rounded-boundary checks:
- `outputEnd[k] >= outputStart[k+1]`;
- exact centre/start/end formulas using the recorded synthesis time, latency and half-length;
- positive measured overlap weight at every pair where overlap is expected.

The weight threshold must be derived from the exact flat-top/cosine window and tested operating point. Do not hard-code a universal 0.005 floor before verifying the 105 Hz and Extended cases at both sample rates.

### 2.5 Print first 20 rows from the test thread

Print:
`k, sourceMark, previousEpoch, latestEpoch, synthesisTime, offset, requestedSynthesisPeriod, actualSynthesisHop, outputStart, outputEnd, overlapMinimumWeight`.

No logging from the audio thread. Do not print from inside `scheduleGrain()`.

## 3. Second deliverable: determine the correct production mapping before coding it

Meta must write down and challenge the equations before changing `scheduleAvailableGrains()`.

Use separate symbols:
- (D_j): observed source waveform epochs;
- (S_k): synthesis output-time positions;
- (P_s): measured source period;
- (P_y): requested synthesis period;
- (L): fixed declared latency;
- (H_k): grain half-length.

For every proposed grain:
- source read window is centred on (D_j);
- output window is centred on (S_k + L);
- source taps must be resident at scheduling time;
- output window must be ahead of `outputClock_`;
- output OLA weight must remain valid and nonzero across the transition.

Do not assume (D_j = S_k), and do not assume that nearest-epoch selection is always correct for every pitch ratio. Prove what the source-cycle selection rule should do for:
1. unity ratio;
2. pitch-up;
3. pitch-down;
4. continuous glide;
5. vibrato and noisy/jittered epoch estimates;
6. missed epoch and reacquisition;
7. cursor re-anchor caused by source-age limit;
8. deadline catch-up.

### Candidate two-cursor model — hypothesis only, not approved code

A separate source-selection cursor may be useful, but the simple proposal “advance source cursor by (P_s), synthesis cursor by (P_y), slip when offset crosses half a period” is incomplete.

Before implementing it, answer:
- How is the source cursor updated when a newly measured source interval differs from the predictor?
- How is a missed or rejected epoch reconciled with the cursor?
- How is the nearest *observed* epoch selected without choosing a future/stale epoch outside the current detector window?
- What happens when source cursor age plus (2H) exceeds (L)?
- How are multiple source cycles reused/skipped at extreme ratios?
- What exact wet-to-wet phase-continuity operation occurs at a cycle slip?
- How is a slip crossfade distinct from the existing dry/wet availability smoother?
- What is the worst-case source tap index for every interpolation tap?
- Does the existing ring retain those taps until read?
- How does the rule behave when the period changes during a glide?

If any answer is unknown, keep the production change held and extend the investigation. Do not implement a cycle-slip counter with an arbitrary half-period threshold and call it phase-safe.

## 4. Third deliverable: implement one minimal, evidence-backed production correction

Only after §2 and §3 pass independent review:

1. State the defect in the current mapping with exact source line references and a reproducible failing test.
2. Propose the smallest algorithmic change that preserves observed source-cycle alignment.
3. Show before/after equations for source selection and synthesis placement.
4. Prove source-age/lookback and ring-residency bounds for every accepted grain.
5. Prove output-window scheduling remains ahead of `outputClock_`.
6. Prove OLA coverage at unity, pitch-up, pitch-down, glide and reacquisition.
7. Add a wet-to-wet transition mechanism only if the evidence demonstrates that cycle slips require one; do not assume the dry/wet smoother handles it.
8. Keep the current declared latency and host PDC unchanged until measured group delay and PDC tests justify a change.

Do not combine a window redesign, latency reduction, predictor redesign, or unrelated refactor with this correction.

## 5. Required regression tests

Retain existing tests and thresholds. Add focused tests that independently exercise:
- active source-cycle membership using the snapshotted previous/latest epoch pair;
- synthesis-hop equality to the exact requested period per grain;
- offset sequence and its mean/stddev/range;
- actual rounded OLA boundaries and measured accumulated weight;
- source tap residency and maximum required latency;
- no stale OLA after a genuinely invalid phase reset;
- `NotReady` retains cursor/lock/pending OLA and later renders the retried grain wet;
- pitch-up, pitch-down, unity, glide, vibrato and reacquisition;
- 44.1 kHz and 48 kHz;
- Extended 46.2493 Hz and Live Vocal 105 Hz;
- formant preservation (F1 720 Hz, F2 1480 Hz, F3 2560 Hz) with latency-aligned measurement;
- zero voiced dry fallbacks and zero scheduler deadline skips where the test's operating condition requires them.

A test must fail if its intended condition is never reached. Do not count “zero failures” as success if the test never scheduled a grain or never entered the intended transition.

## 6. Path-specific invalidation audit

For every invalidation/rejection path, record:
- path and line;
- whether pending OLA contains valid future audio;
- whether source phase lock remains valid;
- whether provisional/confirmation state remains valid;
- exact state changes and why.

At minimum inspect:
- `NotReady`;
- production `TooLate`;
- production `OutOfRange`;
- scheduler deadline skip;
- invalid waveform interval;
- predictor rejection;
- stale analysis window / epoch miss;
- bypass/unvoiced;
- minimum-frequency change;
- full reset.

Do not apply one blanket invalidation policy. `NotReady` is a retry and must retain valid state. A true phase reset may invalidate stale OLA, but that must be justified by the path.

## 7. Required measured report — no invented values

Run separate cases at 44.1 and 48 kHz. Report:
- exact source-mark sequence and active epoch pair;
- exact synthesis-time sequence;
- exact requested and measured synthesis hops;
- offset min/max/mean/stddev;
- output starts/ends and overlap-weight minima;
- source tap lookback and maximum required latency;
- wet coverage/fallbacks/deadline skips;
- group delay measured by cross-correlation over ([L-100,L+100]);
- envelope correlation aligned by measured delay;
- per-formant RMSE/correlation;
- CTest and VST3 results;
- GUI source diff proving `PluginEditor.cpp` and `PluginEditor.h` are unchanged.

Every value must include sample rate, test frequency, ratio/mode and test duration. If CI has not executed it, label it **NOT RUN**.

## 8. Hard project constraints

- Commit to `main` only. No new branches.
- Do not edit `PluginEditor.cpp` or `PluginEditor.h`.
- Do not modify the master reference document.
- Do not lower latency or alter host PDC without measured proof.
- No audio-thread allocation, mutex, blocking, logging, or unbounded work.
- Preserve all current tests; do not weaken assertions.
- No studio-readiness claim until the DSP regression, VST3 checks and DAW/listening checks pass.

## 9. Meta's return package

Return these in order:
1. Current-source caller/state-transition table.
2. Telemetry/test-only diff for §2.
3. Independent test logs from 44.1/48 kHz.
4. Root-cause proof for the production mapping.
5. One minimal production correction diff, or a clear explanation why the evidence still requires HOLD.
6. Full regression/CI results and GUI diff.
7. Verdict: **APPROVE**, **APPROVE WITH CORRECTIONS**, or **REJECT**.

**Current verdict:** APPROVE WITH CORRECTIONS for the telemetry/test proof. Production source/synthesis mapping remains **HELD**. No audio fix, test pass, latency achievement, or studio-readiness claim is made here.
