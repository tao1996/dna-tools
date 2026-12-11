# 220929
set(logging_dir ${CMAKE_SOURCE_DIR}/platform/system/logging)

# liblog
set(log_src
         ${logging_dir}/liblog/log_event_list.cpp
         ${logging_dir}/liblog/log_event_write.cpp
         ${logging_dir}/liblog/logger_name.cpp
         ${logging_dir}/liblog/logger_read.cpp
         ${logging_dir}/liblog/logger_write.cpp
         ${logging_dir}/liblog/logprint.cpp
         ${logging_dir}/liblog/properties.cpp)
if (NOT WIN32)
        set(liblog_src
                ${log_src}
                ${logging_dir}/liblog/event_tag_map.cpp)
endif ()
add_library(log ${log_src})
target_include_directories(log PRIVATE
        ${logging_dir}/liblog/include
        ${CMAKE_SOURCE_DIR}/platform/system/core/libcutils/include
        ${CMAKE_SOURCE_DIR}/platform/system/libbase/include)
target_compile_options(log PRIVATE
        -Wexit-time-destructors
        -DLIBLOG_LOG_TAG=1006
        -DSNET_EVENT_LOG_TAG=1397638484
        -U__ANDROID__)
