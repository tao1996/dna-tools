/*
 * extract_f2fs.c --- extract an F2FS filesystem image.
 *
 * Extracts the contents of an F2FS image into <outdir>/<image_basename>/
 * while producing Android-style metadata files under <outdir>/config/:
 *
 *     <image_basename>_fs_config      (uid, gid and mode for every inode)
 *     <image_basename>_file_contexts  (SELinux labels from security.selinux)
 *
 * Public entry point:  f2fs_extract(image, outdir)
 *
 * This is a self-contained module.  It links only against the shared
 * F2FS fsck library; the tree walk lives here (there is no external dump.c).
 *
 * Copyright (C) 2026  The Android Open Source Project.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#define _GNU_SOURCE
#include "extract_common.h"
#include <getopt.h>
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

#include "fsck.h"
#include "node.h"
#include "xattr.h"

struct f2fs_fsck gfsck;

/* ===================================================================== */
/* traversal state used by the F2FS-specific walkers                     */
/* ===================================================================== */

struct extent_info dump_extent;


/* ===================================================================== */
/* extractor state                                                       */
/* ===================================================================== */

static FILE *fs_config_fp;
static FILE *file_contexts_fp;
static char *img_basename;
static char *out_dir_full;      /* <outdir>/<basename> */
static char *config_dir;        /* <outdir>/config */

/* Image-relative path of the inode currently being visited, e.g. "/bin/ls".
 * Empty string means "root". */
static char cur_path[PATH_MAX];
static size_t cur_path_len;

/* ===================================================================== */
/* xattr: single pass to collect SELinux label + capability              */
/* ===================================================================== */

#define XATTR_CAPS_SUFFIX "capability"
INIT_FEATURE_TABLE
unsigned int start_bidx_of_node(unsigned int node_ofs,
					struct f2fs_node *node_blk)
{
	unsigned int indirect_blks = 2 * NIDS_PER_BLOCK + 4;
	unsigned int bidx;

	if (node_ofs == 0)
		return 0;

	if (node_ofs <= 2) {
		bidx = node_ofs - 1;
	} else if (node_ofs <= indirect_blks) {
		int dec = (node_ofs - 4) / (NIDS_PER_BLOCK + 1);
		bidx = node_ofs - 2 - dec;
	} else {
		int dec = (node_ofs - indirect_blks - 3) / (NIDS_PER_BLOCK + 1);
		bidx = node_ofs - 5 - dec;
	}
	return bidx * ADDRS_PER_BLOCK(&node_blk->i) +
				ADDRS_PER_INODE(&node_blk->i);
}

static void get_security(struct f2fs_node *node_blk,
			 char **label_out, uint64_t *caps_out)
{
	void *xattr, *last_base_addr;
	struct f2fs_xattr_entry *ent;
	char *label = NULL;
	uint64_t caps = 0;

	*label_out = NULL;
	*caps_out = 0;

	xattr = read_all_xattrs(&gfsck.sbi, node_blk, true);
	if (!xattr)
		return;

	last_base_addr = (void *)xattr + XATTR_SIZE(&node_blk->i);

	list_for_each_xattr(ent, xattr) {
		if ((void *)ent + sizeof(__u32) > last_base_addr ||
		    (void *)XATTR_NEXT_ENTRY(ent) > last_base_addr)
			break;

		if (ent->e_name_index != F2FS_XATTR_INDEX_SECURITY)
			continue;

		if (ent->e_name_len == strlen(XATTR_SELINUX_SUFFIX) &&
		    !strncmp(ent->e_name, XATTR_SELINUX_SUFFIX,
			     ent->e_name_len)) {
			size_t vlen = le16_to_cpu(ent->e_value_size);
			const char *val = ent->e_name + ent->e_name_len;

			if (!memchr(val, '\0', vlen)) {
				free(label);
				label = strndup(val, vlen);
			}
		} else if (ent->e_name_len == strlen(XATTR_CAPS_SUFFIX) &&
			   !strncmp(ent->e_name, XATTR_CAPS_SUFFIX,
				    ent->e_name_len)) {
			caps = extract_parse_capability(
				(const unsigned char *)(ent->e_name +
							ent->e_name_len),
				le16_to_cpu(ent->e_value_size));
		}
	}

	free(xattr);
	*label_out = label;
	*caps_out = caps;
}

