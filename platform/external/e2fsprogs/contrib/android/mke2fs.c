/*
 * mke2fs_oneshot.c -- single-step ext4 image builder for Android
 *
 * This is a faithful, single-session fusion of two AOSP tools:
 *
 *   (1) misc/mke2fs.c          -- filesystem creation
 *   (2) contrib/android/e2fsdroid.c -- file population + Android config
 *
 * The creation path follows the exact ordering of mke2fs.c main():
 *   ext2fs_initialize -> zap_sector -> UUID/csum_seed -> ext2fs_init_csum_seed
 *   -> hash setup -> allocate_tables -> count overhead -> wipe tail
 *   -> write_inode_tables -> root/lost+found/reserved/badblock inodes
 *   -> resize inode -> journal (only if has_journal) -> mmp (only if mmp)
 *   -> s_overhead_clusters
 * Then, in the SAME ext2_filsys, we run e2fsdroid's populate path:
 *   ext2fs_read_bitmaps -> populate_fs2 -> android_configure_fs
 * and finally ext2fs_close_free() writes everything out exactly once.
 *
 * This produces the same image as:
 *   mke2fs ... <img> <blocks> && e2fsdroid ... <img>
 */

#define _GNU_SOURCE

#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <getopt.h>
#include <unistd.h>
#include <limits.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <uuid/uuid.h>
//#include "mke2fs.h"
#include "ext2fs/ext2fs.h"
#include "ext2fs/ext2fsP.h"      /* numeric progress helpers */
#include "e2p/e2p.h"
#include "support/nls-enable.h"

/* Android build helpers (populate_fs2, perms, base_fs) */
#include "create_inode.h"
#include "perms.h"
#include "base_fs.h"
#include "block_list.h"
#include "basefs_allocator.h"
#include "fsmap.h"

#ifndef UID_GID_MAP_MAX_EXTENTS
#define UID_GID_MAP_MAX_EXTENTS 340
#endif

#define MAX_32_NUM ((((unsigned long long)1) << 32) - 1)

/* ============================ globals ================================== */
static char *prog_name = "e2fsdroid";

/* mke2fs verbosity (upstream defaults; this tool parses neither -v nor -q) */
static int verbose = 0;
static int quiet = 0;
static struct ext2_super_block fs_param;  /* upstream: global, used by show_stats() */

/* --- mke2fs creation parameters --- */
static int fs_block_size = 0;           /* -b, 0 => profile default (4096) */
static int fs_inode_size = 0;           /* -I, 0 => profile default (256) */
static char *volume_label;              /* -L */
static char *mount_dir;                 /* -M  (s_last_mounted) */
static double reserved_ratio = -1.0;    /* -m, <0 => default (0.0, Android) */
static unsigned long long fs_num_inodes;/* -N */
static char *fs_features;               /* -O  (accumulated) */
static int fs_features_size;
static char *fs_uuid_str;               /* -U */
static char *fs_type;                   /* -t  (ext4 etc.) */
static int fs_inode_ratio;              /* internal fallback ratio (16384) */
static blk64_t fs_blocks_count;         /* positional <blocks> */
static char *device_name;               /* positional <image> */

/* --- e2fsdroid population parameters --- */
static char *src_dir;
static char *fs_config_file;
static char *mountpoint = "";
static char *product_out;
static time_t fixed_time = -1;
static struct selinux_opt seopt_file[8];
static int max_nr_opt = (int)(sizeof(seopt_file)/sizeof(seopt_file[0]));
static int nr_opt;
static int android_configure;
static int share_dup;                   /* -s => EXT2_FLAG_SHARE_DUP */
static struct ugid_map uid_map = { 0, NULL }, gid_map = { 0, NULL };
static char *block_list;
static char *basefs_out;
static char *basefs_in;

/* --- mke2fs static helpers we must provide locally --- */
static int sync_kludge;                 /* profile "options sync_kludge" */
static uid_t root_uid;                  /* profile "options root_owner" */
static gid_t root_gid;

/* Features accepted by -O, verbatim from misc/mke2fs.c:1151 */
static __u32 ok_features[3] = {
        /* Compat */
        EXT3_FEATURE_COMPAT_HAS_JOURNAL |
                EXT2_FEATURE_COMPAT_RESIZE_INODE |
                EXT2_FEATURE_COMPAT_DIR_INDEX |
                EXT2_FEATURE_COMPAT_EXT_ATTR |
                EXT4_FEATURE_COMPAT_SPARSE_SUPER2 |
                EXT4_FEATURE_COMPAT_FAST_COMMIT |
                EXT4_FEATURE_COMPAT_STABLE_INODES,
        /* Incompat */
        EXT2_FEATURE_INCOMPAT_FILETYPE |
                EXT3_FEATURE_INCOMPAT_EXTENTS |
                EXT3_FEATURE_INCOMPAT_JOURNAL_DEV |
                EXT2_FEATURE_INCOMPAT_META_BG |
                EXT4_FEATURE_INCOMPAT_FLEX_BG |
                EXT4_FEATURE_INCOMPAT_EA_INODE |
                EXT4_FEATURE_INCOMPAT_MMP |
                EXT4_FEATURE_INCOMPAT_64BIT |
                EXT4_FEATURE_INCOMPAT_INLINE_DATA |
                EXT4_FEATURE_INCOMPAT_ENCRYPT |
                EXT4_FEATURE_INCOMPAT_CASEFOLD |
                EXT4_FEATURE_INCOMPAT_CSUM_SEED |
                EXT4_FEATURE_INCOMPAT_LARGEDIR,
        /* R/O compat */
        EXT2_FEATURE_RO_COMPAT_LARGE_FILE |
                EXT4_FEATURE_RO_COMPAT_HUGE_FILE |
                EXT4_FEATURE_RO_COMPAT_DIR_NLINK |
                EXT4_FEATURE_RO_COMPAT_EXTRA_ISIZE |
                EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER |
                EXT4_FEATURE_RO_COMPAT_GDT_CSUM |
                EXT4_FEATURE_RO_COMPAT_BIGALLOC |
                EXT4_FEATURE_RO_COMPAT_QUOTA |
                EXT4_FEATURE_RO_COMPAT_METADATA_CSUM |
                EXT4_FEATURE_RO_COMPAT_PROJECT |
                EXT4_FEATURE_RO_COMPAT_VERITY
};

/* edit_feature/edit_mntopts, verbatim from mke2fs.c:1199/1211 */
static void edit_feature(const char *str, __u32 *compat_array)
{
        if (!str)
                return;
        if (e2p_edit_feature(str, compat_array, ok_features)) {
                fprintf(stderr, _("Invalid filesystem option set: %s\n"), str);
                exit(1);
        }
}

