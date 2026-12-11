/**
 * dump.c
 *
 * Copyright (c) 2013 Samsung Electronics Co., Ltd.
 *             http://www.samsung.com/
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <inttypes.h>

#include "node.h"
#include "fsck.h"
#include "xattr.h"
#ifdef HAVE_ATTR_XATTR_H
#include <attr/xattr.h>
#endif
#ifdef HAVE_LINUX_XATTR_H
#include <linux/xattr.h>
#endif
#include <locale.h>
#include <limits.h>

#define BUF_SZ	128

/* current extent info */
struct extent_info dump_extent;

/* extract.f2fs: extraction state.  Files are dumped into <out_dir>/<image>
 * while Android-style metadata is emitted into <out_dir>/config/.
 *
 * extract_out_dir == NULL means extraction is disabled (verify-only mode). */
static FILE *extract_fs_config_fp;
static FILE *extract_file_contexts_fp;
static char *extract_img_basename;
static char *extract_out_dir;
static char *extract_config_dir;
static char extract_cur_path[PATH_MAX];
static size_t extract_cur_path_len;

const char *seg_type_name[SEG_TYPE_MAX + 1] = {
	"SEG_TYPE_DATA",
	"SEG_TYPE_CUR_DATA",
	"SEG_TYPE_NODE",
	"SEG_TYPE_CUR_NODE",
	"SEG_TYPE_NONE",
};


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
			MSG(c.force, "Wrong name info\n\n");
			ASSERT(name_len == 0 || name_len > F2FS_NAME_LEN);
		}
		if (name_len == 1 && filenames[i][0] == '.')
			continue;
		if (name_len == 2 && filenames[i][0] == '.' && filenames[i][1] == '.')
			continue;
		strncpy(name, (const char *)filenames[i], name_len);
		name[name_len] = 0;
		dump_node(sbi, le32_to_cpu(dentry[i].ino), 1, NULL, 0, 1, name);
	}
}

static void dump_data_blk(struct f2fs_sb_info *sbi, __u64 offset, u32 blkaddr, int type)
{
	char buf[F2FS_BLKSIZE];

	if (c.show_file_map) {
		if (c.show_file_map_max_offset < offset) {
			ASSERT(blkaddr == NULL_ADDR);
			return;
		}
		if (!is_valid_data_blkaddr(blkaddr)) {
			print_extent(false);
			dump_extent.blk = 0;
			dump_extent.len = 1;
			print_extent(false);
		} else if (dump_extent.len == 0) {
			dump_extent.blk = blkaddr;
			dump_extent.len = 1;
		} else if (dump_extent.blk + dump_extent.len == blkaddr) {
			dump_extent.len++;
		} else {
			print_extent(false);
			dump_extent.blk = blkaddr;
			dump_extent.len = 1;
		}
		return;
	}

	if (blkaddr == NULL_ADDR)
		return;

	/* get data */
	if (blkaddr == NEW_ADDR ||
			!f2fs_is_valid_blkaddr(sbi, blkaddr, DATA_GENERIC)) {
		memset(buf, 0, F2FS_BLKSIZE);
	} else {
		int ret;

		ret = dev_read_block(buf, blkaddr);
		ASSERT(ret >= 0);
	}

	if (S_ISDIR(type)) {
		struct f2fs_dentry_block *d = (struct f2fs_dentry_block *) buf;

		dump_folder_contents(sbi, d->dentry_bitmap, F2FS_DENTRY_BLOCK_DENTRIES(d),
					F2FS_DENTRY_BLOCK_FILENAMES(d), NR_DENTRY_IN_BLOCK);
#if !defined(__MINGW32__)
	} if (S_ISLNK(type)) {
		dev_write_symlink(buf, c.dump_sym_target_len);
#endif
	} else {
		/* write blkaddr */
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
					addr_per_block,
					ofs, type);
			break;
		case TYPE_DOUBLE_INDIRECT_NODE:
			dump_node_blk(sbi, TYPE_INDIRECT_NODE,
					le32_to_cpu(node_blk->in.nid[i]),
					addr_per_block,
					ofs, type);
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
		/* recover from inline data */
#if !defined(__MINGW32__)
		if (S_ISLNK(type) && c.preserve_symlinks) {
			dev_write_symlink(inline_data_addr(node_blk), c.dump_sym_target_len);
		} else
#endif
		{
			dev_write_dump(inline_data_addr(node_blk),
						0, MAX_INLINE_DATA(node_blk));
		}
		ret = -1;
		//goto dump_xattr;
	}

	if ((node_blk->i.i_inline & F2FS_INLINE_DENTRY)) {
		void *inline_dentry = inline_data_addr(node_blk);
		struct f2fs_dentry_ptr d;

		make_dentry_ptr(&d, node_blk, inline_dentry, 2);

		DBG(3, "ino[0x%x] has inline dentries!\n", nid);
		/* recover from inline dentry */
		dump_folder_contents(sbi, d.bitmap, d.dentry, d.filename, d.max);
		ret = -1;
		//goto dump_xattr;
	}

	c.show_file_map_max_offset = f2fs_max_file_offset(&node_blk->i);

	if (IS_DEVICE_ALIASING(&node_blk->i)) {
		u32 blkaddr = le32_to_cpu(node_blk->i.i_ext.blk_addr);
		u32 len = le32_to_cpu(node_blk->i.i_ext.len);
		u32 idx;

		for (idx = 0; idx < len; idx++)
			dump_data_blk(sbi, idx * F2FS_BLKSIZE, blkaddr++, type);
		//print_extent(true);

		//goto dump_xattr;
	}

	addr_per_block = ADDRS_PER_BLOCK(&node_blk->i);

	/* check data blocks in inode */
	for (i = 0; i < ADDRS_PER_INODE(&node_blk->i); i++, ofs++)
		dump_data_blk(sbi, ofs * F2FS_BLKSIZE, le32_to_cpu(
			node_blk->i.i_addr[get_extra_isize(node_blk) + i]), type);

	/* check node blocks in inode */
	for (i = 0; i < 5; i++) {
		if (i == 0 || i == 1)
			dump_node_blk(sbi, TYPE_DIRECT_NODE,
					le32_to_cpu(F2FS_INODE_I_NID(&node_blk->i, i)),
					addr_per_block,
					&ofs,
					type);
		else if (i == 2 || i == 3)
			dump_node_blk(sbi, TYPE_INDIRECT_NODE,
					le32_to_cpu(F2FS_INODE_I_NID(&node_blk->i, i)),
					addr_per_block,
					&ofs,
					type);
		else if (i == 4)
			dump_node_blk(sbi, TYPE_DOUBLE_INDIRECT_NODE,
					le32_to_cpu(F2FS_INODE_I_NID(&node_blk->i, i)),
					addr_per_block,
					&ofs,
					type);
		else
			ASSERT(0);
	}
	/* last block in extent cache */

	return ret;
}

