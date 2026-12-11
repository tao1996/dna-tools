# e2fsprogs

set(e2fsprogs_dir ${CMAKE_SOURCE_DIR}/platform/external/e2fsprogs)


add_library(ext2_blkid
        ${e2fsprogs_dir}/lib/blkid/cache.c
        ${e2fsprogs_dir}/lib/blkid/dev.c
        ${e2fsprogs_dir}/lib/blkid/devname.c
        ${e2fsprogs_dir}/lib/blkid/devno.c
        ${e2fsprogs_dir}/lib/blkid/getsize.c
        ${e2fsprogs_dir}/lib/blkid/llseek.c
        ${e2fsprogs_dir}/lib/blkid/probe.c
        ${e2fsprogs_dir}/lib/blkid/read.c
        ${e2fsprogs_dir}/lib/blkid/resolve.c
        ${e2fsprogs_dir}/lib/blkid/save.c
        ${e2fsprogs_dir}/lib/blkid/tag.c
        ${e2fsprogs_dir}/lib/blkid/version.c)
if (WIN32)
    target_compile_options(ext2_blkid PRIVATE
            -Wno-error=typedef-redefinition # clang
            -Wno-pointer-to-int-cast
            -Wno-unused-variable)
    target_include_directories(ext2_blkid PRIVATE
            ${e2fsprogs_dir}/lib)
else()
    target_compile_options(ext2_blkid PRIVATE
            -Wno-error=attributes
            -Wno-error=pointer-sign
            -Wno-unused-parameter
            -fno-strict-aliasing)
endif ()
target_include_directories(ext2_blkid PRIVATE
        ${e2fsprogs_dir}/lib)

add_library(ext2_e2p
        ${e2fsprogs_dir}/lib/e2p/encoding.c
        ${e2fsprogs_dir}/lib/e2p/errcode.c
        ${e2fsprogs_dir}/lib/e2p/feature.c
        ${e2fsprogs_dir}/lib/e2p/fgetflags.c
        ${e2fsprogs_dir}/lib/e2p/fsetflags.c
        ${e2fsprogs_dir}/lib/e2p/fgetproject.c
        ${e2fsprogs_dir}/lib/e2p/fsetproject.c
        ${e2fsprogs_dir}/lib/e2p/fgetversion.c
        ${e2fsprogs_dir}/lib/e2p/fsetversion.c
        ${e2fsprogs_dir}/lib/e2p/getflags.c
        ${e2fsprogs_dir}/lib/e2p/getversion.c
        ${e2fsprogs_dir}/lib/e2p/hashstr.c
        ${e2fsprogs_dir}/lib/e2p/iod.c
        ${e2fsprogs_dir}/lib/e2p/ljs.c
        ${e2fsprogs_dir}/lib/e2p/ls.c
        ${e2fsprogs_dir}/lib/e2p/mntopts.c
        ${e2fsprogs_dir}/lib/e2p/parse_num.c
        ${e2fsprogs_dir}/lib/e2p/pe.c
        ${e2fsprogs_dir}/lib/e2p/pf.c
        ${e2fsprogs_dir}/lib/e2p/ps.c
        ${e2fsprogs_dir}/lib/e2p/setflags.c
        ${e2fsprogs_dir}/lib/e2p/setversion.c
        ${e2fsprogs_dir}/lib/e2p/uuid.c
        ${e2fsprogs_dir}/lib/e2p/ostype.c
        ${e2fsprogs_dir}/lib/e2p/percent.c)
if (WIN32)
    target_compile_options(ext2_e2p PRIVATE
            -Wno-error=typedef-redefinition # clang
            -Wno-unused-variable)
    target_include_directories(ext2_e2p PRIVATE
            ${e2fsprogs_dir}/include/mingw)
endif ()
target_include_directories(ext2_e2p PRIVATE
        ${e2fsprogs_dir}/lib)
        
#ext2_com_err
add_library(ext2_com_err
        ${e2fsprogs_dir}/lib/et/error_message.c
        ${e2fsprogs_dir}/lib/et/et_name.c
        ${e2fsprogs_dir}/lib/et/init_et.c
        ${e2fsprogs_dir}/lib/et/com_err.c
        ${e2fsprogs_dir}/lib/et/com_right.c)
if (WIN32)
    target_compile_options(ext2_com_err PRIVATE
            -Wno-unused-variable)
endif ()
target_include_directories(ext2_com_err PRIVATE
        ${e2fsprogs_dir}/lib)
            
