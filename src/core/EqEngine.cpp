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
inline double clampd (double v, double lo, double hi) noexcept { return v < lo ? lo : (v > hi ? hi : v); }
inline double dbToLin (double db) noexcept { return std::pow (10.0, db * 0.05); }
inline float linToDb (double lin) noexcept { return (float) (20.0 * std::log10 (std::max (lin, 1.0e-6))); }

// Design a single 2nd-order Cytomic TPT SVF section.
void designSvfSection (BandShape shape, double freqHz, double gainDb, double q, double rate,
                       double& gOut, double& kOut, double& m0, double& m1, double& m2) noexcept
{
    const double fc = clampd (freqHz, 10.0, 0.48 * rate);
    const double g0 = std::tan (std::numbers::pi * fc / rate);
    const double k0 = 1.0 / clampd (q, 0.05, 30.0);
    const double A = std::pow (10.0, clampd (gainDb, -36.0, 36.0) / 40.0);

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
            gOut = g0; kOut = k0; m0 = 1.0; m1 = 0.0; m2 = 0.0;
            break;
    }
}

// Exact digital magnitude squared of a TPT SVF section at frequency `f` (Hz) using bilinear variable s = j * tan(pi*f/fs).
double svfSectionMagSq (double g, double k, double m0, double m1, double m2, double fHz, double rate) noexcept
{
    const double w = std::tan (std::numbers::pi * clampd (fHz, 1.0, 0.495 * rate) / rate);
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

double onePoleMagSq (double fcHz, double fHz, double rate, bool highPass) noexcept
{
    const double g = std::tan (std::numbers::pi * clampd (fcHz, 10.0, 0.48 * rate) / rate);
    const double w = std::tan (std::numbers::pi * clampd (fHz, 1.0, 0.495 * rate) / rate);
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
} // namespace

void EqEngine::OnePoleD::set (double freqHz, double rate, bool hp) noexcept
{
    const double w = std::tan (std::numbers::pi * clampd (freqHz, 10.0, 0.48 * rate) / rate);
    g = w / (1.0 + w);
    highPass = hp;
}

void EqEngine::BandState::reset()
{
    for (auto& s : secL) s.reset();
    for (auto& s : secR) s.reset();
    poleL.reset();
    poleR.reset();
    detL.reset();
    detR.reset();
    envSq = 0.0;
    autoBaseSq = 1.0e-5;
    dynGainDb = 0.0;
    cachedFreq = -1.0;
    cachedGain = 999.0;
    cachedQ = -1.0;
    cachedRate = -1.0;
    cachedSlope = -1;
}

void EqEngine::prepare (double sampleRate)
{
    sr = std::max (8000.0, sampleRate);
    paramSmoothCoeff = std::exp (-1.0 / std::max (1.0, 0.008 * sr)); // ~8 ms click-free smoothing
    setupLufsFilters (sr);
    reset();
}

void EqEngine::setupLufsFilters (double baseSr)
{
    const auto kw = kWeightingCoefficients (baseSr);
    auto setBq = [] (BiquadD& b, const std::array<double, 5>& c) {
        b.b0 = c[0]; b.b1 = c[1]; b.b2 = c[2]; b.a1 = c[3]; b.a2 = c[4];
        b.reset();
    };
    setBq (kwInShelfL, kw[0]);  setBq (kwInShelfR, kw[0]);
    setBq (kwInHpL, kw[1]);     setBq (kwInHpR, kw[1]);
    setBq (kwOutShelfL, kw[0]); setBq (kwOutShelfR, kw[0]);
    setBq (kwOutHpL, kw[1]);    setBq (kwOutHpR, kw[1]);
}

void EqEngine::reset()
{
    for (auto& b : bands) b.reset();
    soloL.reset(); soloR.reset();
    soloCachedFreq = -1.0; soloCachedQ = -1.0; soloCachedRate = -1.0; soloCachedShape = BandShape::Bell;
    lastSoloBand = -1;
    osMainL.reset(); osMainR.reset(); osScL.reset(); osScR.reset();
    dryDelayL.fill (0.0); dryDelayR.fill (0.0);
    dryDelayWrite = 0;

    kwInShelfL.reset(); kwInShelfR.reset(); kwInHpL.reset(); kwInHpR.reset();
    kwOutShelfL.reset(); kwOutShelfR.reset(); kwOutHpL.reset(); kwOutHpR.reset();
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
        bands[i].wasActive = target.bands[i].active && ! target.bands[i].bypass;
        bands[i].sBandMix = bands[i].wasActive ? 1.0 : 0.0;
    }
}

