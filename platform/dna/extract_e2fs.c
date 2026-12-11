/*
 * extract_ext4.c --- extract an ext2/ext3/ext4 filesystem image.
 *
 * Extracts every regular file, directory and symbolic link into
 * <outdir>/<image_basename>/ while producing Android-style metadata files
 * under <outdir>/config/:
 *
 *     <image_basename>_fs_config      (uid, gid and mode for every inode)
 *     <image_basename>_file_contexts  (SELinux labels from security.selinux)
 *
 * Public entry point:  e2fs_extract(image, outdir)
 *
 * Copyright (C) 2026  The Android Open Source Project.
 * This file may be redistributed under the terms of the GNU Public License.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* for O_LARGEFILE, asprintf */
#endif

#include "config.h"
#include "extract_common.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "ext2fs/ext2fs.h"

#ifndef O_LARGEFILE
#define O_LARGEFILE 0
#endif

static ext2_filsys current_fs;

/* <outdir>/<image_basename> */
static char *extract_out_dir;
/* <outdir>/config */
static char *extract_config_dir;
/* "system" for "system.img" */
static char *extract_img_basename;

/* Path stack: <extract_out_dir> + current relative path. */
static char *extract_path;
static size_t extract_pos;

/* Path stack: "/"-rooted path inside the image (cfg_pos == 0 for root). */
static char *cfg_path;
static size_t cfg_pos;

static FILE *extract_fs_config_fp;
static FILE *extract_file_contexts_fp;

static errcode_t extract_dir(ext2_ino_t ino);

/* ===================================================================== */
/* Hard-link tracking: inode -> first path it was extracted to          */
/* ===================================================================== */

#define NR_HARDLINK_HASHTABLE 1024

struct hardlink_entry {
	struct hardlink_entry *next;
	ext2_ino_t ino;
	char *path;
};

static struct hardlink_entry *hardlink_table[NR_HARDLINK_HASHTABLE];

static char *hardlink_find(ext2_ino_t ino)
{
	struct hardlink_entry *e = hardlink_table[ino % NR_HARDLINK_HASHTABLE];

	while (e) {
		if (e->ino == ino)
			return e->path;
		e = e->next;
	}
	return NULL;
}

static int hardlink_insert(ext2_ino_t ino, const char *path)
{
	struct hardlink_entry *e = malloc(sizeof(*e));

	if (!e)
		return -ENOMEM;
	e->ino  = ino;
	e->path = strdup(path);
	if (!e->path) {
		free(e);
		return -ENOMEM;
	}
	e->next = hardlink_table[ino % NR_HARDLINK_HASHTABLE];
	hardlink_table[ino % NR_HARDLINK_HASHTABLE] = e;
	return 0;
}

static void hardlink_cleanup(void)
{
	size_t i;

	for (i = 0; i < NR_HARDLINK_HASHTABLE; i++) {
		struct hardlink_entry *e = hardlink_table[i];

		while (e) {
			struct hardlink_entry *next = e->next;

			free(e->path);
			free(e);
			e = next;
		}
		hardlink_table[i] = NULL;
	}
}

/* ===================================================================== */
/* security.selinux / security.capability parsing                       */
/* ===================================================================== */

struct extract_xattr_ctx {
	char *selinux_label;
	uint64_t capabilities;
};

static int extract_xattr_cb(char *name, char *value, size_t value_len,
			    void *data)
{
	struct extract_xattr_ctx *ctx = data;

	if (strcmp(name, "security.selinux") == 0) {
		free(ctx->selinux_label);
		ctx->selinux_label = malloc(value_len + 1);
		if (ctx->selinux_label) {
			memcpy(ctx->selinux_label, value, value_len);
			ctx->selinux_label[value_len] = '\0';
		}
	} else if (strcmp(name, "security.capability") == 0) {
		ctx->capabilities = extract_parse_capability(
			(const unsigned char *)value, value_len);
	}
	return 0;
}

static void extract_get_security(ext2_ino_t ino, char **label,
				 uint64_t *capabilities)
{
	struct ext2_xattr_handle *h;
	struct extract_xattr_ctx ctx = { NULL, 0 };
	errcode_t err;

	*label = NULL;
	*capabilities = 0;

	err = ext2fs_xattrs_open(current_fs, ino, &h);
	if (err)
		return;

	err = ext2fs_xattrs_read(h);
	if (err)
		goto out;

	err = ext2fs_xattrs_iterate(h, extract_xattr_cb, &ctx);
	if (err)
		goto out;

	*label = ctx.selinux_label;
	*capabilities = ctx.capabilities;
	ctx.selinux_label = NULL;

out:
	ext2fs_xattrs_close(&h);
	free(ctx.selinux_label);
}

