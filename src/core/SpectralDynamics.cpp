#include "SpectralDynamics.h"
#include "EqEngine.h"

#include <algorithm>
#include <cmath>

namespace justeq
{
bool SpectralDynamics::isUsed (const EqParams& p)
{
    if (p.tameDb > 0.05f) return true;
    for (const auto& b : p.bands)
        if (b.active && b.dynSpectral && shapeUsesGain (b.shape)) return true;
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
    fft.init (juce::findHighestSetBit ((juce::uint32) fftSize));

    window.resize ((std::size_t) frame);
    for (int i = 0; i < frame; ++i)
        window[(std::size_t) i] = 0.5 - 0.5 * std::cos (2.0 * std::numbers::pi * (double) i / (double) frame);
    magNorm = 4.0 / (double) frame; // full-scale sine -> 0 dB

    for (auto* v : { &inL, &inR, &inScL, &inScR, &outL, &outR })
        v->assign ((std::size_t) ringSize, 0.0);
    for (auto* v : { &specL, &specSc, &mask })
        v->assign ((std::size_t) fftSize, {});
    specR.assign ((std::size_t) fftSize, {});
    for (auto* v : { &magDb, &env })
        v->assign ((std::size_t) (bins * kDetLanes), -120.0);
    for (auto* v : { &scMagDb, &scEnv })
        v->assign ((std::size_t) bins, -120.0);
    gainDb.assign ((std::size_t) (bins * kGainLanes), 0.0); // smoothed per-bin gain: L, R, Mid, Side
    power.assign ((std::size_t) (bins * kDetLanes), 0.0);
    targetDb.assign ((std::size_t) (bins * kGainLanes), 0.0);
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

    for (int i = 0; i < kDisplayPoints; ++i)
    {
        const double f = juce::mapToLog10 ((double) i / (double) (kDisplayPoints - 1), 20.0, 20000.0);
        displayBin[(std::size_t) i] = std::clamp ((int) std::round (f / binHz), 1, bins - 1);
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
    display.fill (0.0f);
    for (auto& b : bands)
        b.peakReduction = 0.0f;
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
        t.detLane = 0;
        t.gainLane = -1;
        if (t.freq < 0.0f)
        {
            t.freq = 1.0f;
            for (int k = 0; k < bins; ++k)
            {
                const double f = std::max (binHz, (double) k * binHz);
                const double lo = std::clamp (std::log2 (f / 30.0), 0.0, 1.0); // 30 -> 60 Hz
                const double hi = std::clamp (std::log2 (20000.0 / f) / std::log2 (20000.0 / 16000.0), 0.0, 1.0);
                t.weight[(std::size_t) k] = (float) (lo * hi);
            }
        }
    }

    detUsed.fill (false);
    detUsed[0] = bands[(std::size_t) kTameBand].on;
    for (int i = 0; i < kMaxBands; ++i)
    {
        const auto& bp = p.bands[(std::size_t) i];
        auto& b = bands[(std::size_t) i];
        b.on =
            bp.active && !bp.bypass && bp.dynSpectral && shapeUsesGain (bp.shape) && std::fabs (bp.dynRangeDb) > 0.05f;
        if (!b.on) continue;
        b.depthDb = -std::fabs (bp.dynRangeDb) * p.gainScale; // spectral mode only ever pulls peaks down
        b.extSc = bp.dynExtSc;
        b.autoThresh = bp.dynAuto;
        b.threshDb = bp.dynThreshDb;
        switch (bp.stereo)
        {
        case BandStereo::Left:
            b.detLane = 1;
            b.gainLane = 0;
            break;
        case BandStereo::Right:
            b.detLane = 2;
            b.gainLane = 1;
            break;
        case BandStereo::Mid:
            b.detLane = 3;
            b.gainLane = 2;
            break;
        case BandStereo::Side:
            b.detLane = 4;
            b.gainLane = 3;
            break;
        case BandStereo::Stereo:
            b.detLane = 0;
            b.gainLane = -1;
            break;
        }
        detUsed[(std::size_t) b.detLane] = true;
        anyExtSc = anyExtSc || b.extSc;

        if (std::fabs (bp.freqHz - b.freq) < 0.001f * bp.freqHz && std::fabs (bp.q - b.q) < 0.001f &&
            (int) bp.shape == b.shape)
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
            if (bp.shape == BandShape::Bell)
                w = std::exp (-0.5 * (oct / sigma) * (oct / sigma));
            else if (bp.shape == BandShape::LowShelf)
                w = std::clamp (0.5 - 0.75 * oct, 0.0, 1.0);
            else if (bp.shape == BandShape::HighShelf)
                w = std::clamp (0.5 + 0.75 * oct, 0.0, 1.0);
            b.weight[(std::size_t) k] = (float) w;
        }
    }
}

