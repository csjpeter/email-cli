/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-15 */
/* EMAIL-350: shared input reader of the fuzz targets. */
#ifndef FUZZ_INPUT_H
#define FUZZ_INPUT_H

#include <stdio.h>
#include <stdlib.h>

/** Reads the file named by argv[1] (at most 64 KiB) as a NUL-terminated string; NULL (and a message) on a usage or read error. */
static inline char *fuzz_read_input(int argc, char **argv, const char *name)
{
    if (argc != 2) { fprintf(stderr, "usage: %s INPUT-FILE\n", name); return NULL; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return NULL; }
    char *buf = malloc((1u << 16) + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, 1u << 16, f);
    fclose(f);
    buf[n] = '\0';
    return buf;
}

#endif /* FUZZ_INPUT_H */
