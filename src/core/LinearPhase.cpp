#include "LinearPhase.h"
#include "EqEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>

namespace justeq
{
namespace
{
constexpr int kLL = 0, kLR = 1, kRL = 2, kRR = 3;

double besselI0 (double x)
{
    double sum = 1.0, term = 1.0;
    const double x2 = 0.25 * x * x;
    for (int k = 1; k < 64; ++k)
    {
        term *= x2 / (double) (k * k);
        sum += term;
        if (term < 1.0e-16 * sum) break;
    }
    return sum;
}

int log2Int (int n)
{
    int o = 0;
    while ((1 << o) < n)
        ++o;
    return o;
}
} // namespace

LinearPhaseFir::~LinearPhaseFir() { stopWorker(); }

int LinearPhaseFir::tapsFor (double sampleRate, int res)
{
    // Medium: ~340 ms of filter at every rate, 2.9 Hz bins at 44.1 / 48 kHz, enough for steep low cuts.
    const int medium = sampleRate <= 50000.0 ? 16384 : (sampleRate <= 100000.0 ? 32768 : 65536);
    return res <= 0 ? medium / 2 : (res >= 2 ? medium * 2 : medium);
}

void LinearPhaseFir::setResolution (int res) noexcept
{
    res = std::clamp (res, 0, 2);
    if (res == resolution || taps == 0) return;
    resolution = res;
    taps = tapsFor (sr, res);
    parts = taps / kBlock;
    reset();
}

void LinearPhaseFir::stopWorker()
{
    if (worker.joinable())
    {
        quit.store (true, std::memory_order_release);
        worker.join();
    }
    quit.store (false, std::memory_order_release);
}

void LinearPhaseFir::prepare (double sampleRate)
{
    stopWorker();
    sr = std::max (8000.0, sampleRate);
    resolution = 1;
    taps = tapsFor (sr, resolution);
    parts = taps / kBlock;
    maxParts = tapsFor (sr, 2) / kBlock;
    fadeBlocks = std::max (4, (int) std::round (0.042 * sr / (double) kBlock));
    blockFft.init (log2Int (2 * kBlock));
    partitionDesignFft.init (log2Int (2 * kBlock));
    for (int r = 0; r < 3; ++r)
        designFfts[(std::size_t) r].init (log2Int (tapsFor (sr, r)));

    const auto bins = (std::size_t) (kBlock + 1);
    for (int c = 0; c < 2; ++c)
    {
        inPrev[(std::size_t) c].assign ((std::size_t) kBlock, 0.0);
        inCur[(std::size_t) c].assign ((std::size_t) kBlock, 0.0);
        outCur[(std::size_t) c].assign ((std::size_t) kBlock, 0.0);
        outFade[(std::size_t) c].assign ((std::size_t) kBlock, 0.0);
        fdl[(std::size_t) c].assign ((std::size_t) maxParts * bins, {});
    }
    scratch.assign ((std::size_t) (2 * kBlock), {});
    accA.assign (bins, {});
    accB.assign (bins, {});
    for (auto& s : slots)
        for (auto& h : s.h)
            h.assign ((std::size_t) maxParts * bins, {});

    pending = std::make_unique<EqParams>();
    active.store (0);
    ready.store (-1);
    fading.store (false);
    requested.store (0);
    designed.store (0);
    installed.store (0);
    designNow (EqParams{});
    reset();
    worker = std::thread ([this] { workerLoop(); });
}

void LinearPhaseFir::reset()
{
    for (int c = 0; c < 2; ++c)
    {
        std::fill (inPrev[(std::size_t) c].begin(), inPrev[(std::size_t) c].end(), 0.0);
        std::fill (inCur[(std::size_t) c].begin(), inCur[(std::size_t) c].end(), 0.0);
        std::fill (outCur[(std::size_t) c].begin(), outCur[(std::size_t) c].end(), 0.0);
        std::fill (fdl[(std::size_t) c].begin(), fdl[(std::size_t) c].end(), std::complex<double>{});
    }
    pos = 0;
    fdlHead = 0;
    if (fading.load())
    {
        fading.store (false);
        installed.store (slotVersion[(std::size_t) active.load()]);
    }
}

bool LinearPhaseFir::request (const EqParams& p)
{
    if (pending == nullptr) return false;
    if (reqLock.test_and_set (std::memory_order_acquire)) return false;
    *pending = p;
    requested.fetch_add (1, std::memory_order_release);
    reqLock.clear (std::memory_order_release);
    return true;
}

void LinearPhaseFir::designNow (const EqParams& p)
{
    const std::lock_guard<std::mutex> dLock (designMutex);
    while (reqLock.test_and_set (std::memory_order_acquire))
        std::this_thread::yield();
    *pending = p;
    const unsigned v = requested.fetch_add (1, std::memory_order_release) + 1;
    reqLock.clear (std::memory_order_release);

    setResolution (p.linearRes);
    const int a = active.load (std::memory_order_acquire);
    design (p, slots[(std::size_t) a]);
    slotVersion[(std::size_t) a] = v;
    ready.store (-1, std::memory_order_release);
    fading.store (false, std::memory_order_release);
    designed.store (v, std::memory_order_release);
    installed.store (v, std::memory_order_release);
}

bool LinearPhaseFir::isSettled() const
{
    return installed.load (std::memory_order_acquire) == requested.load (std::memory_order_acquire) &&
           !fading.load (std::memory_order_acquire) && ready.load (std::memory_order_acquire) < 0;
}

void LinearPhaseFir::workerLoop()
{
    while (!quit.load (std::memory_order_acquire))
    {
        if (requested.load (std::memory_order_acquire) == designed.load (std::memory_order_relaxed) ||
            ready.load (std::memory_order_acquire) >= 0 || fading.load (std::memory_order_acquire))
        {
            std::this_thread::sleep_for (std::chrono::milliseconds (2));
            continue;
        }

        const std::lock_guard<std::mutex> dLock (designMutex);
        if (quit.load (std::memory_order_acquire)) break;
        if (requested.load (std::memory_order_acquire) == designed.load (std::memory_order_relaxed) ||
            ready.load (std::memory_order_acquire) >= 0 || fading.load (std::memory_order_acquire))
            continue;

        EqParams p;
        unsigned v = 0;
        bool locked = true;
        while (reqLock.test_and_set (std::memory_order_acquire))
        {
            if (quit.load (std::memory_order_acquire))
            {
                locked = false;
                break;
            }
            std::this_thread::yield();
        }
        if (!locked) break;
        if (quit.load (std::memory_order_acquire))
        {
            reqLock.clear (std::memory_order_release);
            break;
        }
        p = *pending;
        v = requested.load (std::memory_order_acquire);
        reqLock.clear (std::memory_order_release);

        const int s = 1 - active.load (std::memory_order_acquire);
        design (p, slots[(std::size_t) s]);
        if (v != requested.load (std::memory_order_acquire))
            continue; // superseded while designing (or replaced by designNow): design the newest instead
        slotVersion[(std::size_t) s] = v;
        designed.store (v, std::memory_order_release);
        ready.store (s, std::memory_order_release);
    }
}

void LinearPhaseFir::design (const EqParams& p, Slot& out)
{
    const int res = std::clamp (p.linearRes, 0, 2);
    const int taps = tapsFor (sr, res), parts = taps / kBlock; // this design's length (may differ from the live one)
    auto& designFft = designFfts[(std::size_t) res];
    const int half = taps / 2;
    const auto nb = (std::size_t) (half + 1);

    // Zero-phase magnitude per placement group, from each band's exact analog prototype
    std::vector<double> gSt (nb, 1.0), gL (nb, 1.0), gR (nb, 1.0), gM (nb, 1.0), gS (nb, 1.0);
    bool cross = false;
    for (const auto& b : p.bands)
    {
        if (!b.active || b.bypass || b.shape == BandShape::AllPass) continue;
        auto& g = b.stereo == BandStereo::Left    ? gL
                  : b.stereo == BandStereo::Right ? gR
                  : b.stereo == BandStereo::Mid   ? gM
                  : b.stereo == BandStereo::Side  ? gS
                                                  : gSt;
        cross = cross || b.stereo == BandStereo::Mid || b.stereo == BandStereo::Side;
        for (std::size_t k = 0; k < nb; ++k)
        {
            const double f = k == 0 ? 0.0 : (double) k * sr / (double) taps;
            g[k] *= std::pow (
                10.0, 0.05 * EqEngine::bandResponseDb (b, 0.0f, p.gainScale, p.invert, f, sr, PhaseMode::LinearPhase));
        }
    }

    std::vector<double> resp[4];
    for (auto& r : resp)
        r.assign (nb, 0.0);
    for (std::size_t k = 0; k < nb; ++k)
    {
        const double a = cross ? 0.5 * (gM[k] + gS[k]) : 1.0;
        const double c = cross ? 0.5 * (gM[k] - gS[k]) : 0.0;
        resp[kLL][k] = a * gSt[k] * gL[k];
        resp[kLR][k] = c * gSt[k] * gR[k];
        resp[kRL][k] = c * gSt[k] * gL[k];
        resp[kRR][k] = a * gSt[k] * gR[k];
    }

    constexpr double beta = 8.0;
    const double invI0 = 1.0 / besselI0 (beta);
    std::vector<std::complex<double>> buf ((std::size_t) taps), part ((std::size_t) (2 * kBlock));
    std::vector<double> h ((std::size_t) taps);
    const auto bins = (std::size_t) (kBlock + 1);

    for (int f = 0; f < 4; ++f)
    {
        auto& dst = out.h[(std::size_t) f];
        if (!cross && (f == kLR || f == kRL))
        {
            std::fill (dst.begin(), dst.end(), std::complex<double>{});
            continue;
        }
        // Real, even spectrum -> real zero-phase impulse; centre it at taps/2 and window it
        for (std::size_t k = 0; k < nb; ++k)
            buf[k] = resp[f][k];
        for (std::size_t k = 1; k < (std::size_t) half; ++k)
            buf[(std::size_t) taps - k] = resp[f][k];
        designFft.inverse (buf.data());
        for (int n = 0; n < taps; ++n)
        {
            const double x = (double) (n - half) / (double) half;
            const double w = n == 0 ? 0.0 : besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - x * x))) * invI0;
            h[(std::size_t) n] = buf[(std::size_t) ((n - half + taps) % taps)].real() * w;
        }
        // Partition into kBlock-tap pieces, each zero-padded to 2 * kBlock for overlap-save
        for (int pi = 0; pi < parts; ++pi)
        {
            std::fill (part.begin(), part.end(), std::complex<double>{});
            for (int i = 0; i < kBlock; ++i)
                part[(std::size_t) i] = h[(std::size_t) (pi * kBlock + i)];
            partitionDesignFft.forward (part.data());
            std::copy_n (part.begin(), bins, dst.begin() + (std::ptrdiff_t) ((std::size_t) pi * bins));
        }
    }
    out.cross = cross;
    out.taps = taps;
}