void EqEngine::setParams (const EqParams& p, bool snap)
{
    target = p;
    target.inputGainDb  = (float) clampd (p.inputGainDb, -24.0, 24.0);
    target.outputGainDb = (float) clampd (p.outputGainDb, -24.0, 24.0);
    target.gainScale    = (float) clampd (p.gainScale, 0.0, 2.0);
    target.soloBand     = (p.soloBand >= 0 && p.soloBand < kMaxBands) ? p.soloBand : -1;

    for (auto& b : target.bands)
    {
        b.freqHz      = (float) clampd (b.freqHz, 20.0, 20000.0);
        b.gainDb      = (float) clampd (b.gainDb, -24.0, 24.0);
        b.q           = (float) clampd (b.q, 0.1, 18.0);
        b.slopeIdx    = std::clamp (b.slopeIdx, 0, 5);
        b.dynRangeDb  = (float) clampd (b.dynRangeDb, -24.0, 24.0);
        b.dynThreshDb = (float) clampd (b.dynThreshDb, -60.0, 0.0);
    }

    if (target.phaseMode != lastPhaseMode)
    {
        lastPhaseMode = target.phaseMode;
        osMainL.reset(); osMainR.reset(); osScL.reset(); osScR.reset();
        dryDelayL.fill (0.0); dryDelayR.fill (0.0);
        dryDelayWrite = 0;
        for (auto& b : bands) b.cachedRate = -1.0;
    }

    if (snap)
    {
        reset();
    }
}

int EqEngine::latencySamples() const
{
    return target.phaseMode == PhaseMode::NaturalPhase ? HalfbandStage2x::kLatencySamples : 0;
}

