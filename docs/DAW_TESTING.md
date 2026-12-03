# Testing justEq in a DAW

Run the automated host checks first—they cover format parity, PDC nulls, live Linear Phase edits, session recall, and cross-process spectrum sharing before manual testing.

## Automated host checks

```sh
JUSTEQ_DATA_DIR=/tmp/justeq-test ./build/justeq_host_test_artefacts/Release/justeq_host_test --vst3 build/justEq_artefacts/Release/VST3/justEq.vst3
JUSTEQ_DATA_DIR=/tmp/justeq-test ./build/justeq_daw_test_artefacts/Release/justeq_daw_test --vst3 build/justEq_artefacts/Release/VST3/justEq.vst3
JUSTEQ_DATA_DIR=/tmp/justeq-test python3 tools/waveform_check.py build/justeq_daw_test_artefacts/Release/justeq_daw_test
```

- On macOS, omit `--vst3` to test both installed `justEq.vst3` and `justEq.component` (AU).
- `tools/waveform_check.py` (macOS, requires Tracktion Waveform 14+) renders a multi-track edit with Waveform's headless renderer and checks zero-offset latency alignment (23, 1536, 8704, and 16896 samples at 48 kHz), +6 dB bell state recall at 80 Hz, and flat transparency.

## Manual DAW pass (~10 minutes per host)

Tick a box only when the behavior matches exactly, and record the DAW, version, plug-in format (`VST3` / `AU`), and sample rate.

| Host | Format | What to watch for |
|---|---|---|
| Logic Pro | AU | Dynamic PDC updates and track-name reporting |
| Ableton Live | VST3, AU | Latency compensation on mode changes and cross-format `Mix` visibility |
| REAPER | VST3 | Cross-process `InstanceShare` with "Run as separate process" enabled |
| Bitwig Studio | VST3 | Plug-in sandboxing behavior on `Mix` / **Unmask vs** |
| Cubase / Studio One | VST3 | PDC updates and offline bounce alignment |
| FL Studio (Windows) | VST3 | Variable buffer handling and UI scaling |

### 1. Latency compensation

Insert justEq on a drum track and duplicate the dry track with polarity inverted (or hard-panned L/R) to check the null:

- [ ] **Zero Latency:** tracks null cleanly when all bands are flat.
- [ ] **Natural Phase & Linear Phase:** switching **Phase** while playing re-aligns after the host updates PDC (some DAWs require stop/start); the readout sample count matches the host's delay display.
- [ ] **Spectral & Tame:** enabling **Tame** or switching a band to **Spectral** increases latency by 1536 samples at 48 kHz and stays aligned.
- [ ] **Offline bounce:** exporting with Linear Phase + Tame active lines up with the timeline.

### 2. Linear Phase while playing

- [ ] Drag a band across the spectrum in **Linear Phase** during playback: sound tracks smoothly with no clicks, dropouts, or CPU spikes.
- [ ] Load a factory preset during playback in **Linear Phase**: no audio dropout.

### 3. Cross-track Unmask vs & Mix page

Load justEq on a vocal track and a guitar or pad track, then play both:

- [ ] The **Mix** tab shows the vocal track by its real DAW track name (not a generic ID).
- [ ] Collision strips animate with playback; renaming a track updates its row name.
- [ ] Select the vocal row, press **Learn** on the guitar while both play: the summary reads `Smart Unmask vs <vocal track>` and creates dynamic cuts with Ext SC off.
- [ ] Remove justEq from the vocal track: its row turns grey within ~2 seconds.
- [ ] If testing REAPER separate processes or Bitwig sandboxing, note whether peer tracks appear (if isolated by host sandboxing, record as expected).
- [ ] Mixing VST3 and AU instances in the same project shows both in **Mix** (where the host allows both formats).

### 4. Analyzer & display

- [ ] Pink noise renders smoothly across the 250–350 Hz crossover between the 4096-pt main FFT and 4× decimated bass FFT.
- [ ] A sustained bass note shows a sharp peak at the true fundamental frequency.

### 5. Session recall

- [ ] Save a project with **Linear Phase**, **Character = Warm**, **Tame** on, one **Spectral** band, and an **Unmask vs** target set; close and reopen the project and verify all settings and pre-play reported latency match.

## Reporting

For any failed check, include the DAW name and version, plug-in format, sample rate, buffer size, and a short screen recording if the issue is visual or audible.
