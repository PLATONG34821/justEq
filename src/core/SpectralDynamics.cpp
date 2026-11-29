#include "SpectralDynamics.h"
#include "EqEngine.h"

#include <algorithm>
#include <cmath>

namespace justeq
{
bool SpectralDynamics::isUsed (const EqParams& p)
{
    if (p.tameDb > 0.05f)
        return true;
    for (const auto& b : p.bands)
        if (b.active && b.dynSpectral && shapeUsesGain (b.shape))
            return true;
    return false;
}

void SpectralDynamics::prepare (double sampleRate)
{
    sr = std::max (8000.0, sampleRate);
    frame = frameFor (sr);
    fftSize = 2 * frame;
    hop = frame / 4;
    half = frame / 2;
    bins = fftSize / 2 + 1;
    ringSize = 4 * fftSize;
    ringMask = ringSize - 1;
    int order = 0;
    while ((1 << order) < fftSize) ++order;
    fft.init (order);

    window.resize ((std::size_t) frame);
    for (int i = 0; i < frame; ++i)
        window[(std::size_t) i] = 0.5 - 0.5 * std::cos (2.0 * std::numbers::pi * (double) i / (double) frame);
    magNorm = 4.0 / (double) frame; // full-scale sine -> 0 dB

    for (auto* v : { &inL, &inR, &inScL, &inScR, &outL, &outR })
        v->assign ((std::size_t) ringSize, 0.0);
    for (auto* v : { &specL, &specSc, &mask })
        v->assign ((std::size_t) fftSize, {});
    specR.assign ((std::size_t) fftSize, {});
    for (auto* v : { &magDb, &scMagDb, &env, &scEnv })
        v->assign ((std::size_t) bins, -120.0);
    gainDb.assign ((std::size_t) bins * 2, 0.0); // smoothed per-bin gain, L then R
    power.assign ((std::size_t) bins, 0.0);
    targetDb.assign ((std::size_t) bins * 2, 0.0);
    prefix.assign ((std::size_t) bins + 1, 0.0);
    scratchDb.assign ((std::size_t) bins, 0.0);

    // Envelope window: +/- 1/6 octave around each bin (at least +/- 2 bins)
    envLo.resize ((std::size_t) bins);
    envHi.resize ((std::size_t) bins);
    const double binHz = sr / (double) fftSize;
    for (int k = 0; k < bins; ++k)
    {
        const double f = std::max (binHz, (double) k * binHz);
        // at least +/- 12 bins: the 2x zero-padded Hann main lobe of a tone is ~8 bins wide and must not lift its own baseline
        const int w = std::max (12, (int) std::round ((f * (std::pow (2.0, 1.0 / 6.0) - 1.0)) / binHz));
        envLo[(std::size_t) k] = std::max (0, k - w);
        envHi[(std::size_t) k] = std::min (bins - 1, k + w);
    }

    const double hopSec = (double) hop / sr;
    attack = std::exp (-hopSec / 0.004);
    powerSmooth = std::exp (-hopSec / 0.015);
    release = std::exp (-hopSec / 0.080);
    for (auto& b : bands)
    {
        b.weight.assign ((std::size_t) bins, 0.0f);
        b.freq = -1.0f;
    }
    reset();
}

void SpectralDynamics::reset()
{
    for (auto* v : { &inL, &inR, &inScL, &inScR, &outL, &outR })
        std::fill (v->begin(), v->end(), 0.0);
    std::fill (gainDb.begin(), gainDb.end(), 0.0);
    std::fill (power.begin(), power.end(), 0.0);
    n = 0;
    sinceHop = 0;
}

void SpectralDynamics::setParams (const EqParams& p)
{
    anyExtSc = false;
    const double binHz = sr / (double) fftSize;
    // Whole-track Tame: resonance suppression across the range, fading out below 60 Hz and above 16 kHz
    {
        auto& t = bands[(std::size_t) kTameBand];
        t.on = p.tameDb > 0.05f;
        t.depthDb = -std::min (12.0f, p.tameDb);
        t.extSc = false;
        t.autoThresh = true;
        t.channels = 3;
        if (t.freq < 0.0f)
        {
            t.freq = 1.0f;
            for (int k = 0; k < bins; ++k)
            {
                const double f = std::max (binHz, (double) k * binHz);
                const double lo = std::clamp (std::log2 (f / 30.0), 0.0, 1.0);   // 30 -> 60 Hz
                const double hi = std::clamp (std::log2 (20000.0 / f) / std::log2 (20000.0 / 16000.0), 0.0, 1.0);
                t.weight[(std::size_t) k] = (float) (lo * hi);
            }
        }
    }

    for (int i = 0; i < kMaxBands; ++i)
    {
        const auto& bp = p.bands[(std::size_t) i];
        auto& b = bands[(std::size_t) i];
        b.on = bp.active && ! bp.bypass && bp.dynSpectral && shapeUsesGain (bp.shape) && std::fabs (bp.dynRangeDb) > 0.05f;
        if (! b.on)
            continue;
        b.depthDb = -std::fabs (bp.dynRangeDb) * p.gainScale; // spectral mode only ever pulls peaks down
        b.extSc = bp.dynExtSc;
        b.autoThresh = bp.dynAuto;
        b.threshDb = bp.dynThreshDb;
        b.channels = bp.stereo == BandStereo::Left ? 1 : (bp.stereo == BandStereo::Right ? 2 : 3);
        anyExtSc = anyExtSc || b.extSc;

        if (std::fabs (bp.freqHz - b.freq) < 0.001f * bp.freqHz && std::fabs (bp.q - b.q) < 0.001f && (int) bp.shape == b.shape)
            continue;
        b.freq = bp.freqHz;
        b.q = bp.q;
        b.shape = (int) bp.shape;
        const double bwOct = 2.0 * std::asinh (0.5 / std::max (0.1, (double) bp.q)) / std::numbers::ln2;
        const double sigma = std::max (0.08, 0.5 * bwOct);
        for (int k = 0; k < bins; ++k)
        {
            const double oct = std::log2 (std::max (binHz, (double) k * binHz) / (double) bp.freqHz);
            double w = 1.0;
            if (bp.shape == BandShape::Bell)           w = std::exp (-0.5 * (oct / sigma) * (oct / sigma));
            else if (bp.shape == BandShape::LowShelf)  w = std::clamp (0.5 - 0.75 * oct, 0.0, 1.0);
            else if (bp.shape == BandShape::HighShelf) w = std::clamp (0.5 + 0.75 * oct, 0.0, 1.0);
            b.weight[(std::size_t) k] = (float) w;
        }
    }
}

float SpectralDynamics::takePeakReductionDb (int band) noexcept
{
    auto& b = bands[(std::size_t) band];
    const float v = b.peakReduction;
    b.peakReduction = 0.0f;
    return v;
}

void SpectralDynamics::envelopeDb (const std::vector<double>& m, std::vector<double>& out) noexcept
{
    auto& pre = prefix;
    pre[0] = 0.0;
    for (int k = 0; k < bins; ++k)
        pre[(std::size_t) k + 1] = pre[(std::size_t) k] + m[(std::size_t) k];
    for (int k = 0; k < bins; ++k)
    {
        const int lo = envLo[(std::size_t) k], hi = envHi[(std::size_t) k];
        out[(std::size_t) k] = (pre[(std::size_t) hi + 1] - pre[(std::size_t) lo]) / (double) (hi - lo + 1);
    }
}

void SpectralDynamics::process (double& l, double& r, double scL, double scR, bool hasExtSc) noexcept
{
    const auto w = (std::size_t) (n & ringMask);
    inL[w] = l;
    inR[w] = r;
    inScL[w] = hasExtSc ? scL : 0.0;
    inScR[w] = hasExtSc ? scR : 0.0;

    const auto rd = (std::size_t) ((n - latency()) & ringMask);
    l = outL[rd];
    r = outR[rd];
    outL[rd] = outR[rd] = 0.0;

    ++n;
    if (++sinceHop == hop)
    {
        sinceHop = 0;
        processFrame();
    }
}

void SpectralDynamics::processFrame() noexcept
{
    const long long start = n - frame; // first sample of this analysis frame
    const auto N = (std::size_t) fftSize;

    // Two real channels in one complex FFT: z = l + i r, frame placed in the middle of the zero padding
    std::fill (specL.begin(), specL.end(), std::complex<double> {});
    for (int i = 0; i < frame; ++i)
    {
        const auto src = (std::size_t) ((start + i) & ringMask);
        specL[(std::size_t) (half + i)] = { inL[src] * window[(std::size_t) i], inR[src] * window[(std::size_t) i] };
    }
    fft.forward (specL.data());
    auto chanL = [&] (std::size_t k) { return 0.5 * (specL[k] + std::conj (specL[(N - k) % N])); };
    auto chanR = [&] (std::size_t k) { return std::complex<double> (0.0, -0.5) * (specL[k] - std::conj (specL[(N - k) % N])); };

    // Detect on per-bin power smoothed over ~15 ms: a resonance persists from frame to frame, a random noise
    // peak does not, so noise stays untouched while sustained peaks still get caught within a few frames.
    for (int k = 0; k < bins; ++k)
    {
        const double m = std::max (std::abs (chanL ((std::size_t) k)), std::abs (chanR ((std::size_t) k))) * magNorm;
        auto& p = power[(std::size_t) k];
        p = powerSmooth * p + (1.0 - powerSmooth) * m * m;
        magDb[(std::size_t) k] = 10.0 * std::log10 (p + 1.0e-18);
    }
    // Robust baseline: average, clip everything more than 3 dB above it, average again (peaks barely move it)
    envelopeDb (magDb, env);
    for (int k = 0; k < bins; ++k)
        scratchDb[(std::size_t) k] = std::min (magDb[(std::size_t) k], env[(std::size_t) k] + 3.0);
    envelopeDb (scratchDb, env);

    if (anyExtSc)
    {
        std::fill (specSc.begin(), specSc.end(), std::complex<double> {});
        for (int i = 0; i < frame; ++i)
        {
            const auto src = (std::size_t) ((start + i) & ringMask);
            specSc[(std::size_t) (half + i)] = { inScL[src] * window[(std::size_t) i], inScR[src] * window[(std::size_t) i] };
        }
        fft.forward (specSc.data());
        for (int k = 0; k < bins; ++k)
        {
            const auto a = 0.5 * (specSc[(std::size_t) k] + std::conj (specSc[(N - (std::size_t) k) % N]));
            const auto b = std::complex<double> (0.0, -0.5) * (specSc[(std::size_t) k] - std::conj (specSc[(N - (std::size_t) k) % N]));
            scMagDb[(std::size_t) k] = 20.0 * std::log10 (std::max (std::abs (a), std::abs (b)) * magNorm + 1.0e-9);
        }
    }

    // Per-bin target reduction (dB) for left and right
    std::fill (targetDb.begin(), targetDb.end(), 0.0);
    for (const auto& b : bands)
    {
        if (! b.on) continue;
        for (int k = 1; k < bins; ++k)
        {
            const float wgt = b.weight[(std::size_t) k];
            if (wgt < 0.01f) continue;
            double excess;
            if (b.extSc) // spectral unmasking: duck the bins where the sidechain is strong against this track
                excess = b.autoThresh ? scMagDb[(std::size_t) k] - magDb[(std::size_t) k] + 6.0 : scMagDb[(std::size_t) k] - b.threshDb;
            else         // resonance suppression: peaks standing out of the local envelope
            {
                const double prominence = magDb[(std::size_t) k] - env[(std::size_t) k];
                excess = b.autoThresh ? prominence - 4.0 : std::min (prominence - 3.0, magDb[(std::size_t) k] - b.threshDb);
            }
            if (excess <= 0.0) continue;
            const double red = b.depthDb * wgt * std::min (1.0, excess / 9.0);
            if (b.channels & 1) targetDb[(std::size_t) k] += red;
            if (b.channels & 2) targetDb[(std::size_t) (bins + k)] += red;
        }
    }

    // Time smoothing (fast attack / slower release per bin), then 5-tap smoothing across bins
    double deepest = 0.0;
    for (std::size_t k = 0; k < (std::size_t) bins * 2; ++k)
    {
        const double t = std::max (-30.0, targetDb[k]);
        const double c = t < gainDb[k] ? attack : release;
        gainDb[k] = c * gainDb[k] + (1.0 - c) * t;
        deepest = std::min (deepest, gainDb[k]);
    }

    const bool active = deepest < -0.01;
    if (active)
    {
        // Gain mask (both channels packed as real + imag), smoothed across bins
        for (int k = 0; k < bins; ++k)
        {
            double gl = 0.0, gr = 0.0;
            static constexpr double tap[5] { 1.0 / 9.0, 2.0 / 9.0, 3.0 / 9.0, 2.0 / 9.0, 1.0 / 9.0 };
            for (int t = -2; t <= 2; ++t)
            {
                const int kk = std::clamp (k + t, 0, bins - 1);
                gl += tap[t + 2] * gainDb[(std::size_t) kk];
                gr += tap[t + 2] * gainDb[(std::size_t) (bins + kk)];
            }
            const std::complex<double> g (std::pow (10.0, 0.05 * gl), std::pow (10.0, 0.05 * gr));
            mask[(std::size_t) k] = g;
            if (k > 0 && k < bins - 1)
                mask[N - (std::size_t) k] = g;
        }
        // Rule 4: bound the mask's impulse response to +/- half a frame, so it fits the zero padding
        fft.inverse (mask.data());
        for (std::size_t j = 0; j < N; ++j)
        {
            const double t = (double) std::min (j, N - j);
            mask[j] *= t <= (double) half ? 0.5 + 0.5 * std::cos (std::numbers::pi * t / (double) (half + 1)) : 0.0;
        }
        fft.forward (mask.data());

        for (std::size_t k = 0; k < N; ++k)
        {
            const auto xl = chanL (k), xr = chanR (k);
            specR[k] = mask[k].real() * xl + std::complex<double> (0.0, 1.0) * (mask[k].imag() * xr);
        }
        fft.inverse (specR.data());
    }
    else
    {
        // Transparent: skip the mask, the spectrum would come straight back
        std::fill (specR.begin(), specR.end(), std::complex<double> {});
        for (int i = 0; i < frame; ++i)
        {
            const auto src = (std::size_t) ((start + i) & ringMask);
            specR[(std::size_t) (half + i)] = { inL[src] * window[(std::size_t) i], inR[src] * window[(std::size_t) i] };
        }
    }

    // Overlap-add (Hann at 75 % overlap sums to 2)
    for (std::size_t j = 0; j < N; ++j)
    {
        const auto t = (std::size_t) ((start - half + (long long) j) & ringMask);
        outL[t] += 0.5 * specR[j].real();
        outR[t] += 0.5 * specR[j].imag();
    }

    for (auto& b : bands)
    {
        if (! b.on) continue;
        double peak = 0.0;
        for (int k = 1; k < bins; ++k)
            if (b.weight[(std::size_t) k] > 0.5f)
                peak = std::min ({ peak, (b.channels & 1) ? gainDb[(std::size_t) k] : 0.0, (b.channels & 2) ? gainDb[(std::size_t) (bins + k)] : 0.0 });
        b.peakReduction = std::min (b.peakReduction, (float) peak);
    }
}
} // namespace justeq
