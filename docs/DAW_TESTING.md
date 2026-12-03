# Testing justEq in a DAW

Two tools already automate the measurable parts in real hosts:

- `tools/waveform_check.py build/justeq_daw_test_artefacts/Release/justeq_daw_test` renders justEq (VST3 and
  AU, several modes, saved state) inside **Tracktion Waveform** with its headless renderer and checks that
  Waveform compensates justEq's latency exactly, restores its state, and stays transparent when flat.
  Last run (Waveform 14.1.24, 48 kHz): all 7 tracks line up with the dry track at 0 offset for 23, 1536,
  8704 and 16896 samples of latency; saved +6 dB bells measure +5.98 dB in both formats.
- `justeq_host_test` (shared by the just plug-ins) and `justeq_daw_test` cover the rest through real VST3 / AU hosting: reported latency
and sample-exact PDC nulls in every mode, Linear Phase edits while playing, session recall, the editor,
and shared spectra across formats and processes. The checks below cover what still needs a person in a
specific DAW: how each host reacts to latency changes, its sandboxing, its track-name support, and the
look and feel. Each pass takes about 10 minutes per DAW.
Tick a box only when the result is exactly as described, and write down the DAW, its version, the
plug-in format (VST3 / AU) and the sample rate.

Suggested hosts: Logic Pro (AU), Ableton Live (VST3 + AU), REAPER (VST3, run once with
"Run as separate process" on), Bitwig Studio (sandboxed), Cubase or Studio One (VST3), and FL Studio
on Windows.

## 1. Latency compensation

Put justEq on a drum track and a duplicate of that track without justEq. Pan them hard left and right,
or flip the polarity of one and listen for the null.

- [ ] Zero Latency: the two tracks stay in time (the null holds with every band flat).
- [ ] Switch **Phase** to Natural Phase, then Linear Phase, while playing. After the host adjusts
      (some DAWs need you to stop and start playback), the tracks are in time again. The readout's
      sample count matches the host's plug-in delay display.
- [ ] Turn **Tame** up from Off, and switch a band to **Spectral**. Latency rises by 1536 samples at
      48 kHz, and the tracks line up again.
- [ ] Bounce / export with Linear Phase + Tame on: the bounced file lines up with the timeline.

## 2. Linear Phase while playing

- [ ] Drag a band across the spectrum in Linear Phase during playback. The sound follows the drag
      with no clicks, dropouts or CPU spikes (watch the host's CPU meter).
- [ ] Load a factory preset during playback in Linear Phase: no dropout.

## 3. Other justEq tracks (Unmask vs / Mix page)

Put justEq on a vocal and on a guitar or pad track, and play both.

- [ ] The **Mix** tab on the guitar shows the vocal track by its real track name (not "justEq ABCD").
- [ ] Rows show the collision strip moving with the music; rename a track and the name updates.
- [ ] Click the vocal row, press **Learn** on the guitar, and both tracks play: the AI summary says
      "Smart Unmask vs <vocal track>" and the bands are dynamic cuts with Ext SC off.
- [ ] Remove the vocal's justEq: within about 2 seconds the row turns grey ("silent or closed").
- [ ] REAPER with separate plug-in processes, and Bitwig: note whether other tracks appear at all.
      If they don't, that's the host sandbox (a known limitation); just record it.
- [ ] Mix a VST3 and an AU instance in the same project (where the host allows): they see each other.

## 4. Analyzer and display

- [ ] Play pink noise: the spectrum is smooth through 250–350 Hz (where the bass FFT hands over). Note
      how many dB the floor steps down below 250 Hz, if it does.
- [ ] Play a sustained bass note: the low-end peak is sharp and sits at the right frequency.

## 5. Session recall

- [ ] Save the project with Linear Phase, Character = Warm, Tame on, one Spectral band and an Unmask
      target set. Close and reopen: every setting comes back and the latency is reported correctly
      before you press Play.

## Reporting

For each failed box, note the host, the format, the sample rate and the buffer size, and attach a short
screen recording if there's a sound or display problem.
