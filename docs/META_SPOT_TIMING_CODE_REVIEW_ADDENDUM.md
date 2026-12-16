# META CODE REVIEW ADDENDUM — SPOT SOURCE/SYNTHESIS TIMING

**Repository:** `obehiprince26/Ajerry-`  
**Branch:** `main` only  
**Reviewed head:** `4ae7321f78d01084d3e97bb5e41534b88e25f9fa`  
**Engine blob:** `8fb48628bf8806720053edfd9532585008499d03`  
**Test blob:** `b363a3c038d7176cb4eb6cd0a48e3b64df7fe592`  
**Decision:** instrumentation review continues; production source mapping remains **HELD**.  
**Build/test status at review time:** Actions jobs queued; no execution result or measured pass is claimed.

## 1. Scope and non-negotiable decision

This addendum reviews the actual current `main` code, not the earlier supplied snapshot.

Do not implement either of these shortcuts:
- `sourceMark = nextSynthesisSourceTime_`;
- a new `sourceCursor_` with skip/repeat cycle-slip logic, unless its phase continuity, source-age bound, causal tap residency, and slip crossfade are independently derived and tested.

The first shortcut destroys independent source-cycle selection. The second is a plausible design hypothesis, not yet an implementation proof.

Keep GUI files, declared latency/PDC, master reference, and current production source-selection behaviour unchanged in this review patch.

## 2. Current production call path — verified

The sole production call to `scheduleGrain()` is in `scheduleAvailableGrains()`:

```cpp
double selectedSourceMark = selectSourceMarkForSynthesisEpoch(
    nextSynthesisSourceTime_, previousSourceMark_, latestSourceMark_);

const auto decision = scheduleGrain(
    selectedSourceMark, grainPeriod,
    nextSynthesisSourceTime_ + static_cast<double>(latencySamples_));
```

The function is passed:
- `sourceMark`: selected observed waveform epoch; used for source extraction;
- `synthesisCentre`: synthesis cursor plus declared latency; used for output placement.

The accepted-grain offset is therefore:
`(synthesisCentre - latencySamples_) - sourceMark`.

Anchor detection, observations 1–5, and sixth-observation lock completion do not call `scheduleGrain()` in this revision. They establish/update detector history and synthesis-cursor state. Do not describe them as provisional grain callers.

The scheduler also contains several distinct cursor transitions:
- deadline catch-up advances the cursor by bounded synthesis periods;
- source-age recovery may re-anchor it to `latestSourceMark_`;
- cold-start deferral advances it;
- first anchor and sixth-observation completion initialise/re-anchor it;
- accepted production grains advance it in `commitGrainDecision()`.

Any proposed second cursor must define corresponding transitions for every one of these cases. A design that describes only steady-state grains is incomplete.

## 3. Current instrumentation — what it proves and what it does not

The current engine records independently:
- source mark passed to the grain writer;
- synthesis time derived from `synthesisCentre - latencySamples_`;
- source-to-synthesis offset;
- source-mark hop;
- synthesis-time hop;
- rounded output centre/start/end and half-length;
- overlap minimum accumulated weight over the actual rounded intersection with the preceding accepted output window;
- source-cycle error against the two currently retained detector epochs.

It uses fixed-size traces and Welford aggregates. No dynamic allocation is introduced by these diagnostic updates.

The current flat-top/cosine-edge window is in the grain-writing loop. It is not a Hann window. Do not quote Hann overlap estimates for this implementation.

### Important limitation A — source-cycle identity test

The test helper recomputes each source mark's nearest distance against the entire detector-epoch trace captured during the run. That proves the source mark matches *some* detected epoch in the captured history. It does not prove it matches one of the two epochs that were available to the production selector at the exact moment that grain was scheduled.

A future epoch in the trace could satisfy the all-history nearest-distance check even if the source mark were stale relative to the active detector pair.

**Required correction:** snapshot the active detector pair at acceptance time and test against that pair. Add fixed arrays to test telemetry:

```cpp
std::array<double, 1024> acceptedPreviousEpochs {};
std::array<double, 1024> acceptedLatestEpochs {};
```

At the same point that the accepted source mark is recorded:

```cpp
telemetry_->acceptedPreviousEpochs[traceIndex] = previousSourceMark_;
telemetry_->acceptedLatestEpochs[traceIndex] = latestSourceMark_;
```

On the test thread:

```cpp
const double previousError = std::abs(
    acceptedSourceMarks[k] - acceptedPreviousEpochs[k]);
const double latestError = std::abs(
    acceptedSourceMarks[k] - acceptedLatestEpochs[k]);
CHECK(std::min(previousError, latestError) <= 0.5);
```

Retain the all-history diagnostic as a separate diagnostic if useful, but do not use it as the sole selector-correctness assertion. This verifies membership in the actual pair, not perceptual phase continuity.

### Important limitation B — synthesis hop test

The current tests establish that synthesis times increase and that their statistics are finite. They do not compare each observed synthesis hop with the synthesis period requested by the scheduler.

A positive, finite standard deviation is not a hop-regularity assertion.

**Required correction:** record the exact requested synthesis period associated with each accepted scheduling decision in a fixed test trace. Do not reconstruct it from the observed synthesis marks. Then assert:

```cpp
const double actualHop =
    acceptedSynthesisTimes[k] - acceptedSynthesisTimes[k - 1];
const double expectedHop = acceptedRequestedSynthesisPeriods[k - 1];
CHECK(std::abs(actualHop - expectedHop) <= 0.5);
```