/* ------------------------------------------------------------------------
 * extract.f2fs support: while walking the whole filesystem tree we also emit
 * Android-style metadata (fs_config + file_contexts) for every inode.
 *
 * Paths:
 *   extract_out_dir       <out_dir>/<image_basename>   (files land here)
 *   extract_config_dir    <out_dir>/config             (metadata land here)
 *   extract_img_basename  e.g. "system" for "system.img"
 *   extract_cur_path      mount-relative path of the inode currently being
 *                         visited, e.g. "/bin/ls" (starts empty)
 * ---------------------------------------------------------------------- */

/* security.capability value format (see <linux/capability.h>). */
#define XATTR_CAPS_SUFFIX	"capability"
#define VFS_CAP_REVISION_MASK	0xFF000000
#define VFS_CAP_REVISION_1	0x01000000
#define VFS_CAP_REVISION_2	0x02000000
#define XATTR_CAPS_SZ_1		12
#define XATTR_CAPS_SZ_2		20

static uint32_t extract_get_le32(const unsigned char *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t extract_parse_capability(const unsigned char *value,
					 size_t len)
{
	uint32_t magic_etc, version;

	if (len < sizeof(uint32_t))
		return 0;
	magic_etc = extract_get_le32(value);
	version = magic_etc & VFS_CAP_REVISION_MASK;

	switch (version) {
	case VFS_CAP_REVISION_1:
		if (len != XATTR_CAPS_SZ_1)
			return 0;
		return extract_get_le32(value + 4);
	case VFS_CAP_REVISION_2:
		if (len != XATTR_CAPS_SZ_2)
			return 0;
		return extract_get_le32(value + 4) |
		       ((uint64_t)extract_get_le32(value + 12) << 32);
	default:
		return 0;
	}
}

/*
 * Single xattr pass: collect the SELinux label and the capability mask.
 * Both are optional; *label_out is set to NULL and *caps_out to 0 when the
 * corresponding xattr is absent.
 */
static void extract_get_security(struct f2fs_sb_info *sbi,
				 struct f2fs_node *node_blk,
				 char **label_out, uint64_t *caps_out)
{
	void *xattr, *last_base_addr;
	struct f2fs_xattr_entry *ent;
	char *label = NULL;
	uint64_t caps = 0;

	*label_out = NULL;
	*caps_out = 0;

	xattr = read_all_xattrs(sbi, node_blk, true);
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

			/* SELinux labels are NUL-terminated strings; a label
			 * containing an embedded NUL is malformed, skip it. */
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

/*
 * file_contexts is parsed by libselinux as PCRE, so metacharacters that can
 * legally occur in Android paths must be backslash-escaped.
 */
static void extract_escape_context_path(char *dst, const char *src)
{
	while (*src) {
		switch (*src) {
		case '.':
		case '+':
		case '[':
		case ']':
		case '*':
		case '\\':
			*dst++ = '\\';
			break;
		default:
			break;
		}
		*dst++ = *src++;
	}
	*dst = '\0';
}

/*
 * Push/pop on the current-path stack.  Returns false if the push would
 * overflow PATH_MAX; callers must remember that and skip the pop.
 */
static bool extract_path_push(const char *name)
{
	size_t len = strlen(name);

	if (extract_cur_path_len + 1 + len >= PATH_MAX)
		return false;

	extract_cur_path[extract_cur_path_len++] = '/';
	memcpy(extract_cur_path + extract_cur_path_len, name, len);
	extract_cur_path_len += len;
	extract_cur_path[extract_cur_path_len] = '\0';
	return true;
}

static void extract_path_pop(void)
{
	/* drop trailing name */
	while (extract_cur_path_len > 0 &&
	       extract_cur_path[extract_cur_path_len - 1] != '/')
		extract_cur_path_len--;
	/* drop the '/' */
	if (extract_cur_path_len > 0)
		extract_cur_path_len--;
	extract_cur_path[extract_cur_path_len] = '\0';
}

static void extract_record_inode(struct f2fs_sb_info *sbi,
				 struct f2fs_node *node_blk,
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

	/* full_path is the "/"-rooted path inside the image. */
	if (is_root)
		strcpy(full_path, "/");
	else if (extract_cur_path_len == 0)
		snprintf(full_path, sizeof(full_path), "/%s", name);
	else
		snprintf(full_path, sizeof(full_path), "%s/%s",
			 extract_cur_path, name);

	is_lost_found = !strcmp(full_path, "/lost+found");

	extract_get_security(sbi, node_blk, &label, &capabilities);
	if (capabilities)
		snprintf(cap_buf, sizeof(cap_buf),
			 " capabilities=0x%" PRIX64, capabilities);

	/* fs_config:
	 *   root  -> "/" itself, plus a fixed <img>/lost+found entry
	 *   other -> <img><full_path>, skipped for /lost+found
	 */
	if (is_root) {
		fprintf(extract_fs_config_fp, "/ %u %u %04o%s\n",
			uid, gid, mode, cap_buf);
		fprintf(extract_fs_config_fp, "%s/lost+found 0 0 0755\n",
			extract_img_basename);
	}
	if (!is_lost_found)
		fprintf(extract_fs_config_fp, "%s%s %u %u %04o%s\n",
			extract_img_basename, full_path, uid, gid, mode,
			cap_buf);

	if (!label)
		return;

	/* file_contexts: rooted at the mount point. */
	if (is_root) {
		fprintf(extract_file_contexts_fp, "/ %s\n", label);
		fprintf(extract_file_contexts_fp, "/%s %s\n",
			extract_img_basename, label);
		fprintf(extract_file_contexts_fp, "/%s/ %s\n",
			extract_img_basename, label);
		fprintf(extract_file_contexts_fp, "/%s/lost\\+found %s\n",
			extract_img_basename, label);
	} else if (!is_lost_found) {
		extract_escape_context_path(escaped, full_path);
		fprintf(extract_file_contexts_fp, "/%s%s %s\n",
			extract_img_basename, escaped, label);
	}
	free(label);
}

/* mkdir -p */
static int extract_mkdirs(const char *path)
{
	char tmp[PATH_MAX];
	char *p;
	size_t len;

	len = strlen(path);
	if (len == 0 || len >= sizeof(tmp))
		return -1;
	memcpy(tmp, path, len + 1);

	if (tmp[len - 1] == '/')
		tmp[len - 1] = '\0';

	for (p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0777) && errno != EEXIST)
				return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, 0777) && errno != EEXIST)
		return -1;
	return 0;
}

