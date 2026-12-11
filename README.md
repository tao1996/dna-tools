# DNA-Android 镜像工具集

> **语言 / Language**：简体中文 ｜ [English](README_EN.md)

`dna` 是一个把多个 Android 镜像处理工具整合到单个可执行文件里的命令行程序，采用「主程序 + 子命令」的分发方式。作者：tao1996，版本：1.0.0。

它覆盖了从镜像识别、解包/打包、文件系统修补，到 sparse 转换、动态分区（super）拆解、OTA dat 还原等一整套 Android 镜像处理流程。

---

## 快速开始

```bash
# 查看帮助
dna help            # 或 dna -h / dna --help

# 查看版本
dna version         # 或 dna -v / dna --version

# 通用调用形式
dna <command> [args...]
```

不带任何参数运行会打印帮助并返回退出码 1。传入未知子命令会提示 `'xxx' is not a valid subcommand` 并列出可用命令。

---

## 子命令总览

| 子命令 | 说明 |
|---|---|
| `unzip` | 解压 ZIP |
| `gettype` | 读取文件格式 |
| `getsize` | 读取目录大小（`du -sb` 语义） |
| `fspatch` | 修补 / 补全 `fs_config` |
| `extract` | 分解镜像（ext / erofs / f2fs / boot / sparse） |
| `repack_boot` | 合成 boot / vendor_boot 镜像 |
| `sdat2img` | 还原 `new.dat` / `new.dat.br` 为 raw 镜像 |
| `mke2fs` | 合成 ext4 镜像 |
| `mkerofs` | 合成 erofs 镜像 |
| `lpunpack` | 分解 super（动态分区）镜像 |
| `lpmake` | 合成 super（动态分区）镜像 |
| `img2simg` | raw 镜像转 sparse 镜像 |
| `simg2img` | sparse 镜像转 raw 镜像 |

> 其中 `mke2fs`、`mkerofs`、`lpmake`、`unzip` 由外部工具实现并链接进主程序（源码树内不含其实现）；其余子命令的源码均在本仓库中。

---

## 子命令详解

### gettype — 读取文件格式

```bash
dna gettype <file>
```

读取文件头魔数，输出格式名称，例如 `boot`、`vendor_boot`、`ext`、`erofs`、`f2fs`、`sparse`、`super`、`avb`、`dtbo`、`gzip`、`xz`、`zstd`、`lz4` 等；无法识别时输出 `raw`。

### getsize — 读取目录大小

```bash
dna getsize [dir ...]
```

按 `du -sb` 语义递归统计目录内所有文件的字节数并逐行输出。不带参数时统计当前目录 `.`。

### extract — 分解镜像

```bash
dna extract -i <image> -o <outdir> [-t <format>]
```

| 参数 | 说明 |
|---|---|
| `-i <image>` | 输入镜像路径（必填） |
| `-o <outdir>` | 输出目录（必填） |
| `-t <format>` | 强制指定格式，默认自动检测；可选 `sparse` / `boot` / `erofs` / `ext` / `f2fs` |

支持的格式：

- **ext / ext2 / ext3 / ext4** — 解出文件系统内容
- **erofs** — 解出文件系统内容
- **f2fs** — 解出文件系统内容
- **boot / vendor_boot** — 解出 ramdisk、内核等（cpio 以 root 属主解包，修复非 root 环境下权限/链接丢失问题）
- **sparse** — 先转成 `<image>.raw`（保留在输入镜像旁），再按真实格式递归解包

行为说明：

- 解包前会清理**该镜像自己的**历史输出目录，避免二次解包时 erofs 的 `O_EXCL`、`symlink()/mknod()` 因文件已存在而失败；共享的 `config/` 目录不受影响。
- 解包成功后写入元数据文件 `config/<镜像名>_info`（见下文「输出元数据」）。

### repack_boot — 合成 boot / vendor_boot

```bash
dna repack_boot -i <src.img> -o <out.img> [-d <indir>] [-k]
```

| 参数 | 说明 |
|---|---|
| `-i <src.img>` | 原始 boot 镜像（用于保留头部信息，支持绝对路径） |
| `-o <out.img>` | 输出镜像路径（支持绝对路径） |
| `-d <indir>` | 解包后的文件目录，默认当前目录 |
| `-k` | 跳过压缩 |

### fspatch — 修补 fs_config

```bash
dna fspatch <dirpath> <fs_config>
```

扫描 `<dirpath>` 目录树，将缺失的路径按默认规则补进 `<fs_config>`（原地覆盖写回）。`fs_config` 每行格式：

```
<path> <uid> <gid> <mode> [<capabilities>]
```

