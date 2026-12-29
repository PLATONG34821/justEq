#pragma once
#include "../../src/core/EqEngine.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace justeq::tests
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

inline double rmsDb (const std::vector<float>& x, std::size_t a, std::size_t b)
{
    double sum = 0.0;
    for (std::size_t i = a; i < b; ++i)
        sum += (double) x[i] * x[i];
    return 10.0 * std::log10 (std::max (1.0e-18, sum / (double) std::max<std::size_t> (1, b - a)));
}

inline double measureSineGainDb (const EqParams& p, double freqHz, double sr = 48000.0)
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
inline double toneAmp (const std::vector<float>& x, std::size_t a, std::size_t b, double freqHz, double sr)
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
} // namespace justeq::tests
