cmake_minimum_required(VERSION 3.28)

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")
    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Build architecture on Apple")
    endif()
endif()

set(JUSTEQ_LANGUAGES C CXX)
if(APPLE)
    list(APPEND JUSTEQ_LANGUAGES OBJC OBJCXX)
endif()
project(justEq VERSION 0.0.1 LANGUAGES ${JUSTEQ_LANGUAGES})

include(cmake/SuiteSetup.cmake)
include(cmake/SuiteTargets.cmake)


include(cmake/Packaging.cmake)
include(cmake/SuiteSimd.cmake)

# Match justStem's pinned FFT dependency.
FetchContent_Declare(signalsmith-linear
    URL https://codeload.github.com/Signalsmith-Audio/linear/tar.gz/refs/tags/0.6.4
    URL_HASH SHA256=2cb10d84b96c626255ab46c4aa4c80f64ae532be487063cff6a08903c1445a56
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM)
FetchContent_MakeAvailable(signalsmith-linear)

# Eigen is header-only.
set(JUSTEQ_EIGEN_VERSION 5.0.1)
set(JUSTEQ_EIGEN_SOURCE_URL "https://gitlab.com/libeigen/eigen/-/archive/${JUSTEQ_EIGEN_VERSION}/eigen-${JUSTEQ_EIGEN_VERSION}.tar.gz")
FetchContent_Declare(eigen
    URL "${JUSTEQ_EIGEN_SOURCE_URL}"
    URL_HASH SHA256=e9c326dc8c05cd1e044c71f30f1b2e34a6161a3b6ecf445d56b53ff1669e3dec
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(eigen)
include(cmake/ReferenceSolver.cmake)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/Eigen-SOURCE.txt" CONTENT [=[
This build uses Eigen @JUSTEQ_EIGEN_VERSION@ under the Mozilla Public License 2.0.
The unmodified Eigen source is available at @JUSTEQ_EIGEN_SOURCE_URL@.
See COPYING.MPL2 and the accompanying third-party notices.
]=] @ONLY)

# ---------------------------------------------------------------- core: real-time DSP + analyzer + AI
add_library(justeq_core STATIC
    src/core/EqEngine.cpp
    src/core/FeatureAnalyzer.cpp
    src/core/Analyzer.cpp
    src/core/AiEngine.cpp
    src/core/LinearPhase.cpp
    src/core/SpectralDynamics.cpp)
target_include_directories(justeq_core PUBLIC src/core)
target_include_directories(justeq_core SYSTEM PRIVATE "${xsimd_SOURCE_DIR}/include")
target_include_directories(justeq_core SYSTEM PRIVATE "$<TARGET_PROPERTY:juce::juce_dsp,INTERFACE_INCLUDE_DIRECTORIES>")
target_compile_definitions(justeq_core PRIVATE "$<TARGET_PROPERTY:juce::juce_core,INTERFACE_COMPILE_DEFINITIONS>")
target_link_libraries(justeq_core INTERFACE juce::juce_dsp)
target_include_directories(justeq_core SYSTEM PRIVATE "${eigen_SOURCE_DIR}")
target_compile_definitions(justeq_core PRIVATE EIGEN_MPL2_ONLY)
find_package(Threads REQUIRED)
target_link_libraries(justeq_core PUBLIC Threads::Threads signalsmith-linear PRIVATE Ceres::ceres)
if(MSVC)
    target_compile_options(justeq_core PRIVATE /W4)
else()
    target_compile_options(justeq_core PRIVATE -Wall -Wextra)
endif()

# ---------------------------------------------------------------- embedded Inter fonts
justeq_add_fonts(justeq_fonts)

set(JUSTEQ_PLUGIN_SOURCES
    src/plugin/PluginProcessor.cpp
    src/plugin/PluginEditor.cpp
    src/plugin/ui/ThemeCore.cpp
    src/plugin/ui/ThemeButtons.cpp
    src/plugin/ui/Theme.cpp
    src/plugin/ui/Widgets.cpp
    src/plugin/ui/EqCanvas.cpp
    src/plugin/ui/MixView.cpp
    src/io/UpdateCheck.cpp
    src/io/InstanceShare.cpp)



