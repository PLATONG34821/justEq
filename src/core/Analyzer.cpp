#include "Analyzer.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace justeq
{
namespace
{
constexpr float kMinLin = 1.0e-6f;

inline float sqToDb (double meanSq) { return (float) (10.0 * std::log10 (std::max (meanSq, 1.0e-12))); }
inline float linToDb (float lin) { return 20.0f * std::log10 (std::max (lin, kMinLin)); }

float percentileSorted (const std::vector<float>& sorted, float p)
{
    if (sorted.empty()) return -70.0f;
    const float idx = std::clamp (p * (float) (sorted.size() - 1), 0.0f, (float) (sorted.size() - 1));
    const std::size_t lo = (std::size_t) std::floor (idx);
    const std::size_t hi = std::min (sorted.size() - 1, lo + 1);
    const float frac = idx - (float) lo;
    return sorted[lo] * (1.0f - frac) + sorted[hi] * frac;
}

// In-place radix-2 Cooley-Tukey FFT (power-of-two N).
void fftRadix2 (std::vector<std::complex<double>>& a)
{
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i)
    {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) std::swap (a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * std::numbers::pi / (double) len;
        const std::complex<double> wlen (std::cos (ang), std::sin (ang));
        for (std::size_t i = 0; i < n; i += len)
        {
            std::complex<double> w (1.0, 0.0);
            const std::size_t half = len >> 1;
            for (std::size_t j = 0; j < half; ++j)
            {
                const auto u = a[i + j];
                const auto v = a[i + j + half] * w;
                a[i + j] = u + v;
                a[i + j + half] = u - v;
                w *= wlen;
            }
        }
    }
}
} // namespace

