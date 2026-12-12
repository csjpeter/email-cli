/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-12 */
/* The checked file writes of the local store and its last error (EMAIL-343). */
#include "local_store.h"
#include "local_store_io.h"
#include "fs_util.h"
#include "logger.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int store_failed(const char *what, const char *path, int err) {
    store_set_error(what, path, err);
    logger_error("local store: %s", local_store_last_error());
    return -1;
}

int store_remove(const char *path) {
    if (remove(path) == 0 || errno == ENOENT) return 0;
    return store_failed("cannot remove", path, errno);
}

FILE *store_append_open(const char *path) {
    FILE *fp = fopen(path, "a");
    if (!fp) store_failed("cannot write", path, errno);
    return fp;
}

int store_write_end(FILE **fp, const char *path) {
    if (fs_close_written(fp) == 0) return 0;
    return store_failed("cannot write", path, errno);
}

FILE *store_replace_open(const char *path, char **tmp) {
    if (asprintf(tmp, "%s.tmp", path) == -1) {
        *tmp = NULL;
        store_failed("out of memory for", path, ENOMEM);
        return NULL;
    }
    FILE *fp = fopen(*tmp, "w");
    if (!fp) store_failed("cannot write", *tmp, errno);
    return fp;
}

int store_replace_commit(FILE **fp, const char *tmp, const char *path) {
    if (fs_commit(fp, tmp, path) == 0) return 0;
    return store_failed("cannot write", path, errno);
}
