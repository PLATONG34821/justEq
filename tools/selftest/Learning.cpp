#include "../../src/core/AiEngine.h"
#include "../../src/core/Analyzer.h"
#include "../../src/core/CurveModel.h"
#include "../../src/core/EqEngine.h"
#include "../../src/core/TargetCurves.h"
#include "../Check.h"
#include "Checks.h"
#include "Signals.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <vector>

namespace justeq::tests
{
void testSmartLearn()
{
    constexpr double sr = 48000.0;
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
}
} // namespace justeq::tests
