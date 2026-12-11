# 220929
set(selinux_dir ${CMAKE_SOURCE_DIR}/platform/external/selinux)

# selinux
set(selinux_cflags
        -DBUILD_HOST
#        // Persistently stored patterns (pcre2) are architecture dependent.
#        // In particular paterns built on amd64 can not run on devices with armv7
#        // (32bit). Therefore, this feature stays off for now.
        -DNO_PERSISTENTLY_STORED_PATTERNS
        -DDISABLE_SETRANS
        -DDISABLE_BOOL
        -D_GNU_SOURCE
        -DNO_MEDIA_BACKEND
        -DNO_X_BACKEND
        -DNO_DB_BACKEND
        -Wall
#        -Werror
        -Wno-error=missing-noreturn
        -Wno-error=unused-function
        -Wno-error=unused-variable
        -DUSE_PCRE2
#        // 1003 corresponds to auditd, from system/core/logd/event.logtags
        -DAUDITD_LOG_TAG=1003)
add_library(selinux
        ${selinux_dir}/libselinux/src/android/android.c
        ${selinux_dir}/libselinux/src/android/android_seapp.c
        ${selinux_dir}/libselinux/src/avc.c
        ${selinux_dir}/libselinux/src/avc_internal.c
        ${selinux_dir}/libselinux/src/avc_sidtab.c
        ${selinux_dir}/libselinux/src/booleans.c
        ${selinux_dir}/libselinux/src/callbacks.c
        ${selinux_dir}/libselinux/src/canonicalize_context.c
        ${selinux_dir}/libselinux/src/checkAccess.c
        ${selinux_dir}/libselinux/src/check_context.c
        ${selinux_dir}/libselinux/src/compute_av.c
        ${selinux_dir}/libselinux/src/compute_create.c
        ${selinux_dir}/libselinux/src/compute_member.c
        ${selinux_dir}/libselinux/src/context.c
        ${selinux_dir}/libselinux/src/deny_unknown.c
        ${selinux_dir}/libselinux/src/disable.c
        ${selinux_dir}/libselinux/src/enabled.c
        ${selinux_dir}/libselinux/src/fgetfilecon.c
        ${selinux_dir}/libselinux/src/freecon.c
        ${selinux_dir}/libselinux/src/fsetfilecon.c
        ${selinux_dir}/libselinux/src/get_initial_context.c
        ${selinux_dir}/libselinux/src/getenforce.c
        ${selinux_dir}/libselinux/src/getfilecon.c
        ${selinux_dir}/libselinux/src/getpeercon.c
        ${selinux_dir}/libselinux/src/hashtab.c
        ${selinux_dir}/libselinux/src/init.c
        ${selinux_dir}/libselinux/src/label.c
        ${selinux_dir}/libselinux/src/label_backends_android.c
        ${selinux_dir}/libselinux/src/label_file.c
        ${selinux_dir}/libselinux/src/label_support.c
        ${selinux_dir}/libselinux/src/lgetfilecon.c
        ${selinux_dir}/libselinux/src/load_policy.c
        ${selinux_dir}/libselinux/src/lsetfilecon.c
        ${selinux_dir}/libselinux/src/mapping.c
        ${selinux_dir}/libselinux/src/matchpathcon.c
        ${selinux_dir}/libselinux/src/policyvers.c
        ${selinux_dir}/libselinux/src/procattr.c
        ${selinux_dir}/libselinux/src/regex.c
        ${selinux_dir}/libselinux/src/reject_unknown.c
        #${selinux_dir}/libselinux/src/selinux_internal.c
        ${selinux_dir}/libselinux/src/sestatus.c
        ${selinux_dir}/libselinux/src/setenforce.c
        ${selinux_dir}/libselinux/src/setfilecon.c
        ${selinux_dir}/libselinux/src/setrans_client.c
        ${selinux_dir}/libselinux/src/sha1.c
        ${selinux_dir}/libselinux/src/stringrep.c)
target_compile_options(selinux PRIVATE ${selinux_cflags})
target_include_directories(selinux PRIVATE
        ${selinux_dir}/libselinux/include
        ${selinux_dir}/libselinux/src
        ${selinux_dir}/libsepol/include
        ${CMAKE_SOURCE_DIR}/platform/external/pcre/include
        ${CMAKE_SOURCE_DIR}/platform/system/logging/liblog/include
        ${CMAKE_SOURCE_DIR}/platform/system/core/libcutils/include)
#target_link_libraries(selinux PRIVATE libpcre2)