add_library(ext2fs
        ${e2fsprogs_dir}/lib/ext2fs/ext2_err.c
        ${e2fsprogs_dir}/lib/ext2fs/alloc.c
        ${e2fsprogs_dir}/lib/ext2fs/alloc_sb.c
        ${e2fsprogs_dir}/lib/ext2fs/alloc_stats.c
        ${e2fsprogs_dir}/lib/ext2fs/alloc_tables.c
        ${e2fsprogs_dir}/lib/ext2fs/atexit.c
        ${e2fsprogs_dir}/lib/ext2fs/badblocks.c
        ${e2fsprogs_dir}/lib/ext2fs/bb_inode.c
        ${e2fsprogs_dir}/lib/ext2fs/bitmaps.c
        ${e2fsprogs_dir}/lib/ext2fs/bitops.c
        ${e2fsprogs_dir}/lib/ext2fs/blkmap64_ba.c
        ${e2fsprogs_dir}/lib/ext2fs/blkmap64_rb.c
        ${e2fsprogs_dir}/lib/ext2fs/blknum.c
        ${e2fsprogs_dir}/lib/ext2fs/block.c
        ${e2fsprogs_dir}/lib/ext2fs/bmap.c
        ${e2fsprogs_dir}/lib/ext2fs/check_desc.c
        ${e2fsprogs_dir}/lib/ext2fs/crc16.c
        ${e2fsprogs_dir}/lib/ext2fs/crc32c.c
        ${e2fsprogs_dir}/lib/ext2fs/csum.c
        ${e2fsprogs_dir}/lib/ext2fs/closefs.c
        ${e2fsprogs_dir}/lib/ext2fs/dblist.c
        ${e2fsprogs_dir}/lib/ext2fs/dblist_dir.c
        ${e2fsprogs_dir}/lib/ext2fs/digest_encode.c
        ${e2fsprogs_dir}/lib/ext2fs/dirblock.c
        ${e2fsprogs_dir}/lib/ext2fs/dirhash.c
        ${e2fsprogs_dir}/lib/ext2fs/dir_iterate.c
        ${e2fsprogs_dir}/lib/ext2fs/dupfs.c
        ${e2fsprogs_dir}/lib/ext2fs/expanddir.c
        ${e2fsprogs_dir}/lib/ext2fs/ext_attr.c
        ${e2fsprogs_dir}/lib/ext2fs/extent.c
        ${e2fsprogs_dir}/lib/ext2fs/fallocate.c
        ${e2fsprogs_dir}/lib/ext2fs/fileio.c
        ${e2fsprogs_dir}/lib/ext2fs/finddev.c
        ${e2fsprogs_dir}/lib/ext2fs/flushb.c
        ${e2fsprogs_dir}/lib/ext2fs/freefs.c
        ${e2fsprogs_dir}/lib/ext2fs/gen_bitmap.c
        ${e2fsprogs_dir}/lib/ext2fs/gen_bitmap64.c
        ${e2fsprogs_dir}/lib/ext2fs/get_num_dirs.c
        ${e2fsprogs_dir}/lib/ext2fs/get_pathname.c
        ${e2fsprogs_dir}/lib/ext2fs/getsize.c
        ${e2fsprogs_dir}/lib/ext2fs/getsectsize.c
        ${e2fsprogs_dir}/lib/ext2fs/hashmap.c
        ${e2fsprogs_dir}/lib/ext2fs/i_block.c
        ${e2fsprogs_dir}/lib/ext2fs/icount.c
        ${e2fsprogs_dir}/lib/ext2fs/imager.c
        ${e2fsprogs_dir}/lib/ext2fs/ind_block.c
        ${e2fsprogs_dir}/lib/ext2fs/initialize.c
        ${e2fsprogs_dir}/lib/ext2fs/inline.c
        ${e2fsprogs_dir}/lib/ext2fs/inline_data.c
        ${e2fsprogs_dir}/lib/ext2fs/inode.c
        ${e2fsprogs_dir}/lib/ext2fs/io_manager.c
        ${e2fsprogs_dir}/lib/ext2fs/ismounted.c
        ${e2fsprogs_dir}/lib/ext2fs/link.c
        ${e2fsprogs_dir}/lib/ext2fs/llseek.c
        ${e2fsprogs_dir}/lib/ext2fs/lookup.c
        ${e2fsprogs_dir}/lib/ext2fs/mmp.c
        ${e2fsprogs_dir}/lib/ext2fs/mkdir.c
        ${e2fsprogs_dir}/lib/ext2fs/mkjournal.c
        ${e2fsprogs_dir}/lib/ext2fs/namei.c
        ${e2fsprogs_dir}/lib/ext2fs/native.c
        ${e2fsprogs_dir}/lib/ext2fs/newdir.c
        ${e2fsprogs_dir}/lib/ext2fs/nls_utf8.c
        ${e2fsprogs_dir}/lib/ext2fs/openfs.c
        ${e2fsprogs_dir}/lib/ext2fs/progress.c
        ${e2fsprogs_dir}/lib/ext2fs/punch.c
        ${e2fsprogs_dir}/lib/ext2fs/qcow2.c
        ${e2fsprogs_dir}/lib/ext2fs/rbtree.c
        ${e2fsprogs_dir}/lib/ext2fs/read_bb.c
        ${e2fsprogs_dir}/lib/ext2fs/read_bb_file.c
        ${e2fsprogs_dir}/lib/ext2fs/res_gdt.c
        ${e2fsprogs_dir}/lib/ext2fs/rw_bitmaps.c
        ${e2fsprogs_dir}/lib/ext2fs/sha256.c
        ${e2fsprogs_dir}/lib/ext2fs/sha512.c
        ${e2fsprogs_dir}/lib/ext2fs/swapfs.c
        ${e2fsprogs_dir}/lib/ext2fs/symlink.c
        ${e2fsprogs_dir}/lib/ext2fs/undo_io.c
        ${e2fsprogs_dir}/lib/ext2fs/unix_io.c
        ${e2fsprogs_dir}/lib/ext2fs/sparse_io.c
        ${e2fsprogs_dir}/lib/ext2fs/unlink.c
        ${e2fsprogs_dir}/lib/ext2fs/valid_blk.c
        ${e2fsprogs_dir}/lib/ext2fs/version.c
        # get rid of this?!
        ${e2fsprogs_dir}/lib/ext2fs/test_io.c)