static char *extract_derive_img_basename(const char *img_path)
{
	char *copy, *base, *dot, *result;

	copy = strdup(img_path);
	if (!copy)
		return NULL;

	base = strrchr(copy, '/');
	base = base ? base + 1 : copy;

	dot = strchr(base, '.');
	if (dot)
		*dot = '\0';

	result = strdup(base);
	free(copy);
	return result;
}

int f2fs_extract_init(const char *out_dir, const char *img_path)
{
	char path[PATH_MAX];

	if (!out_dir || !out_dir[0] || !img_path)
		return -1;

	extract_img_basename = extract_derive_img_basename(img_path);
	if (!extract_img_basename)
		return -1;

	/* <out_dir>/<image_basename> */
	if (snprintf(path, sizeof(path), "%s/%s",
		     out_dir, extract_img_basename) >= (int)sizeof(path))
		goto err;
	extract_out_dir = strdup(path);
	if (!extract_out_dir)
		goto err;
	if (extract_mkdirs(extract_out_dir)) {
		MSG(0, "Failed to create output directory %s\n",
			extract_out_dir);
		goto err;
	}

	/* <out_dir>/config */
	if (snprintf(path, sizeof(path), "%s/config", out_dir)
	    >= (int)sizeof(path))
		goto err;
	extract_config_dir = strdup(path);
	if (!extract_config_dir)
		goto err;
	if (extract_mkdirs(extract_config_dir)) {
		MSG(0, "Failed to create output directory %s\n",
			extract_config_dir);
		goto err;
	}

	/* <out_dir>/config/<image_basename>_fs_config */
	if (snprintf(path, sizeof(path), "%s/%s_fs_config",
		     extract_config_dir, extract_img_basename)
	    >= (int)sizeof(path))
		goto err;
	extract_fs_config_fp = fopen(path, "w");
	if (!extract_fs_config_fp) {
		MSG(0, "Failed to open %s\n", path);
		goto err;
	}

	/* <out_dir>/config/<image_basename>_file_contexts */
	if (snprintf(path, sizeof(path), "%s/%s_file_contexts",
		     extract_config_dir, extract_img_basename)
	    >= (int)sizeof(path))
		goto close_fs_config;
	extract_file_contexts_fp = fopen(path, "w");
	if (!extract_file_contexts_fp) {
		MSG(0, "Failed to open %s\n", path);
		goto close_fs_config;
	}

	extract_cur_path_len = 0;
	extract_cur_path[0] = '\0';
	return 0;

close_fs_config:
	fclose(extract_fs_config_fp);
	extract_fs_config_fp = NULL;
err:
	free(extract_out_dir);
	free(extract_config_dir);
	free(extract_img_basename);
	extract_out_dir = NULL;
	extract_config_dir = NULL;
	extract_img_basename = NULL;
	return -1;
}

