
set(erofs-utils_dir ${CMAKE_SOURCE_DIR}/platform/external/erofs-utils)
file(STRINGS ${erofs-utils_dir}/VERSION version LIMIT_COUNT 1)



set(erofs_cflags
        #-DHAVE_LINUX_TYPES_H
        -DHAVE_SYS_SYSMACROS_H
        -DPACKAGE_VERSION="${version}"
        "-Wall"
        "-Wno-error=#warnings"
        "-Wno-ignored-qualifiers"
        "-Wno-pointer-arith"
        "-Wno-unused-parameter"
        "-Wno-unused-function"
        "-DHAVE_FALLOCATE"
        "-DHAVE_LINUX_TYPES_H"
        "-DHAVE_LIBSELINUX"
        "-DHAVE_LIBUUID"
        "-DLZ4_ENABLED"
        "-DLZ4HC_ENABLED"
        "-DWITH_ANDROID"
        "-DHAVE_MEMRCHR"
        "-DHAVE_SYS_IOCTL_H"
        "-DHAVE_LLISTXATTR"
        "-DHAVE_LGETXATTR"
        "-D_FILE_OFFSET_BITS=64"
        "-DEROFS_MAX_BLOCK_SIZE=16384"
        "-DHAVE_UTIMENSAT"
        "-DHAVE_UNISTD_H"
        "-DHAVE_SYSCONF"
        "-DEROFS_MT_ENABLED"
)
file(GLOB liberofs_srcs "${erofs-utils_dir}/lib/*.c")
list(REMOVE_ITEM liberofs_srcs
    "${erofs-utils_dir}/lib/compressor_libdeflate.c"
    "${erofs-utils_dir}/lib/compressor_libzstd.c"
)
add_library(erofs-utils
        ${liberofs_srcs}
        ${CMAKE_SOURCE_DIR}/platform/dna/extract_erofs.c
        ${erofs-utils_dir}/mkfs/main.c)



target_include_directories(erofs-utils PRIVATE
        ${erofs-utils_dir}/include
        ${erofs-utils_dir}/include/erofs
        ${CMAKE_SOURCE_DIR}/platform/external/selinux/libselinux/include
        ${CMAKE_SOURCE_DIR}/platform/system/core/libcutils/include
        ${CMAKE_SOURCE_DIR}/platform/dna
        ${CMAKE_SOURCE_DIR}/platform/external/e2fsprogs/lib/uuid
        #${CMAKE_SOURCE_DIR}/platform/external/xz/src/liblzma/api
        ${CMAKE_SOURCE_DIR}/platform/external/lz4/lib
)
target_compile_options(erofs-utils PRIVATE ${erofs_cflags})
    