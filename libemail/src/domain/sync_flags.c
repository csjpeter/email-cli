/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-12 */
/* The flags of a folder as the sync asks the server for them; a refusal leaves them unknown (EMAIL-343). */
#include "sync_flags.h"
#include "server_push.h"
#include "notice_log.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEARCHED_BITS (MSG_FLAG_UNSEEN | MSG_FLAG_FLAGGED | MSG_FLAG_DONE)

/* Says a refused query: the notice log, and stderr when no screen is drawn. */
static void say_refused(const SyncFlags *f, const char *text) {
    notice_log_add(NOTICE_WARNING, text);
    if (!f->screen) fprintf(stderr, "  WARN: %s\n", text);
}

static int fetch_changes(emc_client *mc, const char *folder, SyncFlags *f) {
    if (emc_fetch_flags_changedsince(mc, f->since, &f->changes, &f->change_count) == 0)
        return 0;
    char why[320], text[512];
    snprintf(text, sizeof(text), "the flag changes of %s since %" PRIu64 " could not be "
             "fetched%s; the next sync asks again", folder, f->since,
             server_words(mc, why, sizeof(why)));
    say_refused(f, text);
    f->change_count = 0;
    f->unknown = SEARCHED_BITS;
    return -1;
}

static int fetch_searches(emc_client *mc, const char *folder, SyncFlags *f) {
    struct { emc_search_kind kind; char (**uids)[17]; int *n; const char *name; int bit; } q[] = {
        { EMC_SEARCH_UNREAD,  &f->unseen,  &f->unseen_count,  "unread",  MSG_FLAG_UNSEEN },
        { EMC_SEARCH_FLAGGED, &f->flagged, &f->flagged_count, "flagged", MSG_FLAG_FLAGGED },
        { EMC_SEARCH_DONE,    &f->done,    &f->done_count,    "done",    MSG_FLAG_DONE },
    };
    for (size_t k = 0; k < sizeof(q) / sizeof(q[0]); k++) {
        if (emc_search(mc, q[k].kind, q[k].uids, q[k].n) == 0) continue;
        char why[320], text[512];
        snprintf(text, sizeof(text), "the search of the %s messages of %s failed%s; "
                 "the stored flags stay", q[k].name, folder, server_words(mc, why, sizeof(why)));
        say_refused(f, text);
        *q[k].n = 0;
        f->unknown |= q[k].bit;
    }
    return f->unknown ? -1 : 0;
}

int sync_flags_fetch(emc_client *mc, const char *folder, SyncFlags *f) {
    f->unknown = 0;
    return f->incremental ? fetch_changes(mc, folder, f) : fetch_searches(mc, folder, f);
}

void sync_flags_apply(const SyncFlags *f, Manifest *m) {
    for (int i = 0; i < f->change_count; i++) {
        ManifestEntry *me = manifest_find(m, f->changes[i].uid);
        if (me) me->flags = f->changes[i].flags;
    }
}

static int listed(char (*uids)[17], int count, const char *uid) {
    for (int i = 0; i < count; i++)
        if (strcmp(uids[i], uid) == 0) return 1;
    return 0;
}

/* The bits the answers give for @p uid. */
static int answered_flags(const SyncFlags *f, const char *uid) {
    if (f->incremental) {
        for (int i = 0; i < f->change_count; i++)
            if (strcmp(f->changes[i].uid, uid) == 0)
                return f->changes[i].flags ? f->changes[i].flags : MSG_FLAG_UNSEEN;
        return MSG_FLAG_UNSEEN;               /* a new message is unseen */
    }
    return (listed(f->unseen, f->unseen_count, uid) ? MSG_FLAG_UNSEEN : 0)
         | (listed(f->flagged, f->flagged_count, uid) ? MSG_FLAG_FLAGGED : 0)
         | (listed(f->done, f->done_count, uid) ? MSG_FLAG_DONE : 0);
}

int sync_flags_of(const SyncFlags *f, const char *uid, int cached) {
    int answered = answered_flags(f, uid);
    if (!f->unknown) return answered;
    int from_cache = cached >= 0 ? cached : MSG_FLAG_UNSEEN;
    return (answered & ~f->unknown) | (from_cache & f->unknown);
}

void sync_flags_free(SyncFlags *f) {
    free(f->changes);
    free(f->unseen);
    free(f->flagged);
    free(f->done);
    f->changes = NULL;
    f->unseen = f->flagged = f->done = NULL;
    f->change_count = f->unseen_count = f->flagged_count = f->done_count = 0;
}
