# Shared by the just plug-ins: edit justAudio/shared/cmake/Packaging.cmake, then run python3 shared/sync.py.
# Packaging: ad-hoc sign on macOS and install plug-in bundles where DAWs scan them.
#
#   justeq_package(<target> [INSTALL_DIR <dir>])

function(justeq_package target)
    cmake_parse_arguments(ARG "" "INSTALL_DIR" "" ${ARGN})

    if(APPLE)
        set(bundle "$<TARGET_BUNDLE_DIR:${target}>")
        set(bundle_name "$<TARGET_BUNDLE_DIR_NAME:${target}>")
        set(resources "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Resources")
    else()
        get_target_property(format ${target} JUCE_TARGET_KIND_STRING)
        set(binary_dir "$<TARGET_FILE_DIR:${target}>")
        set(resources "${binary_dir}")
        if(format STREQUAL "VST3")
            set(bundle "${binary_dir}/../..")
            set(bundle_name "${PROJECT_NAME}.vst3")
            set(resources "${binary_dir}/../Resources")
        else()
            set(bundle "${binary_dir}")
            set(bundle_name "${PROJECT_NAME}")
        endif()
    endif()

    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${resources}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${neargye-semver_SOURCE_DIR}/LICENSE" "${resources}/Neargye-semver-LICENSE.txt"
        VERBATIM)
    if(APPLE)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND codesign --force --sign - "${bundle}"
            VERBATIM)
    endif()

    if(ARG_INSTALL_DIR)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${ARG_INSTALL_DIR}"
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${ARG_INSTALL_DIR}/${bundle_name}"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${bundle}" "${ARG_INSTALL_DIR}/${bundle_name}"
            VERBATIM)
    endif()
endfunction()
