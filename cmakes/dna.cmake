set(dna_dir ${CMAKE_SOURCE_DIR}/platform/dna)

add_library(extract_f2fs
        ${dna_dir}/f2fs-tools/extract/extract_f2fs.c
        ${dna_dir}/f2fs-tools/lib/libf2fs_io.c
        ${dna_dir}/f2fs-tools/lib/nls_utf8.c
        ${dna_dir}/f2fs-tools/lib/libf2fs.c
        ${dna_dir}/f2fs-tools/lib/libf2fs_zoned.c
        ${dna_dir}/f2fs-tools/fsck/mount.c
        ${dna_dir}/f2fs-tools/fsck/xattr.c
        ${dna_dir}/f2fs-tools/fsck/dir.c
        ${dna_dir}/f2fs-tools/fsck/fsck.c
        ${CMAKE_SOURCE_DIR}/platform/dna/extract_common.c


)

target_include_directories(extract_f2fs PRIVATE
	${dna_dir}/f2fs-tools/include
	${dna_dir}/f2fs-tools/fsck
	${CMAKE_SOURCE_DIR}/platform/external/lz4/lib
	${CMAKE_SOURCE_DIR}/platform/dna
	${CMAKE_SOURCE_DIR}/platform/external/selinux/libselinux/include
	${CMAKE_SOURCE_DIR}/platform/system/core/libsparse/include
	${CMAKE_SOURCE_DIR}/platform/system/core/libcutils/include
	${CMAKE_SOURCE_DIR}/platform/external/e2fsprogs/lib)

add_executable(dna
        ${dna_dir}/dna.cpp
        ${dna_dir}/magiskboot/bootimg.cpp
        ${dna_dir}/magiskboot/compress.cpp
        ${dna_dir}/magiskboot/format.cpp
        ${dna_dir}/magiskboot/cpio.cpp
        ${dna_dir}/magiskboot/base/string_utils.cpp
        ${dna_dir}/sdat2img.cpp
        ${dna_dir}/magiskboot/base/stream.cpp
        ${dna_dir}/magiskboot/base/misc.cpp
        ${dna_dir}/magiskboot/base/xwrap.cpp
        ${dna_dir}/fspatch.cpp
        ${dna_dir}/extract.cpp
        ${dna_dir}/extract_common.c
        ${dna_dir}/extract_e2fs.c
)

    
target_link_libraries(dna
        ext2fs
        mke2fs
        #libf2fs
        selinux
        crypto
        lp  
        simg
        ext4_utils
        partition_tools
        extract_f2fs 
        lz4_static 
        liblzma 
        bzip2
        zopfli 
        mincrypt 
        zlib 
        sparse 
        libbase 
        erofs-utils
        log
        pcre2 
        cutils 
        zstd
        brotlidec
        brotlienc)

target_include_directories(dna PRIVATE
        ${dna_dir}/magiskboot/base
        ${dna_dir}/magiskboot
        ${CMAKE_SOURCE_DIR}/platform/system/brotli/c/include
        ${CMAKE_SOURCE_DIR}/external/dtc/libfdt
        ${CMAKE_SOURCE_DIR}/platform/external/e2fsprogs/lib
        ${CMAKE_SOURCE_DIR}/platform/external/bzip2
        ${CMAKE_SOURCE_DIR}/platform/external/erofs-utils/include
        ${CMAKE_SOURCE_DIR}/platform/external/erofs-utils/include/erofs
        ${CMAKE_SOURCE_DIR}/platform/external/lz4/lib
        ${CMAKE_SOURCE_DIR}/platform/external/zopfli/src
        ${CMAKE_SOURCE_DIR}/platform/external/xz/src/liblzma/api
        ${CMAKE_SOURCE_DIR}/platform/system/mincrypt/include)
        
