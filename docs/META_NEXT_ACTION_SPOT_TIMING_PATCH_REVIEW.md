# META TASK — REVIEW THE LIVE SPOT TIMING PATCH AND COMPLETE THE PRODUCTION FIX

**Repository:** `obehiprince26/Ajerry-`  
**Branch:** `main` only  
**Purpose:** Meta must inspect the actual committed C++ changes below, correct any defects in them, then continue the SPOT production timing investigation. This is an engineering task, not a request for another status summary.

## Current committed code to inspect

The instrumentation patch is now in the production source and tests:

- `Source/DSP/SpotProEngine.h` — records the exact previous/latest detector epochs active when each grain is accepted, plus the exact bounded synthesis period supplied to the cursor commit.
- `Tests/DSPFoundationTests.cpp` — checks source-mark membership against that snapshotted pair and checks the next observed synthesis-time hop against the previous accepted grain's requested synthesis period. The test trace prints both epoch values and the requested hop.

The scheduler now passes `boundedSynthesisPeriod` to `scheduleGrain()`; the test-only direct-access wrapper also passes its requested period explicitly. These are instrumentation/test changes only. They do not intentionally change source selection, output placement, latency, PDC, window shape, or GUI.

## Meta — first inspect and correct the patch

1. Fetch the current `main` versions of both files. Do not rely on earlier snapshots or this document alone.
2. Confirm every call to `scheduleGrain()` supplies the exact synthesis period that `commitGrainDecision()` uses.
3. Confirm trace arrays share one index and one accepted-grain count; no double increment, stale index, or out-of-bounds access is possible.
4. Confirm the previous/latest epoch pair is snapshotted at the exact acceptance decision, not inferred later from detector history.
5. Confirm the expected-hop comparison is correctly associated: the requested period recorded for accepted grain k is compared with the time difference from accepted grain k to accepted grain k+1.
6. Challenge the test assumption around deliberate cursor re-anchors. If a re-anchor is a legitimate discontinuity in synthesis time, instrument it explicitly and split the test into normal-hop and re-anchor cases. Do not silently loosen the tolerance or delete the assertion.
7. Confirm all trace writes remain fixed-capacity, allocation-free, bounded, and guarded by `telemetry_ != nullptr`. No logging may be added to the audio thread.
8. Build and run the focused test suite at 44.1 kHz and 48 kHz. Report exact CI run URLs and failing assertions. Until actually run, mark results **NOT RUN**.

## Critical interpretation

The source-cycle assertion proves only that a selected source mark is one of the two observed detector epochs active at acceptance. It does **not** prove phase continuity, perceptual quality, or that the selected epoch is the correct one for the synthesis event.

The requested-hop assertion proves whether the synthesis timeline actually advances by the period the scheduler asked it to use. It does **not** by itself prove that source selection and synthesis placement are correctly mapped.

Do not use either metric as a substitute for the other.

## Main production problem — derive before editing

The production scheduler currently:
- maintains `nextSynthesisSourceTime_` as the synthesis-time cursor;
- chooses `selectedSourceMark` from the two latest observed waveform epochs via `selectSourceMarkForSynthesisEpoch()`;
- writes the source grain around `sourceMark`;
- places that grain at `synthesisCentre`;
- commits the cursor by `boundedSynthesisPeriod` only after the grain decision is accepted.

The measured offset is:

`offset = (synthesisCentre - latencySamples_) - sourceMark`

Do not force this offset to zero by assigning the synthesis cursor to the source mark. That would destroy the requirement that source reads remain centred on observed vocal cycles.

Do not implement an unproven independent source cursor, half-period cycle-slip rule, arbitrary repeat/skip logic, or a wet crossfade without deriving the phase relationship and proving its behaviour.

Before changing production mapping, provide:
- a source/synthesis timeline diagram and equations;
- exact handling of unity, upward correction, downward correction, glide, vibrato, missed epochs, reacquisition, cursor re-anchor, and deadline catch-up;
- worst-case source read age and all interpolation tap bounds;
- proof the input ring retains every required tap until read;
- proof output windows remain ahead of `outputClock_`;
- exact wet-to-wet phase continuity behaviour when source epochs are reused or skipped;
- proof of OLA coverage using the actual flat-top/cosine window and rounded output boundaries.

## Production correction acceptance criteria

Implement the smallest evidence-backed correction that:
1. selects only valid observed source-cycle epochs;
2. preserves source waveform-cycle alignment;
3. advances synthesis timing according to the intended corrected pitch period, with explicitly handled re-anchors;
4. does not create stale, missing, or duplicated synthesis epochs;
5. keeps every source tap causal and resident;
6. maintains positive measured OLA coverage through pitch and voicing transitions;
7. does not introduce audio-thread allocation, locks, blocking, logging, or unbounded loops.

Keep the current host latency and PDC unchanged until measured group delay and host compensation are proven. Do not edit `PluginEditor.cpp`, `PluginEditor.h`, or the master reference document.

## Required regression matrix

At minimum, run:
- 44.1 kHz and 48 kHz;
- Extended minimum range (45 Hz) with a 46.2493 Hz input;
- Live Vocal minimum range (105 Hz);
- unity ratio, upward correction, downward correction, glide, vibrato, voiced/unvoiced transition, and reacquisition;
- actual wet continuity and overlap-weight measurement;
- source epoch membership and requested-vs-actual synthesis hop traces;
- zero voiced dry fallbacks and zero scheduler deadline skips in tests that exercise those paths;
- formant envelope tests at F1 720 Hz, F2 1480 Hz, F3 2560 Hz, measured after alignment to empirical delay;
- full DSP CTest and VST3 workflow;
- GUI source diff proving the two locked editor files are unchanged.

A test that never reaches its target state must fail. Do not weaken thresholds or remove existing tests to obtain green CI.

## Required Meta response

Return, in this order:
1. Review of the actual committed telemetry/test patch, with corrections as a C++ diff.
2. Focused CI evidence and exact test output.
3. Root-cause proof for the source/synthesis timing defect.
4. Minimal production correction diff, or a precise evidence-based reason to keep production mapping on HOLD.
5. Full regression/VST3/GUI verification.
6. Final verdict: **APPROVE**, **APPROVE WITH CORRECTIONS**, or **REJECT**.

Do not return another generic progress report. Return code, test evidence, and a clear technical verdict.
