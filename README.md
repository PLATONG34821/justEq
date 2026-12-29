# justEq

justEq is an open-source VST3 and AU parametric and dynamic EQ plug-in with built-in offline AI. Play 15 seconds of audio and press **Learn** to identify the instrument, tame resonances, and balance your tone automatically, or target a sidechain or another justEq track to carve masking frequencies. All audio processing and AI run locally on your computer—nothing is uploaded.

<p align="center"><img src="docs/screenshots/3-learned-eq.png" width="600" alt="justEq after Smart Learn with dynamic resonance cut and live spectrum"></p>

Part of the **just** family alongside [justComp](https://github.com/PLATONG34821/justComp), [justStem](https://github.com/PLATONG34821/justStem), and [justAudio](https://github.com/PLATONG34821/justAudio)—listed under **just** in your DAW.

## Features

- **Smart Learn:** listens to 15 seconds of audio (pauses ignored; **Finish** early after 3 seconds), classifies 9 source profiles (**Vocals, Drums, Bass, Full Mix, Guitar, Keys, Synth, Strings, Horns**), cuts narrow resonances, shapes tonal balance with a trained curve model, verifies on your audio, and explains its choices in one sentence.
- **Smart Unmask:** route a competing track to the sidechain or select another justEq track under **Unmask vs** (no bus routing needed—instances share live spectra via `InstanceShare`), then press **Learn** to carve colliding frequencies dynamically.
- **Match Reference:** load a reference file (`WAV`, `AIFF`, `FLAC`, `MP3`, or `Ogg`) after **Learn** to fit up to 7 editable zero-latency parametric bands toward its tonal curve.
- **12-band 64-bit TPT SVF engine:** Bell, Low/High Shelf, Low/High Cut (6–48 dB/oct Butterworth), Notch, Band Pass, Tilt Shelf, and All Pass shapes with per-band Stereo, Left, Right, Mid, or Side placement and upward/downward Dynamic EQ.
- **Three phase modes:** **Zero Latency** (0 samples, magnitude-matched to Nyquist), **Natural Phase** (2× linear-phase oversampling, 23 samples), and **Linear Phase** (Low / Medium / High resolution, ~96 to ~352 ms at 48 kHz).
- **Spectral dynamics & Tame:** switch any band to **Spectral** to duck only narrow peaks (or sidechain clashes), or turn up **Tame** (up to 12 dB) for automatic whole-track resonance control.
- **Analog Character & Mix view:** add **Clean**, **Subtle**, or **Warm** saturation per active gain band, and inspect cross-track frequency collisions across every open justEq instance in the **Mix** tab.
- **Live spectrum & workflow:** dual-FFT Pre/Post/Sidechain analyzer (4× finer bass resolution below 300 Hz), selectable tilt (`0 / 3 / 4.5 dB/oct`) and scale (`±6 / ±12 / ±18 / ±30 dB`), BS.1770-4 **Auto-Gain**, Output / Delta / Sidechain listen, Undo / Redo, A/B compare, and 13 factory presets plus `.jeqpreset` user presets.

| Learning | Dynamic EQ | Smart Unmask (Ext SC) |
|:---:|:---:|:---:|
| <img src="docs/screenshots/2-learning.png" width="260" alt="Smart Learn listening to 15 seconds of audio"> | <img src="docs/screenshots/4-dynamic-eq.png" width="260" alt="Dynamic EQ sculpting with live moving gain curves"> | <img src="docs/screenshots/5-unmask-sc.png" width="260" alt="External Sidechain collision radar and Smart Unmask"> |
| **AI** | **Output** | **Quick add** |
| <img src="docs/screenshots/6-ai-page.png" width="260" alt="AI page showing source, intensity, explanation and Match Reference"> | <img src="docs/screenshots/7-output-page.png" width="260" alt="Output page with Linear Phase, Listen, Tilt, Scale, Character and Gain Scale"> | <img src="docs/screenshots/1-idle.png" width="260" alt="Quick add starting curves for rumble, warmth, mud, presence and air"> |
| **Unmask vs another track** | **Spectral band** | **Mix** |
| <img src="docs/screenshots/8-unmask-instance.png" width="260" alt="Smart Unmask against another justEq instance, its spectrum dashed"> | <img src="docs/screenshots/9-spectral-band.png" width="260" alt="A Spectral band pulling down a resonance"> | <img src="docs/screenshots/10-mix-page.png" width="260" alt="Mix page listing other justEq tracks and where they collide"> |

## Install

Download the latest release from [GitHub Releases](https://github.com/PLATONG34821/justEq/releases), install the **VST3** (all platforms) or **AU** (macOS) plug-in, and rescan plug-ins in your DAW. All Smart Learn weights (`ModelWeights.h`, `CurveModelWeights.h`, `TargetCurves.h`) are compiled into the binary, so everything works offline immediately.

| OS | Format / File | Install path |
|---|---|---|
| **macOS** | `justEq.vst3`, `justEq.component` (AU) | Run `justEq-<version>-macOS.pkg` (recommended), or copy to `~/Library/Audio/Plug-Ins/VST3/` and `~/Library/Audio/Plug-Ins/Components/` |
| **Windows** | `justEq.vst3` | `C:\Program Files\Common Files\VST3\` |
| **Linux** | `justEq.vst3` | `~/.vst3/` |

- **macOS Gatekeeper (unnotarized builds):** if macOS blocks the `.pkg` installer, open **System Settings → Privacy & Security** and click **Open Anyway**. If you installed manually from a `.zip`, run:
  ```sh
  xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/justEq.vst3 ~/Library/Audio/Plug-Ins/Components/justEq.component
  ```
- **Verify downloads (`SHA256SUMS`):** download `SHA256SUMS` beside your installer or zip, then run `shasum -a 256 -c --ignore-missing SHA256SUMS` (macOS), `sha256sum -c --ignore-missing SHA256SUMS` (Linux), or compare `(Get-FileHash <zip>).Hash` in PowerShell (Windows).
- **Update checks:** justEq checks GitHub at most once a day for a newer release version (no user or audio data is sent). Set `JUSTEQ_NO_UPDATE_CHECK=1` to disable it.

## Supported and tested

| Platform | Formats | Tested / CI |
|---|---|---|
| **macOS 12+** (Apple Silicon) | VST3, AU | Built, unit/UI/host-tested, `pluginval`, and `auval` on macOS 15 (CI) and locally |
| **Windows 10+** (x64) | VST3 | Built, unit/UI/host-tested, and `pluginval` on Windows Server 2022 (CI) |
| **Linux** (x64, glibc) | VST3 | Built, unit/UI/host-tested, and `pluginval` on Ubuntu 24.04 (CI) |

Intel Macs are not supported. Tested justEq in another DAW or setup? Share your results in [Issues](https://github.com/PLATONG34821/justEq/issues).

## How to use

1. **Insert justEq on a track** and start playback. For manual adjustments, choose a [Quick add](docs/screenshots/1-idle.png) curve such as [Cut rumble](docs/screenshots/1b-low-cut.png) or **Reduce mud**. Each click adds one editable band, leaving your other bands intact. Use **Undo** to remove just that change.
2. **For an automatic starting point, click Learn** in the top bar. After 15 seconds of audio (or click **Finish** after 3 seconds), open the **AI** tab to inspect what it heard, scale the result with **Intensity**, or pick a **Source** manually and re-learn.
3. **Smart Unmask:** route a competing track (such as lead vocal or kick) into the sidechain, or choose another justEq instance under **Unmask vs** on the **AI** tab. Collisions glow warm amber on the spectrum; click **Learn** while both tracks play to carve dynamic cuts.
4. **Match Reference:** on the **AI** tab after **Learn**, click **Match Reference** and pick a reference audio file to match its overall spectral balance.
5. **Edit bands on the spectrum:** double-click anywhere on the spectrum to create a band (auto-selects Low/High Cut, Shelf, or Bell by position), and polish the sound by enabling **Auto-Gain** in the top bar for loudness-matched A/B checks, switching to **Natural Phase** or **Linear Phase** and **Character** on the **Output** tab, using **Spectral** or **Tame** for moving resonances, or checking cross-track clashes on the **Mix** tab.

**Quick tips:**
- Click a point on the graph to open its Band controls. Click a knob value once to type (`Enter` to apply, `Esc` to cancel), or double-click the knob itself to reset it.
- Drag nodes for Freq/Gain (**Shift** + drag for fine control) or **Alt+drag** to adjust **Dyn Range**.
- Scroll over a node to adjust **Q** or **Slope**, double-click a node to toggle bypass, or right-click for **Shape**, **Stereo** placement, **Band Solo**, and **Delete**.

## Contributing

Bug reports, ideas, and pull requests are welcome:

- **Issues:** [GitHub Issues](https://github.com/PLATONG34821/justEq/issues)
- **Developer guide:** [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) (building, testing, code layout, and DSP/AI architecture)
- **DAW test checklist:** [docs/DAW_TESTING.md](docs/DAW_TESTING.md)
- **Suite guidelines:** [justAudio CONTRIBUTING.md](https://github.com/PLATONG34821/justAudio/blob/main/CONTRIBUTING.md) and [SECURITY.md](https://github.com/PLATONG34821/justAudio/blob/main/SECURITY.md)

## License

justEq is licensed under the GNU AGPL-3.0—see [LICENSE](LICENSE). Third-party licences and dataset notices are listed in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#third-party-licences).

The audio shown in the screenshots is a synthetic demo.