target_include_directories(ext2fs PRIVATE
        ${CMAKE_SOURCE_DIR}/platform/system/core/libsparse/include
        ${e2fsprogs_dir}/lib)
if (WIN32)
    target_include_directories(ext2fs PRIVATE
            ${e2fsprogs_dir}/include/mingw)
    target_compile_options(ext2fs PRIVATE
            -Wno-unused-parameter
            -Wno-error=typedef-redefinition # clang
            -Wno-error=cpp
            -Wno-format
            -Wno-unused-variable)
else()
    target_compile_options(ext2fs PRIVATE -Wno-unused-parameter)
endif ()

#ext2_ss
add_library(ext2_ss
        ${e2fsprogs_dir}/lib/ss/ss_err.c
        ${e2fsprogs_dir}/lib/ss/std_rqs.c
        ${e2fsprogs_dir}/lib/ss/invocation.c
        ${e2fsprogs_dir}/lib/ss/help.c
        ${e2fsprogs_dir}/lib/ss/execute_cmd.c
        ${e2fsprogs_dir}/lib/ss/listen.c
        ${e2fsprogs_dir}/lib/ss/parse.c
        ${e2fsprogs_dir}/lib/ss/error.c
        ${e2fsprogs_dir}/lib/ss/prompt.c
        ${e2fsprogs_dir}/lib/ss/request_tbl.c
        ${e2fsprogs_dir}/lib/ss/list_rqs.c
        ${e2fsprogs_dir}/lib/ss/pager.c
        ${e2fsprogs_dir}/lib/ss/requests.c
        ${e2fsprogs_dir}/lib/ss/data.c
        ${e2fsprogs_dir}/lib/ss/get_readline.c)
target_include_directories(ext2_ss PRIVATE
            ${e2fsprogs_headers})

target_include_directories(ext2_ss PRIVATE
        ${e2fsprogs_dir}/lib)
        
#ext2_quota
add_library(ext2_quota
        ${e2fsprogs_dir}/lib/support/dict.c
        ${e2fsprogs_dir}/lib/support/devname.c
        ${e2fsprogs_dir}/lib/support/mkquota.c
        ${e2fsprogs_dir}/lib/support/parse_qtype.c
        ${e2fsprogs_dir}/lib/support/plausible.c
        ${e2fsprogs_dir}/lib/support/profile.c
        ${e2fsprogs_dir}/lib/support/profile_helpers.c
        ${e2fsprogs_dir}/lib/support/prof_err.c
        ${e2fsprogs_dir}/lib/support/quotaio.c
        ${e2fsprogs_dir}/lib/support/quotaio_tree.c
        ${e2fsprogs_dir}/lib/support/quotaio_v2.c)
target_include_directories(ext2_quota PRIVATE
            ${e2fsprogs_headers})

target_include_directories(ext2_quota PRIVATE
        ${e2fsprogs_dir}/lib)
                    
add_library(ext2_profile
        ${e2fsprogs_dir}/lib/support/prof_err.c
        ${e2fsprogs_dir}/lib/support/profile.c)
