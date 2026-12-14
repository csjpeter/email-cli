/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-14 */
/* A stable sort whose comparison is given its context (EMAIL-347). */
#include "sort_ctx.h"
#include <stdlib.h>

typedef struct {
    unsigned char *a;      /* the elements */
    unsigned char *tmp;    /* room for n elements */
    size_t         size;
    const SortCmp *cmp;
} Merge;

/* Copies @p n bytes; the regions never overlap here. */
static void copy_bytes(unsigned char *dst, const unsigned char *src, size_t n) {
    for (size_t i = 0; i < n; i++) dst[i] = src[i];
}

static int before(const Merge *m, const unsigned char *x, const unsigned char *y) {
    return m->cmp->fn(x, y, m->cmp->ctx) <= 0;
}

/* Sorts the elements [lo, hi) of m->a. */
static void merge_sort(const Merge *m, size_t lo, size_t hi) {
    if (hi - lo < 2) return;
    size_t mid = lo + (hi - lo) / 2;
    merge_sort(m, lo, mid);
    merge_sort(m, mid, hi);
    const size_t sz = m->size;
    size_t i = lo, j = mid, k = 0;
    while (i < mid && j < hi) {
        /* The left one on a tie: the order of equal elements stays. */
        if (before(m, m->a + i * sz, m->a + j * sz)) {
            copy_bytes(m->tmp + k * sz, m->a + i * sz, sz);
            i++;
        } else {
            copy_bytes(m->tmp + k * sz, m->a + j * sz, sz);
            j++;
        }
        k++;
    }
    if (i < mid) {
        copy_bytes(m->tmp + k * sz, m->a + i * sz, (mid - i) * sz);
        k += mid - i;
    }
    /* The rest of the right half is in its place already. */
    copy_bytes(m->a + lo * sz, m->tmp, k * sz);
}

static void swap_bytes(unsigned char *x, unsigned char *y, size_t size) {
    for (size_t i = 0; i < size; i++) {
        unsigned char t = x[i];
        x[i] = y[i];
        y[i] = t;
    }
}

/* Without the buffer: insertion by adjacent swaps, stable, no allocation. */
static void insertion_sort(unsigned char *a, size_t n, size_t size, const SortCmp *cmp) {
    for (size_t i = 1; i < n; i++)
        for (size_t j = i; j > 0 && cmp->fn(a + (j - 1) * size, a + j * size, cmp->ctx) > 0; j--)
            swap_bytes(a + (j - 1) * size, a + j * size, size);
}

void sort_ctx(void *base, size_t n, size_t size, const SortCmp *cmp) {
    if (!base || n < 2 || size == 0 || !cmp || !cmp->fn) return;
    unsigned char *tmp = n <= (size_t)-1 / size ? malloc(n * size) : NULL;
    if (!tmp) {
        insertion_sort(base, n, size, cmp);
        return;
    }
    const Merge m = { base, tmp, size, cmp };
    merge_sort(&m, 0, n);
    free(tmp);
}
