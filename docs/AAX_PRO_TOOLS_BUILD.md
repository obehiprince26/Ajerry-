# AJERRY AAX (Pro Tools) Build

The main CMake project already declares `FORMATS VST3 AAX Standalone`. The existing hosted build workflow builds VST3 only. This AAX workflow is separate and does not modify the plugin GUI, DSP, or VST3 workflow.

## Prerequisite

Avid's AAX SDK is licensed and must be obtained and installed separately. Do not commit the SDK to this repository.

For the GitHub Actions AAX workflow, configure a **self-hosted Windows x64 runner** with the AAX SDK installed and set the runner environment variable:

- `JUCE_AAX_SDK_PATH`: full path to the AAX SDK directory on that runner.

Then run **Actions → Build AJERRY AAX for Pro Tools → Run workflow**. The artifact, if the build succeeds, is named `AJERRY-AAX`.

## Local Windows build

From the repository root, after installing the AAX SDK and cloning JUCE 8.0.8 into `JUCE/`:

```powershell
cmake -B build -DCMAKE_BUILD_TYPE=Release -DJUCE_AAX_SDK_PATH="C:\path\to\AAX_SDK"
cmake --build build --config Release --target AJERRY_AAX --parallel
```

Expected artifact directory (if successful):

```
build/AJERRY_artefacts/Release/AAX/
```

Build success only confirms compilation/packaging. Pro Tools loading, scanning, and audio operation must still be tested in the installed Pro Tools version.
