# DNA-Android Image Toolkit

> **Language / 语言**：[简体中文](README.md) ｜ English

`dna` is a command-line program that consolidates multiple Android image-processing tools into a single executable, using a "main program + subcommands" dispatch model. Author: tao1996, version: 1.0.0.

It covers the full Android image workflow — from format detection and unpacking/repacking, filesystem config patching, sparse conversion, dynamic partition (super) extraction, to OTA dat restoration.

---

## Quick Start

```bash
# Show help
dna help            # or dna -h / dna --help

# Show version
dna version         # or dna -v / dna --version

# General usage
dna <command> [args...]
```

Running with no arguments prints the help and exits with code 1. An unknown subcommand prints `'xxx' is not a valid subcommand` and lists the available commands.

---

## Subcommand Overview

| Subcommand | Description |
|---|---|
| `unzip` | Extract ZIP archives |
| `gettype` | Detect image format |
| `getsize` | Report directory size (`du -sb` semantics) |
| `fspatch` | Patch / complete `fs_config` |
| `extract` | Unpack images (ext / erofs / f2fs / boot / sparse) |
| `repack_boot` | Repack boot / vendor_boot images |
| `sdat2img` | Restore `new.dat` / `new.dat.br` to a raw image |
| `mke2fs` | Build an ext4 image |
| `mkerofs` | Build an erofs image |
| `lpunpack` | Unpack super (dynamic partition) images |
| `lpmake` | Build super (dynamic partition) images |
| `img2simg` | Convert a raw image to sparse |
| `simg2img` | Convert a sparse image to raw |

> `mke2fs`, `mkerofs`, `lpmake`, and `unzip` are implemented by external tools linked into the main program (their source is not included in this tree); all other subcommands are implemented in this repository.

---

## Subcommand Details

### gettype — Detect image format

```bash
dna gettype <file>
```

Reads the file header magic and prints the format name, e.g. `boot`, `vendor_boot`, `ext`, `erofs`, `f2fs`, `sparse`, `super`, `avb`, `dtbo`, `gzip`, `xz`, `zstd`, `lz4`, etc. Prints `raw` when the format cannot be recognized.

### getsize — Report directory size

```bash
dna getsize [dir ...]
```

Recursively sums the byte size of all files under each directory (`du -sb` semantics) and prints one result per line. With no arguments it reports the current directory `.`.

### extract — Unpack an image

```bash
dna extract -i <image> -o <outdir> [-t <format>]
```

| Argument | Description |
|---|---|
| `-i <image>` | Input image path (required) |
| `-o <outdir>` | Output directory (required) |
| `-t <format>` | Force a format; auto-detected by default. Choices: `sparse` / `boot` / `erofs` / `ext` / `f2fs` |

Supported formats:

- **ext / ext2 / ext3 / ext4** — unpack filesystem contents
- **erofs** — unpack filesystem contents
- **f2fs** — unpack filesystem contents
- **boot / vendor_boot** — unpack ramdisk, kernel, etc. (cpio is unpacked with root ownership, fixing lost permissions/broken links in non-root environments)
- **sparse** — first converts to `<image>.raw` (kept next to the input image), then recursively unpacks based on the real format

Behavior notes:

- Before unpacking, it clears **that image's own** previous output tree, avoiding failures on re-extraction where erofs uses `O_EXCL` and `symlink()/mknod()` fail on existing entries. The shared `config/` directory is left untouched.
- On success it writes a metadata file `config/<image_name>_info` (see "Output Metadata" below).

### repack_boot — Repack boot / vendor_boot

```bash
dna repack_boot -i <src.img> -o <out.img> [-d <indir>] [-k]
```

| Argument | Description |
|---|---|
| `-i <src.img>` | Original boot image (used to preserve header info; absolute paths supported) |
| `-o <out.img>` | Output image path (absolute paths supported) |
| `-d <indir>` | Unpacked files directory; defaults to the current directory |
| `-k` | Skip compression |

### fspatch — Patch fs_config

```bash
dna fspatch <dirpath> <fs_config>
```

Scans the `<dirpath>` directory tree and adds missing paths to `<fs_config>` with default rules (overwrites the file in place). Each line of `fs_config` has the format:

```
<path> <uid> <gid> <mode> [<capabilities>]
```

