#include "extract_common.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <system_error>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>
#include <magiskboot.hpp>
/* --------------------------------------------------------------------- */
/* usage                                                                 */
/* --------------------------------------------------------------------- */
const char *gettype(const std::string &image);
//int unpack_boot(const char *image, const char *out_dir, bool skip_decomp = false);
/* sparse -> raw, defined in simg2img.cpp (C++ linkage) */
int simg2img_convert(const char *image, const char *out);
static void extract_usage(const char *prog) {
    fprintf(stderr,
        "usage: %s -i <image> -o <outdir> [-t <format>]\n"
        "\n"
        "  -i <image>    input image path (required)\n"
        "  -o <outdir>   output directory (required)\n"
        "  -t <format>   force format, default: auto\n"
        "                format: sparse, boot, erofs, ext, f2fs\n"
        "\n",
        prog);
}

/* --------------------------------------------------------------------- */
/* _info file                                                            */
/* --------------------------------------------------------------------- */

/*
 * Record, next to the extracted metadata, what kind of image this was and
 * how big it is.  Written to <outdir>/config/<image_basename>_info:
 *
 *   line 1: image type  -> "ext" / "erofs" / "f2fs" / "boot" / "vendor_boot"
 *   line 2: byte count  -> only for ext / erofs / f2fs
 *                          ext:    size of the original image file
 *                          erofs/f2fs: getsize (du -sb) of the unpacked dir
 *                          boot / vendor_boot: no second line
 *
 * Anything that fails here is non-fatal: the unpack itself already
 * succeeded, so we only warn and let extraction report success.
 */
static void write_info_file(const std::string &image,
                            const std::string &outdir,
                            const std::string &fmt)
{
    /* Map the (possibly forced) format name to the token we write. */
    const char *type = nullptr;
    bool need_size = false;

    if (fmt == "ext" || fmt == "ext2" || fmt == "ext3" || fmt == "ext4") {
        type = "ext";
        need_size = true;
    } else if (fmt == "erofs") {
        type = "erofs";
        need_size = true;
    } else if (fmt == "f2fs") {
        type = "f2fs";
        need_size = true;
    } else if (fmt == "boot") {
        type = "boot";
    } else if (fmt == "vendor_boot") {
        type = "vendor_boot";
    }

    if (!type)
        return;

    char *base = extract_derive_img_basename(image.c_str());
    if (!base) {
        fprintf(stderr, "warning: cannot derive image basename for _info\n");
        return;
    }

    std::string config_dir = outdir + "/config";
    if (extract_mkdirs(config_dir.c_str()) < 0) {
        fprintf(stderr, "warning: cannot create %s for _info\n",
                config_dir.c_str());
        free(base);
        return;
    }

    std::string info_path = config_dir + "/" + base + "_info";
    FILE *fp = fopen(info_path.c_str(), "w");
    if (!fp) {
        fprintf(stderr, "warning: cannot open %s for writing\n",
                info_path.c_str());
        free(base);
        return;
    }

    fprintf(fp, "%s\n", type);
    if (need_size) {
        unsigned long long size = 0;

        if (fmt == "erofs" || fmt == "f2fs") {
            /* getsize (du -sb semantics) of the unpacked directory */
            std::string unpacked = outdir + "/" + base;
            size = extract_dir_size(unpacked.c_str());
        } else {
            /* ext: size of the original image file */
            struct stat st;
            if (stat(image.c_str(), &st) == 0)
                size = static_cast<unsigned long long>(st.st_size);
        }
        fprintf(fp, "%llu\n", size);
    }

    fclose(fp);
    free(base);
}

/* --------------------------------------------------------------------- */
/* stale output cleanup                                                  */
/* --------------------------------------------------------------------- */

/*
 * Remove stale files from a previous unpack of the SAME image before
 * extracting again.  Several extractors refuse to overwrite existing
 * entries (notably erofs uses O_EXCL, and symlink()/mknod() fail on
 * EEXIST), so re-extracting into a dirty directory would abort.
 *
 * We only remove <outdir>/<basename> -- the image's own output tree.
 * The shared <outdir>/config directory is NOT touched here: its files
 * (fs_config / file_contexts / _info) are always opened with "w" and get
 * overwritten by the extractor / write_info_file anyway, and nuking it
 * would destroy metadata belonging to other images unpacked alongside.
 */
static void clean_stale_output(const std::string &image,
                               const std::string &outdir,
                               const std::string &fmt)
{
    /* boot/vendor_boot use the same basename rule as unpack_boot()
     * (strip final extension); filesystem extractors use the shared one. */
    char *base = nullptr;
    if (fmt == "boot" || fmt == "vendor_boot") {
        const char *p = strrchr(image.c_str(), '/');
        p = p ? p + 1 : image.c_str();
        std::string name(p);
        auto dot = name.rfind('.');
        if (dot != std::string::npos && dot != 0)
            name.resize(dot);
        if (!name.empty())
            base = strdup(name.c_str());
    } else {
        base = extract_derive_img_basename(image.c_str());
    }

    if (!base || !*base) {
        free(base);
        return;
    }

    std::string target = outdir + "/" + base;
    free(base);

    std::error_code ec;
    /* remove_all is a no-op when the path does not exist, and never
     * follows symlinks, so it is safe to call unconditionally. */
    std::filesystem::remove_all(target, ec);
    if (ec) {
        fprintf(stderr,
                "warning: cannot clean stale output %s: %s\n",
                target.c_str(), ec.message().c_str());
    }
}

