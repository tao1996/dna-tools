#include <unistd.h>
#include <fcntl.h>
#include <libgen.h>
#include <sys/stat.h>   // 新增：提供 struct stat
#include <sys/types.h>
#include <algorithm>
#include "logging.hpp"  // 新增：提供 LOGE/PLOGE
#include "misc.hpp"     // 新增：提供 align_to、align_padding、mmap_data
#include "cpio.hpp"
using namespace std;


struct cpio_newc_header {
    char magic[6];
    char ino[8];
    char mode[8];
    char uid[8];
    char gid[8];
    char nlink[8];
    char mtime[8];
    char filesize[8];
    char devmajor[8];
    char devminor[8];
    char rdevmajor[8];
    char rdevminor[8];
    char namesize[8];
    char check[8];
} __attribute__((packed));

static uint32_t x8u(const char *hex) {
    uint32_t val, inpos = 8, outpos;
    char pattern[6];
    while (*hex == '0') {
        hex++;
        if (!--inpos) return 0;
    }
    sprintf(pattern, "%%%dx%%n", inpos);
    sscanf(hex, pattern, &val, &outpos);
    if (inpos != outpos)
        LOGE("bad cpio header\n");
    return val;
}

cpio_entry::cpio_entry(uint32_t mode) : mode(mode), uid(0), gid(0), filesize(0), data(nullptr) {}

cpio_entry::cpio_entry(const cpio_newc_header *h) :
mode(x8u(h->mode)), uid(x8u(h->uid)), gid(x8u(h->gid)), filesize(x8u(h->filesize)), data(nullptr)
{}

/* Scoped umask(0) so extraction is not affected by the caller's umask;
 * mirrors busybox cpio -i.  Restored on scope exit. */
struct umask_guard {
    mode_t old;
    explicit umask_guard(mode_t m) : old(umask(m)) {}
    ~umask_guard() { umask(old); }
    umask_guard(const umask_guard &) = delete;
    umask_guard &operator=(const umask_guard &) = delete;
};

void cpio::dump(const char *file) {
    fprintf(stderr, "Pack cpio: [%s]\n", file);
    dump(xfopen(file, "we"));
}

void cpio::extract_entry(const entry_map::value_type &e, const char *file) {
    unlink(file);
    rmdir(file);
    char *parent = dirname(file);
    xmkdirs(parent, 0755);
    /* Match busybox cpio -i -d: restore the archived permission bits
     * explicitly instead of letting the caller's umask mask them (a
     * 0777 entry otherwise becomes 0755 under the common umask 022). */
    if (S_ISDIR(e.second->mode)) {
        mode_t mode = e.second->mode & 0777;
        xmkdir(file, mode);
        chmod(file, mode);
    } else if (S_ISREG(e.second->mode)) {
        mode_t mode = e.second->mode & 0777;
        int fd = xopen(file, O_CREAT | O_WRONLY | O_TRUNC, mode);
        xwrite(fd, e.second->data, e.second->filesize);
        fchmod(fd, mode);
        fchown(fd, e.second->uid, e.second->gid);
        close(fd);
    } else if (S_ISLNK(e.second->mode) && e.second->filesize < 4096) {
        char target[4096];
        memcpy(target, e.second->data, e.second->filesize);
        target[e.second->filesize] = '\0';
        symlink(target, file);
        /* symlink() ignores its mode argument (always 0777); lchown is
         * deliberately skipped since it needs root, same as busybox. */
    }
}

void cpio::extract() {
    umask_guard guard(0);
    for (auto &e : entries)
        extract_entry(e, e.first.data());
}

bool cpio::extract(const char *name, const char *file) {
    auto it = entries.find(name);
    if (it != entries.end()) {
        extract_entry(*it, file);
        return true;
    }
    fprintf(stderr, "Cannot find the file entry [%s]\n", name);
    return false;
}

#define do_out(buf, len) pos += fwrite(buf, 1, len, out);
#define out_align() do_out(zeros, align_padding(pos, 4))

void cpio::dump(FILE *out) {
    size_t pos = 0;
    unsigned inode = 300000;
    char header[111];
    char zeros[4] = {0};
    for (auto &e : entries) {
        /* -R 0:0 equivalent: override owners lost during a non-root unpack */
        unsigned int uid = force_root ? 0 : e.second->uid;
        unsigned int gid = force_root ? 0 : e.second->gid;
        sprintf(header, "070701%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x",
                inode++,
                e.second->mode,
                uid,
                gid,
                1,
                0,
                e.second->filesize,
                0,
                0,
                0,
                0,
                (uint32_t) e.first.size() + 1,
                0
        );
        do_out(header, 110);
        do_out(e.first.data(), e.first.size() + 1);
        out_align();
        if (e.second->filesize) {
            do_out(e.second->data, e.second->filesize);
            out_align();
        }
    }
    sprintf(header, "070701%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x",
            inode++, 0755, 0, 0, 1, 0, 0, 0, 0, 0, 0, 11, 0);
    do_out(header, 110);
    do_out("TRAILER!!!\0", 11);
    out_align();
    fclose(out);
}

