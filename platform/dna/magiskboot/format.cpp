#include "format.hpp"
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <ios>
#include <string>
#include <vector>
#include <cstring>

Name2Fmt name2fmt;
Fmt2Name fmt2name;
Fmt2Ext fmt2ext;

#define CHECKED_MATCH_AT(off, s)                                            \
    (len >= (off) + (sizeof(s) - 1) &&                                      \
     memcmp(static_cast<const char *>(buf) + (off), s, sizeof(s) - 1) == 0)
#define CHECKED_MATCH(s) CHECKED_MATCH_AT(0, s)

format_t check_fmt(const void *buf, size_t len) {
    if (CHECKED_MATCH(CHROMEOS_MAGIC)) {
        return CHROMEOS;
    } else if (CHECKED_MATCH(BOOT_MAGIC)) {
        return AOSP;
    } else if (CHECKED_MATCH(VENDOR_BOOT_MAGIC)) {
        return AOSP_VENDOR;
    } else if (CHECKED_MATCH(GZIP1_MAGIC) || CHECKED_MATCH(GZIP2_MAGIC)) {
        return GZIP;
    } else if (CHECKED_MATCH(LZOP_MAGIC)) {
        return LZOP;
    } else if (CHECKED_MATCH(XZ_MAGIC)) {
        return XZ;
    } else if (len >= 13 && memcmp(buf, "\x5d\x00\x00", 3) == 0
            && (((const char *)buf)[12] == '\xff' || ((const char *)buf)[12] == '\x00')) {
        return LZMA;
    } else if (CHECKED_MATCH(BZIP_MAGIC)) {
        return BZIP2;
    } else if (CHECKED_MATCH(LZ41_MAGIC) || CHECKED_MATCH(LZ42_MAGIC)) {
        return LZ4;
    } else if (CHECKED_MATCH(LZ4_LEG_MAGIC)) {
        return LZ4_LEGACY;
    } else if (CHECKED_MATCH(ZSTD_MAGIC)) {
        return ZSTD;
    } else if (CHECKED_MATCH(MTK_MAGIC)) {
        return MTK;
    } else if (CHECKED_MATCH(DTB_MAGIC)) {
        return DTB;
    } else if (CHECKED_MATCH(DHTB_MAGIC)) {
        return DHTB;
    } else if (CHECKED_MATCH_AT(EXT_MAGIC_OFF, EXT_MAGIC)) {
        return EXT;
    } else if (CHECKED_MATCH_AT(EROFS_MAGIC_OFF, EROFS_MAGIC)) {
        return ERO_FS;
    } else if (CHECKED_MATCH_AT(F2FS_MAGIC_OFF, F2FS_MAGIC)) {
        return F2FS;
    } else if (CHECKED_MATCH(SPARSE_MAGIC)) {
        return SPARSE;
    } else if (CHECKED_MATCH(AVB_MAGIC)) {
        return AVB;
    } else if (CHECKED_MATCH(DTBO_MAGIC)) {
        return DTBO;
    } else if (CHECKED_MATCH_AT(LP_GEOMETRY_MAGIC_OFF, LP_GEOMETRY_MAGIC)) {
        return LP;
    } else if (len >= 0x28 &&
               memcmp(static_cast<const char *>(buf) + 0x24,
                      ZIMAGE_MAGIC, 4) == 0) {
        return ZIMAGE;
    } else {
        return UNKNOWN;
    }
}

const char *Fmt2Name::operator[](format_t fmt) const {
    switch (fmt) {
        case GZIP:       return "gzip";
        case AOSP:      return "boot";
        case AOSP_VENDOR:      return "vendor_boot";
        case ZOPFLI:     return "zopfli";
        case LZOP:       return "lzop";
        case XZ:         return "xz";
        case LZMA:       return "lzma";
        case BZIP2:      return "bzip2";
        case LZ4:        return "lz4";
        case LZ4_LEGACY: return "lz4_legacy";
        case LZ4_LG:     return "lz4_lg";
        case ZSTD:       return "zstd";
        case EXT:        return "ext";
        case ERO_FS:      return "erofs";
        case F2FS:       return "f2fs";
        case SPARSE:     return "sparse";
        case AVB:        return "avb";
        case DTBO:       return "dtbo";
        case LP:         return "super";
        case DTB:        return "dtb";
        case ZIMAGE:     return "zimage";
        default:         return "raw";
    }
}

const char *Fmt2Ext::operator[](format_t fmt) const {
    switch (fmt) {
        case GZIP:
        case ZOPFLI:     return ".gz";
        case LZOP:       return ".lzo";
        case XZ:         return ".xz";
        case LZMA:       return ".lzma";
        case BZIP2:      return ".bz2";
        case LZ4:
        case LZ4_LEGACY:
        case LZ4_LG:     return ".lz4";
        default:         return "";
    }
}

#define CHECK(s, f) else if (name == s) return f;

format_t Name2Fmt::operator[](std::string_view name) const {
    if (0) {}
    CHECK("gzip",       GZIP)
    CHECK("zopfli",     ZOPFLI)
    CHECK("xz",         XZ)
    CHECK("lzma",       LZMA)
    CHECK("bzip2",      BZIP2)
    CHECK("lz4",        LZ4)
    CHECK("lz4_legacy", LZ4_LEGACY)
    CHECK("lz4_lg",     LZ4_LG)
    CHECK("lzop",       LZOP)
    CHECK("dtb",        DTB)
    CHECK("zimage",     ZIMAGE)
    CHECK("zstd",       ZSTD)
    CHECK("ext",        EXT)
    CHECK("erofs",      ERO_FS)
    CHECK("f2fs",       F2FS)
    CHECK("sparse",     SPARSE)
    CHECK("avb",        AVB)
    CHECK("dtbo",       DTBO)
    CHECK("super",      LP)
    else return UNKNOWN;
}

static std::vector<char> read_head(const std::string &path, size_t n) {
    std::vector<char> buf(n, 0);
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return {};
    ifs.read(buf.data(), static_cast<std::streamsize>(n));
    buf.resize(static_cast<size_t>(ifs.gcount()));
    return buf;
}

const char *gettype(const std::string &image) {
    auto buf = read_head(image, 8192);
    if (buf.empty()) {
        fprintf(stderr, "cannot read %s\n", image.c_str());
        return nullptr;
    }
    format_t fmt = check_fmt(buf.data(), buf.size());
    return fmt2name[fmt];
}

int cmd_gettype(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <file>\n", argv[0]);
        return 1;
    }
    const char *name = gettype(argv[1]);
    if (!name) return 1;
    printf("%s\n", name);
    return 0;
}