void EqEngine::updateBandFilter (BandState& bs, const BandParams& bp, double effectiveGainDb, double rate)
{
    const bool shapeOrSlopeChanged = (bp.shape != bs.cachedShape) || (bp.slopeIdx != bs.cachedSlope) || (std::fabs (rate - bs.cachedRate) > 1.0);
    const bool detChanged = shapeOrSlopeChanged
                         || std::fabs (bs.sFreq - bs.cachedFreq) > 0.0005 * bs.sFreq
                         || std::fabs (bs.sQ - bs.cachedQ) > 0.001;
    const bool paramChanged = detChanged || std::fabs (effectiveGainDb - bs.cachedGain) > 0.005;
    if (! paramChanged)
        return;

    if (shapeOrSlopeChanged)
    {
        for (auto& s : bs.secL) s.reset();
        for (auto& s : bs.secR) s.reset();
        bs.poleL.reset();
        bs.poleR.reset();
    }

    bs.cachedFreq  = bs.sFreq;
    bs.cachedGain  = effectiveGainDb;
    bs.cachedQ     = bs.sQ;
    bs.cachedRate  = rate;
    bs.cachedShape = bp.shape;
    bs.cachedSlope = bp.slopeIdx;

    // Update dynamic detector filter & frequency-adaptive ballistics only when freq/Q/shape/rate changed
    if (detChanged)
    {
        const double detQ = bp.shape == BandShape::Bell ? clampd (bs.sQ * 0.85, 0.5, 6.0) : 0.70710678;
        const BandShape detShape = (bp.shape == BandShape::LowShelf || bp.shape == BandShape::LowCut) ? BandShape::HighCut
                                 : (bp.shape == BandShape::HighShelf || bp.shape == BandShape::HighCut) ? BandShape::LowCut
                                 : BandShape::BandPass;
        double dg, dk, dm0, dm1, dm2;
        designSvfSection (detShape, bs.sFreq, 0.0, detQ, rate, dg, dk, dm0, dm1, dm2);
        bs.detL.setCoeffs (dg, dk, dm0, dm1, dm2);
        bs.detR.setCoeffs (dg, dk, dm0, dm1, dm2);

        // Faster ballistics at high frequencies (de-ess/harshness), smoother at bass (no low-end distortion).
        const double logNorm = clampd ((std::log2 (std::max (20.0, bs.sFreq)) - std::log2 (60.0)) / 7.5, 0.0, 1.0);
        const double attMs = 22.0 - 18.0 * logNorm;  // 22 ms @ 60 Hz -> 4 ms @ 10 kHz
        const double relMs = 190.0 - 130.0 * logNorm; // 190 ms @ 60 Hz -> 60 ms @ 10 kHz
        bs.attCoeff = std::exp (-1.0 / std::max (1.0, 0.001 * attMs * rate));
        bs.relCoeff = std::exp (-1.0 / std::max (1.0, 0.001 * relMs * rate));
    }

    if (bp.shape == BandShape::LowCut || bp.shape == BandShape::HighCut)
    {
        const bool isHp = (bp.shape == BandShape::LowCut);
        const int order = bp.slopeIdx == 0 ? 1 : (bp.slopeIdx == 1 ? 2 : (bp.slopeIdx == 2 ? 3
                        : (bp.slopeIdx == 3 ? 4 : (bp.slopeIdx == 4 ? 6 : 8))));
        bs.useOnePole = (order % 2 == 1);
        bs.numSvf = order / 2;
        if (bs.useOnePole)
        {
            bs.poleL.set (bs.sFreq, rate, isHp);
            bs.poleR.set (bs.sFreq, rate, isHp);
        }
        // User Q scales the sharpest section slightly (0.7071 = pure Butterworth default at Q=0.71).
        const double qScale = clampd (bs.sQ / 0.70710678, 0.4, 8.0);
        for (int s = 0; s < bs.numSvf; ++s)
        {
            const double secQ = butterworthQ (s, bs.numSvf, bs.useOnePole) * (s == bs.numSvf - 1 ? qScale : 1.0);
            double g, k, m0, m1, m2;
            designSvfSection (bp.shape, bs.sFreq, 0.0, secQ, rate, g, k, m0, m1, m2);
            bs.secL[s].setCoeffs (g, k, m0, m1, m2);
            bs.secR[s].setCoeffs (g, k, m0, m1, m2);
        }
    }
    else if (bp.shape == BandShape::TiltShelf)
    {
        bs.useOnePole = false;
        bs.numSvf = 2;
        const double halfG = 0.5 * effectiveGainDb; // positive gain tilts bright (+highs, -lows)
        const double shelfQ = clampd (bs.sQ * 0.5, 0.25, 1.5);
        double g, k, m0, m1, m2;
        designSvfSection (BandShape::LowShelf, bs.sFreq, -halfG, shelfQ, rate, g, k, m0, m1, m2);
        bs.secL[0].setCoeffs (g, k, m0, m1, m2);
        bs.secR[0].setCoeffs (g, k, m0, m1, m2);
        designSvfSection (BandShape::HighShelf, bs.sFreq, halfG, shelfQ, rate, g, k, m0, m1, m2);
        bs.secL[1].setCoeffs (g, k, m0, m1, m2);
        bs.secR[1].setCoeffs (g, k, m0, m1, m2);
    }
    else
    {
        bs.useOnePole = false;
        bs.numSvf = 1;
        double g, k, m0, m1, m2;
        designSvfSection (bp.shape, bs.sFreq, effectiveGainDb, bs.sQ, rate, g, k, m0, m1, m2);
        bs.secL[0].setCoeffs (g, k, m0, m1, m2);
        bs.secR[0].setCoeffs (g, k, m0, m1, m2);
    }
}

