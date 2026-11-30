#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

namespace justeq
{
/** In-place iterative radix-2 complex FFT with precomputed twiddles and bit reversal (real-time safe once built). */
class Fft
{
public:
    Fft() = default;
    explicit Fft (int order) { init (order); }

    void init (int order)
    {
        n = std::size_t (1) << order;
        twiddle.resize (n / 2);
        for (std::size_t k = 0; k < n / 2; ++k)
            twiddle[k] = std::polar (1.0, -2.0 * std::numbers::pi * (double) k / (double) n);
        rev.resize (n);
        for (std::size_t i = 0; i < n; ++i)
        {
            std::size_t r = 0;
            for (int b = 0; b < order; ++b)
                if ((i >> b) & 1u) r |= std::size_t (1) << (order - 1 - b);
            rev[i] = (std::uint32_t) r;
        }
    }

    std::size_t size() const { return n; }

    void forward (std::complex<double>* a) const { transform (a, false); }

    /** Inverse transform, scaled by 1/N. */
    void inverse (std::complex<double>* a) const
    {
        transform (a, true);
        const double s = 1.0 / (double) n;
        for (std::size_t i = 0; i < n; ++i)
            a[i] *= s;
    }

private:
    void transform (std::complex<double>* a, bool inv) const
    {
        for (std::size_t i = 0; i < n; ++i)
            if (i < rev[i]) std::swap (a[i], a[rev[i]]);
        for (std::size_t len = 2; len <= n; len <<= 1)
        {
            const std::size_t half = len >> 1, step = n / len;
            for (std::size_t i = 0; i < n; i += len)
                for (std::size_t j = 0; j < half; ++j)
                {
                    const auto w = inv ? std::conj (twiddle[j * step]) : twiddle[j * step];
                    const auto u = a[i + j];
                    const auto v = a[i + j + half] * w;
                    a[i + j] = u + v;
                    a[i + j + half] = u - v;
                }
        }
    }

    std::size_t n = 0;
    std::vector<std::complex<double>> twiddle;
    std::vector<std::uint32_t> rev;
};
} // namespace justeq