std::array<std::array<double, 5>, 2> kWeightingCoefficients (double fs)
{
    std::array<std::array<double, 5>, 2> c{};
    {
        const double G = 3.999843853973347, f0 = 1681.974450955533, Q = 0.7071752369554196;
        const double K = std::tan (std::numbers::pi * f0 / fs);
        const double Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        c[0] = { (Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0,
                 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0 };
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan (std::numbers::pi * f0 / fs);
        const double a0 = 1.0 + K / Q + K * K;
        c[1] = { 1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0 };
    }
    return c;
}

SpectralProfile analyzeSpectrum (const float* left, const float* right, std::size_t numSamples, double sampleRate,
                                 const std::atomic<bool>* shouldStop)
{
    SpectralProfile out{};
    out.bandRelDb.fill (-60.0f);
    out.bandAbsDb.fill (-100.0f);
    out.bandCrestDb.fill (0.0f);

    const double sr = std::max (8000.0, sampleRate);
    constexpr std::size_t kN = 4096;
    constexpr std::size_t kHop = 2048;
    constexpr std::size_t kBins = kN / 2;
    if (left == nullptr || numSamples < kN) return out;

    std::vector<double> win (kN);
    double winNorm = 0.0;
    for (std::size_t i = 0; i < kN; ++i)
    {
        win[i] = 0.5 * (1.0 - std::cos (2.0 * std::numbers::pi * (double) i / (double) kN));
        winNorm += win[i] * win[i];
    }
    const double scale = 2.0 / (winNorm * (double) kN); // Parseval power scale for one-sided spectrum

    const double binHz = sr / (double) kN;
    const double nyquist = 0.495 * sr;
    const double bandEdgeFactor = std::pow (2.0, 1.0 / 6.0); // +/- 1/6 octave around each 1/3-oct centre
    std::array<std::pair<std::size_t, std::size_t>, kThirdOctBands> bandBinRange{};
    std::array<bool, kThirdOctBands> bandValid{};
    for (std::size_t b = 0; b < kThirdOctBands; ++b)
    {
        const double loHz = (double) kThirdOctHz[b] / bandEdgeFactor;
        const double hiHz = (double) kThirdOctHz[b] * bandEdgeFactor;
        if (loHz >= nyquist)
        {
            bandValid[b] = false;
            continue;
        }
        bandValid[b] = true;
        const std::size_t b0 = (std::size_t) std::clamp ((int) std::floor (loHz / binHz), 1, (int) kBins - 1);
        const std::size_t b1 =
            (std::size_t) std::clamp ((int) std::ceil (std::min (hiHz, nyquist) / binHz), (int) b0, (int) kBins - 1);
        bandBinRange[b] = { b0, b1 };
    }

    std::vector<double> avgBinPower (kBins, 0.0);
    std::array<std::vector<float>, kThirdOctBands> frameBandDb;
    std::vector<std::complex<double>> buf (kN);
    int activeFrames = 0;

    for (std::size_t pos = 0; pos + kN <= numSamples; pos += kHop)
    {
        if (shouldStop != nullptr && shouldStop->load (std::memory_order_relaxed)) return out;

        double frameSq = 0.0;
        for (std::size_t i = 0; i < kN; ++i)
        {
            const double l = std::isfinite (left[pos + i]) ? (double) left[pos + i] : 0.0;
            const double r = right != nullptr ? (std::isfinite (right[pos + i]) ? (double) right[pos + i] : 0.0) : l;
            const double m = 0.5 * (l + r);
            frameSq += m * m;
            buf[i] = { m * win[i], 0.0 };
        }
        frameSq /= (double) kN;
        if (sqToDb (frameSq) < -58.0f) continue;

        fftRadix2 (buf);
        ++activeFrames;

        for (std::size_t k = 1; k < kBins; ++k)
            avgBinPower[k] += std::norm (buf[k]) * scale;

        for (std::size_t b = 0; b < kThirdOctBands; ++b)
        {
            if (!bandValid[b]) continue;
            double bp = 0.0;
            for (std::size_t k = bandBinRange[b].first; k <= bandBinRange[b].second; ++k)
                bp += std::norm (buf[k]) * scale;
            frameBandDb[b].push_back (sqToDb (bp));
        }
    }

    if (activeFrames < 2) return out;

    const double invFrames = 1.0 / (double) activeFrames;
    for (std::size_t k = 1; k < kBins; ++k)
        avgBinPower[k] *= invFrames;

    for (std::size_t b = 0; b < kThirdOctBands; ++b)
    {
        if (!bandValid[b]) continue;
        double bp = 0.0;
        for (std::size_t k = bandBinRange[b].first; k <= bandBinRange[b].second; ++k)
            bp += avgBinPower[k];
        out.bandAbsDb[b] = sqToDb (bp);
        auto& v = frameBandDb[b];
        std::sort (v.begin(), v.end());
        out.bandCrestDb[b] = std::max (0.0f, percentileSorted (v, 0.90f) - percentileSorted (v, 0.50f));
    }

    // Normalize bandRelDb around the perceptual core (bands 8..26 = 125 Hz..8 kHz).
    double coreMean = 0.0;
    int coreCount = 0;
    for (std::size_t b = 8; b <= 26; ++b)
    {
        if (out.bandAbsDb[b] > -90.0f)
        {
            coreMean += out.bandAbsDb[b];
            ++coreCount;
        }
    }
    out.broadbandMeanDb = coreCount > 0 ? (float) (coreMean / coreCount) : -70.0f;
    for (std::size_t b = 0; b < kThirdOctBands; ++b)
        out.bandRelDb[b] = out.bandAbsDb[b] - out.broadbandMeanDb;

    // Narrowband resonance prominence detector across 120 Hz..12 kHz:
    // Compare each local FFT peak against the median power in a +/- 1/3-octave window.
    std::vector<float> binDb (kBins, -120.0f);
    for (std::size_t k = 1; k < kBins; ++k)
        binDb[k] = sqToDb (avgBinPower[k]);

    const std::size_t kMinBin = (std::size_t) std::max (2, (int) std::ceil (120.0 / binHz));
    const std::size_t kMaxBin = (std::size_t) std::min ((int) kBins - 3, (int) std::floor (12000.0 / binHz));
    std::vector<float> neigh;
    neigh.reserve (256);

    for (std::size_t k = kMinBin; k <= kMaxBin; ++k)
    {
        if (binDb[k] < out.broadbandMeanDb - 24.0f) continue;
        if (binDb[k] < binDb[k - 1] || binDb[k] < binDb[k + 1]) continue;

        const double fk = (double) k * binHz;
        const std::size_t n0 = (std::size_t) std::max (1, (int) std::floor (fk * 0.78 / binHz));
        const std::size_t n1 = (std::size_t) std::min ((int) kBins - 1, (int) std::ceil (fk * 1.28 / binHz));
        neigh.clear();
        for (std::size_t j = n0; j <= n1; ++j)
            if (j < k - 1 || j > k + 1) neigh.push_back (binDb[j]);
        if (neigh.size() < 4) continue;
        std::nth_element (neigh.begin(), neigh.begin() + (std::ptrdiff_t) (neigh.size() / 2), neigh.end());
        const float localMed = neigh[neigh.size() / 2];
        const float prom = binDb[k] - localMed;

        if (prom >= 6.5f)
        {
            // Find nearest 1/3-oct band for temporal crest estimate
            std::size_t bestB = 0;
            float bestDist = 1.0e9f;
            for (std::size_t b = 0; b < kThirdOctBands; ++b)
            {
                const float d = std::fabs (std::log2 ((float) fk / kThirdOctHz[b]));
                if (d < bestDist)
                {
                    bestDist = d;
                    bestB = b;
                }
            }
            out.resonances.push_back ({ (float) fk, prom, binDb[k], out.bandCrestDb[bestB] });
        }
    }

    // Sort by prominence descending and keep well-separated peaks (> 1/3 octave apart).
    std::sort (out.resonances.begin(), out.resonances.end(),
               [] (const ResonancePeak& a, const ResonancePeak& b) { return a.prominenceDb > b.prominenceDb; });
    std::vector<ResonancePeak> filtered;
    for (const auto& pk : out.resonances)
    {
        bool close = false;
        for (const auto& kept : filtered)
            if (std::fabs (std::log2 (pk.freqHz / kept.freqHz)) < 0.35f)
            {
                close = true;
                break;
            }
        if (!close)
        {
            filtered.push_back (pk);
            if (filtered.size() >= 6) break;
        }
    }
    out.resonances = std::move (filtered);
    out.valid = true;
    return out;
}

// ============================================================================ FeatureAnalyzer
void FeatureAnalyzer::prepare (double sampleRate)
{
    sr = std::max (8000.0, sampleRate);
    samplesPerFrame = std::max (64, (int) std::round (sr * 0.010));
    learnFrames.reserve (kMaxLearnFrames);
    setupFilters();
    reset();
}

void FeatureAnalyzer::setupFilters()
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

    auto makeLP = [this] (double fc)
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
    auto makeHP = [this] (double fc)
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

    static constexpr double centres[SignalFeatures::kBands]{
        80.0, 160.0, 315.0, 630.0, 1250.0, 2500.0, 5000.0, 10000.0
    };
    for (std::size_t b = 0; b < SignalFeatures::kBands; ++b)
    {
        auto& f = bandFilters[b];
        const double w0 = 2.0 * std::numbers::pi * std::min (centres[b], 0.42 * sr) / sr;
        const double alpha = std::sin (w0) / (2.0 * std::numbers::sqrt2);
        const double a0 = 1.0 + alpha;
        f.b0 = alpha / a0;
        f.b1 = 0.0;
        f.b2 = -alpha / a0;
        f.a1 = -2.0 * std::cos (w0) / a0;
        f.a2 = (1.0 - alpha) / a0;
    }

    lpSub = makeLP (150.0);
    bpMidHp = makeHP (250.0);
    bpMidLp = makeLP (3500.0);
    hpHigh = makeHP (4000.0);
}

