/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-24 */
/* Interface of the file system helpers. */
#ifndef FS_UTIL_H
#define FS_UTIL_H

#include <stdio.h>
#include <sys/types.h>

/**
 * @file fs_util.h
 * @brief File system helpers for directory creation and permissions.
 */

/**
 * @brief Recursively create a directory with specific permissions.
 * @param path The directory path to create.
 * @param mode The permissions (e.g., 0700).
 * @return 0 on success, -1 on failure.
 */
int fs_mkdir_p(const char *path, mode_t mode);

/**
 * @brief Ensures a file has specific permissions.
 * @param path Path to the file.
 * @param mode The permissions (e.g., 0600).
 * @return 0 on success, -1 on failure.
 */
int fs_ensure_permissions(const char *path, mode_t mode);

/**
 * @brief Gets the user's home directory.
 * @return String (must NOT be freed), or NULL.
 */
const char *fs_get_home_dir(void);

/**
 * @brief Ends the writing of a file: flushes and closes @p *fp (EMAIL-343).
 *
 * A write that failed earlier (a full disk, an I/O error) shows only here:
 * the error flag of the stream, the flush of the buffered data or the close.
 * @p *fp is set to NULL in every case, so a RAII_FILE variable may be passed.
 *
 * @param fp The written stream; NULL or a pointer to NULL gives -1 (EBADF).
 * @return 0 when everything written is with the system, -1 with errno set
 *         (EIO when the stream had an error flag and no errno of its own).
 */
int fs_close_written(FILE **fp);

/**
 * @brief Ends the writing of @p tmp and puts it in the place of @p path
 *        (EMAIL-343): fs_close_written(), then rename().
 *
 * The old @p path stays untouched unless the whole new content is written:
 * on any failure @p tmp is removed and @p path keeps what it had.
 *
 * @return 0, or -1 with errno set (the failure of the close or the rename).
 */
int fs_commit(FILE **fp, const char *tmp, const char *path);

/**
 * @brief True when @p name can be used as a relative file path below a
 *        directory (EMAIL-354): no control character, and every
 *        '/'-separated part is non-empty and neither "." nor "..".
 *
 * NULL and the empty string are refused.
 */
int fs_path_is_plain(const char *name);

#endif /* FS_UTIL_H */