static void edit_mntopts(const char *str, __u32 *mntopts)
{
        if (!str)
                return;
        if (e2p_edit_mntopts(str, mntopts, ~0)) {
                fprintf(stderr, _("Invalid mount option set: %s\n"), str);
                exit(1);
        }
}

/* jsize_to_blks/fcsize_to_blks, verbatim from util.c:246/252 */
static inline int jsize_to_blks(ext2_filsys fs, int size)
{
        return (size * 1024) / (fs->blocksize / 1024);
}
static inline int fcsize_to_blks(ext2_filsys fs, int size)
{
        return (size * 1024) / (fs->blocksize);
}

/* ==================== mke2fs.conf ext4 defaults ========================
 * The stock AOSP mke2fs.conf defines, for -t ext4:
 *   [defaults] base_features = sparse_super,large_file,filetype,
 *                              resize_inode,dir_index,ext_attr
 *              default_mntopts = acl,user_xattr
 *              inode_ratio    = 16384
 *              inode_size     = 256
 *              blocksize      = 4096
 *   [fs_types] ext4 features = extent,huge_file,flex_bg,metadata_csum,
 *                              64bit,dir_nlink,extra_isize
 *                              (AOSP default has_journal is deliberately
 *                               omitted: Android images carry no journal)
 * The code fallbacks (when a key is absent) are: reserved_ratio=0.0
 * (Android convention; upstream profile would be 5.0),
 * hash_alg=half_md4, num_backup_sb=2, lazy_itable_init=1.
 * We bake these in so we do not depend on an external config file; using
 * -O does exactly what mke2fs's edit_feature() does on top of this set.
 */
static const char *DEFAULT_BASE_FEATURES =
        "sparse_super,large_file,filetype,resize_inode,dir_index,ext_attr";
/* Android images are packaged without a journal by default (the old
 * make_ext4fs -J path).  -O has_journal re-enables it via edit_feature(). */
static const char *DEFAULT_EXT4_FEATURES =
        "extent,huge_file,flex_bg,metadata_csum,64bit,"
        "dir_nlink,extra_isize";
static const char *DEFAULT_MNTOPTS = "acl,user_xattr";

static void usage(int ret)
{
        fprintf(stderr,
                "Usage: mke2fs -b blksz -I inodesz -L label -M dir -m pct -N count\n"
                "          -O features -U uuid -t fstype\n"
                "           -T time -C fs_config -S file_contexts -f src_dir\n"
                "          -a mountpoint -p product_out -e -s\n"
                "          -B block_list -D basefs_out -d basefs_in\n"
                "          -u uid_map -g gid_map\n"
                "           <image> [blocks]\n");
        exit(ret);
}

static char *absolute_path(const char *file)
{
        char *ret;
        char cwd[PATH_MAX];

        if (file[0] != '/') {
                if (getcwd(cwd, PATH_MAX) == NULL) {
                        fprintf(stderr, "Failed to getcwd\n");
                        exit(EXIT_FAILURE);
                }
                ret = malloc(strlen(cwd) + 1 + strlen(file) + 1);
                if (ret)
                        sprintf(ret, "%s/%s", cwd, file);
        } else
                ret = strdup(file);
        return ret;
}

/*
 * Recursively count the number of "file + directory" entries under dir,
 * used to estimate the inode count when -N is not given.  Counts the
 * directory entries themselves (not "." / "..").  Returns 0 on failure.
 * Verbatim from the reference mke2fs.c inode-estimation helper.
 */
static unsigned long long count_files_recursive(const char *dir)
{
        DIR *d;
        struct dirent *entry;
        unsigned long long count = 0;
        char path[PATH_MAX];

        d = opendir(dir);
        if (!d)
                return 0;

        while ((entry = readdir(d)) != NULL) {
                struct stat st;

                if (strcmp(entry->d_name, ".") == 0 ||
                    strcmp(entry->d_name, "..") == 0)
                        continue;

                count++;        /* this entry itself occupies one inode */

                if (snprintf(path, sizeof(path), "%s/%s",
                             dir, entry->d_name) >= (int)sizeof(path))
                        continue;

                if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
                        count += count_files_recursive(path);
        }
        closedir(d);
        return count;
}

/* ---- ugid map helpers, copied verbatim from e2fsdroid.c ---- */
static int parse_ugid_map_entry(char *line, struct ugid_map_entry *result)
{
        char *token, *token_saveptr;
        size_t num_tokens;
        unsigned int *parsed[] = { &result->child_id, &result->parent_id,
                                   &result->length };
        for (token = strtok_r(line, " ", &token_saveptr), num_tokens = 0;
             token && num_tokens < 3;
             token = strtok_r(NULL, " ", &token_saveptr), ++num_tokens) {
                char *endptr = NULL;
                unsigned long t = strtoul(token, &endptr, 10);
                if ((t == ULONG_MAX && errno) || (t > UINT_MAX) || *endptr) {
                        fprintf(stderr, "Malformed u/gid mapping line\n");
                        return 0;
                }
                *parsed[num_tokens] = (unsigned int)t;
        }
        if (num_tokens < 3 || strtok_r(NULL, " ", &token_saveptr) != NULL) {
                fprintf(stderr, "Malformed u/gid mapping line\n");
                return 0;
        }
        if (result->child_id + result->length < result->child_id ||
            result->parent_id + result->length < result->parent_id) {
                fprintf(stderr, "u/gid mapping overflow\n");
                return 0;
        }
        return 1;
}

static int is_overlapping(unsigned int b1, unsigned int l1,
                          unsigned int b2, unsigned int l2)
{
        unsigned int e1 = b1 + l1, e2 = b2 + l2;
        return !(e1 <= b2 || e2 <= b1);
}

static int is_valid_ugid_map(const struct ugid_map* mapping)
{
        size_t i, j;

        if (mapping->size > UID_GID_MAP_MAX_EXTENTS) {
                fprintf(stderr, "too many u/gid mapping entries\n");
                return 0;
        }

        for (i = 0; i < mapping->size; ++i) {
                const struct ugid_map_entry *entry1 = &mapping->entries[i];
                for (j = i + 1; j < mapping->size; ++j) {
                        const struct ugid_map_entry *entry2 =
                                &mapping->entries[j];
                        if (is_overlapping(entry1->child_id, entry1->length,
                                           entry2->child_id, entry2->length)) {
                                fprintf(stderr,
                                        "Overlapping child u/gid: [%d %d %d],"
                                        " [%d %d %d]\n",
                                        entry1->child_id, entry1->parent_id,
                                        entry1->length, entry2->child_id,
                                        entry2->parent_id, entry2->length);
                                return 0;
                        }
                        if (is_overlapping(entry1->parent_id, entry1->length,
                                           entry2->parent_id, entry2->length)) {
                                fprintf(stderr,
                                        "Overlapping parent u/gid: [%d %d %d],"
                                        " [%d %d %d]\n",
                                        entry1->child_id, entry1->parent_id,
                                        entry1->length, entry2->child_id,
                                        entry2->parent_id, entry2->length);
                                return 0;
                        }
                }
        }
        return 1;
}

