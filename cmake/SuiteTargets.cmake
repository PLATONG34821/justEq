# Shared by the just plug-ins: edit justAudio/shared/cmake/SuiteTargets.cmake, then run python3 shared/sync.py.
# Shared suite font resources and JUCE target configuration.
function(justeq_add_fonts target)
    juce_add_binary_data(${target} SOURCES
        resources/fonts/Inter-ExtraLight.ttf resources/fonts/Inter-Light.ttf
        resources/fonts/Inter-Regular.ttf resources/fonts/Inter-SemiBold.ttf)
endfunction()
function(justeq_juce_settings target scope)
    target_compile_definitions(${target} ${scope} JUCE_WEB_BROWSER=0 JUSTEQ_VERSION="${PROJECT_VERSION}")
    target_link_libraries(${target} PRIVATE justeq_core ${JUSTEQ_EXTRA_LIBRARIES} ${ARGN})
    if(JUSTEQ_ENABLE_MP3)
        target_compile_definitions(${target} ${scope} JUCE_USE_MP3AUDIOFORMAT=1)
    endif()
endfunction()
