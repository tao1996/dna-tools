# 220929
set(zlib_dir ${CMAKE_SOURCE_DIR}/platform/external/zlib)

# zlib
add_library(zlib STATIC
        # Optimizations for x86-64
        #        ${zlib_dir}/adler32_simd.c
        #        ${zlib_dir}/crc32_simd.c
        #        ${zlib_dir}/crc_folding.c
        #        ${zlib_dir}/fill_window_sse.c

        # Common sources
        ${zlib_dir}/adler32.c
        ${zlib_dir}/compress.c
        ${zlib_dir}/cpu_features.c
        ${zlib_dir}/crc32.c
        ${zlib_dir}/deflate.c
        ${zlib_dir}/gzclose.c
        ${zlib_dir}/gzlib.c
        ${zlib_dir}/gzread.c
        ${zlib_dir}/gzwrite.c
        ${zlib_dir}/infback.c
        ${zlib_dir}/inffast.c
        ${zlib_dir}/inflate.c
        ${zlib_dir}/inftrees.c
        ${zlib_dir}/trees.c
        ${zlib_dir}/uncompr.c
        ${zlib_dir}/zutil.c)
if (WIN32)
    target_compile_definitions(zlib PRIVATE
            # Enable optimizations: cpu_features.c will enable them at runtime using __cpuid.
            #        ADLER32_SIMD_SSSE3
            #        CRC32_SIMD_SSE42_PCLMUL
            #        INFLATE_CHUNK_READ_64LE

            X86_WINDOWS
            ZLIB_CONST)
else()
    target_compile_definitions(zlib PRIVATE
            # Enable optimizations: cpu_features.c will enable them at runtime using __cpuid.
            #        ADLER32_SIMD_SSSE3
            #        CRC32_SIMD_SSE42_PCLMUL
            #        INFLATE_CHUNK_READ_64LE
            ZLIB_CONST)
endif ()
target_include_directories(zlib PRIVATE ${zlib_dir})

add_library(unzip
    ${zlib_dir}/contrib/minizip/miniunz.c
    ${zlib_dir}/contrib/minizip/unzip.c
    ${zlib_dir}/contrib/minizip/ioapi.c
)
#target_link_libraries(unzip PRIVATE zlib)
target_include_directories(unzip PRIVATE ${zlib_dir}/contrib/minizip)