/*
 * Copyright (C) 2012 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define _FILE_OFFSET_BITS 64
#define _LARGEFILE64_SOURCE 1

#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <sparse/sparse.h>

#ifndef O_BINARY
#define O_BINARY 0
#endif

#if defined(__APPLE__) && defined(__MACH__)
#define lseek64 lseek
#define off64_t off_t
#endif

#define IMG2SIMG_DEFAULT_BLOCK_SIZE 4096

/* --------------------------------------------------------------------- */
/* core conversion (no argument parsing, no exit)                        */
/* --------------------------------------------------------------------- */

/*
 * Convert a raw image to Android sparse format.
 *
 * |image| is the input path, or "-" for stdin.
 * |out|   is the output path, or "-" for stdout.
 *
 * Uses the default block size (4096) and NORMAL read mode.
 *
 * Returns 0 on success, non-zero on failure.
 */
int img2simg_convert(const char *image, const char *out);

/*
 * Same as img2simg_convert(), but lets the caller override the block size
 * and request hole-aware reading (i.e. the old "-s" flag).
 *
 * |block_size| must be >= 1024 and a multiple of 4.
 */
int img2simg_convert_ext(const char *image, const char *out,
                         unsigned int block_size, bool hole);

/* --------------------------------------------------------------------- */
/* implementation                                                        */
/* --------------------------------------------------------------------- */

int img2simg_convert_ext(const char *image, const char *out,
                         unsigned int block_size, bool hole)
{
    enum sparse_read_mode mode = hole
        ? SPARSE_READ_MODE_HOLE
        : SPARSE_READ_MODE_NORMAL;

    int in = -1;
    int out_fd = -1;
    int ret = -1;
    off64_t len;
    struct sparse_file *s = NULL;

    if (!image || !out)
        return -1;

    if (block_size < 1024 || block_size % 4 != 0) {
        fprintf(stderr, "Invalid block size: %u\n", block_size);
        return -1;
    }

    /* ---- open input ---- */
    if (strcmp(image, "-") == 0) {
        in = STDIN_FILENO;
    } else {
        in = open(image, O_RDONLY | O_BINARY);
        if (in < 0) {
            fprintf(stderr, "Cannot open input file %s\n", image);
            return -1;
        }
    }

    /* ---- open output ---- */
    if (strcmp(out, "-") == 0) {
        out_fd = STDOUT_FILENO;
    } else {
        out_fd = open(out, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0664);
        if (out_fd < 0) {
            fprintf(stderr, "Cannot open output file %s\n", out);
            goto done;
        }
    }

    /* ---- measure input ---- */
    len = lseek64(in, 0, SEEK_END);
    if (len < 0) {
        fprintf(stderr, "lseek failed on input\n");
        goto done;
    }
    lseek64(in, 0, SEEK_SET);

    /* ---- build sparse file ---- */
    s = sparse_file_new(block_size, len);
    if (!s) {
        fprintf(stderr, "Failed to create sparse file\n");
        goto done;
    }

    sparse_file_verbose(s);

    if (sparse_file_read(s, in, mode, false)) {
        fprintf(stderr, "Failed to read file\n");
        goto done;
    }

    if (sparse_file_write(s, out_fd, false, true, false)) {
        fprintf(stderr, "Failed to write sparse file\n");
        goto done;
    }

    ret = 0;

done:
    if (s)
        sparse_file_destroy(s);
    if (in >= 0 && in != STDIN_FILENO)
        close(in);
    if (out_fd >= 0 && out_fd != STDOUT_FILENO)
        close(out_fd);
    return ret;
}

int img2simg_convert(const char *image, const char *out)
{
    return img2simg_convert_ext(image, out,
                                IMG2SIMG_DEFAULT_BLOCK_SIZE,
                                false);
}

/* --------------------------------------------------------------------- */
/* argument parsing                                                      */
/* --------------------------------------------------------------------- */

static void usage(void)
{
    fprintf(stderr,
            "Usage: img2simg [-s] <raw_image_file> <sparse_image_file> [<block_size>]\n");
}

int cmd_img2simg(int argc, char *argv[])
{
    unsigned int block_size = IMG2SIMG_DEFAULT_BLOCK_SIZE;
    bool hole = false;
    int opt;
    int extra;
    const char *image;
    const char *out;

    while ((opt = getopt(argc, argv, "s")) != -1) {
        switch (opt) {
        case 's':
            hole = true;
            break;
        default:
            usage();
            return EXIT_FAILURE;
        }
    }

    extra = argc - optind;
    if (extra < 2 || extra > 3) {
        usage();
        return EXIT_FAILURE;
    }

    if (extra == 3)
        block_size = (unsigned int)atoi(argv[optind + 2]);

    if (block_size < 1024 || block_size % 4 != 0) {
        usage();
        return EXIT_FAILURE;
    }

    image = argv[optind];
    out   = argv[optind + 1];

    return img2simg_convert_ext(image, out, block_size, hole) == 0
        ? EXIT_SUCCESS
        : EXIT_FAILURE;
}