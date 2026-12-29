#pragma once

#include <juce_dsp/juce_dsp.h>

#include "LinearPhase.h"
#include "Oversampler.h"
#include "SpectralDynamics.h"

#include <array>
#include <cstddef>
#include <vector>

namespace justeq
{
constexpr int kMaxBands = 12;

enum class BandShape : int
{
    Bell = 0,
    LowShelf = 1,
    HighShelf = 2,
    LowCut = 3,
    HighCut = 4,
    Notch = 5,
    BandPass = 6,
    TiltShelf = 7,
    AllPass = 8
};

inline const char* shapeName (BandShape s)
{
    switch (s)
    {
    case BandShape::Bell:
        return "Bell";
    case BandShape::LowShelf:
        return "Low Shelf";
    case BandShape::HighShelf:
        return "High Shelf";
    case BandShape::LowCut:
        return "Low Cut";
    case BandShape::HighCut:
        return "High Cut";
    case BandShape::Notch:
        return "Notch";
    case BandShape::BandPass:
        return "Band Pass";
    case BandShape::TiltShelf:
        return "Tilt Shelf";
    case BandShape::AllPass:
        return "All Pass";
    }
    return "Bell";
}

inline bool shapeUsesGain (BandShape s)
{
    return s == BandShape::Bell || s == BandShape::LowShelf || s == BandShape::HighShelf || s == BandShape::TiltShelf;
}

inline bool shapeUsesSlope (BandShape s) { return s == BandShape::LowCut || s == BandShape::HighCut; }

enum class BandStereo : int
{
    Stereo = 0,
    Left = 1,
    Right = 2,
    Mid = 3,
    Side = 4
};

inline const char* stereoName (BandStereo s)
{
    switch (s)
    {
    case BandStereo::Stereo:
        return "Stereo";
    case BandStereo::Left:
        return "Left";
    case BandStereo::Right:
        return "Right";
    case BandStereo::Mid:
        return "Mid";
    case BandStereo::Side:
        return "Side";
    }
    return "Stereo";
}

inline const char* stereoShort (BandStereo s)
{
    switch (s)
    {
    case BandStereo::Stereo:
        return "ST";
    case BandStereo::Left:
        return "L";
    case BandStereo::Right:
        return "R";
    case BandStereo::Mid:
        return "M";
    case BandStereo::Side:
        return "S";
    }
    return "ST";
}

enum class PhaseMode : int
{
    ZeroLatency = 0,  // magnitude-matched (cramp-free) SVFs, 0 samples
    NaturalPhase = 1, // SVFs at 2x through linear-phase halfband oversampling, 23 samples
    LinearPhase = 2   // static curve as a linear-phase FIR (dynamics stay on zero-latency SVFs), ~180 ms
};

inline const char* phaseModeName (PhaseMode m)
{
    return m == PhaseMode::LinearPhase ? "Linear Phase"
                                       : (m == PhaseMode::NaturalPhase ? "Natural Phase" : "Zero Latency");
}

/** Analog Character: gentle saturation of each gain band's own boost/cut signal (0 dB bands stay clean). */
enum class Character : int
{
    Clean = 0,
    Subtle = 1, // odd harmonics, low drive
    Warm = 2    // asymmetric drive: adds even harmonics too
};

inline const char* characterName (Character c)
{
    return c == Character::Warm ? "Warm" : (c == Character::Subtle ? "Subtle" : "Clean");
}

enum class ListenMode : int
{
    Output = 0,
    Delta = 1,
    Sidechain = 2
};

struct BandParams
{
    bool active = false;
    bool bypass = false;
    BandShape shape = BandShape::Bell;
    float freqHz = 1000.0f; // [20, 20000] Hz
    float gainDb = 0.0f;    // [-24, 24] dB
    float q = 1.0f;         // [0.1, 18.0]
    int slopeIdx = 1;       // 0 = 6, 1 = 12, 2 = 18, 3 = 24, 4 = 36, 5 = 48 dB/oct
    BandStereo stereo = BandStereo::Stereo;
    float dynRangeDb = 0.0f;    // [-24, 24] dB (negative = dynamic cut, positive = dynamic boost)
    float dynThreshDb = -20.0f; // [-60, 0] dBFS
    bool dynAuto = true;        // auto threshold tracks slow band RMS
    bool dynExtSc = false;      // drive dynamic detector from external sidechain bus
    bool dynSpectral = false;   // Spectral mode: suppress only the peaks inside the band (STFT), not the whole band
};

inline int slopeDbPerOct (int slopeIdx)
{
    static constexpr int table[6]{ 6, 12, 18, 24, 36, 48 };
    return table[slopeIdx < 0 ? 0 : (slopeIdx > 5 ? 5 : slopeIdx)];
}

struct EqParams
{
    std::array<BandParams, kMaxBands> bands{};
    float inputGainDb = 0.0f;  // [-24, 24] dB
    float outputGainDb = 0.0f; // [-24, 24] dB
    float gainScale = 1.0f;    // [0, 2] scales all static + dynamic band gains
    PhaseMode phaseMode = PhaseMode::ZeroLatency;
    Character character = Character::Clean;
    bool autoGain = false; // closed-loop BS.1770-4 LUFS loudness compensation
    ListenMode listen = ListenMode::Output;
    bool bypass = false;
    bool invert = false; // invert all gain-bearing bands
    float tameDb = 0.0f; // [0, 12] dB whole-track Spectral resonance suppression (0 = off)
    int linearRes = 1;   // Linear Phase resolution: 0 = Low, 1 = Medium, 2 = High
    int soloBand = -1;   // -1 = off, 0..kMaxBands-1 = audition band via bandpass
};

struct BlockMeters
{
    float inputPeakDb = -100.0f;
    float outputPeakDb = -100.0f;
    float autoGainDb = 0.0f;
    std::array<float, kMaxBands> bandDynDb{}; // live signed dynamic gain offset per band (dB)
    float tameDb = 0.0f;                      // deepest whole-track Tame reduction this block (dB, <= 0)
    std::array<float, SpectralDynamics::kDisplayPoints> spectralDb{}; // live Spectral / Tame reduction curve (dB)
};

/** Double-precision 12-band Dynamic EQ built on Cytomic TPT/ZDF State Variable Filters:
    - Click-free audio-rate modulation for per-band downward & upward Dynamic EQ (internal or Ext SC)
    - 9 filter shapes (Bell, Low/High Shelf, Low/High Cut 6..48 dB/oct, Notch, BandPass, Tilt Shelf, AllPass)
    - Per-band Stereo / Left / Right / Mid / Side placement
    - Zero Latency (0 samples) and Natural Phase (2x linear-phase halfband OS, 23 samples PDC)
    - Closed-loop BS.1770-4 LUFS Auto-Gain, Band Solo audition, Input/Output trim, Gain Scale, Invert, Delta */
class EqEngine
{
public:
    static constexpr int kMaxSections = 4; // up to 48 dB/oct Butterworth (4 x 2nd-order SVF)