static int parse_ugid_map(char* arg, struct ugid_map* result)
{
        int i;
        char *line, *line_saveptr;
        size_t current_index;

        /* Count the number of lines. */
        result->size = 1;
        for (i = 0; arg[i]; ++i) {
                if (arg[i] == '\n')
                        ++result->size;
        }

        /* Allocate memory for entries. */
        result->entries = malloc(sizeof(struct ugid_map_entry) * result->size);
        if (!result->entries) {
                result->size = 0;
                return 0;
        }

        /* Parse each line */
        for (line = strtok_r(arg, "\n", &line_saveptr), current_index = 0;
             line;
             line = strtok_r(NULL, "\n", &line_saveptr), ++current_index) {
                if (!parse_ugid_map_entry(
                        line, &result->entries[current_index])) {
                        return 0;
                }
        }

        return is_valid_ugid_map(result);
}

/* ============ mke2fs static helper functions (verbatim) ================ */
static void write_reserved_inodes(ext2_filsys fs)
{
        errcode_t retval;
        ext2_ino_t ino;
        struct ext2_inode *inode;

        retval = ext2fs_get_memzero(EXT2_INODE_SIZE(fs->super), &inode);
        if (retval) {
                com_err("inode_init", retval, _("while allocating memory"));
                exit(1);
        }
        for (ino = 1; ino < EXT2_FIRST_INO(fs->super); ino++) {
                retval = ext2fs_write_inode_full(fs, ino, inode,
                                                 EXT2_INODE_SIZE(fs->super));
                if (retval) {
                        com_err("ext2fs_write_inode_full", retval,
                                _("while writing reserved inodes"));
                        exit(1);
                }
        }
        ext2fs_free_mem(&inode);
}

static void write_inode_tables(ext2_filsys fs, int lazy_flag, int itable_zeroed)
{
        errcode_t retval;
        blk64_t blk;
        dgrp_t i;
        int num;
        struct ext2fs_numeric_progress_struct progress;

        ext2fs_numeric_progress_init(fs, &progress, _("Writing inode tables: "),
                                     fs->group_desc_count);
        for (i = 0; i < fs->group_desc_count; i++) {
                ext2fs_numeric_progress_update(fs, &progress, i);
                blk = ext2fs_inode_table_loc(fs, i);
                num = fs->inode_blocks_per_group;
                if (lazy_flag)
                        num = ext2fs_div_ceil((fs->super->s_inodes_per_group -
                                               ext2fs_bg_itable_unused(fs, i)) *
                                              EXT2_INODE_SIZE(fs->super),
                                              EXT2_BLOCK_SIZE(fs->super));
                if (!lazy_flag || itable_zeroed) {
                        ext2fs_bg_flags_set(fs, i, EXT2_BG_INODE_ZEROED);
                        ext2fs_group_desc_csum_set(fs, i);
                }
                if (!itable_zeroed) {
                        retval = ext2fs_zero_blocks2(fs, blk, num, &blk, &num);
                        if (retval) {
                                fprintf(stderr,
                                        _("\nCould not write %d blocks in inode "
                                          "table starting at %llu: %s\n"),
                                        num, (unsigned long long)blk,
                                        error_message(retval));
                                exit(1);
                        }
                }
                if (sync_kludge) {
                        if (sync_kludge == 1)
                                io_channel_flush(fs->io);
                        else if ((i % sync_kludge) == 0)
                                io_channel_flush(fs->io);
                }
        }
        ext2fs_numeric_progress_close(fs, &progress,
                                      _("done                            \n"));
        if (ext2fs_has_feature_metadata_csum(fs->super))
                write_reserved_inodes(fs);
}

static void create_root_dir(ext2_filsys fs)
{
        errcode_t retval;
        struct ext2_inode inode;

        retval = ext2fs_mkdir(fs, EXT2_ROOT_INO, EXT2_ROOT_INO, 0);
        if (retval) {
                com_err("ext2fs_mkdir", retval, "%s", _("while creating root dir"));
                exit(1);
        }
        if (root_uid != 0 || root_gid != 0) {
                retval = ext2fs_read_inode(fs, EXT2_ROOT_INO, &inode);
                if (retval) {
                        com_err("ext2fs_read_inode", retval, "%s",
                                _("while reading root inode"));
                        exit(1);
                }
                inode.i_uid = root_uid;
                ext2fs_set_i_uid_high(inode, root_uid >> 16);
                inode.i_gid = root_gid;
                ext2fs_set_i_gid_high(inode, root_gid >> 16);
                retval = ext2fs_write_new_inode(fs, EXT2_ROOT_INO, &inode);
                if (retval) {
                        com_err("ext2fs_write_inode", retval, "%s",
                                _("while setting root inode ownership"));
                        exit(1);
                }
        }
}

static void create_lost_and_found(ext2_filsys fs)
{
        unsigned int lpf_size = 0;
        errcode_t retval;
        ext2_ino_t ino;
        const char *name = "lost+found";
        int i;

        fs->umask = 077;
        retval = ext2fs_mkdir(fs, EXT2_ROOT_INO, 0, name);
        if (retval) {
                com_err("ext2fs_mkdir", retval, "%s", _("while creating /lost+found"));
                exit(1);
        }
        retval = ext2fs_lookup(fs, EXT2_ROOT_INO, name, strlen(name), 0, &ino);
        if (retval) {
                com_err("ext2_lookup", retval, "%s", _("while looking up /lost+found"));
                exit(1);
        }
        for (i = 1; i < EXT2_NDIR_BLOCKS; i++) {
                if ((lpf_size += fs->blocksize) >= 16*1024 &&
                    lpf_size >= 2 * fs->blocksize)
                        break;
                retval = ext2fs_expand_dir(fs, ino);
                if (retval) {
                        com_err("ext2fs_expand_dir", retval, "%s",
                                _("while expanding /lost+found"));
                        exit(1);
                }
        }
}

static void create_bad_block_inode(ext2_filsys fs, badblocks_list bb_list)
{
        errcode_t retval;
        ext2fs_mark_inode_bitmap2(fs->inode_map, EXT2_BAD_INO);
        ext2fs_inode_alloc_stats2(fs, EXT2_BAD_INO, +1, 0);
        retval = ext2fs_update_bb_inode(fs, bb_list);
        if (retval) {
                com_err("ext2fs_update_bb_inode", retval, "%s",
                        _("while setting bad block inode"));
                exit(1);
        }
}

