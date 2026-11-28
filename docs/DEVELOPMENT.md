# Developing justEq

## Building

You need CMake ≥ 3.28, Ninja and a C++20 compiler: the Xcode command-line tools on macOS, Visual
Studio 2022 (run from a "Developer" command prompt) on Windows, GCC or Clang on Linux plus JUCE's
packages and libcurl for HTTPS (see `.github/workflows/build.yml`). JUCE 8.0.15 is downloaded by
CMake (pinned version, checked against its SHA-256). The Smart Learn classifier weights and
empirical 31-band target corridors are compiled into `src/core/ModelWeights.h` and
`src/core/TargetCurves.h`, so no Python setup is needed to build.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The plug-ins are in `build/justEq_artefacts/Release/`, and are also installed for you:

- **macOS:** VST3 and AU in `~/Library/Audio/Plug-Ins/`. Local builds are ad-hoc signed, so they
  run on the machine that built them.
- **Linux:** VST3 in `~/.vst3/`.
- **Windows:** copy `justEq.vst3` to `C:\Program Files\Common Files\VST3\` (needs admin rights).

Every push is built and tested on macOS, Windows and Linux by GitHub Actions
(`.github/workflows/build.yml`); the built plug-ins can be downloaded from each run.

## Testing

```sh
./build/justeq_selftest
./build/justeq_uitest_artefacts/Release/justeq_uitest docs/screenshots
auval -v aufx Je01 Cvtl
pluginval --strictness-level 10 --validate-in-process --validate ~/Library/Audio/Plug-Ins/VST3/justEq.vst3
```

- `justeq_selftest`: deterministic DSP and AI verification (Bell, Low/High Shelf, 6–48 dB/oct
  Butterworth Low/High Cut, Notch, Band Pass, Tilt Shelf and All Pass accuracy against analytical
  response; Natural Phase 2× oversampling 23-sample PDC alignment >120 dB SNR and anti-cramping;
  downward, upward and External Sidechain dynamic EQ; Mid/Side placement; Delta null; unity Bypass;
  NaN/Inf sanitization; BS.1770-4 Auto-Gain; 4096-pt resonance prominence detector; Smart Learn;
  Smart Unmask; Match Reference parametric fit; and a multi-band CPU benchmark).
- `justeq_uitest`: runs the real plug-in processor and editor without a DAW, renders Retina PNGs
  (the README screenshots come from it), and verifies window geometry, Natural Phase PDC latency,
  Smart Learn (silence gating, early Finish while paused, 15 s completion, Intensity scaling),
  External Sidechain Smart Unmask, factory and `.jeqpreset` user presets, DAW state save/reload,
  Undo / Redo, A/B compare, clipping warnings, and version comparison.
- `auval` (macOS) and [pluginval](https://github.com/Tracktion/pluginval) (strictness 10, all three
  OSes in CI) validate host integration, parameter thread safety, bus layouts, state restore and GUI
  handling.

## Code layout

```
src/core/      Real-time DSP, FFT analyzer and embedded AI. Plain C++, no JUCE.
  EqEngine.*     12-band 64-bit Cytomic TPT SVF engine, 9 shapes, 6–48 dB/oct Butterworth cuts,
                 per-band Stereo/L/R/M/S placement, downward & upward Dynamic EQ (internal or
                 Ext SC, Auto-Thresh, frequency-adaptive ballistics), Natural Phase 2x OS,
                 Band Solo audition, closed-loop BS.1770-4 Auto-Gain, Delta & Sidechain listen
  Oversampler.h  47-tap Kaiser-windowed linear-phase halfband 2x oversampler (23 samples PDC)
  Analyzer.*     26-feature streaming classifier analyzer + pure-C++ 4096-pt radix-2 FFT
                 31-band ISO 1/3-octave profiler & narrowband prominence resonance detector
  AiEngine.*     9-class Smart Learn (empirical P25–P75 corridors + dynamic resonance cuts),
                 External Sidechain Smart Unmask, parametric Match Reference, refineOnAudio()
  ModelWeights.h compiled 9-class source classifier MLP weights (26 -> 64 SiLU -> 9 Softmax)
  TargetCurves.h compiled 9 x 31 empirical P25 / P50 / P75 target corridors (from train_targets)
src/io/        Network (JUCE).
  UpdateCheck.*  once-a-day GitHub Releases version check (disabled via JUSTEQ_NO_UPDATE_CHECK)