void cpio::load_cpio(const char *file) {
    auto m = mmap_data(file);
    load_cpio(reinterpret_cast<char *>(m.buf()), m.sz());
}

void cpio::insert(string_view name, cpio_entry *e) {
    auto it = entries.find(name);
    if (it != entries.end()) {
        it->second.reset(e);
    } else {
        entries.emplace(name, e);
    }
}

void cpio::add(mode_t mode, const char *name, const char *file) {
    auto m = mmap_data(file);
    auto e = new cpio_entry(S_IFREG | mode);
    e->filesize = m.sz();
    e->data = malloc(m.sz());
    memcpy(e->data, m.buf(), m.sz());
    insert(name, e);
}

void cpio::mkdir(mode_t mode, const char *name) {
    insert(name, new cpio_entry(S_IFDIR | mode));
}

void cpio::ln(const char *target, const char *name) {
    auto e = new cpio_entry(S_IFLNK);
    e->filesize = strlen(target);
    e->data = strdup(target);
    insert(name, e);
}

#define pos_align(p) p = align_to(p, 4)

void cpio::load_cpio(const char *buf, size_t sz) {
    size_t pos = 0;
    while (pos < sz) {
        auto hdr = reinterpret_cast<const cpio_newc_header *>(buf + pos);
        if (memcmp(hdr->magic, "070701", 6) != 0)
            LOGE("bad cpio header\n");
        pos += sizeof(cpio_newc_header);
        string_view name(buf + pos);
        pos += x8u(hdr->namesize);
        pos_align(pos);
        if (name == "." || name == "..")
            continue;
        if (name == "TRAILER!!!") {
            auto next = static_cast<const char *>(memmem(buf + pos, sz - pos, "070701", 6));
            if (next == nullptr)
                break;
            pos = next - buf;
            continue;
        }
        auto entry = new cpio_entry(hdr);
        entry->data = malloc(entry->filesize);
        memcpy(entry->data, buf + pos, entry->filesize);
        pos += entry->filesize;
        insert(name, entry);
        pos_align(pos);
    }
}

void cpio::extract_cpio(const char *dir) {
    xmkdirs(dir, 0755);
    umask_guard guard(0);
    for (auto &e : entries) {
        std::string path = std::string(dir) + "/" + e.first.data();
        extract_entry(e, path.data());
    }
}

void cpio::scan_dir(const std::string &root, const std::string &rel) {
    std::string abs = rel.empty() ? root : root + "/" + rel;
    DIR *d = opendir(abs.data());
    if (!d) return;
    std::vector<std::string> names;
    while (auto *de = readdir(d)) {
        if (de->d_name[0] == '.' &&
            (de->d_name[1] == '\0' ||
             (de->d_name[1] == '.' && de->d_name[2] == '\0')))
            continue;
        names.emplace_back(de->d_name);
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    for (auto &n : names) {
        std::string child_rel = rel.empty() ? n : rel + "/" + n;
        std::string child_abs = root + "/" + child_rel;
        struct stat st{};
        if (lstat(child_abs.data(), &st) != 0) continue;
        mode_t perm = st.st_mode & 0777;
        if (S_ISDIR(st.st_mode)) {
            mkdir(perm, child_rel.data());
            scan_dir(root, child_rel);
        } else if (S_ISLNK(st.st_mode)) {
            char buf[PATH_MAX];
            ssize_t n2 = readlink(child_abs.data(), buf, sizeof(buf) - 1);
            if (n2 < 0) continue;
            buf[n2] = '\0';
            ln(buf, child_rel.data());
        } else if (S_ISREG(st.st_mode)) {
            auto *e = new cpio_entry(S_IFREG | perm);
            e->uid      = st.st_uid;
            e->gid      = st.st_gid;
            e->filesize = st.st_size;
            if (st.st_size > 0) {
                e->data = malloc(st.st_size);
                int fd = open(child_abs.data(), O_RDONLY | O_CLOEXEC);
                if (fd >= 0) {
                    size_t rd = 0;
                    while (rd < (size_t)st.st_size) {
                        ssize_t k = read(fd, (char *)e->data + rd, st.st_size - rd);
                        if (k <= 0) break;
                        rd += k;
                    }
                    close(fd);
                }
            } else {
                e->data = nullptr;
            }
            insert(child_rel, e);
        }
    }
}

void cpio::load_dir(const char *dir) {
    if (access(dir, R_OK) != 0) return;
    scan_dir(dir, "");
    fprintf(stderr, "Load %zu entries from [%s]\n", entries.size(), dir);
}