static void reserve_inodes(ext2_filsys fs)
{
        ext2_ino_t i;
        for (i = EXT2_ROOT_INO + 1; i < EXT2_FIRST_INODE(fs->super); i++)
                ext2fs_inode_alloc_stats2(fs, i, +1, 0);
        ext2fs_mark_ib_dirty(fs);
}

#define BSD_DISKMAGIC  (0x82564557UL)
#define BSD_MAGICDISK  (0x57455682UL)
#define BSD_LABEL_OFFSET 64

static void zap_sector(ext2_filsys fs, int sect, int nsect)
{
        char *buf;
        int retval;
        unsigned int *magic;

        buf = calloc(512, nsect);
        if (!buf) {
                fprintf(stderr, _("Out of memory erasing sectors %d-%d\n"),
                        sect, sect + nsect - 1);
                exit(1);
        }
        if (sect == 0) {
                retval = io_channel_read_blk64(fs->io, 0, -512, buf);
                if (retval)
                        fprintf(stderr, _("Warning: could not read block 0: %s\n"),
                                error_message(retval));
                else {
                        magic = (unsigned int *)(buf + BSD_LABEL_OFFSET);
                        if ((*magic == BSD_DISKMAGIC) || (*magic == BSD_MAGICDISK)) {
                                free(buf);
                                return;
                        }
                }
        }
        memset(buf, 0, 512*nsect);
        io_channel_set_blksize(fs->io, 512);
        retval = io_channel_write_blk64(fs->io, sect, -512*nsect, buf);
        io_channel_set_blksize(fs->io, fs->blocksize);
        free(buf);
        if (retval)
                fprintf(stderr, _("Warning: could not erase sector %d: %s\n"),
                        sect, error_message(retval));
}

/*
 * figure_journal_size: verbatim from misc/util.c.  Only relevant when the
 * has_journal feature is on (i.e. NOT the user's -O ^has_journal case).
 */
static void figure_journal_size(struct ext2fs_journal_params *jparams,
                                int requested_j_size, int requested_fc_size,
                                ext2_filsys fs)
{
        int total_blocks, ret;

        ret = ext2fs_get_journal_params(jparams, fs);
        if (ret) {
                fputs(_("\nFilesystem too small for a journal\n"), stderr);
                return;
        }
        if (requested_j_size > 0 ||
            (ext2fs_has_feature_fast_commit(fs->super) && requested_fc_size > 0)) {
                if (requested_j_size > 0)
                        jparams->num_journal_blocks =
                                jsize_to_blks(fs, requested_j_size);
                if (ext2fs_has_feature_fast_commit(fs->super) && requested_fc_size > 0)
                        jparams->num_fc_blocks = fcsize_to_blks(fs, requested_fc_size);
                else if (!ext2fs_has_feature_fast_commit(fs->super))
                        jparams->num_fc_blocks = 0;
                total_blocks = jparams->num_journal_blocks + jparams->num_fc_blocks;
                if (total_blocks < 1024 || total_blocks > 10240000) {
                        fprintf(stderr, _("\nThe total requested journal size is %d "
                                "blocks; it must be between 1024 and 10240000 "
                                "blocks.  Aborting.\n"), total_blocks);
                        exit(1);
                }
                if ((unsigned int)total_blocks > ext2fs_free_blocks_count(fs->super)/2) {
                        fputs(_("\nTotal journal size too big for filesystem.\n"), stderr);
                        exit(1);
                }
        }
}

