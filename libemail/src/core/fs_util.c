/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-24 */
/* Directory creation and permission helpers. */
#include "fs_util.h"
#include "platform/path.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>

/**
 * @brief Creates a directory and all missing parent directories.
 * @param path  Directory path to create.
 * @param mode  Permission bits applied to each created directory.
 * @return 0 on success, -1 on error.
 */
int fs_mkdir_p(const char *path, mode_t mode) {
    char tmp[1024];
    char *p = NULL;
    size_t len;

    if (!path || !*path) return -1;

    snprintf(tmp, sizeof(tmp), "%s", path);
    len = strlen(tmp);
    if (len > 0 && tmp[len - 1] == '/')
        tmp[len - 1] = 0;

    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            /* Skip empty components (multiple slashes) */
            if (strlen(tmp) > 0) {
                if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
                    return -1;
                }
            }
            *p = '/';
        }
    }

    if (strlen(tmp) > 0) {
        if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
            return -1;
        }
        // Explicitly set mode in case of umask
        return chmod(tmp, mode);
    }

    return 0;
}

/**
 * @brief Sets the permission bits on an existing file or directory.
 * @param path  Path to the file.
 * @param mode  Desired permission bits.
 * @return 0 on success, -1 on error.
 */
int fs_ensure_permissions(const char *path, mode_t mode) {
    return chmod(path, mode);
}

/**
 * @brief Returns the user's home directory path.
 *
 * Delegates to the platform layer (platform_home_dir()).
 * @return Pointer to the home path string (do not free), or NULL if unavailable.
 */
const char* fs_get_home_dir(void) {
    return platform_home_dir();
}

int fs_close_written(FILE **fp) {
    if (!fp || !*fp) { errno = EBADF; return -1; }
    FILE *f = *fp;
    *fp = NULL;
    errno = 0;
    int failed = ferror(f) != 0;
    int err = errno;
    if (fflush(f) != 0 && !failed) { failed = 1; err = errno; }
    if (fclose(f) != 0 && !failed) { failed = 1; err = errno; }
    if (!failed) return 0;
    errno = err ? err : EIO;
    return -1;
}

int fs_commit(FILE **fp, const char *tmp, const char *path) {
    int rc = fs_close_written(fp);
    if (rc == 0 && rename(tmp, path) == 0) return 0;
    int err = errno;
    if (unlink(tmp) != 0 && errno != ENOENT) {
        /* the leftover is named; the failure that counts is the first one */
        fprintf(stderr, "email-cli: cannot remove %s: %s\n", tmp, strerror(errno));
    }
    errno = err;
    return -1;
}

/** @brief True for a part of a path that is empty, "." or "..". */
static int path_part_is_special(const char *p, size_t len) {
    return len == 0 || (len <= 2 && strncmp(p, "..", len) == 0);
}

int fs_path_is_plain(const char *name) {
    if (!name) return 0;
    for (const unsigned char *q = (const unsigned char *)name; *q; q++)
        if (*q < 0x20 || *q == 0x7f) return 0;
    for (;;) {
        size_t len = strcspn(name, "/");
        if (path_part_is_special(name, len)) return 0;
        if (name[len] == '\0') return 1;
        name += len + 1;
    }
}
