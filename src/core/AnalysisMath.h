#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
namespace justeq::analysis
{
constexpr float kMinLin = 1.0e-6f;

inline float sqToDb (double meanSq) { return (float) (10.0 * std::log10 (std::max (meanSq, 1.0e-12))); }

inline float linToDb (float lin) { return 20.0f * std::log10 (std::max (lin, kMinLin)); }

inline float percentileSorted (const std::vector<float>& sorted, float p)
{
    if (sorted.empty()) return -70.0f;
    const float idx = std::max (0.0f, std::min ((float) (sorted.size() - 1), p * (float) (sorted.size() - 1)));
    const std::size_t lo = (std::size_t) std::floor (idx);
    const std::size_t hi = std::min (sorted.size() - 1, lo + 1);
    const float frac = idx - (float) lo;
    return sorted[lo] * (1.0f - frac) + sorted[hi] * frac;
}
}
