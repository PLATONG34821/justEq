# Changelog

## Unreleased

### New
- **Linear Phase** mode: no phase shift at all, built from the exact analog curves (no cramping near
  Nyquist). Resolution Low / Medium / High (~96 / ~181 / ~352 ms latency at 44.1 / 48 kHz). Editing while
  it plays crossfades without clicks; Mid/Side bands add no extra latency.
- **Spectral** band mode: pulls down only the narrow peaks inside a band (resonances, whistles, harsh
  harmonics). With Ext SC, ducks only the frequencies where the sidechain plays. Respects Left / Right /
  Mid / Side placement. Adds ~32 ms latency while in use.
- **Tame** (Output tab): Spectral resonance suppression across the whole track, up to 12 dB.
- **Mix** tab: every justEq track on the computer with where it collides with this one; click a track to
  target it with Smart Unmask.
- **Unmask vs** (AI tab): Smart Unmask against another justEq track, with no sidechain routing.
- **Analog Character** (Output tab): Clean, Subtle or Warm saturation of each band's own boost or cut.
- The display shows the real per-frequency reduction of Spectral bands and Tame while they work.

### Improved
- Zero Latency curves (bells, shelves, cuts at every slope) keep their analog shape up to Nyquist, with no
  extra latency or CPU.
- Fast bass dynamic EQ no longer adds distortion (50 Hz, mid-knee: 3rd harmonic from −56 dB to below
  −160 dB).
- Smart Unmask uses a psychoacoustic (Bark-scale) masking model and cuts the frequencies of this track
  that hide the other one.
- Smart Learn's tonal balance comes from a curve model trained on real MUSDB18-HQ stems.
- Match Reference fits bands more tightly (Levenberg-Marquardt refinement).
- The analyzer resolves bass 4× finer below ~300 Hz.

### Fixed
- The plug-in binary exported ~10,000 internal JUCE symbols; it now exports only its entry points. The old
  builds could crash when opening the editor in a JUCE-based host (found by the new host-level test).

### Notes
- DAW sessions from 0.0.1 open unchanged; the new parameters start at their defaults.
- Release builds are Developer ID signed and notarized when the signing secrets are configured in CI.
- See `docs/DAW_TESTING.md` for the checks that need a real DAW.
