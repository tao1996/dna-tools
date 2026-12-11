// SPDX-License-Identifier: GPL-2.0+
/*
 * extract_erofs.c --- extract an EROFS image.
 *
 * Extracts the contents of an EROFS image into <outdir>/<image_basename>/
 * while producing Android-style metadata files under <outdir>/config/:
 *
 *     <image_basename>_fs_config      (uid, gid and mode for every inode)
 *     <image_basename>_file_contexts  (SELinux labels from security.selinux)
 *
 * Public entry point:  erofs_extract(image, outdir)
 *
 * Copyright 2021 Google LLC
 * Author: Daeho Jeong <daehojeong@google.com>
 * Adapted for the extract dispatcher, 2026.
 */
#include "extract_common.h"

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include "erofs/print.h"
#include "erofs/compress.h"
#include "erofs/decompress.h"
#include "erofs/dir.h"
#include "erofs/xattr.h"
#include "../lib/compressor.h"

static int erofsfsck_check_inode(erofs_nid_t pnid, erofs_nid_t nid);

struct erofsfsck_cfg {
	char *extract_path;
	size_t extract_pos;
	char *cfg_dir;
	char *cfg_path;
	size_t cfg_pos;
	char *mount_point;
	FILE *fs_config_fp;
	FILE *file_contexts_fp;
	mode_t umask;
	bool superuser;
	bool corrupted;
	bool preserve_owner;
	bool preserve_perms;
};
static struct erofsfsck_cfg fsckcfg;

#define NR_HARDLINK_HASHTABLE	16384

#ifndef XATTR_NAME_SELINUX
#define XATTR_NAME_SELINUX	"security.selinux"
#endif

#ifndef XATTR_NAME_CAPABILITY
#define XATTR_NAME_CAPABILITY	"security.capability"
#endif

#define EROFSFS_LOST_FOUND	"/lost+found"

struct erofsfsck_hardlink_entry {
	struct list_head list;
	erofs_nid_t nid;
	char *path;
};

static struct list_head erofsfsck_link_hashtable[NR_HARDLINK_HASHTABLE];

/* ===================================================================== */
/* kernel-side helpers (unchanged)                                       */
/* ===================================================================== */

static void erofsfsck_set_attributes(struct erofs_inode *inode, char *path)
{
	int ret;

	/* don't apply attributes when fsck is used without extraction */
	if (!fsckcfg.extract_path)
		return;

#ifdef HAVE_UTIMENSAT
	if (utimensat(AT_FDCWD, path, (struct timespec []) {
				[0] = { .tv_sec = inode->i_mtime,
					.tv_nsec = inode->i_mtime_nsec },
				[1] = { .tv_sec = inode->i_mtime,
					.tv_nsec = inode->i_mtime_nsec },
			}, AT_SYMLINK_NOFOLLOW) < 0)
#else
	if (utime(path, &((struct utimbuf){.actime = inode->i_mtime,
					   .modtime = inode->i_mtime})) < 0)
#endif
		erofs_warn("failed to set times: %s", path);

	if (!S_ISLNK(inode->i_mode)) {
		if (fsckcfg.preserve_perms)
			ret = chmod(path, inode->i_mode);
		else
			ret = chmod(path, inode->i_mode & ~fsckcfg.umask);
		if (ret < 0)
			erofs_warn("failed to set permissions: %s", path);
	}

	if (fsckcfg.preserve_owner) {
		ret = lchown(path, inode->i_uid, inode->i_gid);
		if (ret < 0)
			erofs_warn("failed to change ownership: %s", path);
	}
}

static int erofs_check_sb_chksum(void)
{
#ifndef FUZZING
	u8 buf[EROFS_MAX_BLOCK_SIZE];
	u32 crc;
	struct erofs_super_block *sb;
	int ret;

	ret = erofs_blk_read(&g_sbi, 0, buf, 0, 1);
	if (ret) {
		erofs_err("failed to read superblock to check checksum: %d",
			  ret);
		return -1;
	}

	sb = (struct erofs_super_block *)(buf + EROFS_SUPER_OFFSET);
	sb->checksum = 0;

	crc = erofs_crc32c(~0, (u8 *)sb,
			   erofs_blksiz(&g_sbi) - EROFS_SUPER_OFFSET);
	if (crc != g_sbi.checksum) {
		erofs_err("superblock chksum doesn't match: saved(%08xh) calculated(%08xh)",
			  g_sbi.checksum, crc);
		fsckcfg.corrupted = true;
		return -1;
	}
#endif
	return 0;
}