void f2fs_extract_finish(void)
{
	if (extract_fs_config_fp) {
		fclose(extract_fs_config_fp);
		extract_fs_config_fp = NULL;
	}
	if (extract_file_contexts_fp) {
		fclose(extract_file_contexts_fp);
		extract_file_contexts_fp = NULL;
	}
	free(extract_out_dir);
	free(extract_config_dir);
	free(extract_img_basename);
	extract_out_dir = NULL;
	extract_config_dir = NULL;
	extract_img_basename = NULL;
}

static void dump_file(struct f2fs_sb_info *sbi, struct node_info *ni,
				struct f2fs_node *node_blk, char *path)
{
	struct f2fs_inode *inode = &node_blk->i;
	int ret;

	c.dump_fd = open(path, O_TRUNC|O_CREAT|O_RDWR, 0666);
	ASSERT(c.dump_fd >= 0);

	/* dump file's data */
	dump_inode_blk(sbi, ni->ino, node_blk);

	/* adjust file size */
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
		pushed = extract_path_push(path);
	}
	/* dump folder data */
	dump_inode_blk(sbi, ni->ino, node_blk);
	if (!is_root) {
		ASSERT(chdir("..") == 0);
		if (pushed)
			extract_path_pop();
	}
}

static int dump_filesystem(struct f2fs_sb_info *sbi, struct node_info *ni,
				struct f2fs_node *node_blk, int force, char *base_path,
				bool is_base, bool allow_folder, char *dirent_name)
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

	if ((!S_ISREG(imode) && !S_ISLNK(imode) && !(S_ISDIR(imode) && allow_folder))) {
		MSG(force, "Not a valid file type\n\n");
		return -1;
	}
	if (!is_root && !dirent_name && (i_namelen == 0 || i_namelen > F2FS_NAME_LEN)) {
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

	/* dump file's data */
	if (c.show_file_map)
		return dump_inode_blk(sbi, ni->ino, node_blk);

	printf("Do you want to dump this %s into %s/? [Y/N] ",
			S_ISDIR(imode) ? "folder" : "file",
			base_path);
	ret = scanf("%s", ans);
	ASSERT(ret >= 0);

	if (!strcasecmp(ans, "y")) {
dump:
		if (is_base) {
			char *dump_dir = extract_out_dir ? extract_out_dir
							 : base_path;

			ASSERT(getcwd(path, sizeof(path)) != NULL);
#if defined(__MINGW32__)
			ret = mkdir(dump_dir);
#else
			ret = mkdir(dump_dir, 0777);
#endif

			ASSERT(ret == 0 || errno == EEXIST);
			ASSERT(chdir(dump_dir) == 0);
		}

		/* make a file */
		if (!is_root) {
			/* The i_name name may be out of date. Prefer dirent_name */
			if (dirent_name) {
				name = dirent_name;
			} else  {
				strncpy(i_name, (const char *)inode->i_name, i_namelen);
				i_name[i_namelen] = 0;
				name = i_name;
			}
		}

		if (extract_out_dir)
			extract_record_inode(sbi, node_blk, name, is_root);

		if (S_ISREG(imode)) {
			dump_file(sbi, ni, node_blk, name);
		} else if (S_ISDIR(imode)) {
			dump_folder(sbi, ni, node_blk, name, is_root);
		} else {
			dump_link(sbi, ni, node_blk, name);
		}

#if !defined(__MINGW32__)
		/* fix up mode/owner */
		if (c.preserve_perms) {
			if (is_root) {
				name = i_name;
				strncpy(name, ".", 2);
			}
			if (!S_ISLNK(imode))
				ASSERT(chmod(name, imode) == 0);
			ASSERT(lchown(name, inode->i_uid, inode->i_gid) == 0);
		}
#endif
		if (is_base)
			ASSERT(chdir(path) == 0);
	}
	return 0;
}

