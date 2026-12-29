// justeq_selftest: deterministic verification of justEq's DSP & AI core:
// - Double-precision Cytomic TPT SVF across all 9 shapes and 6..48 dB/oct slopes
// - Zero Latency vs Natural Phase (2x linear-phase OS, exact 23-sample PDC, >100 dB SNR, anti-cramping)
// - Per-band downward/upward Dynamic EQ & External Sidechain unmasking
// - Per-band Stereo / Left / Right / Mid / Side routing
// - Band Solo, Delta nulling, Invert, Gain Scale, Input/Output trim, Unity Bypass, NaN resilience, Auto-Gain
// - Smart Learn resonance detection, Smart Unmask, parametric Match Reference, refineOnAudio & CPU benchmark
// - Matched (cramp-free) Zero Latency, SVF quadrature bass envelope, Analog Character, Linear Phase FIR,
//   per-band Spectral dynamics, Bark-scale masking and Levenberg-Marquardt reference fitting
#include "../src/core/Analyzer.h"
#include "AnalyzerChecks.h"
#include "selftest/Checks.h"

using namespace justeq::tests;

int main()
{
    checkAnalyzerRecovery<justeq::FeatureAnalyzer>();
    testFilterShapes();
    testNaturalPhase();
    testLinearPhase();
    testDynamicEq();
    testSpectralDynamics();
    testTame();
    testRouting();
    testAnalogCharacter();
    testSmartLearn();
    testCpuBenchmark();
    testRegressions();
    return finishChecks();
}