/* --------------------------------------------------------------------- */
/* dispatch                                                              */
/* --------------------------------------------------------------------- */

static int do_extract(const std::string &image,
                      const std::string &outdir,
                      const std::string &fmt)
{
    int rc;

    /* Clear this image's previous output tree so re-extraction starts clean. */
    clean_stale_output(image, outdir, fmt);

    /* ---- filesystem images: handled by the in-tree extractors ---- */
    if (fmt == "ext" || fmt == "ext2" ||
        fmt == "ext3" || fmt == "ext4") {
        rc = e2fs_extract(image.c_str(), outdir.c_str());
    } else if (fmt == "erofs") {
        rc = erofs_extract(image.c_str(), outdir.c_str());
    } else if (fmt == "f2fs") {
        rc = f2fs_extract(image.c_str(), outdir.c_str());
    /* ---- other formats: delegate to your existing helpers ---- */
    } else if (fmt == "boot" || fmt == "vendor_boot") {
        rc = unpack_boot(image.c_str(), outdir.c_str());
    } else if (fmt == "sparse") {
        /* Android sparse image: convert to a raw filesystem image next to
         * the input (<image>.raw), then re-dispatch on that raw image so the
         * normal extractor handles it.  extract_derive_img_basename() cuts
         * at the first '.', so "<image>.raw" derives the same basename as
         * "<image>" and the recursive do_extract() writes the same
         * <basename>_info / output tree. */
        std::string raw = image + ".raw";

        if (simg2img_convert(image.c_str(), raw.c_str()) != 0) {
            fprintf(stderr, "error: failed to convert sparse image '%s' to raw (%s)\n",
                    image.c_str(), raw.c_str());
            unlink(raw.c_str());
            return 4;
        }

        /* The raw image is a real filesystem; detect its actual format. */
        const char *raw_fmt = gettype(raw);
        if (!raw_fmt || !strcmp(raw_fmt, "sparse")) {
            fprintf(stderr, "error: converted raw has unknown format '%s'\n",
                    raw_fmt ? raw_fmt : "(null)");
            unlink(raw.c_str());
            return 4;
        }

        fprintf(stderr, "sparse: converted to %s, extracting...\n", raw.c_str());
        rc = do_extract(raw, outdir, raw_fmt);
        /* raw is kept as <image>.raw next to the input image. */
    } else {
        fprintf(stderr,
                "error: unsupported format '%s' (%s), cannot extract\n",
                fmt.c_str(), image.c_str());
        return 2;
    }

    /* On success, record image type + size in config/<basename>_info. */
    if (rc == 0)
        write_info_file(image, outdir, fmt);
    return rc;
}

/* --------------------------------------------------------------------- */
/* entry point                                                           */
/* --------------------------------------------------------------------- */

int cmd_extract(int argc, char **argv) {
    std::string image;
    std::string outdir;
    std::string fmt_name = "auto";

    /* manual parsing: supports -i x / -ix / --help */
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto need_val = [&](const char *opt) -> std::string {
            if (a.size() > 2) return a.substr(2);
            if (i + 1 >= argc) {
                fprintf(stderr, "option %s needs value\n", opt);
                std::exit(1);
            }
            return argv[++i];
        };

        if (a == "-h" || a == "--help") {
            extract_usage(argv[0]);
            return 0;
        } else if (a.rfind("-i", 0) == 0) {
            image = need_val("-i");
        } else if (a.rfind("-o", 0) == 0) {
            outdir = need_val("-o");
        } else if (a.rfind("-t", 0) == 0) {
            fmt_name = need_val("-t");
        } else {
            fprintf(stderr, "unknown option: %s\n", a.c_str());
            extract_usage(argv[0]);
            return 1;
        }
    }

    if (image.empty() || outdir.empty()) {
        extract_usage(argv[0]);
        return 1;
    }

    /*
     * Convert both paths to absolute form here, once.  The three
     * extractors already do this defensively, but doing it at the
     * dispatcher means their internal calls become idempotent no-ops.
     */
    char *abs_image  = extract_absolute_path(image.c_str());
    char *abs_outdir = extract_absolute_path(outdir.c_str());
    if (!abs_image || !abs_outdir) {
        fprintf(stderr, "error: cannot resolve paths to absolute\n");
        free(abs_image);
        free(abs_outdir);
        return 1;
    }
    image  = abs_image;
    outdir = abs_outdir;
    free(abs_image);
    free(abs_outdir);

    /* ---- auto-detect format if the user didn't force one ---- */
    if (fmt_name == "auto") {
        fmt_name = gettype(image);
    }

    int rc = do_extract(image, outdir, fmt_name);
    if (rc != 0) {
        fprintf(stderr,
                "error: failed to extract '%s' as %s\n",
                image.c_str(), fmt_name.c_str());
        return 3;
    }
    return 0;
}