static int erofs_verify_inode_data(struct erofs_inode *inode, int outfd)
{
	struct erofs_map_blocks map = {
		.index = UINT_MAX,
	};
	int ret = 0;
	bool compressed;
	erofs_off_t pos = 0;
	unsigned int raw_size = 0, buffer_size = 0;
	char *raw = NULL, *buffer = NULL;

	erofs_dbg("verify data chunk of nid(%llu): type(%d)",
		  inode->nid | 0ULL, inode->datalayout);

	switch (inode->datalayout) {
	case EROFS_INODE_FLAT_PLAIN:
	case EROFS_INODE_FLAT_INLINE:
	case EROFS_INODE_CHUNK_BASED:
		compressed = false;
		break;
	case EROFS_INODE_COMPRESSED_FULL:
	case EROFS_INODE_COMPRESSED_COMPACT:
		compressed = true;
		break;
	default:
		erofs_err("unknown datalayout");
		return -EINVAL;
	}

	while (pos < inode->i_size) {
		unsigned int alloc_rawsize;

		map.m_la = pos;
		if (compressed)
			ret = z_erofs_map_blocks_iter(inode, &map,
					EROFS_GET_BLOCKS_FIEMAP);
		else
			ret = erofs_map_blocks(inode, &map,
					EROFS_GET_BLOCKS_FIEMAP);
		if (ret)
			goto out;

		if (!compressed && map.m_llen != map.m_plen) {
			erofs_err("broken chunk length m_la %" PRIu64 " m_llen %" PRIu64 " m_plen %" PRIu64,
				  map.m_la, map.m_llen, map.m_plen);
			ret = -EFSCORRUPTED;
			goto out;
		}

		/* the last lcluster can be divided into 3 parts */
		if (map.m_la + map.m_llen > inode->i_size)
			map.m_llen = inode->i_size - map.m_la;

		pos += map.m_llen;

		if (map.m_la >= inode->i_size)
			continue;

		if (outfd >= 0 && !(map.m_flags & EROFS_MAP_MAPPED)) {
			ret = lseek(outfd, map.m_llen, SEEK_CUR);
			if (ret < 0) {
				ret = -errno;
				goto out;
			}
			continue;
		}

		if (map.m_plen > Z_EROFS_PCLUSTER_MAX_SIZE) {
			if (compressed) {
				erofs_err("invalid pcluster size %" PRIu64 " @ offset %" PRIu64 " of nid %" PRIu64,
					  map.m_plen, map.m_la,
					  inode->nid | 0ULL);
				ret = -EFSCORRUPTED;
				goto out;
			}
			alloc_rawsize = Z_EROFS_PCLUSTER_MAX_SIZE;
		} else {
			alloc_rawsize = map.m_plen;
		}

		if (alloc_rawsize > raw_size) {
			char *newraw = realloc(raw, alloc_rawsize);

			if (!newraw) {
				ret = -ENOMEM;
				goto out;
			}
			raw = newraw;
			raw_size = alloc_rawsize;
		}

		if (compressed) {
			if (map.m_llen > buffer_size) {
				char *newbuffer;

				buffer_size = map.m_llen;
				newbuffer = realloc(buffer, buffer_size);
				if (!newbuffer) {
					ret = -ENOMEM;
					goto out;
				}
				buffer = newbuffer;
			}
			ret = z_erofs_read_one_data(inode, &map, raw, buffer,
						    0, map.m_llen, false);
			if (ret)
				goto out;

			if (outfd >= 0 && write(outfd, buffer, map.m_llen) < 0)
				goto fail_eio;
		} else {
			u64 p = 0;

			do {
				u64 count = min_t(u64, alloc_rawsize,
						  map.m_llen);

				ret = erofs_read_one_data(inode, &map, raw,
							  p, count);
				if (ret)
					goto out;

				if (outfd >= 0 && write(outfd, raw, count) < 0)
					goto fail_eio;
				map.m_llen -= count;
				p += count;
			} while (map.m_llen);
		}
	}

out:
	if (raw)
		free(raw);
	if (buffer)
		free(buffer);
	return ret < 0 ? ret : 0;

fail_eio:
	erofs_err("I/O error occurred when verifying data chunk @ nid %llu",
		  inode->nid | 0ULL);
	ret = -EIO;
	goto out;
}

