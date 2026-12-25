#pragma once

#include "Fft.h"

#include <array>
#include <atomic>
#include <complex>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace justeq
{
struct EqParams;

/** True linear-phase static EQ: the exact analog magnitude of every static band is sampled on an N-point grid,
    turned into a symmetric Kaiser-windowed FIR (zero phase + N/2 delay, no Nyquist cramping, no pre-/post-phase
    shift between bands) and run through a uniformly partitioned overlap-save FFT convolver.

    Stereo / Left / Right / Mid / Side bands are folded into one 2x2 FIR matrix (LL, LR, RL, RR), so M/S bands cost
    no extra latency. New impulse responses are designed on a background thread and swapped in with a 40 ms
    crossfade between the old and new filters, so dragging a band never clicks. */
class LinearPhaseFir
{
public:
    static constexpr int kBlock = 512; // partition size; adds kBlock samples of latency

    LinearPhaseFir() = default;
    ~LinearPhaseFir();
    LinearPhaseFir (const LinearPhaseFir&) = delete;
    LinearPhaseFir& operator= (const LinearPhaseFir&) = delete;

    /** FIR length for `resolution` 0 = Low, 1 = Medium (default), 2 = High: at 44.1 / 48 kHz 8192, 16384 and
        32768 taps (~96, ~181 and ~352 ms latency); doubled at 88.2 / 96 kHz and again above. */
    static int tapsFor (double sampleRate, int resolution = 1);
    static int latencyFor (double sampleRate, int resolution = 1)
    {
        return tapsFor (sampleRate, resolution) / 2 + kBlock;
    }

    /** Real-time safe: switch resolution (and so latency). Output is silent until the new filter is designed. */
    void setResolution (int resolution) noexcept;

    /** Non-real-time: allocate for `sampleRate` and start the design thread. */
    void prepare (double sampleRate);
    void reset();
    int latency() const { return taps / 2 + kBlock; }

    /** Real-time safe: tells the designer thread whether Linear Phase is currently selected (saves idle wakeups). */
    void setActive (bool activeNow) noexcept { modeActive.store (activeNow, std::memory_order_relaxed); }
    /** Non-real-time: nudge the designer thread immediately when switching to Linear Phase from the message thread. */
    void wake() noexcept { wakeCv.notify_one(); }

    /** Real-time safe: ask for a filter matching `p` (designed in the background, then crossfaded in).
        Returns false if the designer was busy copying the previous request; call again next block. */
    bool request (const EqParams& p);
    bool isPrepared() const { return taps > 0; }
    /** Non-real-time: design `p` and install it immediately (prepare / offline rendering). */
    void designNow (const EqParams& p);
    /** True once the most recent request() is designed and fully faded in. */
    bool isSettled() const;

    void process (double& l, double& r) noexcept;

private:
    struct Slot
    {
        bool cross = false;                     // LR / RL terms present (any Mid / Side band)
        int taps = 0;                           // length this slot was designed for
        std::vector<std::complex<double>> h[4]; // [filter][partition * kBlock + bin]: LL, LR, RL, RR
    };

    void design (const EqParams& p, Slot& out);
    void processBlock() noexcept;
    void accumulate (const Slot& s, int filter, int input, std::complex<double>* acc) const noexcept;
    void workerLoop();
    void stopWorker();

    double sr = 48000.0;
    int taps = 0, parts = 0, maxParts = 0, resolution = 1;
    RealFft blockFft, partitionDesignFft; // 2 * kBlock, one plan per thread
    std::array<RealFft, 3> designFfts; // one per resolution

    // Streaming state (audio thread)
    std::array<std::vector<double>, 2> inPrev, inCur, outCur, outFade;
    std::array<std::vector<std::complex<double>>, 2> fdl; // [input][partition * kBlock + bin]
    std::vector<double> scratch;
    std::vector<std::complex<double>> accA, accB;
    int pos = 0, fdlHead = 0;

    // Two filter slots: one active, the other free / being designed / fading out
    std::array<Slot, 2> slots;
    std::array<unsigned, 2> slotVersion{};
    std::atomic<int> active{ 0 };
    std::atomic<int> ready{ -1 };
    std::atomic<bool> fading{ false };
    int fadeFrom = 0, fadeBlock = 0, fadeBlocks = 4;

    // Design requests (audio thread -> worker, lock-free on audio thread; designMutex only serializes worker & designNow)
    std::atomic_flag reqLock = ATOMIC_FLAG_INIT;
    std::unique_ptr<EqParams> pending;
    std::mutex designMutex, wakeMutex;
    std::condition_variable wakeCv;
    std::atomic<unsigned> requested{ 0 }, designed{ 0 }, installed{ 0 };
    std::atomic<bool> modeActive{ false };
    std::atomic<bool> quit{ false };
    std::thread worker;
};
} // namespace justeq
