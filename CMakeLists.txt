cmake_minimum_required(VERSION 3.28)
include(cmake/SuitePlatform.cmake)
project(justEq VERSION 0.0.1 LANGUAGES ${SUITE_LANGUAGES})

include(cmake/SuiteSetup.cmake)
include(cmake/SuitePackaging.cmake)
include(cmake/SuiteTargets.cmake)
include(cmake/SuiteCore.cmake)
include(cmake/SuiteCli.cmake)
include(cmake/ReferenceSolver.cmake)

# FFT for the spectral dynamics (the same version as justStem).
FetchContent_Declare(signalsmith-linear
    URL https://codeload.github.com/Signalsmith-Audio/linear/tar.gz/refs/tags/0.6.4
    URL_HASH SHA256=2cb10d84b96c626255ab46c4aa4c80f64ae532be487063cff6a08903c1445a56
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM)
FetchContent_MakeAvailable(signalsmith-linear)
justeq_license("${signalsmith-linear_SOURCE_DIR}/LICENSE.txt" Signalsmith-Linear-LICENSE.txt)

# ---------------------------------------------------------------- core: real-time DSP + analyzer + AI
justeq_add_core(
    src/core/EqEngine.cpp
    src/core/EqFilterDesign.cpp
    src/core/FeatureAnalyzer.cpp
    src/core/Analyzer.cpp
    src/core/AiEngine.cpp
    src/core/LinearPhase.cpp
    src/core/SpectralDynamics.cpp)
find_package(Threads REQUIRED)
target_link_libraries(justeq_core PUBLIC Threads::Threads signalsmith-linear PRIVATE Ceres::ceres)

# ---------------------------------------------------------------- the plug-in (VST3, plus AU on macOS)
set(JUSTEQ_PLUGIN_SOURCES
    src/plugin/PluginProcessor.cpp
    src/plugin/ParameterLayout.cpp
    src/plugin/SmartLearn.cpp
    src/plugin/ReferenceMatch.cpp
    src/plugin/ProcessorState.cpp
    src/plugin/Presets.cpp
    src/plugin/Telemetry.cpp
    src/plugin/PluginEditor.cpp
    src/plugin/ui/EditorHeader.cpp
    src/plugin/ui/LearnPanel.cpp
    src/plugin/ui/ThemeCore.cpp
    src/plugin/ui/ThemeButtons.cpp
    src/plugin/ui/ParameterWidgets.cpp
    src/plugin/ui/Theme.cpp
    src/plugin/ui/EqCanvas.cpp
    src/plugin/ui/MixView.cpp
    src/io/UpdateCheck.cpp
    src/io/InstanceShare.cpp)
set(JUSTEQ_PLUGIN_MODULES juce::juce_audio_utils juce::juce_dsp)
justeq_add_plugin(
    CODE Je01
    AU_TYPE kAudioUnitType_Effect
    VST3_CATEGORIES Fx EQ
    SOURCES ${JUSTEQ_PLUGIN_SOURCES}
    MODULES ${JUSTEQ_PLUGIN_MODULES})

# ---------------------------------------------------------------- developer tests and tools
justeq_add_tool(justeq_selftest tools/selftest.cpp)
target_sources(justeq_selftest PRIVATE
    tools/selftest/Filters.cpp
    tools/selftest/Dynamics.cpp
    tools/selftest/Routing.cpp
    tools/selftest/Learning.cpp
    tools/selftest/Regressions.cpp)
justeq_add_uitest(SOURCES ${JUSTEQ_PLUGIN_SOURCES} MODULES ${JUSTEQ_PLUGIN_MODULES})
justeq_add_host_test(justeq_host_test AU_ID aufx,Je01,Cvtl SOURCES tools/host_test.cpp)
# justEq's own DAW checks (latency per mode, PDC null, Linear Phase edits, shared spectra across processes).
justeq_add_host_test(justeq_daw_test AU_ID aufx,Je01,Cvtl SOURCES tools/daw_test.cpp src/io/InstanceShare.cpp)

# Training: how close Learn gets to the targets, and the targets themselves.
justeq_add_tool(justeq_learn_eval tools/learn_eval.cpp juce::juce_audio_formats CLI11::CLI11)
justeq_add_tool(justeq_targets tools/train_targets.cpp juce::juce_audio_formats csv CLI11::CLI11)
