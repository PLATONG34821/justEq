#pragma once
#include "Check.h"
#include <cmath>
#include <limits>
#include <vector>
template <typename Analyzer>
void checkAnalyzerRecovery()
{
    Analyzer analyzer;
    analyzer.prepare (48000.0);
    std::vector<float> x (48000);
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = 0.2f * std::sin (i * 0.03);
    x[100] = std::numeric_limits<float>::quiet_NaN();
    x[200] = std::numeric_limits<float>::infinity();
    analyzer.pushSamples (x.data(), nullptr, x.size());
    auto f = analyzer.computeLearnFeatures();
    bool finite = f.valid;
    for (float v : f.toVector()) finite = finite && std::isfinite (v);
    check (finite, "Analyzer recovers from NaN/Inf input without poisoning its filters");
    analyzer.reset();
    check (analyzer.activeLearnFrames() == 0 && !analyzer.computeLearnFeatures().valid,
           "Analyzer reset clears collected and learned frames");
}
