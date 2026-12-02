#include "AnalysisMath.h"
#include "Analyzer.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace justeq
{
namespace
{
using namespace analysis;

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
} // namespace justeq
