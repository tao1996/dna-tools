#pragma once
#include <stdint.h>
#include <string>
#include <memory>
#include <map>
#include <string_view>

struct cpio_newc_header;

struct cpio_entry {
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint32_t filesize;
    void *data;

    explicit cpio_entry(uint32_t mode = 0);
    explicit cpio_entry(const cpio_newc_header *h);
    ~cpio_entry() { free(data); }
};

class cpio {
public:
    struct StringCmp {
        using is_transparent = void;
        bool operator()(std::string_view a, std::string_view b) const {
            return a < b;
        }
    };
    using entry_map = std::map<std::string, std::unique_ptr<cpio_entry>, StringCmp>;

    void extract_cpio(const char *dir);
    void load_dir(const char *dir);

    void load_cpio(const char *file);
    void dump(const char *file);

    /* When enabled, dump() writes uid=gid=0 for every entry regardless of
     * the on-disk owner (equivalent to busybox cpio -R 0:0).  Useful when
     * ramdisk was unpacked as a non-root user and file owners were lost. */
    void force_root_owner(bool enable) { force_root = enable; }

    void extract();
    bool extract(const char *name, const char *file);

    void add(mode_t mode, const char *name, const char *file);
    void mkdir(mode_t mode, const char *name);
    void ln(const char *target, const char *name);

protected:
    entry_map entries;
    bool force_root = false;
    static void extract_entry(const entry_map::value_type &e, const char *file);

private:
    void dump(FILE *out);
    void insert(std::string_view name, cpio_entry *e);
    void scan_dir(const std::string &root, const std::string &rel);
    void load_cpio(const char *buf, size_t sz);
};
