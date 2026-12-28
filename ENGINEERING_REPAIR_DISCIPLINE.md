# SPOT PRO DSP Engineering Repair Discipline

This document is the required engineering process for production DSP repairs in AJERRY / SPOT PRO.

## Required sequence

1. **Reproduce** — Run the unchanged failing regression and record the exact input configuration, sample rate, input frequency/fixture, failing sample index, and output frame or frame range. Preserve the original failure evidence.
2. **Trace** — Follow that same signal and time coordinates through the production path: input samples, voicing/epoch detection, accepted source-mark selection and phase, PSOLA grain validation and scheduling, synthesis timing, and overlap-add (OLA) accumulation/output.
3. **Prove the cause** — Use the trace and controlled diagnostics to distinguish detection/epoch errors from source-mark phase errors, scheduler/deadline/order errors, and OLA coverage/window/normalization errors. State the causal mechanism and show evidence connecting it to the reproduced failure. Do not infer a root cause from a symptom or a passing compile.
4. **Repair together** — Make one coherent production correction for the proven cause. Keep diagnostics targeted and remove or appropriately gate temporary instrumentation. Do not add speculative compensating patches.
5. **Verify** — Run the original, unchanged strict DSP tests on both Windows and Linux. Preserve all spectral-improvement, formant, wet-continuity, boundary, and fallback expectations. Do not weaken thresholds, skip cases, mask failures, or accept voiced dry fallbacks as success. Record the exact commit and workflow run results for each platform.
6. **Release** — Build and package deliverables only after the required Windows and Linux checks pass. Report each artifact and platform only when its build/upload is verified. If any required test fails, do not call the repair complete and do not release.

## Project invariants

- Do not modify the locked GUI files PluginEditor.cpp or PluginEditor.h.
- Preserve the eight-tab GUI, dimensions, colors, and knob designs enforced by the locked-GUI workflow.
- Preserve the established DSP stage order and the user's Studio-session priority.
- Do not change the host-reported latency/PDC contract or timing policy without a separately proven and explicitly approved design.
- Preserve the existing strict regression tests and their intent.
- Keep real-time audio-thread constraints: no allocation, blocking, or logging on the audio thread.

## Evidence and reporting

Every repair report must distinguish:
- reproduced failure and exact failing sample/frame;
- proven root cause and production-path evidence;
- files and production behavior changed;
- unchanged tests executed;
- Windows result and Linux result, with workflow/run references;
- packaging result, if and only if release gates passed.

A successful compile is not a successful DSP regression. A diagnostic build is not a repair. A local result is not Windows/Linux CI evidence. Never claim a fix, passing test, or released artifact without the corresponding verified result.