bool is_sit_bitmap_set(struct f2fs_sb_info *sbi, u32 blk_addr)
{
	struct seg_entry *se;
	u32 offset;

	se = get_seg_entry(sbi, GET_SEGNO(sbi, blk_addr));
	offset = OFFSET_IN_SEG(sbi, blk_addr);

	return f2fs_test_bit(offset,
			(const char *)se->cur_valid_map) != 0;
}

void dump_node_scan_disk(struct f2fs_sb_info *sbi, nid_t nid)
{
	struct f2fs_node *node_blk;
	pgoff_t blkaddr;
	int ret;
	pgoff_t start_blkaddr = SM_I(sbi)->main_blkaddr;
	pgoff_t end_blkaddr = start_blkaddr +
		(SM_I(sbi)->main_segments << sbi->log_blocks_per_seg);

	node_blk = calloc(F2FS_BLKSIZE, 1);
	ASSERT(node_blk);
	MSG(0, "Info: scan all nid: %u from block_addr [%lu: %lu]\n",
			nid, start_blkaddr, end_blkaddr);

	for (blkaddr = start_blkaddr; blkaddr < end_blkaddr; blkaddr++) {
		struct seg_entry *se = get_seg_entry(sbi, GET_SEGNO(sbi, blkaddr));
		if (se->type < CURSEG_HOT_NODE)
			continue;

		ret = dev_read_block(node_blk, blkaddr);
		ASSERT(ret >= 0);
		if (le32_to_cpu(F2FS_NODE_FOOTER(node_blk)->ino) != nid ||
				le32_to_cpu(F2FS_NODE_FOOTER(node_blk)->nid) != nid)
			continue;
		MSG(0, "Info: nid: %u, blkaddr: %lu\n", nid, blkaddr);
		MSG(0, "node_blk.footer.flag [0x%x]\n", le32_to_cpu(F2FS_NODE_FOOTER(node_blk)->flag));
		MSG(0, "node_blk.footer.cp_ver [%x]\n", (u32)(cpver_of_node(node_blk)));
		print_inode_info(sbi, node_blk, 0);
	}

	free(node_blk);
}

int dump_node(struct f2fs_sb_info *sbi, nid_t nid, int force, char *base_path, int base, int allow_folder, char *dirent_name)
{
	struct node_info ni;
	struct f2fs_node *node_blk;
	int ret = 0;

	get_node_info(sbi, nid, &ni);

	node_blk = calloc(F2FS_BLKSIZE, 1);
	ASSERT(node_blk);

	DBG(1, "Node ID               [0x%x]\n", nid);
	DBG(1, "nat_entry.block_addr  [0x%x]\n", ni.blk_addr);
	DBG(1, "nat_entry.version     [0x%x]\n", ni.version);
	DBG(1, "nat_entry.ino         [0x%x]\n", ni.ino);

	if (!f2fs_is_valid_blkaddr(sbi, ni.blk_addr, DATA_GENERIC)) {
		MSG(force, "Invalid node blkaddr: %u\n\n", ni.blk_addr);
		goto out;
	}

	dev_read_block(node_blk, ni.blk_addr);

	if (!is_sit_bitmap_set(sbi, ni.blk_addr))
		MSG(force, "Invalid sit bitmap, %u\n\n", ni.blk_addr);

	DBG(1, "node_blk.footer.ino [0x%x]\n", le32_to_cpu(F2FS_NODE_FOOTER(node_blk)->ino));
	DBG(1, "node_blk.footer.nid [0x%x]\n", le32_to_cpu(F2FS_NODE_FOOTER(node_blk)->nid));

	if (le32_to_cpu(F2FS_NODE_FOOTER(node_blk)->ino) == ni.ino &&
			le32_to_cpu(F2FS_NODE_FOOTER(node_blk)->nid) == ni.nid) {
		if (!c.show_file_map)
			print_node_info(sbi, node_blk, force);

		if (ni.ino == ni.nid)
			ret = dump_filesystem(sbi, &ni, node_blk, force, base_path, base, allow_folder, dirent_name);
	} else {
		print_node_info(sbi, node_blk, force);
		MSG(force, "Invalid (i)node block\n\n");
	}
out:
	free(node_blk);
	return ret;
}