- All fields are read and written verbatim as strings; no numeric conversion. The 5th field is capabilities (with or without the `capabilities=` prefix).
- A line starting with a space represents the root directory `/`.
- **Merge semantics**: every original entry is preserved verbatim (even if its path no longer exists); defaults are added only for new, uncovered paths — the original table is never pruned.
- Defaults: directories `0:0 0755`; regular files `0:0 0644`; files whose path contains a `bin` / `sbin` / `xbin` **path component** get `0:2000 0755` (exact component match, so `binary/` is not misclassified).

### sdat2img — Restore new.dat

```bash
dna sdat2img <transfer.list> <input.new.dat[.br]> [output.img]
```

Restores an Android sparse data file to a raw image — the inverse of `img2sdat`.

- `transfer.list` — the transfer list produced by `img2sdat`
- `input.new.dat` — plain sparse data file
- `input.new.dat.br` — Brotli-compressed sparse data file (auto-detected by the `.br` suffix)
- `output.img` — output image; when omitted, derived from the input (`system.new[.dat]` → `system.img`)

**Segmented streaming input**: devices often split a large `new.dat` into a main file (segment 0) plus `.1`, `.2` … `.99` continuation parts. The program detects these segments internally and reads them one by one into a continuous byte stream, with **no need to `cat` them into a temporary merged file** and no doubled disk usage. When no segments exist it falls back to a single file. Brotli streaming decompression is supported.

### simg2img — Sparse to raw

```bash
dna simg2img <sparse_image_files> <raw_image_file>
```

Accepts one or more sparse input files and merges them into a single raw image. Also exposes `simg2img_convert(const char *image, const char *out)` for other subcommands (such as `extract`) to call.

### img2simg — Raw to sparse

```bash
dna img2simg [-s] <raw_image_file> <sparse_image_file> [<block_size>]
```

| Argument | Description |
|---|---|
| `-s` | Generate sparse using hole mode |
| `<block_size>` | Optional; must be ≥1024 and divisible by 4 |

Also exposes `img2simg_convert_ex()` for other subcommands to call.

### lpunpack — Unpack super

```bash
dna lpunpack [options] SUPER_IMAGE [OUTPUT_DIR]
```

Extracts partition images from a super (dynamic partition) image. Default output directory is the current directory `.`.

| Option | Description |
|---|---|
| `-i, --image=IMAGE` | Additional super image file; may be specified multiple times (when partitions span multiple super images) |
| `-p, --partition=NAME` | Extract only the named partition; may be specified multiple times; accepts comma/space-separated names (e.g. `-p system,odm`) |
| `-S, --slot=NUM` | Slot number, default 0 |
| `-l, --list` | Only list partition information and exit |

- Automatically skips zero-sized partitions.
- Output filenames have the `_a` / `_b` slot suffix removed.
- List output format is `name|name.img (size)`.

### lpmake — Build super

```bash
dna lpmake ...
```

Implemented by an external tool; packages partition images into a super image.

### mke2fs / mkerofs — Build filesystem images

```bash
dna mke2fs ...     # build ext4
dna mkerofs ...    # build erofs
```

Implemented by external tools; build ext4 and erofs filesystem images respectively.

### unzip — Extract ZIP

```bash
dna unzip ...
```

Implemented by an external tool; extracts ZIP archives.

---

## Output Metadata: `config/<image_name>_info`

On successful extraction, `extract` writes `<image_name>_info` under `<outdir>/config/` with:

- **Line 1**: image type, e.g. `ext` / `erofs` / `f2fs` / `boot` / `vendor_boot`
- **Line 2**: byte count, written **only** for ext / erofs / f2fs
  - ext — size of the original image file
  - erofs / f2fs — size of the unpacked directory (`du -sb` semantics)
  - boot / vendor_boot — no second line

The image name is derived from the input path's filename (up to the first `.`). A write failure is non-fatal and does not affect the extraction itself.


## License & Acknowledgments

This project incorporates code from the following projects, trimmed and enhanced with additional features:

- [sdat2img](https://github.com/blackeangel/utils/blob/main/src/sdat2img.cpp)
- [aosp-platform](https://android.googlesource.com/platform)
- [magiskboot](https://github.com/topjohnwu/Magisk)
