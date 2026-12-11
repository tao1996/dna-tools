
set(bzip2_dir "${CMAKE_SOURCE_DIR}/platform/external/bzip2")

set(bzip2_cflags
            "-O3"
            "-DUSE_MMAP"
            "-Werror"
            "-Wno-unused-parameter"
)

add_library(bzip2
    "${bzip2_dir}/blocksort.c"
    "${bzip2_dir}/bzlib.c"
    "${bzip2_dir}/compress.c"
    "${bzip2_dir}/crctable.c"
    "${bzip2_dir}/decompress.c"
    "${bzip2_dir}/huffman.c"
    "${bzip2_dir}/randtable.c"
)


target_compile_options(bzip2 PRIVATE ${bzip2_cflags})
target_include_directories(bzip2 PUBLIC ${bzip2_dir})