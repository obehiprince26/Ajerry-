# AJERRY DSP Control Connection Audit
Branch: ajerry/locked-layout-dsp-upgrade
Audit date: 2026-11-24

## Result
All controls currently exposed as knobs in the locked editor have a matching APVTS parameter and are read by the audio processor. The editor's SliderAttachments bind each visible knob to the parameter ID listed below. The processor reads those same IDs in processBlock and uses them in the corresponding DSP stage.

This is a source-code connection audit, not proof of successful compilation, audible performance, or DAW automation testing.

## Visible knob map (1-8)

| Tab | Visible knob | APVTS ID | DSP action |
|---|---|---|---|
| 1 Gate | Threshold | gate | Converts dB threshold to linear detector threshold; drives gate opening/closing |
| 1 Gate | Range | gateRange | Sets attenuation floor while gate is closed |
| 2 SPOTON | Amount | tune | Scales pitch correction amount |
| 2 SPOTON | Speed | tuneSpeed | Sets pitch-correction smoothing/time response |
| 3 EQ | High-pass | hp | Controls high-pass filter cutoff |
| 3 EQ | Low-pass | lp | Controls low-pass filter cutoff |
| 3 EQ | Low band frequency/gain (graph point) | eqLowFreq / eqLowGain | Controls first parametric peak filter |
| 3 EQ | Low-mid frequency/gain (graph point) | eqLowMidFreq / eqLowMidGain | Controls second parametric peak filter |
| 3 EQ | Mid frequency/gain (graph point) | eqMidFreq / eqMidGain | Controls third parametric peak filter |
| 3 EQ | High frequency/gain (graph point) | eqHighFreq / eqHighGain | Controls fourth parametric peak filter |
| 4 Compressor | Threshold | threshold | Sets compressor threshold |
| 4 Compressor | Ratio | ratio | Sets compression curve and adaptive timing |
| 4 Compressor | Gain | gain | Sets post-compressor output gain |
| 5 Soften | Amount | soften | Sets effect blend amount |
| 6 Doubler | Amount | doubler | Sets delayed voice blend |
| 7 Delay | Time | delayTime | Sets delay-line time in milliseconds |
| 7 Delay | Mix | delayMix | Sets dry/wet balance |
| 8 Reverb | Room size | reverbTime | Maps to reverb room size and damping |
| 8 Reverb | Mix | reverbMix | Sets dry/wet balance |

## Processor controls that exist but are not currently exposed as knobs
- Gate attack/release are automatic/internal parameters.
- SPOTON key and scale are ComboBoxes, not rotary knobs.
- Soften frequency and mix, Doubler width and delay, Delay feedback, and Reverb width are DSP parameters in the processor but are not exposed as visible knobs in the current locked editor.
- EQ four-band controls are exposed as draggable graph points, not rotary knobs.
- Legacy eqGain remains hidden for compatibility; there is no EQ master-gain knob.

## DSP review notes
- Gate: stereo-linked detector for stereo input, hysteresis and 60 ms hold; attack/release shape detector response. Gain transition currently uses a fixed 10 ms smoother. Consider matching gain transition to attack/release after listening tests.
- SPOTON: pitch analysis and correction are present; quality must be tested on real vocal material across keys/ranges.
- EQ: HP/LP plus four smoothed parametric peak filters. Graph curve is a visual approximation of the filter response, not an exact plotted transfer function.
- Compressor: custom stereo-linked RMS detector applies one shared gain to both channels. Gain-reduction meter reports reduction from this main stage before the separate peak catcher. Peak catcher is still serially active after it. Meter is not intended to include peak-catcher reduction.
- Soften: low-pass based high-frequency softening with amount/mix blend; not a dedicated de-esser.
- Doubler: short delayed stereo blend with width control; not pitch-modulated dual-voice doubling.
- Delay: feedback delay line with smoothed time/mix/feedback.
- Reverb: JUCE reverb with smoothed room size, width and wet/dry blend.

