#pragma once

#include "Fft.h"

#include <array>
#include <complex>
#include <vector>

namespace justeq
{
struct EqParams;

/** Per-band Spectral dynamics: inside a band's region, every narrow peak that pokes out of the local spectral
    envelope is pulled back on its own (resonances, harsh harmonics, whistles) while the rest of the band is
    left alone. It follows the four rules that keep STFT gain masks from sounding watery:
      1. Peaks are measured against a robust smoothed log-spectral envelope (+/- 1/6 octave, peaks clipped
         out of it), not absolute level,
         on per-bin power averaged over ~15 ms so random noise peaks are not mistaken for resonances.
      2. Gains are smoothed in time (fast attack, slower release per bin) and across frequency.
      3. Frames are zero-padded 2x with 75 % overlap, so the mask's impulse response has room to decay.
      4. The gain mask's own impulse response is windowed to the zero-padding, so it can never wrap around.
    With no reduction the stage is exactly transparent (Hann at 75 % overlap adds to a constant). */
class SpectralDynamics
{
public:
    static constexpr int kTameBand = 12; // band slot used by the whole-track Tame control
    static int frameFor (double sampleRate)
    {
        return sampleRate <= 50000.0 ? 1024 : (sampleRate <= 100000.0 ? 2048 : 4096);
    }
    static int latencyFor (double sampleRate) { return frameFor (sampleRate) * 3 / 2; }
    /** True when any active band uses Spectral mode (the stage, and its latency, are then in the signal path). */
    static bool isUsed (const EqParams& p);

    void prepare (double sampleRate);
    void reset();
    int latency() const { return frame + frame / 2; }

    /** Audio thread: pick up band settings (re-derives a band's region only when it moved). */
    void setParams (const EqParams& p);

    void process (double& l, double& r, double scL, double scR, bool hasExtSc) noexcept;

    /** Live reduction for display: kDisplayPoints log-spaced frequencies 20 Hz .. 20 kHz, the deepest gain (dB,
        <= 0) on any channel since the last call. */
    static constexpr int kDisplayPoints = 64;
    void takeDisplay (std::array<float, kDisplayPoints>& out) noexcept;

    /** Deepest reduction (dB, <= 0) applied by `band` (kTameBand = whole-track Tame) since the last call. */
    float takePeakReductionDb (int band) noexcept;

private:
    static constexpr int kBands = 13; // 12 EQ bands + the whole-track Tame band
    struct Band
    {
        bool on = false, extSc = false, autoThresh = true;
        int detLane = 0;   // what it listens to: 0 = L/R linked (louder of the two), 1 = L, 2 = R, 3 = Mid, 4 = Side
        int gainLane = -1; // what it turns down: -1 = L and R, 0 = L, 1 = R, 2 = Mid, 3 = Side
        float depthDb = 0.0f, threshDb = -30.0f;
        float freq = -1.0f, q = -1.0f;
        int shape = -1;
        std::vector<float> weight; // 0..1 per bin: where in the spectrum this band acts
        float peakReduction = 0.0f;
    };

    void processFrame() noexcept;
    void envelopeDb (const double* magDb, double* env) noexcept;
    static constexpr int kDetLanes = 5, kGainLanes = 4;

    double sr = 48000.0;
    int frame = 0, fftSize = 0, hop = 0, half = 0, bins = 0, ringSize = 0, ringMask = 0;
    Fft fft;
    std::vector<double> window;
    std::vector<double> inL, inR, inScL, inScR; // input rings (ringSize)
    std::vector<double> outL, outR;             // overlap-add accumulators (ringSize)
    std::vector<std::complex<double>> specL, specR, specSc, mask;
    std::vector<double> magDb, scMagDb, env, scEnv, gainDb, targetDb, prefix, power, scratchDb;
    std::vector<int> envLo, envHi;
    std::array<Band, kBands> bands{};
    bool anyExtSc = false;
    bool lastHasExtSc = false;
    std::array<bool, kDetLanes> detUsed{};
    std::array<float, kDisplayPoints> display{};
    std::array<int, kDisplayPoints> displayBin{};
    long long n = 0;
    int sinceHop = 0;
    double attack = 0.0, release = 0.0, powerSmooth = 0.0, magNorm = 1.0;
};
} // namespace justeq