/* ===================================================================== */
/* fs_config / file_contexts record                                     */
/* ===================================================================== */

static void extract_record(ext2_ino_t ino, struct ext2_inode *inode)
{
	char *label;
	char cap_buf[32] = "";
	uint64_t capabilities;
	unsigned int uid = inode_uid(*inode);
	unsigned int gid = inode_gid(*inode);
	unsigned int mode = (unsigned int)(inode->i_mode & 0777);
	const char *path = cfg_path;
	int is_root = (cfg_pos == 0);

	extract_get_security(ino, &label, &capabilities);
	if (capabilities)
		snprintf(cap_buf, sizeof(cap_buf),
			 " capabilities=0x%" PRIX64, capabilities);

	if (is_root) {
		/* The root directory is also emitted unmounted as "/". */
		fprintf(extract_fs_config_fp, "%s %u %u %04o%s\n",
			path, uid, gid, mode, cap_buf);
	}

	/* lost+found is emitted below with a fixed owner/mode at the root;
	 * skip its own entry here so it isn't duplicated. */
	if (!strcmp(path, "/lost+found"))
		return;

	fprintf(extract_fs_config_fp, "%s%s %u %u %04o%s\n",
		extract_img_basename, path, uid, gid, mode, cap_buf);

	if (is_root)
		fprintf(extract_fs_config_fp,
			"%s/lost+found 0 0 0755\n", extract_img_basename);

	if (label) {
		if (is_root) {
			fprintf(extract_file_contexts_fp, "/ %s\n", label);
			fprintf(extract_file_contexts_fp, "/%s %s\n",
				extract_img_basename, label);
			fprintf(extract_file_contexts_fp, "/%s/ %s\n",
				extract_img_basename, label);
			fprintf(extract_file_contexts_fp,
				"/%s/lost\\+found %s\n",
				extract_img_basename, label);
		} else {
			char escaped[2 * PATH_MAX + 1];

			extract_escape_context_path(escaped, path);
			fprintf(extract_file_contexts_fp, "/%s%s %s\n",
				extract_img_basename, escaped, label);
		}
		free(label);
	}
}

/* ===================================================================== */
/* Extract file / symlink                                                */
/* ===================================================================== */

static void extract_file(ext2_ino_t ino, const char *out_path)
{
	ext2_file_t e2_file;
	errcode_t retval;
	char *buf = NULL;
	unsigned int got, blocksize = current_fs->blocksize;
	int fd, nbytes;

	fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC | O_LARGEFILE,
		  S_IRWXU);
	if (fd < 0) {
		com_err("extract", errno, "while opening %s", out_path);
		return;
	}

	retval = ext2fs_file_open(current_fs, ino, 0, &e2_file);
	if (retval) {
		com_err("extract", retval, "while opening ext2 file");
		close(fd);
		return;
	}

	retval = ext2fs_get_mem(blocksize, &buf);
	if (retval) {
		com_err("extract", retval, "while allocating memory");
		ext2fs_file_close(e2_file);
		close(fd);
		return;
	}

	while (1) {
		retval = ext2fs_file_read(e2_file, buf, blocksize, &got);
		if (retval)
			com_err("extract", retval, "while reading ext2 file");
		if (got == 0)
			break;
		nbytes = write(fd, buf, got);
		if ((unsigned)nbytes != got)
			com_err("extract", errno, "while writing %s", out_path);
	}

	ext2fs_free_mem(&buf);
	ext2fs_file_close(e2_file);
	if (close(fd) != 0)
		com_err("extract", errno, "while closing %s", out_path);
}

