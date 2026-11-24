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

## Verification still required
1. Compile the plugin with the repository's JUCE/toolchain and AAX SDK setup.
2. Test host automation and preset save/restore for every exposed control.
3. Audition all eight stages with mono and stereo program material.
4. Confirm compressor meter behavior against gain reduction with peak catcher disabled/enabled.
5. Confirm no audio-thread allocation, clicks, runaway feedback, or channel-layout faults.
6. Do not merge this draft branch until build and DAW tests pass.

## Layout lock
The editor remains 1000 x 620 with the eight existing tabs and existing visible knob count. This audit does not request or authorize layout changes.
