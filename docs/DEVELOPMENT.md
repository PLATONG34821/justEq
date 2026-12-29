# Developing justEq

## Building

Prerequisites:

- **CMake ≥ 3.28** and **Ninja**
- **C++20 compiler:** Xcode Command Line Tools on macOS (Apple Silicon `arm64`), Visual Studio 2022 (run from a Developer Command Prompt) on Windows, or GCC/Clang on Linux plus JUCE's system packages and `libcurl` (see [`.github/workflows/build.yml`](../.github/workflows/build.yml))

CMake automatically fetches and SHA-256-verifies **JUCE 8.0.15** (`cmake/SuiteSetup.cmake`). Smart Learn weights and 31-band target corridors are compiled directly into `src/core/ModelWeights.h`, `src/core/CurveModelWeights.h`, and `src/core/TargetCurves.h`, so no Python environment is required to build.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Pass `-DJUSTEQ_INSTALL_PLUGINS=OFF` to skip copying built plug-ins into your local plug-in folders. With the default `JUSTEQ_INSTALL_PLUGINS=ON`:

- **Build outputs:** `build/justEq_artefacts/Release/VST3/justEq.vst3` and (on macOS) `build/justEq_artefacts/Release/AU/justEq.component`.
- **macOS:** installed to `~/Library/Audio/Plug-Ins/VST3/` and `~/Library/Audio/Plug-Ins/Components/` and ad-hoc signed locally.
- **Linux:** installed to `~/.vst3/`.
- **Windows:** copy `build/justEq_artefacts/Release/VST3/justEq.vst3` to `C:\Program Files\Common Files\VST3\` (requires administrator privileges).

Pull requests and pushes to `main` are built and validated on Linux by [`.github/workflows/build.yml`](../.github/workflows/build.yml); `v*` release tags and manual workflow runs validate all three OSes (macOS, Windows, and Linux).

## Testing

Always set `JUSTEQ_DATA_DIR` to an absolute temporary path during test runs so presets, update-check caches, and shared spectra (`instances.shm`) never touch your user folders (this also disables GitHub update checks):

```sh
JUSTEQ_DATA_DIR=/tmp/justeq-test ./build/justeq_selftest
JUSTEQ_DATA_DIR=/tmp/justeq-test ./build/justeq_uitest_artefacts/Release/justeq_uitest docs/screenshots
JUSTEQ_DATA_DIR=/tmp/justeq-test ./build/justeq_host_test_artefacts/Release/justeq_host_test --vst3 build/justEq_artefacts/Release/VST3/justEq.vst3
JUSTEQ_DATA_DIR=/tmp/justeq-test ./build/justeq_daw_test_artefacts/Release/justeq_daw_test --vst3 build/justEq_artefacts/Release/VST3/justEq.vst3
auval -v aufx Je01 Cvtl
pluginval --strictness-level 10 --validate-in-process --validate build/justEq_artefacts/Release/VST3/justEq.vst3
```

On macOS, omitting `--vst3` lets `justeq_host_test` and `justeq_daw_test` test both the installed VST3 and AU bundles. On Linux, run GUI tools (`justeq_uitest`, `justeq_host_test`, `pluginval`) under `xvfb-run -a`.

| Target | What it checks |
|---|---|
| `justeq_selftest` | Deterministic DSP & AI suite: all 9 filter shapes, 6–48 dB/oct Butterworth cuts, Zero Latency / Natural Phase (23-sample PDC) / Linear Phase (symmetry, M/S, crossfaded swaps), downward/upward/Ext SC Dynamic EQ, 50 Hz quadrature detection, Spectral dynamics, Tame, Analog Character, BS.1770-4 Auto-Gain, NaN/Inf guard, Smart Learn, Smart Unmask, Match Reference, and CPU benchmarks. |
| `justeq_uitest` | Drives the real processor and `940 × 580` editor without a DAW, writes Retina PNGs to the output folder (`docs/screenshots`), and checks PDC, Smart Learn, Ext SC and `InstanceShare` Smart Unmask, `.jeqpreset` and factory presets, DAW state recall, Undo/Redo, A/B compare, and warnings. |
| `justeq_host_test` | Shared **just** suite host test via JUCE VST3/AU hosting: loads formats, verifies all 171 parameters match across formats, tests finite audio & bypass, steady latency, session recall, malformed state resilience, and editor open/close/reopen. |
| `justeq_daw_test` | justEq-specific real VST3/AU host checks: per-mode latency and sample-exact PDC nulls, click-free live Linear Phase edits, pre-play session recall, editor size, and `InstanceShare` across formats and separate host processes. |
| `justeq_learn_eval` | Offline MUSDB18-HQ evaluation (`./build/justeq_learn_eval <musdb18hq_root> [--tune] [--train-curve <out_header>] [--songs N]`). Not run in CI (requires dataset). |
| `justeq_targets` | Built from `tools/train_targets.cpp` (`./build/justeq_targets <musdb18hq_root> <slakh_features.csv> src/core/TargetCurves.h`) to regenerate empirical 31-band target corridors. Not run in CI (requires datasets). |
| `tools/waveform_check.py` | macOS headless DAW render check using Tracktion Waveform 14+ (`uv run tools/waveform_check.py build/justeq_daw_test_artefacts/Release/justeq_daw_test`): checks zero-offset PDC alignment, state recall, and flat transparency. |
| `auval` / `pluginval` | Apple AU validation (`auval -v aufx Je01 Cvtl`, macOS) and Tracktion [pluginval](https://github.com/Tracktion/pluginval) at strictness 10 (all 3 OSes in CI). |

See [DAW_TESTING.md](DAW_TESTING.md) for the manual DAW verification checklist.

## Code layout

| Path | Purpose |
|---|---|
| `src/core/` | Real-time DSP, FFT analyzer, and embedded AI (`EqEngine.*` (12-band 64-bit TPT SVF engine), `EqFilterDesign.cpp` (band and solo filters, analytical response), `LinearPhase.*`, `SpectralDynamics.*`, `Oversampler.h`, `Fft.h`, `Analyzer.*`, `FeatureAnalyzer.*`, `AnalysisMath.h`, `Loudness.h`, `SourceProfile.h`, `DenseLayer.h`, `AiEngine.*`, `CurveModel.h`, `ModelWeights.h`, `CurveModelWeights.h`, `TargetCurves.h`; uses `juce_dsp`, `Signalsmith Linear`, `Eigen`, `Ceres`, and `xsimd`). |
| `src/io/` | Non-audio OS/network integration (JUCE): `UpdateCheck.*` (daily release check), `SupportPaths.h` (`JUSTEQ_DATA_DIR` and support folders), and `InstanceShare.*` (`instances.shm` cross-track spectrum sharing). |
| `src/plugin/` | `PluginProcessor.h` declares the processor. `PluginProcessor.cpp` handles host lifecycle, audio blocks and lock-free FIFOs. Other processor methods live in `ParameterLayout.cpp` (171 APVTS parameters: 12 × 13 + 15 globals), `SmartLearn.cpp` (analyzer worker and host updates), `ReferenceMatch.cpp`, `Telemetry.cpp` (meters and warnings), `ProcessorState.cpp` (serialization, Undo/Redo and A/B), and `Presets.cpp` (13 factory presets and `.jeqpreset`). UI and helpers: `PluginEditor.*` (`940 × 580`), `MessageBridge.h`, `StateParameters.h`, `PresetSelection.h`, and `ui/` (`ThemeCore.*`, `ThemeButtons.*`, `EditorHeader.*`, `EditorLayout.h`, `LearnPanel.*`, `Theme.*`, `ParameterWidgets.*`, `EqCanvas.*`, `MixView.*`, `PresetMenu.h`). |
| `tools/` | Developer tools (not shipped): `selftest.cpp` (runner), `selftest/` (checks grouped by feature and signal helpers), `uitest.cpp`, `host_test.cpp`, `daw_test.cpp`, `learn_eval.cpp`, `train_targets.cpp`, `waveform_check.py`, `WavReader.h`, `Check.h`, `UiTest.h`, `AnalyzerChecks.h`, and `StateChecks.h`. |
| `resources/` | Embedded Inter fonts (`resources/fonts/`) and font/icon licenses (`resources/fonts/OFL-LICENSE.txt`, `resources/icons/PHOSPHOR-LICENSE.txt`). |
| `docs/` | Developer and DAW testing docs (`DEVELOPMENT.md`, `DAW_TESTING.md`) and UI screenshots (`docs/screenshots/`). |
| `cmake/` | Shared toolchain policy, pinned JUCE 8.0.15, `Eigen`/`xsimd`/CLI/solver helpers, font embedding, licenses, and local macOS ad-hoc signing/install (`SuitePlatform.cmake`, `SuiteSetup.cmake`, `SuiteCore.cmake`, `SuiteTargets.cmake`, `SuiteCli.cmake`, `SuitePackaging.cmake`, `ReferenceSolver.cmake`). |
| `.github/` | CI workflows (`build.yml` for multi-OS builds, tests, `pluginval`, `auval`, release zips, macOS `.pkg`, and draft releases; plus `notify-justaudio.yml`). |

## Where files go

| What | macOS | Windows | Linux |
|---|---|---|---|
| User presets (`.jeqpreset` XML) | `~/Library/Audio/Presets/justEq/` | `%APPDATA%\Audio\Presets\justEq\` | `~/.config/Audio/Presets/justEq/` |
| Update cache (`update-check.json`, `update-dismissed.txt`) | `~/Library/Application Support/justEq/` | `%APPDATA%\justEq\` | `~/.config/justEq/` |
| Shared live spectra (`instances.shm`, ~6 KB) | `~/Library/Application Support/justEq/` | `%APPDATA%\justEq\` | `~/.config/justEq/` |

- **`JUSTEQ_DATA_DIR`:** when set to an absolute directory, presets live in `<JUSTEQ_DATA_DIR>/presets` and support files live in `<JUSTEQ_DATA_DIR>/support`.
- **DAW session state:** projects store all 171 parameters, `stateVersion` (`kStateVersion = 1`), the `unmaskPeer` target, and the learned AI bands and summary. The 15-second audio buffer is not saved—re-run **Learn** before using **Match Reference** after reopening a project.
- **Uninstalling:** deleting the `.vst3` / `.component` plug-in bundles leaves user presets and support files intact.

## Under the hood

- **Filter topology & phase modes:** 12 bands of 64-bit (`double`) Cytomic TPT/ZDF State Variable Filters with ~8 ms parameter smoothing and audio-rate dynamic modulation; 6–48 dB/oct cuts cascade ascending-Q Butterworth sections.
  - **Zero Latency (0 samples):** uses Vicanek magnitude-matched digital coefficients mapped onto the TPT SVF so curves keep their analog shape up to Nyquist without sacrificing modulation safety.
  - **Natural Phase (23 samples PDC):** wraps the SVFs in a 47-tap Kaiser-windowed linear-phase halfband 2× oversampler (`β = 10.6`, >108 dB stopband, >120 dB passband SNR).
  - **Linear Phase:** samples all static bands onto a symmetric Kaiser-windowed FIR (`β = 8`: 8192 / 16384 / 32768 taps at 44.1/48 kHz for Low / Medium / High = 4608 / 8704 / 16896 samples latency, doubled at 88.2/96 kHz and again above), folds M/S bands into a 2×2 L/R matrix, and runs a 512-sample uniformly partitioned FFT convolver with background redesign and crossfaded swaps. Dynamic bands run as zero-latency SVFs delayed to match; All Pass (phase-only, so absent from the FIR) runs as a series IIR after the FIR and still shapes phase in this mode.
- **Dynamic EQ, Spectral dynamics & Tame:** bass dynamic bands blend the SVF quadrature bandpass/lowpass states below 400 Hz to cancel 2f envelope ripple. **Spectral** mode and **Tame** (slot 13, 60 Hz–16 kHz) share a 2× zero-padded, 75%-overlapped STFT stage (1024-sample Hann frames at ≤50 kHz = 1536 samples latency; 2048/4096 at higher rates) that attenuates narrow peaks relative to a ±1/6-octave smoothed envelope and windows the gain mask impulse response to prevent wrap-around. Latency is added only while Tame or a Spectral band is active.
- **Analog Character:** `Clean`, `Subtle`, and `Warm` apply first-order ADAA `tanh` waveshaping to each active gain band's wet − dry difference signal (`Warm` adds an even-harmonic bias).
- **Smart Learn & Match Reference:** classifies 9 source profiles using a 26-feature MLP (`ModelWeights.h`: `26 -> 64 SiLU -> 9 Softmax`, trained on MUSDB18-HQ + Slakh2100), predicts tonal corrections with `CurveModel` (`CurveModel.h` / `CurveModelWeights.h`: `38 -> 96 SiLU -> 64 SiLU -> 26`), detects narrowband resonances (`> 18.5 dB` prominence via a 4096-pt FFT; the 4× decimated bass FFT is used by the live spectrum display), applies safe sub-rumble HPF floors (`TargetCurves.h`), and verifies gains on the 15 s buffer (`AiEngine::refineOnAudio()`). **Match Reference** fits up to 7 static bands via greedy placement and Levenberg-Marquardt optimization with Ceres Solver.
- **Smart Unmask & `InstanceShare`:** applies a Bark-scale asymmetric excitation model (−25 dB/Bark below, −10 dB/Bark above) to carve dynamic cuts on the masking track (Hafezi & Reiss, JAES 2015). `InstanceShare` writes 1/3-octave spectra from each instance's analysis thread (~10×/s, 2 s heartbeat) into a 32-slot memory-mapped file (`instances.shm`) with per-slot sequence locks; the audio thread never touches it. Hosts that sandbox plug-in processes into separate data folders simply show no peers.

## Third-party licences

- [JUCE](https://juce.com) — AGPL-3.0 / commercial
- [Signalsmith Linear 0.6.4](https://github.com/Signalsmith-Audio/linear/tree/0.6.4) — MIT (FFT, accelerated by vDSP on macOS; `Signalsmith-Linear-LICENSE.txt` bundled)
- [Eigen 5.0.1](https://gitlab.com/libeigen/eigen/-/releases/5.0.1) — MPL 2.0 (dense neural inference, linear-phase convolution, and solver backend; source link and license notices bundled under `Eigen/`)
- [Ceres Solver 2.2.0](http://ceres-solver.org/) — BSD-3-Clause (Match Reference nonlinear least-squares solver; `Ceres-LICENSE.txt` bundled)
- [xsimd 14.2.0](https://github.com/xtensor-stack/xsimd/tree/14.2.0) — BSD-3-Clause (`xsimd-LICENSE.txt` bundled)
- [Neargye semver 1.0.1](https://github.com/Neargye/semver/tree/v1.0.1) — MIT (`Neargye-semver-LICENSE.txt` bundled)
- [Inter](https://rsms.me/inter/) — SIL Open Font License 1.1 (`resources/fonts/OFL-LICENSE.txt`)
- [Phosphor Icons](https://phosphoricons.com) — MIT (`resources/icons/PHOSPHOR-LICENSE.txt`; path data in `src/plugin/ui/ThemeCore.cpp` and `src/plugin/ui/Theme.cpp`)
- Developer and test tools only (not bundled): [CLI11 2.7.2](https://github.com/CLIUtils/CLI11/tree/v2.7.2) (BSD-3-Clause), [csv-parser 5.6.0](https://github.com/vincentlaucsb/csv-parser/tree/v5.6.0) (MIT), [soundfile](https://python-soundfile.readthedocs.io/) (BSD-3-Clause), and [NumPy](https://numpy.org/) (BSD-3-Clause)
- [MUSDB18-HQ](https://zenodo.org/records/3338373) — Non-commercial use only (training data for Smart Learn & target corridors, not bundled)
- [Slakh2100](https://zenodo.org/records/4599666) — CC BY 4.0 (training data for Smart Learn & target corridors, not bundled)

## Shared files

Common suite files—including `SupportPaths.h`, `UpdateCheck.*`, `MessageBridge.h`, `StateParameters.h`, `PresetSelection.h`, `DenseLayer.h`, `FeatureAnalyzer.*`, `AnalysisMath.h`, `Loudness.h`, `SourceProfile.h`, `ThemeCore.*`, `ThemeButtons.*`, `ParameterWidgets.*`, `PresetMenu.h`, `EditorHeader.*`, `EditorLayout.h`, `LearnPanel.*`, `tools/Check.h`, `tools/UiTest.h`, `tools/EditorChecks.h`, `tools/WavReader.h`, `tools/AnalyzerChecks.h`, `tools/StateChecks.h`, `tools/host_test.cpp`, `cmake/Suite*.cmake`, `.github/workflows/build.yml`, `.editorconfig`, and `.clang-format`—are synced from [`justAudio/shared/`](https://github.com/PLATONG34821/justAudio/tree/main/shared).

Edit those files in `justAudio/shared/`, regenerate copies, and verify sync before committing:

```sh
python3 shared/sync.py
python3 shared/sync.py --check
```

See [justAudio `CONVENTIONS.md`](https://github.com/PLATONG34821/justAudio/blob/main/CONVENTIONS.md) for suite naming, plug-in IDs, code formatting, and release rules.

### Paired EQ training experiment

Build `justeq_learn_eval` and run from the justEq checkout.

```sh
./build/justeq_learn_eval /path/to/eq-pairs --paired --train-curve build/PairedCurveModelWeights.h
```

Use `<split>/<song-id>/<instrument>/<pair-id>/before.wav` and `after.wav`.
The splits are `train`, `validation`, and `test`. Keep every take and mix of the same source song under
the same song ID and in one split. Each split needs audible examples of `vocal`, `drums`, `bass`,
`acoustic-guitar`, and `electric-guitar`. Optional groups include `piano-keys`, `organ`, `saxophone`, and `acoustic-piano`.
Each optional group contributes to training and to scores in the splits where it has audible pairs. Export the same performance with identical alignment,
sample rate, length, and channel layout. Apply only EQ in the after export.
Keep session and mix references with the data for auditioning.

The experiment starts from the shipped curve and samples instruments uniformly, then songs within each instrument.
Validation averages the error across songs within each instrument, then averages the instrument scores.
Use `--adapt-groups-and-output` to fine-tune the instrument flags and output layer while preserving
the learned spectral features. The evaluator reports held-out spectral error by song and instrument
before and after the shipped and candidate curves. Use `--fine-tune-group acoustic-piano` to train and
score only acoustic-piano pairs while adapting that group's input weights. The shared weights and weights for
all other groups are preserved during this experiment. This measures curve accuracy before EQ band fitting.
The candidate header belongs in the build directory. Smart Learn still uses its existing runtime class mapping.
