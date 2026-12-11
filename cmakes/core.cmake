set(core_dir ${CMAKE_SOURCE_DIR}/platform/system/core)

# cutils_sockets

set(libcutils_srcs
	${core_dir}/libcutils/config_utils.cpp
	${core_dir}/libcutils/iosched_policy.cpp
	${core_dir}/libcutils/load_file.cpp
	${core_dir}/libcutils/native_handle.cpp
	${core_dir}/libcutils/properties.cpp
	${core_dir}/libcutils/record_stream.cpp
	${core_dir}/libcutils/strlcpy.c
)
set(libcutils_nonwindows_srcs
	${core_dir}/libcutils/fs.cpp
	${core_dir}/libcutils/hashmap.cpp
	${core_dir}/libcutils/multiuser.cpp
	${core_dir}/libcutils/str_parms.cpp
)

set(libcutils_socket_srcs
	${core_dir}/libcutils/sockets.cpp
)
set(libcutils_socket_nonwindows_srcs
	${core_dir}/libcutils/socket_inaddr_any_server_unix.cpp
	${core_dir}/libcutils/socket_local_client_unix.cpp
	${core_dir}/libcutils/socket_local_server_unix.cpp
	${core_dir}/libcutils/socket_network_client_unix.cpp
	${core_dir}/libcutils/sockets_unix.cpp
)

if (CYGWIN)
	list(APPEND libcutils_srcs
		${core_dir}/libcutils/canned_fs_config.cpp
		${core_dir}/libcutils/fs_config.cpp
	)
endif ()

if (CMAKE_SYSTEM_NAME MATCHES "Linux|Darwin")
	list(APPEND libcutils_srcs
		${libcutils_socket_srcs}
		${libcutils_socket_nonwindows_srcs}
		${libcutils_nonwindows_srcs}
		${core_dir}/libcutils/canned_fs_config.cpp
		${core_dir}/libcutils/fs_config.cpp
		${core_dir}/libcutils/ashmem-host.cpp
		${core_dir}/libcutils/trace-host.cpp
	)
elseif (CMAKE_SYSTEM_NAME MATCHES "Android")
	list(APPEND libcutils_socket_srcs
		${core_dir}/libcutils/android_get_control_file.cpp
		${core_dir}/libcutils/socket_inaddr_any_server_unix.cpp
		${core_dir}/libcutils/socket_local_client_unix.cpp
		${core_dir}/libcutils/socket_local_server_unix.cpp
		${core_dir}/libcutils/socket_network_client_unix.cpp
		${core_dir}/libcutils/sockets_unix.cpp
	)
	list(APPEND libcutils_srcs
		${libcutils_socket_srcs}
		${libcutils_socket_nonwindows_srcs}
		${libcutils_nonwindows_srcs}
		${core_dir}/libcutils/android_reboot.cpp
		${core_dir}/libcutils/ashmem-dev.cpp
		${core_dir}/libcutils/canned_fs_config.cpp
		${core_dir}/libcutils/fs_config.cpp
		${core_dir}/libcutils/klog.cpp
		${core_dir}/libcutils/partition_utils.cpp
		${core_dir}/libcutils/qtaguid.cpp
		${core_dir}/libcutils/trace-dev.cpp
		${core_dir}/libcutils/uevent.cpp
	)
endif ()

add_library(cutils ${libcutils_srcs})

target_include_directories(cutils PRIVATE
        ${core_dir}/libcutils/include
        ${CMAKE_SOURCE_DIR}/platform/system/libbase/include
        ${CMAKE_SOURCE_DIR}/platform/system/logging/liblog/include
        ${CMAKE_SOURCE_DIR}/platform/system/core/libutils/include
)


# sparse
add_library(sparse
        ${core_dir}/libsparse/backed_block.cpp
        ${core_dir}/libsparse/output_file.cpp
        ${core_dir}/libsparse/sparse.cpp
        ${core_dir}/libsparse/sparse_crc32.cpp
        ${core_dir}/libsparse/sparse_err.cpp
        ${core_dir}/libsparse/sparse_read.cpp)

target_include_directories(sparse PRIVATE
    ${CMAKE_SOURCE_DIR}/platform/system/core/libsparse/include
    ${CMAKE_SOURCE_DIR}/platform/system/libbase/include
)

# simg2img
add_library(simg
        ${core_dir}/libsparse/simg2img1.cpp
        ${core_dir}/libsparse/sparse_crc32.cpp
        ${core_dir}/libsparse/img2simg.cpp)

target_compile_options(simg PRIVATE -Werror)
target_include_directories(simg PRIVATE ${CMAKE_SOURCE_DIR}/platform/system/core/libsparse/include)

#liblp
add_library(lp STATIC
        ${core_dir}/fs_mgr/liblp/builder.cpp
        ${core_dir}/fs_mgr/liblp/super_layout_builder.cpp
        ${core_dir}/fs_mgr/liblp/images.cpp
        ${core_dir}/fs_mgr/liblp/partition_opener.cpp
        ${core_dir}/fs_mgr/liblp/property_fetcher.cpp
        ${core_dir}/fs_mgr/liblp/reader.cpp
        ${core_dir}/fs_mgr/liblp/utility.cpp
        ${core_dir}/fs_mgr/liblp/writer.cpp
)
target_include_directories(lp PRIVATE
        #/storage/BA73-022B/ubuntu/root/dna/platform/system/core/fs_mgr/liblp/include/
        ${CMAKE_SOURCE_DIR}/platform/system/core/fs_mgr/liblp/include
        ${core_dir}/libcutils/include
        ${CMAKE_SOURCE_DIR}/platform/system/libbase/include
        ${CMAKE_SOURCE_DIR}/platform/external/boringssl/include
        ${CMAKE_SOURCE_DIR}/platform/system/core/libsparse/include
        ${CMAKE_SOURCE_DIR}/platform/system/extras/ext4_utils/include
)
target_compile_options(lp PRIVATE
        -D_FILE_OFFSET_BITS=64)