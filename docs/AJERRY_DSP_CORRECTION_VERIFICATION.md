# AJERRY DSP Correction Verification

## Verification against the current main branch

Reviewed the current `Source/PluginProcessor.cpp` and `Source/PluginEditor.cpp` on 2026-11-24.

### Confirmed in source

1. **Compressor gain-reduction meter:** input energy is measured before `compressor.process(context)`; output energy is measured immediately after the compressor; the meter value is calculated before `peakCatcher.process(context)`. The peak catcher is excluded from compressor GR measurement.
2. **EQ:** high-pass and low-pass filters are processed, and the hidden `eqGain` parameter is applied through `eqGainSmoothed`. The editor exposes only HP and LP controls. No EQ gain knob is to be added; preserve the locked two-knob EQ layout.
3. **SPOTON key and scale:** `tuneKey` and `tuneScale` are read by the pitch-target calculation. Major, Natural Minor, and Chromatic modes are handled in the note-selection logic.
4. **Interface:** preserve the existing eight-layout interface and all current control mappings.

### Save / change record

- Baseline record: `AJERRY_DSP_KNOB_CONNECTION_BASELINE.md`.
- The current main-branch head already contains the compressor meter fix in commit `f3e1a94885230a5eebd5afdd911c8175a3ada528` ("Fix compressor gain reduction meter to exclude peak catcher").
- This verification record documents the source state; it does not make unnecessary duplicate DSP edits.

### Not yet verified

A successful VST3/AAX build and runtime listening/test pass are still required. Source inspection alone does not prove audible behavior in a DAW.
