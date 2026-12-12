/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-12 */
/* Unit tests of what stays queued, the flags a refusal leaves unknown and the noted refusals (EMAIL-343). */
#include "test_helpers.h"
#include "test_scratch.h"
#include "server_push.h"
#include "sync_flags.h"
#include "local_store.h"
#include "notice_log.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What stays queued after a push: the failed entries, in their order. */
static void test_pending_after_push(void) {
    PendingFlag q[4] = {
        { "0000000000000001", "\\Seen", 1 }, { "0000000000000002", "\\Flagged", 1 },
        { "0000000000000003", "$Done", 0 },  { "0000000000000004", "\\Seen", 0 },
    };
    static const int failed[4] = { 0, 1, 0, 1 };
    ASSERT(pending_after_push(q, sizeof(q[0]), 4, failed) == 2, "after push: two stay");
    ASSERT(strcmp(q[0].uid, "0000000000000002") == 0 && strcmp(q[1].uid, "0000000000000004") == 0
           && q[1].add == 0, "after push: the refused ones, in their order");
    static const int none[2] = { 0, 0 }, all[2] = { 1, 1 };
    ASSERT(pending_after_push(q, sizeof(q[0]), 2, none) == 0, "after push: all through, none stays");
    ASSERT(pending_after_push(q, sizeof(q[0]), 2, all) == 2
           && strcmp(q[0].uid, "0000000000000002") == 0, "after push: all refused, all stay");
}

/* The flags by the answers; a refused query takes the stored flags. */
static void test_sync_flags_of(void) {
    char unseen[1][17] = { "0000000000000001" }, flagged[1][17] = { "0000000000000002" };
    SyncFlags full = { .unseen = unseen, .unseen_count = 1, .flagged = flagged,
                       .flagged_count = 1 };
    ASSERT(sync_flags_of(&full, "0000000000000001", -1) == MSG_FLAG_UNSEEN, "flags: unread");
    ASSERT(sync_flags_of(&full, "0000000000000002", MSG_FLAG_DONE) == MSG_FLAG_FLAGGED,
           "flags: the answers win over the stored flags");
    full.unknown = MSG_FLAG_FLAGGED;      /* the flagged search was refused */
    ASSERT(sync_flags_of(&full, "0000000000000003", MSG_FLAG_FLAGGED) == MSG_FLAG_FLAGGED,
           "flags: a refused search keeps the stored star");
    ASSERT(sync_flags_of(&full, "0000000000000002", 0) == 0,
           "flags: a refused search does not take the answer it did not give");
    full.unknown = MSG_FLAG_UNSEEN;
    ASSERT(sync_flags_of(&full, "0000000000000003", -1) == MSG_FLAG_UNSEEN,
           "flags: a new message with an unknown read flag is unread");

    emc_flag_update ch[1] = { { "0000000000000005", MSG_FLAG_FLAGGED } };
    SyncFlags inc = { .incremental = 1, .changes = ch, .change_count = 1 };
    ASSERT(sync_flags_of(&inc, "0000000000000005", -1) == MSG_FLAG_FLAGGED, "flags: a change");
    ASSERT(sync_flags_of(&inc, "0000000000000006", -1) == MSG_FLAG_UNSEEN,
           "flags: a new message without a change is unread");
    SyncFlags refused = { .incremental = 1, .unknown = MSG_FLAG_UNSEEN | MSG_FLAG_FLAGGED | MSG_FLAG_DONE };
    ASSERT(sync_flags_of(&refused, "0000000000000005", MSG_FLAG_DONE) == MSG_FLAG_DONE,
           "flags: refused changes keep the stored flags");
}

/* A refusal is noted with its words and the queue; a success is not. */
static void test_server_change_done(void) {
    notice_log_reset();
    ServerChange ok = { "the star", "0000000000000007", 1, "x" };
    ASSERT(server_change_done(EMC_OK, NULL, &ok) == 0 && ok.text[0] == '\0'
           && notice_log_count() == 0, "change: a success is no notice");
    ServerChange no = { "the star", "0000000000000007", 1, "" };
    ASSERT(server_change_done(EMC_ERR_PROTOCOL, NULL, &no) == -1, "change: a refusal is -1");
    ASSERT(strstr(no.text, "Server refused the star of message 0000000000000007")
           && strstr(no.text, emc_strerror(EMC_ERR_PROTOCOL)) && strstr(no.text, "stays queued"),
           "change: the text names the change, the message, the cause and the queue");
    const NoticeEntry *e = notice_log_entry(0);
    ASSERT(notice_log_errors() == 1 && e && strcmp(e->text, no.text) == 0,
           "change: the refusal is an error of the notice log");
    notice_log_reset();
}

/* What a background push could not send is queued as Gmail labels. */
static void test_gmail_queue_change(void) {
    ASSERT(gmail_queue_change("0000000000000008", NULL, 1) == 0
           && gmail_queue_change("0000000000000008", "\\Flagged", 0) == 0
           && gmail_queue_change("0000000000000008", "\\Seen", 1) == 0, "queue: three changes");
    int n = 0;
    PendingLabel *q = local_pending_label_load(&n);
    ASSERT(q && n == 4, "queue: four label changes");
    if (q && n == 4) {
        ASSERT(strcmp(q[0].label, "SPAM") == 0 && q[0].add == 1, "queue: junk adds SPAM");
        ASSERT(strcmp(q[1].label, "INBOX") == 0 && q[1].add == 0, "queue: junk takes INBOX");
        ASSERT(strcmp(q[2].label, "STARRED") == 0 && q[2].add == 0, "queue: unstar");
        ASSERT(strcmp(q[3].label, "UNREAD") == 0 && q[3].add == 0, "queue: read takes UNREAD");
    }
    free(q);
    notice_log_reset();
    ASSERT(gmail_queue_change("0000000000000008", "$Done", 1) == -1
           && notice_log_errors() == 1, "queue: a flag no label stands for is reported");
    notice_log_reset();
}

void test_server_push(void) {
    const char *home = getenv("HOME");
    char saved[PATH_MAX];
    snprintf(saved, sizeof(saved), "%s", home ? home : "");
    test_set_home(TP("server-push"));
    local_store_init("imaps://push.example.org", "push@example.org");
    RUN_TEST(test_pending_after_push);
    RUN_TEST(test_sync_flags_of);
    RUN_TEST(test_server_change_done);
    RUN_TEST(test_gmail_queue_change);
    if (saved[0]) test_set_home(saved);
}
