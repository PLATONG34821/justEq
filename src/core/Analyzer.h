#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <vector>

namespace justeq
{
/** 31 ISO 1/3-octave band centres from 20 Hz to 20 kHz, used for Smart Learn target corridors,
    Match Reference curve fitting, and External Sidechain Unmasking. */
constexpr std::size_t kThirdOctBands = 31;

inline constexpr std::array<float, kThirdOctBands> kThirdOctHz{
    20.0f,   25.0f,   31.5f,   40.0f,   50.0f,   63.0f,    80.0f,    100.0f,   125.0f,  160.0f,  200.0f,
    250.0f,  315.0f,  400.0f,  500.0f,  630.0f,  800.0f,   1000.0f,  1250.0f,  1600.0f, 2000.0f, 2500.0f,
    3150.0f, 4000.0f, 5000.0f, 6300.0f, 8000.0f, 10000.0f, 12500.0f, 16000.0f, 20000.0f
};

/** 26-dimensional acoustic descriptor matching the real-stem Source Classifier trained on MUSDB18-HQ + Slakh2100. */
struct SignalFeatures
{
    static constexpr std::size_t kBands = 8;
    static constexpr std::size_t kBaseDim = 14;
    static constexpr std::size_t kDim = kBaseDim + kBands + 4;

    float lufsIntegrated = -24.0f;
    float peakDb = -12.0f;
    float rmsP90Db = -16.0f;
    float rmsP50Db = -20.0f;
    float rmsP10Db = -28.0f;
    float crestDb = 10.0f;
    float dynamicSpreadDb = 8.0f;
    float transientDensity = 2.0f;
    float attackSharpness = 3.0f;
    float decayRate = 1.5f;
    float subEnergyRatio = 0.25f;
    float midEnergyRatio = 0.50f;
    float highEnergyRatio = 0.15f;
    float stereoWidth = 0.10f;

    std::array<float, kBands> bandShapeDb{ -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f };
    float spectralFlux = 1.0f;
    float zcrMean = 1.0f;
    float zcrSpread = 0.3f;
    float modulationDb = 2.0f;

    float tailPeakDb = -100.0f;
    bool valid = false;

    std::array<float, kDim> toVector() const
    {
        return { lufsIntegrated,  peakDb,           rmsP90Db,        rmsP50Db,       rmsP10Db,       crestDb,
                 dynamicSpreadDb, transientDensity, attackSharpness, decayRate,      subEnergyRatio, midEnergyRatio,
                 highEnergyRatio, stereoWidth,      bandShapeDb[0],  bandShapeDb[1], bandShapeDb[2], bandShapeDb[3],
                 bandShapeDb[4],  bandShapeDb[5],   bandShapeDb[6],  bandShapeDb[7], spectralFlux,   zcrMean,
                 zcrSpread,       modulationDb };
    }
};

struct ResonancePeak
{
    float freqHz = 0.0f;
    float prominenceDb = 0.0f; // height above local 1/3-octave floor
    float levelDb = -70.0f;    // absolute energy in the narrow peak
    float crestDb = 0.0f;      // temporal 90th - 50th percentile (intermittent vs static)
};

struct SpectralProfile
{
    /** Mean dB level per 1/3-octave band, normalized so mean across 125 Hz..8 kHz == 0 dB. */
    std::array<float, kThirdOctBands> bandRelDb{};
    /** Absolute mean dB level per 1/3-octave band (dBFS). */
    std::array<float, kThirdOctBands> bandAbsDb{};
    /** Temporal crest (P90 - P50 in dB) per 1/3-octave band: high = intermittent mud/sibilance. */
    std::array<float, kThirdOctBands> bandCrestDb{};
    /** Top narrowband resonant peaks detected in 120 Hz..12 kHz (sorted by prominence). */
    std::vector<ResonancePeak> resonances;
    float broadbandMeanDb = -70.0f;
    bool valid = false;
};

/** Exact ITU-R BS.1770-4 K-weighting biquad coefficients for arbitrary sample rate. */
std::array<std::array<double, 5>, 2> kWeightingCoefficients (double sampleRate);

/** Pure-C++ radix-2 real-input FFT magnitude analysis -> 31-band 1/3-octave profile + narrow resonances. */
SpectralProfile analyzeSpectrum (const float* left, const float* right, std::size_t numSamples, double sampleRate,
                                 const std::atomic<bool>* shouldStop = nullptr);

/** Streaming 10 ms frame analyzer (source classification + LUFS / active frame tracking for Smart Learn). */
class FeatureAnalyzer
{
public:
    static constexpr std::size_t kRingSize = 400;
    static constexpr std::size_t kMaxLearnFrames = 2000;

    void prepare (double sampleRate);
    void reset();
    void resetLearn();

    int pushSamples (const float* left, const float* right, std::size_t numSamples);

    int activeLearnFrames() const { return (int) learnFrames.size(); }
    SignalFeatures computeLearnFeatures() const;
    SignalFeatures computeRecentFeatures (int windowFrames) const;
    float recentLufs (int windowFrames = 60) const;
    float recentPeakDb (int windowFrames = 20) const;

private:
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

    struct FrameStats
    {
        float kWeightedMeanSq = 0.0f;
        float rawMeanSq = 0.0f;
        float peakLin = 0.0f;
        float subSq = 0.0f;
        float midSq = 0.0f;
        float highSq = 0.0f;
        float midChanSq = 0.0f;
        float sideChanSq = 0.0f;
        std::array<float, SignalFeatures::kBands> bandSq{};
        int zeroCrossings = 0;
    };

    void setupFilters();
    void commitFrame();
    static SignalFeatures summarize (const FrameStats* frames, std::size_t count);

    double sr = 48000.0;
    int samplesPerFrame = 480;
    int sampleCountInFrame = 0;
    FrameStats current{};

    BiquadD kwShelfL, kwShelfR, kwHpL, kwHpR;
    BiquadD lpSub, bpMidHp, bpMidLp, hpHigh;
    std::array<BiquadD, SignalFeatures::kBands> bandFilters{};
    double lastMid = 0.0;

    std::array<FrameStats, kRingSize> ring{};
    std::size_t ringWrite = 0;
    std::size_t ringFilled = 0;
    std::vector<FrameStats> learnFrames;
};
} // namespace justeq
