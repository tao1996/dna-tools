#pragma once
#include <sys/types.h>
#include <base.hpp>
#include "bootimg.hpp"

#define HEADER_FILE     "header"
#define KERNEL_FILE     "kernel"
#define RAMDISK_FILE    "ramdisk.cpio"
#define VND_RAMDISK_DIR "vendor_ramdisk"
#define SECOND_FILE     "second"
#define EXTRA_FILE      "extra"
#define KER_DTB_FILE    "kernel_dtb"
#define RECV_DTBO_FILE  "recovery_dtbo"
#define DTB_FILE        "dtb"
#define BOOTCONFIG_FILE "bootconfig"
#define NEW_BOOT        "new-boot.img"

int unpack_boot(const char *image, const char *out_dir, bool skip_decomp = false);
void repack(const char *src_img, const char *out_img, bool skip_comp = false, const char *in_dir = nullptr);
int hexpatch(const char *file, const char *from, const char *to);


static inline bool check_env(const char *name) {
    using namespace std::string_view_literals;
    const char *val = getenv(name);
    return val != nullptr && val == "true"sv;
}
