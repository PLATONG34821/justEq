#include "../../src/core/Analyzer.h"
#include "../../src/core/EqEngine.h"
#include "../Check.h"
#include "Checks.h"
#include "Signals.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace justeq::tests
{
void testDynamicEq()
{
    constexpr double sr = 48000.0;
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
}

void testSpectralDynamics()
{
    constexpr double sr = 48000.0;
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
}

void testTame()
{
    constexpr double sr = 48000.0;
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
}
} // namespace justeq::tests