## Additional SPOTON requirement and current status (2026-11-24)

- SPOTON YIN pitch analysis continues when Amount is set to 0%; Amount controls correction depth, not whether analysis runs. The latest processor refinement also preserves the last valid detected pitch through short unvoiced gaps at zero Amount.
- SPOTON Key Lock now latches the selected key AND scale together when lock is engaged; pitch-target selection uses that latched pair until unlock. This is implemented in `PluginProcessor.cpp` and is independent of the Amount knob.
- The latch is currently based on the selected key/scale, not an automatic song-key estimate. This is **not yet** beat/BPM detection, vocal-source detection, automatic musical-key/scale detection, confidence telemetry, or a piano display.
- The requested beat detector (BPM/onsets), vocal/voiced-content confidence, automatic key/scale estimate, functional detected-key lock, piano note/target display, and Listen workflow remain unimplemented and unverified.
- Do not describe the existing YIN pitch tracker as vocal isolation. On mixed program material it can track voiced/pitched content but cannot identify or separate a vocal source by itself.

## Remaining layout-spec implementation gaps (all within the locked 1000 x 620 interface)

- Gate: one-minute room-noise Listen, threshold/range suggestions, Apply/accept workflow, live OPEN/CLOSED status.
- SPOTON: beat/BPM and vocal/voiced-content detection, automatic key/scale estimation and confidence, automatic detected-key lock, piano display, and Listen workflow. The manual key+scale lock latch is now implemented; the automatic detector and Listen workflow remain outstanding.
- EQ: one-minute Listen, HP/LP suggestions and Apply, learning meter and exact scale labels.
- Compressor: Listen/suggestions, serial-stage explanation and specified meter presentation.
- Soften: Guitar/Vocals/Mix Bus modes, harshness/ess analysis, Listen and learning meter. Current DSP is high-frequency softening, not a dedicated de-esser.
- Doubler: Verse/Chorus/Rap/Trap/Hook modes, analysis waveform, Listen and learning meter. Current DSP is short-delay stereo widening, not pitch-modulated dual-voice doubling.
- Delay: specified fading echo analysis waveform and exact two-control presentation.
- Reverb: specified decay analysis waveform and exact two-control presentation.
- The approved layout must remain locked; implement these only inside the existing panel geometry and do not resize, reposition, add, or remove visible controls.

## Verification still required
1. Compile the plugin with the repository's JUCE/toolchain and AAX SDK setup.
2. Test host automation and preset save/restore for every exposed control.
3. Audition all eight stages with mono and stereo program material.
4. Confirm compressor meter behavior against gain reduction with peak catcher disabled/enabled.
5. Confirm no audio-thread allocation, clicks, runaway feedback, or channel-layout faults.
6. Do not merge this draft branch until build and DAW tests pass.

## Layout lock
The editor remains 1000 x 620 with the eight existing tabs and existing visible knob count. This audit does not request or authorize layout changes.


## Latest DSP refinement (2026-11-24)

- SPOTON: removed the zero-Amount early-clear path. Pitch analysis can remain informative at Amount 0; the correction output remains zero because the correction state is forced to zero in the sample loop when Amount is 0. This does not add automatic song-key detection or a one-minute Listen control.
- Soften: its low-pass filter now continues processing while bypassed, with the wet blend ramped to zero. This keeps filter state warm and reduces stale-state transients when re-enabled.
- The existing 1000 x 620 editor, eight tabs, knob count, and approved layout specification were not changed by this DSP update.

## Honest completion boundary

This branch has working core DSP for all eight stages and all currently exposed rotary controls are attached to matching APVTS parameters read by their corresponding DSP stages. This is not the same as completion of every item in the visual specification. The LISTEN/suggestion workflows, automatic SPOTON key/scale estimation and BPM detector, dedicated Soften de-esser, pitch-modulated Doubler, and the specified analysis displays remain outstanding. Compilation and Pro Tools/Cubase audition are still required before calling the plugin production-ready.
