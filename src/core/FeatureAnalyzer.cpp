// Shared by the just plug-ins: edit justAudio/shared/src/core/FeatureAnalyzer.cpp, then run python3 shared/sync.py.
#include "FeatureAnalyzer.h"
#include "AnalysisMath.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <xsimd/xsimd.hpp>

namespace justeq
{
namespace
{
using namespace analysis;
} // namespace

void FeatureAnalyzerCore::prepare (double sampleRate)
{
    sr = std::isfinite (sampleRate) ? std::clamp (sampleRate, 8000.0, 768000.0) : 48000.0;
    samplesPerFrame = std::max (64, (int) std::round (sr * 0.010)); // 10 ms frames
    learnFrames.reserve (learnFrameLimit);
    setupFilters();
    reset();
}

void FeatureAnalyzerCore::setupFilters()
{
    const auto kw = kWeightingCoefficients (sr);
    auto setFromArray = [] (BiquadD& b, const std::array<double, 5>& a)
    {
        b.b0 = a[0];
        b.b1 = a[1];
        b.b2 = a[2];
        b.a1 = a[3];
        b.a2 = a[4];
    };
    setFromArray (kwShelfL, kw[0]);
    setFromArray (kwShelfR, kw[0]);
    setFromArray (kwHpL, kw[1]);
    setFromArray (kwHpR, kw[1]);

    auto makeLowPass = [this] (double fc)
    {
        BiquadD b;
        const double f = std::min (fc, 0.45 * sr);
        const double w0 = 2.0 * std::numbers::pi * f / sr;
        const double cosw = std::cos (w0), alpha = std::sin (w0) / std::numbers::sqrt2;
        const double a0 = 1.0 + alpha;
        b.b0 = ((1.0 - cosw) * 0.5) / a0;
        b.b1 = (1.0 - cosw) / a0;
        b.b2 = b.b0;
        b.a1 = (-2.0 * cosw) / a0;
        b.a2 = (1.0 - alpha) / a0;
        return b;
    };
    auto makeHighPass = [this] (double fc)
    {
        BiquadD b;
        const double f = std::min (fc, 0.45 * sr);
        const double w0 = 2.0 * std::numbers::pi * f / sr;
        const double cosw = std::cos (w0), alpha = std::sin (w0) / std::numbers::sqrt2;
        const double a0 = 1.0 + alpha;
        b.b0 = ((1.0 + cosw) * 0.5) / a0;
        b.b1 = -(1.0 + cosw) / a0;
        b.b2 = b.b0;
        b.a1 = (-2.0 * cosw) / a0;
        b.a2 = (1.0 - alpha) / a0;
        return b;
    };

    // Octave band-passes (RBJ, 0 dB peak, Q = sqrt 2): 80, 160, 315, 630, 1250, 2500, 5000, 10000 Hz.
    static constexpr double centres[SignalFeatures::kBands]{
        80.0, 160.0, 315.0, 630.0, 1250.0, 2500.0, 5000.0, 10000.0
    };
    for (std::size_t b = 0; b < SignalFeatures::kBands; ++b)
    {
        const double w0 = 2.0 * std::numbers::pi * std::min (centres[b], 0.42 * sr) / sr;
        const double alpha = std::sin (w0) / (2.0 * std::numbers::sqrt2);
        const double a0 = 1.0 + alpha;
        bandB0[b] = alpha / a0;
        bandA1[b] = -2.0 * std::cos (w0) / a0;
        bandA2[b] = (1.0 - alpha) / a0;
    }

    lpSub = makeLowPass (150.0);
    bpMidHp = makeHighPass (250.0);
    bpMidLp = makeLowPass (3500.0);
    hpHigh = makeHighPass (4000.0);
}

void FeatureAnalyzerCore::reset()
{
    sampleCountInFrame = 0;
    current = {};
    kwShelfL.reset();
    kwShelfR.reset();
    kwHpL.reset();
    kwHpR.reset();
    lpSub.reset();
    bpMidHp.reset();
    bpMidLp.reset();
    hpHigh.reset();
    bandZ1.fill (0.0);
    bandZ2.fill (0.0);
    lastMid = 0.0;
    ringWrite = 0;
    ringFilled = 0;
    resetLearn();
}

void FeatureAnalyzerCore::resetLearn() { learnFrames.clear(); }

int FeatureAnalyzerCore::pushSamples (const float* left, const float* right, std::size_t numSamples)
{
    if (left == nullptr || numSamples == 0) return 0;
    int completed = 0;
    for (std::size_t i = 0; i < numSamples; ++i)
    {
        const double l = std::isfinite (left[i]) ? std::clamp ((double) left[i], -1.0e6, 1.0e6) : 0.0;
        const double r =
            right != nullptr ? (std::isfinite (right[i]) ? std::clamp ((double) right[i], -1.0e6, 1.0e6) : 0.0) : l;

        const double kwL = kwHpL.process (kwShelfL.process (l));
        const double kwR = kwHpR.process (kwShelfR.process (r));
        current.kWeightedMeanSq += kwL * kwL + kwR * kwR;

        const double rawSq = 0.5 * (l * l + r * r);
        current.rawMeanSq += rawSq;
        current.peakLin = std::max (current.peakLin, std::max (std::fabs (l), std::fabs (r)));

        const double mid = 0.5 * (l + r);
        const double side = 0.5 * (l - r);
        current.midChanSq += mid * mid;
        current.sideChanSq += side * side;

        const double sub = lpSub.process (mid);
        const double midBand = bpMidLp.process (bpMidHp.process (mid));
        const double high = hpHigh.process (mid);
        current.subSq += sub * sub;
        current.midSq += midBand * midBand;
        current.highSq += high * high;
        using Batch = xsimd::batch<double>;
        static_assert (SignalFeatures::kBands % Batch::size == 0);
        const auto clean = [] (Batch state) { return xsimd::select (xsimd::abs (state) < Batch (1.0e-25), Batch (0.0), state); };
        for (std::size_t b = 0; b < SignalFeatures::kBands; b += Batch::size)
        {
            const auto input = Batch::load_unaligned (bandB0.data() + b) * Batch (mid);
            const auto y = input + Batch::load_unaligned (bandZ1.data() + b);
            clean (Batch::load_unaligned (bandZ2.data() + b) - Batch::load_unaligned (bandA1.data() + b) * y)
                .store_unaligned (bandZ1.data() + b);
            clean (-input - Batch::load_unaligned (bandA2.data() + b) * y).store_unaligned (bandZ2.data() + b);
            (Batch::load_unaligned (current.bandSq.data() + b) + y * y).store_unaligned (current.bandSq.data() + b);
        }
        if ((mid >= 0.0) != (lastMid >= 0.0)) ++current.zeroCrossings;
        lastMid = mid;

        if (++sampleCountInFrame >= samplesPerFrame)
        {
            commitFrame();
            ++completed;
        }
    }
    return completed;
}

void FeatureAnalyzerCore::commitFrame()
{
    const double invN = 1.0 / (double) samplesPerFrame;
    FrameStats stats{};
    stats.kWeightedMeanSq = (float) (current.kWeightedMeanSq * invN);
    stats.rawMeanSq = (float) (current.rawMeanSq * invN);
    stats.peakLin = (float) current.peakLin;
    stats.subSq = (float) (current.subSq * invN);
    stats.midSq = (float) (current.midSq * invN);
    stats.highSq = (float) (current.highSq * invN);
    stats.midChanSq = (float) (current.midChanSq * invN);
    stats.sideChanSq = (float) (current.sideChanSq * invN);
    for (std::size_t b = 0; b < SignalFeatures::kBands; ++b)
        stats.bandSq[b] = (float) (current.bandSq[b] * invN);
    stats.zeroCrossings = current.zeroCrossings;

    ring[ringWrite] = stats;
    ringWrite = (ringWrite + 1) % kRingSize;
    ringFilled = std::min (kRingSize, ringFilled + 1);

    if (learnFrames.size() < learnFrameLimit && sqToDb (stats.rawMeanSq) > -58.0f) learnFrames.push_back (stats);

    current = {};
    sampleCountInFrame = 0;
}

SignalFeatures FeatureAnalyzerCore::computeLearnFeatures() const
{
    if (learnFrames.empty()) return {};
    return summarize (learnFrames.data(), learnFrames.size());
}

SignalFeatures FeatureAnalyzerCore::computeRecentFeatures (int windowFrames) const
{
    const std::size_t n = std::min<std::size_t> (ringFilled, (std::size_t) std::max (1, windowFrames));
    if (n == 0) return {};

    std::vector<FrameStats> ordered (n);
    const std::size_t start = (ringWrite + kRingSize - n) % kRingSize;
    for (std::size_t i = 0; i < n; ++i)
        ordered[i] = ring[(start + i) % kRingSize];
    return summarize (ordered.data(), ordered.size());
}

float FeatureAnalyzerCore::recentLufs (int windowFrames) const
{
    const std::size_t n = std::min<std::size_t> (ringFilled, (std::size_t) std::max (1, windowFrames));
    if (n == 0) return -70.0f;
    double sumKw = 0.0;
    const std::size_t start = (ringWrite + kRingSize - n) % kRingSize;
    for (std::size_t i = 0; i < n; ++i)
        sumKw += ring[(start + i) % kRingSize].kWeightedMeanSq;
    const double meanKw = sumKw / (double) n;
    return std::max (-70.0f, (float) (-0.691 + 10.0 * std::log10 (std::max (1.0e-12, meanKw))));
}

float FeatureAnalyzerCore::recentPeakDb (int windowFrames) const
{
    const std::size_t n = std::min<std::size_t> (ringFilled, (std::size_t) std::max (1, windowFrames));
    if (n == 0) return -100.0f;
    float peak = 0.0f;
    const std::size_t start = (ringWrite + kRingSize - n) % kRingSize;
    for (std::size_t i = 0; i < n; ++i)
        peak = std::max (peak, ring[(start + i) % kRingSize].peakLin);
    return linToDb (peak);
}

SignalFeatures FeatureAnalyzerCore::summarize (const FrameStats* frames, std::size_t count)
{
    SignalFeatures out{};
    if (count == 0) return out;

    // 1. Collect active frames (> -58 dBFS) and frame dB envelope.
    std::vector<float> activeDb;
    activeDb.reserve (count);
    std::vector<float> allDb (count);

    float maxPeak = 0.0f;
    double sumActiveRawSq = 0.0;
    double sumSub = 0.0, sumMid = 0.0, sumHigh = 0.0, sumMidChan = 0.0, sumSideChan = 0.0;

    for (std::size_t i = 0; i < count; ++i)
    {
        const auto& f = frames[i];
        const float db = sqToDb (f.rawMeanSq);
        allDb[i] = db;
        maxPeak = std::max (maxPeak, f.peakLin);

        if (db > -58.0f)
        {
            activeDb.push_back (db);
            sumActiveRawSq += f.rawMeanSq;
            sumSub += f.subSq;
            sumMid += f.midSq;
            sumHigh += f.highSq;
            sumMidChan += f.midChanSq;
            sumSideChan += f.sideChanSq;
        }
    }

    if (activeDb.size() < 4) return out;

    out.valid = true;
    out.peakDb = linToDb (maxPeak);

    float tailPeak = 0.0f;
    const std::size_t tailStart = count > 8 ? count - 8 : 0;
    for (std::size_t i = tailStart; i < count; ++i)
        tailPeak = std::max (tailPeak, frames[i].peakLin);
    out.tailPeakDb = linToDb (tailPeak);

    // 2. BS.1770-4 gated loudness using 400 ms (40-frame) blocks stepped by 100 ms (10 frames),
    //    falling back to active frames when window < 400 ms (e.g. short Auto-Ride check).
    std::vector<double> blocks;
    if (count >= 40)
    {
        for (std::size_t i = 0; i + 40 <= count; i += 10)
        {
            double s = 0.0;
            for (std::size_t k = 0; k < 40; ++k)
                s += frames[i + k].kWeightedMeanSq;
            s /= 40.0;
            if (-0.691 + 10.0 * std::log10 (std::max (s, 1.0e-12)) > -70.0) blocks.push_back (s);
        }
    }
    else
    {
        for (std::size_t i = 0; i < count; ++i)
            if (-0.691 + 10.0 * std::log10 (std::max ((double) frames[i].kWeightedMeanSq, 1.0e-12)) > -70.0)
                blocks.push_back (frames[i].kWeightedMeanSq);
    }

    if (!blocks.empty())
    {
        double mean1 = 0.0;
        for (double b : blocks)
            mean1 += b;
        mean1 /= (double) blocks.size();
        const double relGate = mean1 * 0.1; // -10 LU relative gate
        double mean2 = 0.0;
        int n2 = 0;
        for (double b : blocks)
            if (b >= relGate)
            {
                mean2 += b;
                ++n2;
            }
        const double finalKw = n2 > 0 ? mean2 / n2 : mean1;
        out.lufsIntegrated = (float) (-0.691 + 10.0 * std::log10 (std::max (finalKw, 1.0e-12)));
    }
    else
    {
        out.lufsIntegrated = -70.0f;
    }

    // 3. Percentiles, crest factor, dynamic spread.
    std::sort (activeDb.begin(), activeDb.end());
    out.rmsP10Db = percentileSorted (activeDb, 0.10f);
    out.rmsP50Db = percentileSorted (activeDb, 0.50f);
    out.rmsP90Db = percentileSorted (activeDb, 0.90f);

    const float overallRmsDb = sqToDb (sumActiveRawSq / (double) activeDb.size());
    out.crestDb = std::max (0.0f, out.peakDb - overallRmsDb);
    out.dynamicSpreadDb = std::max (0.0f, out.rmsP90Db - out.rmsP10Db);

    // 4. Transient density, attack sharpness, and post-peak decay rate on 10 ms dB trajectory.
    int onsets = 0;
    int cooldown = 0;
    double sumOnsetJump = 0.0;
    double sumDecay = 0.0;
    int decayCount = 0;

    for (std::size_t i = 1; i < count; ++i)
    {
        if (cooldown > 0) --cooldown;
        if (allDb[i] <= -58.0f && allDb[i - 1] <= -58.0f) continue;

        const float diff = allDb[i] - allDb[i - 1];
        if (diff > 3.2f && allDb[i] > out.rmsP10Db && cooldown == 0)
        {
            ++onsets;
            cooldown = 5; // 50 ms refractory window
            float jump = diff;
            if (i + 1 < count) jump = std::max (jump, allDb[i + 1] - allDb[i - 1]);
            sumOnsetJump += jump;
        }
        else if (diff < -0.4f && allDb[i - 1] > -55.0f)
        {
            sumDecay += -diff;
            ++decayCount;
        }
    }

    const float activeSeconds = std::max (0.05f, (float) activeDb.size() * 0.010f);
    out.transientDensity = (float) onsets / activeSeconds;
    out.attackSharpness = onsets > 0 ? (float) (sumOnsetJump / onsets) : 1.5f;
    out.decayRate = decayCount > 0 ? (float) (sumDecay / decayCount) : 1.0f;

    // 5. Spectral balance & stereo width.
    const double broadband = std::max (sumMidChan, sumSub + sumMid + sumHigh) + 1.0e-12;
    out.subEnergyRatio = (float) std::clamp (sumSub / broadband, 0.0, 1.0);
    out.midEnergyRatio = (float) std::clamp (sumMid / broadband, 0.0, 1.0);
    out.highEnergyRatio = (float) std::clamp (sumHigh / broadband, 0.0, 1.0);
    out.stereoWidth = (float) std::clamp (sumSideChan / (sumMidChan + sumSideChan + 1.0e-12), 0.0, 1.0);

    // 6. Tone: band shape, how fast it changes, noisiness, and level wobble (active frames only).
    constexpr std::size_t B = SignalFeatures::kBands;
    std::array<double, B> bandSum{};
    std::array<float, B> prevShape{};
    bool havePrev = false;
    double fluxSum = 0.0, zcrSum = 0.0, zcrSq = 0.0;
    int fluxCount = 0, zcrCount = 0;
    std::vector<float> envDb;
    envDb.reserve (activeDb.size());
    const float msPerFrame = 10.0f; // frames are 10 ms
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto& f = frames[i];
        if (allDb[i] <= -58.0f)
        {
            havePrev = false;
            continue;
        }
        double total = 1.0e-12;
        for (std::size_t b = 0; b < B; ++b)
        {
            bandSum[b] += f.bandSq[b];
            total += f.bandSq[b];
        }
        std::array<float, B> shape{};
        for (std::size_t b = 0; b < B; ++b)
            shape[b] = std::max (-60.0f, sqToDb (f.bandSq[b] / total));
        if (havePrev)
        {
            double d = 0.0;
            for (std::size_t b = 0; b < B; ++b)
                d += std::fabs (shape[b] - prevShape[b]);
            fluxSum += d / B;
            ++fluxCount;
        }
        prevShape = shape;
        havePrev = true;
        const double zcr = f.zeroCrossings / (double) msPerFrame;
        zcrSum += zcr;
        zcrSq += zcr * zcr;
        ++zcrCount;
        envDb.push_back (allDb[i]);
    }
    double bandTotal = 1.0e-12;
    for (double v : bandSum)
        bandTotal += v;
    for (std::size_t b = 0; b < B; ++b)
        out.bandShapeDb[b] = std::max (-60.0f, sqToDb (bandSum[b] / bandTotal));
    out.spectralFlux = fluxCount > 0 ? (float) (fluxSum / fluxCount) : 0.0f;
    if (zcrCount > 0)
    {
        const double m = zcrSum / zcrCount;
        out.zcrMean = (float) m;
        out.zcrSpread = (float) std::sqrt (std::max (0.0, zcrSq / zcrCount - m * m));
    }
    double wobble = 0.0;
    for (std::size_t i = 0; i < envDb.size(); ++i)
    {
        const std::size_t lo = i >= 12 ? i - 12 : 0, hi = std::min (envDb.size(), i + 13);
        double avg = 0.0;
        for (std::size_t k = lo; k < hi; ++k)
            avg += envDb[k];
        avg /= (double) (hi - lo);
        wobble += (envDb[i] - avg) * (envDb[i] - avg);
    }
    out.modulationDb = envDb.empty() ? 0.0f : (float) std::sqrt (wobble / (double) envDb.size());

    return out;
}
} // namespace justeq
