#include "dna.hpp"
#include <algorithm>
#include "extract_common.h"

#include <cstdio>
#include <cstdlib>
#include <vector>




#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

// ====== 各子命令声明 ======
int cmd_gettype(int argc, char **argv);
int cmd_extract(int argc, char **argv);
int cmd_fspatch(int argc, char** argv);
int cmd_sdat2img(int argc, char* argv[]);
int cmd_lpmake(int argc, char* argv[]);
int cmd_lpunpack(int argc, char* argv[]);
int cmd_img2simg(int argc, char *argv[]);
int cmd_simg2img(int argc, char *argv[]);
int cmd_repack_boot(int argc, char **argv);

//int cmd_hexpatch(int argc, char **argv);

// ====== 子命令表 ======

static const subcmd table[] = {
    { "zstd",   cmd_zstd,   "解压缩zstd" },
    { "gettype",   cmd_gettype,   "读取文件格式" },
    { "getsize",   cmd_getsize,   "读取文件格式" },
    { "fspatch",   cmd_fspatch,   "修补fs" },
    { "extract",   cmd_extract,   "分解image" },
    { "repack_boot",   cmd_repack_boot,   "合成boot vendor_boot image" },
    { "sdat2img", cmd_sdat2img, "分解dat or br" },
    { "mke2fs",     cmd_e2fsdroid,     "合成ext4" },
    { "resize2fs",     cmd_resize2fs,     "合成ext4" },
    { "mkerofs", cmd_mkerofs, "合成erofs" },
    { "lpunpack", cmd_lpunpack, "分解super" },
    { "lpmake", cmd_lpmake, "合成super" },
    { "img2simg", cmd_img2simg, "raw转simg" },
    { "simg2img", cmd_simg2img, "simg转raw" },
};

const subcmd *subcmd_table() { return table; }
size_t subcmd_count() { return sizeof(table) / sizeof(table[0]); }
/* ================= 通用工具 ================= */


// ====== 帮助 ======
static void dna_usage(const char *prog) {
    fprintf(stderr, "Usage: dna <command> [args...]\n\n");
    fprintf(stderr, "   DNA-Android By:tao1996\n\n");
    fprintf(stderr, "commands:\n");
    for (size_t i = 0; i < subcmd_count(); ++i) {
        fprintf(stderr, "  %-12.*s %.*s\n",
                (int) table[i].name.size(), table[i].name.data(),
                (int) table[i].desc.size(), table[i].desc.data());
    }
}


int main(int argc, char **argv) {
    if (argc < 2) {
        dna_usage(argv[0]);
        return 1;
    }

    std::string_view action = argv[1];

    // 内建 help
    if (action == "-h" || action == "--help" || action == "help") {
        dna_usage(argv[0]);
        return 0;
    }
    if (action == "-v" || action == "--version" || action == "version") {
        fprintf(stderr, "dna-tools 1.0.0\n");
        return 0;
    }

    // 查表分发
    for (size_t i = 0; i < subcmd_count(); ++i) {
        if (action == table[i].name) {
            // 传给子命令的 argv: 跳过主程序名和子命令名
            // argv[0] 仍用子命令名,方便子命令自己打印 usage
            return table[i].fn(argc - 1, argv + 1);
        }
    }

    fprintf(stderr, "%s: '%s' is not a valid subcommand.\n\n",
            argv[0], argv[1]);
    dna_usage(argv[0]);
    return 1;
}