# Developing justEq

## Building

You need CMake ≥ 3.28, Ninja and a C++20 compiler: the Xcode command-line tools on macOS, Visual
Studio 2022 (run from a "Developer" command prompt) on Windows, GCC or Clang on Linux plus JUCE's
packages and libcurl for HTTPS (see `.github/workflows/build.yml`). JUCE 8.0.15 is downloaded by
CMake (pinned version, checked against its SHA-256). The Smart Learn classifier weights, tonal-correction
MLP weights, and empirical 31-band target corridors are compiled into `src/core/ModelWeights.h`,
`src/core/CurveModelWeights.h`, and `src/core/TargetCurves.h`, so no Python setup is needed to build.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The plug-ins are in `build/justEq_artefacts/Release/`, and when `JUSTEQ_INSTALL_PLUGINS=ON` (the
default) are also installed for you (pass `-DJUSTEQ_INSTALL_PLUGINS=OFF` to leave user plug-in
folders untouched):

- **macOS:** VST3 and AU in `~/Library/Audio/Plug-Ins/`. Local builds are ad-hoc signed, so they
  run on the machine that built them.
- **Linux:** VST3 in `~/.vst3/`.
- **Windows:** copy `justEq.vst3` to `C:\Program Files\Common Files\VST3\` (needs admin rights).

Every push is built and tested on macOS, Windows and Linux by GitHub Actions
(`.github/workflows/build.yml`); the built plug-ins can be downloaded from each run.

## Testing

```sh
JUSTEQ_DATA_DIR=/tmp/justeq-test ./build/justeq_selftest
JUSTEQ_DATA_DIR=/tmp/justeq-test ./build/justeq_uitest_artefacts/Release/justeq_uitest docs/screenshots
JUSTEQ_DATA_DIR=/tmp/justeq-test ./build/justeq_host_test_artefacts/Release/justeq_host_test --vst3 build/justEq_artefacts/Release/VST3/justEq.vst3
JUSTEQ_DATA_DIR=/tmp/justeq-test ./build/justeq_daw_test_artefacts/Release/justeq_daw_test --vst3 build/justEq_artefacts/Release/VST3/justEq.vst3
auval -v aufx Je01 Cvtl
pluginval --strictness-level 10 --validate-in-process --validate ~/Library/Audio/Plug-Ins/VST3/justEq.vst3
```

Set `JUSTEQ_DATA_DIR` to an absolute folder during test runs so presets, update-check caches, and
shared spectra do not touch your user folders.

- `justeq_selftest`: deterministic DSP and AI verification (Bell, Low/High Shelf, 6–48 dB/oct
  Butterworth Low/High Cut, Notch, Band Pass, Tilt Shelf and All Pass accuracy against analytical
  response; Natural Phase 2× oversampling 23-sample PDC alignment >120 dB SNR; matched Zero Latency
  vs the analog curves up to Nyquist and its stability under audio-rate modulation; Linear Phase
  latency, impulse symmetry, analog accuracy, M/S matrix, Delta/Bypass alignment, dynamics and
  click-free crossfaded edits; downward, upward and External Sidechain dynamic EQ; 50 Hz dynamic
  distortion (quadrature envelope); Spectral dynamics transparency, resonance selectivity and
  spectral unmasking; Analog Character harmonics; Mid/Side placement; Delta null; unity Bypass;
  NaN/Inf sanitization; BS.1770-4 Auto-Gain; 4096-pt resonance prominence detector; Smart Learn;
  Bark-scale Smart Unmask; Match Reference (incl. recovering a known curve); and CPU benchmarks).
- `justeq_uitest`: runs the real plug-in processor and editor without a DAW, renders Retina PNGs
  (the README screenshots come from it), and verifies window geometry, Natural Phase PDC latency,
  Smart Learn (silence gating, early Finish while paused, 15 s completion, Intensity scaling),
  External Sidechain Smart Unmask, Smart Unmask against another instance through the shared
  spectrum file, Linear Phase and Spectral-band PDC, Analog Character, factory and `.jeqpreset` user
  presets, DAW state save/reload, Undo / Redo, A/B compare, clipping warnings, and version comparison.
- `justeq_learn_eval <musdb18hq_root> [--tune] [--train-curve <out_header>]` (not run in CI, needs the dataset): scores Smart Learn on
  real MUSDB18-HQ stems that were damaged with random, reproducible EQ (how much of the damage it undoes,
  and how much it moves already-clean stems). With `--tune` it searches `LearnTuning` on the train split;
  with `--train-curve` it trains the `CurveModel` MLP (`CurveModelWeights.h`) strictly on the train split
  (85/15 train/val), sweeps `LearnTuning` on val, and reports the held-out test split with the full
  pipeline (rendering + `refineOnAudio`).
- `justeq_host_test [--vst3 <path>]`: the DAW checks shared by every just plug-in (load in each format, same
  parameters, finite output, steady latency, session recall, editor opens; runs in CI on all three OSes).
- `justeq_daw_test [--vst3 <path>]` (macOS, CI too): justEq's own checks; loads `justEq.vst3` (and installed `justEq.component`) through
  JUCE's real VST3 and AU hosting and checks, per format: the latency the host sees in every phase mode /
  resolution / Tame, with a sample-exact PDC null against it; Linear Phase edits while playing (no clicks);
  session recall through the wrapper; the editor; and shared spectra across formats, track names, a second
  host process, and closed instances dropping out.
- `tools/waveform_check.py <justeq_daw_test>` (macOS, needs Tracktion Waveform 14+): renders justEq VST3
  and AU tracks inside a real DAW with Waveform's headless renderer and checks latency compensation,
  state recall and transparency against a dry track.
- `auval` (macOS) and [pluginval](https://github.com/Tracktion/pluginval) (strictness 10, all three
  OSes in CI) validate host integration, parameter thread safety, bus layouts, state restore and GUI
  handling.

## Code layout

```
src/core/      Real-time DSP, FFT analyzer and embedded AI. Plain C++, no JUCE.
  EqEngine.*     12-band 64-bit Cytomic TPT SVF engine, 9 shapes, 6–48 dB/oct Butterworth cuts,
                 per-band Stereo/L/R/M/S placement, downward & upward Dynamic EQ (internal or
                 Ext SC, Auto-Thresh, frequency-adaptive ballistics, quadrature bass envelope),
                 magnitude-matched Zero Latency, Natural Phase 2x OS, Linear Phase, Analog
                 Character, Band Solo audition, closed-loop BS.1770-4 Auto-Gain, Delta & SC listen
  LinearPhase.*  Linear Phase: analog-exact Kaiser FIR, 2x2 L/R/M/S matrix, uniformly partitioned
                 FFT convolution, background redesign with crossfaded swaps
  SpectralDynamics.*  per-band STFT resonance suppression / spectral unmasking
  Fft.h          radix-2 complex FFT with precomputed twiddles
  Oversampler.h  47-tap Kaiser-windowed linear-phase halfband 2x oversampler (23 samples PDC)
  Analyzer.*     26-feature streaming classifier analyzer + pure-C++ 4096-pt radix-2 FFT
                 31-band ISO 1/3-octave profiler & narrowband prominence resonance detector
  AiEngine.*     9-class Smart Learn (CurveModel tonal balancer + dynamic resonance cuts + safe sub HPF),
                 Bark-scale masking Smart Unmask, Match Reference (greedy + Levenberg-Marquardt),
                 refineOnAudio()
  CurveModel.h   Spectral tonal-correction MLP (32 -> 96 SiLU -> 64 SiLU -> 26 zero-mean dB curve)
  CurveModelWeights.h  Compiled CurveModel weights trained on MUSDB18-HQ damaged/clean stem pairs
  ModelWeights.h compiled 9-class source classifier MLP weights (26 -> 64 SiLU -> 9 Softmax)
  TargetCurves.h compiled 9 x 31 empirical P25 / P50 / P75 corridors (safe sub HPF floors & fallback)
