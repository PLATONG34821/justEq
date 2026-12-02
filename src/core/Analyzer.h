#pragma once
#include "FeatureAnalyzer.h"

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



/** Pure-C++ radix-2 real-input FFT magnitude analysis -> 31-band 1/3-octave profile + narrow resonances. */
SpectralProfile analyzeSpectrum (const float* left, const float* right, std::size_t numSamples, double sampleRate,
                                 const std::atomic<bool>* shouldStop = nullptr);

class FeatureAnalyzer : public FeatureAnalyzerCore
{
public:
    static constexpr std::size_t kMaxLearnFrames = 2000;
    FeatureAnalyzer() : FeatureAnalyzerCore (kMaxLearnFrames) {}
    float recentLufs (int frames = 60) const { return FeatureAnalyzerCore::recentLufs (frames); }
    float recentPeakDb (int frames = 20) const { return FeatureAnalyzerCore::recentPeakDb (frames); }
};
} // namespace justeq