target_include_directories(ext2_profile PRIVATE
    ${e2fsprogs_dir}/lib)

add_library(ext2_support
        ${e2fsprogs_dir}/lib/support/cstring.c)
target_include_directories(ext2_support PRIVATE
    ${e2fsprogs_dir}/lib)
            
add_library(ext2_uuid
        ${e2fsprogs_dir}/lib/uuid/clear.c
        ${e2fsprogs_dir}/lib/uuid/compare.c
        ${e2fsprogs_dir}/lib/uuid/copy.c
        ${e2fsprogs_dir}/lib/uuid/gen_uuid.c
        ${e2fsprogs_dir}/lib/uuid/isnull.c
        ${e2fsprogs_dir}/lib/uuid/pack.c
        ${e2fsprogs_dir}/lib/uuid/parse.c
        ${e2fsprogs_dir}/lib/uuid/unpack.c
        ${e2fsprogs_dir}/lib/uuid/unparse.c
        ${e2fsprogs_dir}/lib/uuid/uuid_time.c)
if (WIN32)
    target_include_directories(ext2_uuid PRIVATE
            ${e2fsprogs_dir}/include/mingw)
    target_compile_options(ext2_uuid PRIVATE
            -Wno-unused-function
            -Wno-unused-parameter
            -Wno-error
            -DUSE_MINGW)
else()
    target_compile_options(ext2_uuid PRIVATE
            -Wno-unused-function
            -Wno-unused-parameter)
endif ()
target_include_directories(ext2_uuid PRIVATE
        ${e2fsprogs_dir}/lib)

add_library(ext2_misc
        ${e2fsprogs_dir}/misc/create_inode.c)
if (WIN32)
    target_include_directories(ext2_misc PRIVATE
            ${e2fsprogs_dir}/include/mingw)
    target_compile_options(ext2_misc PRIVATE
            -Wno-unused-variable)
endif ()
target_include_directories(ext2_misc PRIVATE
        ${e2fsprogs_dir}/lib)

# mke2fs
add_library(mke2fs
        #${e2fsprogs_dir}/contrib/android/e2fsdroid.c
        ${e2fsprogs_dir}/contrib/android/block_range.c
        ${e2fsprogs_dir}/contrib/android/fsmap.c
        ${e2fsprogs_dir}/contrib/android/block_list.c
        ${e2fsprogs_dir}/contrib/android/base_fs.c
        ${e2fsprogs_dir}/contrib/android/perms.c
        ${e2fsprogs_dir}/contrib/android/basefs_allocator.c
        ${e2fsprogs_dir}/contrib/android/mke2fs.c
        ${e2fsprogs_dir}/misc/util.c
        ${e2fsprogs_dir}/misc/mk_hugefiles.c
        ${e2fsprogs_dir}/misc/default_profile.c
        ${e2fsprogs_dir}/resize/extent.c
        ${e2fsprogs_dir}/resize/resize2fs.c
        ${e2fsprogs_dir}/resize/main.c
        ${e2fsprogs_dir}/resize/online.c
        ${e2fsprogs_dir}/resize/sim_progress.c
        ${e2fsprogs_dir}/resize/resource_track.c)
set(mke2fs_cflags
        -Wno-error=format
        -Wno-error=type-limits
        -Wno-format-extra-args)
set(mke2fs_libs
        ext2_blkid
        ext2_misc
        ext2_uuid
        ext2_quota
        ext2_com_err
        ext2_e2p
        ext2fs)

if (WIN32)
    set(mke2fs_cflags 
            -D_POSIX
            -D__USE_MINGW_ALARM
            # mke2fs.c has a warning from gcc which cannot be suppressed:
            # passing argument 3 of 'ext2fs_get_device_size' from
            # incompatible pointer type
            -Wno-error)
    set(mke2fs_include ${mke2fs_include} ${e2fsprogs_dir}/include/mingw)
    target_link_options(mke2fs PRIVATE -lws2_32)
endif ()
if (WIN32)
    target_compile_options(mke2fs PRIVATE
            ${mke2fs_cflags}
            -U__ANDROID__
            -DWIN32)
else()
    target_compile_options(mke2fs PRIVATE
            ${mke2fs_cflags}
            -U__ANDROID__)
endif ()

target_link_libraries(mke2fs ${mke2fs_libs})


target_include_directories(mke2fs PRIVATE
        ${e2fsprogs_dir}/lib
        ${e2fsprogs_dir}/lib/ext2fs
        ${e2fsprogs_dir}/misc
        ${CMAKE_SOURCE_DIR}/platform/external/selinux/libselinux/include
        ${CMAKE_SOURCE_DIR}/platform/system/core/libcutils/include)



