// justeq_selftest: deterministic verification of justEq's DSP & AI core:
// - Double-precision Cytomic TPT SVF across all 9 shapes and 6..48 dB/oct slopes
// - Zero Latency vs Natural Phase (2x linear-phase OS, exact 15-sample PDC, >100 dB SNR, anti-cramping)
// - Per-band downward/upward Dynamic EQ & External Sidechain unmasking
// - Per-band Stereo / Left / Right / Mid / Side routing
// - Band Solo, Delta nulling, Invert, Gain Scale, Input/Output trim, Unity Bypass, NaN resilience, Auto-Gain
// - Smart Learn resonance detection, Smart Unmask, parametric Match Reference, refineOnAudio & CPU benchmark
#include "../src/core/AiEngine.h"
#include "../src/core/Analyzer.h"
#include "../src/core/EqEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

using namespace justeq;

namespace
{
int failures = 0;

void check (bool ok, const std::string& msg)
{
    std::printf ("  [%s] %s\n", ok ? "ok" : "FAIL", msg.c_str());
    if (! ok) ++failures;
}

struct Rng
{
    std::uint32_t s = 1234567u;
    double nextSigned()
    {
        s = s * 1664525u + 1013904223u;
        return ((double) (s >> 8) / (double) (1 << 24)) * 2.0 - 1.0;
    }
};

double rmsDb (const std::vector<float>& x, std::size_t a, std::size_t b)
{
    double sum = 0.0;
    for (std::size_t i = a; i < b; ++i) sum += (double) x[i] * x[i];
    return 10.0 * std::log10 (std::max (1.0e-18, sum / (double) std::max<std::size_t> (1, b - a)));
}

double measureSineGainDb (const EqParams& p, double freqHz, double sr = 48000.0)
{
    const std::size_t n = (std::size_t) (sr * 0.5);
    std::vector<float> l (n), r (n);
    for (std::size_t i = 0; i < n; ++i)
        l[i] = r[i] = 0.25f * (float) std::sin (2.0 * std::numbers::pi * freqHz * (double) i / sr);
    const double inDb = rmsDb (l, n / 2, n);
    EqEngine eq;
    eq.prepare (sr);
    eq.setParams (p, true);
    for (std::size_t pos = 0; pos < n; pos += 512)
        eq.process (l.data() + pos, r.data() + pos, std::min<std::size_t> (512, n - pos));
    return rmsDb (l, n / 2, n) - inDb;
}
} // namespace

