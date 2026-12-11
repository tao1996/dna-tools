#base
set(libbase_dir ${CMAKE_SOURCE_DIR}/platform/system/libbase)
set(libbase_cflags
        #"-Wall"
        #"-Werror"
        #"-Wextra"
        "-Wexit-time-destructors"
)
if (WIN32)
    list(APPEND libbase_cflags "-D_POSIX_THREAD_SAFE_FUNCTIONS")
else()
    list(APPEND libbase_cflags "-D_FILE_OFFSET_BITS=64")
endif()

set(libbase_srcs
        ${libbase_dir}/chrono_utils.cpp
        ${libbase_dir}/posix_strerror_r.cpp
        ${libbase_dir}/file.cpp
        ${libbase_dir}/hex.cpp
        ${libbase_dir}/logging.cpp
        ${libbase_dir}/mapped_file.cpp
        ${libbase_dir}/parsebool.cpp
        ${libbase_dir}/parsenetaddress.cpp
        ${libbase_dir}/process.cpp
        ${libbase_dir}/properties.cpp
        ${libbase_dir}/stringprintf.cpp
        ${libbase_dir}/strings.cpp
        ${libbase_dir}/threads.cpp
        ${libbase_dir}/test_utils.cpp)
if (WIN32)
    list(APPEND libbase_src
            ${libbase_dir}/errors_windows.cpp
            ${libbase_dir}/utf8.cpp)
else()
    list(APPEND libbase_src
            ${libbase_dir}/errors_unix.cpp
            ${libbase_dir}/cmsg.cpp)
endif()
add_library(libbase ${libbase_srcs})
target_include_directories(libbase PRIVATE
        ${libbase_dir}/include
        ${CMAKE_SOURCE_DIR}/platform/system/logging/liblog/include)
target_compile_options(libbase PRIVATE ${libbase_cflags})
