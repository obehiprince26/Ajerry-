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
