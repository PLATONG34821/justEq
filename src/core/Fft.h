#pragma once

#include <signalsmith-linear/fft.h>

#include <algorithm>
#include <complex>
#include <cstddef>
#include <vector>

namespace justeq
{
// Use the native real transform on Apple and the half-size complex implementation elsewhere.
#if defined(SIGNALSMITH_USE_ACCELERATE)
using RealFft = signalsmith::linear::Pow2RealFFT<double>;
#else
using RealFft = signalsmith::linear::RealFFT<double>;
#endif

/** In-place complex FFT with scratch allocated in init. Use a separate instance per thread. */
class Fft
{
public:
    Fft() = default;
    explicit Fft (int order) { init (order); }

    void init (int order)
    {
        const auto size = std::size_t (1) << order;
        fft.resize (size);
        scratch.resize (size);
    }

    void forward (std::complex<double>* data)
    {
        fft.fft (data, scratch.data());
        std::copy (scratch.begin(), scratch.end(), data);
    }

    /** Inverse transform, scaled by 1/N. */
    void inverse (std::complex<double>* data)
    {
        fft.ifft (data, scratch.data());
        const double scale = 1.0 / static_cast<double> (scratch.size());
        std::transform (scratch.begin(), scratch.end(), data, [scale] (auto bin) { return bin * scale; });
    }

private:
    signalsmith::linear::Pow2FFT<double> fft;
    std::vector<std::complex<double>> scratch;
};
} // namespace justeq