static inline int erofs_extract_dir(struct erofs_inode *inode)
{
	int ret;

	erofs_dbg("create directory %s", fsckcfg.extract_path);

	/* verify data chunk layout */
	ret = erofs_verify_inode_data(inode, -1);
	if (ret)
		return ret;

	/*
	 * Make directory with default user rwx permissions rather than
	 * the permissions from the filesystem, as these may not have
	 * write/execute permission.  These are fixed up later in
	 * erofsfsck_set_attributes().
	 */
	if (mkdir(fsckcfg.extract_path, 0700) < 0) {
		struct stat st;

		if (errno != EEXIST) {
			erofs_err("failed to create directory: %s (%s)",
				  fsckcfg.extract_path, strerror(errno));
			return -errno;
		}

		if (lstat(fsckcfg.extract_path, &st) ||
		    !S_ISDIR(st.st_mode)) {
			erofs_err("path is not a directory: %s",
				  fsckcfg.extract_path);
			return -ENOTDIR;
		}

		/*
		 * Try to change permissions of existing directory so
		 * that we can write to it
		 */
		if (chmod(fsckcfg.extract_path, 0700) < 0) {
			erofs_err("failed to set permissions: %s (%s)",
				  fsckcfg.extract_path, strerror(errno));
			return -errno;
		}
	}
	return 0;
}

static char *erofsfsck_hardlink_find(erofs_nid_t nid)
{
	struct list_head *head =
			&erofsfsck_link_hashtable[nid % NR_HARDLINK_HASHTABLE];
	struct erofsfsck_hardlink_entry *entry;

	list_for_each_entry(entry, head, list)
		if (entry->nid == nid)
			return entry->path;
	return NULL;
}

static int erofsfsck_hardlink_insert(erofs_nid_t nid, const char *path)
{
	struct erofsfsck_hardlink_entry *entry;

	entry = malloc(sizeof(*entry));
	if (!entry)
		return -ENOMEM;

	entry->nid = nid;
	entry->path = strdup(path);
	if (!entry->path) {
		free(entry);
		return -ENOMEM;
	}

	list_add_tail(&entry->list,
		      &erofsfsck_link_hashtable[nid % NR_HARDLINK_HASHTABLE]);
	return 0;
}

static void erofsfsck_hardlink_init(void)
{
	unsigned int i;

	for (i = 0; i < NR_HARDLINK_HASHTABLE; ++i)
		init_list_head(&erofsfsck_link_hashtable[i]);
}

static void erofsfsck_hardlink_exit(void)
{
	struct erofsfsck_hardlink_entry *entry, *n;
	struct list_head *head;
	unsigned int i;

	for (i = 0; i < NR_HARDLINK_HASHTABLE; ++i) {
		head = &erofsfsck_link_hashtable[i];

		list_for_each_entry_safe(entry, n, head, list) {
			if (entry->path)
				free(entry->path);
			free(entry);
		}
	}
}

static inline int erofs_extract_file(struct erofs_inode *inode)
{
	int ret, fd;

	erofs_dbg("extract file to path: %s", fsckcfg.extract_path);

	fd = open(fsckcfg.extract_path,
		  O_WRONLY | O_CREAT | O_NOFOLLOW | O_EXCL, 0700);
	if (fd < 0) {
		erofs_err("failed to open: %s (%s)", fsckcfg.extract_path,
			  strerror(errno));
		return -errno;
	}

	/* verify data chunk layout */
	ret = erofs_verify_inode_data(inode, fd);
	close(fd);
	return ret;
}

