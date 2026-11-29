#pragma once

#include "Analyzer.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace justeq::curve
{
/** Smart Learn's tonal-correction curve model: a small MLP that looks at a track's 1/3-octave spectrum
    (shape only, level removed) plus a 4-group source flag and predicts the EQ curve (dB per band)
    that brings it back to how professionally mixed stems sound. Trained by tools/learn_eval.cpp
    --train-curve on MUSDB18-HQ train stems that were damaged with random EQ, using a zero-mean
    spectral loss rather than an EQ-parameter loss (Nercessian, DAFx 2020).
    Inputs: bands 2..29 (25 Hz .. 16 kHz) + 4 group flags. Outputs: bands 4..29 (50 Hz .. 16 kHz). */
constexpr int kSpecIn = 28, kGroups = 4, kIn = kSpecIn + kGroups;
constexpr int kH1 = 96, kH2 = 64, kOut = 26;
constexpr int kFirstIn = 2, kFirstOut = 4;
constexpr float kInScale = 1.0f / 12.0f, kOutScale = 6.0f;

struct Weights
{
    bool valid = false;
    std::array<float, kH1 * kIn> w1 {};
    std::array<float, kH1> b1 {};
    std::array<float, kH2 * kH1> w2 {};
    std::array<float, kH2> b2 {};
    std::array<float, kOut * kH2> w3 {};
    std::array<float, kOut> b3 {};
};

inline int groupForClass (int cls) noexcept
{
    if (cls < 0) return -1;
    return cls <= 2 ? cls : 3;
}

inline float silu (float z) noexcept
{
    return z / (1.0f + std::exp (-std::clamp (z, -20.0f, 20.0f)));
}

/** Level-free model input from absolute band energies (dBFS) and optional group (0..3, -1 = none). */
inline std::array<float, kIn> inputs (const std::array<float, kThirdOctBands>& absDb, int group = -1)
{
    float mean = 0.0f;
    for (int b = 5; b <= 27; ++b) mean += absDb[(std::size_t) b];
    mean /= 23.0f;
    std::array<float, kIn> x {};
    for (int i = 0; i < kSpecIn; ++i)
        x[(std::size_t) i] = std::clamp (absDb[(std::size_t) (kFirstIn + i)] - mean, -36.0f, 24.0f) * kInScale;
    for (int g = 0; g < kGroups; ++g)
        x[(std::size_t) (kSpecIn + g)] = (group == g) ? 1.0f : 0.0f;
    return x;
}

struct Activations
{
    std::array<float, kH1> z1 {}, h1 {};
    std::array<float, kH2> z2 {}, h2 {};
};

/** Forward pass; `act` (optional) receives pre-activations and SiLU activations for training. */
inline std::array<float, kOut> forward (const Weights& w, const std::array<float, kIn>& x, Activations* act = nullptr)
{
    std::array<float, kH1> z1 {}, h1 {};
    for (int j = 0; j < kH1; ++j)
    {
        float acc = w.b1[(std::size_t) j];
        const std::size_t row = (std::size_t) j * kIn;
        for (int i = 0; i < kIn; ++i)
            acc += w.w1[row + (std::size_t) i] * x[(std::size_t) i];
        z1[(std::size_t) j] = acc;
        h1[(std::size_t) j] = silu (acc);
    }

    std::array<float, kH2> z2 {}, h2 {};
    for (int j = 0; j < kH2; ++j)
    {
        float acc = w.b2[(std::size_t) j];
        const std::size_t row = (std::size_t) j * kH1;
        for (int i = 0; i < kH1; ++i)
            acc += w.w2[row + (std::size_t) i] * h1[(std::size_t) i];
        z2[(std::size_t) j] = acc;
        h2[(std::size_t) j] = silu (acc);
    }

    std::array<float, kOut> y {};
    for (int o = 0; o < kOut; ++o)
    {
        float acc = w.b3[(std::size_t) o];
        const std::size_t row = (std::size_t) o * kH2;
        for (int j = 0; j < kH2; ++j)
            acc += w.w3[row + (std::size_t) j] * h2[(std::size_t) j];
        y[(std::size_t) o] = acc;
    }

    if (act != nullptr)
    {
        act->z1 = z1;
        act->h1 = h1;
        act->z2 = z2;
        act->h2 = h2;
    }
    return y;
}

const Weights& trained();
void setOverride (const Weights* w);
const Weights& active();

/** Predicted zero-mean tonal correction in dB per 1/3-octave band (0 outside audible bands 4..29). */
inline std::array<float, kThirdOctBands> predictCorrection (const SpectralProfile& spec, int group = -1)
{
    std::array<float, kThirdOctBands> out {};
    const auto& w = active();
    if (! spec.valid || ! w.valid)
        return out;

    const auto y = forward (w, inputs (spec.bandAbsDb, group));
    std::array<bool, kThirdOctBands> audible {};
    double coreSum = 0.0;
    int coreCount = 0;

    for (int o = 0; o < kOut; ++o)
    {
        const std::size_t b = (std::size_t) (kFirstOut + o);
        if (spec.bandAbsDb[b] < -68.0f || spec.bandRelDb[b] < -26.0f)
        {
            out[b] = 0.0f;
            continue;
        }
        audible[b] = true;
        out[b] = std::clamp (y[(std::size_t) o] * kOutScale, -8.0f, 8.0f);
        if (b >= 5 && b <= 27)
        {
            coreSum += out[b];
            ++coreCount;
        }
    }

    if (coreCount > 0)
    {
        const float coreMean = (float) (coreSum / (double) coreCount);
        for (std::size_t b = kFirstOut; b < kFirstOut + kOut; ++b)
            if (audible[b])
                out[b] -= coreMean;
    }
    return out;
}
} // namespace justeq::curve