static void dump_node_from_blkaddr(struct f2fs_sb_info *sbi, u32 blk_addr)
{
	struct f2fs_node *node_blk;
	int ret;

	node_blk = calloc(F2FS_BLKSIZE, 1);
	ASSERT(node_blk);

	ret = dev_read_block(node_blk, blk_addr);
	ASSERT(ret >= 0);

	if (c.dbg_lv > 0)
		print_node_info(sbi, node_blk, 0);
	else
		print_inode_info(sbi, node_blk, 1);

	free(node_blk);
}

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

static void dump_data_offset(u32 blk_addr, int ofs_in_node)
{
	struct f2fs_node *node_blk;
	unsigned int bidx;
	unsigned int node_ofs;
	int ret;

	node_blk = calloc(F2FS_BLKSIZE, 1);
	ASSERT(node_blk);

	ret = dev_read_block(node_blk, blk_addr);
	ASSERT(ret >= 0);

	node_ofs = ofs_of_node(node_blk);

	bidx = start_bidx_of_node(node_ofs, node_blk);
	bidx +=  ofs_in_node;

	setlocale(LC_ALL, "");
	MSG(0, " - Data offset       : 0x%x (BLOCK), %'u (bytes)\n",
				bidx, bidx * F2FS_BLKSIZE);
	free(node_blk);
}

static void dump_node_offset(u32 blk_addr)
{
	struct f2fs_node *node_blk;
	int ret;

	node_blk = calloc(F2FS_BLKSIZE, 1);
	ASSERT(node_blk);

	ret = dev_read_block(node_blk, blk_addr);
	ASSERT(ret >= 0);

	MSG(0, " - Node offset       : 0x%x\n", ofs_of_node(node_blk));
	free(node_blk);
}

static int has_dirent(u32 blk_addr, int is_inline, int *enc_name)
{
	struct f2fs_node *node_blk;
	int ret, is_dentry = 0;

	node_blk = calloc(F2FS_BLKSIZE, 1);
	ASSERT(node_blk);

	ret = dev_read_block(node_blk, blk_addr);
	ASSERT(ret >= 0);

	if (IS_INODE(node_blk) && S_ISDIR(le16_to_cpu(node_blk->i.i_mode)))
		is_dentry = 1;

	if (is_inline && !(node_blk->i.i_inline & F2FS_INLINE_DENTRY))
		is_dentry = 0;

	*enc_name = file_is_encrypt(&node_blk->i);

	free(node_blk);

	return is_dentry;
}

static void dump_dirent(u32 blk_addr, int is_inline, int enc_name)
{
	struct f2fs_dentry_ptr d;
	void *inline_dentry, *blk;
	int ret, i = 0;

	blk = calloc(F2FS_BLKSIZE, 1);
	ASSERT(blk);

	ret = dev_read_block(blk, blk_addr);
	ASSERT(ret >= 0);

	if (is_inline) {
		inline_dentry = inline_data_addr((struct f2fs_node *)blk);
		make_dentry_ptr(&d, blk, inline_dentry, 2);
	} else {
		make_dentry_ptr(&d, NULL, blk, 1);
	}

	DBG(1, "%sDentry block:\n", is_inline ? "Inline " : "");

	while (i < d.max) {
		struct f2fs_dir_entry *de;
		char en[F2FS_PRINT_NAMELEN];
		u16 name_len;
		int enc;

		if (!test_bit_le(i, d.bitmap)) {
			i++;
			continue;
		}

		de = &d.dentry[i];

		if (!de->name_len) {
			i++;
			continue;
		}

		name_len = le16_to_cpu(de->name_len);
		enc = enc_name;

		if (de->file_type == F2FS_FT_DIR) {
			if ((d.filename[i][0] == '.' && name_len == 1) ||
				(d.filename[i][0] == '.' &&
				d.filename[i][1] == '.' && name_len == 2)) {
				enc = 0;
			}
		}

		pretty_print_filename(d.filename[i], name_len, en, enc);

		DBG(1, "bitmap pos[0x%x] name[%s] len[0x%x] hash[0x%x] ino[0x%x] type[0x%x]\n",
				i, en,
				name_len,
				le32_to_cpu(de->hash_code),
				le32_to_cpu(de->ino),
				de->file_type);

		i += GET_DENTRY_SLOTS(name_len);
	}

	free(blk);
}