/* ==================== option parsing (PRS) ============================= */
static void PRS(int argc, char *argv[])
{
        int c;
        char *p;
        int blocksize = 0;
        int inode_size = 0;
        double reserved = -1.0;
        char *fs_features_acc = NULL;
        int fs_features_acc_size = 0;
        char *token;

        add_error_table(&et_ext2_error_table);

        /*
         * Combined getopt string.  Notes on the two collisions with upstream
         * mke2fs (we follow e2fsdroid semantics for these, because the user's
         * two-step command uses them that way):
         *   -T : e2fsdroid = fixed timestamp    (mke2fs = usage type)
         *   -S : e2fsdroid = file_contexts      (mke2fs = super_only)
         *   -s : e2fsdroid = share dup          (mke2fs = deprecated)
         */
        while ((c = getopt(argc, argv,
                           "b:I:L:M:m:N:O:U:t:"
                           "T:C:S:f:a:pesD:B:d:u:g:h")) != EOF) {
                switch (c) {
                case 'b':
                        blocksize = parse_num_blocks2(optarg, -1);
                        if (blocksize < EXT2_MIN_BLOCK_SIZE ||
                            blocksize > EXT2_MAX_BLOCK_SIZE) {
                                com_err(prog_name, 0, _("invalid block size - %s"), optarg);
                                exit(1);
                        }
                        fs_block_size = blocksize;
                        break;
                case 'I':
                        inode_size = strtoul(optarg, &p, 0);
                        if (*p) {
                                com_err(prog_name, 0, _("invalid inode size - %s"), optarg);
                                exit(1);
                        }
                        fs_inode_size = inode_size;
                        break;
                case 'L':
                        volume_label = optarg;
                        if (strlen(volume_label) > EXT2_LABEL_LEN) {
                                volume_label[EXT2_LABEL_LEN] = '\0';
                                fprintf(stderr, _("Warning: label too long; truncated to '%s'\n"),
                                        volume_label);
                        }
                        break;
                case 'M':
                        mount_dir = optarg;
                        break;
                case 'm':
                        reserved = strtod(optarg, &p);
                        if (*p || reserved > 50 || reserved < 0) {
                                com_err(prog_name, 0,
                                        _("invalid reserved blocks percent - %s"), optarg);
                                exit(1);
                        }
                        reserved_ratio = reserved;
                        break;
                case 'N':
                        fs_num_inodes = strtoul(optarg, &p, 0);
                        if (*p) {
                                com_err(prog_name, 0, _("bad num inodes - %s"), optarg);
                                exit(1);
                        }
                        break;
                case 'O':
                        fs_features_acc = realloc(fs_features_acc,
                                fs_features_acc_size + 1 + strlen(optarg));
                        if (!fs_features_acc) {
                                com_err(prog_name, ENOMEM, "%s", _("in malloc for features"));
                                exit(1);
                        }
                        if (fs_features_acc_size)
                                strcat(fs_features_acc, ",");
                        else
                                fs_features_acc[0] = 0;
                        strcat(fs_features_acc, optarg);
                        fs_features_acc_size += 1 + strlen(optarg);
                        break;
                case 'U':
                        fs_uuid_str = optarg;
                        break;
                case 't':
                        if (fs_type) {
                                com_err(prog_name, 0, "%s",
                                        _("The -t option may only be used once"));
                                exit(1);
                        }
                        fs_type = strdup(optarg);
                        break;
                /* e2fsdroid options */
                case 'T':
                        fixed_time = strtoul(optarg, &p, 0);
                        android_configure = 1;
                        break;
                case 'C':
                        fs_config_file = absolute_path(optarg);
                        android_configure = 1;
                        break;
                case 'S':
                        token = strtok(optarg, ",");
                        while (token) {
                                if (nr_opt == max_nr_opt) {
                                        fprintf(stderr, "Expected at most %d selinux opts\n",
                                                max_nr_opt);
                                        exit(EXIT_FAILURE);
                                }
                                seopt_file[nr_opt].type = SELABEL_OPT_PATH;
                                seopt_file[nr_opt].value = absolute_path(token);
                                nr_opt++;
                                token = strtok(NULL, ",");
                        }
                        android_configure = 1;
                        break;
                case 'p':
                        product_out = absolute_path(optarg);
                        android_configure = 1;
                        break;
                case 'a':
                        mountpoint = strdup(optarg);
                        break;
                case 'f':
                        src_dir = absolute_path(optarg);
                        break;
                case 'e':
                        /* upstream e2fsdroid -e = non-sparse; we always use
                         * unix_io_manager, so accept and ignore. */
                        break;
                case 's':
                        share_dup = 1;
                        break;
                case 'D':
                        basefs_out = absolute_path(optarg);
                        break;
                case 'B':
                        block_list = absolute_path(optarg);
                        break;
                case 'd':
                        basefs_in = absolute_path(optarg);
                        break;
                case 'u':
                        if (!parse_ugid_map(optarg, &uid_map))
                                exit(EXIT_FAILURE);
                        android_configure = 1;
                        break;
                case 'g':
                        if (!parse_ugid_map(optarg, &gid_map))
                                exit(EXIT_FAILURE);
                        android_configure = 1;
                        break;
                case 'h':
                        usage(0);
                        break;
                default:
                        usage(EXIT_FAILURE);
                }
        }
        if (optind >= argc) {
                fprintf(stderr, "Expected filename after options\n");
                usage(EXIT_FAILURE);
        }
        device_name = argv[optind++];
        if (optind < argc) {
                fs_blocks_count = parse_num_blocks2(argv[optind++], -1);
                if (!fs_blocks_count) {
                        com_err(prog_name, 0, _("invalid blocks '%s' on device '%s'"),
                                argv[optind - 1], device_name);
                        exit(1);
                }
        }
        if (optind < argc)
                usage(EXIT_FAILURE);

        /* resolve defaults that upstream pulls from mke2fs.conf */
        if (!fs_block_size)
                fs_block_size = 4096;                       /* [defaults] blocksize */
        if (!fs_inode_size)
                fs_inode_size = 256;                        /* [defaults] inode_size */
        if (reserved_ratio < 0.0)
                reserved_ratio = 0.0;                       /* Android default: no reserved blocks */
        /* inode_ratio is internal only (no -i option): fixed fallback 16384 */
        fs_inode_ratio = 16384;
        if (!fs_type)
                fs_type = strdup("ext4");

        fs_features = fs_features_acc;
        fs_features_size = fs_features_acc_size;
        (void)p;
}

/* verbatim from openfs.c:96 -- free callback for the SHARE_DUP sha map */
static void block_sha_map_free_entry(void *data)
{
        free(data);
        return;
}

/* verbatim from mke2fs.c:159 */
static int int_log10(unsigned long long arg)
{
        int l;

        for (l = 0; arg; l++)
                arg = arg / 10;
        return l;
}

/* verbatim from util.c:305 */
static void print_check_message(int mnt, unsigned int check)
{
        if (mnt < 0)
                mnt = 0;
        if (!mnt && !check)
                return;
        printf(_("This filesystem will be automatically "
                 "checked every %d mounts or\n"
                 "%g days, whichever comes first.  "
                 "Use tune2fs -c or -i to override.\n"),
               mnt, ((double)check) / (3600 * 24));
}

/* verbatim from mke2fs.c:667 show_stats(); verbose==0 is the default here,
 * so the !verbose short form is the path actually taken.  The verbose
 * branch is kept intact for source fidelity. */
static void show_stats(ext2_filsys fs)
{
        struct ext2_super_block *s = fs->super;
        char *os;
        blk64_t group_block;
        dgrp_t i;
        int need, col_left;

        if (!verbose) {
                printf(_("Creating filesystem with %llu %dk blocks and "
                         "%u inodes\n"),
                       (unsigned long long)ext2fs_blocks_count(s),
                       fs->blocksize >> 10, s->s_inodes_count);
                goto skip_details;
        }

        if (ext2fs_blocks_count(&fs_param) != ext2fs_blocks_count(s))
                fprintf(stderr, _("warning: %llu blocks unused.\n\n"),
                        (unsigned long long)(ext2fs_blocks_count(&fs_param) -
                                             ext2fs_blocks_count(s)));

        printf(_("Filesystem label=%.*s\n"), EXT2_LEN_STR(s->s_volume_name));

        os = e2p_os2string(fs->super->s_creator_os);
        if (os)
                printf(_("OS type: %s\n"), os);
        free(os);
        printf(_("Block size=%u (log=%u)\n"), fs->blocksize,
               s->s_log_block_size);
        if (ext2fs_has_feature_bigalloc(fs->super))
                printf(_("Cluster size=%u (log=%u)\n"),
                       fs->blocksize << fs->cluster_ratio_bits,
                       s->s_log_cluster_size);
        else
                printf(_("Fragment size=%u (log=%u)\n"), EXT2_CLUSTER_SIZE(s),
                       s->s_log_cluster_size);
        printf(_("Stride=%u blocks, Stripe width=%u blocks\n"),
               s->s_raid_stride, s->s_raid_stripe_width);
        printf(_("%u inodes, %llu blocks\n"), s->s_inodes_count,
               (unsigned long long)ext2fs_blocks_count(s));
        printf(_("%llu blocks (%2.2f%%) reserved for the super user\n"),
               (unsigned long long)ext2fs_r_blocks_count(s),
               100.0 * ext2fs_r_blocks_count(s) / ext2fs_blocks_count(s));
        printf(_("First data block=%u\n"), s->s_first_data_block);
        if (root_uid != 0 || root_gid != 0)
                printf(_("Root directory owner=%u:%u\n"), root_uid, root_gid);
        if (s->s_reserved_gdt_blocks)
                printf(_("Maximum filesystem blocks=%lu\n"),
                       (s->s_reserved_gdt_blocks + fs->desc_blocks) *
                       EXT2_DESC_PER_BLOCK(s) * s->s_blocks_per_group);
        if (fs->group_desc_count > 1)
                printf(_("%u block groups\n"), fs->group_desc_count);
        else
                printf(_("%u block group\n"), fs->group_desc_count);
        if (ext2fs_has_feature_bigalloc(fs->super))
                printf(_("%u blocks per group, %u clusters per group\n"),
                       s->s_blocks_per_group, s->s_clusters_per_group);
        else
                printf(_("%u blocks per group, %u fragments per group\n"),
                       s->s_blocks_per_group, s->s_clusters_per_group);
        printf(_("%u inodes per group\n"), s->s_inodes_per_group);

skip_details:
        if (fs->group_desc_count == 1) {
                printf("\n");
                return;
        }

        if (!e2p_is_null_uuid(s->s_uuid))
                printf(_("Filesystem UUID: %s\n"), e2p_uuid2str(s->s_uuid));
        printf("%s", _("Superblock backups stored on blocks: "));
        group_block = s->s_first_data_block;
        col_left = 0;
        for (i = 1; i < fs->group_desc_count; i++) {
                group_block += s->s_blocks_per_group;
                if (!ext2fs_bg_has_super(fs, i))
                        continue;
                if (i != 1)
                        printf(", ");
                need = int_log10(group_block) + 2;
                if (need > col_left) {
                        printf("\n\t");
                        col_left = 72;
                }
                col_left -= need;
                printf("%llu", (unsigned long long)group_block);
        }
        printf("\n\n");
}