/* ===================================================================== */
/* path stack                                                            */
/* ===================================================================== */

static bool path_push(const char *name)
{
	size_t len = strlen(name);

	if (cur_path_len + 1 + len >= PATH_MAX)
		return false;

	cur_path[cur_path_len++] = '/';
	memcpy(cur_path + cur_path_len, name, len);
	cur_path_len += len;
	cur_path[cur_path_len] = '\0';
	return true;
}

static void path_pop(void)
{
	while (cur_path_len > 0 && cur_path[cur_path_len - 1] != '/')
		cur_path_len--;
	if (cur_path_len > 0)
		cur_path_len--;
	cur_path[cur_path_len] = '\0';
}

/* ===================================================================== */
/* record one inode into fs_config / file_contexts                       */
/* ===================================================================== */

static void record_inode(struct f2fs_node *node_blk,
			 const char *name, int is_root)
{
	struct f2fs_inode *inode = &node_blk->i;
	char full_path[PATH_MAX];
	char escaped[2 * PATH_MAX + 1];
	char cap_buf[32] = "";
	char *label;
	uint64_t capabilities;
	unsigned int uid = le32_to_cpu(inode->i_uid);
	unsigned int gid = le32_to_cpu(inode->i_gid);
	unsigned int mode = le16_to_cpu(inode->i_mode) & 0777;
	int is_lost_found;

	if (is_root)
		strcpy(full_path, "/");
	else if (cur_path_len == 0)
		snprintf(full_path, sizeof(full_path), "/%s", name);
	else
		snprintf(full_path, sizeof(full_path), "%s/%s",
			 cur_path, name);

	is_lost_found = !strcmp(full_path, "/lost+found");

	get_security(node_blk, &label, &capabilities);
	if (capabilities)
		snprintf(cap_buf, sizeof(cap_buf),
			 " capabilities=0x%" PRIX64, capabilities);

	if (is_root) {
		fprintf(fs_config_fp, "/ %u %u %04o%s\n",
			uid, gid, mode, cap_buf);
		fprintf(fs_config_fp, "%s/lost+found 0 0 0755\n",
			img_basename);
	}
	if (!is_lost_found)
		fprintf(fs_config_fp, "%s%s %u %u %04o%s\n",
			img_basename, full_path, uid, gid, mode, cap_buf);

	if (!label)
		return;

	if (is_root) {
		fprintf(file_contexts_fp, "/ %s\n", label);
		fprintf(file_contexts_fp, "/%s %s\n", img_basename, label);
		fprintf(file_contexts_fp, "/%s/ %s\n", img_basename, label);
		fprintf(file_contexts_fp, "/%s/lost\\+found %s\n",
			img_basename, label);
	} else if (!is_lost_found) {
		extract_escape_context_path(escaped, full_path);
		fprintf(file_contexts_fp, "/%s%s %s\n",
			img_basename, escaped, label);
	}
	free(label);
}

/* ===================================================================== */
/* block / inode walkers (trimmed from dump.c)                           */
/* ===================================================================== */
/*
static void print_extent(bool last)
{
	if (dump_extent.len == 0)
		goto out;

	if (dump_extent.len == 1)
		printf(" %d", dump_extent.blk);
	else
		printf(" %d-%d",
			dump_extent.blk,
			dump_extent.blk + dump_extent.len - 1);
	dump_extent.len = 0;
out:
	if (last)
		printf("\n");
}
*/
static int extract_f2fs_node(struct f2fs_sb_info *sbi, nid_t nid, int force,
		     char *base_path, int base, int allow_folder,
		     char *dirent_name);