- 所有字段按字符串原样读写，不做数值转换；第 5 列为 capabilities（可带或不带 `capabilities=` 前缀）。
- 以空格开头的行代表根目录 `/`。
- **合并语义**：原有条目全部原样保留（即使路径已不存在），只为未覆盖的新路径补默认值——不裁剪原表。
- 默认值规则：目录 `0:0 0755`；普通文件 `0:0 0644`；路径中含 `bin` / `sbin` / `xbin` **路径组件**的文件 `0:2000 0755`（按组件精确匹配，不会误判 `binary/` 等）。

### sdat2img — 还原 new.dat

```bash
dna sdat2img <transfer.list> <input.new.dat[.br]> [output.img]
```

把 Android 的稀疏数据文件还原为 raw 镜像，是 `img2sdat` 的逆过程。

- `transfer.list` — `img2sdat` 生成的传输列表
- `input.new.dat` — 明文稀疏数据文件
- `input.new.dat.br` — Brotli 压缩的稀疏数据文件（按 `.br` 后缀自动识别）
- `output.img` — 输出镜像；省略时从输入派生（`system.new[.dat]` → `system.img`）

**分段流式读取**：设备常把一个大 `new.dat` 切分成主文件（第 0 段）加 `.1`、`.2` … `.99` 续段。程序在源码内部自动检测这些分段，逐个读取并拼接成连续字节流，**不需要先 `cat` 合并成临时文件**，也不占用双倍磁盘空间；不存在分段时按单文件处理。支持 Brotli 流式解压。

### simg2img — sparse 转 raw

```bash
dna simg2img <sparse_image_files> <raw_image_file>
```

可接收一个或多个 sparse 输入文件，合并转换为一个 raw 镜像。另提供 `simg2img_convert(const char *image, const char *out)` 入口供其他子程序（如 `extract`）调用。

### img2simg — raw 转 sparse

```bash
dna img2simg [-s] <raw_image_file> <sparse_image_file> [<block_size>]
```

| 参数 | 说明 |
|---|---|
| `-s` | 使用 hole（打洞）模式生成 sparse |
| `<block_size>` | 可选，需 ≥1024 且能被 4 整除 |

另提供 `img2simg_convert_ex()` 供其他子程序调用。

### lpunpack — 分解 super

```bash
dna lpunpack [options] SUPER_IMAGE [OUTPUT_DIR]
```

从 super（动态分区）镜像中提取分区镜像。默认输出目录为当前目录 `.`。

| 选项 | 说明 |
|---|---|
| `-i, --image=IMAGE` | 附加的 super 镜像文件，可多次指定（跨多个 super 分区时） |
| `-p, --partition=NAME` | 只提取指定分区，可多次指定；支持逗号 / 空格分隔多个名字（如 `-p system,odm`） |
| `-S, --slot=NUM` | 槽位号，默认 0 |
| `-l, --list` | 仅列出分区信息后退出 |

- 自动跳过大小为 0 的分区。
- 输出文件名会去掉 `_a` / `_b` 槽位后缀。
- 列表输出格式为 `name|name.img (size)`。

### lpmake — 合成 super

```bash
dna lpmake ...
```

由外部工具实现，用于把分区镜像打包成 super 镜像。

### mke2fs / mkerofs — 合成文件系统镜像

```bash
dna mke2fs ...     # 合成 ext4
dna mkerofs ...    # 合成 erofs
```

由外部工具实现，分别用于合成 ext4、erofs 文件系统镜像。

### unzip — 解压 ZIP

```bash
dna unzip ...
```

由外部工具实现，用于解压 ZIP 压缩包。

---

## 输出元数据：`config/<镜像名>_info`

`extract` 解包成功后会在 `<outdir>/config/` 下写入 `<镜像名>_info`，内容格式：

- **第 1 行**：镜像类型，如 `ext` / `erofs` / `f2fs` / `boot` / `vendor_boot`
- **第 2 行**：字节数，**仅** ext / erofs / f2fs 写入
  - ext — 原始镜像文件大小
  - erofs / f2fs — 解包目录大小（`du -sb` 语义）
  - boot / vendor_boot — 不写第二行

镜像名取自输入路径的文件名（截止到第一个 `.`）。写入失败是非致命的，不影响解包本身。


## 许可与致谢

本项目整合了以下项目的代码，并在此基础上做了裁剪与功能增强：

- [sdat2img](https://github.com/blackeangel/utils/blob/main/src/sdat2img.cpp)
- [aosp-platform](https://android.googlesource.com/platform)
- [magiskboot](https://github.com/topjohnwu/Magisk)