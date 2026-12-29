#include "../../src/core/EqEngine.h"
#include "../Check.h"
#include "Checks.h"
#include "Signals.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

namespace justeq::tests
{
void testRouting()
{
    constexpr double sr = 48000.0;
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
}

void testAnalogCharacter()
{
    constexpr double sr = 48000.0;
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
}
} // namespace justeq::tests