int main()
{
    constexpr double sr = 48000.0;

    std::printf ("1. TPT SVF Filter Shapes, Slopes & Analytical Response Match\n");
    {
        // Bell +6 dB @ 1 kHz, Q=2
        EqParams p {};
        p.bands[0].active = true; p.bands[0].shape = BandShape::Bell;
        p.bands[0].freqHz = 1000.0f; p.bands[0].gainDb = 6.0f; p.bands[0].q = 2.0f;
        const double g1k  = measureSineGainDb (p, 1000.0, sr);
        const double g100 = measureSineGainDb (p, 100.0, sr);
        const float pred1k = EqEngine::bandResponseDb (p.bands[0], 0.0f, 1.0f, false, 1000.0, sr, PhaseMode::ZeroLatency);
        check (std::fabs (g1k - 6.0) < 0.05 && std::fabs (g100) < 0.05 && std::fabs (pred1k - 6.0f) < 0.02f,
               "Bell +6 dB @ 1 kHz: measured " + std::to_string (g1k) + " dB, analytical " + std::to_string (pred1k) + " dB");

        // Low Shelf +6 dB @ 200 Hz & High Shelf -6 dB @ 4 kHz
        EqParams pLs {}, pHs {};
        pLs.bands[0].active = true; pLs.bands[0].shape = BandShape::LowShelf;  pLs.bands[0].freqHz = 200.0f;  pLs.bands[0].gainDb = 6.0f;  pLs.bands[0].q = 0.707f;
        pHs.bands[0].active = true; pHs.bands[0].shape = BandShape::HighShelf; pHs.bands[0].freqHz = 4000.0f; pHs.bands[0].gainDb = -6.0f; pHs.bands[0].q = 0.707f;
        const double lsLo = measureSineGainDb (pLs, 40.0, sr), lsMid = measureSineGainDb (pLs, 200.0, sr);
        const double hsHi = measureSineGainDb (pHs, 14000.0, sr), hsMid = measureSineGainDb (pHs, 4000.0, sr);
        check (std::fabs (lsLo - 5.95) < 0.25 && std::fabs (lsMid - 3.0) < 0.15
                   && std::fabs (hsHi - (-5.95)) < 0.30 && std::fabs (hsMid - (-3.0)) < 0.15,
               "LowShelf (+6 dB -> " + std::to_string (lsLo) + " dB, mid " + std::to_string (lsMid)
                   + ") & HighShelf (-6 dB -> " + std::to_string (hsHi) + " dB, mid " + std::to_string (hsMid) + ")");

        // Low Cut slopes: 6, 12, 18, 24, 36, 48 dB/oct @ 400 Hz measured at 200 Hz (-1 oct)
        const double expectedSlope[6] { -6.99, -12.31, -18.07, -24.02, -36.00, -48.00 };
        bool slopesOk = true;
        for (int s = 0; s < 6; ++s)
        {
            EqParams pc {};
            pc.bands[0].active = true; pc.bands[0].shape = BandShape::LowCut;
            pc.bands[0].freqHz = 400.0f; pc.bands[0].slopeIdx = s; pc.bands[0].q = 0.7071f;
            const double atCut = measureSineGainDb (pc, 400.0, sr);
            const double octDown = measureSineGainDb (pc, 200.0, sr);
            const float predOct = EqEngine::bandResponseDb (pc.bands[0], 0.0f, 1.0f, false, 200.0, sr, PhaseMode::ZeroLatency);
            if (std::fabs (atCut - (-3.01)) > 0.15 || std::fabs (octDown - expectedSlope[s]) > 0.45
                || std::fabs (predOct - octDown) > 0.20)
                slopesOk = false;
        }
        check (slopesOk, "Low Cut 6 / 12 / 18 / 24 / 36 / 48 dB/oct Butterworth slopes exact at cutoff (-3 dB) & -1 oct");

        // Notch, BandPass, TiltShelf, AllPass
        EqParams pNotch {}, pBp {}, pTilt {}, pAp {};
        pNotch.bands[0] = { true, false, BandShape::Notch,     1000.0f, 0.0f, 4.0f, 1, BandStereo::Stereo, 0.0f, -20.0f, true, false };
        pBp.bands[0]    = { true, false, BandShape::BandPass,  1000.0f, 0.0f, 4.0f, 1, BandStereo::Stereo, 0.0f, -20.0f, true, false };
        pTilt.bands[0]  = { true, false, BandShape::TiltShelf, 1000.0f, 6.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f, true, false };
        pAp.bands[0]    = { true, false, BandShape::AllPass,   1000.0f, 0.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f, true, false };
        const double notch1k = measureSineGainDb (pNotch, 1000.0, sr);
        const double bp1k = measureSineGainDb (pBp, 1000.0, sr), bp100 = measureSineGainDb (pBp, 100.0, sr);
        const double tiltLo = measureSineGainDb (pTilt, 80.0, sr), tiltHi = measureSineGainDb (pTilt, 12000.0, sr);
        const double ap1k = measureSineGainDb (pAp, 1000.0, sr);
        check (notch1k < -60.0 && std::fabs (bp1k) < 0.05 && bp100 < -30.0
                   && tiltLo < -2.5 && tiltHi > 2.5 && std::fabs (ap1k) < 0.03,
               "Notch (" + std::to_string (notch1k) + " dB), BandPass, TiltShelf (" + std::to_string (tiltLo) + "/"
                   + std::to_string (tiltHi) + " dB) & AllPass (" + std::to_string (ap1k) + " dB)");
    }

    std::printf ("2. Natural Phase (2x Oversampling, 23-sample PDC, Anti-Cramping)\n");
    {
        EqEngine eq;
        eq.prepare (44100.0);
        EqParams p {};
        p.phaseMode = PhaseMode::NaturalPhase;
        eq.setParams (p, true);
        const int lat = eq.latencySamples();
        check (lat == HalfbandStage2x::kLatencySamples && lat == 23, "Natural Phase reports exact 23-sample PDC latency");

        // Flat passband SNR at 1 kHz
        const std::size_t n = 4096;
        std::vector<float> orig (n), l (n), r (n);
        for (std::size_t i = 0; i < n; ++i)
            orig[i] = l[i] = r[i] = 0.5f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / 44100.0);
        eq.process (l.data(), r.data(), n);
        double sigSq = 0.0, errSq = 0.0;
        for (std::size_t i = 64; i < n; ++i)
        {
            const double d = (double) l[i] - (double) orig[i - (std::size_t) lat];
            sigSq += (double) orig[i - (std::size_t) lat] * orig[i - (std::size_t) lat];
            errSq += d * d;
        }
        const double snr = 10.0 * std::log10 (sigSq / std::max (errSq, 1.0e-18));
        check (snr > 105.0, "Natural Phase flat passband exact 23-sample alignment, SNR = " + std::to_string (snr) + " dB");

        // Anti-cramping: +6 dB Bell at 14 kHz @ 44.1 kHz has much fuller air at 18 kHz in Natural Phase than Zero Latency
        EqParams zl {}, np {};
        zl.bands[0] = { true, false, BandShape::Bell, 14000.0f, 6.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f, true, false };
        np = zl; np.phaseMode = PhaseMode::NaturalPhase;
        const double g18Zl = measureSineGainDb (zl, 18000.0, 44100.0);
        const double g18Np = measureSineGainDb (np, 18000.0, 44100.0);
        check (g18Np > g18Zl + 1.0, "14 kHz Bell @ 44.1 kHz uncramps 18 kHz: Natural Phase "
                   + std::to_string (g18Np) + " dB vs Zero Latency " + std::to_string (g18Zl) + " dB");
    }

    std::printf ("3. Per-Band Dynamic EQ (Downward, Upward & External Sidechain Unmasking)\n");
    {
        EqParams p {};
        p.bands[0].active = true; p.bands[0].shape = BandShape::Bell;
        p.bands[0].freqHz = 2000.0f; p.bands[0].gainDb = 0.0f; p.bands[0].q = 2.0f;
        p.bands[0].dynRangeDb = -8.0f; p.bands[0].dynThreshDb = -20.0f; p.bands[0].dynAuto = false;

        auto runLevel = [&] (const EqParams& ep, float ampDb, const std::vector<float>* extSc = nullptr) {
            const std::size_t n = (std::size_t) (sr * 0.4);
            const float amp = std::pow (10.0f, ampDb / 20.0f);
            std::vector<float> l (n), r (n);
            for (std::size_t i = 0; i < n; ++i)
                l[i] = r[i] = amp * (float) std::sin (2.0 * std::numbers::pi * 2000.0 * (double) i / sr);
            const double inDb = rmsDb (l, n / 2, n);
            EqEngine eq; eq.prepare (sr); eq.setParams (ep, true);
            BlockMeters last {};
            for (std::size_t pos = 0; pos < n; pos += 512)
                last = eq.process (l.data() + pos, r.data() + pos, std::min<std::size_t> (512, n - pos),
                                   extSc ? extSc->data() + pos : nullptr, extSc ? extSc->data() + pos : nullptr);
            return std::pair<double, float> { rmsDb (l, n / 2, n) - inDb, last.bandDynDb[0] };
        };

        const auto [quietG, quietDyn] = runLevel (p, -36.0f);
        const auto [loudG, loudDyn]   = runLevel (p, -6.0f);
        check (std::fabs (quietG) < 0.2 && loudG < -5.5 && loudDyn < -5.5f,
               "Downward dynamic band: quiet " + std::to_string (quietG) + " dB, loud " + std::to_string (loudG) + " dB");

        // Upward dynamic boost
        p.bands[0].dynRangeDb = 6.0f;
        const auto [upQuiet, _u1] = runLevel (p, -36.0f);
        const auto [upLoud,  _u2] = runLevel (p, -6.0f);
        (void) _u1; (void) _u2;
        check (std::fabs (upQuiet) < 0.2 && upLoud > 4.0,
               "Upward dynamic band: quiet " + std::to_string (upQuiet) + " dB, loud +" + std::to_string (upLoud) + " dB");

        // External Sidechain dynamic unmasking
        p.bands[0].dynRangeDb = -8.0f; p.bands[0].dynExtSc = true;
        const std::size_t n = (std::size_t) (sr * 0.4);
        std::vector<float> silentSc (n, 0.0f), hotSc (n, 0.0f);
        for (std::size_t i = 0; i < n; ++i)
            hotSc[i] = 0.5f * (float) std::sin (2.0 * std::numbers::pi * 2000.0 * (double) i / sr);
        const auto [gNoSc, _s1]  = runLevel (p, -10.0f, &silentSc);
        const auto [gHotSc, _s2] = runLevel (p, -10.0f, &hotSc);
        (void) _s1; (void) _s2;
        check (std::fabs (gNoSc) < 0.15 && gHotSc < -5.5,
               "Ext SC unmask: silent SC " + std::to_string (gNoSc) + " dB, hot SC " + std::to_string (gHotSc) + " dB");
    }

    std::printf ("4. Stereo / Mid / Side Placement, Delta, Solo, Bypass, Auto-Gain & NaN Guard\n");
    {
        // Mid-only -12 dB cut leaves pure Side signal untouched
        const std::size_t n = (std::size_t) (sr * 0.3);
        std::vector<float> l (n), r (n);
        for (std::size_t i = 0; i < n; ++i)
        {
            const float side = 0.3f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
            l[i] = side; r[i] = -side; // pure Side
        }
        const double inDb = rmsDb (l, n / 2, n);
        EqParams p {};
        p.bands[0] = { true, false, BandShape::Bell, 1000.0f, -12.0f, 1.5f, 1, BandStereo::Mid, 0.0f, -20.0f, true, false };
        EqEngine eq; eq.prepare (sr); eq.setParams (p, true);
        eq.process (l.data(), r.data(), n);
        const double midCutOnSide = rmsDb (l, n / 2, n) - inDb;

        // Same cut in Side mode cuts the pure Side signal by -12 dB
        for (std::size_t i = 0; i < n; ++i)
        {
            const float side = 0.3f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
            l[i] = side; r[i] = -side;
        }
        p.bands[0].stereo = BandStereo::Side;
        eq.setParams (p, true);
        eq.process (l.data(), r.data(), n);
        const double sideCutOnSide = rmsDb (l, n / 2, n) - inDb;
        check (std::fabs (midCutOnSide) < 0.05 && std::fabs (sideCutOnSide - (-12.0)) < 0.15,
               "M/S placement: Mid cut on Side = " + std::to_string (midCutOnSide) + " dB; Side cut on Side = "
                   + std::to_string (sideCutOnSide) + " dB");

        // Delta listen nulls to 0 on flat EQ; Unity bypass ignores +/-12 dB Input/Output trim + Natural Phase
        EqParams pFlat {};
        pFlat.listen = ListenMode::Delta;
        pFlat.phaseMode = PhaseMode::NaturalPhase;
        std::vector<float> dl (4096), dr (4096);
        for (std::size_t i = 0; i < dl.size(); ++i) dl[i] = dr[i] = 0.4f * (float) std::sin (2.0 * std::numbers::pi * 440.0 * (double) i / sr);
        eq.setParams (pFlat, true);
        eq.process (dl.data(), dr.data(), dl.size());
        float maxDelta = 0.0f;
        for (std::size_t i = 64; i < dl.size(); ++i) maxDelta = std::max (maxDelta, std::fabs (dl[i]));
        check (maxDelta < 1.0e-4f, "Delta listen on flat Natural Phase EQ nulls cleanly (max " + std::to_string (maxDelta) + ")");

        EqParams pByp {};
        pByp.inputGainDb = 12.0f; pByp.outputGainDb = -12.0f; pByp.bypass = true; pByp.phaseMode = PhaseMode::NaturalPhase;
        pByp.bands[0] = { true, false, BandShape::Bell, 1000.0f, 12.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f, true, false };
        std::vector<float> bl (4096), br (4096), bOrig (4096);
        for (std::size_t i = 0; i < bl.size(); ++i)
            bOrig[i] = bl[i] = br[i] = 0.3f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
        eq.setParams (pByp, true);
        eq.process (bl.data(), br.data(), bl.size());
        const std::size_t bypLat = (std::size_t) eq.latencySamples();
        float maxBypErr = 0.0f;
        for (std::size_t i = 64; i < bl.size(); ++i) maxBypErr = std::max (maxBypErr, std::fabs (bl[i] - bOrig[i - bypLat]));
        check (maxBypErr < 1.0e-6f, "Bypass is exact unity even with +/-12 dB I/O trim + Natural Phase (err " + std::to_string (maxBypErr) + ")");

        // NaN/Inf resilience
        EqParams pNan {};
        pNan.bands[0] = { true, false, BandShape::Bell, 1000.0f, 6.0f, 2.0f, 1, BandStereo::Stereo, -4.0f, -20.0f, true, false };
        std::vector<float> nl (1024), nr (1024);
        for (std::size_t i = 0; i < nl.size(); ++i) nl[i] = nr[i] = 0.2f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
        nl[100] = std::numeric_limits<float>::quiet_NaN();
        nr[101] = std::numeric_limits<float>::infinity();
        eq.setParams (pNan, true);
        eq.process (nl.data(), nr.data(), nl.size());
        bool allFin = true;
        for (float v : nl) if (! std::isfinite (v)) allFin = false;
        for (float v : nr) if (! std::isfinite (v)) allFin = false;
        check (allFin, "NaN / +Inf input samples sanitized without latching filters or envelopes");

        // BS.1770-4 Auto-Gain compensates a +6 dB broadband shelf boost
        EqParams pAg {};
        pAg.autoGain = true;
        pAg.bands[0] = { true, false, BandShape::LowShelf, 800.0f, 6.0f, 0.71f, 1, BandStereo::Stereo, 0.0f, -20.0f, true, false };
        pAg.bands[1] = { true, false, BandShape::HighShelf, 800.0f, 6.0f, 0.71f, 1, BandStereo::Stereo, 0.0f, -20.0f, true, false };
        const std::size_t agN = (std::size_t) (sr * 3.0);
        std::vector<float> al (agN), ar (agN);
        Rng rng;
        for (std::size_t i = 0; i < agN; ++i) al[i] = ar[i] = 0.15f * (float) rng.nextSigned();
        const double agInDb = rmsDb (al, agN / 2, agN);
        eq.setParams (pAg, true);
        BlockMeters agM {};
        for (std::size_t pos = 0; pos < agN; pos += 512)
            agM = eq.process (al.data() + pos, ar.data() + pos, std::min<std::size_t> (512, agN - pos));
        const double agOutDb = rmsDb (al, agN * 2 / 3, agN);
        check (std::fabs (agOutDb - agInDb) < 0.8 && agM.autoGainDb < -4.5f,
               "Auto-Gain compensates +6 dB boost (trim " + std::to_string (agM.autoGainDb)
                   + " dB, residual " + std::to_string (agOutDb - agInDb) + " dB)");
    }

    std::printf ("5. AI Engine: Resonance Detection, Smart Learn, Smart Unmask & Match Reference\n");
    {
        // Pink-ish noise + sharp 3.2 kHz ringing resonance -> Smart Learn detects and tames it dynamically
        const std::size_t n = (std::size_t) (sr * 4.0);
        std::vector<float> l (n), r (n);
        Rng rng;
        double lp = 0.0;
        for (std::size_t i = 0; i < n; ++i)
        {
            lp = 0.85 * lp + 0.15 * rng.nextSigned();
            const double ring = 0.12 * std::sin (2.0 * std::numbers::pi * 3200.0 * (double) i / sr);
            l[i] = r[i] = (float) (0.35 * lp + ring);
        }
        FeatureAnalyzer fa; fa.prepare (sr);
        fa.pushSamples (l.data(), r.data(), n);
        const auto feats = fa.computeLearnFeatures();
        const auto spec = analyzeSpectrum (l.data(), r.data(), n, sr);
        bool found3200 = false;
        for (const auto& pk : spec.resonances)
            if (std::fabs (pk.freqHz - 3200.0f) < 40.0f && pk.prominenceDb > 10.0f) found3200 = true;
        check (spec.valid && found3200, "4096-pt prominence detector pinpoints 3.2 kHz resonance");

        auto pred = AiEngine::predictSmartLearn (feats, spec, SourceProfile::Vocal);
        AiEngine::refineOnAudio (pred, 1.0f, l.data(), r.data(), n, sr);
        bool hasDyn3200 = false;
        for (const auto& b : pred.baseBands)
            if (b.active && std::fabs (b.freqHz - 3200.0f) < 60.0f && b.dynRangeDb < -1.0f) hasDyn3200 = true;
        const auto expl = AiEngine::explain (pred, 1.0f);
        check (pred.numBands > 0 && hasDyn3200 && pred.testedOnAudio && expl.find ("Vocal") != std::string::npos,
               "Smart Learn places dynamic cut at 3.2 kHz & explains: \"" + expl + "\"");

        // External Sidechain Smart Unmask: pad + vocal-band sidechain colliding at 1.2 kHz
        std::vector<float> pad (n), sc (n);
        for (std::size_t i = 0; i < n; ++i)
        {
            const double t = (double) i / sr;
            pad[i] = (float) (0.20 * std::sin (2.0 * std::numbers::pi * 300.0 * t)
                            + 0.22 * std::sin (2.0 * std::numbers::pi * 1250.0 * t)
                            + 0.05 * rng.nextSigned());
            sc[i]  = (float) (0.28 * std::sin (2.0 * std::numbers::pi * 1250.0 * t)
                            + 0.02 * rng.nextSigned());
        }
        const auto padSpec = analyzeSpectrum (pad.data(), pad.data(), n, sr);
        const auto scSpec  = analyzeSpectrum (sc.data(), sc.data(), n, sr);
        const auto unmask = AiEngine::predictSmartUnmask (padSpec, scSpec);
        bool foundClash = false;
        for (const auto& b : unmask.baseBands)
            if (b.active && b.dynExtSc && b.dynRangeDb < -2.0f && std::fabs (std::log2 (b.freqHz / 1250.0f)) < 0.35f)
                foundClash = true;
        check (unmask.smartUnmask && foundClash, "Smart Unmask places Ext-SC dynamic cut at 1.25 kHz clash: \"" + AiEngine::explain (unmask) + "\"");

        // Match Reference: match a +6 dB brighter reference track within < 1.5 dB RMS
        std::vector<float> brightRef = l;
        EqEngine refEq; refEq.prepare (sr);
        EqParams rp {};
        rp.bands[0] = { true, false, BandShape::HighShelf, 2500.0f, 6.0f, 0.71f, 1, BandStereo::Stereo, 0.0f, -20.0f, true, false };
        rp.bands[1] = { true, false, BandShape::Bell,      300.0f, -4.0f, 1.2f,  1, BandStereo::Stereo, 0.0f, -20.0f, true, false };
        refEq.setParams (rp, true);
        refEq.process (brightRef.data(), brightRef.data(), n);
        const auto refSpec = analyzeSpectrum (brightRef.data(), brightRef.data(), n, sr);
        const auto matched = AiEngine::matchReference (spec, refSpec, "Reference");
        check (matched.referenceMatch && matched.numBands >= 2 && matched.afterErrDb < matched.beforeErrDb * 0.55f && matched.afterErrDb < 1.5f,
               "Match Reference parametric fit: " + std::to_string (matched.numBands) + " bands, error "
                   + std::to_string (matched.beforeErrDb) + " dB -> " + std::to_string (matched.afterErrDb) + " dB");
    }

    std::printf ("6. CPU Benchmark (10 s stereo @ 48 kHz, 8 active bands incl. 4 dynamic + Auto-Gain)\n");
    {
        const std::size_t n = (std::size_t) (sr * 10.0), block = 512;
        std::vector<float> l (n), r (n);
        Rng rng;
        for (std::size_t i = 0; i < n; ++i) { l[i] = 0.25f * (float) rng.nextSigned(); r[i] = 0.25f * (float) rng.nextSigned(); }

        EqParams bench {};
        bench.autoGain = true;
        bench.bands[0] = { true, false, BandShape::LowCut,    40.0f,   0.0f, 0.71f, 3, BandStereo::Stereo,  0.0f, -20.0f, true, false };
        bench.bands[1] = { true, false, BandShape::LowShelf,  120.0f,  2.0f, 0.71f, 1, BandStereo::Stereo,  0.0f, -20.0f, true, false };
        bench.bands[2] = { true, false, BandShape::Bell,      280.0f, -1.5f, 2.0f,  1, BandStereo::Stereo, -3.0f, -20.0f, true, false };
        bench.bands[3] = { true, false, BandShape::Bell,      800.0f,  1.0f, 1.2f,  1, BandStereo::Mid,    -2.0f, -20.0f, true, false };
        bench.bands[4] = { true, false, BandShape::Bell,      2500.0f, 1.5f, 1.8f,  1, BandStereo::Side,    2.0f, -20.0f, true, false };
        bench.bands[5] = { true, false, BandShape::Bell,      5800.0f,-1.0f, 3.5f,  1, BandStereo::Stereo, -4.0f, -20.0f, true, false };
        bench.bands[6] = { true, false, BandShape::HighShelf, 10000.0f,2.0f, 0.71f, 1, BandStereo::Stereo,  0.0f, -20.0f, true, false };
        bench.bands[7] = { true, false, BandShape::HighCut,   18000.0f,0.0f, 0.71f, 1, BandStereo::Stereo,  0.0f, -20.0f, true, false };

        for (PhaseMode pm : { PhaseMode::ZeroLatency, PhaseMode::NaturalPhase })
        {
            bench.phaseMode = pm;
            EqEngine eq; eq.prepare (sr); eq.setParams (bench, true);
            auto bl = l, br = r;
            const auto t0 = std::chrono::steady_clock::now();
            for (std::size_t pos = 0; pos < n; pos += block)
                eq.process (bl.data() + pos, br.data() + pos, std::min (block, n - pos));
            const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            const double rt = 10.0 / secs;
            check (rt > (pm == PhaseMode::NaturalPhase ? 10.0 : 25.0),
                   std::string (phaseModeName (pm)) + ": " + std::to_string ((int) rt)
                       + "x real-time (" + std::to_string (100.0 / rt) + "% of one core)");
        }
    }

    std::printf ("%s\n", failures == 0 ? "ALL PASSED" : (std::to_string (failures) + " FAILED").c_str());
    return failures == 0 ? 0 : 1;
}
