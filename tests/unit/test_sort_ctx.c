/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-14 */
/* Unit tests of the stable sort with a context (EMAIL-347). */
#include "test_helpers.h"
#include "fault_alloc.h"
#include "sort_ctx.h"
#include <string.h>

typedef struct { int key; int seq; } Item;

/* Orders by key, ascending or (ctx says) descending: the context is used. */
static int by_key(const void *a, const void *b, void *ctx) {
    const int desc = *(const int *)ctx;
    int x = ((const Item *)a)->key, y = ((const Item *)b)->key;
    int c = x < y ? -1 : x > y ? 1 : 0;
    return desc ? -c : c;
}

#define N 40

static void fill(Item *it) {
    for (int i = 0; i < N; i++) {
        it[i].key = (i * 7) % 5;      /* many equal keys */
        it[i].seq = i;
    }
}

/* Sorted by key in the direction of @p desc, equal keys in their old order. */
static int sorted_stably(const Item *it, int desc) {
    for (int i = 1; i < N; i++) {
        int c = it[i - 1].key < it[i].key ? -1 : it[i - 1].key > it[i].key ? 1 : 0;
        if (desc) c = -c;
        if (c > 0) return 0;
        if (c == 0 && it[i - 1].seq > it[i].seq) return 0;
    }
    return 1;
}

static void test_sort_ctx_stable_with_context(void) {
    Item it[N];
    int desc = 0;
    const SortCmp cmp = { by_key, &desc };
    fill(it);
    sort_ctx(it, N, sizeof(Item), &cmp);
    ASSERT(sorted_stably(it, 0), "sort_ctx: ascending, equal keys keep their order");
    fill(it);
    desc = 1;
    sort_ctx(it, N, sizeof(Item), &cmp);
    ASSERT(sorted_stably(it, 1), "sort_ctx: the context turns the order, still stable");
}

static void test_sort_ctx_without_buffer(void) {
    Item it[N];
    int desc = 0;
    const SortCmp cmp = { by_key, &desc };
    fill(it);
    fault_alloc_arm(1);                 /* the buffer cannot be had */
    sort_ctx(it, N, sizeof(Item), &cmp);
    int fired = fault_alloc_disarm();
    ASSERT(fired, "sort_ctx: the failed allocation was reached");
    ASSERT(sorted_stably(it, 0), "sort_ctx: without the buffer the order is the same");
}

static void test_sort_ctx_edges(void) {
    int desc = 0;
    const SortCmp cmp = { by_key, &desc };
    Item one = { 3, 0 };
    sort_ctx(&one, 1, sizeof(Item), &cmp);
    sort_ctx(NULL, 5, sizeof(Item), &cmp);
    sort_ctx(&one, 1, sizeof(Item), NULL);
    ASSERT(one.key == 3 && one.seq == 0, "sort_ctx: one element, NULL base or comparison: nothing moves");
}

void test_sort_ctx(void) {
    RUN_TEST(test_sort_ctx_stable_with_context);
    RUN_TEST(test_sort_ctx_without_buffer);
    RUN_TEST(test_sort_ctx_edges);
}
