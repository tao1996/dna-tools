#include <bit>
#include <functional>
#include <memory>
#include <span>
#include <base.hpp>
#include <mincrypt/sha.h>
#include <mincrypt/sha256.h>
#include "cpio.hpp"
#include "bootimg.hpp"
#include "magiskboot.hpp"
#include "compress.hpp"
using namespace std;

#define PADDING 15
#define SHA256_DIGEST_SIZE 32
#define SHA_DIGEST_SIZE 20

static void decompress(format_t type, int fd, const void *in, size_t size) {
    auto ptr = get_decoder(type, make_unique<fd_stream>(fd));
    ptr->write(in, size);
}

static off_t compress(format_t type, int fd, const void *in, size_t size) {
    auto prev = lseek(fd, 0, SEEK_CUR);
    {
        auto strm = get_encoder(type, make_unique<fd_stream>(fd));
        strm->write(in, size);
    }
    auto now = lseek(fd, 0, SEEK_CUR);
    return now - prev;
}

static void dump(const void *buf, size_t size, const char *filename) {
    if (size == 0)
        return;
    int fd = creat(filename, 0644);
    xwrite(fd, buf, size);
    close(fd);
}

static size_t restore(int fd, const char *filename) {
    int ifd = xopen(filename, O_RDONLY);
    size_t size = lseek(ifd, 0, SEEK_END);
    lseek(ifd, 0, SEEK_SET);
    xsendfile(fd, ifd, nullptr, size);
    close(ifd);
    return size;
}

void dyn_img_hdr::print() const {
    uint32_t ver = header_version();
    fprintf(stderr, "%-*s [%u]\n", PADDING, "HEADER_VER", ver);
    if (!is_vendor())
        fprintf(stderr, "%-*s [%u]\n", PADDING, "KERNEL_SZ", kernel_size());
    fprintf(stderr, "%-*s [%u]\n", PADDING, "RAMDISK_SZ", ramdisk_size());
    if (ver < 3)
        fprintf(stderr, "%-*s [%u]\n", PADDING, "SECOND_SZ", second_size());
    if (ver == 0)
        fprintf(stderr, "%-*s [%u]\n", PADDING, "EXTRA_SZ", extra_size());
    if (ver == 1 || ver == 2)
        fprintf(stderr, "%-*s [%u]\n", PADDING, "RECOV_DTBO_SZ", recovery_dtbo_size());
    if (ver == 2 || is_vendor())
        fprintf(stderr, "%-*s [%u]\n", PADDING, "DTB_SZ", dtb_size());
    if (ver == 4 && is_vendor())
        fprintf(stderr, "%-*s [%u]\n", PADDING, "BOOTCONFIG_SZ", bootconfig_size());
    if (uint32_t os_ver = os_version()) {
        int a,b,c,y,m = 0;
        int version = os_ver >> 11;
        int patch_level = os_ver & 0x7ff;
        a = (version >> 14) & 0x7f;
        b = (version >> 7) & 0x7f;
        c = version & 0x7f;
        fprintf(stderr, "%-*s [%d.%d.%d]\n", PADDING, "OS_VERSION", a, b, c);
        y = (patch_level >> 4) + 2000;
        m = patch_level & 0xf;
        fprintf(stderr, "%-*s [%d-%02d]\n", PADDING, "OS_PATCH_LEVEL", y, m);
    }
    fprintf(stderr, "%-*s [%u]\n", PADDING, "PAGESIZE", page_size());
    if (const char *n = name()) {
        fprintf(stderr, "%-*s [%s]\n", PADDING, "NAME", n);
    }
    fprintf(stderr, "%-*s [%.*s%.*s]\n", PADDING, "CMDLINE",
            BOOT_ARGS_SIZE, cmdline(), BOOT_EXTRA_ARGS_SIZE, extra_cmdline());
    if (const char *checksum = id()) {
        fprintf(stderr, "%-*s [", PADDING, "CHECKSUM");
        for (int i = 0; i < SHA256_DIGEST_SIZE; ++i)
            fprintf(stderr, "%02hhx", checksum[i]);
        fprintf(stderr, "]\n");
    }
}

void dyn_img_hdr::dump_hdr_file(const char *path) const {
    if (!path) path = HEADER_FILE;
    FILE *fp = xfopen(path, "w");
    if (name())
        fprintf(fp, "name=%s\n", name());
    fprintf(fp, "cmdline=%.*s%.*s\n", BOOT_ARGS_SIZE, cmdline(), BOOT_EXTRA_ARGS_SIZE, extra_cmdline());
    uint32_t ver = os_version();
    if (ver) {
        int a, b, c, y, m;
        int version, patch_level;
        version = ver >> 11;
        patch_level = ver & 0x7ff;
        a = (version >> 14) & 0x7f;
        b = (version >> 7) & 0x7f;
        c = version & 0x7f;
        fprintf(fp, "os_version=%d.%d.%d\n", a, b, c);
        y = (patch_level >> 4) + 2000;
        m = patch_level & 0xf;
        fprintf(fp, "os_patch_level=%d-%02d\n", y, m);
    }
    fclose(fp);
}