src/io/        Network (JUCE).
  UpdateCheck.*  once-a-day GitHub Releases version check (off with JUSTEQ_NO_UPDATE_CHECK or JUSTEQ_DATA_DIR)
  SupportPaths.h where support files go (JUSTEQ_DATA_DIR=<absolute folder> keeps a run's files there)
  InstanceShare.*  memory-mapped live-spectrum slots shared by every justEq instance (Unmask vs)
src/plugin/    The plug-in.
  PluginProcessor.*  171 APVTS parameters (12 bands x 13 + 15 globals), lock-free SPSC audio
                     FIFO (Main + Ext SC) to AI thread, live spectrum ring buffers, warnings,
                     13 factory presets + .jeqpreset user presets, Undo / Redo, A/B compare
  PluginEditor.*     940 × 580 dark-glass window, Band / AI / Output tabs, active band chips
  ui/                Theme (Inter fonts, charcoal glass, Phosphor icons), rebindable Knobs &
                     ChoiceMenus, MixView (cross-track collision list), and EqCanvas
                     (dual-FFT Pre/Post/SC spectra, collision haze,
                     dynamic ribbons, drag/wheel/double-click/right-click node editing)
tools/         Developer tools, not shipped (selftest, uitest, train_targets, learn_eval).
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
| Live spectra shared between instances (`instances.shm`, ~6 KB) | `<support dir>/justEq/` |

`<app data>` is `~/Library` on macOS, `%APPDATA%` on Windows and `~/.config` on Linux; `<support dir>`
is `~/Library/Application Support` on macOS, `%APPDATA%` on Windows and `~/.config` on Linux.
Uninstalling the plug-in does not remove presets or support files (`update-check.json`,
`update-dismissed.txt`, `instances.shm`).
DAW projects store all 171 parameters, the Unmask vs target plus the learned AI bands/summary (not the 15 s audio buffer—press
Learn again to match a reference after reopening a project).

## Under the hood

- **Filter topology:** 12 bands of 64-bit (`double`) Cytomic Trapezoidal-Integrated (TPT / ZDF)
  State Variable Filters with click-free exponential parameter smoothing (`~8 ms`) and audio-rate
  dynamic gain modulation. High/Low Cut slopes (`6, 12, 18, 24, 36, 48 dB/oct`) cascade exact
  ascending-Q Butterworth sections (with a TPT 1st-order pole for 6 and 18 dB/oct).
- **Zero Latency mode:** each section's coefficients are magnitude-matched to the analog prototype
  (Vicanek, "Matched Second Order Digital Filters", 2016: impulse-invariant poles, numerator solved
  to match |H| at DC, the centre frequency and Nyquist) and then mapped back onto the TPT SVF, whose
  three outputs span every 2nd-order numerator. So the curve keeps its analog shape up to Nyquist
  while the modulation-safe SVF structure (rather than a Direct Form biquad) carries dynamic EQ.
  Gain-only moves refresh the matched coefficients every 4th sample. The first-order section of 6 and
  18 dB/oct cuts is matched the same way (Vicanek's matched one-pole: impulse-invariant pole, numerator
  matching the analog magnitude at DC and Nyquist).
- **Dynamic detection:** at a band's centre frequency the SVF's bandpass and lowpass states have equal
  magnitude and are exactly 90° apart, so on bass bands the detector adds the quadrature state's
  power. That cancels the 2f ripple that otherwise distorts fast low-frequency dynamic EQ
  (50 Hz mid-knee 3rd harmonic: −56 dB before, below −160 dB now). The blend fades out above 400 Hz.
- **Linear Phase mode:** the exact analog magnitude of all static bands is sampled on an 8192 / 16384 /
  32768-point grid for Low / Medium / High resolution (doubled at 88.2 / 96 kHz, and again above), turned into a Kaiser-windowed (β = 8) symmetric FIR, and folded
  with Mid/Side bands into a 2×2 L/R matrix, then run by a 512-sample uniformly partitioned FFT
  convolver (latency taps/2 + 512: 4608 / 8704 / 16896 samples at 48 kHz). Changing resolution changes
  the latency, so the output is silent for the moment it takes to design the new filter. Edits are designed on a background
  thread and crossfaded in over 4 blocks. Dynamic bands run as zero-latency SVFs on top of the FIR
  with their sidechain delayed to match; All Pass bands have no effect in this mode.
- **Spectral dynamics:** 1024-sample Hann frames (2048 / 4096 at higher rates), 2× zero padding, 75 %
  overlap, both channels in one complex FFT. Peaks are measured on ~15 ms averaged bin power in the lane
  each band listens to (L/R linked for Stereo bands, or L, R, Mid, Side) against a robust ±1/6-octave log
  envelope, the gain mask is smoothed in time (4 ms / 80 ms) and across bins, and its
  impulse response is windowed to the padding so it never wraps (latency 1.5 frames). Spectral bands
  only cut. Gains are applied per lane: L/R masks first, then Mid/Side masks. The deepest gain per
  frequency is sent to the display, which draws Spectral bands and Tame as their real reduction curve.
- **Tame:** the Spectral stage's 13th slot: the same resonance detector over 60 Hz..16 kHz with no band
  shape, depth set by the Tame knob. Latency is added only while Tame (or any Spectral band) is on.
- **Mix page:** reads every instance's shared spectrum (5×/s) and runs the Smart Unmask masking model in
  both directions per pair.
- **Analog Character:** `tanh` waveshaping of each gain band's difference signal (wet − dry), with
  unity small-signal slope; only the nonlinear residual goes through first-order ADAA, so the EQ
  curve itself is untouched. Warm adds a bias for even harmonics. In Linear Phase it shapes the FIR's
  difference signal.
- **Smart Unmask masking model:** this track's 1/3-octave energies are spread on the Bark scale
  (−25 dB/Bark below a masker, −10 dB/Bark above) into an excitation pattern. Where it comes within
  12 dB of the lead's level in bands that matter to the lead, the score goes to the band of this
  track that causes it (Hafezi & Reiss, JAES 2015: cut the masker).
- **Multi-instance sharing:** each instance publishes ~10×/s from its analysis thread into one slot
  of `instances.shm` (32 slots, per-slot sequence lock, 2 s heartbeat); the audio thread never
  touches it. Works across processes and plug-in formats; hosts that sandbox each plug-in process
  into its own folder will simply show no other instances.
- **Match Reference fitting:** after greedy band placement, a Levenberg-Marquardt pass jointly
  optimises (log f, gain, log Q) of every static band on the log-magnitude error, with targets above
  10 kHz smoothed and down-weighted (as AutoEq does) so bands aren't spent on comb notches.
- **Analyzer:** besides the 4096-point FFT, a 7-tap triangle filter and 4× decimation feed a second
  4096-point FFT, used below 250 Hz (crossfade to 350 Hz) for 2.9 Hz bass bins at 48 kHz. It reads
  tones exactly; broadband noise reads a few dB lower below 250 Hz (narrower bins).
- **Natural Phase mode:** wraps the 12-band engine in a 47-tap Kaiser-windowed linear-phase halfband
  2× oversampler (`β = 10.6`, >108 dB stopband, >120 dB passband SNR, exact 23-sample roundtrip PDC
  latency). Running the SVFs at `2 × Fs` removes bilinear Nyquist cramping up to 20 kHz while
  retaining real-time dynamic modulation and zero pre-ringing on cuts.
- **Smart Learn & spectral CurveModel:** uses the same 26-feature 9-class MLP trained on
  real MUSDB18-HQ + Slakh2100 stems (`88.8%` overall / `92.1%` MUSDB / `96%` real vocals), paired
  with a spectral tonal-correction MLP (`CurveModel.h` / `CurveModelWeights.h`, `32 -> 96 SiLU -> 64 SiLU -> 26`,
  trained with zero-mean spectral loss on MUSDB18-HQ train stems augmented with random EQ via
  `justeq_learn_eval --train-curve`), a narrowband FFT resonance prominence detector (`> 18.5 dB`),
  and per-source safe sub-rumble HPF floors from `TargetCurves.h` (which also serve as the uninitialized
  fallback). Proposed bands are verified on the 15 s captured audio (`AiEngine::refineOnAudio`) so gains
  never overshoot.
- **Regenerating `src/core/TargetCurves.h`:**
  ```sh
  cmake --build build --target justeq_targets
  ./build/justeq_targets <musdb18hq_dir> <slakh_features.csv> src/core/TargetCurves.h
  ```

## Third-party licences

- [JUCE](https://juce.com): AGPL-3.0 / commercial
- [Inter](https://rsms.me/inter/) font (UI typeface, embedded): SIL Open Font License 1.1, see `resources/fonts/OFL-LICENSE.txt`
- [Phosphor Icons](https://phosphoricons.com) (UI icons, path data in `src/plugin/ui/ThemeCore.cpp` and `src/plugin/ui/Theme.cpp`): MIT, see `resources/icons/PHOSPHOR-LICENSE.txt`
- [MUSDB18-HQ](https://zenodo.org/records/3338373) (training data for Smart Learn & target corridors, not bundled): non-commercial use only
- [Slakh2100](https://zenodo.org/records/4599666) (training data for Smart Learn & target corridors, not bundled): CC BY 4.0

## Shared files

Some files are the same in every just plug-in and come from the [justAudio](https://github.com/PLATONG34821/justAudio)
repository's `shared/` folder (each starts with a comment saying so): the update check, `SupportPaths.h`,
`tools/Check.h`, `.editorconfig`, `.clang-format` and the justAudio notify workflow, among others. Change them
there and run `python3 shared/sync.py`, so the plug-ins stay alike. The suite's naming, plug-in codes and
saved-state rules are in justAudio's `CONVENTIONS.md`.
