#include "EqEngine.h"
#include "Loudness.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace justeq
{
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
    updateSoloFilter (soloIdx);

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
} // namespace justeq