void dyn_img_hdr::load_hdr_file(const char *path) {
    if (!path) path = HEADER_FILE;
    parse_prop_file(path, [=, this](string_view key, string_view value) -> bool {
        if (key == "name" && name()) {
            memset(name(), 0, 16);
            memcpy(name(), value.data(), value.length() > 15 ? 15 : value.length());
        } else if (key == "cmdline") {
            memset(cmdline(), 0, BOOT_ARGS_SIZE);
            memset(extra_cmdline(), 0, BOOT_EXTRA_ARGS_SIZE);
            if (value.length() > BOOT_ARGS_SIZE) {
                memcpy(cmdline(), value.data(), BOOT_ARGS_SIZE);
                auto len = std::min(value.length() - BOOT_ARGS_SIZE, (size_t) BOOT_EXTRA_ARGS_SIZE);
                memcpy(extra_cmdline(), &value[BOOT_ARGS_SIZE], len);
            } else {
                memcpy(cmdline(), value.data(), value.length());
            }
        } else if (key == "os_version") {
            int patch_level = os_version() & 0x7ff;
            int a, b, c;
            sscanf(value.data(), "%d.%d.%d", &a, &b, &c);
            os_version() = (((a << 14) | (b << 7) | c) << 11) | patch_level;
        } else if (key == "os_patch_level") {
            int os_ver = os_version() >> 11;
            int y, m;
            sscanf(value.data(), "%d-%d", &y, &m);
            y -= 2000;
            os_version() = (os_ver << 11) | (y << 4) | m;
        }
        return true;
    });
}

boot_img::boot_img(const char *image) : map(image) {
    fprintf(stderr, "Parsing boot image: [%s]\n", image);
    for (const uint8_t *addr = map.buf(); addr < map.buf() + map.sz(); ++addr) {
        format_t fmt = check_fmt(addr, map.sz());
        switch (fmt) {
        case CHROMEOS:
            flags[CHROMEOS_FLAG] = true;
            addr += 65535;
            break;
        case DHTB:
            flags[DHTB_FLAG] = true;
            flags[SEANDROID_FLAG] = true;
            fprintf(stderr, "DHTB_HDR\n");
            addr += sizeof(dhtb_hdr) - 1;
            break;
        case BLOB:
            flags[BLOB_FLAG] = true;
            fprintf(stderr, "TEGRA_BLOB\n");
            addr += sizeof(blob_hdr) - 1;
            break;
        case AOSP:
        case AOSP_VENDOR:
            if (parse_image(addr, fmt))
                return;
        default:
            break;
        }
    }
    exit(1);
}

boot_img::~boot_img() {
    delete hdr;
}

struct [[gnu::packed]] fdt_header {
    struct fdt32_t {
        uint32_t byte0: 8;
        uint32_t byte1: 8;
        uint32_t byte2: 8;
        uint32_t byte3: 8;
        constexpr operator uint32_t() const {
            return bit_cast<uint32_t>(fdt32_t {
                .byte0 = byte3,
                .byte1 = byte2,
                .byte2 = byte1,
                .byte3 = byte0
            });
        }
    };
    struct node_header {
        fdt32_t tag;
        char name[0];
    };
    fdt32_t magic;
    fdt32_t totalsize;
    fdt32_t off_dt_struct;
    fdt32_t off_dt_strings;
    fdt32_t off_mem_rsvmap;
    fdt32_t version;
    fdt32_t last_comp_version;
    fdt32_t boot_cpuid_phys;
    fdt32_t size_dt_strings;
    fdt32_t size_dt_struct;
};

static int find_dtb_offset(const uint8_t *buf, unsigned sz) {
    const uint8_t * const end = buf + sz;
    for (auto curr = buf; curr < end; curr += sizeof(fdt_header)) {
        curr = static_cast<uint8_t*>(memmem(curr, end - curr, DTB_MAGIC, sizeof(fdt_header::fdt32_t)));
        if (curr == nullptr)
            return -1;
        auto fdt_hdr = reinterpret_cast<const fdt_header *>(curr);
        uint32_t totalsize = fdt_hdr->totalsize;
        if (totalsize > end - curr)
            continue;
        uint32_t off_dt_struct = fdt_hdr->off_dt_struct;
        if (off_dt_struct > end - curr)
            continue;
        auto fdt_node_hdr = reinterpret_cast<const fdt_header::node_header *>(curr + off_dt_struct);
        if (fdt_node_hdr->tag != 0x1u)
            continue;
        return curr - buf;
    }
    return -1;
}

static format_t check_fmt_lg(const uint8_t *buf, unsigned sz) {
    format_t fmt = check_fmt(buf, sz);
    if (fmt == LZ4_LEGACY) {
        uint32_t off = 4;
        uint32_t block_sz;
        while (off + sizeof(block_sz) <= sz) {
            memcpy(&block_sz, buf + off, sizeof(block_sz));
            off += sizeof(block_sz);
            if (off + block_sz > sz)
                return LZ4_LG;
            off += block_sz;
        }
    }
    return fmt;
}

#define CMD_MATCH(s) BUFFER_MATCH(h->cmdline, s)

