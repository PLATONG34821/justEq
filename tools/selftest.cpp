#include "AnalyzerChecks.h"
// justeq_selftest: deterministic verification of justEq's DSP & AI core:
// - Double-precision Cytomic TPT SVF across all 9 shapes and 6..48 dB/oct slopes
// - Zero Latency vs Natural Phase (2x linear-phase OS, exact 23-sample PDC, >100 dB SNR, anti-cramping)
// - Per-band downward/upward Dynamic EQ & External Sidechain unmasking
// - Per-band Stereo / Left / Right / Mid / Side routing
// - Band Solo, Delta nulling, Invert, Gain Scale, Input/Output trim, Unity Bypass, NaN resilience, Auto-Gain
// - Smart Learn resonance detection, Smart Unmask, parametric Match Reference, refineOnAudio & CPU benchmark
// - Matched (cramp-free) Zero Latency, SVF quadrature bass envelope, Analog Character, Linear Phase FIR,
//   per-band Spectral dynamics, Bark-scale masking and Levenberg-Marquardt reference fitting
#include "../src/core/AiEngine.h"
#include "../src/core/Analyzer.h"
#include "../src/core/CurveModel.h"
#include "../src/core/EqEngine.h"
#include "../src/core/TargetCurves.h"

#include "Check.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numbers>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

using namespace justeq;

namespace
{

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
    for (std::size_t i = a; i < b; ++i)
        sum += (double) x[i] * x[i];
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

// Amplitude of `freqHz` in x[a..b) (Goertzel-style single-bin DFT).
double toneAmp (const std::vector<float>& x, std::size_t a, std::size_t b, double freqHz, double sr)
{
    double re = 0.0, im = 0.0;
    for (std::size_t i = a; i < b; ++i)
    {
        const double ph = 2.0 * std::numbers::pi * freqHz * (double) i / sr;
        re += x[i] * std::cos (ph);
        im += x[i] * std::sin (ph);
    }
    return 2.0 * std::sqrt (re * re + im * im) / (double) (b - a);
}
} // namespace

