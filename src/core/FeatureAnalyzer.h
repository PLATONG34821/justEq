// Shared by the just plug-ins: edit justAudio/shared/src/core/FeatureAnalyzer.h, then run python3 shared/sync.py.
#pragma once

#include "Loudness.h"
#include <array>
#include <cstddef>
#include <vector>

namespace justeq
{
/** 26-dimensional audio descriptor extracted from a window of stereo audio.
    Shared identically between Python training (`scripts/train_model.py`),
    15-second Smart Learn (Option A), and Continuous Live Auto-Ride (Option C). */
struct SignalFeatures
{
    static constexpr std::size_t kBands = 8;    // octave bands centred 80 Hz .. 10 kHz
    static constexpr std::size_t kBaseDim = 14; // features 0..13: what the settings rules and Auto-Ride use
    static constexpr std::size_t kDim = kBaseDim + kBands + 4; // + tone features the source classifier uses

    float lufsIntegrated = -24.0f; // 0: BS.1770 K-weighted loudness (LUFS)
    float peakDb = -12.0f;         // 1: sample peak (dBFS)
    float rmsP90Db = -16.0f;       // 2: 90th percentile 10 ms frame RMS (dBFS)
    float rmsP50Db = -20.0f;       // 3: median 10 ms frame RMS (dBFS)
    float rmsP10Db = -28.0f;       // 4: 10th percentile gated frame RMS (dBFS)
    float crestDb = 10.0f;         // 5: peakDb - overall RMS dB
    float dynamicSpreadDb = 8.0f;  // 6: rmsP90Db - rmsP10Db
    float transientDensity = 2.0f; // 7: detected onsets per second
    float attackSharpness = 3.0f;  // 8: mean positive dB step on onset frames (dB / 10 ms)
    float decayRate = 1.5f;        // 9: mean negative dB step after peaks (dB / 10 ms)
    float subEnergyRatio = 0.25f;  // 10: fraction of broadband energy < 150 Hz
    float midEnergyRatio = 0.50f;  // 11: fraction of broadband energy 250 - 3500 Hz
    float highEnergyRatio = 0.15f; // 12: fraction of broadband energy > 4000 Hz
    float stereoWidth = 0.10f;     // 13: sideEnergy / (midEnergy + sideEnergy + eps)

    // Tone ("timbre") features, for telling sources apart:
    std::array<float, kBands> bandShapeDb{ -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f };
    // 14..21: each octave band's share of the energy (dB, 0 = all of it)
    float spectralFlux = 1.0f; // 22: mean change of that band shape between 10 ms frames (dB): voices move, pads don't
    float zcrMean = 1.0f;      // 23: zero crossings per ms: noisy / breathy / bright vs dark / tonal
    float zcrSpread = 0.3f;    // 24: how much that changes over time (consonants vs held notes)
    float modulationDb = 2.0f; // 25: level wobble around a 250 ms average (syllables, vibrato, tremolo)

    float tailPeakDb = -100.0f; // peak of the latest 80 ms (instant silence gate for Auto-Ride)
    bool valid = false;         // false when signal is silent (< -58 dBFS)

    std::array<float, kDim> toVector() const
    {
        return { lufsIntegrated,  peakDb,           rmsP90Db,        rmsP50Db,       rmsP10Db,       crestDb,
                 dynamicSpreadDb, transientDensity, attackSharpness, decayRate,      subEnergyRatio, midEnergyRatio,
                 highEnergyRatio, stereoWidth,      bandShapeDb[0],  bandShapeDb[1], bandShapeDb[2], bandShapeDb[3],
                 bandShapeDb[4],  bandShapeDb[5],   bandShapeDb[6],  bandShapeDb[7], spectralFlux,   zcrMean,
                 zcrSpread,       modulationDb };
    }