    /** `allowLinearPhase = false` skips the FIR convolver and its design thread (offline helpers that never
        use Linear Phase); Linear Phase then falls back to Zero Latency. */
    void prepare (double sampleRate, bool allowLinearPhase = true);
    void reset();

    void setParams (const EqParams& params, bool snap = false);
    const EqParams& targetParams() const { return target; }

    /** Exact integer sample latency (0 in Zero Latency, 23 in Natural Phase, FIR delay in Linear Phase). */
    int latencySamples() const;
    static int latencyFor (const EqParams& p, double sampleRate);

    /** Offline rendering / tests: install the Linear Phase filter for the current parameters right away
        instead of waiting for the background designer and crossfade. Not real-time safe. */
    void finishLinearPhaseDesign();
    bool isLinearPhaseSettled() const { return !firAvailable || (fir.isSettled() && !firDirty); }
    void wakeLinearPhase() noexcept { if (firAvailable) fir.wake(); }

    /** Process stereo (or mono when right == nullptr) audio in-place, with optional external sidechain. */
    BlockMeters process (float* left, float* right, std::size_t numSamples, const float* extScLeft = nullptr,
                         const float* extScRight = nullptr);

    /** Exact digital magnitude response (dB) of one band at `freqHz`, including dynamic offset and scale/invert. */
    static float bandResponseDb (const BandParams& b, float dynOffsetDb, float gainScale, bool invert, double freqHz,
                                 double sampleRate, PhaseMode phaseMode);

    /** Combined magnitude response (dB) of all active non-bypassed bands at `freqHz`. */
    static float totalResponseDb (const EqParams& p, const std::array<float, kMaxBands>& dynOffsets, double freqHz,
                                  double sampleRate);

private:
    struct SvfD
    {
        double ic1 = 0.0, ic2 = 0.0;
        double a1 = 0.0, a2 = 0.0, a3 = 0.0;
        double m0 = 1.0, m1 = 0.0, m2 = 0.0;
        double v1 = 0.0, v2 = 0.0; // last bandpass / lowpass states (quadrature pair at the centre frequency)

        void reset() { ic1 = ic2 = v1 = v2 = 0.0; }

        void setCoeffs (double g, double k, double c0, double c1, double c2) noexcept
        {
            a1 = 1.0 / (1.0 + g * (g + k));
            a2 = g * a1;
            a3 = g * a2;
            m0 = c0;
            m1 = c1;
            m2 = c2;
        }

        double process (double v0) noexcept
        {
            const double v3 = v0 - ic2;
            v1 = a1 * ic1 + a2 * v3;
            v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0 * v1 - ic1;
            ic2 = 2.0 * v2 - ic2;
            return m0 * v0 + m1 * v1 + m2 * v2;
        }
    };