void LinearPhaseFir::accumulate (const Slot& s, int filter, int input, std::complex<double>* acc) const noexcept
{
    const auto bins = (std::size_t) (kBlock + 1);
    const auto& x = fdl[(std::size_t) input];
    const auto& h = s.h[(std::size_t) filter];
    for (int p = 0; p < parts; ++p)
    {
        const auto* xp = x.data() + (std::size_t) ((fdlHead - p + parts) % parts) * bins;
        const auto* hp = h.data() + (std::size_t) p * bins;
        for (std::size_t k = 0; k < bins; ++k)
            acc[k] += xp[k] * hp[k];
    }
}

void LinearPhaseFir::processBlock() noexcept
{
    const auto bins = (std::size_t) (kBlock + 1);
    if (!fading.load (std::memory_order_relaxed) && ready.load (std::memory_order_acquire) >= 0)
    {
        const int r = ready.load();
        if (slots[(std::size_t) r].taps != taps)
        {
            ready.store (-1); // designed for a resolution that has since changed; a fresh request follows
        }
        else if (slots[(std::size_t) active.load()].taps != taps)
        {
            active.store (r); // nothing valid playing (resolution just changed): switch in hard, no fade
            ready.store (-1);
            installed.store (slotVersion[(std::size_t) r]);
        }
        else
        {
            fadeFrom = active.load();
            fading.store (true);
            active.store (r);
            ready.store (-1);
            fadeBlock = 0;
        }
    }

    for (int c = 0; c < 2; ++c)
    {
        for (int i = 0; i < kBlock; ++i)
        {
            scratch[(std::size_t) i] = inPrev[(std::size_t) c][(std::size_t) i];
            scratch[(std::size_t) (kBlock + i)] = inCur[(std::size_t) c][(std::size_t) i];
        }
        blockFft.forward (scratch.data());
        std::copy_n (scratch.begin(), bins,
                     fdl[(std::size_t) c].begin() + (std::ptrdiff_t) ((std::size_t) fdlHead * bins));
        std::swap (inPrev[(std::size_t) c], inCur[(std::size_t) c]);
    }

    auto render = [&] (const Slot& s, int outCh, std::vector<std::complex<double>>& acc, std::vector<double>& dst)
    {
        std::fill (acc.begin(), acc.end(), std::complex<double>{});
        accumulate (s, outCh == 0 ? kLL : kRR, outCh, acc.data());
        if (s.cross) accumulate (s, outCh == 0 ? kLR : kRL, 1 - outCh, acc.data());
        for (std::size_t k = 0; k < bins; ++k)
            scratch[k] = acc[k];
        for (std::size_t k = 1; k < (std::size_t) kBlock; ++k)
            scratch[(std::size_t) (2 * kBlock) - k] = std::conj (acc[k]);
        blockFft.inverse (scratch.data());
        for (int i = 0; i < kBlock; ++i)
            dst[(std::size_t) i] = scratch[(std::size_t) (kBlock + i)].real();
    };

    const bool isFading = fading.load (std::memory_order_relaxed);
    const bool valid = slots[(std::size_t) active.load()].taps == taps;
    for (int c = 0; c < 2; ++c)
    {
        if (!valid)
        {
            std::fill (outCur[(std::size_t) c].begin(), outCur[(std::size_t) c].end(), 0.0);
            continue;
        }
        render (slots[(std::size_t) active.load()], c, accA, outCur[(std::size_t) c]);
        if (isFading)
        {
            render (slots[(std::size_t) fadeFrom], c, accB, outFade[(std::size_t) c]);
            const double total = (double) (fadeBlocks * kBlock);
            for (int i = 0; i < kBlock; ++i)
            {
                const double t = (double) (fadeBlock * kBlock + i + 1) / total;
                outCur[(std::size_t) c][(std::size_t) i] = t * outCur[(std::size_t) c][(std::size_t) i] +
                                                           (1.0 - t) * outFade[(std::size_t) c][(std::size_t) i];
            }
        }
    }

    fdlHead = (fdlHead + 1) % parts;
    if (isFading && ++fadeBlock >= fadeBlocks)
    {
        installed.store (slotVersion[(std::size_t) active.load()]);
        fading.store (false);
    }
}

void LinearPhaseFir::process (double& l, double& r) noexcept
{
    inCur[0][(std::size_t) pos] = l;
    inCur[1][(std::size_t) pos] = r;
    l = outCur[0][(std::size_t) pos];
    r = outCur[1][(std::size_t) pos];
    if (++pos == kBlock)
    {
        processBlock();
        pos = 0;
    }
}
} // namespace justeq
