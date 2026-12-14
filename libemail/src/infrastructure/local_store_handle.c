/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-14 */
/* The local store of one account as an object, and the selection (EMAIL-347). */
#include "local_store.h"
#include "local_store_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The store functions act on the store the process has selected (the
 * account directory in local_store.c).  EMAIL-347 keeps that selection, with
 * a reason: the functions (about 1800 call sites) move to a LocalStore
 * argument call site by call site.  Until then no caller switches it
 * silently: every local_store_init() is checked, and a call that works on
 * another account for a while selects the caller's store back.
 */
struct LocalStore {
    char *base;    /* the account directory */
    char *name;    /* the account key (address, or imap.HOST) */
};

void local_store_close(LocalStore *st) {
    if (!st) return;
    free(st->base);
    free(st->name);
    free(st);
}

static LocalStore *store_make(const char *base, const char *name) {
    LocalStore *st = calloc(1, sizeof(*st));
    if (!st) return NULL;
    st->base = strdup(base);
    st->name = strdup(name);
    if (!st->base || !st->name) {
        local_store_close(st);
        return NULL;
    }
    return st;
}

LocalStore *local_store_current(void) {
    const char *base = local_store_base();
    return base[0] ? store_make(base, local_store_account_name()) : NULL;
}

void local_store_use(const LocalStore *st) {
    store_select(st ? st->base : "", st ? st->name : "");
}

LocalStore *local_store_open(const char *host_url, const char *username,
                             char *err, size_t err_len) {
    /* local_store_init() locates and makes the directory; the selection the
     * caller had is selected back, whatever the outcome. */
    const int had = local_store_base()[0] != '\0';
    LocalStore *prev = had ? local_store_current() : NULL;
    LocalStore *st = NULL;
    const char *why = "out of memory";
    if (!had || prev) {
        if (local_store_init(host_url, username) == 0)
            st = local_store_current();
        else
            why = local_store_last_error();
        local_store_use(prev);
    }
    if (!st && err && err_len) snprintf(err, err_len, "%s", why);
    local_store_close(prev);
    return st;
}

const char *local_store_dir(const LocalStore *st) { return st ? st->base : ""; }