static inline int erofs_extract_symlink(struct erofs_inode *inode)
{
	int ret;
	char *buf = NULL;

	erofs_dbg("extract symlink to path: %s", fsckcfg.extract_path);

	/* verify data chunk layout */
	ret = erofs_verify_inode_data(inode, -1);
	if (ret)
		return ret;

	buf = malloc(inode->i_size + 1);
	if (!buf) {
		ret = -ENOMEM;
		goto out;
	}

	ret = erofs_pread(inode, buf, inode->i_size, 0);
	if (ret) {
		erofs_err("I/O error occurred when reading symlink @ nid %llu: %d",
			  inode->nid | 0ULL, ret);
		goto out;
	}

	buf[inode->i_size] = '\0';
	if (symlink(buf, fsckcfg.extract_path) < 0) {
		erofs_err("failed to create symlink: %s",
			  fsckcfg.extract_path);
		ret = -errno;
	}
out:
	if (buf)
		free(buf);
	return ret;
}

static int erofs_extract_special(struct erofs_inode *inode)
{
	int ret;

	erofs_dbg("extract special to path: %s", fsckcfg.extract_path);

	/* verify data chunk layout */
	ret = erofs_verify_inode_data(inode, -1);
	if (ret)
		return ret;

	if (mknod(fsckcfg.extract_path, inode->i_mode,
		  inode->u.i_rdev) < 0) {
		if (errno == EEXIST || fsckcfg.superuser) {
			erofs_err("failed to create special file: %s",
				  fsckcfg.extract_path);
			ret = -errno;
		} else {
			erofs_warn("failed to create special file: %s, skipped",
				   fsckcfg.extract_path);
			ret = -ECANCELED;
		}
	}
	return ret;
}

/* ===================================================================== */
/* capability: local-only wrapper around public helper                  */
/* ===================================================================== */

static uint64_t erofsfsck_get_capability(struct erofs_inode *inode)
{
	char buf[32];
	int len;

	len = erofs_getxattr(inode, XATTR_NAME_CAPABILITY, buf, sizeof(buf));
	if (len <= 0)
		return 0;
	return extract_parse_capability((const unsigned char *)buf, len);
}

/* ===================================================================== */
/* metadata dump                                                         */
/* ===================================================================== */

static int erofsfsck_dump_config(struct erofs_inode *inode)
{
	char label[128];
	char cap_buf[32] = "";
	/* Worst case: every byte of cfg_path becomes 2 bytes. */
	char esc_path[2 * PATH_MAX + 1];
	uint64_t capabilities;
	bool is_root = fsckcfg.cfg_pos == 0;
	bool is_lost_found = !strcmp(fsckcfg.cfg_path, EROFSFS_LOST_FOUND);
	const char *mnt = fsckcfg.mount_point;

	capabilities = erofsfsck_get_capability(inode);
	if (capabilities)
		snprintf(cap_buf, sizeof(cap_buf),
			 " capabilities=0x%" PRIX64, capabilities);

	if (fsckcfg.fs_config_fp) {
		if (is_root) {
			fprintf(fsckcfg.fs_config_fp, "/ %u %u %04o%s\n",
				inode->i_uid, inode->i_gid,
				inode->i_mode & 0777, cap_buf);
			fprintf(fsckcfg.fs_config_fp, "%s/ %u %u %04o%s\n",
				mnt, inode->i_uid, inode->i_gid,
				inode->i_mode & 0777, cap_buf);
			fprintf(fsckcfg.fs_config_fp,
				"%s" EROFSFS_LOST_FOUND " 0 0 0755\n", mnt);
		} else if (!is_lost_found) {
			fprintf(fsckcfg.fs_config_fp, "%s%s %u %u %04o%s\n",
				mnt, fsckcfg.cfg_path, inode->i_uid,
				inode->i_gid, inode->i_mode & 0777, cap_buf);
		}
	}

	if (fsckcfg.file_contexts_fp) {
		int len = erofs_getxattr(inode, XATTR_NAME_SELINUX, label,
					 sizeof(label) - 1);

		if (len > 0) {
			label[len] = '\0';
			if (is_root) {
				fprintf(fsckcfg.file_contexts_fp, "/ %s\n",
					label);
				fprintf(fsckcfg.file_contexts_fp, "/%s %s\n",
					mnt, label);
				fprintf(fsckcfg.file_contexts_fp, "/%s/ %s\n",
					mnt, label);
				fprintf(fsckcfg.file_contexts_fp,
					"/%s/lost\\+found %s\n", mnt, label);
			} else if (!is_lost_found) {
				extract_escape_context_path(esc_path,
					fsckcfg.cfg_path);
				fprintf(fsckcfg.file_contexts_fp,
					"/%s%s %s\n",
					mnt, esc_path, label);
			}
		}
	}
	return 0;
}

