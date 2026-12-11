/*
 * extract_common.c --- helpers shared by the ext4 / erofs / f2fs extractors.
 *
 * See extract_common.h for the contract of each function.
 */
#define _GNU_SOURCE
#include "extract_common.h"

#include <errno.h>
#include <fts.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* --------------------------------------------------------------------- */
/* path helpers                                                          */
/* --------------------------------------------------------------------- */
int cmd_getsize(int argc, char **argv)
{
    if (argc < 2) {
        printf("%llu\t.\n", extract_dir_size("."));
        return 0;
    }

    for (int i = 1; i < argc; i++)
        printf("%llu\n", extract_dir_size(argv[i]));

    return 0;
}


char *extract_absolute_path(const char *path)
{
	char cwd[PATH_MAX];
	char *ret;
	size_t n;

	if (!path || !path[0])
		return NULL;

	if (path[0] == '/')
		return strdup(path);

	if (!getcwd(cwd, sizeof(cwd)))
		return NULL;

	n = strlen(cwd) + 1 + strlen(path) + 1;
	ret = malloc(n);
	if (ret)
		snprintf(ret, n, "%s/%s", cwd, path);
	return ret;
}

char *extract_derive_img_basename(const char *img_path)
{
	char *copy;
	char *base;
	char *dot;
	char *result;

	if (!img_path || !img_path[0])
		return NULL;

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

int extract_mkdirs(const char *path)
{
	char tmp[PATH_MAX];
	char *p;
	size_t len;

	if (!path)
		return -1;

	len = strlen(path);
	if (len == 0 || len >= sizeof(tmp))
		return -1;
	memcpy(tmp, path, len + 1);

	/* strip a single trailing slash so we don't try to mkdir("a/b/") */
	if (len > 1 && tmp[len - 1] == '/')
		tmp[len - 1] = '\0';

	/* walk the string, creating each intermediate component */
	for (p = tmp + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = '\0';
		if (mkdir(tmp, 0777) < 0 && errno != EEXIST)
			return -1;
		*p = '/';
	}

	if (mkdir(tmp, 0777) < 0 && errno != EEXIST)
		return -1;
	return 0;
}

/* --------------------------------------------------------------------- */
/* file_contexts escaping                                                */
/* --------------------------------------------------------------------- */

void extract_escape_context_path(char *dst, const char *src)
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

/* --------------------------------------------------------------------- */
/* security.capability                                                   */
/* --------------------------------------------------------------------- */

uint32_t extract_get_le32(const unsigned char *p)
{
	return (uint32_t)p[0]        |
	       ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16)|
	       ((uint32_t)p[3] << 24);
}

uint64_t extract_parse_capability(const unsigned char *value, size_t len)
{
	uint32_t magic_etc;
	uint32_t version;

	if (len < sizeof(uint32_t))
		return 0;

	magic_etc = extract_get_le32(value);
	version   = magic_etc & VFS_CAP_REVISION_MASK;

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

/* --------------------------------------------------------------------- */
/* directory size (du -sb semantics)                                     */
/* --------------------------------------------------------------------- */

/* ---- hard-link de-duplication hash table ---- */
struct ino_ent {
	dev_t dev;
	ino_t ino;
	struct ino_ent *next;
};

#define INO_HT_SIZE 4096
static struct ino_ent *ino_ht[INO_HT_SIZE];

/* return 1: already seen; 0: newly inserted */
static int ino_ht_add(dev_t dev, ino_t ino)
{
	unsigned long h = ((unsigned long)dev * 31UL + (unsigned long)ino) % INO_HT_SIZE;
	struct ino_ent *p = ino_ht[h];

	while (p) {
		if (p->dev == dev && p->ino == ino)
			return 1;
		p = p->next;
	}

	p = malloc(sizeof(*p));
	if (!p)
		return 1;
	p->dev = dev;
	p->ino = ino;
	p->next = ino_ht[h];
	ino_ht[h] = p;
	return 0;
}

unsigned long long extract_dir_size(const char *path)
{
	char *paths[2] = { (char *)path, NULL };
	FTS *fts;
	FTSENT *ent;
	unsigned long long total = 0;

	if (!path || !path[0])
		return 0;

	fts = fts_open(paths, FTS_PHYSICAL, NULL);
	if (!fts) {
		fprintf(stderr, "getsize: %s: %s\n", path, strerror(errno));
		return 0;
	}

	while ((ent = fts_read(fts)) != NULL) {
		const struct stat *sb = ent->fts_statp;

		if (ent->fts_info == FTS_DNR ||
		    ent->fts_info == FTS_ERR ||
		    ent->fts_info == FTS_NS) {
			fprintf(stderr, "getsize: %s: %s\n",
				ent->fts_path, strerror(ent->fts_errno));
			continue;
		}

		if (!sb)
			continue;

		/* hard-link de-dup: non-directories with nlink > 1 */
		if (!S_ISDIR(sb->st_mode) && sb->st_nlink > 1) {
			if (ino_ht_add(sb->st_dev, sb->st_ino))
				continue;
		}

		/* -b semantics: only REG and LNK contribute st_size */
		if (S_ISREG(sb->st_mode) || S_ISLNK(sb->st_mode)) {
			if (sb->st_size > 0)
				total += (unsigned long long)sb->st_size;
		}
	}

	fts_close(fts);
	return total;
}