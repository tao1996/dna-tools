set(extras_dir ${CMAKE_SOURCE_DIR}/platform/system/extras)

#ext4_utils
add_library(ext4_utils
        ${extras_dir}/ext4_utils/ext4_utils.cpp
        ${extras_dir}/ext4_utils/wipe.cpp
        ${extras_dir}/ext4_utils/ext4_sb.cpp)

target_include_directories(ext4_utils PRIVATE
        ${extras_dir}/ext4_utils/include
        ${CMAKE_SOURCE_DIR}/platform/system/libbase/include)
target_compile_options(ext4_utils PRIVATE
        "-Werror"
        "-fno-strict-aliasing"
        "-D_FILE_OFFSET_BITS=64")

#partition_tools
add_library(partition_tools 
        ${extras_dir}/partition_tools/lpmake.cc
        ${extras_dir}/partition_tools/lpunpack2.cc)
target_include_directories(partition_tools PRIVATE
        ${CMAKE_SOURCE_DIR}/platform/system/libbase/include
        ${CMAKE_SOURCE_DIR}/platform/external/fmtlib/include
        ${CMAKE_SOURCE_DIR}/platform/system/core/fs_mgr/liblp/include
        ${CMAKE_SOURCE_DIR}/platform/system/core/libsparse/include
)

target_compile_options(partition_tools PRIVATE
        "-Werror"
        "-Wextra"
        "-D_FILE_OFFSET_BITS=64")