/* ===================================================================== */
/* config dump init / exit                                               */
/* ===================================================================== */

static int erofsfsck_init_config_dump(const char *abs_outdir)
{
	char buf[2 * PATH_MAX + 64];
	char *img_base;
	size_t n;

	img_base = extract_derive_img_basename(cfg.c_img_path);
	if (!img_base) {
		erofs_err("failed to derive image base name from %s",
			  cfg.c_img_path);
		return -EINVAL;
	}
	if (!img_base[0]) {
		free(img_base);
		erofs_err("failed to derive a valid base name from image path");
		return -EINVAL;
	}

	fsckcfg.mount_point = strdup(img_base);
	if (!fsckcfg.mount_point) {
		free(img_base);
		return -ENOMEM;
	}

	/* <outdir> itself may be multi-level; create it first. */
	if (extract_mkdirs(abs_outdir) < 0) {
		erofs_err("failed to create directory %s: %s",
			  abs_outdir, strerror(errno));
		free(img_base);
		return -errno;
	}

	/* <outdir>/config */
	if (snprintf(buf, sizeof(buf), "%s/config", abs_outdir) >=
	    (int)sizeof(buf)) {
		free(img_base);
		return -ENAMETOOLONG;
	}
	if (extract_mkdirs(buf) < 0) {
		erofs_err("failed to create directory %s: %s",
			  buf, strerror(errno));
		free(img_base);
		return -errno;
	}

	/* <outdir>/config/<img_base>_fs_config */
	if (snprintf(buf, sizeof(buf), "%s/config/%s_fs_config",
		     abs_outdir, img_base) >= (int)sizeof(buf)) {
		free(img_base);
		return -ENAMETOOLONG;
	}
	fsckcfg.fs_config_fp = fopen(buf, "w");
	if (!fsckcfg.fs_config_fp) {
		free(img_base);
		return -errno;
	}

	/* <outdir>/config/<img_base>_file_contexts */
	if (snprintf(buf, sizeof(buf), "%s/config/%s_file_contexts",
		     abs_outdir, img_base) >= (int)sizeof(buf)) {
		free(img_base);
		return -ENAMETOOLONG;
	}
	fsckcfg.file_contexts_fp = fopen(buf, "w");
	if (!fsckcfg.file_contexts_fp) {
		free(img_base);
		return -errno;
	}

	fsckcfg.cfg_path = malloc(PATH_MAX);
	if (!fsckcfg.cfg_path) {
		free(img_base);
		return -ENOMEM;
	}
	strcpy(fsckcfg.cfg_path, "/");
	fsckcfg.cfg_pos = 0;

	/* <outdir>/<img_base> */
	n = strlen(abs_outdir) + 1 + strlen(img_base);
	if (n >= PATH_MAX) {
		erofs_err("target directory name too long!");
		free(img_base);
		return -ENAMETOOLONG;
	}
	fsckcfg.extract_path = malloc(PATH_MAX);
	if (!fsckcfg.extract_path) {
		free(img_base);
		return -ENOMEM;
	}
	if (snprintf(buf, sizeof(buf), "%s/%s",
		     abs_outdir, img_base) >= (int)sizeof(buf)) {
		free(img_base);
		return -ENAMETOOLONG;
	}
	memcpy(fsckcfg.extract_path, buf, n + 1);
	fsckcfg.extract_pos = n;

	free(img_base);
	return 0;
}

static void erofsfsck_exit_config_dump(void)
{
	if (fsckcfg.fs_config_fp) {
		fclose(fsckcfg.fs_config_fp);
		fsckcfg.fs_config_fp = NULL;
	}
	if (fsckcfg.file_contexts_fp) {
		fclose(fsckcfg.file_contexts_fp);
		fsckcfg.file_contexts_fp = NULL;
	}
	free(fsckcfg.cfg_path);
	fsckcfg.cfg_path = NULL;
	free(fsckcfg.mount_point);
	fsckcfg.mount_point = NULL;
	free(fsckcfg.extract_path);
	fsckcfg.extract_path = NULL;
	/* cfg_dir is strdup'd by the caller, not here */
}

/* ===================================================================== */
/* traversal                                                             */
/* ===================================================================== */

