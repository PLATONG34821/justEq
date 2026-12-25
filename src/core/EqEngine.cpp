#include "EqEngine.h"
#include "Analyzer.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace justeq
{
namespace
{
// Design a single 2nd-order Cytomic TPT SVF section. With prewarp = false, g is the unwarped analog
// corner (pi * fc / fs), i.e. the analog prototype that designMatchedSection() matches.
void designSvfSection (BandShape shape, double freqHz, double gainDb, double q, double rate, double& gOut, double& kOut,
                       double& m0, double& m1, double& m2, bool prewarp = true) noexcept
{
    const double fc = std::clamp (freqHz, 10.0, 0.48 * rate);
    const double g0 = prewarp ? std::tan (std::numbers::pi * fc / rate) : std::numbers::pi * fc / rate;
    const double k0 = 1.0 / std::clamp (q, 0.05, 30.0);
    const double A = std::pow (10.0, std::clamp (gainDb, -36.0, 36.0) / 40.0);

    switch (shape)
    {
    case BandShape::Bell:
        gOut = g0;
        kOut = k0 / A;
        m0 = 1.0;
        m1 = k0 * (A - 1.0 / A); // = kOut * (A^2 - 1), exact RBJ peaking response
        m2 = 0.0;
        break;
    case BandShape::LowShelf:
        gOut = g0 / std::sqrt (A);
        kOut = k0;
        m0 = 1.0;
        m1 = k0 * (A - 1.0);
        m2 = A * A - 1.0;
        break;
    case BandShape::HighShelf:
        gOut = g0 * std::sqrt (A);
        kOut = k0;
        m0 = A * A;
        m1 = k0 * (1.0 - A) * A;
        m2 = 1.0 - A * A;
        break;
    case BandShape::LowCut: // High-pass
        gOut = g0;
        kOut = k0;
        m0 = 1.0;
        m1 = -k0;
        m2 = -1.0;
        break;
    case BandShape::HighCut: // Low-pass
        gOut = g0;
        kOut = k0;
        m0 = 0.0;
        m1 = 0.0;
        m2 = 1.0;
        break;
    case BandShape::Notch:
        gOut = g0;
        kOut = k0;
        m0 = 1.0;
        m1 = -k0;
        m2 = 0.0;
        break;
    case BandShape::BandPass:
        gOut = g0;
        kOut = k0;
        m0 = 0.0;
        m1 = k0;
        m2 = 0.0;
        break;
    case BandShape::AllPass:
        gOut = g0;
        kOut = k0;
        m0 = 1.0;
        m1 = -2.0 * k0;
        m2 = 0.0;
        break;
    case BandShape::TiltShelf: // handled as 2 sections (LowShelf + HighShelf) in caller
        gOut = g0;
        kOut = k0;
        m0 = 1.0;
        m1 = 0.0;
        m2 = 0.0;
        break;
    }
}

// Exact digital magnitude squared of a TPT SVF section at frequency `f` (Hz) using bilinear variable s = j * tan(pi*f/fs).
double svfSectionMagSq (double g, double k, double m0, double m1, double m2, double fHz, double rate,
                        bool analog = false) noexcept
{
    // analog = true: the unwarped analog prototype (g from designSvfSection (..., prewarp = false))
    const double w = analog ? std::numbers::pi * std::clamp (fHz, 0.0, 0.5 * rate) / rate
                            : std::tan (std::numbers::pi * std::clamp (fHz, 0.0, 0.495 * rate) / rate);
    const double s = w / std::max (1.0e-12, g); // normalized analog frequency s/wc
    // H(j*s) = (m0*(1 - s^2 + j*k*s) + m1*(j*s) + m2) / ((1 - s^2) + j*k*s)
    const double denR = 1.0 - s * s;
    const double denI = k * s;
    const double numR = m0 * denR + m2;
    const double numI = (m0 * k + m1) * s;
    const double numSq = numR * numR + numI * numI;
    const double denSq = denR * denR + denI * denI;
    return numSq / std::max (1.0e-30, denSq);
}

// Cramp-free zero-latency design (after Vicanek, "Matched Second Order Digital Filters", 2016): poles by
// impulse invariance, numerator solved so |H| equals the analog prototype exactly at DC, at the centre
// frequency and at Nyquist. The resulting biquad is mapped back onto the TPT SVF (v0/v1/v2 span every
// 2nd-order numerator over the shared denominator), so the modulation-safe SVF structure is kept.
void designMatchedSection (BandShape shape, double freqHz, double gainDb, double q, double rate, double& gOut,
                           double& kOut, double& m0, double& m1, double& m2) noexcept
{
    if (shape == BandShape::AllPass || shape == BandShape::TiltShelf || shape == BandShape::Notch)
    {
        designSvfSection (shape, freqHz, gainDb, q, rate, gOut, kOut, m0, m1, m2);
        return;
    }

    // Bell cuts, LowShelf cuts, and HighShelf boosts have poorly conditioned numerator polynomials near Nyquist.
    // Design the exact minimum-phase reciprocal dual (opposite gain sign) and invert the resulting biquad.
    const bool invertDual = ((shape == BandShape::Bell || shape == BandShape::LowShelf) && gainDb < 0.0) ||
                            (shape == BandShape::HighShelf && gainDb > 0.0);
    const double designGainDb = invertDual ? -gainDb : gainDb;

    double ga, ka, am0, am1, am2;
    designSvfSection (shape, freqHz, designGainDb, q, rate, ga, ka, am0, am1, am2, false);
    auto analogMagSq = [&] (double u) { // u = pi * f / fs, unwarped
        const double sn = u / ga;
        const double denR = 1.0 - sn * sn, denI = ka * sn;
        const double numR = am0 * denR + am2, numI = (am0 * ka + am1) * sn;
        return (numR * numR + numI * numI) / std::max (1.0e-30, denR * denR + denI * denI);
    };

    // Poles: z = exp(s T), analog poles s = wc * (-zeta +/- sqrt(zeta^2 - 1)), wc * T = 2 * ga.
    const double zeta = 0.5 * ka;
    double a1, a2;
    if (zeta < 1.0)
    {
        const double r = std::exp (-2.0 * ga * zeta);
        const double theta = std::min (2.0 * ga * std::sqrt (1.0 - zeta * zeta), 0.98 * std::numbers::pi);
        a1 = -2.0 * r * std::cos (theta);
        a2 = r * r;
    }
    else
    {
        const double sq = std::sqrt (zeta * zeta - 1.0);
        const double z1 = std::exp (2.0 * ga * (-zeta + sq)), z2 = std::exp (2.0 * ga * (-zeta - sq));
        a1 = -(z1 + z2);
        a2 = z1 * z2;
    }

    // |A(w)|^2 = A0 phi0 + A1 phi1 + A2 phi2 with phi0 = cos^2(w/2), phi1 = sin^2(w/2), phi2 = 4 phi0 phi1
    const double A0 = (1.0 + a1 + a2) * (1.0 + a1 + a2);
    const double A1 = (1.0 - a1 + a2) * (1.0 - a1 + a2);
    const double A2 = -4.0 * a2;
    const double halfPi = 0.5 * std::numbers::pi;
    const double uc = std::min (std::numbers::pi * std::clamp (freqHz, 10.0, 0.48 * rate) / rate, 0.45 * std::numbers::pi);
    const double p1 = std::sin (uc) * std::sin (uc), p0 = 1.0 - p1, p2 = 4.0 * p0 * p1;

    double b0, b1, b2;
    if (shape == BandShape::LowCut)
    {
        // Vicanek (2016) §6: preserve the exact double zero at DC, B(z) = b * (1 - z^-1)^2, so high-Q
        // Butterworth and resonant low cuts keep their full -12 dB/oct per section stopband rolloff.
        // Taking the geometric mean of the cutoff- and Nyquist-matched gains keeps both the corner and
        // passband close to the analog curve even for overdamped high-frequency low cuts.
        const double bFc = std::sqrt (analogMagSq (uc) * (A0 * p0 + A1 * p1 + A2 * p2)) / std::max (1.0e-18, 4.0 * p1);
        const double bNyq = std::sqrt (analogMagSq (halfPi) * A1) * 0.25;
        const double b = std::sqrt (bFc * bNyq);
        b0 = b;
        b1 = -2.0 * b;
        b2 = b;
    }
    else
    {
        const double B0 = analogMagSq (0.0) * A0;
        const double B1 = analogMagSq (halfPi) * A1;
        const double B2 = (analogMagSq (uc) * (A0 * p0 + A1 * p1 + A2 * p2) - B0 * p0 - B1 * p1) / p2;

        const double sB0 = std::sqrt (std::max (0.0, B0)), sB1 = std::sqrt (std::max (0.0, B1));
        const double W = 0.5 * (sB0 + sB1);
        const double B2c = std::max (B2, -W * W);
        b0 = 0.5 * (W + std::sqrt (std::max (0.0, W * W + B2c)));
        b2 = W - b0;
        b1 = 0.5 * (sB0 - sB1);

        if (invertDual)
        {
            if (!(b0 > 1.0e-12 && std::fabs (b2) < b0 && std::fabs (b1) < b0 + b2))
            {
                designSvfSection (shape, freqHz, gainDb, q, rate, gOut, kOut, m0, m1, m2);
                return;
            }
            const double invB0 = 1.0 / b0;
            const double na1 = b1 * invB0;
            const double na2 = b2 * invB0;
            b2 = a2 * invB0;
            b1 = a1 * invB0;
            b0 = invB0;
            a1 = na1;
            a2 = na2;
        }
    }

    // Biquad -> TPT SVF: a1 = 2(g^2 - 1)/a0, a2 = (1 - kg + g^2)/a0, a0 = 1 + kg + g^2
    const double g = std::sqrt (std::max (1.0e-18, (1.0 + a2 + a1) / (1.0 + a2 - a1)));
    const double a0 = 4.0 / (1.0 + a2 - a1);
    const double k = a0 * (1.0 - a2) / (2.0 * g);
    const double nA = 0.25 * a0 * (b0 - b1 + b2);
    const double nB = 0.5 * a0 * (b0 - b2);
    const double nC = 0.25 * a0 * (b0 + b1 + b2);
    gOut = g;
    kOut = k;
    m0 = nA;
    m1 = nB / g - nA * k;
    m2 = nC / (g * g) - nA;
}

void designSection (bool matched, BandShape shape, double freqHz, double gainDb, double q, double rate, double& g,
                    double& k, double& m0, double& m1, double& m2) noexcept
{
    if (matched)
        designMatchedSection (shape, freqHz, gainDb, q, rate, g, k, m0, m1, m2);
    else
        designSvfSection (shape, freqHz, gainDb, q, rate, g, k, m0, m1, m2);
}

// First-order low/high-pass as y = b0 x + b1 x[n-1] + p y[n-1]. Bilinear (matched = false) or, for Zero
// Latency, Vicanek's matched one-pole: impulse-invariant pole, numerator matching the analog magnitude at DC
// and Nyquist, so 6 and 18 dB/oct cuts keep their analog shape near Nyquist too.
void onePoleCoeffs (double fcHz, double rate, bool highPass, bool matched, double& b0, double& b1, double& p) noexcept
{
    const double fc = std::clamp (fcHz, 10.0, 0.48 * rate);
    if (matched)
    {
        p = std::exp (-2.0 * std::numbers::pi * fc / rate);
        const double r = 0.5 * rate / fc;
        const double hn = highPass ? r / std::sqrt (1.0 + r * r) : 1.0 / std::sqrt (1.0 + r * r);
        if (highPass)
        {
            b0 = 0.5 * (1.0 + p) * hn;
            b1 = -b0;
        }
        else
        {
            b0 = 0.5 * ((1.0 - p) + (1.0 + p) * hn);
            b1 = 0.5 * ((1.0 - p) - (1.0 + p) * hn);
        }
        return;
    }
    const double w = std::tan (std::numbers::pi * fc / rate);
    p = (1.0 - w) / (1.0 + w);
    if (highPass)
    {
        b0 = 1.0 / (1.0 + w);
        b1 = -b0;
    }
    else
    {
        b0 = b1 = w / (1.0 + w);
    }
}

double onePoleMagSq (double fcHz, double fHz, double rate, bool highPass, bool analog = false,
                     bool matched = false) noexcept
{
    if (!analog)
    {
        double b0, b1, p;
        onePoleCoeffs (fcHz, rate, highPass, matched, b0, b1, p);
        const double c = std::cos (2.0 * std::numbers::pi * std::clamp (fHz, 0.0, 0.5 * rate) / rate);
        return (b0 * b0 + b1 * b1 + 2.0 * b0 * b1 * c) / std::max (1.0e-30, 1.0 + p * p - 2.0 * p * c);
    }
    const double g = std::clamp (fcHz, 10.0, 0.48 * rate);
    const double w = std::clamp (fHz, 0.0, 0.5 * rate);
    const double r = w / std::max (1.0e-12, g);
    const double r2 = r * r;
    return highPass ? (r2 / (1.0 + r2)) : (1.0 / (1.0 + r2));
}

// Butterworth pole Q for section `j` (0..sections-1, ascending Q so sharpest is last) of an even or odd order filter.
double butterworthQ (int j, int sections, bool hasFirstOrder) noexcept
{
    const int order = 2 * sections + (hasFirstOrder ? 1 : 0);
    const double angle = (2.0 * (double) (sections - 1 - j) + 1.0) * std::numbers::pi / (2.0 * (double) order);
    return 0.5 / std::sin (angle);
}

// Cut-filter layout shared by the audio path (updateBandFilter) and the display/FIR response (bandResponseDb) so
// the curve the user sees can never drift from what the engine runs.
struct CutLayout
{
    bool hasPole;
    int numSvf;
};

CutLayout cutLayout (int slopeIdx) noexcept
{
    static constexpr int kOrders[] = { 1, 2, 3, 4, 6, 8 }; // 6, 12, 18, 24, 36, 48 dB/oct
    const int order = kOrders[std::clamp (slopeIdx, 0, 5)];
    return { order % 2 == 1, order / 2 };
}

// User Q scales only the sharpest section (0.7071 = pure Butterworth).
double cutSectionQ (int section, const CutLayout& l, double userQ) noexcept
{
    const double qScale = std::clamp (userQ / 0.70710678, 0.4, 8.0);
    return butterworthQ (section, l.numSvf, l.hasPole) * (section == l.numSvf - 1 ? qScale : 1.0);
}

double tiltShelfQ (double userQ) noexcept { return std::clamp (userQ * 0.5, 0.25, 1.5); }
} // namespace

void EqEngine::setupCharacter (Character c)
{
    lastCharacter = c;
    satA = c == Character::Warm ? 1.4 : 0.7;
    satB = c == Character::Warm ? 0.12 : 0.0;
    satT0 = std::tanh (satA * satB);
    satNorm = 1.0 / (satA * (1.0 - satT0 * satT0));
}

// Only the nonlinear residual f(x) - x is shaped (first-order antiderivative anti-aliasing), so the
// linear part of every band stays exact and ADAA's half-sample smoothing never colours the EQ curve.
double EqEngine::characterResidual (double x, double& x1) const noexcept
{
    auto logCosh = [] (double u)
    {
        const double au = std::fabs (u);
        return au + std::log1p (std::exp (-2.0 * au)) - std::numbers::ln2;
    };
    auto resid = [this] (double v) { return (std::tanh (satA * (v + satB)) - satT0) * satNorm - v; };
    auto residAnti = [&] (double v)
    { return (logCosh (satA * (v + satB)) / satA - satT0 * v) * satNorm - 0.5 * v * v; };
    const double dx = x - x1;
    const double y = std::fabs (dx) > 1.0e-5 ? (residAnti (x) - residAnti (x1)) / dx : resid (0.5 * (x + x1));
    x1 = x;
    return y;
}

void EqEngine::OnePoleD::set (double freqHz, double rate, bool hp, bool matched) noexcept
{
    onePoleCoeffs (freqHz, rate, hp, matched, b0, b1, p);
}

void EqEngine::BandState::reset()
{
    for (auto& s : secL)
        s.reset();
    for (auto& s : secR)
        s.reset();
    poleL.reset();
    poleR.reset();
    detL.reset();
    detR.reset();
    envSq = 0.0;
    satX1[0] = satX1[1] = 0.0;
    autoBaseSq = 1.0e-5;
    dynGainDb = 0.0;
    cachedFreq = -1.0;
    cachedGain = 999.0;
    cachedQ = -1.0;
    cachedRate = -1.0;
    cachedSlope = -1;
}

void EqEngine::prepare (double sampleRate, bool allowLinearPhase)
{
    sr = std::max (8000.0, sampleRate);
    paramSmoothCoeff = std::exp (-1.0 / std::max (1.0, 0.008 * sr)); // ~8 ms click-free smoothing
    setupLufsFilters (sr);

    firAvailable = allowLinearPhase;
    int maxLatency = HalfbandStage2x::kLatencySamples;
    if (firAvailable)
    {
        fir.prepare (sr);
        fir.designNow (target);
        firRequested = target;
        firDirty = false;
        const int firMax = LinearPhaseFir::latencyFor (sr, 2);
        maxLatency = std::max (maxLatency, firMax);
        const int len = juce::nextPowerOfTwo (firMax + 1);
        firDelay.assign ((std::size_t) len * 4, 0.0);
        firDelayMask = len - 1;
    }
    natScDelay.setMaximumDelayInSamples (HalfbandStage2x::kLatencySamples);
    natScDelay.prepare ({ sr, 1, 2 });
    natScDelay.setDelay (HalfbandStage2x::kLatencySamples);
    spectral.prepare (sr);
    spectral.setParams (target);
    spectralWasUsed = SpectralDynamics::isUsed (target);
    maxLatency += spectral.latency();
    dryDelay.setMaximumDelayInSamples (maxLatency);
    dryDelay.prepare ({ sr, 1, 2 });
    reset();
}

bool EqEngine::firChanged (const EqParams& a, const EqParams& b)
{
    if (a.gainScale != b.gainScale || a.invert != b.invert || a.linearRes != b.linearRes) return true;
    for (std::size_t i = 0; i < kMaxBands; ++i)
    {
        const auto& x = a.bands[i];
        const auto& y = b.bands[i];
        if (x.active != y.active || x.bypass != y.bypass || x.shape != y.shape || x.freqHz != y.freqHz ||
            x.gainDb != y.gainDb || x.q != y.q || x.slopeIdx != y.slopeIdx || x.stereo != y.stereo)
            return true;
    }
    return false;
}

void EqEngine::finishLinearPhaseDesign()
{
    if (!firAvailable) return;
    fir.designNow (target);
    firRequested = target;
    firDirty = false;
}

void EqEngine::setupLufsFilters (double baseSr)
{
    const auto kw = kWeightingCoefficients (baseSr);
    auto setBq = [] (BiquadD& b, const std::array<double, 5>& c)
    {
        b.b0 = c[0];
        b.b1 = c[1];
        b.b2 = c[2];
        b.a1 = c[3];
        b.a2 = c[4];
        b.reset();
    };
    setBq (kwInShelfL, kw[0]);
    setBq (kwInShelfR, kw[0]);
    setBq (kwInHpL, kw[1]);
    setBq (kwInHpR, kw[1]);
    setBq (kwOutShelfL, kw[0]);
    setBq (kwOutShelfR, kw[0]);
    setBq (kwOutHpL, kw[1]);
    setBq (kwOutHpR, kw[1]);
}

void EqEngine::reset()
{
    for (auto& b : bands)
        b.reset();
    soloL.reset();
    soloR.reset();
    soloCachedFreq = -1.0;
    soloCachedQ = -1.0;
    soloCachedRate = -1.0;
    soloCachedShape = BandShape::Bell;
    lastSoloBand = -1;
    osMainL.reset();
    osMainR.reset();
    osScL.reset();
    osScR.reset();
    natScDelay.reset();
    dryDelay.reset();
    std::fill (firDelay.begin(), firDelay.end(), 0.0);
    firDelayWrite = 0;
    firSatX1[0] = firSatX1[1] = 0.0;
    if (firAvailable) fir.reset();
    spectral.reset();

    kwInShelfL.reset();
    kwInShelfR.reset();
    kwInHpL.reset();
    kwInHpR.reset();
    kwOutShelfL.reset();
    kwOutShelfR.reset();
    kwOutHpL.reset();
    kwOutHpR.reset();
    lufsInPower = 1.0e-6;
    lufsOutPower = 1.0e-6;
    lufsSeeded = false;
    autoGainWasOn = target.autoGain;
    autoGainDb = 0.0;

    sInputGainDb = target.inputGainDb;
    sOutputGainDb = target.outputGainDb;
    sGainScale = target.gainScale;
    sBypassMix = target.bypass ? 0.0 : 1.0;
    for (std::size_t i = 0; i < kMaxBands; ++i)
    {
        bands[i].sFreq = target.bands[i].freqHz;
        bands[i].sGain = target.bands[i].gainDb;
        bands[i].sQ = target.bands[i].q;
        bands[i].sDynRange = target.bands[i].dynRangeDb;
        bands[i].wasActive = target.bands[i].active && !target.bands[i].bypass;
        bands[i].sBandMix = bands[i].wasActive ? 1.0 : 0.0;
    }
}

void EqEngine::setParams (const EqParams& p, bool snap)
{
    target = p;
    target.inputGainDb = std::clamp (p.inputGainDb, -24.0f, 24.0f);
    target.outputGainDb = std::clamp (p.outputGainDb, -24.0f, 24.0f);
    target.gainScale = std::clamp (p.gainScale, 0.0f, 2.0f);
    target.tameDb = std::clamp (p.tameDb, 0.0f, 12.0f);
    target.linearRes = std::clamp (p.linearRes, 0, 2);
    target.soloBand = (p.soloBand >= 0 && p.soloBand < kMaxBands) ? p.soloBand : -1;

    for (auto& b : target.bands)
    {
        b.freqHz = std::clamp (b.freqHz, 20.0f, 20000.0f);
        b.gainDb = std::clamp (b.gainDb, -24.0f, 24.0f);
        b.q = std::clamp (b.q, 0.1f, 18.0f);
        b.slopeIdx = std::clamp (b.slopeIdx, 0, 5);
        b.dynRangeDb = std::clamp (b.dynRangeDb, -24.0f, 24.0f);
        b.dynThreshDb = std::clamp (b.dynThreshDb, -60.0f, 0.0f);
    }

    if (target.character != lastCharacter)
    {
        setupCharacter (target.character);
        firSatX1[0] = firSatX1[1] = 0.0;
        for (auto& b : bands)
            b.satX1[0] = b.satX1[1] = 0.0;
    }

    if (target.phaseMode == PhaseMode::LinearPhase && !firAvailable) target.phaseMode = PhaseMode::ZeroLatency;
    if (firAvailable) fir.setActive (target.phaseMode == PhaseMode::LinearPhase);

    if (target.phaseMode != lastPhaseMode)
    {
        lastPhaseMode = target.phaseMode;
        osMainL.reset();
        osMainR.reset();
        osScL.reset();
        osScR.reset();
        natScDelay.reset();
        dryDelay.reset();
        std::fill (firDelay.begin(), firDelay.end(), 0.0);
        if (firAvailable) fir.reset();
        for (auto& b : bands)
            b.cachedRate = -1.0;
    }

    spectral.setParams (target);
    if (const bool used = SpectralDynamics::isUsed (target); used != spectralWasUsed)
    {
        spectralWasUsed = used;
        spectral.reset();
        natScDelay.reset();
        dryDelay.reset();
    }

    if (snap)
    {
        reset();
    }

    // Linear Phase: hand changed static curves to the background designer (lock-free, coalesced)
    if (target.phaseMode == PhaseMode::LinearPhase && firAvailable && target.linearRes != firRequested.linearRes)
    {
        fir.setResolution (target.linearRes); // new length = new latency: start the delay lines clean
        dryDelay.reset();
        std::fill (firDelay.begin(), firDelay.end(), 0.0);
    }
    if (target.phaseMode == PhaseMode::LinearPhase && (firDirty || firChanged (target, firRequested)))
    {
        firDirty = !fir.request (target);
        firRequested = target;
    }
}

int EqEngine::latencySamples() const
{
    const int base = target.phaseMode == PhaseMode::LinearPhase
                         ? fir.latency()
                         : (target.phaseMode == PhaseMode::NaturalPhase ? HalfbandStage2x::kLatencySamples : 0);
    return base + (spectralWasUsed ? spectral.latency() : 0);
}

int EqEngine::latencyFor (const EqParams& p, double sampleRate)
{
    const double rate = std::max (8000.0, sampleRate);
    const int base = p.phaseMode == PhaseMode::LinearPhase
                         ? LinearPhaseFir::latencyFor (rate, p.linearRes)
                         : (p.phaseMode == PhaseMode::NaturalPhase ? HalfbandStage2x::kLatencySamples : 0);
    return base + (SpectralDynamics::isUsed (p) ? SpectralDynamics::latencyFor (rate) : 0);
}

void EqEngine::updateBandFilter (BandState& bs, const BandParams& bp, double effectiveGainDb, double rate)
{
    const bool shapeOrSlopeChanged =
        (bp.shape != bs.cachedShape) || (bp.slopeIdx != bs.cachedSlope) || (std::fabs (rate - bs.cachedRate) > 1.0);
    const bool detChanged = shapeOrSlopeChanged || std::fabs (bs.sFreq - bs.cachedFreq) > 0.0005 * bs.sFreq ||
                            std::fabs (bs.sQ - bs.cachedQ) > 0.001;
    const bool paramChanged = detChanged || std::fabs (effectiveGainDb - bs.cachedGain) > 0.005;
    if (!paramChanged) return;

    // The matched design costs a few transcendentals, so audio-rate gain-only moves (dynamic EQ) refresh it
    // every 4th sample; the smoothed gain moves < 0.1 dB in that time, far below any zipper threshold.
    const bool matched = (target.phaseMode != PhaseMode::NaturalPhase);
    if (matched && !detChanged && bs.coeffHold > 0 && std::fabs (effectiveGainDb - bs.cachedGain) < 0.5)
    {
        --bs.coeffHold;
        return;
    }
    bs.coeffHold = 3;

    if (shapeOrSlopeChanged)
    {
        for (auto& s : bs.secL)
            s.reset();
        for (auto& s : bs.secR)
            s.reset();
        bs.poleL.reset();
        bs.poleR.reset();
    }

    bs.cachedFreq = bs.sFreq;
    bs.cachedGain = effectiveGainDb;
    bs.cachedQ = bs.sQ;
    bs.cachedRate = rate;
    bs.cachedShape = bp.shape;
    bs.cachedSlope = bp.slopeIdx;

    // Update dynamic detector filter & frequency-adaptive ballistics only when freq/Q/shape/rate changed
    if (detChanged)
    {
        const double detQ = bp.shape == BandShape::Bell ? std::clamp (bs.sQ * 0.85, 0.5, 6.0) : 0.70710678;
        const BandShape detShape =
            (bp.shape == BandShape::LowShelf || bp.shape == BandShape::LowCut)     ? BandShape::HighCut
            : (bp.shape == BandShape::HighShelf || bp.shape == BandShape::HighCut) ? BandShape::LowCut
                                                                                   : BandShape::BandPass;
        double dg, dk, dm0, dm1, dm2;
        designSvfSection (detShape, bs.sFreq, 0.0, detQ, rate, dg, dk, dm0, dm1, dm2);
        bs.detL.setCoeffs (dg, dk, dm0, dm1, dm2);
        bs.detR.setCoeffs (dg, dk, dm0, dm1, dm2);

        // At the centre frequency the SVF's v1 and v2 have equal magnitude and exactly 90 degrees between them,
        // so y^2 + q^2 is a ripple-free envelope there: no 2f gain ripple (3rd-harmonic fuzz) on bass bands.
        // Bandpass tap (k*v1) pairs with k*v2; lowpass (v2) and highpass taps pair with v1.
        // Above ~400 Hz the partner's skirt would leak out-of-band energy into the detector, so it fades out.
        bs.quadW = std::clamp ((400.0 - bs.sFreq) / 250.0, 0.0, 1.0);
        bs.quadFromV2 = (detShape == BandShape::BandPass);
        bs.quadScale = bs.quadFromV2 ? dk : 1.0;

        // Faster ballistics at high frequencies (de-ess/harshness), smoother at bass (no low-end distortion).
        const double logNorm = std::clamp ((std::log2 (std::max (20.0, bs.sFreq)) - std::log2 (60.0)) / 7.5, 0.0, 1.0);
        const double attMs = 22.0 - 18.0 * logNorm;   // 22 ms @ 60 Hz -> 4 ms @ 10 kHz
        const double relMs = 190.0 - 130.0 * logNorm; // 190 ms @ 60 Hz -> 60 ms @ 10 kHz
        bs.attCoeff = std::exp (-1.0 / std::max (1.0, 0.001 * attMs * rate));
        bs.relCoeff = std::exp (-1.0 / std::max (1.0, 0.001 * relMs * rate));
    }

    if (bp.shape == BandShape::LowCut || bp.shape == BandShape::HighCut)
    {
        const bool isHp = (bp.shape == BandShape::LowCut);
        const auto layout = cutLayout (bp.slopeIdx);
        bs.useOnePole = layout.hasPole;
        bs.numSvf = layout.numSvf;
        if (bs.useOnePole)
        {
            bs.poleL.set (bs.sFreq, rate, isHp, matched);
            bs.poleR.set (bs.sFreq, rate, isHp, matched);
        }
        for (int s = 0; s < bs.numSvf; ++s)
        {
            const double secQ = cutSectionQ (s, layout, bs.sQ);
            double g, k, m0, m1, m2;
            designSection (matched, bp.shape, bs.sFreq, 0.0, secQ, rate, g, k, m0, m1, m2);
            bs.secL[s].setCoeffs (g, k, m0, m1, m2);
            bs.secR[s].setCoeffs (g, k, m0, m1, m2);
        }
    }
    else if (bp.shape == BandShape::TiltShelf)
    {
        bs.useOnePole = false;
        bs.numSvf = 2;
        const double halfG = 0.5 * effectiveGainDb; // positive gain tilts bright (+highs, -lows)
        const double shelfQ = tiltShelfQ (bs.sQ);
        double g, k, m0, m1, m2;
        designSection (matched, BandShape::LowShelf, bs.sFreq, -halfG, shelfQ, rate, g, k, m0, m1, m2);
        bs.secL[0].setCoeffs (g, k, m0, m1, m2);
        bs.secR[0].setCoeffs (g, k, m0, m1, m2);
        designSection (matched, BandShape::HighShelf, bs.sFreq, halfG, shelfQ, rate, g, k, m0, m1, m2);
        bs.secL[1].setCoeffs (g, k, m0, m1, m2);
        bs.secR[1].setCoeffs (g, k, m0, m1, m2);
    }
    else
    {
        bs.useOnePole = false;
        bs.numSvf = 1;
        double g, k, m0, m1, m2;
        designSection (matched, bp.shape, bs.sFreq, effectiveGainDb, bs.sQ, rate, g, k, m0, m1, m2);
        bs.secL[0].setCoeffs (g, k, m0, m1, m2);
        bs.secR[0].setCoeffs (g, k, m0, m1, m2);
    }
}

void EqEngine::processBandsAtRate (double& l, double& r, double scL, double scR, double rate, bool hasExtSc,
                                   double dynSmooth, double autoBaseAlpha, bool dynamicOnly)
{
    const double invSign = target.invert ? -1.0 : 1.0;

    auto runBand = [&] (int idx, double& chA, double& chB, double detA, double detB, bool procA, bool procB)
    {
        const auto& bp = target.bands[(std::size_t) idx];
        auto& bs = bands[(std::size_t) idx];

        // Linear Phase: the static curve lives in the FIR; only bands with dynamics run here, at 0 dB static
        // All Pass is phase-only (flat magnitude, so absent from the FIR) and LTI, so it simply runs here in series.
        const bool allPass = bp.shape == BandShape::AllPass;
        if (dynamicOnly && !allPass &&
            (bp.dynSpectral || !shapeUsesGain (bp.shape) ||
             (std::fabs (bs.sDynRange) <= 0.02 && std::fabs (bs.dynGainDb) < 1.0e-4)))
        {
            bs.dynGainDb = 0.0;
            return;
        }

        // Dynamic detector (only when shape uses gain and dynRange is non-trivial)
        double dynDelta = 0.0;
        if (shapeUsesGain (bp.shape) && std::fabs (bs.sDynRange) > 0.02 && !bp.dynSpectral)
        {
            auto detPower = [&bs] (SvfD& det, double x)
            {
                const double y = det.process (x);
                if (bs.quadW <= 0.0) return y * y;
                const double q = bs.quadScale * (bs.quadFromV2 ? det.v2 : det.v1);
                return (y * y + bs.quadW * q * q) / (1.0 + bs.quadW);
            };
            const double p0 = procA ? detPower (bs.detL, detA) : 0.0;
            const double p1 = procB ? detPower (bs.detR, detB) : 0.0;
            const double instSq = (procA && procB) ? 0.5 * (p0 + p1) : (procA ? p0 : p1);
            const double c = instSq > bs.envSq ? bs.attCoeff : bs.relCoeff;
            bs.envSq = c * bs.envSq + (1.0 - c) * instSq;

            if (instSq > 1.0e-7) // gate slow baseline on audible audio (~ -70 dBFS)
                bs.autoBaseSq = autoBaseAlpha * bs.autoBaseSq + (1.0 - autoBaseAlpha) * instSq;

            const double levelDb = 10.0 * std::log10 (std::max (bs.envSq, 1.0e-12));
            const double threshDb =
                bp.dynAuto ? std::clamp (10.0 * std::log10 (std::max (bs.autoBaseSq, 1.0e-12)) - 2.0, -54.0, -4.0)
                           : (double) bp.dynThreshDb;

            // Smooth 6 dB soft knee into dynamic range
            const double over = levelDb - threshDb;
            double amount = 0.0;
            if (over > -3.0)
            {
                const double x = over < 3.0 ? (over + 3.0) * (over + 3.0) / 12.0 : over;
                amount = std::clamp (x / 12.0, 0.0, 1.0); // reaches full range at +12 dB above threshold
            }
            const double targetDyn = bs.sDynRange * amount * sGainScale * invSign;
            bs.dynGainDb = dynSmooth * bs.dynGainDb + (1.0 - dynSmooth) * targetDyn;
            dynDelta = bs.dynGainDb;
        }
        else
        {
            bs.dynGainDb = 0.0;
        }

        const double staticGain = (shapeUsesGain (bp.shape) && !dynamicOnly) ? (bs.sGain * sGainScale * invSign) : 0.0;
        const double effGain = std::clamp (staticGain + dynDelta, -30.0, 30.0);
        updateBandFilter (bs, bp, effGain, rate);

        const double mix = bs.sBandMix;
        const bool colour = target.character != Character::Clean && shapeUsesGain (bp.shape) && !dynamicOnly;
        if (procA)
        {
            double wet = chA;
            if (bs.useOnePole) wet = bs.poleL.process (wet);
            for (int s = 0; s < bs.numSvf; ++s)
                wet = bs.secL[s].process (wet);
            if (colour) wet += characterResidual (wet - chA, bs.satX1[0]);
            chA = mix >= 0.9999 ? wet : ((1.0 - mix) * chA + mix * wet);
        }
        if (procB)
        {
            double wet = chB;
            if (bs.useOnePole) wet = bs.poleR.process (wet);
            for (int s = 0; s < bs.numSvf; ++s)
                wet = bs.secR[s].process (wet);
            if (colour) wet += characterResidual (wet - chB, bs.satX1[1]);
            chB = mix >= 0.9999 ? wet : ((1.0 - mix) * chB + mix * wet);
        }
    };

    // Pass 1: Stereo / Left / Right bands
    bool anyMs = false;
    for (int i = 0; i < kMaxBands; ++i)
    {
        const auto& bp = target.bands[(std::size_t) i];
        auto& bs = bands[(std::size_t) i];
        const bool wantOn = bp.active && !bp.bypass;
        if (!wantOn && bs.sBandMix <= 1.0e-4)
        {
            if (bs.wasActive)
            {
                bs.reset();
                bs.wasActive = false;
            }
            continue;
        }
        bs.wasActive = true;
        if (bp.stereo == BandStereo::Mid || bp.stereo == BandStereo::Side)
        {
            anyMs = true;
            continue;
        }
        const bool useSc = bp.dynExtSc && hasExtSc;
        const double dL = useSc ? scL : l;
        const double dR = useSc ? scR : r;
        runBand (i, l, r, dL, dR, bp.stereo != BandStereo::Right, bp.stereo != BandStereo::Left);
    }

    // Pass 2: Mid / Side bands (encode/decode once only when at least one M/S band is active or fading)
    if (anyMs)
    {
        double m = 0.5 * (l + r), s = 0.5 * (l - r);
        const double scM = 0.5 * (scL + scR), scS = 0.5 * (scL - scR);
        for (int i = 0; i < kMaxBands; ++i)
        {
            const auto& bp = target.bands[(std::size_t) i];
            const auto& bs = bands[(std::size_t) i];
            if ((!bp.active || bp.bypass) && bs.sBandMix <= 1.0e-4) continue;
            if (bp.stereo != BandStereo::Mid && bp.stereo != BandStereo::Side) continue;
            const bool useSc = bp.dynExtSc && hasExtSc;
            const double dM = useSc ? scM : m;
            const double dS = useSc ? scS : s;
            runBand (i, m, s, dM, dS, bp.stereo == BandStereo::Mid, bp.stereo == BandStereo::Side);
        }
        l = m + s;
        r = m - s;
    }
}

BlockMeters EqEngine::process (float* left, float* right, std::size_t numSamples, const float* extScLeft,
                               const float* extScRight)
{
    BlockMeters meters{};
    if (numSamples == 0) return meters;

    const double c = paramSmoothCoeff;
    const double oneMinusC = 1.0 - c;
    const double targetActive = target.bypass ? 0.0 : 1.0;
    const bool naturalPhase = (target.phaseMode == PhaseMode::NaturalPhase);
    const bool linearPhase = (target.phaseMode == PhaseMode::LinearPhase);
    const double eqRate = naturalPhase ? (2.0 * sr) : sr;
    const int delaySamp = latencySamples();
    dryDelay.setDelay (delaySamp);
    const int firLat = linearPhase ? fir.latency() : 0;
    bool lpHasGainBand = false, lpHasCutBand = false;
    if (linearPhase && target.character != Character::Clean)
    {
        for (const auto& bp : target.bands)
        {
            if (!bp.active || bp.bypass) continue;
            if (shapeUsesGain (bp.shape) && std::fabs (bp.gainDb * target.gainScale) > 0.05f)
                lpHasGainBand = true;
            else if (!shapeUsesGain (bp.shape) && bp.shape != BandShape::AllPass)
                lpHasCutBand = true;
        }
    }
    const bool lpCharacterActive = linearPhase && target.character != Character::Clean && lpHasGainBand && !lpHasCutBand;
    if (!lpCharacterActive) firSatX1[0] = firSatX1[1] = 0.0;

    const double dynSmooth = std::exp (-1.0 / std::max (1.0, 0.0026 * eqRate));
    const double autoBaseAlpha = std::exp (-1.0 / std::max (1.0, 2.5 * eqRate));
    const double lufsAlpha = std::exp (-1.0 / (0.90 * sr));
    const double autoSmooth = std::exp (-1.0 / (0.35 * sr));

    // Reset BS.1770-4 history once when Auto-Gain is disabled so re-enabling starts fresh
    if (!target.autoGain && autoGainWasOn)
    {
        autoGainWasOn = false;
        lufsSeeded = false;
        lufsInPower = 1.0e-6;
        lufsOutPower = 1.0e-6;
        kwInShelfL.reset();
        kwInShelfR.reset();
        kwInHpL.reset();
        kwInHpR.reset();
        kwOutShelfL.reset();
        kwOutShelfR.reset();
        kwOutHpL.reset();
        kwOutHpR.reset();
    }
    else if (target.autoGain)
    {
        autoGainWasOn = true;
    }

    // Prepare Band Solo audition filter if active
    const int soloIdx =
        (target.soloBand >= 0 && target.bands[(std::size_t) target.soloBand].active) ? target.soloBand : -1;
    if (soloIdx != lastSoloBand)
    {
        soloL.reset();
        soloR.reset();
        soloCachedFreq = -1.0;
        lastSoloBand = soloIdx;
    }
    if (soloIdx >= 0)
    {
        const auto& sb = target.bands[(std::size_t) soloIdx];
        const double sf = sb.freqHz;
        const double sq = (sb.shape == BandShape::LowCut || sb.shape == BandShape::HighCut)
                              ? 0.70710678
                              : std::clamp ((double) sb.q, 0.7, 12.0);
        const BandShape sh = sb.shape == BandShape::LowCut    ? BandShape::HighCut
                             : sb.shape == BandShape::HighCut ? BandShape::LowCut
                                                              : BandShape::BandPass;
        if (sh != soloCachedShape || std::fabs (sf - soloCachedFreq) > 0.001 * sf ||
            std::fabs (sq - soloCachedQ) > 0.01 || std::fabs (sr - soloCachedRate) > 1.0)
        {
            soloCachedFreq = sf;
            soloCachedQ = sq;
            soloCachedRate = sr;
            soloCachedShape = sh;
            double g, k, m0, m1, m2;
            designSvfSection (sh, sf, 0.0, sq, sr, g, k, m0, m1, m2);
            soloL.setCoeffs (g, k, m0, m1, m2);
            soloR.setCoeffs (g, k, m0, m1, m2);
        }
    }

    // Parameters are constant within a block, so settled inactive bands are snapped to their target once here
    // (activation never chirps) and left out of the per-sample smoothing loop altogether.
    std::array<int, kMaxBands> smoothedBands{};
    int numSmoothed = 0;
    for (int b = 0; b < kMaxBands; ++b)
    {
        const auto& bp = target.bands[(std::size_t) b];
        auto& bs = bands[(std::size_t) b];
        if (!bp.active && bs.sBandMix <= 1.0e-4)
        {
            bs.sFreq = bp.freqHz;
            bs.sQ = bp.q;
            bs.sGain = 0.0;
            bs.sDynRange = 0.0;
        }
        else
        {
            smoothedBands[(std::size_t) numSmoothed++] = b;
        }
    }

    double inPeak = 0.0, outPeak = 0.0;
    std::array<double, kMaxBands> peakDyn{};

    for (std::size_t i = 0; i < numSamples; ++i)
    {
        sInputGainDb = c * sInputGainDb + oneMinusC * target.inputGainDb;
        sOutputGainDb = c * sOutputGainDb + oneMinusC * target.outputGainDb;
        sGainScale = c * sGainScale + oneMinusC * target.gainScale;
        sBypassMix = c * sBypassMix + oneMinusC * targetActive;

        for (int n = 0; n < numSmoothed; ++n)
        {
            const int b = smoothedBands[(std::size_t) n];
            const auto& bp = target.bands[(std::size_t) b];
            auto& bs = bands[(std::size_t) b];
            const double targetMix = (bp.active && !bp.bypass) ? 1.0 : 0.0;
            bs.sBandMix = c * bs.sBandMix + oneMinusC * targetMix;
            bs.sFreq = c * bs.sFreq + oneMinusC * bp.freqHz;
            bs.sGain = c * bs.sGain + oneMinusC * bp.gainDb;
            bs.sQ = c * bs.sQ + oneMinusC * bp.q;
            bs.sDynRange = c * bs.sDynRange + oneMinusC * bp.dynRangeDb;
        }

        const double rawL = std::isfinite (left[i]) ? (double) left[i] : 0.0;
        const double rawR = right != nullptr ? (std::isfinite (right[i]) ? (double) right[i] : 0.0) : rawL;
        const double inGainLin =
            std::fabs (sInputGainDb) < 1.0e-4 ? 1.0 : juce::Decibels::decibelsToGain (sInputGainDb, -200.0);
        const double inL = rawL * inGainLin;
        const double inR = rawR * inGainLin;
        inPeak = std::max (inPeak, right != nullptr ? std::max (std::fabs (inL), std::fabs (inR)) : std::fabs (inL));

        const bool hasExtSc = (extScLeft != nullptr);
        const double scL = hasExtSc ? (std::isfinite (extScLeft[i]) ? (double) extScLeft[i] : 0.0) : inL;
        const double scR =
            hasExtSc ? (extScRight != nullptr ? (std::isfinite (extScRight[i]) ? (double) extScRight[i] : 0.0) : scL)
                     : inR;

        // Delay raw input to match Natural Phase latency so Bypass is unity and Delta nulls cleanly.
        double alignedRawL = rawL, alignedRawR = rawR;
        if (delaySamp > 0)
        {
            dryDelay.pushSample (0, rawL);
            dryDelay.pushSample (1, rawR);
            alignedRawL = dryDelay.popSample (0);
            alignedRawR = dryDelay.popSample (1);
        }
        const double alignedInL = alignedRawL * inGainLin;
        const double alignedInR = alignedRawR * inGainLin;

        double eqL = inL, eqR = inR;
        double specScL = scL, specScR = scR;
        if (linearPhase)
        {
            fir.process (eqL, eqR);

            // Line the input & sidechain up with the FIR output for the dynamic stage and Analog Character
            const auto w = (std::size_t) firDelayWrite * 4;
            firDelay[w] = inL;
            firDelay[w + 1] = inR;
            firDelay[w + 2] = scL;
            firDelay[w + 3] = scR;
            const auto rd = (std::size_t) ((firDelayWrite - firLat) & firDelayMask) * 4;
            firDelayWrite = (firDelayWrite + 1) & firDelayMask;
            if (lpCharacterActive)
            {
                eqL += characterResidual (eqL - firDelay[rd], firSatX1[0]);
                eqR += characterResidual (eqR - firDelay[rd + 1], firSatX1[1]);
            }
            specScL = firDelay[rd + 2];
            specScR = firDelay[rd + 3];
            processBandsAtRate (eqL, eqR, specScL, specScR, sr, hasExtSc, dynSmooth, autoBaseAlpha, true);
        }
        else if (!naturalPhase)
        {
            processBandsAtRate (eqL, eqR, scL, scR, eqRate, hasExtSc, dynSmooth, autoBaseAlpha);
        }
        else
        {
            double uL0, uL1, uR0, uR1;
            osMainL.upsample (inL, uL0, uL1);
            osMainR.upsample (inR, uR0, uR1);
            double sL0 = uL0, sL1 = uL1, sR0 = uR0, sR1 = uR1;
            if (hasExtSc)
            {
                osScL.upsample (scL, sL0, sL1);
                osScR.upsample (scR, sR0, sR1);
            }
            processBandsAtRate (uL0, uR0, sL0, sR0, eqRate, hasExtSc, dynSmooth, autoBaseAlpha);
            processBandsAtRate (uL1, uR1, sL1, sR1, eqRate, hasExtSc, dynSmooth, autoBaseAlpha);
            eqL = osMainL.downsample (uL0, uL1);
            eqR = osMainR.downsample (uR0, uR1);
        }

        if (spectralWasUsed)
        {
            if (naturalPhase && hasExtSc)
            {
                natScDelay.pushSample (0, scL);
                natScDelay.pushSample (1, scR);
                specScL = natScDelay.popSample (0);
                specScR = natScDelay.popSample (1);
            }
            spectral.process (eqL, eqR, specScL, specScR, hasExtSc);
        }

        // Track peak live dynamic offset for UI visualization
        for (int b = 0; b < kMaxBands; ++b)
        {
            const double d = bands[(std::size_t) b].dynGainDb;
            if (std::fabs (d) > std::fabs (peakDyn[(std::size_t) b])) peakDyn[(std::size_t) b] = d;
        }

        // Closed-loop BS.1770-4 Auto-Gain (frozen during Solo / Delta / Sidechain monitoring)
        if (soloIdx < 0 && target.listen == ListenMode::Output && target.autoGain && !target.bypass)
        {
            const double kwInL = kwInHpL.process (kwInShelfL.process (alignedInL));
            const double kwOutL = kwOutHpL.process (kwOutShelfL.process (eqL));
            double pIn = kwInL * kwInL;
            double pOut = kwOutL * kwOutL;
            if (right != nullptr)
            {
                const double kwInR = kwInHpR.process (kwInShelfR.process (alignedInR));
                const double kwOutR = kwOutHpR.process (kwOutShelfR.process (eqR));
                pIn += kwInR * kwInR;
                pOut += kwOutR * kwOutR;
            }
            if (pIn > 6.3e-6) // > -52 LUFS gate
            {
                if (!lufsSeeded)
                {
                    lufsInPower = pIn;
                    lufsOutPower = std::max (pOut, 1.0e-9);
                    lufsSeeded = true;
                }
                else
                {
                    lufsInPower = lufsAlpha * lufsInPower + (1.0 - lufsAlpha) * pIn;
                    lufsOutPower = lufsAlpha * lufsOutPower + (1.0 - lufsAlpha) * std::max (pOut, 1.0e-9);
                }
                const double desired =
                    std::clamp (10.0 * std::log10 ((lufsInPower + 1.0e-9) / (lufsOutPower + 1.0e-9)), -12.0, 12.0);
                autoGainDb = autoSmooth * autoGainDb + (1.0 - autoSmooth) * desired;
            }
        }
        else if (!target.autoGain)
        {
            autoGainDb = autoSmooth * autoGainDb;
            if (std::fabs (autoGainDb) < 1.0e-4) autoGainDb = 0.0;
        }

        double finalL = 0.0, finalR = 0.0;
        if (soloIdx >= 0)
        {
            const auto st = target.bands[(std::size_t) soloIdx].stereo;
            double sInL = alignedInL, sInR = alignedInR;
            if (st == BandStereo::Mid)
            {
                const double m = 0.5 * (sInL + sInR);
                sInL = sInR = m;
            }
            else if (st == BandStereo::Side)
            {
                const double s = 0.5 * (sInL - sInR);
                sInL = s;
                sInR = -s;
            }
            else if (st == BandStereo::Left)
                sInR = sInL;
            else if (st == BandStereo::Right)
                sInL = sInR;
            finalL = (1.0 - sBypassMix) * alignedRawL + sBypassMix * soloL.process (sInL);
            finalR = (1.0 - sBypassMix) * alignedRawR + sBypassMix * soloR.process (sInR);
        }
        else if (target.listen == ListenMode::Delta)
        {
            finalL = sBypassMix * (eqL - alignedInL);
            finalR = sBypassMix * (eqR - alignedInR);
        }
        else if (target.listen == ListenMode::Sidechain)
        {
            finalL = (1.0 - sBypassMix) * alignedRawL + sBypassMix * scL;
            finalR = (1.0 - sBypassMix) * alignedRawR + sBypassMix * scR;
        }
        else
        {
            // Smoothly include decaying autoGainDb even right after Auto-Gain is switched off (no click)
            const double totalOutDb = sOutputGainDb + autoGainDb;
            const double outLin =
                std::fabs (totalOutDb) < 1.0e-4 ? 1.0 : juce::Decibels::decibelsToGain (totalOutDb, -200.0);
            finalL = (1.0 - sBypassMix) * alignedRawL + sBypassMix * (eqL * outLin);
            finalR = (1.0 - sBypassMix) * alignedRawR + sBypassMix * (eqR * outLin);
        }

        left[i] = (float) finalL;
        if (right != nullptr) right[i] = (float) finalR;

        outPeak = std::max (outPeak,
                            right != nullptr ? std::max (std::fabs (finalL), std::fabs (finalR)) : std::fabs (finalL));
    }

    meters.inputPeakDb = (float) juce::Decibels::gainToDecibels (inPeak, -120.0);
    meters.outputPeakDb = (float) juce::Decibels::gainToDecibels (outPeak, -120.0);
    meters.autoGainDb = (float) autoGainDb;
    for (int b = 0; b < kMaxBands; ++b)
        meters.bandDynDb[(std::size_t) b] = target.bands[(std::size_t) b].dynSpectral && spectralWasUsed
                                                ? spectral.takePeakReductionDb (b)
                                                : (float) peakDyn[(std::size_t) b];
    if (spectralWasUsed)
    {
        meters.tameDb = spectral.takePeakReductionDb (SpectralDynamics::kTameBand);
        spectral.takeDisplay (meters.spectralDb);
    }
    return meters;
}

float EqEngine::bandResponseDb (const BandParams& b, float dynOffsetDb, float gainScale, bool invert, double freqHz,
                                double sampleRate, PhaseMode phaseMode)
{
    if (!b.active || b.bypass) return 0.0f;

    const double rate =
        phaseMode == PhaseMode::NaturalPhase ? (2.0 * std::max (8000.0, sampleRate)) : std::max (8000.0, sampleRate);
    const bool matched = (phaseMode == PhaseMode::ZeroLatency);
    const bool analog = (phaseMode == PhaseMode::LinearPhase); // the FIR reproduces the analog prototype exactly
    auto designSection = [matched, analog] (BandShape shape, double f, double gdb, double q, double fs, double& g,
                                            double& k, double& m0, double& m1, double& m2)
    {
        if (analog)
            designSvfSection (shape, f, gdb, q, fs, g, k, m0, m1, m2, false);
        else
            justeq::designSection (matched, shape, f, gdb, q, fs, g, k, m0, m1, m2);
    };
    auto svfSectionMagSq = [analog] (double g, double k, double m0, double m1, double m2, double f, double fs)
    { return justeq::svfSectionMagSq (g, k, m0, m1, m2, f, fs, analog); };
    const double invSign = invert ? -1.0 : 1.0;
    const double effGain =
        shapeUsesGain (b.shape)
            ? std::clamp (((double) b.gainDb * (double) gainScale * invSign) + (double) dynOffsetDb, -30.0, 30.0)
            : 0.0;

    double magSq = 1.0;
    if (b.shape == BandShape::LowCut || b.shape == BandShape::HighCut)
    {
        const bool isHp = (b.shape == BandShape::LowCut);
        const auto layout = cutLayout (b.slopeIdx);
        if (layout.hasPole) magSq *= onePoleMagSq (b.freqHz, freqHz, rate, isHp, analog, matched);
        for (int s = 0; s < layout.numSvf; ++s)
        {
            const double secQ = cutSectionQ (s, layout, b.q);
            double g, k, m0, m1, m2;
            designSection (b.shape, b.freqHz, 0.0, secQ, rate, g, k, m0, m1, m2);
            magSq *= svfSectionMagSq (g, k, m0, m1, m2, freqHz, rate);
        }
    }
    else if (b.shape == BandShape::TiltShelf)
    {
        const double halfG = 0.5 * effGain;
        const double shelfQ = tiltShelfQ (b.q);
        double g, k, m0, m1, m2;
        designSection (BandShape::LowShelf, b.freqHz, -halfG, shelfQ, rate, g, k, m0, m1, m2);
        magSq *= svfSectionMagSq (g, k, m0, m1, m2, freqHz, rate);
        designSection (BandShape::HighShelf, b.freqHz, halfG, shelfQ, rate, g, k, m0, m1, m2);
        magSq *= svfSectionMagSq (g, k, m0, m1, m2, freqHz, rate);
    }
    else
    {
        double g, k, m0, m1, m2;
        designSection (b.shape, b.freqHz, effGain, b.q, rate, g, k, m0, m1, m2);
        magSq *= svfSectionMagSq (g, k, m0, m1, m2, freqHz, rate);
    }

    return (float) (10.0 * std::log10 (std::max (magSq, 1.0e-12)));
}

float EqEngine::totalResponseDb (const EqParams& p, const std::array<float, kMaxBands>& dynOffsets, double freqHz,
                                 double sampleRate)
{
    double sumDb = 0.0;
    for (int i = 0; i < kMaxBands; ++i)
        sumDb += bandResponseDb (p.bands[(std::size_t) i], dynOffsets[(std::size_t) i], p.gainScale, p.invert, freqHz,
                                 sampleRate, p.phaseMode);
    return (float) sumDb;
}
} // namespace justeq