The exact trace write location must preserve the scheduler's actual requested period through `scheduleAvailableGrains()` into the accepted-grain telemetry. Do not add a second independently maintained period that can drift from the value passed to `commitGrainDecision()`.

If a source-period transition intentionally changes the requested synthesis period, the expected trace must record that per grain. Do not assert a constant hop across a glide.

### Important limitation C — overlap telemetry

The engine measures accumulated OLA weight over the actual intersection of adjacent accepted windows. That is materially better than inferring coverage from `H` and a nominal period.

However:
- the first accepted grain has no preceding-window overlap measurement;
- a zero result means no positive intersection was measured;
- the weight is measured after the current grain has been accumulated;
- the test must keep checking exact rounded starts/ends and every consecutive pair;
- the flat-top/cosine window's minimum must be accepted from measured samples, not a Hann/Tukey theoretical estimate.

The test should assert a positive intersection and the appropriate measured minimum only after verifying the current window implementation and the tested operating point. Do not assume a universal `0.005` threshold without checking the exact flat-top edge geometry for 105 Hz at both rates.

## 4. Required review patch — instrumentation/test only

Meta should implement and challenge the following narrow corrections before any production mapping change:

1. Snapshot `previousSourceMark_` and `latestSourceMark_` for every accepted grain.
2. Record the scheduler's actual requested synthesis period for that accepted grain, without deriving it from the observed hop.
3. Assert each selected source mark is one of the two detector epochs active at that grain's acceptance.
4. Assert actual synthesis hop equals that grain's recorded requested synthesis period within the documented rounding tolerance.
5. Keep exact rounded OLA-boundary assertions and actual accumulated-weight measurements.
6. Print first 20 records with source mark, both active detector epochs, synthesis mark, offset, requested synthesis period, actual synthesis hop, output bounds, and overlap minimum weight.
7. Run separate 44.1 kHz and 48 kHz cases for 46.2493 Hz Extended and 105 Hz Live Vocal, plus unity and non-unity pitch ratios, pitch-up/down, glide, vibrato, and reacquisition.
8. Preserve all existing assertions and registrations. No threshold weakening and no claims of results until CI logs exist.

All traces remain fixed-capacity and allocation-free. Diagnostic output stays on the test thread; no audio-thread logging.

## 5. Production mapping questions Meta must answer before proposing code

1. Is the source mark a positive-going zero crossing, peak fallback, or another phase landmark in each tested signal condition?
2. Does selecting the nearest of the two active epochs preserve the correct source-cycle identity through pitch-up, pitch-down, glide, vibrato, and reacquisition?
3. Which part of the measured offset variation is intentional source/synthesis time displacement required by pitch conversion, and which part creates audible envelope or phase modulation?
4. What is the maximum source-mark age plus extraction lookback at every pitch ratio, including cold acquisition and cursor re-anchors?
5. Are all interpolation taps resident before every source read under the existing latency and ring sizes?
6. If a source cycle is skipped or repeated, what exact waveform-phase relationship is preserved across the transition? Where is the dedicated wet-to-wet crossfade, and how is it proven not to be merely the dry/wet availability smoother?
7. Does the proposed mapping preserve actual vocal formants and transients? Supply measured formant RMSE/correlation and listening evidence.
8. Does every output sample receive valid OLA weight through pitch transitions and reacquisition?

Do not use `resolveMappedSourceMark()` as a shortcut. It requires its own source mapping and causal-lookback proof.

## 6. Path-specific invalidation audit

Do not add blanket invalidation. Inspect each path and state exactly what it invalidates:
- `NotReady`: retain the pending cursor/lock/valid OLA and prove later wet rendering;
- production `TooLate` / `OutOfRange`: prove whether phase lock is invalid and whether pending OLA is stale;
- stale analysis window / epoch miss;
- invalid waveform interval;
- predictor observation rejection;
- scheduler deadline skip;
- bypass / unvoiced;
- minimum-frequency range change;
- reset.

There are no provisional-grain `scheduleGrain()` callers in this source revision. Do not add provisional-only handling based on a caller that does not exist.

## 7. CI state at this review

At the time of this audit, the latest push on `main` had these runs queued:
- VST3 build: https://github.com/obehiprince26/Ajerry-/actions/runs/49935931849
- locked GUI verification: https://github.com/obehiprince26/Ajerry-/actions/runs/49935931737

Queued is not passed. Fetch the final jobs and logs before reporting outcomes.

## 8. Hard constraints and required deliverables

- `main` only; no branches.
- Do not modify `PluginEditor.cpp` or `PluginEditor.h`.
- Do not modify the master reference document.
- Do not change declared latency or host PDC without empirical group-delay/PDC evidence.
- No audio-thread allocation, locks, blocking, logging, or unbounded loops.
- Do not weaken or delete tests.
- Do not report studio readiness until objective regression and DAW/listening checks pass.

Return:
1. Reviewed code diff with exact line references.
2. The corrected independent telemetry/test diff.
3. A production mapping proposal only after the above questions are answered.
4. Separate measured 44.1/48 kHz CI results.
5. Before/after source mapping, wet continuity, formant, and latency evidence.
6. Verdict: **APPROVE**, **APPROVE WITH CORRECTIONS**, or **REJECT**.

**Current verdict:** APPROVE WITH CORRECTIONS for further instrumentation/test review. Production source mapping remains **HELD**. No audio correction, measured pass, or studio-readiness claim is made by this addendum.