static int erofsfsck_dirent_iter(struct erofs_dir_context *ctx)
{
	int ret;
	size_t prev_pos, curr_pos;
	size_t cfg_prev_pos, cfg_curr_pos;

	if (ctx->dot_dotdot)
		return 0;

	prev_pos = fsckcfg.extract_pos;
	curr_pos = prev_pos;
	cfg_prev_pos = fsckcfg.cfg_pos;
	cfg_curr_pos = cfg_prev_pos;

	/*
	 * Both buffers are PATH_MAX bytes and we write
	 * '/' + name + '\0' on top of the current prefix.
	 */
	if (prev_pos + ctx->de_namelen + 1 >= PATH_MAX ||
	    cfg_prev_pos + ctx->de_namelen + 1 >= PATH_MAX) {
		erofs_err("unable to fsck since the path is too long (%llu)",
			  (curr_pos + ctx->de_namelen) | 0ULL);
		return -EOPNOTSUPP;
	}

	if (fsckcfg.extract_path) {
		fsckcfg.extract_path[curr_pos++] = '/';
		strncpy(fsckcfg.extract_path + curr_pos, ctx->dname,
			ctx->de_namelen);
		curr_pos += ctx->de_namelen;
		fsckcfg.extract_path[curr_pos] = '\0';
	} else {
		curr_pos += ctx->de_namelen;
	}

	if (fsckcfg.cfg_path) {
		fsckcfg.cfg_path[cfg_curr_pos++] = '/';
		strncpy(fsckcfg.cfg_path + cfg_curr_pos, ctx->dname,
			ctx->de_namelen);
		cfg_curr_pos += ctx->de_namelen;
		fsckcfg.cfg_path[cfg_curr_pos] = '\0';
	} else {
		cfg_curr_pos += ctx->de_namelen;
	}

	fsckcfg.extract_pos = curr_pos;
	fsckcfg.cfg_pos = cfg_curr_pos;
	ret = erofsfsck_check_inode(ctx->dir->nid, ctx->de_nid);

	if (fsckcfg.extract_path)
		fsckcfg.extract_path[prev_pos] = '\0';
	if (fsckcfg.cfg_path)
		fsckcfg.cfg_path[cfg_prev_pos] = '\0';
	fsckcfg.extract_pos = prev_pos;
	fsckcfg.cfg_pos = cfg_prev_pos;
	return ret;
}

static int erofsfsck_extract_inode(struct erofs_inode *inode)
{
	int ret;
	char *oldpath;

	if (!fsckcfg.extract_path) {
verify:
		/* verify data chunk layout */
		return erofs_verify_inode_data(inode, -1);
	}

	oldpath = erofsfsck_hardlink_find(inode->nid);
	if (oldpath) {
		if (link(oldpath, fsckcfg.extract_path) == -1) {
			erofs_err("failed to extract hard link: %s (%s)",
				  fsckcfg.extract_path, strerror(errno));
			return -errno;
		}
		return 0;
	}

	switch (inode->i_mode & S_IFMT) {
	case S_IFDIR:
		ret = erofs_extract_dir(inode);
		break;
	case S_IFREG:
		if (erofs_is_packed_inode(inode))
			goto verify;
		ret = erofs_extract_file(inode);
		break;
	case S_IFLNK:
		ret = erofs_extract_symlink(inode);
		break;
	case S_IFCHR:
	case S_IFBLK:
	case S_IFIFO:
	case S_IFSOCK:
		ret = erofs_extract_special(inode);
		break;
	default:
		/* TODO */
		goto verify;
	}
	if (ret && ret != -ECANCELED)
		return ret;

	/* record nid and old path for hardlink */
	if (inode->i_nlink > 1 && !S_ISDIR(inode->i_mode))
		ret = erofsfsck_hardlink_insert(inode->nid,
						fsckcfg.extract_path);
	return ret;
}