static void dump_folder_contents(struct f2fs_sb_info *sbi, u8 *bitmap,
				 struct f2fs_dir_entry *dentry,
				 __u8 (*filenames)[F2FS_SLOT_LEN], int max)
{
	int i;
	int name_len;
	char name[F2FS_NAME_LEN + 1] = {0};

	for (i = 0; i < max; i++) {
		if (test_bit_le(i, bitmap) == 0)
			continue;
		name_len = le16_to_cpu(dentry[i].name_len);
		if (name_len == 0 || name_len > F2FS_NAME_LEN) {
			//MSG(c.force, "Wrong name info\n\n");
			ASSERT(name_len == 0 || name_len > F2FS_NAME_LEN);
		}
		if (name_len == 1 && filenames[i][0] == '.')
			continue;
		if (name_len == 2 && filenames[i][0] == '.' &&
		    filenames[i][1] == '.')
			continue;
		strncpy(name, (const char *)filenames[i], name_len);
		name[name_len] = 0;
		extract_f2fs_node(sbi, le32_to_cpu(dentry[i].ino), 1, NULL, 0, 1,
			  name);
	}
}

static void dump_data_blk(struct f2fs_sb_info *sbi, __u64 offset,
			  u32 blkaddr, int type)
{
	char buf[F2FS_BLKSIZE];

	if (c.show_file_map) {
		if (c.show_file_map_max_offset < offset) {
			ASSERT(blkaddr == NULL_ADDR);
			return;
		}
		if (!is_valid_data_blkaddr(blkaddr)) {
			
			dump_extent.blk = 0;
			dump_extent.len = 1;
			//print_extent(false);
		} else if (dump_extent.len == 0) {
			dump_extent.blk = blkaddr;
			dump_extent.len = 1;
		} else if (dump_extent.blk + dump_extent.len == blkaddr) {
			dump_extent.len++;
		} else {
			//print_extent(false);
			dump_extent.blk = blkaddr;
			dump_extent.len = 1;
		}
		return;
	}

	if (blkaddr == NULL_ADDR)
		return;

	if (blkaddr == NEW_ADDR ||
	    !f2fs_is_valid_blkaddr(sbi, blkaddr, DATA_GENERIC)) {
		memset(buf, 0, F2FS_BLKSIZE);
	} else {
		int ret;

		ret = dev_read_block(buf, blkaddr);
		ASSERT(ret >= 0);
	}

	if (S_ISDIR(type)) {
		struct f2fs_dentry_block *d =
			(struct f2fs_dentry_block *)buf;

		dump_folder_contents(sbi, d->dentry_bitmap,
			F2FS_DENTRY_BLOCK_DENTRIES(d),
			F2FS_DENTRY_BLOCK_FILENAMES(d), NR_DENTRY_IN_BLOCK);
#if !defined(__MINGW32__)
	} else if (S_ISLNK(type)) {
		dev_write_symlink(buf, c.dump_sym_target_len);
#endif
	} else {
		dev_write_dump(buf, offset, F2FS_BLKSIZE);
	}
}

static void dump_node_blk(struct f2fs_sb_info *sbi, int ntype,
			  u32 nid, u32 addr_per_block, u64 *ofs, int type)
{
	struct node_info ni;
	struct f2fs_node *node_blk;
	u32 skip = 0;
	u32 i, idx = 0;

	switch (ntype) {
	case TYPE_DIRECT_NODE:
		skip = idx = addr_per_block;
		break;
	case TYPE_INDIRECT_NODE:
		idx = NIDS_PER_BLOCK;
		skip = idx * addr_per_block;
		break;
	case TYPE_DOUBLE_INDIRECT_NODE:
		skip = 0;
		idx = NIDS_PER_BLOCK;
		break;
	}

	if (nid == 0) {
		*ofs += skip;
		return;
	}

	get_node_info(sbi, nid, &ni);

	node_blk = calloc(F2FS_BLKSIZE, 1);
	ASSERT(node_blk);

	dev_read_block(node_blk, ni.blk_addr);

	for (i = 0; i < idx; i++) {
		switch (ntype) {
		case TYPE_DIRECT_NODE:
			dump_data_blk(sbi, *ofs * F2FS_BLKSIZE,
				le32_to_cpu(node_blk->dn.addr[i]), type);
			(*ofs)++;
			break;
		case TYPE_INDIRECT_NODE:
			dump_node_blk(sbi, TYPE_DIRECT_NODE,
				le32_to_cpu(node_blk->in.nid[i]),
				addr_per_block, ofs, type);
			break;
		case TYPE_DOUBLE_INDIRECT_NODE:
			dump_node_blk(sbi, TYPE_INDIRECT_NODE,
				le32_to_cpu(node_blk->in.nid[i]),
				addr_per_block, ofs, type);
			break;
		}
	}
	free(node_blk);
}

