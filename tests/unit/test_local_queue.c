/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-12 */
/* Unit tests of the queues of the local store on a full disk (EMAIL-343). */
#include "test_helpers.h"
#include "test_scratch.h"
#include "local_store.h"
#include "local_store_io.h"
#include "fs_util.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define QUID "0000000000000042"

/* Makes the file @p rel of the account a link to /dev/full: every write to
 * it fails when its data reaches the disk, as on a full disk. */
static int full_file(const char *rel) {
    char path[PATH_MAX], dir[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", local_store_base(), rel);
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = '\0';
    if (fs_mkdir_p(dir, 0700) != 0) return -1;
    if (unlink(path) != 0 && errno != ENOENT) return -1;
    return symlink("/dev/full", path);
}

static int said_full(void) {
    return strstr(local_store_last_error(), strerror(ENOSPC)) != NULL;
}

/* Every append to a queue reports a full disk instead of 0. */
static void test_queue_appends_full(void) {
    ASSERT(full_file("pending_flags/INBOX.tsv") == 0, "full: the flag queue is full");
    ASSERT(local_pending_flag_add("INBOX", QUID, "\\Seen", 1) == -1 && said_full(),
           "full: a flag change is not taken as queued");
    ASSERT(full_file("pending_labels.tsv") == 0, "full: the label queue is full");
    ASSERT(local_pending_label_add(QUID, "INBOX", 1) == -1 && said_full(),
           "full: a label change is not taken as queued");
    ASSERT(full_file("pending_moves/INBOX.tsv") == 0, "full: the move queue is full");
    ASSERT(local_pending_move_add("INBOX", QUID, "Archive") == -1 && said_full(),
           "full: a move is not taken as queued");
    ASSERT(full_file("pending_appends.tsv") == 0, "full: the upload queue is full");
    ASSERT(local_pending_append_add("Sent", QUID) == -1 && said_full(),
           "full: an upload is not taken as queued");
    ASSERT(full_file("pending_fetch.tsv") == 0, "full: the fetch queue is full");
    ASSERT(local_pending_fetch_add(QUID) == -1 && said_full(),
           "full: a fetch is not taken as queued");
}

/* A queue rewritten on a full disk keeps its old content whole. */
static void test_queue_rewrites_full(void) {
    ASSERT(local_pending_flag_add("Sent", QUID, "\\Flagged", 1) == 0, "rewrite: a flag is queued");
    ASSERT(full_file("pending_flags/Sent.tsv.tmp") == 0, "rewrite: its new copy is full");
    PendingFlag none[1];
    ASSERT(local_pending_flag_save("Sent", none, 0) == 0, "rewrite: an empty queue is removed");
    ASSERT(local_pending_flag_add("Sent", QUID, "\\Flagged", 1) == 0, "rewrite: queued again");
    PendingFlag two[2] = { { QUID, "\\Seen", 1 }, { QUID, "$Done", 0 } };
    ASSERT(local_pending_flag_save("Sent", two, 2) == -1 && said_full(),
           "rewrite: a flag queue that cannot be written is reported");
    int n = 0;
    PendingFlag *kept = local_pending_flag_load("Sent", &n);
    ASSERT(kept && n == 1 && strcmp(kept[0].flag_name, "\\Flagged") == 0,
           "rewrite: the old flag queue stays whole");
    free(kept);

    /* the upload queue: one entry taken away on a full disk stays */
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/pending_appends.tsv", local_store_base());
    ASSERT(unlink(path) == 0 && local_pending_append_add("Sent", QUID) == 0
           && local_pending_append_add("Sent", "0000000000000099") == 0,
           "rewrite: two uploads are queued");
    ASSERT(full_file("pending_appends.tsv.tmp") == 0, "rewrite: the new upload queue is full");
    ASSERT(local_pending_append_remove("Sent", QUID) == -1 && said_full(),
           "rewrite: an upload queue that cannot be written is reported");
    PendingAppend *pa = local_pending_append_load(&n);
    ASSERT(pa && n == 2 && strcmp(pa[0].uid, QUID) == 0, "rewrite: both uploads stay queued");
    free(pa);

    /* a manifest is never written in half */
    Manifest *m = calloc(1, sizeof(Manifest));
    ASSERT(m != NULL, "rewrite: a manifest");
    manifest_upsert(m, QUID, strdup("a@example.org"), strdup("Kept"), strdup("2026-12-12"), 0);
    ASSERT(manifest_save("Box", m) == 0, "rewrite: the manifest is saved");
    ASSERT(full_file("manifests/Box.tsv.tmp") == 0, "rewrite: its new copy is full");
    manifest_upsert(m, "0000000000000043", strdup("b@example.org"), strdup("Lost"),
                    strdup("2026-12-12"), 0);
    ASSERT(manifest_save("Box", m) == -1 && said_full(), "rewrite: a full disk is reported");
    manifest_free(m);
    Manifest *back = manifest_load("Box");
    ASSERT(back && back->count == 1 && strcmp(back->entries[0].subject, "Kept") == 0,
           "rewrite: the old manifest stays whole");
    manifest_free(back);
}

void test_local_queue(void) {
    const char *home = getenv("HOME");
    char saved[PATH_MAX];
    snprintf(saved, sizeof(saved), "%s", home ? home : "");
    test_set_home(TP("local-queue-full"));
    local_store_init("imaps://queue.example.org", "queue@example.org");
    RUN_TEST(test_queue_appends_full);
    RUN_TEST(test_queue_rewrites_full);
    if (saved[0]) test_set_home(saved);
}
