#include "AiEngine.h"
#include "CurveModel.h"
#include "CurveModelWeights.h"
#include "ModelWeights.h"
#include "TargetCurves.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <vector>

namespace justeq::curve
{
namespace
{
std::atomic<const Weights*> overrideWeights{ nullptr };
}

const Weights& trained() { return kTrainedWeights; }
void setOverride (const Weights* w) { overrideWeights.store (w, std::memory_order_release); }
const Weights& active()
{
    const Weights* o = overrideWeights.load (std::memory_order_acquire);
    return o != nullptr ? *o : kTrainedWeights;
}
} // namespace justeq::curve

namespace justeq
{
namespace
{
inline float clampf (float v, float lo, float hi) noexcept { return v < lo ? lo : (v > hi ? hi : v); }
inline float silu (float x) noexcept { return x / (1.0f + std::exp (-clampf (x, -20.0f, 20.0f))); }

std::string fmtHz (float hz)
{
    char buf[32];
    if (hz >= 1000.0f)
        std::snprintf (buf, sizeof (buf), "%.1f kHz", hz * 0.001f);
    else
        std::snprintf (buf, sizeof (buf), "%d Hz", (int) std::round (hz));
    return buf;
}

std::string fmtDb (float db)
{
    char buf[32];
    std::snprintf (buf, sizeof (buf), "%+.1f dB", db);
    return buf;
}

// Compute out-of-corridor error (dB) per 1/3-octave band for a source class (0..8).
// Inside [p25, p75] the error is 0 -> balanced material is never over-EQ'd.
std::array<float, kThirdOctBands> corridorError (const SpectralProfile& spec, int cls)
{
    const auto& cor = model::kSourceCorridors[(std::size_t) std::clamp (cls, 0, kNumProfiles - 1)];
    std::array<float, kThirdOctBands> err{};
    for (std::size_t b = 4; b <= 28; ++b) // 50 Hz .. 12.5 kHz
    {
        if (spec.bandAbsDb[b] < -72.0f) continue;
        const float rel = spec.bandRelDb[b];
        const auto& t = AiEngine::tuning();
        if (rel > cor.p75[b] + t.corridorMarginDb)
            err[b] = -(rel - cor.p75[b]) * t.cutFactor; // gentle cut back toward corridor ceiling
        else if (rel < cor.p25[b] - t.corridorMarginDb && cor.p50[b] > -18.0f)
            err[b] = (cor.p25[b] - rel) * t.boostFactor; // gentle boost only where source naturally lives
    }
    // Light 3-tap smoothing so macro bands target smooth musical regions
    std::array<float, kThirdOctBands> sm{};
    for (std::size_t b = 4; b <= 28; ++b)
        sm[b] = 0.25f * err[b - 1] + 0.50f * err[b] + 0.25f * err[b + 1];
    return sm;
}

float meanAbsCorridorErr (const SpectralProfile& spec, int cls)
{
    const auto err = corridorError (spec, cls);
    float sum = 0.0f;
    int cnt = 0;
    for (std::size_t b = 5; b <= 27; ++b)
        if (std::fabs (err[b]) > 0.05f)
        {
            sum += std::fabs (err[b]);
            ++cnt;
        }
    return cnt > 0 ? sum / (float) cnt : 0.0f;
}

std::array<float, kThirdOctBands> targetCurveError (const SpectralProfile& spec, int cls)
{
    if (curve::active().valid)
    {
        auto err = curve::predictCorrection (spec, curve::groupForClass (cls));
        const float dz = AiEngine::tuning().curveDeadzoneDb;
        const float scale = AiEngine::tuning().curveScale;
        for (float& e : err)
        {
            const float mag = std::fabs (e);
            e = mag <= dz ? 0.0f : (e > 0.0f ? (mag - dz) : -(mag - dz)) * scale;
        }
        return err;
    }
    return corridorError (spec, cls);
}

float rmsTargetErr (const SpectralProfile& spec, int cls)
{
    if (!curve::active().valid) return meanAbsCorridorErr (spec, cls);
    const auto err = targetCurveError (spec, cls);
    double sq = 0.0;
    for (std::size_t b = 5; b <= 27; ++b)
        sq += (double) err[b] * (double) err[b];
    return (float) std::sqrt (sq / 23.0);
}

// Evaluate combined static response (dB) of `bands` at each of the 31 ISO 1/3-oct frequencies.
std::array<float, kThirdOctBands> evalBandsAtThirdOct (const std::array<BandParams, kMaxBands>& bands,
                                                       bool includeDynHalf)
{
    std::array<float, kThirdOctBands> resp{};
    for (std::size_t k = 0; k < kThirdOctBands; ++k)
    {
        double sum = 0.0;
        for (int i = 0; i < kMaxBands; ++i)
        {
            if (!bands[(std::size_t) i].active || bands[(std::size_t) i].bypass) continue;
            const float dyn = includeDynHalf ? (0.45f * bands[(std::size_t) i].dynRangeDb) : 0.0f;
            sum += EqEngine::bandResponseDb (bands[(std::size_t) i], dyn, 1.0f, false, kThirdOctHz[k], 48000.0,
                                             PhaseMode::ZeroLatency);
        }
        resp[k] = (float) sum;
    }
    return resp;
}

// Levenberg-Marquardt polish of the greedy fit (as in AutoEq / Nercessian 2020: optimise the spectral
// log-magnitude error directly, not the parameters). Jointly refines (log f, gain, log Q) of every static
// gain band in [first, last); dynamic and cut bands stay fixed. Above 10 kHz the target is smoothed and
// down-weighted so bands are never spent chasing comb-filter notches.
void refineBandsLevenbergMarquardt (std::array<BandParams, kMaxBands>& bands, int first, int last,
                                    const std::array<float, kThirdOctBands>& targetDelta, float maxCutDb,
                                    float maxBoostDb, bool includeDyn)
{
    constexpr std::size_t lo = 4, hi = 29;
    std::array<float, kThirdOctBands> target = targetDelta, weight{};
    for (std::size_t b = lo; b <= hi; ++b)
    {
        weight[b] = kThirdOctHz[b] > 10000.0f ? 0.5f : 1.0f;
        if (kThirdOctHz[b] > 10000.0f)
            target[b] = (targetDelta[b - 1] + targetDelta[b] + targetDelta[std::min<std::size_t> (b + 1, hi)]) / 3.0f;
    }

    struct Var
    {
        int band;
        int what;
    }; // what: 0 = log2 freq, 1 = gain, 2 = log2 Q
    std::vector<Var> vars;
    for (int i = first; i < last; ++i)
    {
        const auto& b = bands[(std::size_t) i];
        if (!b.active || !shapeUsesGain (b.shape) || std::fabs (b.dynRangeDb) > 0.1f) continue;
        vars.push_back ({ i, 0 });
        vars.push_back ({ i, 1 });
        if (b.shape == BandShape::Bell) vars.push_back ({ i, 2 });
    }
    const int nv = (int) vars.size();
    if (nv == 0) return;

    auto getVar = [&] (const Var& v)
    {
        const auto& b = bands[(std::size_t) v.band];
        return v.what == 0 ? std::log2 (b.freqHz) : (v.what == 1 ? b.gainDb : std::log2 (b.q));
    };
    auto setVar = [&] (const Var& v, float x)
    {
        auto& b = bands[(std::size_t) v.band];
        if (v.what == 0)
        {
            const bool shelf = b.shape == BandShape::LowShelf || b.shape == BandShape::HighShelf;
            b.freqHz =
                std::exp2 (clampf (x, std::log2 (shelf ? 40.0f : 30.0f), std::log2 (shelf ? 14000.0f : 16000.0f)));
        }
        else if (v.what == 1)
            b.gainDb = clampf (x, -maxCutDb, maxBoostDb);
        else
            b.q = std::exp2 (clampf (x, std::log2 (0.35f), std::log2 (4.0f)));
    };
    auto residuals = [&] (std::array<float, kThirdOctBands>& r)
    {
        const auto resp = evalBandsAtThirdOct (bands, includeDyn);
        float cost = 0.0f;
        for (std::size_t b = lo; b <= hi; ++b)
        {
            r[b] = weight[b] * (resp[b] - target[b]);
            cost += r[b] * r[b];
        }
        return cost;
    };

    std::array<float, kThirdOctBands> r{}, rTry{};
    float cost = residuals (r);
    float lambda = 1.0e-2f;
    constexpr int m = (int) (hi - lo + 1);
    std::vector<double> J ((std::size_t) (m * nv)), A ((std::size_t) (nv * nv)), g ((std::size_t) nv),
        delta ((std::size_t) nv);
    std::vector<float> x0 ((std::size_t) nv);

    for (int iter = 0; iter < 40 && cost > 1.0e-4f; ++iter)
    {
        for (int j = 0; j < nv; ++j)
        {
            const float x = getVar (vars[(std::size_t) j]);
            const float h = vars[(std::size_t) j].what == 1 ? 0.05f : 0.01f;
            setVar (vars[(std::size_t) j], x + h);
            residuals (rTry);
            setVar (vars[(std::size_t) j], x);
            for (int i = 0; i < m; ++i)
                J[(std::size_t) (i * nv + j)] = (rTry[lo + (std::size_t) i] - r[lo + (std::size_t) i]) / h;
        }
        for (int a = 0; a < nv; ++a)
        {
            g[(std::size_t) a] = 0.0;
            for (int i = 0; i < m; ++i)
                g[(std::size_t) a] += J[(std::size_t) (i * nv + a)] * r[lo + (std::size_t) i];
            for (int b = 0; b < nv; ++b)
            {
                double acc = 0.0;
                for (int i = 0; i < m; ++i)
                    acc += J[(std::size_t) (i * nv + a)] * J[(std::size_t) (i * nv + b)];
                A[(std::size_t) (a * nv + b)] = acc;
            }
        }
        for (int j = 0; j < nv; ++j)
            x0[(std::size_t) j] = getVar (vars[(std::size_t) j]);

        bool improved = false;
        for (int tries = 0; tries < 6 && !improved; ++tries)
        {
            // Solve (A + lambda diag(A)) delta = -g by Gaussian elimination with partial pivoting
            std::vector<double> M = A, rhs ((std::size_t) nv);
            for (int a = 0; a < nv; ++a)
            {
                M[(std::size_t) (a * nv + a)] += lambda * std::max (1.0e-6, A[(std::size_t) (a * nv + a)]);
                rhs[(std::size_t) a] = -g[(std::size_t) a];
            }
            bool singular = false;
            for (int c = 0; c < nv && !singular; ++c)
            {
                int piv = c;
                for (int row = c + 1; row < nv; ++row)
                    if (std::fabs (M[(std::size_t) (row * nv + c)]) > std::fabs (M[(std::size_t) (piv * nv + c)]))
                        piv = row;
                if (std::fabs (M[(std::size_t) (piv * nv + c)]) < 1.0e-12)
                {
                    singular = true;
                    break;
                }
                if (piv != c)
                {
                    for (int k = 0; k < nv; ++k)
                        std::swap (M[(std::size_t) (c * nv + k)], M[(std::size_t) (piv * nv + k)]);
                    std::swap (rhs[(std::size_t) c], rhs[(std::size_t) piv]);
                }
                for (int row = c + 1; row < nv; ++row)
                {
                    const double f = M[(std::size_t) (row * nv + c)] / M[(std::size_t) (c * nv + c)];
                    for (int k = c; k < nv; ++k)
                        M[(std::size_t) (row * nv + k)] -= f * M[(std::size_t) (c * nv + k)];
                    rhs[(std::size_t) row] -= f * rhs[(std::size_t) c];
                }
            }
            if (!singular)
                for (int c = nv - 1; c >= 0; --c)
                {
                    double acc = rhs[(std::size_t) c];
                    for (int k = c + 1; k < nv; ++k)
                        acc -= M[(std::size_t) (c * nv + k)] * delta[(std::size_t) k];
                    delta[(std::size_t) c] = acc / M[(std::size_t) (c * nv + c)];
                }

            if (!singular)
            {
                for (int j = 0; j < nv; ++j)
                    setVar (vars[(std::size_t) j], x0[(std::size_t) j] + (float) delta[(std::size_t) j]);
                const float newCost = residuals (rTry);
                if (newCost < cost)
                {
                    improved = true;
                    cost = newCost;
                    r = rTry;
                    lambda = std::max (1.0e-5f, lambda * 0.3f);
                    break;
                }
                for (int j = 0; j < nv; ++j)
                    setVar (vars[(std::size_t) j], x0[(std::size_t) j]);
            }
            lambda *= 8.0f;
        }
        if (!improved) break;
    }

    for (const auto& v : vars)
    {
        auto& b = bands[(std::size_t) v.band];
        if (v.what == 0)
            b.freqHz = std::round (b.freqHz);
        else if (v.what == 1)
            b.gainDb = std::round (b.gainDb * 10.0f) * 0.1f;
        else
            b.q = std::round (b.q * 100.0f) * 0.01f;
    }
}

// Greedy parametric fitter: fits up to `maxNewBands` editable bands (LowShelf / Bells / HighShelf)
// to match `targetDelta` (dB at 31 1/3-oct centres) with minimal residual error.
void fitParametricBands (std::array<BandParams, kMaxBands>& bands, int& slot, int maxSlots,
                         const std::array<float, kThirdOctBands>& targetDelta,
                         const std::array<float, kThirdOctBands>& bandCrest, float maxCutDb, float maxBoostDb,
                         bool allowDynamic, float minOctApart, float minPeakDb = 1.25f)
{
    const int firstSlot = slot;
    auto curResp = evalBandsAtThirdOct (bands, allowDynamic);
    std::array<float, kThirdOctBands> residual{};
    for (std::size_t b = 0; b < kThirdOctBands; ++b)
        residual[b] = targetDelta[b] - curResp[b];

    while (slot < maxSlots && slot < kMaxBands)
    {
        // Find largest remaining residual peak across 50 Hz .. 14 kHz (indices 4..29)
        int bestB = -1;
        float bestMag = minPeakDb; // ignore tiny ripples below minPeakDb
        for (int b = 4; b <= 29; ++b)
        {
            const float r = residual[(std::size_t) b];
            const float mag = std::fabs (r);
            if (mag <= bestMag) continue;
            // Keep bands well separated in log frequency
            bool tooClose = false;
            for (int i = 0; i < slot; ++i)
            {
                if (!bands[(std::size_t) i].active) continue;
                if (bands[(std::size_t) i].shape == BandShape::LowCut ||
                    bands[(std::size_t) i].shape == BandShape::HighCut)
                    continue;
                if (std::fabs (std::log2 (kThirdOctHz[(std::size_t) b] / bands[(std::size_t) i].freqHz)) < minOctApart)
                {
                    tooClose = true;
                    break;
                }
            }
            if (!tooClose)
            {
                bestMag = mag;
                bestB = b;
            }
        }
        if (bestB < 0) break;

        const float rawGain = residual[(std::size_t) bestB];
        // Estimate bandwidth from consecutive same-sign residual neighbours
        int span = 1;
        for (int d = 1; d <= 5; ++d)
        {
            const bool loOk =
                (bestB - d >= 4) && (residual[(std::size_t) (bestB - d)] * rawGain > 0.25f * rawGain * rawGain);
            const bool hiOk =
                (bestB + d <= 29) && (residual[(std::size_t) (bestB + d)] * rawGain > 0.25f * rawGain * rawGain);
            if (loOk) ++span;
            if (hiOk) ++span;
            if (!loOk && !hiOk) break;
        }
        const float bwOct = std::max (0.45f, (float) span * (1.0f / 3.0f));
        float q = clampf (1.41f / bwOct, 0.55f, 3.2f);

        BandParams bp{};
        bp.active = true;
        bp.freqHz = kThirdOctHz[(std::size_t) bestB];
        bp.q = q;

        // Use Shelf when the residual continues to the low or high edge of the spectrum
        const bool lowEdge =
            (bestB <= 7) && (residual[4] * rawGain > 0.0f) && (std::fabs (residual[4]) > 0.5f * bestMag);
        const bool highEdge =
            (bestB >= 25) && (residual[29] * rawGain > 0.0f) && (std::fabs (residual[29]) > 0.5f * bestMag);
        if (lowEdge)
        {
            bp.shape = BandShape::LowShelf;
            bp.q = 0.71f;
            bp.freqHz = clampf (bp.freqHz * 1.25f, 70.0f, 220.0f);
        }
        else if (highEdge)
        {
            bp.shape = BandShape::HighShelf;
            bp.q = 0.71f;
            bp.freqHz = clampf (bp.freqHz * 0.85f, 5000.0f, 12000.0f);
        }
        else
        {
            bp.shape = BandShape::Bell;
        }

        const float g = clampf (rawGain, -maxCutDb, maxBoostDb);
        if (allowDynamic && g < -1.5f && bp.shape == BandShape::Bell && bandCrest[(std::size_t) bestB] > 4.2f)
        {
            // Intermittent mud / harshness: split into gentle static base + dynamic clamp
            bp.gainDb = std::round (g * 0.35f * 10.0f) * 0.1f;
            bp.dynRangeDb = std::round (clampf (g * 0.85f, -maxCutDb, -1.0f) * 10.0f) * 0.1f;
            bp.dynAuto = true;
        }
        else
        {
            bp.gainDb = std::round (g * 10.0f) * 0.1f;
            bp.dynRangeDb = 0.0f;
        }

        bands[(std::size_t) slot++] = bp;

        // Recompute residual after placing this band
        curResp = evalBandsAtThirdOct (bands, allowDynamic);
        for (std::size_t b = 0; b < kThirdOctBands; ++b)
            residual[b] = targetDelta[b] - curResp[b];
    }

    refineBandsLevenbergMarquardt (bands, firstSlot, slot, targetDelta, maxCutDb, maxBoostDb, allowDynamic);
}
} // namespace

LearnTuning& AiEngine::tuning()
{
    static LearnTuning t;
    return t;
}

std::array<float, kNumProfiles> AiEngine::classify (const SignalFeatures& features, SourceProfile& topOut,
                                                    float& confOut)
{
    const auto v = features.toVector();
    std::array<float, model::kFeatDim> z{};
    for (int i = 0; i < model::kFeatDim; ++i)
        z[(std::size_t) i] = clampf ((v[(std::size_t) i] - model::kFeatMean[(std::size_t) i]) /
                                         std::max (model::kFeatStd[(std::size_t) i], 1.0e-5f),
                                     -6.0f, 6.0f);

    std::array<float, model::kClsHidden> h{};
    for (int o = 0; o < model::kClsHidden; ++o)
    {
        float acc = model::kClsB1[(std::size_t) o];
        const std::size_t row = (std::size_t) o * model::kFeatDim;
        for (int i = 0; i < model::kFeatDim; ++i)
            acc += model::kClsW1[row + (std::size_t) i] * z[(std::size_t) i];
        h[(std::size_t) o] = silu (acc);
    }

    std::array<float, kNumProfiles> logits{};
    float maxLogit = -1.0e9f;
    for (int c = 0; c < kNumProfiles; ++c)
    {
        float acc = model::kClsB2[(std::size_t) c];
        const std::size_t row = (std::size_t) c * model::kClsHidden;
        for (int i = 0; i < model::kClsHidden; ++i)
            acc += model::kClsW2[row + (std::size_t) i] * h[(std::size_t) i];
        logits[(std::size_t) c] = acc;
        maxLogit = std::max (maxLogit, acc);
    }

    std::array<float, kNumProfiles> probs{};
    float sumExp = 0.0f;
    for (int c = 0; c < kNumProfiles; ++c)
    {
        probs[(std::size_t) c] = std::exp (logits[(std::size_t) c] - maxLogit);
        sumExp += probs[(std::size_t) c];
    }
    int best = 0;
    for (int c = 0; c < kNumProfiles; ++c)
    {
        probs[(std::size_t) c] /= std::max (sumExp, 1.0e-9f);
        if (probs[(std::size_t) c] > probs[(std::size_t) best]) best = c;
    }
    topOut = (SourceProfile) (best + 1);
    confOut = probs[(std::size_t) best];
    return probs;
}

AiPrediction AiEngine::predictSmartLearn (const SignalFeatures& features, const SpectralProfile& spectrum,
                                          SourceProfile selectedProfile)
{
    AiPrediction pred{};
    if (!features.valid || !spectrum.valid)
    {
        pred.detectedProfile = selectedProfile == SourceProfile::Auto ? SourceProfile::Bus : selectedProfile;
        return pred;
    }

    SourceProfile top = SourceProfile::Bus;
    float conf = 0.0f;
    pred.classProbs = classify (features, top, conf);
    pred.detectedProfile = (selectedProfile == SourceProfile::Auto) ? top : selectedProfile;
    pred.confidence = (selectedProfile == SourceProfile::Auto) ? conf : 1.0f;

    const int cls = std::clamp ((int) pred.detectedProfile - 1, 0, kNumProfiles - 1);
    const auto& cor = model::kSourceCorridors[(std::size_t) cls];
    pred.beforeErrDb = rmsTargetErr (spectrum, cls);
    pred.afterErrDb = pred.beforeErrDb;

    int slot = 0;

    // 1. Sub cleanup HPF: add when meaningful low-end energy sits below the source's safe floor.
    if (cor.safeHpfHz >= 28.0f)
    {
        float subMaxRel = -60.0f;
        float subMaxCor = -60.0f;
        for (std::size_t b = 0; b < kThirdOctBands && kThirdOctHz[b] < cor.safeHpfHz * 0.85f; ++b)
        {
            subMaxRel = std::max (subMaxRel, spectrum.bandRelDb[b]);
            subMaxCor = std::max (subMaxCor, cor.p75[b]);
        }
        const bool nonSubSource = (cor.safeHpfHz >= 50.0f);
        if (subMaxRel > subMaxCor + 5.0f && subMaxRel > -16.0f)
        {
            BandParams hpf{};
            hpf.active = true;
            hpf.shape = BandShape::LowCut;
            hpf.freqHz = cor.safeHpfHz;
            hpf.slopeIdx =
                nonSubSource ? 2 : 3; // 18 dB/oct gentle on instruments/vocals, 24 dB/oct tight on sub rumble
            hpf.q = 0.71f;
            pred.baseBands[(std::size_t) slot++] = hpf;
        }
    }

    // 2. Narrowband resonances (from 4096-pt FFT prominence detector) -> up to 2 surgical dynamic Bell cuts
    int resPlaced = 0;
    for (const auto& pk : spectrum.resonances)
    {
        if (resPlaced >= 2 || slot >= 6) break;
        if (pk.prominenceDb < tuning().resonanceMinProminenceDb || pk.freqHz < 160.0f || pk.freqHz > 10500.0f) continue;
        BandParams bp{};
        bp.active = true;
        bp.shape = BandShape::Bell;
        bp.freqHz = std::round (pk.freqHz);
        bp.q = clampf (3.0f + 0.14f * (pk.prominenceDb - 16.0f), 3.0f, 5.5f);
        const float cut = clampf (-(pk.prominenceDb - 14.0f) * 0.45f, -4.5f, -1.5f);
        bp.gainDb = std::round (cut * 0.25f * 10.0f) * 0.1f;
        bp.dynRangeDb = std::round (cut * 0.85f * 10.0f) * 0.1f;
        bp.dynAuto = true;
        pred.baseBands[(std::size_t) slot++] = bp;
        ++resPlaced;
    }

    // 3. Macro balance from trained CurveModel (or corridor fallback) -> up to t.macroBands bands (total <= 6)
    const auto err = targetCurveError (spectrum, cls);
    const auto& t = tuning();
    const bool allowDynamicMacro = !curve::active().valid;
    fitParametricBands (pred.baseBands, slot, std::min (6, slot + t.macroBands), err, spectrum.bandCrestDb, t.maxCutDb,
                        t.maxBoostDb, allowDynamicMacro, 0.65f, t.minBandGainDb);

    pred.numBands = slot;
    return pred;
}

std::array<float, kThirdOctBands> AiEngine::maskingCarve (const SpectralProfile& mainSpec,
                                                          const SpectralProfile& scSpec)
{
    if (!mainSpec.valid || !scSpec.valid) return {};

    // Psychoacoustic masking (after Hafezi & Reiss, JAES 2015): spread this track's band energies into an
    // excitation pattern on the Bark scale with the cochlea's asymmetric slopes (-25 dB/Bark below a masker,
    // only -10 dB/Bark above it, so low mud masks a vocal's presence far more than the reverse). Where that
    // excitation comes within reach of the sidechain's (the lead's) own level, the lead is being masked, and
    // the cut goes on the band of THIS track that contributes most to it (cut the masker, never boost the lead).
    auto bark = [] (float f)
    { return 13.0f * std::atan (0.00076f * f) + 3.5f * std::atan ((f / 7500.0f) * (f / 7500.0f)); };
    std::array<float, kThirdOctBands> z{};
    for (std::size_t b = 0; b < kThirdOctBands; ++b)
        z[b] = bark (kThirdOctHz[b]);
    auto spreadDb = [&] (std::size_t maskee, std::size_t masker)
    {
        const float dz = z[maskee] - z[masker];
        return dz >= 0.0f ? -10.0f * dz : 25.0f * dz;
    };

    float leadPeakRel = -60.0f; // where the lead's own energy is concentrated matters most for its clarity
    for (std::size_t i = 4; i <= 27; ++i)
        leadPeakRel = std::max (leadPeakRel, scSpec.bandRelDb[i]);

    std::array<float, kThirdOctBands> clash{};
    std::array<int, kThirdOctBands> masker{};
    for (std::size_t i = 4; i <= 27; ++i) // 50 Hz .. 10 kHz maskees
    {
        masker[i] = -1;
        const float sAbs = scSpec.bandAbsDb[i];
        if (sAbs < -52.0f || scSpec.bandRelDb[i] < -14.0f) continue; // the lead has little to lose here

        double excitation = 0.0;
        float bestContrib = -200.0f;
        for (std::size_t j = 2; j <= 29; ++j)
        {
            if (mainSpec.bandAbsDb[j] < -60.0f) continue;
            const float contrib = mainSpec.bandAbsDb[j] + spreadDb (i, j);
            excitation += std::pow (10.0, 0.1 * contrib);
            if (contrib > bestContrib && j >= 4 && j <= 27 && mainSpec.bandAbsDb[j] > -52.0f &&
                mainSpec.bandRelDb[j] > -18.0f)
            {
                bestContrib = contrib;
                masker[i] = (int) j;
            }
        }
        if (masker[i] < 0 || excitation <= 0.0) continue;

        // Masking margin: how far this track's excitation reaches above (or within 12 dB below) the lead;
        // partial masking already dulls a lead that sits only ~10 dB above the masker's excitation.
        const float margin = 10.0f * (float) std::log10 (excitation) - sAbs;
        const float fz = kThirdOctHz[i];
        const float weight = (fz >= 400.0f && fz <= 5000.0f) ? 1.25f : (fz <= 125.0f ? 1.15f : 0.90f);
        // Power share relative to the lead's strongest band: bands 10 dB under it count 1/10
        const float leadRelevance = std::pow (10.0f, 0.1f * (scSpec.bandRelDb[i] - leadPeakRel));
        if (leadRelevance < 0.05f) continue; // > 13 dB under the lead's own peak: not what makes it audible
        clash[i] = clampf (margin + 12.0f, 0.0f, 24.0f) * leadRelevance * weight;
    }

    // Accumulate each maskee's score on the masker band that causes it
    std::array<float, kThirdOctBands> carve{};
    for (std::size_t i = 4; i <= 27; ++i)
        if (masker[i] >= 0) carve[(std::size_t) masker[i]] += clash[i];
    return carve;
}

SpectralProfile AiEngine::profileFromBandDb (const std::array<float, kThirdOctBands>& absDb)
{
    SpectralProfile p{};
    double coreMean = 0.0, fallbackMean = 0.0;
    int coreCount = 0, fallbackCount = 0;
    float maxBandDb = -120.0f;
    for (std::size_t b = 0; b < kThirdOctBands; ++b)
    {
        const float v = std::isfinite (absDb[b]) ? std::clamp (absDb[b], -120.0f, 24.0f) : -120.0f;
        p.bandAbsDb[b] = v;
        maxBandDb = std::max (maxBandDb, v);
        if (kThirdOctHz[b] >= 125.0f && kThirdOctHz[b] <= 8000.0f && v > -90.0f)
        {
            coreMean += v;
            ++coreCount;
        }
        if (v > -75.0f)
        {
            fallbackMean += v;
            ++fallbackCount;
        }
    }
    p.broadbandMeanDb = coreCount > 0 ? (float) (coreMean / (double) coreCount)
                                      : (fallbackCount > 0 ? (float) (fallbackMean / (double) fallbackCount) : -70.0f);
    for (std::size_t b = 0; b < kThirdOctBands; ++b)
        p.bandRelDb[b] = p.bandAbsDb[b] - p.broadbandMeanDb;
    p.valid = maxBandDb > -75.0f;
    return p;
}

AiPrediction AiEngine::predictSmartUnmask (const SpectralProfile& mainSpec, const SpectralProfile& scSpec,
                                           bool triggerFromSidechain)
{
    AiPrediction pred{};
    pred.smartUnmask = true;
    pred.detectedProfile = SourceProfile::Bus;
    pred.confidence = 1.0f;
    if (!mainSpec.valid || !scSpec.valid) return pred;

    const auto carve = maskingCarve (mainSpec, scSpec);

    int slot = 0;
    for (int k = 0; k < 3 && slot < kMaxBands; ++k)
    {
        int bestB = -1;
        float bestScore = 3.0f;
        for (int b = 4; b <= 27; ++b)
        {
            if (carve[(std::size_t) b] <= bestScore) continue;
            bool close = false;
            for (int i = 0; i < slot; ++i)
                if (std::fabs (std::log2 (kThirdOctHz[(std::size_t) b] / pred.baseBands[(std::size_t) i].freqHz)) <
                    0.65f)
                {
                    close = true;
                    break;
                }
            if (!close)
            {
                bestScore = carve[(std::size_t) b];
                bestB = b;
            }
        }
        if (bestB < 0) break;

        BandParams bp{};
        bp.active = true;
        bp.shape = BandShape::Bell;
        bp.freqHz = kThirdOctHz[(std::size_t) bestB];
        bp.gainDb = 0.0f; // pure dynamic carving: 0 dB whenever the trigger is quiet
        bp.q = bp.freqHz < 160.0f ? 1.6f : 1.9f;
        bp.dynRangeDb = std::round (clampf (-2.5f - 0.18f * bestScore, -6.5f, -2.5f) * 10.0f) * 0.1f;
        bp.dynAuto = true;
        bp.dynExtSc = triggerFromSidechain;
        pred.baseBands[(std::size_t) slot++] = bp;
    }

    pred.numBands = slot;
    return pred;
}

AiPrediction AiEngine::matchReference (const SpectralProfile& trackSpec, const SpectralProfile& refSpec,
                                       const std::string& refName)
{
    AiPrediction pred{};
    pred.referenceMatch = true;
    pred.refName = refName;
    if (!trackSpec.valid || !refSpec.valid) return pred;

    std::array<float, kThirdOctBands> rawDelta{};
    for (std::size_t b = 4; b <= 29; ++b)
    {
        if (trackSpec.bandAbsDb[b] < -68.0f && refSpec.bandAbsDb[b] < -68.0f) continue;
        // Softly taper extreme lows/highs so noise floor differences aren't boosted
        const float edgeTaper = (b <= 5 || b >= 28) ? 0.65f : 1.0f;
        rawDelta[b] = clampf ((refSpec.bandRelDb[b] - trackSpec.bandRelDb[b]) * edgeTaper, -9.0f, 9.0f);
    }
    std::array<float, kThirdOctBands> delta{};
    for (std::size_t b = 4; b <= 29; ++b)
        delta[b] = 0.25f * rawDelta[b - 1] + 0.50f * rawDelta[b] + 0.25f * rawDelta[b + 1];

    float beforeSq = 0.0f;
    for (std::size_t b = 5; b <= 28; ++b)
        beforeSq += delta[b] * delta[b];
    pred.beforeErrDb = std::sqrt (beforeSq / 24.0f);

    int slot = 0;
    std::array<float, kThirdOctBands> zeroCrest{};
    fitParametricBands (pred.baseBands, slot, 7, delta, zeroCrest, 9.0f, 9.0f, false, 0.50f);

    const auto fitted = evalBandsAtThirdOct (pred.baseBands, false);
    float afterSq = 0.0f;
    for (std::size_t b = 5; b <= 28; ++b)
    {
        const float d = delta[b] - fitted[b];
        afterSq += d * d;
    }
    pred.afterErrDb = std::sqrt (afterSq / 24.0f);
    pred.numBands = slot;
    return pred;
}

void AiEngine::refineOnAudio (AiPrediction& pred, float intensity, const float* left, const float* right,
                              std::size_t numSamples, double sampleRate, const std::atomic<bool>* shouldStop)
{
    if (left == nullptr || numSamples < 4096 || pred.numBands == 0 || pred.smartUnmask) return;

    const int cls = std::clamp ((int) pred.detectedProfile - 1, 0, kNumProfiles - 1);
    const std::size_t n = std::min<std::size_t> (numSamples, (std::size_t) (12.0 * std::max (8000.0, sampleRate)));

    auto evalScale = [&] (float scale) -> float
    {
        if (shouldStop != nullptr && shouldStop->load (std::memory_order_relaxed)) return pred.beforeErrDb;
        AiPrediction scaledPred = pred;
        if (scale < 0.99f)
        {
            for (auto& b : scaledPred.baseBands)
            {
                if (!b.active || !shapeUsesGain (b.shape)) continue;
                b.gainDb = std::round (b.gainDb * scale * 10.0f) * 0.1f;
                b.dynRangeDb = std::round (b.dynRangeDb * scale * 10.0f) * 0.1f;
            }
        }
        EqEngine eq;
        eq.prepare (sampleRate, false);
        EqParams p{};
        p.bands = applyIntensity (scaledPred, intensity);
        p.autoGain = false;
        eq.setParams (p, true);

        std::vector<float> tl (left, left + n);
        std::vector<float> tr (right != nullptr ? right : left, (right != nullptr ? right : left) + n);
        for (std::size_t pos = 0; pos < n; pos += 512)
        {
            if (shouldStop != nullptr && shouldStop->load (std::memory_order_relaxed)) return pred.beforeErrDb;
            eq.process (tl.data() + pos, tr.data() + pos, std::min<std::size_t> (512, n - pos));
        }

        const auto postSpec = analyzeSpectrum (tl.data(), tr.data(), n, sampleRate, shouldStop);
        return postSpec.valid ? rmsTargetErr (postSpec, cls) : pred.beforeErrDb;
    };

    if (!pred.referenceMatch)
    {
        const float err100 = evalScale (1.0f);
        if (shouldStop != nullptr && shouldStop->load (std::memory_order_relaxed)) return;
        float bestScale = 1.0f;
        float bestErr = err100;
        if (err100 > pred.beforeErrDb * 0.98f)
        {
            // Overshot corridor: check gentler scaling
            for (float s : { 0.70f, 0.45f })
            {
                if (shouldStop != nullptr && shouldStop->load (std::memory_order_relaxed)) return;
                const float e = evalScale (s);
                if (e < bestErr)
                {
                    bestErr = e;
                    bestScale = s;
                }
            }
        }
        if (bestScale < 0.99f)
        {
            for (auto& b : pred.baseBands)
            {
                if (!b.active || !shapeUsesGain (b.shape)) continue;
                b.gainDb = std::round (b.gainDb * bestScale * 10.0f) * 0.1f;
                b.dynRangeDb = std::round (b.dynRangeDb * bestScale * 10.0f) * 0.1f;
            }
        }
        pred.afterErrDb = bestErr;
    }
    pred.testedOnAudio = true;
}

std::array<BandParams, kMaxBands> AiEngine::applyIntensity (const AiPrediction& base, float intensity)
{
    const float k = clampf (intensity, 0.5f, 1.5f);
    auto out = base.baseBands;
    for (auto& b : out)
    {
        if (!b.active) continue;
        if (shapeUsesGain (b.shape))
        {
            b.gainDb = clampf (std::round (b.gainDb * k * 10.0f) * 0.1f, -24.0f, 24.0f);
            b.dynRangeDb = clampf (std::round (b.dynRangeDb * k * 10.0f) * 0.1f, -24.0f, 24.0f);
        }
    }
    return out;
}

std::string AiEngine::explain (const AiPrediction& pred, float intensity)
{
    const auto bands = applyIntensity (pred, intensity);
    std::ostringstream os;

    if (pred.smartUnmask)
    {
        if (pred.numBands == 0)
            return "No major frequency clash found against the external sidechain — leaving the track flat.";
        os << "Smart Unmask: carving ";
        int shown = 0;
        for (const auto& b : bands)
        {
            if (!b.active) continue;
            if (shown++ > 0) os << ", ";
            os << fmtDb (b.dynRangeDb) << " dyn at " << fmtHz (b.freqHz);
        }
        os << (bands[0].dynExtSc ? " whenever the sidechain plays." : " whenever this track crowds the other one.");
        return os.str();
    }

    if (pred.referenceMatch)
    {
        char buf[160];
        std::snprintf (buf, sizeof (buf), "Matched %s with %d editable bands (tonal diff %.1f dB -> %.1f dB).",
                       pred.refName.empty() ? "reference" : pred.refName.c_str(), pred.numBands, pred.beforeErrDb,
                       pred.afterErrDb);
        return buf;
    }

    os << profileName (pred.detectedProfile) << ": ";
    if (pred.numBands == 0)
    {
        os << "already sits cleanly inside the natural tonal balance — no bands needed.";
        return os.str();
    }

    int shown = 0;
    for (const auto& b : bands)
    {
        if (!b.active) continue;
        if (shown >= 4) break;
        if (shown++ > 0) os << ", ";
        if (b.shape == BandShape::LowCut)
            os << fmtHz (b.freqHz) << " low cut";
        else if (b.shape == BandShape::HighCut)
            os << fmtHz (b.freqHz) << " high cut";
        else if (std::fabs (b.dynRangeDb) > 0.5f)
            os << fmtDb (b.dynRangeDb) << " dyn at " << fmtHz (b.freqHz);
        else
            os << fmtDb (b.gainDb)
               << (b.shape == BandShape::LowShelf || b.shape == BandShape::HighShelf ? " shelf at " : " at ")
               << fmtHz (b.freqHz);
    }
    os << ".";
    if (pred.testedOnAudio) os << " Tested on your audio.";
    return os.str();
}
} // namespace justeq