static void extract_symlink(ext2_ino_t ino, struct ext2_inode *inode,
			    const char *out_path)
{
	ext2_file_t e2_file;
	errcode_t retval;
	unsigned int bytes = inode->i_size;
	char *buf, *p;

	buf = malloc(inode->i_size + 1);
	if (!buf) {
		com_err("extract", errno, "while allocating for symlink");
		return;
	}

	if (ext2fs_is_fast_symlink(inode)) {
		strcpy(buf, (char *)inode->i_block);
	} else {
		p = buf;
		retval = ext2fs_file_open(current_fs, ino, 0, &e2_file);
		if (retval) {
			com_err("extract", retval, "while opening symlink");
			free(buf);
			return;
		}
		for (;;) {
			unsigned int got;

			retval = ext2fs_file_read(e2_file, p, bytes, &got);
			if (retval) {
				com_err("extract", retval,
					"while reading symlink");
				free(buf);
				ext2fs_file_close(e2_file);
				return;
			}
			bytes -= got;
			p += got;
			if (got == 0 || bytes == 0)
				break;
		}
		buf[inode->i_size] = 0;
		ext2fs_file_close(e2_file);
	}

	if (symlink(buf, out_path) == -1)
		com_err("extract", errno, "while creating symlink %s -> %s",
			out_path, buf);

	free(buf);
}

/* ===================================================================== */
/* Dispatch one inode                                                    */
/* ===================================================================== */

static void extract_handle_inode(ext2_ino_t ino, struct ext2_inode *inode)
{
	extract_record(ino, inode);

	/* Hard links: if this inode has already been extracted under
	 * another name, create a link instead of re-reading the data. */
	if (inode->i_links_count > 1 && !LINUX_S_ISDIR(inode->i_mode)) {
		char *oldpath = hardlink_find(ino);

		if (oldpath) {
			if (link(oldpath, extract_path) == -1)
				com_err("extract", errno,
					"while creating hard link %s",
					extract_path);
			return;
		}
		hardlink_insert(ino, extract_path);
	}

	if (LINUX_S_ISLNK(inode->i_mode))
		extract_symlink(ino, inode, extract_path);
	else if (LINUX_S_ISREG(inode->i_mode))
		extract_file(ino, extract_path);
	else if (LINUX_S_ISDIR(inode->i_mode)) {
		/* Root already exists (created by e2fs_extract); only mkdir
		 * children. */
		if (cfg_pos != 0 && mkdir(extract_path, S_IRWXU) == -1 &&
		    errno != EEXIST)
			com_err("extract", errno,
				"while making directory %s", extract_path);
		extract_dir(ino);
	}
	/* device nodes, sockets, fifos: metadata only */
}

/* ===================================================================== */
/* Directory iteration with push/pop path stack                         */
/* ===================================================================== */

static int extract_dirent(struct ext2_dir_entry *dirent,
			  int offset EXT2FS_ATTR((unused)),
			  int blocksize EXT2FS_ATTR((unused)),
			  char *buf EXT2FS_ATTR((unused)),
			  void *private EXT2FS_ATTR((unused)))
{
	char name[EXT2_NAME_LEN + 1];
	int thislen;
	struct ext2_inode inode;
	size_t prev_extract, prev_cfg;

	thislen = ext2fs_dirent_name_len(dirent);
	strncpy(name, dirent->name, thislen);
	name[thislen] = '\0';

	if (!strcmp(name, ".") || !strcmp(name, ".."))
		return 0;

	if (ext2fs_read_inode(current_fs, dirent->inode, &inode)) {
		com_err("extract", 0, "could not read inode %u",
			dirent->inode);
		return 0;
	}

	/* Both buffers are PATH_MAX; we're writing '/' + name + '\0'
	 * on top of the existing prefix. */
	if (extract_pos + thislen + 1 >= PATH_MAX ||
	    cfg_pos + thislen + 1 >= PATH_MAX) {
		com_err("extract", 0, "path too long, skipping: %s", name);
		return 0;
	}

	prev_extract = extract_pos;
	prev_cfg     = cfg_pos;

	/* push extract_path */
	extract_path[extract_pos++] = '/';
	memcpy(extract_path + extract_pos, name, thislen);
	extract_pos += thislen;
	extract_path[extract_pos] = '\0';

	/* push cfg_path */
	cfg_path[cfg_pos++] = '/';
	memcpy(cfg_path + cfg_pos, name, thislen);
	cfg_pos += thislen;
	cfg_path[cfg_pos] = '\0';

	extract_handle_inode(dirent->inode, &inode);

	/* pop both */
	extract_path[prev_extract] = '\0';
	extract_pos = prev_extract;
	cfg_path[prev_cfg] = '\0';
	cfg_pos = prev_cfg;

	return 0;
}

