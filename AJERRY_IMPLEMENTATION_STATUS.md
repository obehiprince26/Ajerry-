# AJERRY Implementation Progress

Last audited: 2026-12-06
Branch: `main`
Baseline commit: `aeda38215e60ca9b3ab532620330074562f11fc9`

## Rules that remain locked
- `AJERRY_MASTER_REFERENCE_AND_LOGIC.txt` is the normative specification.
- The existing GUI layout is locked. No controls, labels, panels, meters, positions, colours, or page order may be added, removed, renamed, moved, or redesigned.
- LISTEN is read-only and must never alter the main audio path or automatically change user parameters.
- SPOT pitch correction remains continuous while the one-minute BPM/key LISTEN capture runs.
- BPM and confidence are published and locked only after a valid complete 60-second capture. Key remains a candidate until the existing user lock action.
- Treat every item below as a verified finding or an open task, not as a claim of completion.

## Verified CI state
- Workflow: `Build AJERRY VST3`
- Run: [47676821228](https://github.com/obehiprince26/Ajerry-/actions/runs/47676821228)
- Head: `aeda38215e60ca9b3ab532620330074562f11fc9`
- Both attempts failed before any workflow step ran. The latest job record has `runner_id: 0`, no runner name, and an empty `steps` array.
- The available run/job records do not expose a diagnostic message or compiler output. Therefore this is not yet evidence of a C++ compile failure, and the root cause must not be guessed.
- Build and DSP regression tests are NOT verified green.

## Confirmed implementation gap
### GATE LISTEN thread ownership and statistics
- `Source/PluginProcessor.cpp` currently accumulates GATE LISTEN sample-square statistics and a linked-peak histogram inside `processBlock()`.
- The current implementation uses a sample-level 2 dB linked-peak histogram and a 95th-percentile linked level.
- This does not meet the master requirement for worker-thread statistical analysis based on 10 ms RMS frames and the specified 10th-percentile RMS measurement.
- The audio callback must be reduced to bounded, allocation-free feature publication and exact sample counting. Statistical aggregation and percentile calculation belong on the analysis worker.
- Keep the main audio signal untouched by LISTEN. Preserve explicit user control of THRESHOLD and RANGE; publish suggestions only.

## Existing components inspected
- `Source/DSP/MpmAnalysisWorker.h`: background worker currently owns MPM pitch analysis, BPM onset history/autocorrelation, and key/chroma candidate analysis.
- `Source/DSP/SpscAudioFifo.h`: bounded SPSC FIFO with acquire/release publication and fixed storage.
- `Source/PluginProcessor.cpp`: current GATE capture still performs statistical aggregation on the audio callback; SPOT sends bounded sample records to the worker and counts the capture duration on the audio thread.
- `Source/PluginProcessor.h`: retains GATE capture accumulators/histogram as processor members.
- `Tests/DSPFoundationTests.cpp`: covers MPM tones, silence/DC/non-finite rejection, median reset, SPOT pitch correction, stereo level ratio, and FIFO order/full/empty. It does not yet test the full one-minute LISTEN lifecycle, worker overload/session resets, GATE percentile correctness, or transport discontinuities.

## Ordered implementation queue
1. Resolve GitHub Actions startup failure and obtain an actual runner log; do not alter DSP code to guess at an infrastructure failure.
2. Move GATE LISTEN frame accumulation and percentile statistics to the analysis worker. Use 10 ms RMS frames and the master-specified 10th percentile. Keep the callback bounded and allocation-free.
3. Add deterministic tests for GATE frame boundaries, exact 60-second counts at 44.1/48 kHz, percentile selection, cancellation, overflow, and stale-session rejection.
4. Audit sample-rate changes, stop/start, seek/loop discontinuities, and generation handshakes across MPM, BPM, key, and GATE capture. Reset only with a safe producer/consumer protocol.
5. Verify MPM hop/median behaviour, pitch confidence gating, octave-transition handling, and continuous SPOT operation during LISTEN.
6. Verify SPOT PSOLA latency, formant/transient preservation, stereo coherence, safe fallback, and real host-reported latency with signal tests.
7. Audit all eight existing stages, parameter smoothing, bypass/automation, state/preset round-trips, and actual IN/OUT/GR/learning telemetry against the master reference.
8. Verify the locked GUI against the layout master and check every existing control is functional without changing its design.
9. Run DSP tests, Windows VST3 build, and host-level validation; only then mark release acceptance complete.

## Save discipline
For each implementation task: inspect current `main`, make one bounded change, add/adjust tests, run available checks, commit to `main`, then re-fetch and verify the committed content before proceeding. Never mark a task complete solely because a commit was created.