    static SignalFeatures fromVector (const std::array<float, kDim>& v)
    {
        SignalFeatures f;
        f.lufsIntegrated = v[0];
        f.peakDb = v[1];
        f.rmsP90Db = v[2];
        f.rmsP50Db = v[3];
        f.rmsP10Db = v[4];
        f.crestDb = v[5];
        f.dynamicSpreadDb = v[6];
        f.transientDensity = v[7];
        f.attackSharpness = v[8];
        f.decayRate = v[9];
        f.subEnergyRatio = v[10];
        f.midEnergyRatio = v[11];
        f.highEnergyRatio = v[12];
        f.stereoWidth = v[13];
        for (std::size_t b = 0; b < kBands; ++b)
            f.bandShapeDb[b] = v[kBaseDim + b];
        f.spectralFlux = v[22];
        f.zcrMean = v[23];
        f.zcrSpread = v[24];
        f.modulationDb = v[25];
        f.valid = true;
        return f;
    }
};

/** Streaming 10 ms frame analyzer supporting both:
    - Smart Learn (Option A): accumulate ~3.0 s of active audio and summarize.
    - Live Auto-Ride (Option C): rolling ring of 10 ms frames queried over short (400 ms)
      and phrase (2.5 s) windows with zero real-time thread blocking. */
class FeatureAnalyzerCore
{
public:
    explicit FeatureAnalyzerCore (std::size_t limit) : learnFrameLimit (limit) {}
    static constexpr std::size_t kRingSize = 400;
    struct FrameStats
    {
        float kWeightedMeanSq = 0.0f; // L^2 + R^2 after K-weighting
        float rawMeanSq = 0.0f;       // 0.5 * (L^2 + R^2)
        float peakLin = 0.0f;
        float subSq = 0.0f;
        float midSq = 0.0f;
        float highSq = 0.0f;
        float midChanSq = 0.0f;
        float sideChanSq = 0.0f;
        std::array<float, SignalFeatures::kBands> bandSq{};
        int zeroCrossings = 0;
    };

    void prepare (double sampleRate);
    void reset();

    /** Push stereo samples from a background/analyzer worker; returns how many new 10 ms frames completed. */
    int pushSamples (const float* left, const float* right, std::size_t numSamples);

    /** Number of active (non-silent > -58 dBFS) 10 ms frames collected since resetLearn().
        Silent frames are skipped entirely, so pauses neither count nor dilute the analysis. */
    int activeLearnFrames() const { return (int) learnFrames.size(); }
    void resetLearn();
    SignalFeatures computeLearnFeatures() const;

    /** Rolling window features over the most recent `windowFrames` (1 frame = 10 ms). */
    SignalFeatures computeRecentFeatures (int windowFrames) const;

    /** Instantaneous short-term loudness / peak from recent frames for UI readouts. */
    float recentLufs (int windowFrames = 40) const;
    float recentPeakDb (int windowFrames = 15) const;

private:
    struct BiquadD
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;
        void reset() { z1 = z2 = 0.0; }
        double process (double x)
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            if (std::fabs (z1) < 1.0e-25) z1 = 0.0;
            if (std::fabs (z2) < 1.0e-25) z2 = 0.0;
            return y;
        }
    };

    struct FrameAccum
    {
        double kWeightedMeanSq = 0.0;
        double rawMeanSq = 0.0;
        double peakLin = 0.0;
        double subSq = 0.0;
        double midSq = 0.0;
        double highSq = 0.0;
        double midChanSq = 0.0;
        double sideChanSq = 0.0;
        std::array<double, SignalFeatures::kBands> bandSq{};
        int zeroCrossings = 0;
    };

    void setupFilters();
    void commitFrame();
    static SignalFeatures summarize (const FrameStats* frames, std::size_t count);

    double sr = 48000.0;
    int samplesPerFrame = 480; // 10 ms
    int sampleCountInFrame = 0;
    FrameAccum current{};

    BiquadD kwShelfL, kwShelfR, kwHpL, kwHpR;
    BiquadD lpSub, bpMidHp, bpMidLp, hpHigh;
    // The octave filters have b1 = 0 and b2 = -b0. Store each coefficient across bands.
    std::array<double, SignalFeatures::kBands> bandB0{}, bandA1{}, bandA2{}, bandZ1{}, bandZ2{};
    double lastMid = 0.0;

    // Rolling ring buffer of 400 frames (4.0 seconds) for Live Auto-Ride & metering
    const std::size_t learnFrameLimit;
    std::array<FrameStats, kRingSize> ring{};
    std::size_t ringWrite = 0;
    std::size_t ringFilled = 0;

    // Smart Learn buffer: active frames only (up to kMaxLearnFrames)
    std::vector<FrameStats> learnFrames;
};
} // namespace justeq