    /** First-order low/high-pass (transposed direct form II): bilinear, or magnitude-matched in Zero Latency. */
    struct OnePoleD
    {
        double s = 0.0;
        double b0 = 1.0, b1 = 0.0, p = 0.0;

        void reset() { s = 0.0; }
        void set (double freqHz, double rate, bool hp, bool matched) noexcept;

        double process (double x) noexcept
        {
            const double y = b0 * x + s;
            s = b1 * x + p * y;
            return y;
        }
    };

    struct BiquadD
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;
        void reset() { z1 = z2 = 0.0; }
        double process (double x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    struct BandState
    {
        SvfD secL[kMaxSections];
        SvfD secR[kMaxSections];
        OnePoleD poleL, poleR;
        SvfD detL, detR; // dynamic sidechain detector bandpass/shelf tap

        int numSvf = 1;
        bool useOnePole = false;

        // Smoothed per-band parameters
        double sFreq = 1000.0;
        double sGain = 0.0;
        double sQ = 1.0;
        double sDynRange = 0.0;
        double sBandMix = 0.0;

        // Dynamic detector state
        double envSq = 0.0;
        double autoBaseSq = 1.0e-5;
        double dynGainDb = 0.0;
        double attCoeff = 0.99;
        double relCoeff = 0.999;
        // Quadrature envelope: blend weight (1 at bass, 0 above ~400 Hz) and the scale/tap of the 90-degree partner
        double quadW = 0.0;
        double quadScale = 1.0;
        bool quadFromV2 = true;

        double satX1[2]{}; // Analog Character ADAA history (previous band difference sample per channel)

        // Cached design params to avoid redundant trig when static
        double cachedFreq = -1.0;
        double cachedGain = 999.0;
        double cachedQ = -1.0;
        double cachedRate = -1.0;
        BandShape cachedShape = BandShape::Bell;
        int cachedSlope = -1;
        int coeffHold = 0;
        bool wasActive = false;

        void reset();
    };

    void updateSoloFilter (int soloIdx);
    void updateBandFilter (BandState& bs, const BandParams& bp, double effectiveGainDb, double rate);
    void processBandsAtRate (double& l, double& r, double scL, double scR, double rate, bool hasExtSc, double dynSmooth,
                             double autoBaseAlpha, bool dynamicOnly = false);
    static bool firChanged (const EqParams& a, const EqParams& b);
    void setupLufsFilters (double baseSr);
    void setupCharacter (Character c);
    double characterResidual (double x, double& x1) const noexcept;

    double sr = 48000.0;
    double paramSmoothCoeff = 0.99;

    EqParams target{};
    double sInputGainDb = 0.0;
    double sOutputGainDb = 0.0;
    double sGainScale = 1.0;
    double sBypassMix = 1.0;

    // Analog Character waveshaper f(x) = (tanh(a(x+b)) - tanh(ab)) / (a(1 - tanh^2(ab))), unity slope at 0
    Character lastCharacter = Character::Clean;
    double satA = 1.0, satB = 0.0, satT0 = 0.0, satNorm = 1.0;

    std::array<BandState, kMaxBands> bands{};

    // Band Solo audition filter
    SvfD soloL, soloR;
    double soloCachedFreq = -1.0, soloCachedQ = -1.0, soloCachedRate = -1.0;
    BandShape soloCachedShape = BandShape::Bell;
    int lastSoloBand = -1;

    // Natural Phase 2x linear-phase oversampler (main L/R + optional ext SC L/R)
    HalfbandStage2x osMainL, osMainR, osScL, osScR;
    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::None> natScDelay;
    PhaseMode lastPhaseMode = PhaseMode::ZeroLatency;

    // Linear Phase: static curve FIR + delay lines that line the dynamic stage's sidechain and the
    // Analog Character reference up with the FIR output
    LinearPhaseFir fir;
    bool firAvailable = false, firDirty = true;
    EqParams firRequested{};
    std::vector<double> firDelay; // interleaved inL, inR, scL, scR
    int firDelayMask = 0, firDelayWrite = 0;
    double firSatX1[2]{};

    // Per-band Spectral dynamics stage (after the EQ, only in the path while a band uses it)
    SpectralDynamics spectral;
    bool spectralWasUsed = false;

    // Delay alignment ring for unity bypass and Delta nulling in Natural / Linear Phase modes
    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::None> dryDelay;

    // Closed-loop BS.1770-4 Auto-Gain
    BiquadD kwInShelfL, kwInShelfR, kwInHpL, kwInHpR;
    BiquadD kwOutShelfL, kwOutShelfR, kwOutHpL, kwOutHpR;
    double lufsInPower = 1.0e-6;
    double lufsOutPower = 1.0e-6;
    bool lufsSeeded = false;
    bool autoGainWasOn = false;
    double autoGainDb = 0.0;
};
} // namespace justeq