void FeatureAnalyzer::reset()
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
    for (auto& f : bandFilters)
        f.reset();
    lastMid = 0.0;
    ringWrite = 0;
    ringFilled = 0;
    resetLearn();
}

void FeatureAnalyzer::resetLearn() { learnFrames.clear(); }

int FeatureAnalyzer::pushSamples (const float* left, const float* right, std::size_t numSamples)
{
    int completed = 0;
    for (std::size_t i = 0; i < numSamples; ++i)
    {
        const double l = std::isfinite (left[i]) ? (double) left[i] : 0.0;
        const double r = right != nullptr ? (std::isfinite (right[i]) ? (double) right[i] : 0.0) : l;

        const double kwL = kwHpL.process (kwShelfL.process (l));
        const double kwR = kwHpR.process (kwShelfR.process (r));
        current.kWeightedMeanSq += (float) (kwL * kwL + kwR * kwR);

        const double rawSq = 0.5 * (l * l + r * r);
        current.rawMeanSq += (float) rawSq;
        current.peakLin = std::max (current.peakLin, (float) std::max (std::fabs (l), std::fabs (r)));

        const double mid = 0.5 * (l + r);
        const double side = 0.5 * (l - r);
        current.midChanSq += (float) (mid * mid);
        current.sideChanSq += (float) (side * side);

        const double sub = lpSub.process (mid);
        const double midBand = bpMidLp.process (bpMidHp.process (mid));
        const double high = hpHigh.process (mid);
        current.subSq += (float) (sub * sub);
        current.midSq += (float) (midBand * midBand);
        current.highSq += (float) (high * high);
        for (std::size_t b = 0; b < SignalFeatures::kBands; ++b)
        {
            const double y = bandFilters[b].process (mid);
            current.bandSq[b] += (float) (y * y);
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

void FeatureAnalyzer::commitFrame()
{
    const float invN = 1.0f / (float) samplesPerFrame;
    current.kWeightedMeanSq *= invN;
    current.rawMeanSq *= invN;
    current.subSq *= invN;
    current.midSq *= invN;
    current.highSq *= invN;
    current.midChanSq *= invN;
    current.sideChanSq *= invN;
    for (auto& b : current.bandSq)
        b *= invN;

    ring[ringWrite] = current;
    ringWrite = (ringWrite + 1) % kRingSize;
    ringFilled = std::min (kRingSize, ringFilled + 1);

    if (learnFrames.size() < kMaxLearnFrames && sqToDb (current.rawMeanSq) > -58.0f) learnFrames.push_back (current);

    current = {};
    sampleCountInFrame = 0;
}

SignalFeatures FeatureAnalyzer::computeLearnFeatures() const
{
    return learnFrames.empty() ? SignalFeatures{} : summarize (learnFrames.data(), learnFrames.size());
}

SignalFeatures FeatureAnalyzer::computeRecentFeatures (int windowFrames) const
{
    const std::size_t n = std::min<std::size_t> (ringFilled, (std::size_t) std::max (1, windowFrames));
    if (n == 0) return {};
    std::vector<FrameStats> ordered (n);
    const std::size_t start = (ringWrite + kRingSize - n) % kRingSize;
    for (std::size_t i = 0; i < n; ++i)
        ordered[i] = ring[(start + i) % kRingSize];
    return summarize (ordered.data(), ordered.size());
}

float FeatureAnalyzer::recentLufs (int windowFrames) const
{
    const std::size_t n = std::min<std::size_t> (ringFilled, (std::size_t) std::max (1, windowFrames));
    if (n == 0) return -70.0f;
    double sumKw = 0.0;
    const std::size_t start = (ringWrite + kRingSize - n) % kRingSize;
    for (std::size_t i = 0; i < n; ++i)
        sumKw += ring[(start + i) % kRingSize].kWeightedMeanSq;
    const double meanKw = sumKw / (double) n;
    return meanKw > 1.0e-10 ? (float) (-0.691 + 10.0 * std::log10 (meanKw)) : -70.0f;
}

float FeatureAnalyzer::recentPeakDb (int windowFrames) const
{
    const std::size_t n = std::min<std::size_t> (ringFilled, (std::size_t) std::max (1, windowFrames));
    if (n == 0) return -100.0f;
    float peak = 0.0f;
    const std::size_t start = (ringWrite + kRingSize - n) % kRingSize;
    for (std::size_t i = 0; i < n; ++i)
        peak = std::max (peak, ring[(start + i) % kRingSize].peakLin);
    return linToDb (peak);
}

SignalFeatures FeatureAnalyzer::summarize (const FrameStats* frames, std::size_t count)
{
    SignalFeatures out{};
    if (count == 0) return out;

    std::vector<float> activeDb;
    activeDb.reserve (count);
    std::vector<float> allDb (count);

    float maxPeak = 0.0f;
    double sumActiveRawSq = 0.0, sumSub = 0.0, sumMid = 0.0, sumHigh = 0.0, sumMidChan = 0.0, sumSideChan = 0.0;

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
    for (std::size_t i = count > 8 ? count - 8 : 0; i < count; ++i)
        tailPeak = std::max (tailPeak, frames[i].peakLin);
    out.tailPeakDb = linToDb (tailPeak);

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
        const double relGate = mean1 * 0.1;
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

    std::sort (activeDb.begin(), activeDb.end());
    out.rmsP10Db = percentileSorted (activeDb, 0.10f);
    out.rmsP50Db = percentileSorted (activeDb, 0.50f);
    out.rmsP90Db = percentileSorted (activeDb, 0.90f);

    const float overallRmsDb = sqToDb (sumActiveRawSq / (double) activeDb.size());
    out.crestDb = std::max (0.0f, out.peakDb - overallRmsDb);
    out.dynamicSpreadDb = std::max (0.0f, out.rmsP90Db - out.rmsP10Db);

    int onsets = 0, cooldown = 0, decayCount = 0;
    double sumOnsetJump = 0.0, sumDecay = 0.0;
    for (std::size_t i = 1; i < count; ++i)
    {
        if (cooldown > 0) --cooldown;
        if (allDb[i] <= -58.0f && allDb[i - 1] <= -58.0f) continue;
        const float diff = allDb[i] - allDb[i - 1];
        if (diff > 3.2f && allDb[i] > out.rmsP10Db && cooldown == 0)
        {
            ++onsets;
            cooldown = 5;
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

    const double broadband = std::max (sumMidChan, sumSub + sumMid + sumHigh) + 1.0e-12;
    out.subEnergyRatio = (float) std::clamp (sumSub / broadband, 0.0, 1.0);
    out.midEnergyRatio = (float) std::clamp (sumMid / broadband, 0.0, 1.0);
    out.highEnergyRatio = (float) std::clamp (sumHigh / broadband, 0.0, 1.0);
    out.stereoWidth = (float) std::clamp (sumSideChan / (sumMidChan + sumSideChan + 1.0e-12), 0.0, 1.0);

    constexpr std::size_t B = SignalFeatures::kBands;
    std::array<double, B> bandSum{};
    std::array<float, B> prevShape{};
    bool havePrev = false;
    double fluxSum = 0.0, zcrSum = 0.0, zcrSq = 0.0;
    int fluxCount = 0, zcrCount = 0;
    std::vector<float> envDb;
    envDb.reserve (activeDb.size());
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
        const double zcr = f.zeroCrossings / 10.0;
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
