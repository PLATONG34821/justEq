#include "../../src/core/EqEngine.h"
#include "../Check.h"
#include "Checks.h"
#include "Signals.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace justeq::tests
{
void testFilterShapes()
{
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
}

void testNaturalPhase()
{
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
}

void testLinearPhase()
{
    constexpr double sr = 48000.0;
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
}
} // namespace justeq::tests