src/plugin/    The plug-in.
  PluginProcessor.*  156 APVTS parameters (12 bands x 12 + 12 globals), lock-free SPSC audio
                     FIFO (Main + Ext SC) to AI thread, live spectrum ring buffers, warnings,
                     12 factory presets + .jeqpreset user presets, Undo / Redo, A/B compare
  PluginEditor.*     940 × 580 dark-glass window, Band / AI / Output tabs, active band chips
  ui/                Theme (Inter fonts, charcoal glass, Phosphor icons), rebindable Knobs &
                     ChoiceMenus, and EqCanvas (4096-pt Pre/Post/SC spectra, collision haze,
                     dynamic ribbons, drag/wheel/double-click/right-click node editing)
tools/         Developer tools, not shipped (selftest, uitest, train_targets).
resources/     Embedded Inter fonts, and the font and icon licences.
docs/          This file and the README screenshots.
cmake/         Packaging (macOS ad-hoc signing and local plug-in install).
.github/       CI: build, tests, pluginval, auval, zips, macOS .pkg and draft releases.
```

## Where files go

| What | Where |
|---|---|
| User presets (`.jeqpreset` XML files) | `<app data>/Audio/Presets/justEq/` (on macOS: `~/Library/Audio/Presets/justEq/`) |
| Update-check cache and dismissed version (`update-check.json`, `update-dismissed.txt`) | `<support dir>/justEq/` |

`<app data>` is `~/Library` on macOS, `%APPDATA%` on Windows and `~/.config` on Linux; `<support dir>`
is `~/Library/Application Support` on macOS, `%APPDATA%` on Windows and `~/.config` on Linux.
DAW projects store all 156 parameters plus the learned AI bands/summary (not the 15 s audio buffer—press
Learn again to match a reference after reopening a project).

## Under the hood

- **Filter topology:** 12 bands of 64-bit (`double`) Cytomic Trapezoidal-Integrated (TPT / ZDF)
  State Variable Filters with click-free exponential parameter smoothing (`~8 ms`) and audio-rate
  dynamic gain modulation. High/Low Cut slopes (`6, 12, 18, 24, 36, 48 dB/oct`) cascade exact
  ascending-Q Butterworth sections (with a TPT 1st-order pole for 6 and 18 dB/oct).
- **Natural Phase mode:** wraps the 12-band engine in a 47-tap Kaiser-windowed linear-phase halfband
  2× oversampler (`β = 10.6`, >108 dB stopband, >120 dB passband SNR, exact 23-sample roundtrip PDC
  latency). Running the SVFs at `2 × Fs` removes bilinear Nyquist cramping up to 20 kHz while
  retaining real-time dynamic modulation and zero pre-ringing on cuts.
- **Smart Learn & empirical target corridors:** uses the same 26-feature 9-class MLP trained on
  real MUSDB18-HQ + Slakh2100 stems (`88.8%` overall / `92.1%` MUSDB / `96%` real vocals), paired
  with empirical per-source 31-band `P25 / P50 / P75` corridors generated by `tools/train_targets.cpp`.
  Regions already inside the natural corridor are left untouched; only true outliers and narrowband
  FFT resonance spikes (`> 5.5 dB` local prominence) receive surgical static/dynamic bands, which
  are then verified on the 15 s captured audio (`AiEngine::refineOnAudio`) so gains never overshoot.
- **Regenerating `src/core/TargetCurves.h`:**
  ```sh
  cmake --build build --target justeq_targets
  ./build/justeq_targets <musdb18hq_dir> <slakh_features.csv> src/core/TargetCurves.h
  ```

## Third-party licences

- [JUCE](https://juce.com): AGPL-3.0 / commercial
- [Inter](https://rsms.me/inter/) font (UI typeface, embedded): SIL Open Font License 1.1, see `resources/fonts/OFL-LICENSE.txt`
- [Phosphor Icons](https://phosphoricons.com) (UI icons, path data in `src/plugin/ui/Theme.cpp`): MIT, see `resources/icons/PHOSPHOR-LICENSE.txt`
- [MUSDB18-HQ](https://zenodo.org/records/3338373) (training data for Smart Learn & target corridors, not bundled): non-commercial use only
- [Slakh2100](https://zenodo.org/records/4599666) (training data for Smart Learn & target corridors, not bundled): CC BY 4.0
