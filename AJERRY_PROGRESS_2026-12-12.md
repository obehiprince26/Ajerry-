# AJERRY / SPOT PRO — Progress Snapshot
Date: 2026-12-12
Repository: obehiprince26/Ajerry-
Branch: main
Verified HEAD at this update: 2fc0c1b41062c26bede0f6cf9bfa8a75f3f10354

## Current status

Predictive PSOLA implementation groundwork and empirical wet-path test instrumentation are committed. Both primary Windows workflows are configured to use the user's existing self-hosted Windows x64 runner. The user's GitHub screenshot showed runner DESKTOP-2FOI4I7 as Online/Idle. Do not register or reconfigure another runner.

## Committed implementation and tests

- Independent waveform-epoch period prediction, fed by confirmed consecutive waveform intervals, with resets on invalid/unvoiced/discontinuous states.
- Causal input-tap bounds checks and predictive source-mark mapping.
- Predictive mapping readiness handling and one-period fallback.
- Regression coverage for fractional tap boundaries, poisoned lookahead, predictive mapping/readiness, and retry behaviour.
- Production-scheduler retry/deadline recovery tests and OLA-hole crossfade tests.
- Telemetry includes epoch detections/misses/readiness, accepted grains, retry and rejection counters, wet-output samples, and voiced dry fallbacks.
- Empirical wet-path capture telemetry uses pre-sized buffers and bounded indexed writes. It captures pre-blend wet samples, dry-leakage weights, and wet-availability flags without push_back or audio-thread allocation.
- Gate 3 tests check exact post-warmup capture count, no capture overflow, continuous wet availability, near-zero dry leakage, finite wet samples, zero voiced dry fallback, and zero too-late rejection for the tested fixtures.
- Wet group-delay test uses a centered one-period sliding RMS envelope demodulator and searches integer lags against declared latency for 45, 110, 233.0819, and 1,000 Hz at both sample rates. This is a regression test, not a verified passing result: CI has not executed it.

## Latest CI routing and diagnosis

Commit fcd61333007b1651a3e3bef9db8be5baa1b2a7a1 — `CI - Route Windows validation to self-hosted PC runner`:
- `.github/workflows/build.yml` Windows job requests `[self-hosted, Windows, X64]`.
- `.github/workflows/verify-vst3-locked-gui.yml` Windows job requests `[self-hosted, Windows, X64]`.
- Linux DSP validation remains on `ubuntu-latest`.

The latest verified main HEAD is 2fc0c1b41062c26bede0f6cf9bfa8a75f3f10354 — `Docs - Update AJERRY progress and CI startup diagnosis`. Its three push-triggered runs all concluded `startup_failure` and each has an empty jobs list:
- Build AJERRY VST3: run 858, ID 49017393708.
- AJERRY VST3 - locked GUI verification: run 593, ID 49017392632.
- CMake on multiple platforms: run 4, ID 49017394556.

The CMake workflow uses hosted Ubuntu/Windows matrix runners, while the two main Windows workflows target the self-hosted runner. Since all three workflows fail before creating jobs, the evidence does not isolate this to the self-hosted runner. Workflow files are reported active. The available GitHub connection exposes no startup error log for zero-job runs and cannot read repository Actions settings or service diagnostics. Exact platform-level cause remains unknown. Do not claim the runner is misconfigured; user screenshot showed it Online/Idle. Do not repeatedly register or reconfigure it.

## Locked constraints

- GUI remains locked. Do not change PluginEditor.cpp or PluginEditor.h layout, controls, labels, colours, tabs, or dimensions.
- Keep declared host latency unchanged:
  - 44.1 kHz: 2,690 samples.
  - 48 kHz: 2,927 samples.
  - Approximately 61 ms at either rate.
- Do not claim or set a lower host latency until measured wet group delay and continuous wet-output behaviour are proven.
- Keep fixed prepared latency; do not dynamically change host PDC from the audio callback.
- No successful build, CTest, DAW test, audible continuity acceptance, or measured reduction in latency is verified.

## Remaining gates — in order

1. Resolve GitHub Actions startup failure. Inspect repository Actions settings and the run's GitHub UI banner/details; REST run records currently provide no jobs or job logs.
2. Once workflows start, run the Windows Release build, DSP regression target, CTest, and VST3 build. Record actual logs and results.
3. Run the same DSP regression suite in the hosted Linux validation job if available.
4. Review failing test/compile diagnostics and fix them in source without touching the locked GUI.
5. Validate wet group delay and continuity in a DAW using a time-aligned marker and real audio. Cover required frequencies and both sample rates.
6. Only after measured delay and continuity pass with adequate margin should getLatencySamples() and host-reported PDC be reconsidered.

## Interpretation

Predictive scheduling changes and Gate 3 instrumentation are implementation/test groundwork. They do not prove lower wet group delay. Host latency remains approximately 61 ms by design. The immediate blocker is CI startup before any job is created; C++ compilation and CTest have not yet run.

## Key files

- Source/DSP/SpotProEngine.h
- Source/DSP/SpotPeriodPredictor.h
- Tests/DSPFoundationTests.cpp
- CMakeLists.txt
- .github/workflows/build.yml
- .github/workflows/verify-vst3-locked-gui.yml
- .github/workflows/cmake-multi-platform.yml