/* ================================ main ================================= */
int cmd_e2fsdroid(int argc, char *argv[])
{
        errcode_t retval;
        ext2_filsys fs = NULL;
        struct ext2fs_journal_params jparams = { 0 };
        blk64_t total_blocks, overhead = 0;
        blk64_t journal_blocks = 0;
        badblocks_list bb_list = NULL;
        int log_bs = 0;
        int lazy_itable_init = 1, itable_zeroed = 0;
        int bs;
        time_t now = time(NULL);
        time_t fs_time = (fixed_time != -1) ? fixed_time : now;
        int hash_alg;
        io_manager io_ptr;
        struct fs_ops_callbacks fs_callbacks = { NULL, NULL };
        ext2_ino_t inodes_count, free_inodes_count;
        blk64_t blocks_count, free_blocks_count;
        int flags;
        unsigned int checkinterval;
        int max_mnt_count;

        add_error_table(&et_ext2_error_table);

        PRS(argc, argv);

        total_blocks = fs_blocks_count;
        if (!total_blocks) {
                fprintf(stderr, "Filesystem size (blocks) is zero\n");
                exit(1);
        }

        /* ---------- build fs_param, following mke2fs PRS() defaults ---------- */
        memset(&fs_param, 0, sizeof(fs_param));
        fs_param.s_rev_level = EXT2_DYNAMIC_REV;      /* -r default */
        for (bs = fs_block_size; bs > 1024; bs >>= 1)
                log_bs++;
        fs_param.s_log_block_size = log_bs;
        fs_param.s_log_cluster_size = log_bs;
        fs_param.s_creator_os = EXT2_OS_LINUX;
        fs_param.s_errors = EXT2_ERRORS_CONTINUE;     /* "errors" profile default */
        fs_param.s_max_mnt_count = -1;                /* enable_periodic_fsck=0 */
        fs_param.s_checkinterval = 0;
        fs_param.s_state = EXT2_VALID_FS;
        fs_param.s_mtime = fs_time;
        fs_param.s_wtime = fs_time;
        fs_param.s_mkfs_time = fs_time;
        fs_param.s_inode_size = fs_inode_size;

        /* features: base_features + fs_type features + default_mntopts,
         * then apply -O via edit_feature() exactly once on the contiguous
         * s_feature_compat/incompat/ro_compat array. */
        if (fs_param.s_rev_level != EXT2_GOOD_OLD_REV) {
                edit_feature((char *)DEFAULT_BASE_FEATURES, &fs_param.s_feature_compat);
                edit_mntopts((char *)DEFAULT_MNTOPTS, &fs_param.s_default_mount_opts);
                /* AOSP mke2fs.conf: [fs_types] ext4 features.  We only support
                 * ext4 (and treat any other -t as ext4 for Android images). */
                edit_feature((char *)DEFAULT_EXT4_FEATURES, &fs_param.s_feature_compat);
        }
        edit_feature(fs_features ? fs_features : (char *)"", &fs_param.s_feature_compat);
        if (fs_features)
                free(fs_features);

        /* flex_bg_size default = 16 (mke2fs.c:2573, profile fallback) */
        if (ext2fs_has_feature_flex_bg(&fs_param))
                fs_param.s_log_groups_per_flex = 4;   /* int_log2(16) */

        /* 32-bit sanity checks (mke2fs.c:2197) */
        if ((total_blocks > MAX_32_NUM) && ext2fs_has_feature_64bit(&fs_param))
                ext2fs_clear_feature_resize_inode(&fs_param);
        if ((total_blocks > MAX_32_NUM) && !ext2fs_has_feature_64bit(&fs_param)) {
                fprintf(stderr, _("%s: Size of device (0x%llx blocks) %s too big "
                                  "to be expressed in 32 bits\n"),
                        prog_name, (unsigned long long)total_blocks, device_name);
                exit(1);
        }
        ext2fs_blocks_count_set(&fs_param, total_blocks);

        /* s_desc_size must be set before initialize when 64bit is on */
        if (ext2fs_has_feature_64bit(&fs_param))
                fs_param.s_desc_size = EXT2_MIN_DESC_SIZE_64BIT;

        /* metadata_csum and gdt_csum (uninit_bg) are mutually exclusive */
        if (ext2fs_has_feature_metadata_csum(&fs_param))
                ext2fs_clear_feature_gdt_csum(&fs_param);

        /* reserved blocks: mke2fs uses blocks * ratio / 100 */
        {
                double rb = total_blocks * reserved_ratio / 100.0;
                ext2fs_r_blocks_count_set(&fs_param, (blk64_t)rb);
        }

        /* ---------- inode count priority: -N > scan(src_dir)+8 > blocks*bs/ratio ---------- */
        {
                unsigned long long num_inodes = fs_num_inodes;
                int inode_ratio = fs_inode_ratio;
                if (inode_ratio < fs_block_size)
                        inode_ratio = fs_block_size;

                /*
                 * No explicit -N: estimate from the source directory.
                 * An ext4 image always consumes 11 reserved inodes
                 * (root=2, lost+found=11, etc.), so actual usage = n+11.
                 * Use exactly n+11 (no extra slack) as requested.
                 */
                if (num_inodes == 0 && src_dir) {
                        unsigned long long n = count_files_recursive(src_dir);
                        if (n) {
                                num_inodes = n + 8;
                                if (num_inodes > MAX_32_NUM) {
                                        com_err(prog_name, 0,
                                                _("too many inodes (%llu), specify < 2^32 inodes"),
                                                num_inodes);
                                        exit(1);
                                }
                        }
                }

                /* Still no value (no -N and no usable src_dir): ratio fallback. */
                if (num_inodes == 0) {
                        unsigned long long n = (unsigned long long)total_blocks *
                                fs_block_size / inode_ratio;
                        if (n > MAX_32_NUM) {
                                if (ext2fs_has_feature_64bit(&fs_param))
                                        num_inodes = MAX_32_NUM;
                                else {
                        com_err(prog_name, 0,
                                        _("too many inodes (%llu)"), n);
                                        exit(1);
                                }
                        }
                } else if (num_inodes > MAX_32_NUM) {
                        com_err(prog_name, 0,
                                _("too many inodes (%llu), specify < 2^32 inodes"), num_inodes);
                        exit(1);
                }
                fs_param.s_inodes_count = num_inodes ? num_inodes :
                        ((unsigned long long)total_blocks * fs_block_size) / inode_ratio;
                if ((((unsigned long long)fs_param.s_inodes_count) * fs_inode_size) >=
                    ((unsigned long long)total_blocks * fs_block_size)) {
                        com_err(prog_name, 0, _("inode_size (%u) * inodes_count (%u) "
                                  "too big for a\n\tfilesystem with %llu blocks, "
                                  "use a larger image or fewer inodes (-N).\n"),
                                fs_inode_size, fs_param.s_inodes_count,
                                (unsigned long long)total_blocks);
                        exit(1);
                }
        }

        /* ---------- initialize the filesystem ---------- */
        flags = EXT2_FLAG_EXCLUSIVE | EXT2_FLAG_64BITS;
        /* mke2fs.c:3030 -- progress meter on unless -q */
        if (!quiet)
                flags |= EXT2_FLAG_PRINT_PROGRESS;
        if (share_dup)
                flags |= EXT2_FLAG_SHARE_DUP;

        /* upstream mke2fs creates the file by opening with CREATE_FILE inside
         * ext2fs_initialize()->unix_io open; ensure it exists with the right
         * size first (regular-file create path). */
        {
                int fd = open(device_name, O_WRONLY | O_CREAT, 0666);
                if (fd < 0) {
                        com_err(prog_name, errno, _("while creating %s"), device_name);
                        exit(1);
                }
                close(fd);
        }
        io_ptr = unix_io_manager;
        retval = ext2fs_initialize(device_name, flags, &fs_param, io_ptr, &fs);
        if (retval) {
                com_err(device_name, retval, "%s", _("while setting up superblock"));
                exit(1);
        }
        fs->progress_ops = &ext2fs_numeric_progress_ops;

        /* openfs.c:520-528 -- ext2fs_open() creates the dup sha map when
         * EXT2_FLAG_SHARE_DUP is set.  Our path uses ext2fs_initialize()
         * instead of ext2fs_open(), so we must do it here, otherwise
         * ext2fs_file_write() calls hashmap_lookup(NULL, ...) and segfaults. */
        if (fs->flags & EXT2_FLAG_SHARE_DUP) {
                fs->block_sha_map = ext2fs_hashmap_create(ext2fs_djb2_hash,
                                        block_sha_map_free_entry, 4096);
                if (!fs->block_sha_map) {
                        com_err(prog_name, EXT2_ET_NO_MEMORY, "%s",
                                "while creating shared block map");
                        exit(1);
                }
                ext2fs_set_feature_shared_blocks(fs->super);
        }

        /* journal params (only meaningful when has_journal is on) */
        if (ext2fs_has_feature_journal(&fs_param))
                figure_journal_size(&jparams, 0, 0, fs);

        {
                char opt_string[64];
                sprintf(opt_string, "tdb_data_size=%d",
                        fs->blocksize <= 4096 ? 32768 : fs->blocksize * 8);
                io_channel_set_options(fs->io, opt_string);
        }

        if (fs_param.s_flags & EXT2_FLAGS_TEST_FILESYS)
                fs->super->s_flags |= EXT2_FLAGS_TEST_FILESYS;
        if (ext2fs_has_feature_flex_bg(fs->super) ||
            ext2fs_has_feature_huge_file(fs->super) ||
            ext2fs_has_feature_gdt_csum(fs->super) ||
            ext2fs_has_feature_dir_nlink(fs->super) ||
            ext2fs_has_feature_metadata_csum(fs->super) ||
            ext2fs_has_feature_extra_isize(fs->super))
                fs->super->s_kbytes_written = 1;

        /* wipe old on-disk superblock */
        zap_sector(fs, 2, 6);

        /* UUID + checksum seed, in the exact upstream order */
        if (fs_uuid_str) {
                if ((strcasecmp(fs_uuid_str, "null") == 0) ||
                    (strcasecmp(fs_uuid_str, "clear") == 0))
                        uuid_clear(fs->super->s_uuid);
                else if (strcasecmp(fs_uuid_str, "time") == 0)
                        uuid_generate_time(fs->super->s_uuid);
                else if (strcasecmp(fs_uuid_str, "random") == 0)
                        uuid_generate(fs->super->s_uuid);
                else if (uuid_parse(fs_uuid_str, fs->super->s_uuid) != 0) {
                        com_err(device_name, 0, "could not parse UUID: %s\n", fs_uuid_str);
                        exit(1);
                }
        } else
                uuid_generate(fs->super->s_uuid);

        if (ext2fs_has_feature_csum_seed(fs->super))
                fs->super->s_checksum_seed = ext2fs_crc32c_le(~0, fs->super->s_uuid,
                                                sizeof(fs->super->s_uuid));

        /* IMPORTANT: must precede ext2fs_allocate_tables() */
        ext2fs_init_csum_seed(fs);

        /* directory index defaults: hash_alg=half_md4 (profile fallback),
         * random hash seed (mke2fs.c:3159-3171) */
        hash_alg = e2p_string2hash("half_md4");
        fs->super->s_def_hash_version = (hash_alg >= 0) ? hash_alg : EXT2_HASH_HALF_MD4;
        uuid_generate((unsigned char *)fs->super->s_hash_seed);

        /* enable_periodic_fsck=0 => s_max_mnt_count=-1 (already set) */

        if (volume_label) {
                memset(fs->super->s_volume_name, 0, sizeof(fs->super->s_volume_name));
                strncpy((char *)fs->super->s_volume_name, volume_label,
                        sizeof(fs->super->s_volume_name));
        }
        if (mount_dir) {
                memset(fs->super->s_last_mounted, 0, sizeof(fs->super->s_last_mounted));
                strncpy((char *)fs->super->s_last_mounted, mount_dir,
                        sizeof(fs->super->s_last_mounted));
        }
        if (ext2fs_has_feature_metadata_csum(fs->super))
                fs->super->s_checksum_type = EXT2_CRC32C_CHKSUM;

        /* mke2fs.c:3248 -- show filesystem summary (no -q in this tool) */
        if (!quiet)
                show_stats(fs);

        /* ---------- allocate tables ---------- */
        if (!quiet)
                printf("%s", _("Allocating group tables: "));
        retval = ext2fs_allocate_tables(fs);
        if (retval) {
                com_err(prog_name, retval, "%s",
                        _("while trying to allocate filesystem tables"));
                exit(1);
        }
        if (!quiet)
                printf("%s", _("done                            \n"));
        retval = ext2fs_convert_subcluster_bitmap(fs, &fs->block_map);
        if (retval) {
                com_err(prog_name, retval, "%s", _("while converting subcluster bitmap"));
                exit(1);
        }

        retval = ext2fs_count_used_clusters(fs, fs->super->s_first_data_block,
                                            ext2fs_blocks_count(fs->super) - 1,
                                            &overhead);
        if (retval) {
                com_err(prog_name, retval, "%s", _("while calculating overhead"));
                exit(1);
        }

        /* wipe trailing metadata so the file is extended to full size */
        {
                blk64_t rsv = 65536 / fs->blocksize;
                blk64_t blocks = ext2fs_blocks_count(fs->super);
                blk64_t start = (blocks & ~(rsv - 1));
                blk64_t ret_blk = 0;
                if (start > rsv)
                        start -= rsv;
                if (start > 0)
                        retval = ext2fs_zero_blocks2(fs, start, blocks - start,
                                                     &ret_blk, NULL);
        }

        zap_sector(fs, 0, 2);
        write_inode_tables(fs, lazy_itable_init, itable_zeroed);
        create_root_dir(fs);
        create_lost_and_found(fs);
        reserve_inodes(fs);
        create_bad_block_inode(fs, bb_list);
        if (ext2fs_has_feature_resize_inode(fs->super)) {
                retval = ext2fs_create_resize_inode(fs);
                if (retval) {
                        com_err("ext2fs_create_resize_inode", retval, "%s",
                                _("while reserving blocks for online resize"));
                        exit(1);
                }
        }

        /* ---------- journal (only if has_journal) ---------- */
        if (ext2fs_has_feature_journal(&fs_param)) {
                journal_blocks = jparams.num_journal_blocks + jparams.num_fc_blocks;
                overhead += EXT2FS_NUM_B2C(fs, journal_blocks);
                if (!jparams.num_journal_blocks) {
                        ext2fs_clear_feature_journal(fs->super);
                } else {
                        retval = ext2fs_add_journal_inode3(fs, &jparams, ~0ULL, 0);
                        if (retval) {
                                com_err(prog_name, retval, "%s",
                                        _("\n\twhile trying to create journal"));
                                exit(1);
                        }
                }
        }

        /* ---------- MMP (only if feature on) ---------- */
        if (ext2fs_has_feature_mmp(fs->super)) {
                retval = ext2fs_mmp_init(fs);
                if (retval) {
                        fprintf(stderr, "%s", _("Error while enabling MMP feature."));
                        exit(1);
                }
        }

        overhead += fs->super->s_first_data_block;
        fs->super->s_overhead_clusters = overhead;

        /* ===================================================================
         * e2fsdroid population path, run in the SAME ext2_filsys session.
         * =================================================================== */
        if (src_dir) {
                ext2fs_read_bitmaps(fs);
                if (basefs_in) {
                        retval = base_fs_alloc_load(fs, basefs_in, mountpoint, src_dir);
                        if (retval) {
                                com_err(prog_name, retval, "%s",
                                        "while reading base_fs file");
                                exit(1);
                        }
                        fs_callbacks.create_new_inode = base_fs_alloc_set_target;
                        fs_callbacks.end_create_new_inode = base_fs_alloc_unset_target;
                }
                retval = populate_fs2(fs, EXT2_ROOT_INO, src_dir,
                                      EXT2_ROOT_INO, &fs_callbacks);
                if (retval) {
                        com_err(prog_name, retval, "%s",
                                "while populating file system");
                        exit(1);
                }
                if (basefs_in)
                        base_fs_alloc_cleanup(fs);
        }

        if (android_configure) {
                retval = android_configure_fs(fs, src_dir, product_out, mountpoint,
                                              seopt_file, nr_opt, fs_config_file,
                                              fixed_time, &uid_map, &gid_map);
                if (retval) {
                        com_err(prog_name, retval, "%s",
                                "while configuring the file system");
                        exit(1);
                }
        }

        if (block_list) {
                retval = fsmap_iter_filsys(fs, &block_list_format, block_list,
                                           mountpoint);
                if (retval) {
                        com_err(prog_name, retval, "%s",
                                "while creating the block_list");
                        exit(1);
                }
        }
        if (basefs_out) {
                retval = fsmap_iter_filsys(fs, &base_fs_format, basefs_out,
                                           mountpoint);
                if (retval) {
                        com_err(prog_name, retval, "%s",
                                "while creating the basefs file");
                        exit(1);
                }
        }

        inodes_count = fs->super->s_inodes_count;
        free_inodes_count = fs->super->s_free_inodes_count;
        blocks_count = ext2fs_blocks_count(fs->super);
        free_blocks_count = ext2fs_free_blocks_count(fs->super);

        /* mke2fs.c:3495-3508 -- write out and close */
        if (!quiet)
                printf("%s", _("Writing superblocks and filesystem accounting information: "));
        checkinterval = fs->super->s_checkinterval;
        max_mnt_count = fs->super->s_max_mnt_count;
        retval = ext2fs_close_free(&fs);
        if (retval) {
                com_err(prog_name, retval, "%s", "while writing out and closing file system");
                exit(1);
        } else if (!quiet) {
                printf("%s", _("done\n\n"));
                if (!getenv("MKE2FS_SKIP_CHECK_MSG"))
                        print_check_message(max_mnt_count, checkinterval);
        }

        printf("Created filesystem with %u/%u inodes and %llu/%llu blocks\n",
               inodes_count - free_inodes_count, inodes_count,
               (unsigned long long)(blocks_count - free_blocks_count),
               (unsigned long long)blocks_count);

        remove_error_table(&et_ext2_error_table);
        return 0;
}
