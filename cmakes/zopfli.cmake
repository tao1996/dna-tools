set(zopfli_dir ${CMAKE_SOURCE_DIR}/platform/external/zopfli)
set(zopfli_cflags
        "-O2"
        "-Wno-unused-parameter"
	    "-Wno-format"
        "-Werror")
        
add_library(zopfli
        ${zopfli_dir}/src/zopfli/blocksplitter.c
        ${zopfli_dir}/src/zopfli/cache.c
        ${zopfli_dir}/src/zopfli/deflate.c
        ${zopfli_dir}/src/zopfli/gzip_container.c
        ${zopfli_dir}/src/zopfli/hash.c
        ${zopfli_dir}/src/zopfli/katajainen.c
        ${zopfli_dir}/src/zopfli/lz77.c
        ${zopfli_dir}/src/zopfli/squeeze.c
        ${zopfli_dir}/src/zopfli/tree.c
        ${zopfli_dir}/src/zopfli/util.c
        ${zopfli_dir}/src/zopfli/zlib_container.c
        ${zopfli_dir}/src/zopfli/zopfli_lib.c)

target_compile_options(zopfli PRIVATE ${zopfli_cflags})