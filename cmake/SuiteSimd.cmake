# Shared SIMD kernels for the octave-band analyzer.
FetchContent_Declare(xsimd
    URL https://codeload.github.com/xtensor-stack/xsimd/tar.gz/refs/tags/14.2.0
    URL_HASH SHA256=21e841ab684b05331e81e7f782431753a029ef7b7d9d6d3ddab837e7782a40ee
    SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(xsimd)