# ---------------------------------------------------------------- the plug-in (VST3, plus AU on macOS)
set(JUSTEQ_FORMATS VST3)
if(APPLE)
    list(APPEND JUSTEQ_FORMATS AU)
endif()

juce_add_plugin(justEq
    COMPANY_NAME "just"               # the family's name in DAWs, shared across the just suite
    BUNDLE_ID "com.justeq.justeq"
    PLUGIN_MANUFACTURER_CODE Cvtl     # shared manufacturer code across the just family
    PLUGIN_CODE Je01
    FORMATS ${JUSTEQ_FORMATS}
    PRODUCT_NAME "justEq"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    NEEDS_CURL TRUE  # Linux: the once-a-day update check (JUCE sets JUCE_USE_CURL from this)
    VST3_CATEGORIES Fx EQ
    AU_MAIN_TYPE kAudioUnitType_Effect)

target_sources(justEq PRIVATE ${JUSTEQ_PLUGIN_SOURCES})
justeq_juce_settings(justEq PUBLIC juce::juce_audio_utils juce::juce_dsp)
target_compile_definitions(justEq PUBLIC JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(justEq PRIVATE justeq_fonts)
target_link_libraries(justEq PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)

# Ship the notice alongside the binary, before signing or installing the bundle.
foreach(format IN LISTS JUSTEQ_FORMATS)
    set(plugin_target "justEq_${format}")
    if(APPLE)
        set(license_dir "$<TARGET_BUNDLE_CONTENT_DIR:${plugin_target}>/Resources")
    else()
        set(license_dir "$<TARGET_FILE_DIR:${plugin_target}>/../Resources")
    endif()
    add_custom_command(TARGET ${plugin_target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${license_dir}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${signalsmith-linear_SOURCE_DIR}/LICENSE.txt" "${license_dir}/Signalsmith-Linear-LICENSE.txt"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${JUSTEQ_CERES_LICENSE}" "${license_dir}/Ceres-LICENSE.txt"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${xsimd_SOURCE_DIR}/LICENSE" "${license_dir}/xsimd-LICENSE.txt"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${license_dir}/Eigen"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_BINARY_DIR}/Eigen-SOURCE.txt"
            "${eigen_SOURCE_DIR}/COPYING.MPL2" "${eigen_SOURCE_DIR}/COPYING.README"
            "${eigen_SOURCE_DIR}/COPYING.BSD" "${eigen_SOURCE_DIR}/COPYING.MINPACK"
            "${eigen_SOURCE_DIR}/COPYING.APACHE" "${license_dir}/Eigen/"
        VERBATIM)
endforeach()

option(JUSTEQ_INSTALL_PLUGINS "Install built plug-ins into the user's plug-in folders after building" ON)

if(APPLE)
    if(JUSTEQ_INSTALL_PLUGINS AND DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
        justeq_package(justEq_VST3 INSTALL_DIR "$ENV{HOME}/Library/Audio/Plug-Ins/VST3")
        justeq_package(justEq_AU INSTALL_DIR "$ENV{HOME}/Library/Audio/Plug-Ins/Components")
    else()
        justeq_package(justEq_VST3)
        justeq_package(justEq_AU)
    endif()
elseif(WIN32)
    justeq_package(justEq_VST3)
else()
    if(JUSTEQ_INSTALL_PLUGINS AND DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
        justeq_package(justEq_VST3 INSTALL_DIR "$ENV{HOME}/.vst3")
    else()
        justeq_package(justEq_VST3)
    endif()
endif()

# ---------------------------------------------------------------- developer tests & dataset target generator
add_executable(justeq_selftest tools/selftest.cpp)
target_link_libraries(justeq_selftest PRIVATE justeq_core)
target_compile_definitions(justeq_selftest PRIVATE JUCE_USE_CURL=0)
if(NOT MSVC)
    target_compile_options(justeq_selftest PRIVATE -Wall -Wextra)
endif()

include(cmake/SuiteCli.cmake)
add_executable(justeq_learn_eval tools/learn_eval.cpp)
target_link_libraries(justeq_learn_eval PRIVATE justeq_core juce::juce_audio_formats CLI11::CLI11)
target_include_directories(justeq_learn_eval SYSTEM PRIVATE "${eigen_SOURCE_DIR}")
target_compile_definitions(justeq_learn_eval PRIVATE JUCE_USE_CURL=0 EIGEN_MPL2_ONLY)
if(NOT MSVC)
    target_compile_options(justeq_learn_eval PRIVATE -Wall -Wextra)
endif()

set(CSV_BUILD_TESTS OFF)
set(CSV_BUILD_PROGRAMS OFF)
set(CSV_NO_SIMD ON) # Keep the tool usable on x86 hosts without AVX2.
FetchContent_Declare(csv-parser
    URL https://codeload.github.com/vincentlaucsb/csv-parser/tar.gz/refs/tags/v5.6.0
    URL_HASH SHA256=d13c8aaf7c850e0eb0e489e7fd9ccefd3db951e852ef0fc3a097f7528d375850
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(csv-parser)

add_executable(justeq_targets tools/train_targets.cpp)
target_link_libraries(justeq_targets PRIVATE justeq_core juce::juce_audio_formats csv CLI11::CLI11)
target_compile_definitions(justeq_targets PRIVATE JUCE_USE_CURL=0)
if(NOT MSVC)
    target_compile_options(justeq_targets PRIVATE -Wall -Wextra)
endif()

juce_add_console_app(justeq_uitest PRODUCT_NAME "justeq_uitest" NEEDS_CURL TRUE)
target_sources(justeq_uitest PRIVATE tools/uitest.cpp ${JUSTEQ_PLUGIN_SOURCES})
justeq_juce_settings(justeq_uitest PRIVATE juce::juce_audio_utils juce::juce_dsp)
target_compile_definitions(justeq_uitest PRIVATE
    JUCE_MODAL_LOOPS_PERMITTED=1
    JucePlugin_Name="justEq"
    JucePlugin_Build_Standalone=0)
target_link_libraries(justeq_uitest PRIVATE justeq_fonts juce::juce_recommended_config_flags)

# Host-level checks against the INSTALLED plug-ins (VST3 + AU) through JUCE's real plug-in hosting.
juce_add_console_app(justeq_host_test PRODUCT_NAME "justeq_host_test")
target_sources(justeq_host_test PRIVATE tools/host_test.cpp)
target_compile_definitions(justeq_host_test PRIVATE
    HOST_TEST_PLUGIN="justEq"
    HOST_TEST_AU_ID="AudioUnit:Effects/aufx,Je01,Cvtl"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=$<BOOL:${APPLE}>)
target_link_libraries(justeq_host_test PRIVATE
    juce::juce_audio_processors
    juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(justeq_host_test PRIVATE "-framework CoreAudioKit") # AU generic views
endif()

# justEq's own DAW checks (latency per mode, PDC null, Linear Phase edits, shared spectra across processes).
juce_add_console_app(justeq_daw_test PRODUCT_NAME "justeq_daw_test")
target_sources(justeq_daw_test PRIVATE tools/daw_test.cpp src/io/InstanceShare.cpp)
target_compile_definitions(justeq_daw_test PRIVATE
    HOST_TEST_PLUGIN="justEq"
    HOST_TEST_AU_ID="AudioUnit:Effects/aufx,Je01,Cvtl"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=$<BOOL:${APPLE}>)
target_link_libraries(justeq_daw_test PRIVATE
    juce::juce_audio_processors
    juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(justeq_daw_test PRIVATE "-framework CoreAudioKit") # AU generic views
endif()
