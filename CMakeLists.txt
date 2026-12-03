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

# ---------------------------------------------------------------- core: real-time DSP + analyzer + AI (no JUCE)
add_library(justeq_core STATIC
    src/core/EqEngine.cpp
    src/core/FeatureAnalyzer.cpp
    src/core/Analyzer.cpp
    src/core/AiEngine.cpp
    src/core/LinearPhase.cpp
    src/core/SpectralDynamics.cpp)
target_include_directories(justeq_core PUBLIC src/core)
find_package(Threads REQUIRED)
target_link_libraries(justeq_core PUBLIC Threads::Threads)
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
    COMPANY_NAME "just"               # the family's name in DAWs, shared with justStem & justComp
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
if(NOT MSVC)
    target_compile_options(justeq_selftest PRIVATE -Wall -Wextra)
endif()

add_executable(justeq_learn_eval tools/learn_eval.cpp)
target_link_libraries(justeq_learn_eval PRIVATE justeq_core)
if(NOT MSVC)
    target_compile_options(justeq_learn_eval PRIVATE -Wall -Wextra)
endif()

add_executable(justeq_targets tools/train_targets.cpp)
target_link_libraries(justeq_targets PRIVATE justeq_core)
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
