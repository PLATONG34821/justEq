# Reuse the already-pinned Eigen headers in the static, dense Ceres build.
add_library(Eigen3::Eigen INTERFACE IMPORTED GLOBAL)
target_include_directories(Eigen3::Eigen SYSTEM INTERFACE "${eigen_SOURCE_DIR}")
file(WRITE "${CMAKE_FIND_PACKAGE_REDIRECTS_DIR}/Eigen3Config.cmake"
    "set(Eigen3_VERSION ${JUSTEQ_EIGEN_VERSION})\nset(EIGEN3_INCLUDE_DIRS \"${eigen_SOURCE_DIR}\")\n")
file(WRITE "${CMAKE_FIND_PACKAGE_REDIRECTS_DIR}/Eigen3ConfigVersion.cmake"
    "set(PACKAGE_VERSION ${JUSTEQ_EIGEN_VERSION})\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n")

function(justeq_add_reference_solver)
    set(MINIGLOG ON)
    foreach(option IN ITEMS GFLAGS SUITESPARSE USE_CUDA LAPACK EIGENSPARSE SCHUR_SPECIALIZATIONS
            BUILD_TESTING BUILD_EXAMPLES BUILD_BENCHMARKS BUILD_SHARED_LIBS PROVIDE_UNINSTALL_TARGET)
        set(${option} OFF)
    endforeach()
    FetchContent_Declare(ceres
        URL https://codeload.github.com/ceres-solver/ceres-solver/tar.gz/refs/tags/2.2.0
        URL_HASH SHA256=12efacfadbfdc1bbfa203c236e96f4d3c210bed96994288b3ff0c8e7c6f350d4
        EXCLUDE_FROM_ALL SYSTEM)
    FetchContent_MakeAvailable(ceres)
    set(JUSTEQ_CERES_LICENSE "${ceres_SOURCE_DIR}/LICENSE" PARENT_SCOPE)
endfunction()
justeq_add_reference_solver()