static int dump_inode_blk(struct f2fs_sb_info *sbi, u32 nid,
			  struct f2fs_node *node_blk)
{
	u32 i = 0;
	u64 ofs = 0;
	u32 addr_per_block;
	u16 type = le16_to_cpu(node_blk->i.i_mode);
	int ret = 0;

	if ((node_blk->i.i_inline & F2FS_INLINE_DATA)) {
		DBG(3, "ino[0x%x] has inline data!\n", nid);
#if !defined(__MINGW32__)
		if (S_ISLNK(type) && c.preserve_symlinks) {
			dev_write_symlink(inline_data_addr(node_blk),
					  c.dump_sym_target_len);
		} else
#endif
		{
			dev_write_dump(inline_data_addr(node_blk),
				       0, MAX_INLINE_DATA(node_blk));
		}
		ret = -1;
	}

	if ((node_blk->i.i_inline & F2FS_INLINE_DENTRY)) {
		void *inline_dentry = inline_data_addr(node_blk);
		struct f2fs_dentry_ptr d;

		make_dentry_ptr(&d, node_blk, inline_dentry, 2);

		DBG(3, "ino[0x%x] has inline dentries!\n", nid);
		dump_folder_contents(sbi, d.bitmap, d.dentry, d.filename,
				     d.max);
		ret = -1;
	}

	c.show_file_map_max_offset = f2fs_max_file_offset(&node_blk->i);

	if (IS_DEVICE_ALIASING(&node_blk->i)) {
		u32 blkaddr = le32_to_cpu(node_blk->i.i_ext.blk_addr);
		u32 len = le32_to_cpu(node_blk->i.i_ext.len);
		u32 idx;

		for (idx = 0; idx < len; idx++)
			dump_data_blk(sbi, idx * F2FS_BLKSIZE, blkaddr++,
				      type);
	}

	addr_per_block = ADDRS_PER_BLOCK(&node_blk->i);

	for (i = 0; i < ADDRS_PER_INODE(&node_blk->i); i++, ofs++)
		dump_data_blk(sbi, ofs * F2FS_BLKSIZE, le32_to_cpu(
			node_blk->i.i_addr[get_extra_isize(node_blk) + i]),
			type);

	for (i = 0; i < 5; i++) {
		if (i == 0 || i == 1)
			dump_node_blk(sbi, TYPE_DIRECT_NODE,
				le32_to_cpu(F2FS_INODE_I_NID(&node_blk->i, i)),
				addr_per_block, &ofs, type);
		else if (i == 2 || i == 3)
			dump_node_blk(sbi, TYPE_INDIRECT_NODE,
				le32_to_cpu(F2FS_INODE_I_NID(&node_blk->i, i)),
				addr_per_block, &ofs, type);
		else if (i == 4)
			dump_node_blk(sbi, TYPE_DOUBLE_INDIRECT_NODE,
				le32_to_cpu(F2FS_INODE_I_NID(&node_blk->i, i)),
				addr_per_block, &ofs, type);
		else
			ASSERT(0);
	}
	return ret;
}

/* ===================================================================== */
/* file / link / folder extraction                                       */
/* ===================================================================== */

static void dump_file(struct f2fs_sb_info *sbi, struct node_info *ni,
		      struct f2fs_node *node_blk, char *path)
{
	struct f2fs_inode *inode = &node_blk->i;
	int ret;

