/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-12 */
/* Interface of the checked file writes of the local store (inside the store only). */
#ifndef LOCAL_STORE_IO_H
#define LOCAL_STORE_IO_H

#include <stdio.h>

/**
 * @file local_store_io.h
 * @brief The file writes of the local store, each checked to its end, and
 *        the store's last error (EMAIL-343).  For local_store.c and
 *        local_queue.c only; the programs use local_store.h.
 *
 * A failed write is recorded (local_store_last_error()) and said at once on
 * the error line of the programs (logger_error()), so a caller that goes on
 * after a failed cache write does not hide it.
 */

/** @brief The account directory of the store; "" before local_store_init(). */
const char *local_store_base(void);

/** @brief Selects the store of directory @p base, account @p name ("" none). */
void store_select(const char *base, const char *name);

/** @brief Records "@p what @p path: strerror(@p err)" as the last error. */
void store_set_error(const char *what, const char *path, int err);

/** @brief Records @p text as the last error ("" clears it). */
void store_set_text(const char *text);

/** @brief Records and reports a failure of @p what on @p path; returns -1. */
int store_failed(const char *what, const char *path, int err);

/** @brief Removes @p path (an absent file is no error); -1 reported. */
int store_remove(const char *path);

/** @brief Opens @p path to append to it; NULL with the failure reported. */
FILE *store_append_open(const char *path);

/** @brief Ends a write of @p path (every byte with the system), or -1 reported. */
int store_write_end(FILE **fp, const char *path);

/**
 * @brief Opens "<path>.tmp" for the whole new content of @p path; the old
 *        content stays until store_replace_commit().
 * @param tmp Set to the temporary path (the caller frees it).
 * @return The stream, or NULL with the failure reported.
 */
FILE *store_replace_open(const char *path, char **tmp);

/**
 * @brief Puts the written temporary file in the place of @p path.
 * @return 0, or -1 reported; then @p path keeps its old content.
 */
int store_replace_commit(FILE **fp, const char *tmp, const char *path);

#endif /* LOCAL_STORE_IO_H */
