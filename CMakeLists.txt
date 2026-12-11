cmake_minimum_required(VERSION 3.25...3.29.3)
project(dna LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)

set(EXECUTABLE_OUTPUT_PATH ${PROJECT_SOURCE_DIR}/bin)

add_link_options(-static -s -O2)


# BROTLI
set(BUILD_SHARED_LIBS OFF)
set(BROTLI_BUNDLED_MODE OFF)
add_subdirectory("${CMAKE_SOURCE_DIR}/platform/system/brotli")

# LZ4
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(LZ4_BUILD_CLI OFF)
set(LZ4_BUILD_LEGACY_LZ4C OFF)
set(BUILD_SHARED_LIBS OFF)
set(BUILD_STATIC_LIBS ON)
add_subdirectory("${CMAKE_SOURCE_DIR}/platform/external/lz4/build/cmake" "lz4")

# XZ
set(BUILD_TESTING OFF)
set(HAVE_GETOPT_LONG OFF)
set(CREATE_XZ_SYMLINKS OFF)
set(CREATE_LZMA_SYMLINKS OFF)
set(XZ_TOOL_XZDEC OFF)
set(XZ_TOOL_LZMADEC OFF)
set(XZ_TOOL_LZMAINFO OFF)
set(XZ_TOOL_XZ OFF)
set(XZ_NLS OFF)
add_subdirectory("${CMAKE_SOURCE_DIR}/platform/external/xz" "xz")

# ZSTD
set(ZSTD_BUILD_STATIC ON)
set(ZSTD_BUILD_SHARED OFF)
set(ZSTD_BUILD_PROGRAMS ON)
set(ZSTD_BUILD_CONTRIB OFF)
set(BUILD_TESTING OFF)
set(ZSTD_MULTITHREAD_SUPPORT ON)
set(DZSTD_LEGACY_SUPPORT ON)
add_subdirectory("${CMAKE_SOURCE_DIR}/platform/external/zstd/build/cmake" "zstd")


include(cmakes/core.cmake)
include(cmakes/zopfli.cmake)
include(cmakes/zlib.cmake)
include(cmakes/libbase.cmake)
include(cmakes/bzip2.cmake)
include(cmakes/mincrypt.cmake)
include(cmakes/extras.cmake)
include(cmakes/selinux.cmake)
include(cmakes/logging.cmake)
include(cmakes/boringssl.cmake)
include(cmakes/pcre2.cmake)
include(cmakes/e2fsprogs.cmake)
include(cmakes/erofs-utils.cmake)
include(cmakes/dna.cmake)