int main()
{
    checkAnalyzerRecovery<justeq::FeatureAnalyzer>();

    constexpr double sr = 48000.0;

    std::printf ("1. TPT SVF Filter Shapes, Slopes & Analytical Response Match\n");
    {
        // Bell +6 dB @ 1 kHz, Q=2
        EqParams p{};
        p.bands[0].active = true;
        p.bands[0].shape = BandShape::Bell;
        p.bands[0].freqHz = 1000.0f;
        p.bands[0].gainDb = 6.0f;
        p.bands[0].q = 2.0f;
        const double g1k = measureSineGainDb (p, 1000.0, sr);
        const double g100 = measureSineGainDb (p, 100.0, sr);
        const float pred1k =
            EqEngine::bandResponseDb (p.bands[0], 0.0f, 1.0f, false, 1000.0, sr, PhaseMode::ZeroLatency);
        check (std::fabs (g1k - 6.0) < 0.05 && std::fabs (g100) < 0.05 && std::fabs (pred1k - 6.0f) < 0.02f,
               "Bell +6 dB @ 1 kHz: measured " + std::to_string (g1k) + " dB, analytical " + std::to_string (pred1k) +
                   " dB");

        // Low Shelf +6 dB @ 200 Hz & High Shelf -6 dB @ 4 kHz
        EqParams pLs{}, pHs{};
        pLs.bands[0].active = true;
        pLs.bands[0].shape = BandShape::LowShelf;
        pLs.bands[0].freqHz = 200.0f;
        pLs.bands[0].gainDb = 6.0f;
        pLs.bands[0].q = 0.707f;
        pHs.bands[0].active = true;
        pHs.bands[0].shape = BandShape::HighShelf;
        pHs.bands[0].freqHz = 4000.0f;
        pHs.bands[0].gainDb = -6.0f;
        pHs.bands[0].q = 0.707f;
        const double lsLo = measureSineGainDb (pLs, 40.0, sr), lsMid = measureSineGainDb (pLs, 200.0, sr);
        const double hsHi = measureSineGainDb (pHs, 14000.0, sr), hsMid = measureSineGainDb (pHs, 4000.0, sr);
        check (std::fabs (lsLo - 5.95) < 0.25 && std::fabs (lsMid - 3.0) < 0.15 && std::fabs (hsHi - (-5.95)) < 0.30 &&
                   std::fabs (hsMid - (-3.0)) < 0.15,
               "LowShelf (+6 dB -> " + std::to_string (lsLo) + " dB, mid " + std::to_string (lsMid) +
                   ") & HighShelf (-6 dB -> " + std::to_string (hsHi) + " dB, mid " + std::to_string (hsMid) + ")");

        // Low Cut slopes: 6, 12, 18, 24, 36, 48 dB/oct @ 400 Hz measured at 200 Hz (-1 oct)
        const double expectedSlope[6]{ -6.99, -12.31, -18.07, -24.02, -36.00, -48.00 };
        bool slopesOk = true;
        for (int s = 0; s < 6; ++s)
        {
            EqParams pc{};
            pc.bands[0].active = true;
            pc.bands[0].shape = BandShape::LowCut;
            pc.bands[0].freqHz = 400.0f;
            pc.bands[0].slopeIdx = s;
            pc.bands[0].q = 0.7071f;
            const double atCut = measureSineGainDb (pc, 400.0, sr);
            const double octDown = measureSineGainDb (pc, 200.0, sr);
            const float predOct =
                EqEngine::bandResponseDb (pc.bands[0], 0.0f, 1.0f, false, 200.0, sr, PhaseMode::ZeroLatency);
            if (std::fabs (atCut - (-3.01)) > 0.15 || std::fabs (octDown - expectedSlope[s]) > 0.45 ||
                std::fabs (predOct - octDown) > 0.20)
                slopesOk = false;
        }
        check (slopesOk,
               "Low Cut 6 / 12 / 18 / 24 / 36 / 48 dB/oct Butterworth slopes exact at cutoff (-3 dB) & -1 oct");

        // Notch, BandPass, TiltShelf, AllPass
        EqParams pNotch{}, pBp{}, pTilt{}, pAp{};
        pNotch.bands[0] = { true, false, BandShape::Notch, 1000.0f, 0.0f, 4.0f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                            true, false };
        pBp.bands[0] = { true, false, BandShape::BandPass, 1000.0f, 0.0f, 4.0f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                         true, false };
        pTilt.bands[0] = { true, false, BandShape::TiltShelf, 1000.0f, 6.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                           true, false };
        pAp.bands[0] = { true, false, BandShape::AllPass, 1000.0f, 0.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                         true, false };
        const double notch1k = measureSineGainDb (pNotch, 1000.0, sr);
        const double bp1k = measureSineGainDb (pBp, 1000.0, sr), bp100 = measureSineGainDb (pBp, 100.0, sr);
        const double tiltLo = measureSineGainDb (pTilt, 80.0, sr), tiltHi = measureSineGainDb (pTilt, 12000.0, sr);
        const double ap1k = measureSineGainDb (pAp, 1000.0, sr);
        check (notch1k < -60.0 && std::fabs (bp1k) < 0.05 && bp100 < -30.0 && tiltLo < -2.5 && tiltHi > 2.5 &&
                   std::fabs (ap1k) < 0.03,
               "Notch (" + std::to_string (notch1k) + " dB), BandPass, TiltShelf (" + std::to_string (tiltLo) + "/" +
                   std::to_string (tiltHi) + " dB) & AllPass (" + std::to_string (ap1k) + " dB)");
    }

    std::printf ("2. Natural Phase (2x Oversampling, 23-sample PDC, Anti-Cramping)\n");
    {
        EqEngine eq;
        eq.prepare (44100.0);
        EqParams p{};
        p.phaseMode = PhaseMode::NaturalPhase;
        eq.setParams (p, true);
        const int lat = eq.latencySamples();
        check (lat == HalfbandStage2x::kLatencySamples && lat == 23,
               "Natural Phase reports exact 23-sample PDC latency");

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
        check (snr > 105.0,
               "Natural Phase flat passband exact 23-sample alignment, SNR = " + std::to_string (snr) + " dB");

        // Anti-cramping: +6 dB Bell at 14 kHz @ 44.1 kHz must keep its analog shape at 18 kHz in BOTH modes
        // (Natural Phase via 2x oversampling, Zero Latency via magnitude-matched coefficients).
        auto analogBellDb = [] (double f, double fc, double gainDb, double q)
        {
            const double A = std::pow (10.0, gainDb / 40.0), w = f / fc;
            const double nr = 1.0 - w * w, ni = w * A / q, dr = 1.0 - w * w, di = w / (A * q);
            return 10.0 * std::log10 ((nr * nr + ni * ni) / (dr * dr + di * di));
        };
        EqParams zl{}, np{};
        zl.bands[0] = { true, false, BandShape::Bell, 14000.0f, 6.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                        true, false };
        np = zl;
        np.phaseMode = PhaseMode::NaturalPhase;
        const double g18Zl = measureSineGainDb (zl, 18000.0, 44100.0);
        const double g18Np = measureSineGainDb (np, 18000.0, 44100.0);
        const double g18An = analogBellDb (18000.0, 14000.0, 6.0, 1.0);
        check (std::fabs (g18Np - g18An) < 1.0 && std::fabs (g18Zl - g18An) < 0.6,
               "14 kHz Bell @ 44.1 kHz, 18 kHz: analog " + std::to_string (g18An) + " dB, Natural Phase " +
                   std::to_string (g18Np) + " dB, Zero Latency (matched) " + std::to_string (g18Zl) + " dB");

        // Zero Latency matched design vs analog across the whole band, and the real filter vs its drawn curve
        {
            double maxErr = 0.0, maxDrawErr = 0.0;
            for (const auto& [fc, gdb, q] : { std::tuple{ 16000.0, 9.0, 2.0 }, std::tuple{ 8000.0, -12.0, 0.7 },
                                              std::tuple{ 3000.0, 6.0, 4.0 }, std::tuple{ 100.0, -9.0, 1.0 } })
            {
                BandParams b{};
                b.active = true;
                b.shape = BandShape::Bell;
                b.freqHz = (float) fc;
                b.gainDb = (float) gdb;
                b.q = (float) q;
                for (double f = 20.0; f <= 20000.0; f *= 1.05)
                    maxErr = std::max (maxErr, std::fabs (EqEngine::bandResponseDb (b, 0.0f, 1.0f, false, f, 44100.0,
                                                                                    PhaseMode::ZeroLatency) -
                                                          analogBellDb (f, fc, gdb, q)));
                EqParams ep{};
                ep.bands[0] = b;
                for (double f : { 0.5 * fc, fc, std::min (19000.0, 1.3 * fc) })
                    maxDrawErr =
                        std::max (maxDrawErr, std::fabs (measureSineGainDb (ep, f, 44100.0) -
                                                         EqEngine::bandResponseDb (b, 0.0f, 1.0f, false, f, 44100.0,
                                                                                   PhaseMode::ZeroLatency)));
            }
            check (maxErr < 1.6 && maxDrawErr < 0.05,
                   "Zero Latency matched bells @ 44.1 kHz: max error vs analog " + std::to_string (maxErr) +
                       " dB (20 Hz-20 kHz), processed vs drawn " + std::to_string (maxDrawErr) + " dB");

            // 6 and 18 dB/oct cuts: the first-order section is matched too, so High Cut keeps its analog slope
            double cutErr = 0.0;
            for (int slope : { 0, 2 })
                for (double fc : { 8000.0, 14000.0 })
                {
                    BandParams hc{};
                    hc.active = true;
                    hc.shape = BandShape::HighCut;
                    hc.freqHz = (float) fc;
                    hc.q = 0.71f;
                    hc.slopeIdx = slope;
                    for (double f = 1000.0; f <= 20000.0; f *= 1.05)
                        cutErr = std::max (
                            cutErr, std::fabs ((double) EqEngine::bandResponseDb (hc, 0.0f, 1.0f, false, f, 44100.0,
                                                                                  PhaseMode::ZeroLatency) -
                                               EqEngine::bandResponseDb (hc, 0.0f, 1.0f, false, f, 44100.0,
                                                                         PhaseMode::LinearPhase)));
                    EqParams ep{};
                    ep.bands[0] = hc;
                    cutErr = std::max (cutErr, std::fabs (measureSineGainDb (ep, 18000.0, 44100.0) -
                                                          EqEngine::bandResponseDb (hc, 0.0f, 1.0f, false, 18000.0,
                                                                                    44100.0, PhaseMode::ZeroLatency)));
                }
            check (cutErr < 2.0, "Zero Latency 6 / 18 dB/oct High Cuts at 8 / 14 kHz stay within " +
                                     std::to_string (cutErr) + " dB of analog up to 20 kHz @ 44.1 kHz");
        }
    }

    // Time-varying stability of the matched Zero Latency design: per-block frequency jumps across the whole
    // range plus a +/-24 dB dynamic band hammered by bursts must stay bounded (no pole excursions).
    {
        EqParams p{};
        p.bands[0] = { true,   false,  BandShape::Bell, 1000.0f, 12.0f, 6.0f, 1, BandStereo::Stereo,
                       -24.0f, -40.0f, false,           false };
        p.bands[1] = { true,  false, BandShape::HighShelf, 15000.0f, 12.0f, 0.71f, 1, BandStereo::Stereo, 12.0f, -40.0f,
                       false, false };
        EqEngine eq;
        eq.prepare (44100.0);
        eq.setParams (p, true);
        Rng rng;
        float peak = 0.0f;
        bool finite = true;
        std::vector<float> l (64), r (64);
        for (int blk = 0; blk < 4000; ++blk)
        {
            const bool burst = (blk / 20) % 2 == 0;
            for (std::size_t i = 0; i < 64; ++i)
                l[i] = r[i] = (float) ((burst ? 0.9 : 0.001) * rng.nextSigned());
            p.bands[0].freqHz = (blk % 7 == 0) ? 19500.0f : (blk % 3 == 0 ? 25.0f : 4000.0f);
            p.bands[0].q = (blk % 5 == 0) ? 18.0f : 0.2f;
            eq.setParams (p);
            eq.process (l.data(), r.data(), 64);
            for (float v : l)
            {
                finite = finite && std::isfinite (v);
                peak = std::max (peak, std::fabs (v));
            }
        }
        check (finite && peak < 64.0f,
               "Matched Zero Latency stays stable under audio-rate modulation (peak " + std::to_string (peak) + ")");
    }

    std::printf ("2b. Linear Phase (FIR from exact analog curves, partitioned convolution, crossfaded updates)\n");
    {
        auto runLinear = [] (const EqParams& p, double sampleRate, std::vector<float>& l, std::vector<float>& r)
        {
            EqEngine eq;
            eq.prepare (sampleRate);
            eq.setParams (p, true);
            eq.finishLinearPhaseDesign();
            for (std::size_t pos = 0; pos < l.size(); pos += 512)
                eq.process (l.data() + pos, r.data() + pos, std::min<std::size_t> (512, l.size() - pos));
            return eq.latencySamples();
        };
        auto sineGainLinear = [&] (const EqParams& p, double f, double sampleRate)
        {
            const std::size_t n = (std::size_t) sampleRate;
            std::vector<float> l (n), r (n);
            for (std::size_t i = 0; i < n; ++i)
                l[i] = r[i] = 0.25f * (float) std::sin (2.0 * std::numbers::pi * f * (double) i / sampleRate);
            const double inDb = rmsDb (l, n / 2, n);
            runLinear (p, sampleRate, l, r);
            return rmsDb (l, n / 2, n) - inDb;
        };

        EqParams lp{};
        lp.phaseMode = PhaseMode::LinearPhase;
        lp.bands[0] = { true, false, BandShape::Bell, 1000.0f, 6.0f, 2.0f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                        true, false };
        lp.bands[1] = { true, false, BandShape::LowCut, 40.0f, 0.0f, 0.71f, 3, BandStereo::Stereo, 0.0f, -20.0f,
                        true, false };

        // Impulse response is exactly symmetric about the reported latency
        std::vector<float> l ((std::size_t) 40000, 0.0f), r ((std::size_t) 40000, 0.0f);
        l[0] = r[0] = 1.0f;
        const int lat = runLinear (lp, sr, l, r);
        double asym = 0.0, peak = 0.0;
        for (int m = 1; m < lat - LinearPhaseFir::kBlock; ++m)
        {
            asym = std::max (asym, (double) std::fabs (l[(std::size_t) (lat + m)] - l[(std::size_t) (lat - m)]));
            peak = std::max (peak, (double) std::fabs (l[(std::size_t) (lat + m)]));
        }
        check (lat == LinearPhaseFir::latencyFor (sr) && lat == 16384 / 2 + 512 && asym < 1.0e-6 && peak > 1.0e-3,
               "Linear Phase reports " + std::to_string (lat) + " smp PDC; impulse symmetric about it (max asymmetry " +
                   std::to_string (asym) + ")");

        // Magnitude: exact at the bell, and the analog shape right up to Nyquist at 44.1 kHz (no cramping)
        const double g1k = sineGainLinear (lp, 1000.0, sr);
        EqParams hf{};
        hf.phaseMode = PhaseMode::LinearPhase;
        hf.bands[0] = { true, false, BandShape::Bell, 14000.0f, 6.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                        true, false };
        const double g18 = sineGainLinear (hf, 18000.0, 44100.0);
        const double an18 =
            EqEngine::bandResponseDb (hf.bands[0], 0.0f, 1.0f, false, 18000.0, 44100.0, PhaseMode::LinearPhase);
        check (std::fabs (g1k - 6.0) < 0.05 && std::fabs (g18 - an18) < 0.1 && std::fabs (an18 - 4.7246) < 0.01,
               "Linear Phase +6 dB @ 1 kHz measures " + std::to_string (g1k) + " dB; 14 kHz bell @ 44.1 kHz reads " +
                   std::to_string (g18) + " dB at 18 kHz (analog " + std::to_string (an18) + ")");

        // Mid / Side through the 2x2 FIR matrix: Side cut leaves Mid untouched
        {
            EqParams ms{};
            ms.phaseMode = PhaseMode::LinearPhase;
            ms.bands[0] = { true, false, BandShape::Bell, 1000.0f, -12.0f, 1.0f, 1, BandStereo::Side, 0.0f, -20.0f,
                            true, false };
            const std::size_t n = (std::size_t) sr;
            std::vector<float> sl (n), sr2 (n), ml (n), mr (n);
            for (std::size_t i = 0; i < n; ++i)
            {
                const float v = 0.25f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
                sl[i] = v;
                sr2[i] = -v;
                ml[i] = v;
                mr[i] = v;
            }
            const double inDb = rmsDb (sl, n / 2, n);
            runLinear (ms, sr, sl, sr2);
            runLinear (ms, sr, ml, mr);
            const double sideG = rmsDb (sl, n / 2, n) - inDb, midG = rmsDb (ml, n / 2, n) - inDb;
            check (std::fabs (sideG + 12.0) < 0.1 && std::fabs (midG) < 0.02,
                   "Linear Phase M/S matrix: Side cut on Side " + std::to_string (sideG) + " dB, on Mid " +
                       std::to_string (midG) + " dB");
        }

        // Bypass and Delta stay sample-aligned at the long FIR latency
        {
            EqParams flat{};
            flat.phaseMode = PhaseMode::LinearPhase;
            flat.listen = ListenMode::Delta;
            const std::size_t n = 40000;
            std::vector<float> a (n), b (n);
            Rng rng;
            for (std::size_t i = 0; i < n; ++i)
                a[i] = b[i] = 0.5f * (float) rng.nextSigned();
            auto orig = a;
            runLinear (flat, sr, a, b);
            float maxDelta = 0.0f;
            for (std::size_t i = 20000; i < n; ++i)
                maxDelta = std::max (maxDelta, std::fabs (a[i]));
            EqParams byp = lp;
            byp.bypass = true;
            auto c = orig, d = orig;
            const int bl = runLinear (byp, sr, c, d);
            float maxByp = 0.0f;
            for (std::size_t i = (std::size_t) bl; i < n; ++i)
                maxByp = std::max (maxByp, std::fabs (c[i] - orig[i - (std::size_t) bl]));
            check (maxDelta < 1.0e-4f && maxByp < 1.0e-6f, "Linear Phase Delta nulls (" + std::to_string (maxDelta) +
                                                               ") and Bypass is exact delayed unity (" +
                                                               std::to_string (maxByp) + ")");
        }

        // Dynamics still work (zero-latency SVF stage on top of the FIR, detector aligned to it)
        {
            EqParams dp{};
            dp.phaseMode = PhaseMode::LinearPhase;
            dp.bands[0] = { true,  false,  BandShape::Bell, 2000.0f, 0.0f, 2.0f, 1, BandStereo::Stereo,
                            -8.0f, -20.0f, false,           false };
            auto level = [&] (float ampDb)
            {
                const std::size_t n = (std::size_t) sr;
                std::vector<float> a (n), b (n);
                const float amp = std::pow (10.0f, ampDb / 20.0f);
                for (std::size_t i = 0; i < n; ++i)
                    a[i] = b[i] = amp * (float) std::sin (2.0 * std::numbers::pi * 2000.0 * (double) i / sr);
                const double inDb = rmsDb (a, n / 2, n);
                runLinear (dp, sr, a, b);
                return rmsDb (a, n / 2, n) - inDb;
            };
            const double quiet = level (-36.0f), loud = level (-6.0f);
            check (std::fabs (quiet) < 0.2 && loud < -5.5, "Linear Phase dynamic band: quiet " +
                                                               std::to_string (quiet) + " dB, loud " +
                                                               std::to_string (loud) + " dB");
        }

        // Resolution: Low / Medium / High change the FIR length (and latency) and stay exact at the bell
        {
            bool ok = true;
            std::string msg;
            for (int res : { 0, 2 })
            {
                EqParams rp = lp;
                rp.linearRes = res;
                const std::size_t n = (std::size_t) (sr * 1.5);
                std::vector<float> a (n), b (n);
                for (std::size_t i = 0; i < n; ++i)
                    a[i] = b[i] = 0.25f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
                const double inDb = rmsDb (a, n / 2, n);
                const int rl = runLinear (rp, sr, a, b);
                const double g = rmsDb (a, n / 2, n) - inDb;
                ok = ok && rl == LinearPhaseFir::latencyFor (sr, res) && std::fabs (g - 6.0) < 0.05;
                msg += (res == 0 ? "Low " : ", High ") + std::to_string (rl) + " smp (" + std::to_string (g) + " dB)";
            }
            check (ok && LinearPhaseFir::latencyFor (sr, 0) == 4608 && LinearPhaseFir::latencyFor (sr, 2) == 16896,
                   "Linear Phase resolution: " + msg);

            // Switching resolution while playing: brief silence, then the new length at the right gain
            EqEngine eq;
            eq.prepare (sr);
            eq.setParams (lp, true);
            eq.finishLinearPhaseDesign();
            const std::size_t n = (std::size_t) (sr * 2.0);
            std::vector<float> a (n), b (n);
            for (std::size_t i = 0; i < n; ++i)
                a[i] = b[i] = 0.25f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
            const double inDb = rmsDb (a, n - 20000, n);
            EqParams low = lp;
            low.linearRes = 0;
            bool finite = true;
            for (std::size_t pos = 0; pos < n; pos += 512)
            {
                if (pos == 24576) eq.setParams (low);
                eq.process (a.data() + pos, b.data() + pos, std::min<std::size_t> (512, n - pos));
                std::this_thread::sleep_for (std::chrono::microseconds (500));
            }
            for (float v : a)
                finite = finite && std::isfinite (v);
            const double endG = rmsDb (a, n - 20000, n) - inDb;
            check (finite && eq.latencySamples() == 4608 && std::fabs (endG - 6.0) < 0.1,
                   "Live switch Medium -> Low: " + std::to_string (eq.latencySamples()) + " smp, settles at " +
                       std::to_string (endG) + " dB");
        }

        // Live edits are designed in the background and crossfaded: a +9 -> -9 dB jump on a 100 Hz sine never clicks
        {
            EqParams cp{};
            cp.phaseMode = PhaseMode::LinearPhase;
            cp.bands[0] = { true, false, BandShape::Bell, 100.0f, 9.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                            true, false };
            EqEngine eq;
            eq.prepare (sr);
            eq.setParams (cp, true);
            eq.finishLinearPhaseDesign();
            const std::size_t n = (std::size_t) (sr * 2.0);
            std::vector<float> a (n), b (n);
            for (std::size_t i = 0; i < n; ++i)
                a[i] = b[i] = 0.2f * (float) std::sin (2.0 * std::numbers::pi * 100.0 * (double) i / sr);
            for (std::size_t pos = 0; pos < n; pos += 512)
            {
                if (pos == (std::size_t) (sr * 0.5) / 512 * 512)
                {
                    cp.bands[0].gainDb = -9.0f;
                    eq.setParams (cp);
                }
                eq.process (a.data() + pos, b.data() + pos, std::min<std::size_t> (512, n - pos));
                std::this_thread::sleep_for (std::chrono::microseconds (500)); // let the designer thread run
            }
            float maxStep = 0.0f;
            for (std::size_t i = 20000; i < n; ++i)
                maxStep = std::max (maxStep, std::fabs (a[i] - a[i - 1]));
            const double endDb = rmsDb (a, n - 24000, n) - 20.0 * std::log10 (0.2 / std::sqrt (2.0));
            check (maxStep < 0.012f && std::fabs (endDb + 9.0) < 0.3,
                   "Live Linear Phase edit crossfades click-free (max step " + std::to_string (maxStep) +
                       ", settles at " + std::to_string (endDb) + " dB)");
        }
    }

    std::printf ("3. Per-Band Dynamic EQ (Downward, Upward & External Sidechain Unmasking)\n");
    {
        EqParams p{};
        p.bands[0].active = true;
        p.bands[0].shape = BandShape::Bell;
        p.bands[0].freqHz = 2000.0f;
        p.bands[0].gainDb = 0.0f;
        p.bands[0].q = 2.0f;
        p.bands[0].dynRangeDb = -8.0f;
        p.bands[0].dynThreshDb = -20.0f;
        p.bands[0].dynAuto = false;

        auto runLevel = [&] (const EqParams& ep, float ampDb, const std::vector<float>* extSc = nullptr)
        {
            const std::size_t n = (std::size_t) (sr * 0.4);
            const float amp = std::pow (10.0f, ampDb / 20.0f);
            std::vector<float> l (n), r (n);
            for (std::size_t i = 0; i < n; ++i)
                l[i] = r[i] = amp * (float) std::sin (2.0 * std::numbers::pi * 2000.0 * (double) i / sr);
            const double inDb = rmsDb (l, n / 2, n);
            EqEngine eq;
            eq.prepare (sr);
            eq.setParams (ep, true);
            BlockMeters last{};
            for (std::size_t pos = 0; pos < n; pos += 512)
                last = eq.process (l.data() + pos, r.data() + pos, std::min<std::size_t> (512, n - pos),
                                   extSc ? extSc->data() + pos : nullptr, extSc ? extSc->data() + pos : nullptr);
            return std::pair<double, float>{ rmsDb (l, n / 2, n) - inDb, last.bandDynDb[0] };
        };

        const auto [quietG, quietDyn] = runLevel (p, -36.0f);
        const auto [loudG, loudDyn] = runLevel (p, -6.0f);
        check (std::fabs (quietG) < 0.2 && loudG < -5.5 && loudDyn < -5.5f, "Downward dynamic band: quiet " +
                                                                                std::to_string (quietG) + " dB, loud " +
                                                                                std::to_string (loudG) + " dB");

        // Upward dynamic boost
        p.bands[0].dynRangeDb = 6.0f;
        const auto [upQuiet, _u1] = runLevel (p, -36.0f);
        const auto [upLoud, _u2] = runLevel (p, -6.0f);
        (void) _u1;
        (void) _u2;
        check (std::fabs (upQuiet) < 0.2 && upLoud > 4.0, "Upward dynamic band: quiet " + std::to_string (upQuiet) +
                                                              " dB, loud +" + std::to_string (upLoud) + " dB");

        // External Sidechain dynamic unmasking
        p.bands[0].dynRangeDb = -8.0f;
        p.bands[0].dynExtSc = true;
        const std::size_t n = (std::size_t) (sr * 0.4);
        std::vector<float> silentSc (n, 0.0f), hotSc (n, 0.0f);
        for (std::size_t i = 0; i < n; ++i)
            hotSc[i] = 0.5f * (float) std::sin (2.0 * std::numbers::pi * 2000.0 * (double) i / sr);
        const auto [gNoSc, _s1] = runLevel (p, -10.0f, &silentSc);
        const auto [gHotSc, _s2] = runLevel (p, -10.0f, &hotSc);
        (void) _s1;
        (void) _s2;
        check (std::fabs (gNoSc) < 0.15 && gHotSc < -5.5,
               "Ext SC unmask: silent SC " + std::to_string (gNoSc) + " dB, hot SC " + std::to_string (gHotSc) + " dB");

        // Bass dynamic EQ distortion: a fast 50 Hz dynamic cut must not ripple at 2f (3rd-harmonic fuzz)
        {
            EqParams bp50{};
            bp50.bands[0].active = true;
            bp50.bands[0].shape = BandShape::Bell;
            bp50.bands[0].freqHz = 50.0f;
            bp50.bands[0].q = 1.0f;
            bp50.bands[0].dynRangeDb = -9.0f;
            bp50.bands[0].dynThreshDb = -17.0f;
            bp50.bands[0].dynAuto = false;
            const std::size_t nb = (std::size_t) (sr * 2.0);
            std::vector<float> l (nb), r (nb);
            for (std::size_t i = 0; i < nb; ++i)
                l[i] = r[i] = 0.4f * (float) std::sin (2.0 * std::numbers::pi * 50.0 * (double) i / sr);
            EqEngine eq;
            eq.prepare (sr);
            eq.setParams (bp50, true);
            for (std::size_t pos = 0; pos < nb; pos += 512)
                eq.process (l.data() + pos, r.data() + pos, std::min<std::size_t> (512, nb - pos));
            const std::size_t a = nb / 2, b = a + (std::size_t) sr; // 1 s = 50 whole cycles
            const double h1 = toneAmp (l, a, b, 50.0, sr), h3 = toneAmp (l, a, b, 150.0, sr);
            const double thdDb = 20.0 * std::log10 (std::max (1.0e-12, h3 / h1));
            const double cutDb = 20.0 * std::log10 (h1 / 0.4);
            check (thdDb < -70.0 && cutDb < -1.0 && cutDb > -8.0,
                   "50 Hz dynamic cut mid-knee (" + std::to_string (cutDb) + " dB): 3rd harmonic " +
                       std::to_string (thdDb) + " dB (SVF quadrature envelope)");
        }
    }

    std::printf ("3b. Spectral Dynamics (per-band STFT resonance suppression & spectral unmasking)\n");
    {
        auto render = [&] (const EqParams& p, std::vector<float>& l, std::vector<float>& r,
                           const std::vector<float>* sc = nullptr)
        {
            EqEngine eq;
            eq.prepare (sr);
            eq.setParams (p, true);
            for (std::size_t pos = 0; pos < l.size(); pos += 512)
                eq.process (l.data() + pos, r.data() + pos, std::min<std::size_t> (512, l.size() - pos),
                            sc ? sc->data() + pos : nullptr, sc ? sc->data() + pos : nullptr);
            return eq.latencySamples();
        };
        const std::size_t n = (std::size_t) (sr * 3.0);
        Rng rng;
        std::vector<float> noise (n);
        double lp = 0.0;
        for (std::size_t i = 0; i < n; ++i)
        {
            lp = 0.7 * lp + 0.3 * rng.nextSigned();
            noise[i] = (float) (0.3 * lp);
        }

        // Transparent while nothing is reduced: exact delayed unity at the reported latency
        EqParams sp{};
        sp.bands[0] = { true,   false, BandShape::Bell, 3000.0f, 0.0f, 1.0f, 1, BandStereo::Stereo, 0.0f,
                        -20.0f, true,  false,           true };
        auto a = noise, b = noise;
        const int lat = render (sp, a, b);
        float err = 0.0f;
        for (std::size_t i = 20000; i < n; ++i)
            err = std::max (err, std::fabs (a[i] - noise[i - (std::size_t) lat]));
        check (lat == SpectralDynamics::latencyFor (sr) && err < 1.0e-6f,
               "Spectral stage adds " + std::to_string (lat) + " smp and is exactly transparent at 0 dB (err " +
                   std::to_string (err) + ")");

        // A 3.2 kHz whistle on top of noise: the peak comes down, the noise around it stays
        std::vector<float> whistle (n);
        for (std::size_t i = 0; i < n; ++i)
            whistle[i] = noise[i] + 0.2f * (float) std::sin (2.0 * std::numbers::pi * 3150.0 * (double) i / sr);
        sp.bands[0].dynRangeDb = -12.0f;
        auto wl = whistle, wr = whistle;
        render (sp, wl, wr);
        const std::size_t skip = 24000;
        const auto before = analyzeSpectrum (whistle.data() + skip, nullptr, n - skip - 4096, sr);
        const auto after = analyzeSpectrum (wl.data() + skip + (std::size_t) lat, nullptr, n - skip - 4096, sr);
        const double toneDrop = after.bandAbsDb[22] - before.bandAbsDb[22]; // 3150 Hz band
        const double noiseDrop =
            after.bandAbsDb[20] - before.bandAbsDb[20]; // 2000 Hz band (noise only, still in the bell)
        check (toneDrop < -6.0 && std::fabs (noiseDrop) < 1.0,
               "Spectral band pulls the 3.15 kHz whistle down " + std::to_string (toneDrop) +
                   " dB, noise beside it moves " + std::to_string (noiseDrop) + " dB");

        // Ext-SC spectral unmasking: this track's bins duck only where the sidechain is
        std::vector<float> scTone (n);
        for (std::size_t i = 0; i < n; ++i)
            scTone[i] = 0.4f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
        EqParams su{};
        su.bands[0] = { true, false, BandShape::Bell, 1500.0f, 0.0f, 0.5f, 1, BandStereo::Stereo, -12.0f, -20.0f, true,
                        true, true };
        auto ul = noise, ur = noise;
        render (su, ul, ur, &scTone);
        const auto nBefore = analyzeSpectrum (noise.data() + skip, nullptr, n - skip - 4096, sr);
        const auto nAfter = analyzeSpectrum (ul.data() + skip + (std::size_t) lat, nullptr, n - skip - 4096, sr);
        const double at1k = nAfter.bandAbsDb[17] - nBefore.bandAbsDb[17],
                     at2k = nAfter.bandAbsDb[20] - nBefore.bandAbsDb[20];
        check (at1k < -3.0 && std::fabs (at2k) < 1.0,
               "Spectral Ext-SC unmasking ducks this track at the sidechain's 1 kHz (" + std::to_string (at1k) +
                   " dB), not at 2 kHz (" + std::to_string (at2k) + " dB)");
        // Placement: a whistle only in the Side channel is caught by a Side band, ignored by a Mid band,
        // and the Mid content (the noise) is left alone either way
        {
            std::vector<float> sl (n), sr2 (n);
            for (std::size_t i = 0; i < n; ++i)
            {
                const float tone = 0.2f * (float) std::sin (2.0 * std::numbers::pi * 3150.0 * (double) i / sr);
                sl[i] = noise[i] + tone;
                sr2[i] = noise[i] - tone;
            }
            auto sideOf = [&] (BandStereo st, double& sideDrop, double& midDrop)
            {
                EqParams pp{};
                pp.bands[0] = { true, false,  BandShape::Bell, 3000.0f, 0.0f,  1.0f, 1,
                                st,   -12.0f, -20.0f,          true,    false, true };
                auto a = sl, b = sr2;
                const int lt = render (pp, a, b);
                std::vector<float> sIn (n), sOut (n), mIn (n), mOut (n);
                for (std::size_t i = 0; i + (std::size_t) lt < n; ++i)
                {
                    sIn[i] = 0.5f * (sl[i] - sr2[i]);
                    mIn[i] = 0.5f * (sl[i] + sr2[i]);
                    sOut[i] = 0.5f * (a[i + (std::size_t) lt] - b[i + (std::size_t) lt]);
                    mOut[i] = 0.5f * (a[i + (std::size_t) lt] + b[i + (std::size_t) lt]);
                }
                const auto si = analyzeSpectrum (sIn.data() + skip, nullptr, n - skip - 8192, sr),
                           so = analyzeSpectrum (sOut.data() + skip, nullptr, n - skip - 8192, sr);
                const auto mi = analyzeSpectrum (mIn.data() + skip, nullptr, n - skip - 8192, sr),
                           mo = analyzeSpectrum (mOut.data() + skip, nullptr, n - skip - 8192, sr);
                sideDrop = so.bandAbsDb[22] - si.bandAbsDb[22];
                midDrop = mo.bandAbsDb[22] - mi.bandAbsDb[22];
            };
            double sideS, sideM, midS, midM;
            sideOf (BandStereo::Side, sideS, sideM);
            sideOf (BandStereo::Mid, midS, midM);
            check (sideS < -6.0 && std::fabs (sideM) < 0.5 && std::fabs (midS) < 0.5 && std::fabs (midM) < 1.0,
                   "Spectral placement: Side band cuts a Side-only whistle " + std::to_string (sideS) + " dB (Mid " +
                       std::to_string (sideM) + " dB); a Mid band leaves it (" + std::to_string (midS) + " dB)");
        }
    }

    std::printf ("3c. Whole-track Tame\n");
    {
        const std::size_t n = (std::size_t) (sr * 3.0);
        Rng rng;
        std::vector<float> sig (n);
        double lp = 0.0;
        for (std::size_t i = 0; i < n; ++i)
        {
            lp = 0.7 * lp + 0.3 * rng.nextSigned();
            sig[i] = (float) (0.3 * lp + 0.15 * std::sin (2.0 * std::numbers::pi * 870.0 * (double) i / sr) +
                              0.12 * std::sin (2.0 * std::numbers::pi * 5600.0 * (double) i / sr));
        }
        EqParams tp{};
        tp.tameDb = 9.0f;
        auto l = sig, r = sig;
        EqEngine eq;
        eq.prepare (sr);
        eq.setParams (tp, true);
        float deepest = 0.0f;
        for (std::size_t pos = 0; pos < n; pos += 512)
            deepest = std::min (
                deepest, eq.process (l.data() + pos, r.data() + pos, std::min<std::size_t> (512, n - pos)).tameDb);
        const int lat = eq.latencySamples();
        const auto before = analyzeSpectrum (sig.data() + 24000, nullptr, n - 28096, sr);
        const auto after = analyzeSpectrum (l.data() + 24000 + (std::size_t) lat, nullptr, n - 28096, sr);
        const double at870 = after.bandAbsDb[16] - before.bandAbsDb[16],
                     at5k6 = after.bandAbsDb[25] - before.bandAbsDb[25];
        const double noise2k = after.bandAbsDb[20] - before.bandAbsDb[20];
        check (lat == SpectralDynamics::latencyFor (sr) && at870 < -4.0 && at5k6 < -4.0 && std::fabs (noise2k) < 1.0 &&
                   deepest < -4.0f,
               "Tame 9 dB pulls both resonances down (870 Hz " + std::to_string (at870) + " dB, 5.6 kHz " +
                   std::to_string (at5k6) + " dB), noise at 2 kHz moves " + std::to_string (noise2k) + " dB");
    }

    std::printf ("4. Stereo / Mid / Side Placement, Delta, Solo, Bypass, Auto-Gain & NaN Guard\n");
    {
        // Mid-only -12 dB cut leaves pure Side signal untouched
        const std::size_t n = (std::size_t) (sr * 0.3);
        std::vector<float> l (n), r (n);
        for (std::size_t i = 0; i < n; ++i)
        {
            const float side = 0.3f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
            l[i] = side;
            r[i] = -side; // pure Side
        }
        const double inDb = rmsDb (l, n / 2, n);
        EqParams p{};
        p.bands[0] = { true, false, BandShape::Bell, 1000.0f, -12.0f, 1.5f, 1, BandStereo::Mid, 0.0f, -20.0f,
                       true, false };
        EqEngine eq;
        eq.prepare (sr);
        eq.setParams (p, true);
        eq.process (l.data(), r.data(), n);
        const double midCutOnSide = rmsDb (l, n / 2, n) - inDb;

        // Same cut in Side mode cuts the pure Side signal by -12 dB
        for (std::size_t i = 0; i < n; ++i)
        {
            const float side = 0.3f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
            l[i] = side;
            r[i] = -side;
        }
        p.bands[0].stereo = BandStereo::Side;
        eq.setParams (p, true);
        eq.process (l.data(), r.data(), n);
        const double sideCutOnSide = rmsDb (l, n / 2, n) - inDb;
        check (std::fabs (midCutOnSide) < 0.05 && std::fabs (sideCutOnSide - (-12.0)) < 0.15,
               "M/S placement: Mid cut on Side = " + std::to_string (midCutOnSide) +
                   " dB; Side cut on Side = " + std::to_string (sideCutOnSide) + " dB");

        // Delta listen nulls to 0 on flat EQ; Unity bypass ignores +/-12 dB Input/Output trim + Natural Phase
        EqParams pFlat{};
        pFlat.listen = ListenMode::Delta;
        pFlat.phaseMode = PhaseMode::NaturalPhase;
        std::vector<float> dl (4096), dr (4096);
        for (std::size_t i = 0; i < dl.size(); ++i)
            dl[i] = dr[i] = 0.4f * (float) std::sin (2.0 * std::numbers::pi * 440.0 * (double) i / sr);
        eq.setParams (pFlat, true);
        eq.process (dl.data(), dr.data(), dl.size());
        float maxDelta = 0.0f;
        for (std::size_t i = 64; i < dl.size(); ++i)
            maxDelta = std::max (maxDelta, std::fabs (dl[i]));
        check (maxDelta < 1.0e-4f,
               "Delta listen on flat Natural Phase EQ nulls cleanly (max " + std::to_string (maxDelta) + ")");

        EqParams pByp{};
        pByp.inputGainDb = 12.0f;
        pByp.outputGainDb = -12.0f;
        pByp.bypass = true;
        pByp.phaseMode = PhaseMode::NaturalPhase;
        pByp.bands[0] = { true, false, BandShape::Bell, 1000.0f, 12.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                          true, false };
        std::vector<float> bl (4096), br (4096), bOrig (4096);
        for (std::size_t i = 0; i < bl.size(); ++i)
            bOrig[i] = bl[i] = br[i] = 0.3f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
        eq.setParams (pByp, true);
        eq.process (bl.data(), br.data(), bl.size());
        const std::size_t bypLat = (std::size_t) eq.latencySamples();
        float maxBypErr = 0.0f;
        for (std::size_t i = 64; i < bl.size(); ++i)
            maxBypErr = std::max (maxBypErr, std::fabs (bl[i] - bOrig[i - bypLat]));
        check (maxBypErr < 1.0e-6f, "Bypass is exact unity even with +/-12 dB I/O trim + Natural Phase (err " +
                                        std::to_string (maxBypErr) + ")");

        // NaN/Inf resilience
        EqParams pNan{};
        pNan.bands[0] = { true, false, BandShape::Bell, 1000.0f, 6.0f, 2.0f, 1, BandStereo::Stereo, -4.0f, -20.0f,
                          true, false };
        std::vector<float> nl (1024), nr (1024);
        for (std::size_t i = 0; i < nl.size(); ++i)
            nl[i] = nr[i] = 0.2f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
        nl[100] = std::numeric_limits<float>::quiet_NaN();
        nr[101] = std::numeric_limits<float>::infinity();
        eq.setParams (pNan, true);
        eq.process (nl.data(), nr.data(), nl.size());
        bool allFin = true;
        for (float v : nl)
            if (!std::isfinite (v)) allFin = false;
        for (float v : nr)
            if (!std::isfinite (v)) allFin = false;
        check (allFin, "NaN / +Inf input samples sanitized without latching filters or envelopes");

        // BS.1770-4 Auto-Gain compensates a +6 dB broadband shelf boost
        EqParams pAg{};
        pAg.autoGain = true;
        pAg.bands[0] = { true, false, BandShape::LowShelf, 800.0f, 6.0f, 0.71f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                         true, false };
        pAg.bands[1] = { true, false, BandShape::HighShelf, 800.0f, 6.0f, 0.71f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                         true, false };
        const std::size_t agN = (std::size_t) (sr * 3.0);
        std::vector<float> al (agN), ar (agN);
        Rng rng;
        for (std::size_t i = 0; i < agN; ++i)
            al[i] = ar[i] = 0.15f * (float) rng.nextSigned();
        const double agInDb = rmsDb (al, agN / 2, agN);
        eq.setParams (pAg, true);
        BlockMeters agM{};
        for (std::size_t pos = 0; pos < agN; pos += 512)
            agM = eq.process (al.data() + pos, ar.data() + pos, std::min<std::size_t> (512, agN - pos));
        const double agOutDb = rmsDb (al, agN * 2 / 3, agN);
        check (std::fabs (agOutDb - agInDb) < 0.8 && agM.autoGainDb < -4.5f,
               "Auto-Gain compensates +6 dB boost (trim " + std::to_string (agM.autoGainDb) + " dB, residual " +
                   std::to_string (agOutDb - agInDb) + " dB)");
    }

    std::printf ("4b. Analog Character (Clean / Subtle / Warm)\n");
    {
        auto runChar = [&] (Character c, float gainDb)
        {
            EqParams p{};
            p.character = c;
            p.bands[0].active = true;
            p.bands[0].shape = BandShape::Bell;
            p.bands[0].freqHz = 1000.0f;
            p.bands[0].gainDb = gainDb;
            p.bands[0].q = 1.0f;
            const std::size_t n = (std::size_t) sr;
            std::vector<float> l (n), r (n);
            for (std::size_t i = 0; i < n; ++i)
                l[i] = r[i] = 0.3f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / sr);
            EqEngine eq;
            eq.prepare (sr);
            eq.setParams (p, true);
            for (std::size_t pos = 0; pos < n; pos += 512)
                eq.process (l.data() + pos, r.data() + pos, std::min<std::size_t> (512, n - pos));
            const std::size_t a = n / 2, b = n;
            const double h1 = toneAmp (l, a, b, 1000.0, sr);
            return std::array<double, 3>{ 20.0 * std::log10 (h1 / 0.3),
                                          20.0 * std::log10 (std::max (1.0e-12, toneAmp (l, a, b, 2000.0, sr) / h1)),
                                          20.0 * std::log10 (std::max (1.0e-12, toneAmp (l, a, b, 3000.0, sr) / h1)) };
        };
        const auto clean = runChar (Character::Clean, 9.0f);
        const auto subtle = runChar (Character::Subtle, 9.0f);
        const auto warm = runChar (Character::Warm, 9.0f);
        const auto flatWarm = runChar (Character::Warm, 0.0f);
        check (clean[2] < -120.0 && subtle[2] > -70.0 && subtle[2] < -25.0 && subtle[1] < -120.0 && warm[1] > -60.0 &&
                   std::fabs (subtle[0] - 9.0) < 0.6 && flatWarm[1] < -120.0 && flatWarm[2] < -120.0,
               "+9 dB bell: Clean H3 " + std::to_string ((int) clean[2]) + " dB, Subtle H3 " +
                   std::to_string ((int) subtle[2]) + " dB, Warm H2 " + std::to_string ((int) warm[1]) +
                   " dB; 0 dB band stays clean (" + std::to_string ((int) flatWarm[2]) + " dB)");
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
        FeatureAnalyzer fa;
        fa.prepare (sr);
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

        // CurveModel: compiled weights valid, zero-mean, and detects/cuts a +7 dB @ 400 Hz Vocal bump
        {
            BandParams bump{};
            bump.active = true;
            bump.shape = BandShape::Bell;
            bump.freqHz = 400.0f;
            bump.gainDb = 7.0f;
            bump.q = 1.2f;
            std::array<float, kThirdOctBands> bandDb{};
            for (std::size_t b = 0; b < kThirdOctBands; ++b)
                bandDb[b] =
                    -25.0f + model::kSourceCorridors[0].p50[b] +
                    EqEngine::bandResponseDb (bump, 0.0f, 1.0f, false, kThirdOctHz[b], sr, PhaseMode::ZeroLatency);
            const auto damagedSpec = AiEngine::profileFromBandDb (bandDb);
            const auto corr = curve::predictCorrection (damagedSpec, 0);
            bool allFin = true;
            double coreSum = 0.0;
            int coreCnt = 0;
            for (std::size_t b = 4; b <= 29; ++b)
            {
                if (!std::isfinite (corr[b])) allFin = false;
                if (b >= 5 && b <= 27 && damagedSpec.bandAbsDb[b] >= -68.0f && damagedSpec.bandRelDb[b] >= -26.0f)
                {
                    coreSum += corr[b];
                    ++coreCnt;
                }
            }
            const float coreMean = coreCnt > 0 ? (float) (coreSum / (double) coreCnt) : 0.0f;
            check (curve::trained().valid && allFin && std::fabs (coreMean) < 0.05f && corr[13] < -1.0f,
                   "CurveModel trained weights valid, zero-mean (" + std::to_string (coreMean) +
                       " dB), cuts +7 dB @ 400 Hz bump by " + std::to_string (corr[13]) + " dB");
        }

        // External Sidechain Smart Unmask: pad + vocal-band sidechain colliding at 1.2 kHz
        std::vector<float> pad (n), sc (n);
        for (std::size_t i = 0; i < n; ++i)
        {
            const double t = (double) i / sr;
            pad[i] = (float) (0.20 * std::sin (2.0 * std::numbers::pi * 300.0 * t) +
                              0.22 * std::sin (2.0 * std::numbers::pi * 1250.0 * t) + 0.05 * rng.nextSigned());
            sc[i] = (float) (0.28 * std::sin (2.0 * std::numbers::pi * 1250.0 * t) + 0.02 * rng.nextSigned());
        }
        const auto padSpec = analyzeSpectrum (pad.data(), pad.data(), n, sr);
        const auto scSpec = analyzeSpectrum (sc.data(), sc.data(), n, sr);
        const auto unmask = AiEngine::predictSmartUnmask (padSpec, scSpec);
        bool foundClash = false;
        for (const auto& b : unmask.baseBands)
            if (b.active && b.dynExtSc && b.dynRangeDb < -2.0f && std::fabs (std::log2 (b.freqHz / 1250.0f)) < 0.35f)
                foundClash = true;
        check (unmask.smartUnmask && foundClash,
               "Smart Unmask places Ext-SC dynamic cut at 1.25 kHz clash: \"" + AiEngine::explain (unmask) + "\"");

        // Upward masking: low-mid mud at 250 Hz hides a lead living at 400 Hz where this track is empty.
        // The cut must land on the masker (250 Hz), not on the lead's frequency.
        {
            std::vector<float> mud (n), lead (n);
            for (std::size_t i = 0; i < n; ++i)
            {
                const double t = (double) i / sr;
                mud[i] = (float) (0.45 * std::sin (2.0 * std::numbers::pi * 250.0 * t) + 0.01 * rng.nextSigned());
                lead[i] = (float) (0.12 * std::sin (2.0 * std::numbers::pi * 400.0 * t) + 0.005 * rng.nextSigned());
            }
            const auto mudSpec = analyzeSpectrum (mud.data(), mud.data(), n, sr);
            const auto leadSpec = analyzeSpectrum (lead.data(), lead.data(), n, sr);
            const auto um = AiEngine::predictSmartUnmask (mudSpec, leadSpec, false);
            const bool onMasker = um.numBands > 0 && std::fabs (std::log2 (um.baseBands[0].freqHz / 250.0f)) < 0.2f &&
                                  !um.baseBands[0].dynExtSc;
            check (onMasker, "Bark-scale upward masking carves the 250 Hz masker, self-triggered: \"" +
                                 AiEngine::explain (um) + "\"");
        }

        // Match Reference: match a +6 dB brighter reference track within < 1.5 dB RMS
        std::vector<float> brightRef = l;
        EqEngine refEq;
        refEq.prepare (sr);
        EqParams rp{};
        rp.bands[0] = { true, false, BandShape::HighShelf, 2500.0f, 6.0f, 0.71f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                        true, false };
        rp.bands[1] = { true, false, BandShape::Bell, 300.0f, -4.0f, 1.2f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                        true, false };
        refEq.setParams (rp, true);
        refEq.process (brightRef.data(), brightRef.data(), n);
        const auto refSpec = analyzeSpectrum (brightRef.data(), brightRef.data(), n, sr);
        const auto matched = AiEngine::matchReference (spec, refSpec, "Reference");
        check (matched.referenceMatch && matched.numBands >= 2 && matched.afterErrDb < matched.beforeErrDb * 0.55f &&
                   matched.afterErrDb < 1.5f,
               "Match Reference parametric fit: " + std::to_string (matched.numBands) + " bands, error " +
                   std::to_string (matched.beforeErrDb) + " dB -> " + std::to_string (matched.afterErrDb) + " dB");
    }

    // Match Reference on an exactly known 3-band difference curve: the Levenberg-Marquardt polish must
    // recover it to well under 0.5 dB RMS.
    {
        std::array<BandParams, kMaxBands> truth{};
        truth[0] = { true, false, BandShape::Bell, 300.0f, 5.0f, 1.2f };
        truth[1] = { true, false, BandShape::Bell, 2500.0f, -4.0f, 2.0f };
        truth[2] = { true, false, BandShape::HighShelf, 8000.0f, 3.0f, 0.71f };
        SpectralProfile track{}, ref{};
        track.valid = ref.valid = true;
        for (std::size_t b = 0; b < kThirdOctBands; ++b)
        {
            double sum = 0.0;
            for (const auto& t : truth)
                sum += EqEngine::bandResponseDb (t, 0.0f, 1.0f, false, kThirdOctHz[b], 48000.0, PhaseMode::ZeroLatency);
            track.bandAbsDb[b] = -30.0f;
            track.bandRelDb[b] = 0.0f;
            ref.bandAbsDb[b] = -30.0f + (float) sum;
            ref.bandRelDb[b] = (float) sum;
        }
        const auto fit = AiEngine::matchReference (track, ref, "Known curve");
        check (fit.afterErrDb < 0.5f,
               "Match Reference recovers a known 3-band curve: " + std::to_string (fit.numBands) + " bands, " +
                   std::to_string (fit.beforeErrDb) + " dB -> " + std::to_string (fit.afterErrDb) + " dB RMS");
    }

    std::printf ("6. CPU Benchmark (10 s stereo @ 48 kHz, 8 active bands incl. 4 dynamic + Auto-Gain)\n");
    {
        const std::size_t n = (std::size_t) (sr * 10.0), block = 512;
        std::vector<float> l (n), r (n);
        Rng rng;
        for (std::size_t i = 0; i < n; ++i)
        {
            l[i] = 0.25f * (float) rng.nextSigned();
            r[i] = 0.25f * (float) rng.nextSigned();
        }

        EqParams bench{};
        bench.autoGain = true;
        bench.bands[0] = { true, false, BandShape::LowCut, 40.0f, 0.0f, 0.71f, 3, BandStereo::Stereo, 0.0f, -20.0f,
                           true, false };
        bench.bands[1] = { true, false, BandShape::LowShelf, 120.0f, 2.0f, 0.71f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                           true, false };
        bench.bands[2] = { true, false, BandShape::Bell, 280.0f, -1.5f, 2.0f, 1, BandStereo::Stereo, -3.0f, -20.0f,
                           true, false };
        bench.bands[3] = { true, false,           BandShape::Bell, 800.0f, 1.0f, 1.2f,
                           1,    BandStereo::Mid, -2.0f,           -20.0f, true, false };
        bench.bands[4] = { true, false, BandShape::Bell, 2500.0f, 1.5f, 1.8f, 1, BandStereo::Side, 2.0f, -20.0f,
                           true, false };
        bench.bands[5] = { true, false, BandShape::Bell, 5800.0f, -1.0f, 3.5f, 1, BandStereo::Stereo, -4.0f, -20.0f,
                           true, false };
        bench.bands[6] = { true,  false, BandShape::HighShelf, 10000.0f, 2.0f,
                           0.71f, 1,     BandStereo::Stereo,   0.0f,     -20.0f,
                           true,  false };
        bench.bands[7] = { true, false, BandShape::HighCut, 18000.0f, 0.0f, 0.71f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                           true, false };

        for (PhaseMode pm : { PhaseMode::ZeroLatency, PhaseMode::NaturalPhase, PhaseMode::LinearPhase })
        {
            bench.phaseMode = pm;
            EqEngine eq;
            eq.prepare (sr);
            eq.setParams (bench, true);
            eq.finishLinearPhaseDesign();
            auto bl = l, br = r;
            const auto t0 = std::chrono::steady_clock::now();
            for (std::size_t pos = 0; pos < n; pos += block)
                eq.process (bl.data() + pos, br.data() + pos, std::min (block, n - pos));
            const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            const double rt = 10.0 / secs;
            check (rt > (pm == PhaseMode::ZeroLatency ? 25.0 : 10.0),
                   std::string (phaseModeName (pm)) + ": " + std::to_string ((int) rt) + "x real-time (" +
                       std::to_string (100.0 / rt) + "% of one core)");
        }
        {
            auto spBench = bench;
            spBench.phaseMode = PhaseMode::ZeroLatency;
            spBench.bands[5].dynSpectral = true;
            EqEngine eq;
            eq.prepare (sr);
            eq.setParams (spBench, true);
            auto bl = l, br = r;
            const auto t0 = std::chrono::steady_clock::now();
            for (std::size_t pos = 0; pos < n; pos += block)
                eq.process (bl.data() + pos, br.data() + pos, std::min (block, n - pos));
            const double rt = 10.0 / std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            check (rt > 10.0, "Zero Latency + 1 Spectral band: " + std::to_string ((int) rt) + "x real-time (" +
                                  std::to_string (100.0 / rt) + "% of one core)");
        }
    }

    std::printf ("14. Regression: HF matched filters, mono/odd blocks, spectral SC, cold LP, narrowband\n");
    {
        // High-frequency matched filters preserve DC = 0 dB and track analog response near Nyquist
        EqParams p;
        p.phaseMode = PhaseMode::ZeroLatency;
        p.bands[0] = { true, false, BandShape::HighShelf, 18000.0f, 24.0f, 0.71f, 1, BandStereo::Stereo };
        const double dcShelf = measureSineGainDb (p, 20.0, 48000.0);
        const double nyqShelf = measureSineGainDb (p, 23800.0, 48000.0);
        check (std::abs (dcShelf) < 0.05 && std::abs (nyqShelf - 16.19) < 0.5,
               "Zero Latency HighShelf +24 dB @ 18 kHz keeps DC=" + std::to_string (dcShelf) +
                   " dB and Nyquist=" + std::to_string (nyqShelf) + " dB (analog 16.19 dB)");

        EqParams cutP;
        cutP.phaseMode = PhaseMode::ZeroLatency;
        cutP.bands[0] = { true, false, BandShape::LowCut, 10000.0f, 0.0f, 0.283f, 1, BandStereo::Stereo };
        const double dcCut = measureSineGainDb (cutP, 20.0, 48000.0);
        const double passCut = measureSineGainDb (cutP, 22000.0, 48000.0);
        check (dcCut < -60.0 && std::abs (passCut - (-5.06)) < 1.0,
               "Zero Latency LowCut @ 10 kHz Q=0.283 attenuates DC (" + std::to_string (dcCut) +
                   " dB) and matches analog passband (" + std::to_string (passCut) + " dB)");

        EqParams notchP;
        notchP.phaseMode = PhaseMode::ZeroLatency;
        notchP.bands[0] = { true, false, BandShape::Notch, 20000.0f, 0.0f, 4.0f, 1, BandStereo::Stereo };
        const double notchDeep = measureSineGainDb (notchP, 20000.0, 44100.0);
        const double notchDc = measureSineGainDb (notchP, 50.0, 44100.0);
        check (std::isfinite (notchDeep) && notchDeep < -40.0 && std::abs (notchDc) < 0.05,
               "Zero Latency Notch @ 20 kHz / 44.1k stays finite and deep (" + std::to_string (notchDeep) + " dB)");

        // Mono (right == nullptr) and odd block sizes
        EqParams oddP;
        oddP.bands[0] = { true, false, BandShape::Bell, 1000.0f, 6.0f, 1.0f, 1, BandStereo::Stereo, -6.0f, -20.0f, false,
                          false, true };
        EqEngine oddEq;
        oddEq.prepare (48000.0);
        oddEq.setParams (oddP, true);
        bool allFinite = true;
        for (int bsz : { 1, 7, 13, 257 })
        {
            std::vector<float> mono ((std::size_t) bsz, 0.1f);
            for (int rep = 0; rep < 32; ++rep)
            {
                const auto m = oddEq.process (mono.data(), nullptr, (std::size_t) bsz);
                allFinite = allFinite && std::isfinite (m.outputPeakDb);
                for (float v : mono)
                    allFinite = allFinite && std::isfinite (v);
            }
        }
        check (allFinite, "Mono (right=nullptr) and odd block sizes (1, 7, 13, 257) stay finite");

        // SpectralDynamics ext-SC: connected silent SC does not falsely trigger internal compression;
        // disconnected SC falls back to internal detection.
        EqParams scSpec;
        scSpec.bands[0] = { true, false, BandShape::Bell, 1000.0f, 0.0f, 1.0f, 1, BandStereo::Stereo, -12.0f, -24.0f,
                            false, true, true };
        EqEngine scEq;
        scEq.prepare (48000.0);
        scEq.setParams (scSpec, true);
        std::vector<float> toneL (4096), toneR (4096), zeroSc (4096, 0.0f);
        for (std::size_t i = 0; i < 4096; ++i)
        {
            const float x = 0.4f * (float) std::sin (2.0 * std::numbers::pi * 1000.0 * (double) i / 48000.0);
            toneL[i] = toneR[i] = x;
        }
        auto sl = toneL, srCh = toneR;
        const auto mSilentSc = scEq.process (sl.data(), srCh.data(), 4096, zeroSc.data(), zeroSc.data());
        auto il = toneL, irCh = toneR;
        scEq.reset();
        const auto mNoSc = scEq.process (il.data(), irCh.data(), 4096, nullptr, nullptr);
        check (std::abs (mSilentSc.bandDynDb[0]) < 0.2f && mNoSc.bandDynDb[0] < -1.0f,
               "Spectral Ext-SC stays unity when silent (" + std::to_string (mSilentSc.bandDynDb[0]) +
                   " dB) and falls back when disconnected (" + std::to_string (mNoSc.bandDynDb[0]) + " dB)");

        // Linear Phase + Spectral and Natural Phase + Spectral latency & offline cold start
        EqParams lpSpec;
        lpSpec.phaseMode = PhaseMode::LinearPhase;
        lpSpec.linearRes = 1;
        lpSpec.bands[0] = { true, false, BandShape::Bell, 1000.0f, 6.0f, 1.0f, 1, BandStereo::Stereo, -3.0f, -20.0f,
                            true, false, true };
        check (EqEngine::latencyFor (lpSpec, 48000.0) == 8704 + SpectralDynamics::latencyFor (48000.0),
               "LinearPhase + Spectral reports combined latency");
        lpSpec.phaseMode = PhaseMode::NaturalPhase;
        check (EqEngine::latencyFor (lpSpec, 48000.0) == 23 + SpectralDynamics::latencyFor (48000.0),
               "NaturalPhase + Spectral reports combined latency");

        EqEngine coldLp;
        coldLp.prepare (48000.0);
        lpSpec.phaseMode = PhaseMode::LinearPhase;
        lpSpec.bands[0].dynSpectral = false;
        lpSpec.bands[0].dynRangeDb = 0.0f;
        coldLp.setParams (lpSpec, false); // trigger async redesign
        coldLp.finishLinearPhaseDesign();
        check (coldLp.isLinearPhaseSettled(), "Offline cold-start LinearPhase settles immediately on demand");

        // All Pass is phase-only: Linear Phase must still apply it (as a series IIR after the FIR), staying flat in magnitude
        {
            EqParams apLp;
            apLp.phaseMode = PhaseMode::LinearPhase;
            apLp.bands[0] = { true, false, BandShape::AllPass, 1000.0f, 0.0f, 1.0f, 1, BandStereo::Stereo, 0.0f, -20.0f,
                              true, false };
            const std::size_t n = 48000;
            auto render = [&] (const EqParams& p, bool impulse, double f)
            {
                std::vector<float> l (n), r (n);
                for (std::size_t i = 0; i < n; ++i)
                    l[i] = r[i] = impulse ? (i == 0 ? 1.0f : 0.0f)
                                          : 0.25f * (float) std::sin (2.0 * std::numbers::pi * f * (double) i / sr);
                EqEngine eq;
                eq.prepare (sr);
                eq.setParams (p, true);
                eq.finishLinearPhaseDesign();
                for (std::size_t pos = 0; pos < n; pos += 512)
                    eq.process (l.data() + pos, r.data() + pos, std::min<std::size_t> (512, n - pos));
                return l;
            };
            EqParams flatLp;
            flatLp.phaseMode = PhaseMode::LinearPhase;
            const auto irAp = render (apLp, true, 0.0), irFlat = render (flatLp, true, 0.0);
            double diff = 0.0;
            for (std::size_t i = 0; i < n; ++i)
                diff = std::max (diff, (double) std::fabs (irAp[i] - irFlat[i]));
            const auto tone = render (apLp, false, 1000.0);
            const double gain = 20.0 * std::log10 (toneAmp (tone, n / 2, n, 1000.0, sr) / 0.25);
            check (diff > 0.05 && std::fabs (gain) < 0.05,
                   "Linear Phase still applies All Pass (impulse differs by " + std::to_string (diff) +
                       ", magnitude " + std::to_string (gain) + " dB)");
        }

        // Narrowband profileFromBandDb
        std::array<float, kThirdOctBands> narrow{};
        narrow.fill (-120.0f);
        narrow[16] = -12.0f; // 1 kHz single tone
        const auto prof = AiEngine::profileFromBandDb (narrow);
        check (prof.valid && std::abs (prof.bandRelDb[16]) < 1.0f,
               "Narrowband profileFromBandDb stays valid for single strong band");

        // Matched LowCut 24 & 48 dB/oct double-zero-at-DC stopband accuracy
        {
            EqParams lc24{};
            lc24.phaseMode = PhaseMode::ZeroLatency;
            lc24.bands[0] = { true, false, BandShape::LowCut, 2000.0f, 0.0f, 0.707f, 3, BandStereo::Stereo };
            const double g24_1k = measureSineGainDb (lc24, 1000.0, 48000.0);
            const double g24_500 = measureSineGainDb (lc24, 500.0, 48000.0);
            const double g24_20 = measureSineGainDb (lc24, 20.0, 48000.0);
            EqParams lc48 = lc24;
            lc48.bands[0].slopeIdx = 5;
            const double g48_1k = measureSineGainDb (lc48, 1000.0, 48000.0);
            const double g48_500 = measureSineGainDb (lc48, 500.0, 48000.0);
            const double g48_20 = measureSineGainDb (lc48, 20.0, 48000.0);
            check (std::abs (g24_1k - (-24.10)) < 0.25 && std::abs (g24_500 - (-48.16)) < 0.25 && g24_20 < -140.0 &&
                       std::abs (g48_1k - (-48.16)) < 0.35 && std::abs (g48_500 - (-96.33)) < 0.5 && g48_20 < -140.0,
                   "Zero Latency LowCut 24/48 dB/oct @ 2 kHz stopband accurate (1 kHz: " + std::to_string (g24_1k) +
                       " / " + std::to_string (g48_1k) + " dB; 500 Hz: " + std::to_string (g24_500) + " / " +
                       std::to_string (g48_500) + " dB; 20 Hz: " + std::to_string (g24_20) + " / " +
                       std::to_string (g48_20) + " dB)");
        }

        // Deep HF Bell cuts and resonant HF HighShelf boost (reciprocal minimum-phase dual)
        {
            EqParams bell12{};
            bell12.phaseMode = PhaseMode::ZeroLatency;
            bell12.bands[0] = { true, false, BandShape::Bell, 12000.0f, -24.0f, 2.0f, 1, BandStereo::Stereo };
            const double m12 = measureSineGainDb (bell12, 12000.0, 48000.0);
            const double p12 =
                EqEngine::bandResponseDb (bell12.bands[0], 0.0f, 1.0f, false, 12000.0, 48000.0, PhaseMode::ZeroLatency);

            EqParams bell20{};
            bell20.phaseMode = PhaseMode::ZeroLatency;
            bell20.bands[0] = { true, false, BandShape::Bell, 20000.0f, -24.0f, 8.0f, 1, BandStereo::Stereo };
            const double m20 = measureSineGainDb (bell20, 20000.0, 48000.0);
            const double p20 =
                EqEngine::bandResponseDb (bell20.bands[0], 0.0f, 1.0f, false, 20000.0, 48000.0, PhaseMode::ZeroLatency);

            EqParams hsRes{};
            hsRes.phaseMode = PhaseMode::ZeroLatency;
            hsRes.bands[0] = { true, false, BandShape::HighShelf, 18000.0f, 24.0f, 2.0f, 1, BandStereo::Stereo };
            const double mHs = measureSineGainDb (hsRes, 22000.0, 48000.0);
            const double pHs =
                EqEngine::bandResponseDb (hsRes.bands[0], 0.0f, 1.0f, false, 22000.0, 48000.0, PhaseMode::ZeroLatency);

            check (std::abs (m12 - (-24.0)) < 0.2 && std::abs (m12 - p12) < 0.2 && std::abs (m20 - (-24.0)) < 0.2 &&
                       std::abs (m20 - p20) < 0.2 && std::abs (mHs - pHs) < 0.2,
                   "Deep HF Bell cuts & resonant HighShelf match analog and response curve (12k: " +
                       std::to_string (m12) + " dB, 20k: " + std::to_string (m20) + " dB, HS@22k: " +
                       std::to_string (mHs) + " vs " + std::to_string (pHs) + " dB)");
        }

        // SpectralDynamics::setParams before prepare() is a safe no-op
        {
            SpectralDynamics sd;
            EqParams sp{};
            sp.tameDb = 6.0f;
            sp.bands[0] = { true, false, BandShape::Bell, 2000.0f, 0.0f, 1.5f, 1, BandStereo::Stereo, -6.0f, -24.0f,
                            true, false, true };
            sd.setParams (sp); // must not crash before prepare()
            sd.prepare (48000.0);
            sd.setParams (sp);
            double l = 0.25, r = 0.25;
            sd.process (l, r, 0.0, 0.0, false);
            check (std::isfinite (l) && std::isfinite (r),
                   "SpectralDynamics::setParams before prepare() is safe and recovers cleanly");
        }

        // Global Bypass overrides Band Solo and outputs exact unity input
        {
            EqParams soloByp{};
            soloByp.bypass = true;
            soloByp.soloBand = 0;
            soloByp.bands[0] = { true, false, BandShape::Bell, 4000.0f, 6.0f, 2.0f, 1, BandStereo::Stereo };
            EqEngine eq;
            eq.prepare (48000.0);
            eq.setParams (soloByp, true);
            std::vector<float> l (2048), r (2048), orig (2048);
            for (std::size_t i = 0; i < l.size(); ++i)
                orig[i] = l[i] = r[i] = 0.3f * (float) std::sin (2.0 * std::numbers::pi * 200.0 * (double) i / 48000.0);
            eq.process (l.data(), r.data(), l.size());
            float maxErr = 0.0f;
            for (std::size_t i = 64; i < l.size(); ++i)
                maxErr = std::max (maxErr, std::fabs (l[i] - orig[i]));
            check (maxErr < 1.0e-6f,
                   "Global Bypass overrides Band Solo cleanly (max err " + std::to_string (maxErr) + ")");
        }
    }

    return finishChecks();
}