static int erofsfsck_check_inode(erofs_nid_t pnid, erofs_nid_t nid)
{
	int ret;
	struct erofs_inode inode;

	erofs_dbg("check inode: nid(%llu)", nid | 0ULL);

	inode.nid = nid;
	inode.sbi = &g_sbi;
	ret = erofs_read_inode_from_disk(&inode);
	if (ret) {
		if (ret == -EIO)
			erofs_err("I/O error occurred when reading nid(%llu)",
				  nid | 0ULL);
		goto out;
	}

	ret = erofsfsck_extract_inode(&inode);
	if (ret && ret != -ECANCELED)
		goto out;

	if ((fsckcfg.fs_config_fp || fsckcfg.file_contexts_fp) &&
	    !erofs_is_packed_inode(&inode))
		erofsfsck_dump_config(&inode);

	/* XXXX: the dir depth should be restricted in order to avoid loops */
	if (S_ISDIR(inode.i_mode)) {
		struct erofs_dir_context ctx = {
			.flags = EROFS_READDIR_VALID_PNID,
			.pnid = pnid,
			.dir = &inode,
			.cb = erofsfsck_dirent_iter,
		};

		ret = erofs_iterate_dir(&ctx, true);
	}

	if (!ret && !erofs_is_packed_inode(&inode))
		erofsfsck_set_attributes(&inode, fsckcfg.extract_path);

	if (ret == -ECANCELED)
		ret = 0;
out:
	if (ret && ret != -EIO)
		fsckcfg.corrupted = true;
	return ret;
}

/* ===================================================================== */
/* Entry point                                                           */
/* ===================================================================== */

int erofs_extract(const char *image, const char *outdir)
{
	char *abs_image  = NULL;
	char *abs_outdir = NULL;
	bool hardlink_inited = false;
	int err = 0;

	if (!image || !outdir)
		return 1;

	abs_image  = extract_absolute_path(image);
	abs_outdir = extract_absolute_path(outdir);
	if (!abs_image || !abs_outdir) {
		fprintf(stderr, "erofs_extract: cannot convert paths\n");
		err = 1;
		goto done;
	}

	memset(&fsckcfg, 0, sizeof(fsckcfg));
	fsckcfg.cfg_dir        = strdup(abs_outdir);
	fsckcfg.umask          = umask(0);
	fsckcfg.superuser      = geteuid() == 0;
	fsckcfg.preserve_owner = fsckcfg.superuser;
	fsckcfg.preserve_perms = fsckcfg.superuser;
	if (!fsckcfg.cfg_dir) {
		err = 1;
		goto done;
	}

	erofs_init_configure();

	cfg.c_img_path = strdup(abs_image);
	if (!cfg.c_img_path) {
		err = 1;
		goto fail_configure;
	}

	err = erofs_dev_open(&g_sbi, abs_image, O_RDONLY);
	if (err) {
		erofs_err("failed to open image file");
		goto fail_configure;
	}

	err = erofs_read_superblock(&g_sbi);
	if (err) {
		erofs_err("failed to read superblock");
		goto fail_dev_close;
	}

	if (erofs_sb_has_sb_chksum(&g_sbi) && erofs_check_sb_chksum()) {
		erofs_err("failed to verify superblock checksum");
		goto fail_put_super;
	}

	err = erofsfsck_init_config_dump(abs_outdir);
	if (err)
		goto fail_put_super;

	erofsfsck_hardlink_init();
	hardlink_inited = true;

	if (erofs_sb_has_fragments(&g_sbi) && g_sbi.packed_nid > 0) {
		err = erofsfsck_check_inode(g_sbi.packed_nid,
					    g_sbi.packed_nid);
		if (err) {
			erofs_err("failed to verify packed file");
			goto fail_config_dump;
		}
	}

	err = erofsfsck_check_inode(g_sbi.root_nid, g_sbi.root_nid);
	if (fsckcfg.corrupted) {
		erofs_err("Failed to extract filesystem");
		err = -EFSCORRUPTED;
	} else if (!err) {
		erofs_info("Extracted filesystem successfully");
	}

fail_config_dump:
	erofsfsck_exit_config_dump();
	if (hardlink_inited)
		erofsfsck_hardlink_exit();
fail_put_super:
	erofs_put_super(&g_sbi);
fail_dev_close:
	erofs_dev_close(&g_sbi);
fail_configure:
	erofs_blob_closeall(&g_sbi);
	erofs_exit_configure();
done:
	free(fsckcfg.cfg_dir);
	fsckcfg.cfg_dir = NULL;
	free(abs_image);
	free(abs_outdir);
	return err ? 1 : 0;
}