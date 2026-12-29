#include "../../src/core/AiEngine.h"
#include "../../src/core/Analyzer.h"
#include "../../src/core/EqEngine.h"
#include "../Check.h"
#include "Checks.h"
#include "Signals.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <vector>

namespace justeq::tests
{
void testCpuBenchmark()
{
    constexpr double sr = 48000.0;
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
}

void testRegressions()
{
    constexpr double sr = 48000.0;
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
        oddP.bands[0] = { true,  false,  BandShape::Bell, 1000.0f, 6.0f, 1.0f, 1, BandStereo::Stereo,
                          -6.0f, -20.0f, false,           false,   true };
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
        scSpec.bands[0] = { true,   false,  BandShape::Bell, 1000.0f, 0.0f, 1.0f, 1, BandStereo::Stereo,
                            -12.0f, -24.0f, false,           true,    true };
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
        lpSpec.bands[0] = { true,   false, BandShape::Bell, 1000.0f, 6.0f, 1.0f, 1, BandStereo::Stereo, -3.0f,
                            -20.0f, true,  false,           true };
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
            check (diff > 0.05 && std::fabs (gain) < 0.05, "Linear Phase still applies All Pass (impulse differs by " +
                                                               std::to_string (diff) + ", magnitude " +
                                                               std::to_string (gain) + " dB)");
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
                       std::to_string (m12) + " dB, 20k: " + std::to_string (m20) +
                       " dB, HS@22k: " + std::to_string (mHs) + " vs " + std::to_string (pHs) + " dB)");
        }

        // SpectralDynamics::setParams before prepare() is a safe no-op
        {
            SpectralDynamics sd;
            EqParams sp{};
            sp.tameDb = 6.0f;
            sp.bands[0] = { true,   false, BandShape::Bell, 2000.0f, 0.0f, 1.5f, 1, BandStereo::Stereo, -6.0f,
                            -24.0f, true,  false,           true };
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
}
} // namespace justeq::tests