static errcode_t extract_dir(ext2_ino_t ino)
{
	return ext2fs_dir_iterate(current_fs, ino, 0, 0, extract_dirent, NULL);
}

/* ===================================================================== */
/* Entry point                                                           */
/* ===================================================================== */

int e2fs_extract(const char *image, const char *outdir)
{
	char *abs_image  = NULL;
	char *abs_outdir = NULL;
	char *fs_config_path     = NULL;
	char *file_contexts_path = NULL;
	struct ext2_inode inode;
	errcode_t retval;
	size_t blen;
	int open_flags = EXT2_FLAG_SOFTSUPP_FEATURES | EXT2_FLAG_64BITS |
			 EXT2_FLAG_THREADS;
	int rc = -1;

	if (!image || !outdir)
		return -1;

	abs_image  = extract_absolute_path(image);
	abs_outdir = extract_absolute_path(outdir);
	if (!abs_image || !abs_outdir) {
		com_err("extract", errno, "while converting paths to absolute");
		goto done;
	}

	extract_img_basename = extract_derive_img_basename(abs_image);
	if (!extract_img_basename) {
		com_err("extract", errno, "while deriving image base name");
		goto done;
	}

	/* <outdir>/<basename>  and  <outdir>/config */
	if (asprintf(&extract_out_dir, "%s/%s",
		     abs_outdir, extract_img_basename) < 0)
		goto done;
	if (asprintf(&extract_config_dir, "%s/config", abs_outdir) < 0)
		goto done;

	/* Extractors own the creation of both directories. */
	if (extract_mkdirs(abs_outdir) < 0 ||
	    extract_mkdirs(extract_out_dir) < 0 ||
	    extract_mkdirs(extract_config_dir) < 0) {
		com_err("extract", errno, "while creating output directories");
		goto done;
	}

	blen = strlen(extract_img_basename);
	fs_config_path = malloc(strlen(extract_config_dir) + 1 + blen +
				sizeof("_fs_config"));
	file_contexts_path = malloc(strlen(extract_config_dir) + 1 + blen +
				    sizeof("_file_contexts"));
	if (!fs_config_path || !file_contexts_path)
		goto done;

	sprintf(fs_config_path, "%s/%s_fs_config",
		extract_config_dir, extract_img_basename);
	sprintf(file_contexts_path, "%s/%s_file_contexts",
		extract_config_dir, extract_img_basename);

	extract_fs_config_fp     = fopen(fs_config_path, "w");
	extract_file_contexts_fp = fopen(file_contexts_path, "w");
	if (!extract_fs_config_fp || !extract_file_contexts_fp) {
		com_err("extract", errno, "while opening config files");
		goto done;
	}

	retval = ext2fs_open(abs_image, open_flags, 0, 0, unix_io_manager,
			     &current_fs);
	if (retval) {
		com_err("extract", retval, "while opening %s", abs_image);
		goto done;
	}
	current_fs->default_bitmap_type = EXT2FS_BMAP64_RBTREE;

	extract_path = malloc(PATH_MAX);
	cfg_path     = malloc(PATH_MAX);
	if (!extract_path || !cfg_path)
		goto done;

	strcpy(extract_path, extract_out_dir);
	extract_pos = strlen(extract_out_dir);
	strcpy(cfg_path, "/");
	cfg_pos = 0;

	retval = ext2fs_read_inode(current_fs, EXT2_ROOT_INO, &inode);
	if (retval) {
		com_err("extract", retval, "while reading root inode");
		goto done;
	}

	extract_handle_inode(EXT2_ROOT_INO, &inode);
	rc = 0;

done:
	if (current_fs) {
		ext2fs_close(current_fs);
		current_fs = NULL;
	}
	if (extract_fs_config_fp) {
		fclose(extract_fs_config_fp);
		extract_fs_config_fp = NULL;
	}
	if (extract_file_contexts_fp) {
		fclose(extract_file_contexts_fp);
		extract_file_contexts_fp = NULL;
	}
	hardlink_cleanup();
	free(extract_path);          extract_path = NULL;
	free(cfg_path);              cfg_path = NULL;
	free(extract_img_basename);  extract_img_basename = NULL;
	free(extract_out_dir);       extract_out_dir = NULL;
	free(extract_config_dir);    extract_config_dir = NULL;
	free(fs_config_path);
	free(file_contexts_path);
	free(abs_image);
	free(abs_outdir);
	return rc;
}