#pragma once
#include <cstring>
#include <string_view>

typedef enum {
    UNKNOWN,
    CHROMEOS,
    AOSP,
    AOSP_VENDOR,
    DHTB,
    BLOB,
    GZIP,
    ZOPFLI,
    XZ,
    LZMA,
    BZIP2,
    LZ4,
    LZ4_LEGACY,
    LZ4_LG,
    ZSTD,
    LZOP,
    EXT,
    ERO_FS,
    F2FS,
    SPARSE,
    AVB,
    DTBO,
    LP,
    MTK,
    DTB,
    ZIMAGE,
} format_t;

#define COMPRESSED(fmt)      ((fmt) >= GZIP && (fmt) < LZOP)
#define COMPRESSED_ANY(fmt)  ((fmt) >= GZIP && (fmt) <= LZOP)
#define BUFFER_MATCH(buf, s)         (memcmp(buf, s, sizeof(s) - 1) == 0)
#define BUFFER_CONTAIN(buf, sz, s)   (memmem(buf, sz, s, sizeof(s) - 1) != nullptr)

#define BOOT_MAGIC            "ANDROID!"
#define VENDOR_BOOT_MAGIC     "VNDRBOOT"
#define CHROMEOS_MAGIC        "CHROMEOS"
#define GZIP1_MAGIC           "\x1f\x8b"
#define GZIP2_MAGIC           "\x1f\x9e"
#define LZOP_MAGIC            "\x89""LZO"
#define XZ_MAGIC              "\xfd""7zXZ"
#define BZIP_MAGIC            "BZh"
#define LZ4_LEG_MAGIC         "\x02\x21\x4c\x18"
#define LZ41_MAGIC            "\x03\x21\x4c\x18"
#define LZ42_MAGIC            "\x04\x22\x4d\x18"
#define MTK_MAGIC             "\x88\x16\x88\x58"
#define DTB_MAGIC             "\xd0\x0d\xfe\xed"
#define LG_BUMP_MAGIC         "\x41\xa9\xe4\x67\x74\x4d\x1d\x1b\xa4\x29\xf2\xec\xea\x65\x52\x79"
#define DHTB_MAGIC            "\x44\x48\x54\x42\x01\x00\x00\x00"
#define SEANDROID_MAGIC       "SEANDROIDENFORCE"
#define TEGRABLOB_MAGIC       "-SIGNED-BY-SIGNBLOB-"
#define NOOKHD_RL_MAGIC       "Red Loader"
#define NOOKHD_GL_MAGIC       "Green Loader"
#define NOOKHD_GR_MAGIC       "Green Recovery"
#define NOOKHD_EB_MAGIC       "eMMC boot.img+secondloader"
#define NOOKHD_ER_MAGIC       "eMMC recovery.img+secondloader"
#define NOOKHD_PRE_HEADER_SZ  1048576
#define ACCLAIM_MAGIC         "BauwksBoot"
#define ACCLAIM_PRE_HEADER_SZ 262144
#define AMONET_MICROLOADER_MAGIC "microloader"
#define AMONET_MICROLOADER_SZ 1024
#define AVB_FOOTER_MAGIC      "AVBf"
#define AVB_MAGIC             "AVB0"
#define ZIMAGE_MAGIC          "\x18\x28\x6f\x01"
#define ZSTD_MAGIC            "\x28\xb5\x2f\xfd"
#define EXT_MAGIC             "\x53\xef"
#define EXT_MAGIC_OFF         1080
#define EROFS_MAGIC           "\xe2\xe1\xf5\xe0"
#define EROFS_MAGIC_OFF       1024
#define F2FS_MAGIC            "\x10\x20\xf5\xf2"
#define F2FS_MAGIC_OFF        1024
#define SPARSE_MAGIC          "\x3a\xff\x26\xed"
#define DTBO_MAGIC            "\xd7\xb7\xab\x1e"
#define LP_GEOMETRY_MAGIC     "gDla"
#define LP_GEOMETRY_MAGIC_OFF 4096
#define LP_HEADER_MAGIC       "0PLA"

class Fmt2Name {
public:
    const char *operator[](format_t fmt) const;
};
class Fmt2Ext {
public:
    const char *operator[](format_t fmt) const;
};
class Name2Fmt {
public:
    format_t operator[](std::string_view name) const;
};

format_t check_fmt(const void *buf, size_t len);
extern Name2Fmt name2fmt;
extern Fmt2Name fmt2name;
extern Fmt2Ext fmt2ext;
