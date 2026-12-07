# AJERRY CHANNEL STRIP – Compact

Eight-module JUCE plug-in prototype: Gate, SPOT (pitch/key detection and correction), EQ, Compressor, Soften, Doubler, Delay and Reverb.

## Engineering status

This is an active engineering prototype, not a finished commercial release.

- Gate, EQ, compressor, soften, doubler, delay and reverb DSP prototypes are present.
- SPOT now contains a reactive, waveform-validated PSOLA path, MPM pitch analysis, pitch-period checks, fixed-latency dry/wet alignment, and regression coverage for several failure cases.
- The current reactive SPOT scheduler reports approximately 61 ms at 44.1/48 kHz. The 10–15 ms low-latency target is **not achieved**. Predictive PSOLA remains a separate, unfinished engineering task; do not lower the reported latency without a complete causal redesign and passing tests.
- The locked eight-page GUI has live APVTS-attached controls. GATE LISTEN and worker-thread EQ LISTEN are connected; EQ HP/LP suggestions are measured and advisory, and other page LISTEN controls reveal their existing live telemetry. Full host rendering/interaction verification remains outstanding.
- Latest source changes require a successful JUCE build and CTest run before they can be considered verified. A GitHub Actions attempt that fails before a runner starts is not a compile/test result.

## Windows VST3 build

1. Install Visual Studio 2022 with C++ Desktop tools, CMake and Git.
2. Clone this repository.
3. Clone JUCE 8.0.8 into the repository root as `JUCE`.
4. Configure: `cmake -S . -B build -A x64 -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON`.
5. Build tests and run them: `cmake --build build --config Release --target AJERRY_DSP_Tests --parallel` then `ctest --test-dir build -C Release --output-on-failure`.
6. Build the plug-in: `cmake --build build --config Release --target AJERRY_VST3 --parallel`.
7. The VST3 appears under `build/AJERRY_artefacts/Release/VST3`.

GitHub Actions is configured to build Windows VST3 and run Linux DSP/VST3 validation on pushes to `main).

## AAX

AAX requires the Avid AAX SDK and JUCE AAX support. The SDK is not stored in this repository. AAX remains opt-in and is not verified by the ordinary VST3 build.