	c.dump_fd = open(path, O_TRUNC|O_CREAT|O_RDWR, 0666);
	ASSERT(c.dump_fd >= 0);

	dump_inode_blk(sbi, ni->ino, node_blk);

	ret = ftruncate(c.dump_fd, le32_to_cpu(inode->i_size));
	ASSERT(ret >= 0);

	close(c.dump_fd);
}

static void dump_link(struct f2fs_sb_info *sbi, struct node_info *ni,
		      struct f2fs_node *node_blk, char *name)
{
#if defined(__MINGW32__)
	dump_file(sbi, ni, node_blk, name);
#else
	struct f2fs_inode *inode = &node_blk->i;
	int len = le64_to_cpu(inode->i_size);

	if (!c.preserve_symlinks)
		return dump_file(sbi, ni, node_blk, name);
	c.dump_symlink = name;
	c.dump_sym_target_len = len + 1;
	dump_inode_blk(sbi, ni->ino, node_blk);
#endif
}

static void dump_folder(struct f2fs_sb_info *sbi, struct node_info *ni,
			struct f2fs_node *node_blk, char *path, int is_root)
{
	bool pushed = false;

	if (!is_root) {
#if defined(__MINGW32__)
		if (mkdir(path) < 0 && errno != EEXIST) {
			MSG(0, "Failed to create directory %s\n", path);
			return;
		}
#else
		if (mkdir(path, 0777) < 0 && errno != EEXIST) {
			MSG(0, "Failed to create directory %s\n", path);
			return;
		}
#endif
		ASSERT(chdir(path) == 0);
		pushed = path_push(path);
	}
	dump_inode_blk(sbi, ni->ino, node_blk);
	if (!is_root) {
		ASSERT(chdir("..") == 0);
		if (pushed)
			path_pop();
	}
}

static int dump_filesystem(struct f2fs_sb_info *sbi, struct node_info *ni,
			   struct f2fs_node *node_blk, int force,
			   char *base_path, bool is_base,
			   bool allow_folder, char *dirent_name)
{
	struct f2fs_inode *inode = &node_blk->i;
	u32 imode = le16_to_cpu(inode->i_mode);
	u32 ilinks = le32_to_cpu(inode->i_links);
	u32 i_namelen = le32_to_cpu(inode->i_namelen);
	char i_name[F2FS_NAME_LEN + 1] = {0};
	char *name = NULL;
	char path[1024] = {0};
	char ans[255] = {0};
	int is_encrypted = file_is_encrypt(inode);
	int is_root = sbi->root_ino_num == ni->nid;
	int ret;

	if (!S_ISDIR(imode) && ilinks != 1) {
		MSG(force, "Warning: Hard link detected. Dumped files may be duplicated\n");
	}

	if (is_encrypted) {
		MSG(force, "File is encrypted\n");
		return -1;
	}

	if ((!S_ISREG(imode) && !S_ISLNK(imode) &&
	     !(S_ISDIR(imode) && allow_folder))) {
		MSG(force, "Not a valid file type\n\n");
		return -1;
	}
	if (!is_root && !dirent_name &&
	    (i_namelen == 0 || i_namelen > F2FS_NAME_LEN)) {
		MSG(force, "Wrong name info\n\n");
		return -1;
	}
	if (le32_to_cpu(inode->i_flags) & F2FS_NODUMP_FL) {
		MSG(force, "File has nodump flag\n\n");
		return -1;
	}
	base_path = base_path ?: "./lost_found";
	if (force)
		goto dump;

	if (c.show_file_map)
		return dump_inode_blk(sbi, ni->ino, node_blk);

	printf("Do you want to dump this %s into %s/? [Y/N] ",
	       S_ISDIR(imode) ? "folder" : "file", base_path);
	ret = scanf("%s", ans);
	ASSERT(ret >= 0);

	if (!strcasecmp(ans, "y")) {
dump:
		if (is_base) {
			ASSERT(getcwd(path, sizeof(path)) != NULL);
#if defined(__MINGW32__)
			ret = mkdir(base_path);
#else
			ret = mkdir(base_path, 0777);
#endif
			ASSERT(ret == 0 || errno == EEXIST);
			ASSERT(chdir(base_path) == 0);
		}

		if (!is_root) {
			if (dirent_name) {
				name = dirent_name;
			} else {
				strncpy(i_name, (const char *)inode->i_name,
					i_namelen);
				i_name[i_namelen] = 0;
				name = i_name;
			}
		}

		record_inode(node_blk, name, is_root);

		if (S_ISREG(imode))
			dump_file(sbi, ni, node_blk, name);
		else if (S_ISDIR(imode))
			dump_folder(sbi, ni, node_blk, name, is_root);
		else
			dump_link(sbi, ni, node_blk, name);

#if !defined(__MINGW32__)
		if (c.preserve_perms) {
			if (is_root) {
				name = i_name;
				strncpy(name, ".", 2);
			}
			if (!S_ISLNK(imode))
				ASSERT(chmod(name, imode) == 0);
			ASSERT(lchown(name, inode->i_uid,
				     inode->i_gid) == 0);
		}
#endif
		if (is_base)
			ASSERT(chdir(path) == 0);
	}
	return 0;
}

