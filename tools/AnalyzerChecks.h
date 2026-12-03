// Shared by the just plug-ins: edit justAudio/shared/tools/AnalyzerChecks.h, then run python3 shared/sync.py.
#pragma once
#include "../src/core/AnalysisMath.h"
#include "../src/core/Loudness.h"
#include "Check.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

template <typename Analyzer>
void checkAnalyzerRecovery()
{
    Analyzer analyzer;
    analyzer.prepare (48000.0);
    std::vector<float> x (48000);
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] = 0.2f * std::sin (i * 0.03f);
    x[100] = std::numeric_limits<float>::quiet_NaN();
    x[200] = std::numeric_limits<float>::infinity();
    analyzer.pushSamples (x.data(), nullptr, x.size());
    auto f = analyzer.computeLearnFeatures();
    bool finite = f.valid;
    for (float v : f.toVector())
        finite = finite && std::isfinite (v);
    check (finite, "Analyzer recovers from NaN/Inf input without poisoning its filters");
    analyzer.reset();
    check (analyzer.activeLearnFrames() == 0 && !analyzer.computeLearnFeatures().valid,
           "Analyzer reset clears collected and learned frames");

    // Large finite samples (> 1.84e19) must not overflow accumulators to Inf/NaN
    std::vector<float> huge (4800, 1.0e20f);
    analyzer.pushSamples (huge.data(), huge.data(), huge.size());
    auto fh = analyzer.computeLearnFeatures();
    bool hugeFinite = fh.valid;
    for (float v : fh.toVector())
        hugeFinite = hugeFinite && std::isfinite (v);
    check (hugeFinite, "Analyzer handles huge finite samples without Inf/NaN overflow");
    analyzer.reset();

    // Null pointer guard and monotonic silence floor in recentLufs()
    check (analyzer.pushSamples (nullptr, nullptr, 128) == 0, "Analyzer ignores nullptr input safely");
    std::vector<float> quiet (4800, 3.0e-5f);
    analyzer.pushSamples (quiet.data(), quiet.data(), quiet.size());
    const float lufsQuiet = analyzer.recentLufs (10);
    std::vector<float> silence (48000, 0.0f);
    analyzer.pushSamples (silence.data(), silence.data(), silence.size());
    const float lufsSilent = analyzer.recentLufs (10);
    check (std::isfinite (lufsQuiet) && std::isfinite (lufsSilent) && lufsSilent <= lufsQuiet && lufsSilent == -70.0f,
           "recentLufs stays bounded at -70 LUFS without jumping upward on silence");

    // AnalysisMath & Loudness NaN / invalid sample-rate guards
    const float nanF = std::numeric_limits<float>::quiet_NaN();
    const double nanD = std::numeric_limits<double>::quiet_NaN();
    check (std::isfinite (justeq::analysis::sqToDb (nanD)) && std::isfinite (justeq::analysis::linToDb (nanF)),
           "AnalysisMath sqToDb and linToDb sanitize NaN inputs");
    bool kwOk = true;
    for (double badRate : { 0.0, -48000.0, 100.0, nanD })
        for (const auto& stage : justeq::kWeightingCoefficients (badRate))
            for (double coeff : stage)
                kwOk = kwOk && std::isfinite (coeff);
    check (kwOk, "kWeightingCoefficients produces finite coefficients for invalid sample rates");
}