void SpectralDynamics::takeDisplay (std::array<float, kDisplayPoints>& out) noexcept
{
    out = display;
    display.fill (0.0f);
}

float SpectralDynamics::takePeakReductionDb (int band) noexcept
{
    auto& b = bands[(std::size_t) band];
    const float v = b.peakReduction;
    b.peakReduction = 0.0f;
    return v;
}

void SpectralDynamics::envelopeDb (const double* m, double* out) noexcept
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
    lastHasExtSc = hasExtSc;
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
    const auto B = (std::size_t) bins;

    // Two real channels in one complex FFT: z = l + i r, frame placed in the middle of the zero padding
    std::fill (specL.begin(), specL.end(), std::complex<double>{});
    for (int i = 0; i < frame; ++i)
    {
        const auto src = (std::size_t) ((start + i) & ringMask);
        specL[(std::size_t) (half + i)] = { inL[src] * window[(std::size_t) i], inR[src] * window[(std::size_t) i] };
    }
    fft.forward (specL.data());
    auto chanL = [&] (std::size_t k) { return 0.5 * (specL[k] + std::conj (specL[(N - k) % N])); };
    auto chanR = [&] (std::size_t k)
    { return std::complex<double> (0.0, -0.5) * (specL[k] - std::conj (specL[(N - k) % N])); };

    // Detect on per-bin power smoothed over ~15 ms (a resonance persists from frame to frame, a random noise
    // peak does not), in each lane a band listens to: L/R linked, L, R, Mid or Side.
    for (std::size_t k = 0; k < B; ++k)
    {
        const auto xl = chanL (k), xr = chanR (k);
        const double lane[kDetLanes]{ std::max (std::norm (xl), std::norm (xr)), std::norm (xl), std::norm (xr),
                                      std::norm (0.5 * (xl + xr)), std::norm (0.5 * (xl - xr)) };
        for (int d = 0; d < kDetLanes; ++d)
        {
            if (!detUsed[(std::size_t) d]) continue;
            auto& p = power[(std::size_t) d * B + k];
            p = powerSmooth * p + (1.0 - powerSmooth) * lane[d] * magNorm * magNorm;
            magDb[(std::size_t) d * B + k] = 10.0 * std::log10 (p + 1.0e-18);
        }
    }
    // Robust baseline per lane: average, clip everything more than 3 dB above it, average again
    for (int d = 0; d < kDetLanes; ++d)
    {
        if (!detUsed[(std::size_t) d]) continue;
        const double* m = magDb.data() + (std::size_t) d * B;
        double* e = env.data() + (std::size_t) d * B;
        envelopeDb (m, e);
        for (std::size_t k = 0; k < B; ++k)
            scratchDb[k] = std::min (m[k], e[k] + 3.0);
        envelopeDb (scratchDb.data(), e);
    }

    if (anyExtSc && lastHasExtSc)
    {
        std::fill (specSc.begin(), specSc.end(), std::complex<double>{});
        for (int i = 0; i < frame; ++i)
        {
            const auto src = (std::size_t) ((start + i) & ringMask);
            specSc[(std::size_t) (half + i)] = { inScL[src] * window[(std::size_t) i],
                                                 inScR[src] * window[(std::size_t) i] };
        }
        fft.forward (specSc.data());
        for (std::size_t k = 0; k < B; ++k)
        {
            const auto a = 0.5 * (specSc[k] + std::conj (specSc[(N - k) % N]));
            const auto b = std::complex<double> (0.0, -0.5) * (specSc[k] - std::conj (specSc[(N - k) % N]));
            scMagDb[k] = juce::Decibels::gainToDecibels (
                std::max (std::abs (a), std::abs (b)) * magNorm + 1.0e-9, -180.0);
        }
    }

    // Per-bin target reduction (dB) per gain lane
    std::fill (targetDb.begin(), targetDb.end(), 0.0);
    for (const auto& b : bands)
    {
        if (!b.on) continue;
        const bool useExtSc = b.extSc && lastHasExtSc;
        const double* m = magDb.data() + (std::size_t) b.detLane * B;
        const double* e = env.data() + (std::size_t) b.detLane * B;
        for (std::size_t k = 1; k < B; ++k)
        {
            const float wgt = b.weight[k];
            if (wgt < 0.01f) continue;
            double excess;
            if (useExtSc) // spectral unmasking: duck the bins where the sidechain is strong against this track
            {
                if (scMagDb[k] <= -70.0) continue;
                excess = b.autoThresh ? scMagDb[k] - m[k] + 6.0 : scMagDb[k] - b.threshDb;
            }
            else // resonance suppression: peaks standing out of the local envelope
            {
                const double prominence = m[k] - e[k];
                excess = b.autoThresh ? prominence - 4.0 : std::min (prominence - 3.0, m[k] - b.threshDb);
            }
            if (excess <= 0.0) continue;
            const double red = b.depthDb * wgt * std::min (1.0, excess / 9.0);
            if (b.gainLane < 0)
            {
                targetDb[k] += red;
                targetDb[B + k] += red;
            }
            else
                targetDb[(std::size_t) b.gainLane * B + k] += red;
        }
    }

    // Time smoothing (fast attack / slower release per bin)
    double deepestLR = 0.0, deepestMS = 0.0;
    for (std::size_t k = 0; k < B * kGainLanes; ++k)
    {
        const double t = std::max (-30.0, targetDb[k]);
        const double c = t < gainDb[k] ? attack : release;
        gainDb[k] = c * gainDb[k] + (1.0 - c) * t;
        (k < 2 * B ? deepestLR : deepestMS) = std::min (k < 2 * B ? deepestLR : deepestMS, gainDb[k]);
    }

    // Two masks packed per complex buffer (L + i R, Mid + i Side), smoothed across bins, and per rule 4 their
    // impulse responses bounded to +/- half a frame so they fit the zero padding.
    auto buildMask = [&] (std::vector<std::complex<double>>& dst, std::size_t laneA)
    {
        for (std::size_t k = 0; k < B; ++k)
        {
            double ga = 0.0, gb = 0.0;
            static constexpr double tap[5]{ 1.0 / 9.0, 2.0 / 9.0, 3.0 / 9.0, 2.0 / 9.0, 1.0 / 9.0 };
            for (int t = -2; t <= 2; ++t)
            {
                const auto kk = (std::size_t) std::clamp ((int) k + t, 0, bins - 1);
                ga += tap[t + 2] * gainDb[laneA * B + kk];
                gb += tap[t + 2] * gainDb[(laneA + 1) * B + kk];
            }
            const std::complex<double> g (juce::Decibels::decibelsToGain (ga, -180.0),
                                          juce::Decibels::decibelsToGain (gb, -180.0));
            dst[k] = g;
            if (k > 0 && k < B - 1) dst[N - k] = g;
        }
        fft.inverse (dst.data());
        for (std::size_t j = 0; j < N; ++j)
        {
            const double t = (double) std::min (j, N - j);
            dst[j] *= t <= (double) half ? 0.5 + 0.5 * std::cos (std::numbers::pi * t / (double) (half + 1)) : 0.0;
        }
        fft.forward (dst.data());
    };

    const bool lr = deepestLR < -0.01, ms = deepestMS < -0.01;
    if (lr || ms)
    {
        if (lr) buildMask (mask, 0);
        if (ms) buildMask (specSc, 2); // the sidechain spectrum is no longer needed this frame
        for (std::size_t k = 0; k < N; ++k)
        {
            auto xl = chanL (k), xr = chanR (k);
            if (lr)
            {
                xl *= mask[k].real();
                xr *= mask[k].imag();
            }
            if (ms)
            {
                const auto mid = 0.5 * (xl + xr) * specSc[k].real(), side = 0.5 * (xl - xr) * specSc[k].imag();
                xl = mid + side;
                xr = mid - side;
            }
            specR[k] = xl + std::complex<double> (0.0, 1.0) * xr;
        }
        fft.inverse (specR.data());
    }
    else
    {
        // Transparent: skip the mask, the spectrum would come straight back
        std::fill (specR.begin(), specR.end(), std::complex<double>{});
        for (int i = 0; i < frame; ++i)
        {
            const auto src = (std::size_t) ((start + i) & ringMask);
            specR[(std::size_t) (half + i)] = { inL[src] * window[(std::size_t) i],
                                                inR[src] * window[(std::size_t) i] };
        }
    }

    // Overlap-add (Hann at 75 % overlap sums to 2)
    for (std::size_t j = 0; j < N; ++j)
    {
        const auto t = (std::size_t) ((start - half + (long long) j) & ringMask);
        outL[t] += 0.5 * specR[j].real();
        outR[t] += 0.5 * specR[j].imag();
    }

    for (int i = 0; i < kDisplayPoints; ++i)
    {
        const auto k = (std::size_t) displayBin[(std::size_t) i];
        double v = 0.0;
        for (std::size_t lane = 0; lane < (std::size_t) kGainLanes; ++lane)
            v = std::min (v, gainDb[lane * B + k]);
        display[(std::size_t) i] = std::min (display[(std::size_t) i], (float) v);
    }

    for (auto& b : bands)
    {
        if (!b.on) continue;
        double peak = 0.0;
        for (std::size_t k = 1; k < B; ++k)
            if (b.weight[k] > 0.5f)
                peak = b.gainLane < 0 ? std::min ({ peak, gainDb[k], gainDb[B + k] })
                                      : std::min (peak, gainDb[(std::size_t) b.gainLane * B + k]);
        b.peakReduction = std::min (b.peakReduction, (float) peak);
    }
}
} // namespace justeq
