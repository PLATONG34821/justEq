# justEq

justEq is an open-source VST3 / AU parametric and dynamic EQ plug-in with a small AI built in. Play
your track and press **Learn**: it listens to 15 seconds of audio, identifies what it's hearing
(**vocals, drums, bass, full mix, guitar, keys, synth, strings or horns**), finds narrowband
resonances and tonal imbalances with a trained curve model, sets up editable static and dynamic EQ
bands, verifies them on your audio, and tells you in one sentence what it chose and why. Route
another track into the sidechain input and press **Learn** to **Smart Unmask** colliding frequencies
automatically. Everything runs on your computer, and nothing is uploaded.

<p align="center"><img src="docs/screenshots/3-learned-eq.png" width="600" alt="justEq after Smart Learn with dynamic resonance cut and live spectrum"></p>

justEq is part of the **just** family alongside [justStem](https://github.com/PLATONG34821/justStem)
and [justComp](https://github.com/PLATONG34821/justComp). In your DAW all three are listed under
**just**.

## Features

- **Smart Learn:** listens to 15 seconds of audio (pauses don't count; **Finish** early after 3 seconds), identifies the source across 9 profiles, detects narrowband harshness/mud resonances, shapes overall tonal balance with a spectral curve model trained on real MUSDB18-HQ stems (plus safe sub-rumble cleanup), tests the result on your audio, and explains its choices
- **Smart Unmask:** route a vocal, kick, or lead into the DAW sidechain bus, or simply pick another justEq track under **Unmask vs** (no routing: every justEq on your computer shares its live spectrum), and press **Learn**. A Bark-scale psychoacoustic masking model finds where this track hides the other one and carves dynamic cuts on the masking frequencies, with a live collision glow on the spectrum
- **Match Reference:** pick an audio file (WAV, AIFF, FLAC, MP3 or Ogg) and fit 6–8 editable, zero-latency parametric bands to match its tonal curve on your learned track (greedy placement, then a Levenberg-Marquardt polish of every band's frequency, gain and Q)
- **12-band 64-bit TPT SVF engine:** Bell, Low Shelf, High Shelf, Low Cut, High Cut (6–48 dB/oct Butterworth), Notch, Band Pass, Tilt Shelf and All Pass shapes, with per-band Stereo / Left / Right / Mid / Side placement and downward or upward Dynamic EQ (auto or manual threshold, internal or external sidechain, ripple-free quadrature detection on bass bands)
- **Mix page:** every justEq track on your computer in one list, each with a strip showing where this track hides it and where it hides this one; click one to target it with Smart Unmask
- **Tame:** one knob that pulls resonances and harsh peaks down across the whole track (up to 12 dB) and leaves everything else alone
- **Spectral dynamics:** switch a band to **Spectral** and it pulls down only the narrow peaks inside it (resonances, whistles, harsh harmonics) instead of the whole band; with Ext SC it ducks only the frequencies where the sidechain plays
- **Three phase modes:** Zero Latency (0 samples, curves matched to the analog shape all the way to Nyquist), Natural Phase (2× linear-phase oversampling, 23 samples) and Linear Phase (no phase shift at all; Low / Medium / High resolution, ~96 to ~352 ms, for mastering and multi-mic sources)
- **Analog Character:** Clean, Subtle or Warm saturation on each band's own boost or cut (0 dB bands stay clean)
- **Live spectrum & direct editing:** dual-FFT Pre-EQ, Post-EQ and External Sidechain spectra (4× finer bass resolution below 300 Hz) with selectable tilt (`0 / 3 / 4.5 dB/oct`) and dB scale (`±6 / ±12 / ±18 / ±30 dB`); double-click to add smart-shaped bands, drag Freq/Gain (Shift for fine), Alt+drag Dynamic Range, scroll Q or Slope, double-click a node to bypass, right-click for menu, and headphone Band Solo audition
- **Output & workflow:** ±24 dB Input and Output trims, 0–200% Gain Scale, Invert polarity, closed-loop BS.1770-4 Auto-Gain, Output / Delta / Sidechain listen, actionable one-click Warnings, Undo / Redo, A/B compare, and 13 factory presets plus your own

| Learning | Dynamic EQ | Smart Unmask (Ext SC) |
|:---:|:---:|:---:|
| <img src="docs/screenshots/2-learning.png" width="260" alt="Smart Learn listening to 15 seconds of audio"> | <img src="docs/screenshots/4-dynamic-eq.png" width="260" alt="Dynamic EQ sculpting with live moving gain curves"> | <img src="docs/screenshots/5-unmask-sc.png" width="260" alt="External Sidechain collision radar and Smart Unmask"> |
| **AI** | **Output** | **Init** |
| <img src="docs/screenshots/6-ai-page.png" width="260" alt="AI page showing source, intensity, explanation and Match Reference"> | <img src="docs/screenshots/7-output-page.png" width="260" alt="Output page with Linear Phase, Listen, Tilt, Scale, Character and Gain Scale"> | <img src="docs/screenshots/1-idle.png" width="260" alt="Clean idle spectrum ready for editing or Smart Learn"> |
| **Unmask vs another track** | **Spectral band** | **Mix** |
| <img src="docs/screenshots/8-unmask-instance.png" width="260" alt="Smart Unmask against another justEq instance, its spectrum dashed"> | <img src="docs/screenshots/9-spectral-band.png" width="260" alt="A Spectral band pulling down a resonance"> | <img src="docs/screenshots/10-mix-page.png" width="260" alt="Mix page listing other justEq tracks and where they collide"> |

## Install

Download from [Releases](https://github.com/PLATONG34821/justEq/releases), then rescan plug-ins in your DAW:

- **macOS (installer, recommended):** open `justEq-<version>-macOS.pkg` to install the VST3 and AU plug-ins, either for all users or for your account only. Because the installer isn't notarized yet, macOS will block it on first open—go to **System Settings → Privacy & Security** and click **Open Anyway**.
- **Manual install (zips):** unzip and copy the plug-in from the zip:

| | File | Copy to |
|---|---|---|
| **macOS** | `justEq.vst3` | `~/Library/Audio/Plug-Ins/VST3/` |
| | `justEq.component` (AU: Logic, GarageBand) | `~/Library/Audio/Plug-Ins/Components/` |
| **Windows** | `justEq.vst3` | `C:\Program Files\Common Files\VST3\` |
| **Linux** | `justEq.vst3` | `~/.vst3/` |

The Smart Learn weights and target corridors are built in, so everything works offline right away
with no separate model download.

**Checking a download:** each release has a `SHA256SUMS` file. Download it next to the installer or
zip, then run `shasum -a 256 -c --ignore-missing SHA256SUMS` (macOS) or
`sha256sum -c --ignore-missing SHA256SUMS` (Linux); it should say `OK`. On Windows, compare
`(Get-FileHash <zip>).Hash` in PowerShell with the zip's line in the file.

**macOS (manual zip install only):** the builds aren't notarized yet, so run this once after copying:

```sh
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/justEq.vst3 ~/Library/Audio/Plug-Ins/Components/justEq.component
```

**Updates:** justEq checks GitHub once a day for a newer release and tells you when one is out. Only
the latest version number is downloaded; nothing about you or your music is sent. To turn it off,
set the environment variable `JUSTEQ_NO_UPDATE_CHECK=1`.

## Supported and tested

| OS | Requirements | Tested |
|---|---|---|
| **macOS** | macOS 12+, Apple Silicon | Builds, automated tests, pluginval and auval on macOS 15 (CI) and locally |
| **Windows** | Windows 10+, x64 | Builds, automated tests and pluginval on Windows Server 2022 (CI) |
| **Linux** | x64, glibc | Builds, automated tests and pluginval on Ubuntu 24.04 (CI) |

Intel Macs aren't supported. Tried justEq in another DAW or OS? Please share how it went in
[Issues](https://github.com/PLATONG34821/justEq/issues).

## How to use

1. **Put justEq on a track** and play it.
2. **Press Learn.** It listens to 15 seconds of playing audio (pauses don't count), or press
   **Finish** after 3 seconds. Open the **AI** tab to see what it heard and why it placed each band;
   turn **Intensity** up or down to scale the whole curve, or pick a **Source** manually and press
   Learn again.
3. **Smart Unmask:** route a competing track (e.g., lead vocal onto a guitar bus, or kick onto bass)
   into justEq's sidechain input, or put justEq on that track too and choose it under **Unmask vs**
   on the **AI** tab. Overlapping frequencies glow warm amber on the spectrum; press **Learn** while
   both play to carve dynamic cuts automatically.
4. **Match Reference** (AI tab, after Learn): choose a reference audio file and justEq fits editable
   parametric bands to bring your track toward its spectral balance.
5. **Sculpt directly on the spectrum:** double-click anywhere to add a band (auto-picks Low/High
   Cut, Shelf, or Bell by position), drag Freq/Gain (**Shift** for fine), **Alt+drag** to set
   Dynamic Range, scroll for Q or Cut Slope, double-click a node to bypass, or right-click for Shape,
   Stereo placement, Solo, and Delete.
6. Toggle **Auto-Gain** in the top bar for loudness-matched A/B decisions. On the **Output** tab, pick
   **Linear Phase** for mastering or phase-coherent multi-mic sources, and **Character** for analog colour.
7. For a ringing resonance that moves around, turn a band's **Dyn Range** down and switch it to
   **Spectral**, or turn up **Tame** on the **Output** tab to do it across the whole track.
8. Open the **Mix** tab to see which of your other justEq tracks this one collides with, and where.

## Contributing

Bug reports, ideas and pull requests are welcome.

- **Report a bug:** open an [issue](https://github.com/PLATONG34821/justEq/issues) with your OS,
  DAW and justEq version, what you did, and what happened.
- **Change the code:** fork, make a branch, and open a pull request. Build and test it first: see
  [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) for building, tests, target-corridor generation and how
  the code is laid out. CI builds and tests every pull request on macOS, Windows and Linux.
- Keep pull requests focused on one change, and follow the style of the code around it.

## License

justEq is licensed under the GNU AGPL-3.0 (see `LICENSE`), like its sibling projects
[justStem](https://github.com/PLATONG34821/justStem) and
[justComp](https://github.com/PLATONG34821/justComp). Third-party licences are listed in
[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#third-party-licences). The built-in Smart Learn weights
and empirical spectral corridors were trained on MUSDB18-HQ (non-commercial use only) and Slakh2100
(CC BY 4.0); if you redistribute justEq commercially, retrain on data whose licence allows it.

The audio in the screenshots is a synthetic demo.