int dump_info_from_blkaddr(struct f2fs_sb_info *sbi, u32 blk_addr)
{
	nid_t nid;
	int type;
	struct f2fs_summary sum_entry;
	struct node_info ni, ino_ni;
	int enc_name;
	int ret = 0;

	MSG(0, "\n== Dump data from block address ==\n\n");

	if (blk_addr < SM_I(sbi)->seg0_blkaddr) {
		MSG(0, "\nFS Reserved Area for SEG #0: ");
		ret = -EINVAL;
	} else if (blk_addr < SIT_I(sbi)->sit_base_addr) {
		MSG(0, "\nFS Metadata Area: ");
		ret = -EINVAL;
	} else if (blk_addr < NM_I(sbi)->nat_blkaddr) {
		MSG(0, "\nFS SIT Area: ");
		ret = -EINVAL;
	} else if (blk_addr < SM_I(sbi)->ssa_blkaddr) {
		MSG(0, "\nFS NAT Area: ");
		ret = -EINVAL;
	} else if (blk_addr < SM_I(sbi)->main_blkaddr) {
		MSG(0, "\nFS SSA Area: ");
		ret = -EINVAL;
	} else if (blk_addr > __end_block_addr(sbi)) {
		MSG(0, "\nOut of address space: ");
		ret = -EINVAL;
	}

	if (ret) {
		MSG(0, "User data is from 0x%x to 0x%x\n\n",
			SM_I(sbi)->main_blkaddr,
			__end_block_addr(sbi));
		return ret;
	}

	if (!is_sit_bitmap_set(sbi, blk_addr))
		MSG(0, "\nblkaddr is not valid\n");

	type = get_sum_entry(sbi, blk_addr, &sum_entry);
	nid = le32_to_cpu(sum_entry.nid);

	get_node_info(sbi, nid, &ni);

	DBG(1, "Note: blkaddr = main_blkaddr + segno * 512 + offset\n");
	DBG(1, "Block_addr            [0x%x]\n", blk_addr);
	DBG(1, " - Segno              [0x%x]\n", GET_SEGNO(sbi, blk_addr));
	DBG(1, " - Offset             [0x%x]\n", OFFSET_IN_SEG(sbi, blk_addr));
	DBG(1, "SUM.nid               [0x%x]\n", nid);
	DBG(1, "SUM.type              [%s]\n", type >= 0 ?
						seg_type_name[type] :
						"Broken");
	DBG(1, "SUM.version           [%d]\n", sum_entry.version);
	DBG(1, "SUM.ofs_in_node       [0x%x]\n", sum_entry.ofs_in_node);
	DBG(1, "NAT.blkaddr           [0x%x]\n", ni.blk_addr);
	DBG(1, "NAT.ino               [0x%x]\n", ni.ino);

	get_node_info(sbi, ni.ino, &ino_ni);

	/* inode block address */
	if (ni.blk_addr == NULL_ADDR || ino_ni.blk_addr == NULL_ADDR) {
		MSG(0, "FS Userdata Area: Obsolete block from 0x%x\n",
			blk_addr);
		return -EINVAL;
	}

	/* print inode */
	if (c.dbg_lv > 0)
		dump_node_from_blkaddr(sbi, ino_ni.blk_addr);

	if (type == SEG_TYPE_CUR_DATA || type == SEG_TYPE_DATA) {
		MSG(0, "FS Userdata Area: Data block from 0x%x\n", blk_addr);
		MSG(0, " - Direct node block : id = 0x%x from 0x%x\n",
					nid, ni.blk_addr);
		MSG(0, " - Inode block       : id = 0x%x from 0x%x\n",
					ni.ino, ino_ni.blk_addr);
		dump_node_from_blkaddr(sbi, ino_ni.blk_addr);
		dump_data_offset(ni.blk_addr,
			le16_to_cpu(sum_entry.ofs_in_node));

		if (has_dirent(ino_ni.blk_addr, 0, &enc_name))
			dump_dirent(blk_addr, 0, enc_name);
	} else {
		MSG(0, "FS Userdata Area: Node block from 0x%x\n", blk_addr);
		if (ni.ino == ni.nid) {
			MSG(0, " - Inode block       : id = 0x%x from 0x%x\n",
					ni.ino, ino_ni.blk_addr);
			dump_node_from_blkaddr(sbi, ino_ni.blk_addr);

			if (has_dirent(ino_ni.blk_addr, 1, &enc_name))
				dump_dirent(blk_addr, 1, enc_name);
		} else {
			MSG(0, " - Node block        : id = 0x%x from 0x%x\n",
					nid, ni.blk_addr);
			MSG(0, " - Inode block       : id = 0x%x from 0x%x\n",
					ni.ino, ino_ni.blk_addr);
			dump_node_from_blkaddr(sbi, ino_ni.blk_addr);
			dump_node_offset(ni.blk_addr);
		}
	}

	return 0;
}

