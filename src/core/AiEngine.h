#pragma once

#include "Analyzer.h"
#include "EqEngine.h"

#include <array>
#include <cstddef>
#include <string>

namespace justeq
{
enum class SourceProfile : int
{
    Auto = 0,
    Vocal = 1,
    Drums = 2,
    Bass = 3,
    Bus = 4,
    Guitar = 5,
    Keys = 6,
    Synth = 7,
    Strings = 8,
    Horns = 9
};

constexpr int kNumProfiles = 9;

inline const char* profileName (SourceProfile p)
{
    switch (p)
    {
        case SourceProfile::Auto:    return "Auto";
        case SourceProfile::Vocal:   return "Vocal";
        case SourceProfile::Drums:   return "Drums";
        case SourceProfile::Bass:    return "Bass";
        case SourceProfile::Bus:     return "Bus";
        case SourceProfile::Guitar:  return "Guitar";
        case SourceProfile::Keys:    return "Keys";
        case SourceProfile::Synth:   return "Synth";
        case SourceProfile::Strings: return "Strings";
        case SourceProfile::Horns:   return "Horns";
    }
    return "Auto";
}

struct AiPrediction
{
    std::array<BandParams, kMaxBands> baseBands {}; // unscaled (100% intensity) bands
    int numBands = 0;
    SourceProfile detectedProfile = SourceProfile::Bus;
    float confidence = 0.0f;
    std::array<float, kNumProfiles> classProbs {};
    bool smartUnmask = false;
    bool referenceMatch = false;
    float beforeErrDb = 0.0f;
    float afterErrDb = 0.0f;
    bool testedOnAudio = false;
    std::string refName;
};

/** Embedded zero-dependency AI engine for justEq:
    - 9-class source classifier (trained on real MUSDB18-HQ + Slakh2100 stems)
    - Empirical P25-P75 target corridors (leaves balanced regions untouched, only fixes genuine outliers)
    - Narrowband FFT resonance detector -> surgical dynamic SVF cuts
    - External-sidechain Smart Unmask -> sidechain-triggered dynamic collision carving
    - Parametric Match Reference -> fits 6-8 editable bands (zero latency)
    - refineOnAudio() -> verifies proposed EQ on the 15 s captured track */
class AiEngine
{
public:
    static std::array<float, kNumProfiles> classify (const SignalFeatures& features,
                                                     SourceProfile& topOut, float& confOut);

    static AiPrediction predictSmartLearn (const SignalFeatures& features,
                                           const SpectralProfile& spectrum,
                                           SourceProfile selectedProfile);

    static AiPrediction predictSmartUnmask (const SpectralProfile& mainSpec,
                                            const SpectralProfile& scSpec);

    static AiPrediction matchReference (const SpectralProfile& trackSpec,
                                        const SpectralProfile& refSpec,
                                        const std::string& refName);

    /** Tests the proposed EQ on the 15 s captured audio buffer and scales back if it overshoots. */
    static void refineOnAudio (AiPrediction& pred, float intensity,
                               const float* left, const float* right, std::size_t numSamples, double sampleRate,
                               const std::atomic<bool>* shouldStop = nullptr);

    /** Applies `intensity` (0.5..1.5) to `base.baseBands` and returns the resulting band array. */
    static std::array<BandParams, kMaxBands> applyIntensity (const AiPrediction& base, float intensity);

    /** One plain-English sentence summarizing what Smart Learn / Unmask / Match chose and why. */
    static std::string explain (const AiPrediction& pred, float intensity = 1.0f);
};
} // namespace justeq
