// fspatch.cpp
//
// 用法: fspatch <dirpath> <fs_config>
//
// fs_config 每行格式:
//     <path> <uid> <gid> <mode> [<capabilities>]
// 所有字段均按字符串原样读入 / 原样写回，不做数值转换。
// 第 5 个字段是 capabilities（可带或不带 "capabilities=" 前缀）。
// 以空格开头的行代表根目录 "/"。

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct Entry {
    std::string path;               // 不含前导 '/'
    std::string uid;
    std::string gid;
    std::string mode;               // 原样保留，比如 "0755"
    std::string capabilities;       // 原样保留，比如 "capabilities=0x2000" 或 "0x2000"
    bool        has_capabilities = false;
};

// True only when a path COMPONENT is exactly "bin" / "sbin" / "xbin".
// Avoids the false positives of a plain substring search ("binary", "sbin_data").
bool has_bin_component(const std::string& path) {
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find('/', start);
        if (end == std::string::npos) end = path.size();
        const std::string part = path.substr(start, end - start);
        if (part == "bin" || part == "sbin" || part == "xbin")
            return true;
        if (end == path.size()) break;
        start = end + 1;
    }
    return false;
}

bool parse_line(const std::string& raw, Entry* out) {
    if (raw.empty()) return false;

    std::string line = raw;
    if (line[0] == ' ') line.insert(line.begin(), '/');  // 根目录的历史写法

    std::istringstream iss(line);
    std::vector<std::string> tokens;
    for (std::string t; iss >> t;) tokens.push_back(std::move(t));
    if (tokens.size() < 4) return false;

    // 去掉前导 '/'，与原 Python / canned_fs_config 一致
    std::string path = std::move(tokens[0]);
    if (!path.empty() && path[0] == '/') path.erase(0, 1);

    out->path = std::move(path);
    out->uid  = std::move(tokens[1]);
    out->gid  = std::move(tokens[2]);
    out->mode = std::move(tokens[3]);

    out->capabilities.clear();
    out->has_capabilities = false;
    if (tokens.size() > 4) {
        out->capabilities = std::move(tokens[4]);
        out->has_capabilities = true;
        // 后面 tokens[5..] 一律忽略（如 selabel=...）
    }
    return true;
}

// ==== 1. 读入已有的 fs_config ====
std::vector<Entry> scan_fs(const std::string& file) {
    std::vector<Entry> entries;
    std::ifstream in(file);
    if (!in) {
        std::cerr << "error: cannot open " << file << "\n";
        return entries;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        Entry e;
        if (parse_line(line, &e)) {
            entries.push_back(std::move(e));
        } else {
            std::cerr << "warning: ill-formed line: " << line << "\n";
        }
    }
    return entries;
}

// ==== 2. 扫描目录树 ====
std::vector<std::string> scan_fs_dir(const std::string& folder) {
    fs::path root = fs::absolute(fs::path(folder)).lexically_normal();
    const std::string base = root.filename().string();

    std::vector<std::string> out;
    out.push_back("/");
    out.push_back(base);

    std::error_code ec;
    fs::recursive_directory_iterator it(
            root, fs::directory_options::skip_permission_denied, ec);
    fs::recursive_directory_iterator end;
    while (it != end) {
        if (ec) { std::cerr << "warning: " << ec.message() << "\n"; ec.clear(); }
        fs::path rel = fs::relative(it->path(), root, ec);
        if (!ec) out.push_back(base + "/" + rel.generic_string());
        it.increment(ec);
        if (ec) {
            std::cerr << "warning: " << ec.message() << "\n";
            ec.clear();
            break;
        }
    }
    return out;
}

// ==== 3. 补全缺失条目 ====
std::vector<Entry> fs_patch(
        const std::unordered_map<std::string, Entry>& orig,
        const std::vector<std::string>& paths,
        const std::string& dirpath) {

    const fs::path parent =
            fs::absolute(fs::path(dirpath)).lexically_normal().parent_path();

    // Merge semantics: keep every original entry verbatim (even paths that
    // no longer exist in the directory tree), then add defaults for the
    // scanned paths that are not already covered.  Never prune.
    std::vector<Entry> result;
    result.reserve(orig.size() + paths.size());
    for (const auto& kv : orig)
        result.push_back(kv.second);

    for (const std::string& p : paths) {
        // Normalize to the key form parse_line uses (no leading '/', root == "").
        // The old code looked up "/" directly while orig stores root as "",
        // so the root entry never matched and its custom mode/uid were lost.
        const std::string key = (!p.empty() && p[0] == '/') ? p.substr(1) : p;
        if (orig.find(key) != orig.end())
            continue;   // already present, kept verbatim above

        Entry e;
        e.path = key;

        if (e.path.empty()) {               // root
            e.uid = "0"; e.gid = "0"; e.mode = "0755";
            result.push_back(std::move(e));
            continue;
        }

        const fs::path actual = parent / e.path;
        std::error_code ec;
        if (fs::is_directory(actual, ec)) {
            e.uid = "0"; e.gid = "0"; e.mode = "0755";
        } else if (fs::is_regular_file(actual, ec)) {
            const bool is_bin = has_bin_component(e.path);
            e.uid = "0";
            e.gid = is_bin ? "2000" : "0";
            e.mode = is_bin ? "0755" : "0644";
        } else {
            e.uid = "0"; e.gid = "0"; e.mode = "0644";
        }
        result.push_back(std::move(e));
    }
    return result;
}

// ==== 4. 排序输出 ====
int write_to_file(const std::string& file, std::vector<Entry> entries) {
    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b){ return a.path < b.path; });

    std::ofstream out(file, std::ios::trunc);
    if (!out) {
        std::cerr << "error: cannot write " << file << "\n";
        return -1;
    }

    for (const auto& e : entries) {
        // fs_config paths are stored without a leading '/' (parse_line strips
        // it on read).  Write them back the same way so existing entries like
        // "odm/etc" stay "odm/etc" instead of becoming "/odm/etc".
        // An empty path is the root entry and is written as "/".
        const std::string display =
                e.path.empty() ? std::string("/") : e.path;

        out << display << ' ' << e.uid << ' ' << e.gid << ' ' << e.mode;
        if (e.has_capabilities) out << ' ' << e.capabilities;
        out << '\n';
    }
    // Flush explicitly: errors in the stream buffer may only surface here.
    out.flush();
    if (!out) {
        std::cerr << "error: cannot write " << file << "\n";
        return -1;
    }
    return 0;
}

}  // namespace

int cmd_fspatch(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0] << " <dirpath> <fs_config>\n";
        return 1;
    }
    const std::string dirpath       = argv[1];
    const std::string fsconfig_path = argv[2];

    auto orig_entries = scan_fs(fsconfig_path);

    // 原 Python dict 语义：同 path 后者覆盖前者
    std::unordered_map<std::string, Entry> orig;
    orig.reserve(orig_entries.size() * 2);
    for (auto& e : orig_entries) orig[e.path] = std::move(e);

    auto paths   = scan_fs_dir(dirpath);
    auto patched = fs_patch(orig, paths, dirpath);

    return write_to_file(fsconfig_path, std::move(patched)) == 0 ? 0 : 1;
}