/**
 * extract.c
 *
 * Standalone F2FS image extractor.  Extracts the contents of an F2FS
 * filesystem image into <out_dir>/<image_basename>/ while producing
 * Android-style metadata files under <out_dir>/config/:
 *
 *     <image_basename>_fs_config      (uid, gid and mode for every inode)
 *     <image_basename>_file_contexts  (SELinux labels from security.selinux)
 *
 * This is a self-contained program that does not depend on main.c; it links
 * only against the F2FS definitions provided by the shared fsck sources.
 *
 * Copyright (C) 2026  The Android Open Source Project.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "fsck.h"
#include <getopt.h>
#include <limits.h>

struct f2fs_fsck gfsck;

INIT_FEATURE_TABLE;

static char *absolute_path(const char *file)
{
	char cwd[PATH_MAX];
	char *ret;
	size_t n;

	if (file[0] == '/')
		return strdup(file);

	if (getcwd(cwd, sizeof(cwd)) == NULL) {
		fprintf(stderr, "Failed to getcwd\n");
		exit(EXIT_FAILURE);
	}

	n = strlen(cwd) + 1 + strlen(file) + 1;
	ret = malloc(n);
	if (ret)
		snprintf(ret, n, "%s/%s", cwd, file);
	return ret;
}

static void extract_usage(void)
{
	MSG(0, "\nUsage: extract.f2fs [options] device\n");
	MSG(0, "[options]:\n");
	MSG(0, "  -d debug level [default:0]\n");
	MSG(0, "  -o output directory (files into <out>/<image>/, metadata\n");
	MSG(0, "     into <out>/config/<image>_fs_config and _file_contexts)\n");
	MSG(0, "  -V print the version number and exit\n");

	exit(1);
}

int main(int argc, char **argv)
{
	struct f2fs_sb_info *sbi;
	char *out_dir = NULL;
	const char *option_string = "d:o:V";
	int option;
	int ret = 0, ret2;

	f2fs_init_configuration();

	c.func = DUMP;

	while ((option = getopt(argc, argv, option_string)) != EOF) {
		switch (option) {
		case 'd':
			c.dbg_lv = atoi(optarg);
			MSG(0, "Info: Debug level = %d\n", c.dbg_lv);
			break;
		case 'o':
			out_dir = absolute_path(optarg);
			if (!out_dir) {
				MSG(0, "\tError: Out of memory\n");
				exit(1);
			}
			break;
		case 'V':
			show_version("extract.f2fs");
			exit(0);
		default:
			extract_usage();
		}
	}

	if (optind >= argc) {
		MSG(0, "\tError: Device not specified\n");
		extract_usage();
	}

	if (!out_dir) {
		MSG(0, "\tError: Missing output directory (-o)\n");
		extract_usage();
	}

	c.devices[0].path = strdup(argv[optind]);
	if (argc > (optind + 1)) {
		MSG(0, "\tError: Unknown argument %s\n", argv[optind]);
		extract_usage();
	}

	/* Get device */
	if (f2fs_get_device_info() < 0 || f2fs_get_f2fs_info() < 0) {
		MSG(0, "\tError: Failed to get device info\n");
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

	if (f2fs_extract_init(out_dir, c.devices[0].path)) {
		MSG(0, "\tError: Failed to initialize extraction into %s\n",
			out_dir);
		ret = -1;
		goto out_err;
	}

	/* walk the whole filesystem tree from the root inode and record
	 * fs_config and file_contexts entries for every node */
	dump_node(sbi, sbi->root_ino_num, 1, out_dir, 1, 1, NULL);

	f2fs_extract_finish();

	f2fs_do_umount(sbi);

	ret2 = f2fs_finalize_device();
	if (ret2)
		return ret2;

	free(out_dir);
	return 0;

out_err:
	if (sbi->ckpt)
		free(sbi->ckpt);
	if (sbi->raw_super)
		free(sbi->raw_super);
quick_err:
	f2fs_release_sparse_resource();
	free(out_dir);
	return ret;
}