pair<const uint8_t *, dyn_img_hdr *> boot_img::create_hdr(const uint8_t *addr, format_t type) {
    if (type == AOSP_VENDOR) {
        fprintf(stderr, "VENDOR_BOOT_HDR\n");
        auto h = reinterpret_cast<const boot_img_hdr_vnd_v3*>(addr);
        switch (h->header_version) {
        case 4:
            return make_pair(addr, new dyn_img_vnd_v4(addr));
        default:
            return make_pair(addr, new dyn_img_vnd_v3(addr));
        }
    }
    auto h = reinterpret_cast<const boot_img_hdr_v0*>(addr);
    if (h->page_size >= 0x02000000) {
        fprintf(stderr, "PXA_BOOT_HDR\n");
        return make_pair(addr, new dyn_img_pxa(addr));
    }
    auto make_hdr = [](const uint8_t *ptr) -> dyn_img_hdr * {
        auto h = reinterpret_cast<const boot_img_hdr_v0*>(ptr);
        if (memcmp(h->magic, BOOT_MAGIC, BOOT_MAGIC_SIZE) != 0)
            return nullptr;
        switch (h->header_version) {
        case 1:
            return new dyn_img_v1(ptr);
        case 2:
            return new dyn_img_v2(ptr);
        case 3:
            return new dyn_img_v3(ptr);
        case 4:
            return new dyn_img_v4(ptr);
        default:
            return new dyn_img_v0(ptr);
        }
    };
    if (BUFFER_CONTAIN(addr, AMONET_MICROLOADER_SZ, AMONET_MICROLOADER_MAGIC) &&
        BUFFER_MATCH(addr + AMONET_MICROLOADER_SZ, BOOT_MAGIC)) {
        flags[AMONET_FLAG] = true;
        fprintf(stderr, "AMONET_MICROLOADER\n");
        h = reinterpret_cast<const boot_img_hdr_v0*>(addr + AMONET_MICROLOADER_SZ);
        if (memcmp(h->magic, BOOT_MAGIC, BOOT_MAGIC_SIZE) != 0)
            return make_pair(addr, nullptr);
        auto real_hdr_sz = h->page_size - AMONET_MICROLOADER_SZ;
        heap_data copy(h->page_size);
        memcpy(copy.buf(), h, real_hdr_sz);
        return make_pair(addr, make_hdr(copy.buf()));
    }
    if (CMD_MATCH(NOOKHD_RL_MAGIC) ||
        CMD_MATCH(NOOKHD_GL_MAGIC) ||
        CMD_MATCH(NOOKHD_GR_MAGIC) ||
        CMD_MATCH(NOOKHD_EB_MAGIC) ||
        CMD_MATCH(NOOKHD_ER_MAGIC)) {
        flags[NOOKHD_FLAG] = true;
        fprintf(stderr, "NOOKHD_LOADER\n");
        addr += NOOKHD_PRE_HEADER_SZ;
    } else if (BUFFER_MATCH(h->name, ACCLAIM_MAGIC)) {
        flags[ACCLAIM_FLAG] = true;
        fprintf(stderr, "ACCLAIM_LOADER\n");
        addr += ACCLAIM_PRE_HEADER_SZ;
    }
    return make_pair(addr, make_hdr(addr));
}

static const char *vendor_ramdisk_type(int type) {
    switch (type) {
    case VENDOR_RAMDISK_TYPE_PLATFORM:
        return "platform";
    case VENDOR_RAMDISK_TYPE_RECOVERY:
        return "recovery";
    case VENDOR_RAMDISK_TYPE_DLKM:
        return "dlkm";
    case VENDOR_RAMDISK_TYPE_NONE:
    default:
        return "none";
    }
}

#define assert_off() \
if ((base_addr + off) > (map.buf() + map_end)) {  \
    fprintf(stderr, "Corrupted boot image!\n");   \
    return false;    \
}
#define get_block(name)                 \
name = base_addr + off;                 \
off += hdr->name##_size();              \
off = align_to(off, hdr->page_size());  \
assert_off();

