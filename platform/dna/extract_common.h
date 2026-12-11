/*
 * extract_common.h --- helpers shared by the ext4 / erofs / f2fs extractors.
 *
 * Common ground between the three implementations:
 *
 *   - absolute-path / basename / mkdir -p helpers
 *   - file_contexts path escaping
 *   - security.capability parsing
 *   - the single entry-point signature that the top-level dispatcher calls
 *
 * Anything that is filesystem-specific (inode walking, xattr layout,
 * block mapping, ...) lives in its own extract_<fs>.c.
 */
#ifndef EXTRACT_COMMON_H
#define EXTRACT_COMMON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --------------------------------------------------------------------- */
/* path helpers                                                          */
/* --------------------------------------------------------------------- */

/*
 * Convert a (possibly relative) path to an absolute path.
 * Returns a malloc'd string that the caller must free, or NULL on failure.
 */
char *extract_absolute_path(const char *path);
int cmd_e2fsdroid(int argc, char *argv[]);
int cmd_resize2fs (int argc, char ** argv);
//int cmd_mke2fs (int argc, char *argv[]);
int cmd_mkerofs(int argc, char **argv);
int cmd_getsize(int argc, char **argv);
int cmd_unzip(int argc, char *argv[]);
int cmd_zstd(int argCount, char* argv[]);


/*
 * Derive the "image basename" from an image path:
 *   "/a/b/system.img"     -> "system"
 *   "system_ext.img"      -> "system_ext"
 *   "/dev/block/mmcblk0p1"-> "mmcblk0p1"
 * Returns a malloc'd string that the caller must free, or NULL on failure.
 */
char *extract_derive_img_basename(const char *img_path);

/*
 * mkdir -p.  Returns 0 on success, -1 on failure (errno is left set).
 * Existing directories (EEXIST) are treated as success.
 */
int extract_mkdirs(const char *path);

/* --------------------------------------------------------------------- */
/* file_contexts escaping                                                */
/* --------------------------------------------------------------------- */

/*
 * file_contexts entries are parsed by libselinux as PCRE, so any path
 * that may contain a regex metacharacter must be backslash-escaped.
 *
 * `dst` must be at least 2 * strlen(src) + 1 bytes.
 */
void extract_escape_context_path(char *dst, const char *src);

/* --------------------------------------------------------------------- */
/* security.capability                                                   */
/* --------------------------------------------------------------------- */

/* Value layout is defined by <linux/capability.h>. */
#define VFS_CAP_REVISION_MASK   0xFF000000
#define VFS_CAP_REVISION_1      0x01000000
#define VFS_CAP_REVISION_2      0x02000000
#define XATTR_CAPS_SZ_1         12
#define XATTR_CAPS_SZ_2         20

uint32_t extract_get_le32(const unsigned char *p);

/*
 * Parse a security.capability xattr value.
 * Returns 0 if the blob is malformed or an unknown revision.
 */
uint64_t extract_parse_capability(const unsigned char *value, size_t len);

/* --------------------------------------------------------------------- */
/* directory size (du -sb semantics)                                     */
/* --------------------------------------------------------------------- */

/*
 * Return the apparent size of a file or directory tree, equivalent to
 * `du -sb <path>`: the sum of st_size of every regular file and symlink,
 * with hard links (nlink > 1) counted only once.
 * Returns 0 on failure (and prints a diagnostic to stderr).
 */
unsigned long long extract_dir_size(const char *path);

/* --------------------------------------------------------------------- */
/* extractor entry points                                                */
/* --------------------------------------------------------------------- */

/*
 * Each extractor is self-contained and receives absolute paths.
 * Both `image` and `outdir` are read-only; the extractor allocates its
 * own working paths internally.
 *
 * Return value: 0 on success, non-zero on failure.
 */
int e2fs_extract (const char *image, const char *outdir);
int erofs_extract(const char *image, const char *outdir);
int f2fs_extract (const char *image, const char *outdir);

#ifdef __cplusplus
}
#endif

#endif /* EXTRACT_COMMON_H */

//int unpack_boot(const char *image, const char *out_dir, bool skip_decomp=false)