/* ===================================================================== */
/* bitmap check (used by dump_node)                                      */
/* ===================================================================== */

static bool extract_is_sit_bitmap_set(struct f2fs_sb_info *sbi, u32 blk_addr)
{
    struct seg_entry *se;
    u32 offset;

    se = get_seg_entry(sbi, GET_SEGNO(sbi, blk_addr));
    offset = OFFSET_IN_SEG(sbi, blk_addr);

    return f2fs_test_bit(offset, (const char *)se->cur_valid_map) != 0;
}

static int extract_f2fs_node(struct f2fs_sb_info *sbi, nid_t nid, int force,
		     char *base_path, int base, int allow_folder,
		     char *dirent_name)
{
	struct node_info ni;
	struct f2fs_node *node_blk;
	int ret = 0;

	get_node_info(sbi, nid, &ni);

	node_blk = calloc(F2FS_BLKSIZE, 1);
	ASSERT(node_blk);

	if (!f2fs_is_valid_blkaddr(sbi, ni.blk_addr, DATA_GENERIC)) {
		MSG(force, "Invalid node blkaddr: %u\n\n", ni.blk_addr);
		goto out;
	}

	dev_read_block(node_blk, ni.blk_addr);

	if (!extract_is_sit_bitmap_set(sbi, ni.blk_addr))
		MSG(force, "Invalid sit bitmap, %u\n\n", ni.blk_addr);

	if (le32_to_cpu(F2FS_NODE_FOOTER(node_blk)->ino) == ni.ino &&
	    le32_to_cpu(F2FS_NODE_FOOTER(node_blk)->nid) == ni.nid) {
		/*if (!c.show_file_map)
			print_node_info(sbi, node_blk, force);*/

		if (ni.ino == ni.nid)
			ret = dump_filesystem(sbi, &ni, node_blk, force,
					      base_path, base, allow_folder,
					      dirent_name);
	} else {
		/*print_node_info(sbi, node_blk, force);*/
		MSG(force, "Invalid (i)node block\n\n");
	}
out:
	free(node_blk);
	return ret;
}

/* ===================================================================== */
/* init / finish                                                         */
/* ===================================================================== */