bool boot_img::parse_image(const uint8_t *p, format_t type) {
    auto [base_addr, hdr] = create_hdr(p, type);
    if (hdr == nullptr) {
        fprintf(stderr, "Invalid boot image header!\n");
        return false;
    }
    if (const char *id = hdr->id()) {
        for (int i = SHA_DIGEST_SIZE + 4; i < SHA256_DIGEST_SIZE; ++i) {
            if (id[i]) {
                flags[SHA256_FLAG] = true;
                break;
            }
        }
    }
    hdr->print();
    size_t map_end = align_to(map.sz(), getpagesize());
    size_t off = hdr->hdr_space();
    get_block(kernel);
    get_block(ramdisk);
    get_block(second);
    get_block(extra);
    get_block(recovery_dtbo);
    get_block(dtb);
    get_block(signature);
    get_block(vendor_ramdisk_table);
    get_block(bootconfig);
    payload = byte_view(base_addr, off);
    auto tail_addr = base_addr + off;
    tail = byte_view(tail_addr, map.buf() + map_end - tail_addr);
    if (auto size = hdr->kernel_size()) {
        if (int dtb_off = find_dtb_offset(kernel, size); dtb_off > 0) {
            kernel_dtb = byte_view(kernel + dtb_off, size - dtb_off);
            hdr->kernel_size() = dtb_off;
            fprintf(stderr, "%-*s [%zu]\n", PADDING, "KERNEL_DTB_SZ", kernel_dtb.sz());
        }
        k_fmt = check_fmt_lg(kernel, hdr->kernel_size());
        if (k_fmt == MTK) {
            fprintf(stderr, "MTK_KERNEL_HDR\n");
            flags[MTK_KERNEL] = true;
            k_hdr = reinterpret_cast<const mtk_hdr *>(kernel);
            fprintf(stderr, "%-*s [%u]\n", PADDING, "SIZE", k_hdr->size);
            fprintf(stderr, "%-*s [%s]\n", PADDING, "NAME", k_hdr->name);
            kernel += sizeof(mtk_hdr);
            hdr->kernel_size() -= sizeof(mtk_hdr);
            k_fmt = check_fmt_lg(kernel, hdr->kernel_size());
        }
        if (k_fmt == ZIMAGE) {
            z_hdr = reinterpret_cast<const zimage_hdr *>(kernel);
            const uint8_t* found_pos = 0;
            
            for (const uint8_t* search_pos = kernel + 0x28; search_pos < kernel + hdr->kernel_size(); search_pos++) {
                if (check_fmt_lg(search_pos, hdr->kernel_size() - (search_pos - kernel)) != UNKNOWN) {
                    found_pos = search_pos;
                    search_pos = kernel + hdr->kernel_size();
                }
            }
            if (found_pos != 0) {
                fprintf(stderr, "ZIMAGE_KERNEL\n");
                z_info.hdr_sz = (const uint8_t *) found_pos - kernel;
                uint32_t zImage_size = z_hdr->end - z_hdr->start;
                uint32_t piggy_end = zImage_size;
                uint32_t offsets[16];
                memcpy(offsets, kernel + zImage_size - sizeof(offsets), sizeof(offsets));
                for (int i = 15; i >= 0; --i) {
                    if (offsets[i] > (zImage_size - 0xFF) && offsets[i] < zImage_size) {
                        piggy_end = offsets[i];
                        break;
                    }
                }
                if (piggy_end == zImage_size) {
                    fprintf(stderr, "! Could not find end of zImage piggy, keeping raw kernel\n");
                } else {
                    flags[ZIMAGE_KERNEL] = true;
                    z_info.tail = byte_view(kernel + piggy_end, hdr->kernel_size() - piggy_end);
                    kernel += z_info.hdr_sz;
                    hdr->kernel_size() = piggy_end - z_info.hdr_sz;
                    k_fmt = check_fmt_lg(kernel, hdr->kernel_size());
                }
            } else {
                fprintf(stderr, "! Could not find zImage piggy, keeping raw kernel\n");
            }
        }
        fprintf(stderr, "%-*s [%s]\n", PADDING, "KERNEL_FMT", fmt2name[k_fmt]);
    }
    if (auto size = hdr->ramdisk_size()) {
        if (hdr->vendor_ramdisk_table_size()) {
            using table_entry = const vendor_ramdisk_table_entry_v4;
            if (hdr->vendor_ramdisk_table_entry_size() != sizeof(table_entry)) {
                fprintf(stderr,
                        "! Invalid vendor image: vendor_ramdisk_table_entry_size != %zu\n",
                        sizeof(table_entry));
                exit(1);
            }
            span<table_entry> table(
                    reinterpret_cast<table_entry *>(vendor_ramdisk_table),
                    hdr->vendor_ramdisk_table_entry_num());
            for (auto &it : table) {
                format_t fmt = check_fmt_lg(ramdisk + it.ramdisk_offset, it.ramdisk_size);
                fprintf(stderr,
                        "%-*s name=[%s] type=[%s] size=[%u] fmt=[%s]\n", PADDING, "VND_RAMDISK",
                        it.ramdisk_name, vendor_ramdisk_type(it.ramdisk_type),
                        it.ramdisk_size, fmt2name[fmt]);
            }
        } else {
            r_fmt = check_fmt_lg(ramdisk, size);
            if (r_fmt == MTK) {
                fprintf(stderr, "MTK_RAMDISK_HDR\n");
                flags[MTK_RAMDISK] = true;
                r_hdr = reinterpret_cast<const mtk_hdr *>(ramdisk);
                fprintf(stderr, "%-*s [%u]\n", PADDING, "SIZE", r_hdr->size);
                fprintf(stderr, "%-*s [%s]\n", PADDING, "NAME", r_hdr->name);
                ramdisk += sizeof(mtk_hdr);
                hdr->ramdisk_size() -= sizeof(mtk_hdr);
                r_fmt = check_fmt_lg(ramdisk, hdr->ramdisk_size());
            }
            fprintf(stderr, "%-*s [%s]\n", PADDING, "RAMDISK_FMT", fmt2name[r_fmt]);
        }
    }
    if (auto size = hdr->extra_size()) {
        e_fmt = check_fmt_lg(extra, size);
        fprintf(stderr, "%-*s [%s]\n", PADDING, "EXTRA_FMT", fmt2name[e_fmt]);
    }
    if (tail.sz()) {
        if (tail.sz() >= 16 && BUFFER_MATCH(tail.buf(), SEANDROID_MAGIC)) {
            fprintf(stderr, "SAMSUNG_SEANDROID\n");
            flags[SEANDROID_FLAG] = true;
        } else if (tail.sz() >= 16 && BUFFER_MATCH(tail.buf(), LG_BUMP_MAGIC)) {
            fprintf(stderr, "LG_BUMP_IMAGE\n");
            flags[LG_BUMP_FLAG] = true;
        }
        const void *footer = tail.buf() + tail.sz() - sizeof(AvbFooter);
        if (BUFFER_MATCH(footer, AVB_FOOTER_MAGIC)) {
            avb_footer = reinterpret_cast<const AvbFooter*>(footer);
            const void *meta = base_addr + __builtin_bswap64(avb_footer->vbmeta_offset);
            if (BUFFER_MATCH(meta, AVB_MAGIC)) {
                fprintf(stderr, "VBMETA\n");
                flags[AVB_FLAG] = true;
                vbmeta = reinterpret_cast<const AvbVBMetaImageHeader*>(meta);
            }
        }
    }
    this->hdr = hdr;
    return true;
}

