// Shared by the just plug-ins: edit justAudio/shared/src/core/AnalysisMath.h, then run python3 shared/sync.py.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
namespace justeq::analysis
{
constexpr float kMinLin = 1.0e-6f;

/** Clamps `v` to `[lo, hi]`, keeping `hi` as a finite fallback when `v` is NaN. */
inline float clampf (float v, float lo, float hi) noexcept { return std::max (lo, std::min (hi, v)); }

inline float sqToDb (double meanSq)
{
    const double v = std::isfinite (meanSq) ? std::max (1.0e-12, meanSq) : 1.0e-12;
    return (float) (10.0 * std::log10 (v));
}

inline float linToDb (float lin)
{
    const float v = std::isfinite (lin) ? std::max (kMinLin, lin) : kMinLin;
    return 20.0f * std::log10 (v);
}

inline float percentileSorted (const std::vector<float>& sorted, float p)
{
    if (sorted.empty()) return -70.0f;
    const double clampedP = std::isfinite (p) ? std::clamp ((double) p, 0.0, 1.0) : 0.0;
    const double maxIdx = (double) (sorted.size() - 1);
    const double idx = std::clamp (clampedP * maxIdx, 0.0, maxIdx);
    const std::size_t lo = std::min (sorted.size() - 1, (std::size_t) std::floor (idx));
    const std::size_t hi = std::min (sorted.size() - 1, lo + 1);
    const float frac = (float) (idx - (double) lo);
    return sorted[lo] * (1.0f - frac) + sorted[hi] * frac;
}
} // namespace justeq::analysis
