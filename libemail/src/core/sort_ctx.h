/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-14 */
/* A stable sort whose comparison is given its context (EMAIL-347). */
#ifndef SORT_CTX_H
#define SORT_CTX_H

#include <stddef.h>

/**
 * The comparison of sort_ctx(): @p fn orders two elements like qsort's, with
 * @p ctx handed to it, so that no comparison reads its context from a global.
 */
typedef struct {
    int  (*fn)(const void *a, const void *b, void *ctx);
    void  *ctx;
} SortCmp;

/**
 * @brief Sorts @p n elements of @p size bytes at @p base by @p cmp, stably
 *        (equal elements keep their order).
 *
 * A merge sort with one buffer of n elements; when that buffer cannot be had
 * it sorts in place by insertion, slower but with the same order.  The
 * context travels in @p cmp (four arguments, the project's limit, rather than
 * a fifth for the context).
 */
void sort_ctx(void *base, size_t n, size_t size, const SortCmp *cmp);

#endif /* SORT_CTX_H */