// ====================== 改造后解包函数 ======================
int unpack_boot(const char *image, const char *out_dir, bool skip_decomp) {
    const boot_img boot(image);
    const char *base_name = strrchr(image, '/');
    base_name = base_name ? base_name + 1 : image;

    // 对齐 e2fs_extract：输出到 <out_dir>/<镜像basename>/
    std::string out_root;
    if (out_dir && *out_dir) {
        std::string name = base_name;
        auto dot = name.rfind('.');
        if (dot != std::string::npos && dot != 0)
            name.resize(dot);
        if (name.empty())
            name = base_name;
        out_root = std::string(out_dir) + "/" + name;
        xmkdirs(out_root.c_str(), 0755);
        fprintf(stderr, "Output directory: [%s]\n", out_root.c_str());
    } else {
        out_root = ".";
    }

    auto out_path = [&](const char *file) -> std::string {
        return out_root + "/" + file;
    };

    // 导出header
    boot.hdr->dump_hdr_file(out_path(HEADER_FILE).c_str());

    // 导出kernel
    std::string kernel_path = out_path(KERNEL_FILE);
    if (!skip_decomp && COMPRESSED(boot.k_fmt)) {
        if (boot.hdr->kernel_size() != 0) {
            int fd = creat(kernel_path.c_str(), 0644);
            decompress(boot.k_fmt, fd, boot.kernel, boot.hdr->kernel_size());
            close(fd);
        }
    } else {
        dump(boot.kernel, boot.hdr->kernel_size(), kernel_path.c_str());
    }

    // 导出kernel_dtb
    dump(boot.kernel_dtb.buf(), boot.kernel_dtb.sz(), out_path(KER_DTB_FILE).c_str());

    // 导出ramdisk
    std::string ramdisk_path = out_path(RAMDISK_FILE);
    if (boot.hdr->vendor_ramdisk_table_size()) {
        using table_entry = const vendor_ramdisk_table_entry_v4;
        span<table_entry> table(
                reinterpret_cast<table_entry *>(boot.vendor_ramdisk_table),
                boot.hdr->vendor_ramdisk_table_entry_num());
        std::string vnd_dir = out_path(VND_RAMDISK_DIR);
        xmkdirs(vnd_dir.c_str(), 0755);
        owned_fd dirfd = xopen(vnd_dir.c_str(), O_RDONLY | O_CLOEXEC);
        for (auto &it : table) {
            char file_name[40];
            if (it.ramdisk_name[0] == '\0') {
                strscpy(file_name, RAMDISK_FILE, sizeof(file_name));
            } else {
                ssprintf(file_name, sizeof(file_name), "%s.cpio", it.ramdisk_name);
            }
            owned_fd fd = xopenat(dirfd, file_name, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
            format_t fmt = check_fmt_lg(boot.ramdisk + it.ramdisk_offset, it.ramdisk_size);
            if (!skip_decomp && COMPRESSED(fmt)) {
                decompress(fmt, fd, boot.ramdisk + it.ramdisk_offset, it.ramdisk_size);
            } else {
                xwrite(fd, boot.ramdisk + it.ramdisk_offset, it.ramdisk_size);
            }
        }
    } else if (!skip_decomp && COMPRESSED(boot.r_fmt)) {
        if (boot.hdr->ramdisk_size() != 0) {
            int fd = creat(ramdisk_path.c_str(), 0644);
            decompress(boot.r_fmt, fd, boot.ramdisk, boot.hdr->ramdisk_size());
            close(fd);
        }
    } else {
        dump(boot.ramdisk, boot.hdr->ramdisk_size(), ramdisk_path.c_str());
    }

    // 自动解包普通ramdisk
    std::string ramdisk_file = out_path(RAMDISK_FILE);
    std::string ramdisk_extract_dir = out_path("ramdisk");
    if (!skip_decomp && access(ramdisk_file.c_str(), R_OK) == 0) {
        fprintf(stderr, "Extracting %s -> ramdisk/\n", RAMDISK_FILE);
        cpio cp;
        cp.load_cpio(ramdisk_file.c_str());
        cp.extract_cpio(ramdisk_extract_dir.c_str());
        rm_rf(ramdisk_file.c_str());
    }

    // 自动解包vendor ramdisk（修复原access缺失bug）
    std::string vnd_dir = out_path(VND_RAMDISK_DIR);
    if (!skip_decomp && access(vnd_dir.c_str(), R_OK) == 0) {
        if (auto dir = opendir(vnd_dir.c_str())) {
            while (auto *e = readdir(dir)) {
                if (e->d_name[0] == '.') continue;
                size_t n = strlen(e->d_name);
                if (n < 5 || strcmp(e->d_name + n - 5, ".cpio") != 0) continue;
                std::string in_path = vnd_dir + "/" + e->d_name;
                std::string cpio_out_dir = in_path;
                cpio_out_dir.resize(cpio_out_dir.size() - 5);
                fprintf(stderr, "Extracting %s -> %s\n", in_path.c_str(), cpio_out_dir.c_str());
                cpio cp;
                cp.load_cpio(in_path.c_str());
                cp.extract_cpio(cpio_out_dir.c_str());
                rm_rf(in_path.c_str());
            }
            closedir(dir);
        }
    }

    // 导出second
    dump(boot.second, boot.hdr->second_size(), out_path(SECOND_FILE).c_str());

    // 导出extra
    std::string extra_path = out_path(EXTRA_FILE);
    if (!skip_decomp && COMPRESSED(boot.e_fmt)) {
        if (boot.hdr->extra_size() != 0) {
            int fd = creat(extra_path.c_str(), 0644);
            decompress(boot.e_fmt, fd, boot.extra, boot.hdr->extra_size());
            close(fd);
        }
    } else {
        dump(boot.extra, boot.hdr->extra_size(), extra_path.c_str());
    }

    // 导出recovery_dtbo
    dump(boot.recovery_dtbo, boot.hdr->recovery_dtbo_size(), out_path(RECV_DTBO_FILE).c_str());

    // 导出dtb
    dump(boot.dtb, boot.hdr->dtb_size(), out_path(DTB_FILE).c_str());

    // 导出bootconfig
    dump(boot.bootconfig, boot.hdr->bootconfig_size(), out_path(BOOTCONFIG_FILE).c_str());

    // 复制原镜像
    std::string src_copy_path = out_path(base_name);
    int fd = creat(src_copy_path.c_str(), 0644);
    xwrite(fd, boot.map.buf(), boot.map.sz());
    close(fd);

    return boot.flags[CHROMEOS_FLAG] ? 2 : 0;
}

#define file_align_with(page_size) \
write_zero(fd, align_padding(lseek(fd, 0, SEEK_CUR) - off.header, page_size))
#define file_align() file_align_with(boot.hdr->page_size())

// ====================== 改造后重打包函数 ======================
void repack(const char *src_img, const char *out_img, bool skip_comp,
            const char *in_dir)
{
    std::string in_base = ".";
    if (in_dir && *in_dir) {
        in_base = in_dir;
        fprintf(stderr, "Input directory: [%s]\n", in_base.c_str());
    }
    auto in_path = [&](const char *file) -> std::string {
        return in_base + "/" + file;
    };

    // 归档ramdisk目录
    std::string ramdisk_dir = in_path("ramdisk");
    std::string ramdisk_cpio = in_path(RAMDISK_FILE);
    if (access(ramdisk_dir.c_str(), R_OK) == 0) {
        cpio cp;
        cp.load_dir(ramdisk_dir.c_str());
        cp.force_root_owner(true);   /* like busybox cpio -R 0:0 */
        cp.dump(ramdisk_cpio.c_str());
    }

    // 归档vendor ramdisk目录
    std::string vnd_dir = in_path(VND_RAMDISK_DIR);
    if (auto *d = opendir(vnd_dir.c_str())) {
        while (auto *e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            std::string dir_path = vnd_dir + "/" + e->d_name;
            struct stat st;
            if (stat(dir_path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
                continue;
            std::string cpio_path = dir_path + ".cpio";
            cpio cp;
            cp.load_dir(dir_path.c_str());
            cp.force_root_owner(true);   /* like busybox cpio -R 0:0 */
            cp.dump(cpio_path.c_str());
        }
        closedir(d);
    }

    const boot_img boot(src_img);
    fprintf(stderr, "Repack to boot image: [%s]\n", out_img);

    struct {
        uint32_t header;
        uint32_t kernel;
        uint32_t ramdisk;
        uint32_t second;
        uint32_t extra;
        uint32_t dtb;
        uint32_t total;
        uint32_t vbmeta;
    } off{};

    auto hdr = boot.hdr->clone();
    hdr->kernel_size() = 0;
    hdr->ramdisk_size() = 0;
    hdr->second_size() = 0;
    hdr->dtb_size() = 0;
    hdr->bootconfig_size() = 0;

    std::string header_file = in_path(HEADER_FILE);
    if (access(header_file.c_str(), R_OK) == 0)
        hdr->load_hdr_file(header_file.c_str());

    int fd = creat(out_img, 0644);
    if (boot.flags[DHTB_FLAG]) {
        write_zero(fd, sizeof(dhtb_hdr));
    } else if (boot.flags[BLOB_FLAG]) {
        xwrite(fd, boot.map.buf(), sizeof(blob_hdr));
    } else if (boot.flags[NOOKHD_FLAG]) {
        xwrite(fd, boot.map.buf(), NOOKHD_PRE_HEADER_SZ);
    } else if (boot.flags[ACCLAIM_FLAG]) {
        xwrite(fd, boot.map.buf(), ACCLAIM_PRE_HEADER_SZ);
    }

    off.header = lseek(fd, 0, SEEK_CUR);
    xwrite(fd, boot.payload.buf(), hdr->hdr_space());

    // kernel
    off.kernel = lseek(fd, 0, SEEK_CUR);
    if (boot.flags[MTK_KERNEL]) {
        xwrite(fd, boot.k_hdr, sizeof(mtk_hdr));
    }
    if (boot.flags[ZIMAGE_KERNEL]) {
        xwrite(fd, boot.z_hdr, boot.z_info.hdr_sz);
    }
    std::string kernel_file = in_path(KERNEL_FILE);
    if (access(kernel_file.c_str(), R_OK) == 0) {
        mmap_data m(kernel_file.c_str());
        if (!skip_comp && !COMPRESSED_ANY(check_fmt(m.buf(), m.sz())) && COMPRESSED(boot.k_fmt)) {
            auto fmt = (boot.flags[ZIMAGE_KERNEL] && boot.k_fmt == GZIP) ? ZOPFLI : boot.k_fmt;
            hdr->kernel_size() = compress(fmt, fd, m.buf(), m.sz());
        } else {
            hdr->kernel_size() = xwrite(fd, m.buf(), m.sz());
        }
        if (boot.flags[ZIMAGE_KERNEL]) {
            if (hdr->kernel_size() > boot.hdr->kernel_size()) {
                fprintf(stderr, "! Recompressed kernel is too large, using original kernel\n");
                ftruncate64(fd, lseek64(fd, - (off64_t) hdr->kernel_size(), SEEK_CUR));
                xwrite(fd, boot.kernel, boot.hdr->kernel_size());
            } else if (!skip_comp) {
                uint32_t sz = m.sz();
                write_zero(fd, boot.hdr->kernel_size() - hdr->kernel_size() - sizeof(sz));
                xwrite(fd, &sz, sizeof(sz));
            }
            hdr->kernel_size() = boot.hdr->kernel_size();
        }
    } else if (boot.hdr->kernel_size() != 0) {
        xwrite(fd, boot.kernel, boot.hdr->kernel_size());
        hdr->kernel_size() = boot.hdr->kernel_size();
    }
    if (boot.flags[ZIMAGE_KERNEL]) {
        hdr->kernel_size() += boot.z_info.hdr_sz;
        hdr->kernel_size() += xwrite(fd, boot.z_info.tail.buf(), boot.z_info.tail.sz());
    }

    // kernel dtb
    std::string ker_dtb_file = in_path(KER_DTB_FILE);
    if (access(ker_dtb_file.c_str(), R_OK) == 0)
        hdr->kernel_size() += restore(fd, ker_dtb_file.c_str());
    file_align();

    // ramdisk
    off.ramdisk = lseek(fd, 0, SEEK_CUR);
    if (boot.flags[MTK_RAMDISK]) {
        xwrite(fd, boot.r_hdr, sizeof(mtk_hdr));
    }
    using table_entry = vendor_ramdisk_table_entry_v4;
    vector<table_entry> ramdisk_table;
    if (boot.hdr->vendor_ramdisk_table_size()) {
        auto entry_start = reinterpret_cast<const table_entry *>(boot.vendor_ramdisk_table);
        ramdisk_table.insert(
                ramdisk_table.begin(),
                entry_start, entry_start + boot.hdr->vendor_ramdisk_table_entry_num());
        owned_fd dirfd = xopen(vnd_dir.c_str(), O_RDONLY | O_CLOEXEC);
        uint32_t ramdisk_offset = 0;
        for (auto &it : ramdisk_table) {
            char file_name[64];
            if (it.ramdisk_name[0] == '\0') {
                strscpy(file_name, RAMDISK_FILE, sizeof(file_name));
            } else {
                ssprintf(file_name, sizeof(file_name), "%s.cpio", it.ramdisk_name);
            }
            mmap_data m(dirfd, file_name);
            format_t fmt = check_fmt_lg(boot.ramdisk + it.ramdisk_offset, it.ramdisk_size);
            it.ramdisk_offset = ramdisk_offset;
            if (!skip_comp && !COMPRESSED_ANY(check_fmt(m.buf(), m.sz())) && COMPRESSED(fmt)) {
                it.ramdisk_size = compress(fmt, fd, m.buf(), m.sz());
            } else {
                it.ramdisk_size = xwrite(fd, m.buf(), m.sz());
            }
            ramdisk_offset += it.ramdisk_size;
        }
        hdr->ramdisk_size() = ramdisk_offset;
        file_align();
    } else if (access(ramdisk_cpio.c_str(), R_OK) == 0) {
        mmap_data m(ramdisk_cpio.c_str());
        auto r_fmt = boot.r_fmt;
        if (!skip_comp && !hdr->is_vendor() && hdr->header_version() == 4 && r_fmt != LZ4_LEGACY) {
            fprintf(stderr, "RAMDISK_FMT: [%s] -> [%s]\n", fmt2name[r_fmt], fmt2name[LZ4_LEGACY]);
            r_fmt = LZ4_LEGACY;
        }
        if (!skip_comp && !COMPRESSED_ANY(check_fmt(m.buf(), m.sz())) && COMPRESSED(r_fmt)) {
            hdr->ramdisk_size() = compress(r_fmt, fd, m.buf(), m.sz());
        } else {
            hdr->ramdisk_size() = xwrite(fd, m.buf(), m.sz());
        }
        file_align();
    }

    // second
    off.second = lseek(fd, 0, SEEK_CUR);
    std::string second_file = in_path(SECOND_FILE);
    if (access(second_file.c_str(), R_OK) == 0) {
        hdr->second_size() = restore(fd, second_file.c_str());
        file_align();
    }

    // extra
    off.extra = lseek(fd, 0, SEEK_CUR);
    std::string extra_file = in_path(EXTRA_FILE);
    if (access(extra_file.c_str(), R_OK) == 0) {
        mmap_data m(extra_file.c_str());
        if (!skip_comp && !COMPRESSED_ANY(check_fmt(m.buf(), m.sz())) && COMPRESSED(boot.e_fmt)) {
            hdr->extra_size() = compress(boot.e_fmt, fd, m.buf(), m.sz());
        } else {
            hdr->extra_size() = xwrite(fd, m.buf(), m.sz());
        }
        file_align();
    }

    // recovery_dtbo
    std::string recv_dtbo_file = in_path(RECV_DTBO_FILE);
    if (access(recv_dtbo_file.c_str(), R_OK) == 0) {
        hdr->recovery_dtbo_offset() = lseek(fd, 0, SEEK_CUR);
        hdr->recovery_dtbo_size() = restore(fd, recv_dtbo_file.c_str());
        file_align();
    }

    // dtb
    off.dtb = lseek(fd, 0, SEEK_CUR);
    std::string dtb_file = in_path(DTB_FILE);
    if (access(dtb_file.c_str(), R_OK) == 0) {
        hdr->dtb_size() = restore(fd, dtb_file.c_str());
        file_align();
    }

    // boot signature
    if (boot.hdr->signature_size()) {
        xwrite(fd, boot.signature, boot.hdr->signature_size());
        file_align();
    }

    // vendor ramdisk table
    if (!ramdisk_table.empty()) {
        xwrite(fd, ramdisk_table.data(), sizeof(table_entry) * ramdisk_table.size());
        file_align();
    }

    // bootconfig
    std::string bootconfig_file = in_path(BOOTCONFIG_FILE);
    if (access(bootconfig_file.c_str(), R_OK) == 0) {
        hdr->bootconfig_size() = restore(fd, bootconfig_file.c_str());
        file_align();
    }

    // 厂商标记
    if (boot.flags[SEANDROID_FLAG]) {
        xwrite(fd, SEANDROID_MAGIC, 16);
        if (boot.flags[DHTB_FLAG]) {
            xwrite(fd, "\xFF\xFF\xFF\xFF", 4);
        }
    } else if (boot.flags[LG_BUMP_FLAG]) {
        xwrite(fd, LG_BUMP_MAGIC, 16);
    }

    off.total = lseek(fd, 0, SEEK_CUR);
    file_align();

    // vbmeta
    if (boot.flags[AVB_FLAG]) {
        file_align_with(4096);
        off.vbmeta = lseek(fd, 0, SEEK_CUR);
        uint64_t vbmeta_size = __builtin_bswap64(boot.avb_footer->vbmeta_size);
        xwrite(fd, boot.vbmeta, vbmeta_size);
    }

    if (!boot.flags[CHROMEOS_FLAG]) {
        off_t current = lseek(fd, 0, SEEK_CUR);
        if (current < boot.map.sz()) {
            write_zero(fd, boot.map.sz() - current);
        }
    }

    // Patch镜像
    mmap_data out(out_img, true);

    if (boot.flags[MTK_KERNEL]) {
        auto m_hdr = reinterpret_cast<mtk_hdr *>(out.buf() + off.kernel);
        m_hdr->size = hdr->kernel_size();
        hdr->kernel_size() += sizeof(mtk_hdr);
    }
    if (boot.flags[MTK_RAMDISK]) {
        auto m_hdr = reinterpret_cast<mtk_hdr *>(out.buf() + off.ramdisk);
        m_hdr->size = hdr->ramdisk_size();
        hdr->ramdisk_size() += sizeof(mtk_hdr);
    }

    hdr->header_size() = hdr->hdr_size();

    // 更新校验和
    if (char *id = hdr->id()) {
        HASH_CTX ctx;
        boot.flags[SHA256_FLAG] ? SHA256_init(&ctx) : SHA_init(&ctx);
        uint32_t size = hdr->kernel_size();
        HASH_update(&ctx, out.buf() + off.kernel, size);
        HASH_update(&ctx, &size, sizeof(size));
        size = hdr->ramdisk_size();
        HASH_update(&ctx, out.buf() + off.ramdisk, size);
        HASH_update(&ctx, &size, sizeof(size));
        size = hdr->second_size();
        HASH_update(&ctx, out.buf() + off.second, size);
        HASH_update(&ctx, &size, sizeof(size));
        size = hdr->extra_size();
        if (size) {
            HASH_update(&ctx, out.buf() + off.extra, size);
            HASH_update(&ctx, &size, sizeof(size));
        }
        uint32_t ver = hdr->header_version();
        if (ver == 1 || ver == 2) {
            size = hdr->recovery_dtbo_size();
            HASH_update(&ctx, out.buf() + hdr->recovery_dtbo_offset(), size);
            HASH_update(&ctx, &size, sizeof(size));
        }
        if (ver == 2) {
            size = hdr->dtb_size();
            HASH_update(&ctx, out.buf() + off.dtb, size);
            HASH_update(&ctx, &size, sizeof(size));
        }
        memset(id, 0, BOOT_ID_SIZE);
        memcpy(id, HASH_final(&ctx), boot.flags[SHA256_FLAG] ? SHA256_DIGEST_SIZE : SHA_DIGEST_SIZE);
    }

    hdr->print();

    if (boot.flags[AMONET_FLAG]) {
        auto real_hdr_sz = std::min(hdr->hdr_space() - AMONET_MICROLOADER_SZ, hdr->hdr_size());
        memcpy(out.buf() + off.header + AMONET_MICROLOADER_SZ, hdr->raw_hdr(), real_hdr_sz);
    } else {
        memcpy(out.buf() + off.header, hdr->raw_hdr(), hdr->hdr_size());
    }

    if (boot.flags[AVB_FLAG]) {
        auto footer = reinterpret_cast<AvbFooter*>(out.buf() + out.sz() - sizeof(AvbFooter));
        memcpy(footer, boot.avb_footer, sizeof(AvbFooter));
        footer->original_image_size = __builtin_bswap64(off.total);
        footer->vbmeta_offset = __builtin_bswap64(off.vbmeta);
        if (check_env("PATCHVBMETAFLAG")) {
            auto vbmeta = reinterpret_cast<AvbVBMetaImageHeader*>(out.buf() + off.vbmeta);
            vbmeta->flags = __builtin_bswap32(3);
        }
    }

    if (boot.flags[DHTB_FLAG]) {
        auto d_hdr = reinterpret_cast<dhtb_hdr *>(out.buf());
        memcpy(d_hdr, DHTB_MAGIC, 8);
        d_hdr->size = off.total - sizeof(dhtb_hdr);
        SHA256_hash(out.buf() + sizeof(dhtb_hdr), d_hdr->size, d_hdr->checksum);
    } else if (boot.flags[BLOB_FLAG]) {
        auto b_hdr = reinterpret_cast<blob_hdr *>(out.buf());
        b_hdr->size = off.total - sizeof(blob_hdr);
    }

    close(fd);
}

// ====================== 命令行入口 ======================
static void unpack_usage(const char *prog) {
    fprintf(stderr,
        "usage: %s unpack -i <input.img> -o <outdir> [-k]\n"
        "\n"
        "  -i <input.img>  输入 boot 镜像路径（支持绝对路径）\n"
        "  -o <outdir>     解包输出根目录（支持绝对路径）\n"
        "  -k              跳过解压\n",
        prog);
}

int cmd_unpack_boot(int argc, char **argv) {
    const char *in_img  = nullptr;
    const char *out_dir = nullptr;
    bool skip_decomp = false;
    int opt;

    while ((opt = getopt(argc, argv, "i:o:k")) != -1) {
        switch (opt) {
        case 'i': in_img  = optarg; break;
        case 'o': out_dir = optarg; break;
        case 'k': skip_decomp = true; break;
        default:
            unpack_usage(argv[0]);
            return 1;
        }
    }

    if (!in_img || !out_dir) {
        unpack_usage(argv[0]);
        return 1;
    }

    return unpack_boot(in_img, out_dir, skip_decomp);
}

static void repack_usage(const char *prog) {
    fprintf(stderr,
        "usage: %s repack -i <src.img> -o <out.img> [-d <indir>] [-k]\n"
        "\n"
        "  -i <src.img>    原始 boot 镜像路径（支持绝对路径）\n"
        "  -o <out.img>    输出镜像路径（支持绝对路径）\n"
        "  -d <indir>      解包文件目录（默认当前目录）\n"
        "  -k              跳过压缩\n",
        prog);
}

int cmd_repack_boot(int argc, char **argv) {
    const char *in_dir  = nullptr;
    const char *out_img = nullptr;
    const char *src_img = nullptr;
    bool skip_comp = false;
    int opt;

    while ((opt = getopt(argc, argv, "i:o:d:k")) != -1) {
        switch (opt) {
        case 'i': src_img = optarg; break;
        case 'o': out_img = optarg; break;
        case 'd': in_dir  = optarg; break;
        case 'k': skip_comp = true; break;
        default:
            repack_usage(argv[0]);
            return 1;
        }
    }

    if (!src_img || !out_img) {
        repack_usage(argv[0]);
        return 1;
    }

    repack(src_img, out_img, skip_comp, in_dir);
    return 0;
}