void EqEngine::processBandsAtRate (double& l, double& r, double scL, double scR, double rate,
                                   bool hasExtSc, double dynSmooth, double autoBaseAlpha)
{
    const double invSign = target.invert ? -1.0 : 1.0;

    auto runBand = [&] (int idx, double& chA, double& chB, double detA, double detB, bool procA, bool procB) {
        const auto& bp = target.bands[(std::size_t) idx];
        auto& bs = bands[(std::size_t) idx];

        // Dynamic detector (only when shape uses gain and dynRange is non-trivial)
        double dynDelta = 0.0;
        if (shapeUsesGain (bp.shape) && std::fabs (bs.sDynRange) > 0.02)
        {
            const double d0 = procA ? bs.detL.process (detA) : 0.0;
            const double d1 = procB ? bs.detR.process (detB) : 0.0;
            const double instSq = (procA && procB) ? 0.5 * (d0 * d0 + d1 * d1) : (procA ? d0 * d0 : d1 * d1);
            const double c = instSq > bs.envSq ? bs.attCoeff : bs.relCoeff;
            bs.envSq = c * bs.envSq + (1.0 - c) * instSq;

            if (instSq > 1.0e-7) // gate slow baseline on audible audio (~ -70 dBFS)
                bs.autoBaseSq = autoBaseAlpha * bs.autoBaseSq + (1.0 - autoBaseAlpha) * instSq;

            const double levelDb = 10.0 * std::log10 (std::max (bs.envSq, 1.0e-12));
            const double threshDb = bp.dynAuto
                ? clampd (10.0 * std::log10 (std::max (bs.autoBaseSq, 1.0e-12)) - 2.0, -54.0, -4.0)
                : (double) bp.dynThreshDb;

            // Smooth 6 dB soft knee into dynamic range
            const double over = levelDb - threshDb;
            double amount = 0.0;
            if (over > -3.0)
            {
                const double x = over < 3.0 ? (over + 3.0) * (over + 3.0) / 12.0 : over;
                amount = clampd (x / 12.0, 0.0, 1.0); // reaches full range at +12 dB above threshold
            }
            const double targetDyn = bs.sDynRange * amount * sGainScale * invSign;
            bs.dynGainDb = dynSmooth * bs.dynGainDb + (1.0 - dynSmooth) * targetDyn;
            dynDelta = bs.dynGainDb;
        }
        else
        {
            bs.dynGainDb = 0.0;
        }

        const double staticGain = shapeUsesGain (bp.shape) ? (bs.sGain * sGainScale * invSign) : 0.0;
        const double effGain = clampd (staticGain + dynDelta, -30.0, 30.0);
        updateBandFilter (bs, bp, effGain, rate);

        const double mix = bs.sBandMix;
        if (procA)
        {
            double wet = chA;
            if (bs.useOnePole) wet = bs.poleL.process (wet);
            for (int s = 0; s < bs.numSvf; ++s) wet = bs.secL[s].process (wet);
            chA = mix >= 0.9999 ? wet : ((1.0 - mix) * chA + mix * wet);
        }
        if (procB)
        {
            double wet = chB;
            if (bs.useOnePole) wet = bs.poleR.process (wet);
            for (int s = 0; s < bs.numSvf; ++s) wet = bs.secR[s].process (wet);
            chB = mix >= 0.9999 ? wet : ((1.0 - mix) * chB + mix * wet);
        }
    };

    // Pass 1: Stereo / Left / Right bands
    bool anyMs = false;
    for (int i = 0; i < kMaxBands; ++i)
    {
        const auto& bp = target.bands[(std::size_t) i];
        auto& bs = bands[(std::size_t) i];
        const bool wantOn = bp.active && ! bp.bypass;
        if (! wantOn && bs.sBandMix <= 1.0e-4)
        {
            if (bs.wasActive) { bs.reset(); bs.wasActive = false; }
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
            if ((! bp.active || bp.bypass) && bs.sBandMix <= 1.0e-4) continue;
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

BlockMeters EqEngine::process (float* left, float* right, std::size_t numSamples,
                               const float* extScLeft, const float* extScRight)
{
    BlockMeters meters {};
    if (numSamples == 0)
        return meters;

    const double c = paramSmoothCoeff;
    const double oneMinusC = 1.0 - c;
    const double targetActive = target.bypass ? 0.0 : 1.0;
    const bool naturalPhase = (target.phaseMode == PhaseMode::NaturalPhase);
    const double eqRate = naturalPhase ? (2.0 * sr) : sr;
    const int delaySamp = latencySamples();

    const double dynSmooth = std::exp (-1.0 / std::max (1.0, 0.0026 * eqRate));
    const double autoBaseAlpha = std::exp (-1.0 / std::max (1.0, 2.5 * eqRate));
    const double lufsAlpha = std::exp (-1.0 / (0.90 * sr));
    const double autoSmooth = std::exp (-1.0 / (0.35 * sr));

    // Reset BS.1770-4 history once when Auto-Gain is disabled so re-enabling starts fresh
    if (! target.autoGain && autoGainWasOn)
    {
        autoGainWasOn = false;
        lufsSeeded = false;
        lufsInPower = 1.0e-6;
        lufsOutPower = 1.0e-6;
        kwInShelfL.reset(); kwInShelfR.reset(); kwInHpL.reset(); kwInHpR.reset();
        kwOutShelfL.reset(); kwOutShelfR.reset(); kwOutHpL.reset(); kwOutHpR.reset();
    }
    else if (target.autoGain)
    {
        autoGainWasOn = true;
    }

    // Prepare Band Solo audition filter if active
    const int soloIdx = (target.soloBand >= 0 && target.bands[(std::size_t) target.soloBand].active) ? target.soloBand : -1;
    if (soloIdx != lastSoloBand)
    {
        soloL.reset(); soloR.reset();
        soloCachedFreq = -1.0;
        lastSoloBand = soloIdx;
    }
    if (soloIdx >= 0)
    {
        const auto& sb = target.bands[(std::size_t) soloIdx];
        const double sf = sb.freqHz;
        const double sq = (sb.shape == BandShape::LowCut || sb.shape == BandShape::HighCut) ? 0.70710678 : clampd (sb.q, 0.7, 12.0);
        const BandShape sh = sb.shape == BandShape::LowCut ? BandShape::HighCut
                           : sb.shape == BandShape::HighCut ? BandShape::LowCut
                           : BandShape::BandPass;
        if (sh != soloCachedShape || std::fabs (sf - soloCachedFreq) > 0.001 * sf
            || std::fabs (sq - soloCachedQ) > 0.01 || std::fabs (sr - soloCachedRate) > 1.0)
        {
            soloCachedFreq = sf; soloCachedQ = sq; soloCachedRate = sr; soloCachedShape = sh;
            double g, k, m0, m1, m2;
            designSvfSection (sh, sf, 0.0, sq, sr, g, k, m0, m1, m2);
            soloL.setCoeffs (g, k, m0, m1, m2);
            soloR.setCoeffs (g, k, m0, m1, m2);
        }
    }

    double inPeak = 0.0, outPeak = 0.0;
    std::array<double, kMaxBands> peakDyn {};

    for (std::size_t i = 0; i < numSamples; ++i)
    {
        sInputGainDb  = c * sInputGainDb  + oneMinusC * target.inputGainDb;
        sOutputGainDb = c * sOutputGainDb + oneMinusC * target.outputGainDb;
        sGainScale    = c * sGainScale    + oneMinusC * target.gainScale;
        sBypassMix    = c * sBypassMix    + oneMinusC * targetActive;

        for (int b = 0; b < kMaxBands; ++b)
        {
            const auto& bp = target.bands[(std::size_t) b];
            auto& bs = bands[(std::size_t) b];
            const double targetMix = (bp.active && ! bp.bypass) ? 1.0 : 0.0;
            bs.sBandMix = c * bs.sBandMix + oneMinusC * targetMix;
            if (! bp.active && bs.sBandMix <= 1.0e-4)
            {
                // Keep inactive band snapped at target freq/Q so activation never chirps
                bs.sFreq = bp.freqHz;
                bs.sQ = bp.q;
                bs.sGain = 0.0;
                bs.sDynRange = 0.0;
                continue;
            }
            bs.sFreq     = c * bs.sFreq     + oneMinusC * bp.freqHz;
            bs.sGain     = c * bs.sGain     + oneMinusC * bp.gainDb;
            bs.sQ        = c * bs.sQ        + oneMinusC * bp.q;
            bs.sDynRange = c * bs.sDynRange + oneMinusC * bp.dynRangeDb;
        }

        const double rawL = std::isfinite (left[i]) ? (double) left[i] : 0.0;
        const double rawR = right != nullptr ? (std::isfinite (right[i]) ? (double) right[i] : 0.0) : rawL;
        const double inGainLin = std::fabs (sInputGainDb) < 1.0e-4 ? 1.0 : dbToLin (sInputGainDb);
        const double inL = rawL * inGainLin;
        const double inR = rawR * inGainLin;
        inPeak = std::max (inPeak, right != nullptr ? std::max (std::fabs (inL), std::fabs (inR)) : std::fabs (inL));

        const bool hasExtSc = (extScLeft != nullptr);
        const double scL = hasExtSc ? (std::isfinite (extScLeft[i]) ? (double) extScLeft[i] : 0.0) : inL;
        const double scR = hasExtSc ? (extScRight != nullptr ? (std::isfinite (extScRight[i]) ? (double) extScRight[i] : 0.0) : scL) : inR;

        // Delay raw input to match Natural Phase latency so Bypass is unity and Delta nulls cleanly.
        double alignedRawL = rawL, alignedRawR = rawR;
        if (delaySamp > 0)
        {
            dryDelayL[(std::size_t) dryDelayWrite] = rawL;
            dryDelayR[(std::size_t) dryDelayWrite] = rawR;
            const int rPos = (dryDelayWrite - delaySamp) & 63;
            alignedRawL = dryDelayL[(std::size_t) rPos];
            alignedRawR = dryDelayR[(std::size_t) rPos];
            dryDelayWrite = (dryDelayWrite + 1) & 63;
        }
        const double alignedInL = alignedRawL * inGainLin;
        const double alignedInR = alignedRawR * inGainLin;

        double eqL = inL, eqR = inR;
        if (! naturalPhase)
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

        // Track peak live dynamic offset for UI visualization
        for (int b = 0; b < kMaxBands; ++b)
        {
            const double d = bands[(std::size_t) b].dynGainDb;
            if (std::fabs (d) > std::fabs (peakDyn[(std::size_t) b]))
                peakDyn[(std::size_t) b] = d;
        }

        // Closed-loop BS.1770-4 Auto-Gain (frozen during Solo / Delta / Sidechain monitoring)
        if (soloIdx < 0 && target.listen == ListenMode::Output && target.autoGain && ! target.bypass)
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
                if (! lufsSeeded)
                {
                    lufsInPower = pIn;
                    lufsOutPower = std::max (pOut, 1.0e-9);
                    lufsSeeded = true;
                }
                else
                {
                    lufsInPower  = lufsAlpha * lufsInPower  + (1.0 - lufsAlpha) * pIn;
                    lufsOutPower = lufsAlpha * lufsOutPower + (1.0 - lufsAlpha) * std::max (pOut, 1.0e-9);
                }
                const double desired = clampd (10.0 * std::log10 ((lufsInPower + 1.0e-9) / (lufsOutPower + 1.0e-9)), -12.0, 12.0);
                autoGainDb = autoSmooth * autoGainDb + (1.0 - autoSmooth) * desired;
            }
        }
        else if (! target.autoGain)
        {
            autoGainDb = autoSmooth * autoGainDb;
            if (std::fabs (autoGainDb) < 1.0e-4) autoGainDb = 0.0;
        }

        double finalL = 0.0, finalR = 0.0;
        if (soloIdx >= 0)
        {
            const auto st = target.bands[(std::size_t) soloIdx].stereo;
            double sInL = alignedInL, sInR = alignedInR;
            if (st == BandStereo::Mid)       { const double m = 0.5 * (sInL + sInR); sInL = sInR = m; }
            else if (st == BandStereo::Side) { const double s = 0.5 * (sInL - sInR); sInL = s; sInR = -s; }
            else if (st == BandStereo::Left)  sInR = sInL;
            else if (st == BandStereo::Right) sInL = sInR;
            finalL = soloL.process (sInL);
            finalR = soloR.process (sInR);
        }
        else if (target.listen == ListenMode::Delta)
        {
            finalL = sBypassMix * (eqL - alignedInL);
            finalR = sBypassMix * (eqR - alignedInR);
        }
        else if (target.listen == ListenMode::Sidechain)
        {
            finalL = scL;
            finalR = scR;
        }
        else
        {
            // Smoothly include decaying autoGainDb even right after Auto-Gain is switched off (no click)
            const double totalOutDb = sOutputGainDb + autoGainDb;
            const double outLin = std::fabs (totalOutDb) < 1.0e-4 ? 1.0 : dbToLin (totalOutDb);
            finalL = (1.0 - sBypassMix) * alignedRawL + sBypassMix * (eqL * outLin);
            finalR = (1.0 - sBypassMix) * alignedRawR + sBypassMix * (eqR * outLin);
        }

        left[i] = (float) finalL;
        if (right != nullptr)
            right[i] = (float) finalR;

        outPeak = std::max (outPeak, right != nullptr ? std::max (std::fabs (finalL), std::fabs (finalR)) : std::fabs (finalL));
    }

    meters.inputPeakDb = linToDb (inPeak);
    meters.outputPeakDb = linToDb (outPeak);
    meters.autoGainDb = (float) autoGainDb;
    for (int b = 0; b < kMaxBands; ++b)
        meters.bandDynDb[(std::size_t) b] = (float) peakDyn[(std::size_t) b];
    return meters;
}

float EqEngine::bandResponseDb (const BandParams& b, float dynOffsetDb, float gainScale, bool invert,
                                double freqHz, double sampleRate, PhaseMode phaseMode)
{
    if (! b.active || b.bypass)
        return 0.0f;

    const double rate = phaseMode == PhaseMode::NaturalPhase ? (2.0 * std::max (8000.0, sampleRate)) : std::max (8000.0, sampleRate);
    const double invSign = invert ? -1.0 : 1.0;
    const double effGain = shapeUsesGain (b.shape)
        ? clampd (((double) b.gainDb * (double) gainScale * invSign) + (double) dynOffsetDb, -30.0, 30.0)
        : 0.0;

    double magSq = 1.0;
    if (b.shape == BandShape::LowCut || b.shape == BandShape::HighCut)
    {
        const bool isHp = (b.shape == BandShape::LowCut);
        const int order = b.slopeIdx == 0 ? 1 : (b.slopeIdx == 1 ? 2 : (b.slopeIdx == 2 ? 3
                        : (b.slopeIdx == 3 ? 4 : (b.slopeIdx == 4 ? 6 : 8))));
        const bool hasPole = (order % 2 == 1);
        const int nSvf = order / 2;
        if (hasPole)
            magSq *= onePoleMagSq (b.freqHz, freqHz, rate, isHp);
        const double qScale = clampd ((double) b.q / 0.70710678, 0.4, 8.0);
        for (int s = 0; s < nSvf; ++s)
        {
            const double secQ = butterworthQ (s, nSvf, hasPole) * (s == nSvf - 1 ? qScale : 1.0);
            double g, k, m0, m1, m2;
            designSvfSection (b.shape, b.freqHz, 0.0, secQ, rate, g, k, m0, m1, m2);
            magSq *= svfSectionMagSq (g, k, m0, m1, m2, freqHz, rate);
        }
    }
    else if (b.shape == BandShape::TiltShelf)
    {
        const double halfG = 0.5 * effGain;
        const double shelfQ = clampd ((double) b.q * 0.5, 0.25, 1.5);
        double g, k, m0, m1, m2;
        designSvfSection (BandShape::LowShelf, b.freqHz, -halfG, shelfQ, rate, g, k, m0, m1, m2);
        magSq *= svfSectionMagSq (g, k, m0, m1, m2, freqHz, rate);
        designSvfSection (BandShape::HighShelf, b.freqHz, halfG, shelfQ, rate, g, k, m0, m1, m2);
        magSq *= svfSectionMagSq (g, k, m0, m1, m2, freqHz, rate);
    }
    else
    {
        double g, k, m0, m1, m2;
        designSvfSection (b.shape, b.freqHz, effGain, b.q, rate, g, k, m0, m1, m2);
        magSq *= svfSectionMagSq (g, k, m0, m1, m2, freqHz, rate);
    }

    return (float) (10.0 * std::log10 (std::max (magSq, 1.0e-12)));
}

float EqEngine::totalResponseDb (const EqParams& p, const std::array<float, kMaxBands>& dynOffsets,
                                 double freqHz, double sampleRate)
{
    double sumDb = 0.0;
    for (int i = 0; i < kMaxBands; ++i)
        sumDb += bandResponseDb (p.bands[(std::size_t) i], dynOffsets[(std::size_t) i],
                                 p.gainScale, p.invert, freqHz, sampleRate, p.phaseMode);
    return (float) sumDb;
}
} // namespace justeq
