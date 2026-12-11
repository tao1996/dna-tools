#pragma once

#include <cstdio>
#include <cstring>
#include <string_view>
#include <vector>

// 每个子命令的签名:
//   argv[0] = 程序名, argv[1] = 子命令名, argv[2..] = 子命令参数
//   返回进程退出码
using subcmd_fn = int (*)(int argc, char **argv);

struct subcmd {
    std::string_view name;
    subcmd_fn fn;
    std::string_view desc;   // 用于 help
};

// 子命令表(在注册文件里定义)
const subcmd *subcmd_table();
size_t subcmd_count();