static int extract_init(const char *abs_outdir, const char *abs_image)
{
	char path[PATH_MAX];

	img_basename = extract_derive_img_basename(abs_image);
	if (!img_basename)
		return -1;

	/* <outdir>/<basename> */
	if (snprintf(path, sizeof(path), "%s/%s",
		     abs_outdir, img_basename) >= (int)sizeof(path))
		goto err;
	out_dir_full = strdup(path);
	if (!out_dir_full)
		goto err;
	if (extract_mkdirs(out_dir_full) < 0) {
		MSG(0, "Failed to create output directory %s\n",
			out_dir_full);
		goto err;
	}

	/* <outdir>/config */
	if (snprintf(path, sizeof(path), "%s/config", abs_outdir)
	    >= (int)sizeof(path))
		goto err;
	config_dir = strdup(path);
	if (!config_dir)
		goto err;
	if (extract_mkdirs(config_dir) < 0) {
		MSG(0, "Failed to create output directory %s\n",
			config_dir);
		goto err;
	}

	/* <outdir>/config/<basename>_fs_config */
	if (snprintf(path, sizeof(path), "%s/%s_fs_config",
		     config_dir, img_basename) >= (int)sizeof(path))
		goto err;
	fs_config_fp = fopen(path, "w");
	if (!fs_config_fp) {
		MSG(0, "Failed to open %s\n", path);
		goto err;
	}

	/* <outdir>/config/<basename>_file_contexts */
	if (snprintf(path, sizeof(path), "%s/%s_file_contexts",
		     config_dir, img_basename) >= (int)sizeof(path))
		goto close_fs_config;
	file_contexts_fp = fopen(path, "w");
	if (!file_contexts_fp) {
		MSG(0, "Failed to open %s\n", path);
		goto close_fs_config;
	}

	cur_path_len = 0;
	cur_path[0] = '\0';
	return 0;

close_fs_config:
	fclose(fs_config_fp);
	fs_config_fp = NULL;
err:
	free(out_dir_full);  out_dir_full = NULL;
	free(config_dir);    config_dir = NULL;
	free(img_basename);  img_basename = NULL;
	return -1;
}

static void extract_finish(void)
{
	if (fs_config_fp) {
		fclose(fs_config_fp);
		fs_config_fp = NULL;
	}
	if (file_contexts_fp) {
		fclose(file_contexts_fp);
		file_contexts_fp = NULL;
	}
	free(out_dir_full);  out_dir_full = NULL;
	free(config_dir);    config_dir = NULL;
	free(img_basename);  img_basename = NULL;
}

/* ===================================================================== */
/* entry point                                                           */
/* ===================================================================== */

int f2fs_extract(const char *image, const char *outdir)
{
	struct f2fs_sb_info *sbi;
	char *abs_image  = NULL;
	char *abs_outdir = NULL;
	int ret = 0, ret2;

	if (!image || !outdir)
		return 1;

	abs_image  = extract_absolute_path(image);
	abs_outdir = extract_absolute_path(outdir);
	if (!abs_image || !abs_outdir) {
		MSG(0, "f2fs_extract: cannot convert paths to absolute\n");
		ret = -1;
		goto done;
	}

	f2fs_init_configuration();
	c.func = DUMP;

	c.devices[0].path = strdup(abs_image);
	if (!c.devices[0].path) {
		ret = -1;
		goto done;
	}

	if (f2fs_get_device_info() < 0 || f2fs_get_f2fs_info() < 0) {
		MSG(0, "Error: Failed to get device info\n");
		ret = -1;
		goto quick_err;
	}

	memset(&gfsck, 0, sizeof(gfsck));
	gfsck.sbi.fsck = &gfsck;
	sbi = &gfsck.sbi;

	ret = f2fs_do_mount(sbi);
	if (ret != 0) {
		if (ret == 1) {
			MSG(0, "Info: No error was reported\n");
			ret = 0;
		}
		goto out_err;
	}

	if (extract_init(abs_outdir, abs_image)) {
		MSG(0, "Error: Failed to initialize extraction into %s\n",
			abs_outdir);
		ret = -1;
		goto out_err;
	}

	extract_f2fs_node(sbi, sbi->root_ino_num, 1, out_dir_full, 1, 1, NULL);

	extract_finish();
	f2fs_do_umount(sbi);

	ret2 = f2fs_finalize_device();
	if (ret2)
		ret = ret2;

	goto done;

out_err:
	if (sbi->ckpt)      free(sbi->ckpt);
	if (sbi->raw_super) free(sbi->raw_super);
quick_err:
	f2fs_release_sparse_resource();
done:
	free(abs_image);
	free(abs_outdir);
	return ret ? 1 : 0;
}


