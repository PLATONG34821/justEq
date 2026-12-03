#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace justeq
{
/** Linear-phase symmetric Kaiser-windowed halfband FIR 2x stage (47 taps, 12 non-zero odd pairs).
    Zero phase distortion, > 108 dB stopband attenuation (> 110 dB passband SNR), and exact 23-sample
    roundtrip delay (~0.48 ms @ 48 kHz). Powers Natural Phase mode (2x oversampling eliminates Nyquist
    cramping while keeping TPT SVF dynamic modulation click-free). */
class HalfbandStage2x
{
public:
    static constexpr int kPairs = 12;                      // k = 0..11 -> taps +/-1, +/-3, ..., +/-23
    static constexpr int kTaps = 4 * kPairs - 1;           // 47 taps (centre index = 23)
    static constexpr int kLatencySamples = 2 * kPairs - 1; // 23 input-rate samples

    HalfbandStage2x()
    {
        initCoeffs();
        reset();
    }

    void reset()
    {
        upHist.fill (0.0);
        downHist.fill (0.0);
        upPos = 0;
        downPos = 0;
    }

    /** Upsample 1 input sample -> 2 high-rate samples (out0 at n - 11.5, out1 at n - 11.0). */
    void upsample (double x, double& out0, double& out1)
    {
        upHist[(std::size_t) upPos] = x;

        double acc = 0.0;
        for (int k = 0; k < kPairs; ++k)
        {
            const double a = upHist[(std::size_t) ((upPos + 32 - (kPairs - 1 - k)) & 31)];
            const double b = upHist[(std::size_t) ((upPos + 32 - (kPairs + k)) & 31)];
            acc += coeffs2x[(std::size_t) k] * (a + b);
        }
        out0 = acc;
        out1 = upHist[(std::size_t) ((upPos + 32 - (kPairs - 1)) & 31)];
        upPos = (upPos + 1) & 31;
    }

    /** Filter and downsample 2 high-rate samples -> 1 base-rate sample (exact 23-sample total delay). */
    double downsample (double in0, double in1)
    {
        downHist[(std::size_t) downPos] = in0;
        downPos = (downPos + 1) & 63;
        downHist[(std::size_t) downPos] = in1;

        constexpr int center = 2 * kPairs; // 24 high-rate samples back = 12 input samples
        double acc = 0.5 * downHist[(std::size_t) ((downPos + 64 - center) & 63)];
        for (int k = 0; k < kPairs; ++k)
        {
            const int offset = 2 * k + 1;
            const double a = downHist[(std::size_t) ((downPos + 64 - (center - offset)) & 63)];
            const double b = downHist[(std::size_t) ((downPos + 64 - (center + offset)) & 63)];
            acc += coeffs1x[(std::size_t) k] * (a + b);
        }
        downPos = (downPos + 1) & 63;
        return acc;
    }

private:
    static double besselI0 (double x)
    {
        double sum = 1.0, term = 1.0;
        const double x2 = 0.25 * x * x;
        for (int k = 1; k <= 28; ++k)
        {
            term *= x2 / (double) (k * k);
            sum += term;
            if (term < 1.0e-15 * sum) break;
        }
        return sum;
    }

    void initCoeffs()
    {
        constexpr double beta = 10.6;
        const double invI0 = 1.0 / besselI0 (beta);
        const int half = kTaps / 2; // 23
        double oddSum = 0.0;
        for (int k = 0; k < kPairs; ++k)
        {
            const int m = 2 * k + 1;
            const double ratio = (double) m / (double) (half + 1);
            const double w = besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - ratio * ratio))) * invI0;
            const double h = (std::sin (0.5 * std::numbers::pi * (double) m) / (std::numbers::pi * (double) m)) * w;
            coeffs1x[(std::size_t) k] = h;
            oddSum += 2.0 * h;
        }
        const double norm = 0.5 / oddSum;
        for (int k = 0; k < kPairs; ++k)
        {
            coeffs1x[(std::size_t) k] *= norm;
            coeffs2x[(std::size_t) k] = 2.0 * coeffs1x[(std::size_t) k];
        }
    }

    std::array<double, kPairs> coeffs1x{};
    std::array<double, kPairs> coeffs2x{};
    std::array<double, 32> upHist{};
    std::array<double, 64> downHist{};
    int upPos = 0;
    int downPos = 0;
};
} // namespace justeq
