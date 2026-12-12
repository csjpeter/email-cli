/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-12 */
/* The pushes of changes to the server, and their refusals said and queued (EMAIL-343). */
#include "server_push.h"
#include "local_store.h"
#include "notice_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int pending_after_push(void *entries, size_t size, int count, const int *failed) {
    unsigned char *e = entries;
    int keep = 0;
    for (int i = 0; i < count; i++) {
        if (!failed[i]) continue;
        if (keep != i) memmove(e + (size_t)keep * size, e + (size_t)i * size, size);
        keep++;
    }
    return keep;
}

const char *server_words(emc_client *mc, char *buf, size_t size) {
    const char *why = mc ? emc_last_error(mc) : NULL;
    int has = why && why[0];
    snprintf(buf, size, "%s%.300s", has ? ": " : "", has ? why : "");
    return buf;
}

/* One queued flag change to the server; a refusal is said on stderr. */
static int push_flag(emc_client *mc, const char *folder, const PendingFlag *f) {
    if (emc_set_flag(mc, f->uid, f->flag_name, f->add) == 0) return 0;
    char why[320];
    fprintf(stderr, "  WARN: %s %s on message %s in %s failed%s; "
            "it stays queued for the next sync\n", f->add ? "setting" : "clearing",
            f->flag_name, f->uid, folder, server_words(mc, why, sizeof(why)));
    return 1;
}

int sync_flush_flags(emc_client *mc, const char *folder) {
    int count = 0;
    PendingFlag *pending = local_pending_flag_load(folder, &count);
    if (!pending || count <= 0) { free(pending); return 0; }
    int *failed = calloc((size_t)count, sizeof(int));
    if (!failed) {
        fprintf(stderr, "  WARN: out of memory: the flag changes of %s stay queued\n", folder);
        free(pending);
        return -1;
    }
    int nfail = 0;
    for (int i = 0; i < count; i++)
        nfail += failed[i] = push_flag(mc, folder, &pending[i]);
    int keep = pending_after_push(pending, sizeof(*pending), count, failed);
    int saved = local_pending_flag_save(folder, pending, keep);
    free(failed);
    free(pending);
    return nfail || saved != 0 ? -1 : 0;
}

/* One queued move to the server; a refusal is said on stderr. */
static int push_move(emc_client *mc, const char *folder, const PendingMove *m) {
    if (emc_move_to_folder(mc, m->uid, m->target_folder) == 0) return 0;
    char why[320];
    fprintf(stderr, "  WARN: move of message %s from %s to '%s' failed%s; "
            "it stays queued for the next sync\n", m->uid, folder, m->target_folder,
            server_words(mc, why, sizeof(why)));
    return 1;
}

int sync_flush_moves(emc_client *mc, const char *folder) {
    int count = 0;
    PendingMove *moves = local_pending_move_load(folder, &count);
    if (!moves || count <= 0) { free(moves); return 0; }
    int *failed = calloc((size_t)count, sizeof(int));
    if (!failed) {
        fprintf(stderr, "  WARN: out of memory: the moves of %s stay queued\n", folder);
        free(moves);
        return -1;
    }
    int nfail = 0;
    for (int i = 0; i < count; i++)
        nfail += failed[i] = push_move(mc, folder, &moves[i]);
    int keep = pending_after_push(moves, sizeof(*moves), count, failed);
    int saved = local_pending_move_save(folder, moves, keep);
    free(failed);
    free(moves);
    return nfail || saved != 0 ? -1 : 0;
}

int server_change_done(emc_status status, emc_client *mc, ServerChange *c) {
    c->text[0] = '\0';
    if (status == EMC_OK) return 0;
    char why[320];
    server_words(mc, why, sizeof(why));
    snprintf(c->text, sizeof(c->text), "Server refused %s of message %s%s%s",
             c->what, c->uid, why[0] ? why : ": ", why[0] ? "" : emc_strerror(status));
    if (c->queued) {
        size_t n = strlen(c->text);
        snprintf(c->text + n, sizeof(c->text) - n, "; it stays queued for the next sync");
    }
    notice_log_add(NOTICE_ERROR, c->text);
    return -1;
}

const char *server_flag_push(emc_client *mc, const char *flag, int add, ServerChange *c) {
    /* the result is c->text and the notice log; the caller queued the change */
    (void)server_change_done(emc_set_flag(mc, c->uid, flag, add), mc, c);
    return c->text;
}

const char *server_junk_push(emc_client *mc, const char *folder, int junk, ServerChange *c) {
    emc_status st = junk ? emc_mark_junk(mc, c->uid) : emc_mark_notjunk(mc, c->uid);
    if (server_change_done(st, mc, c) == 0) return c->text;
    /* a queue that cannot be written is reported by the store */
    if (local_pending_flag_add(folder, c->uid, "$NotJunk", !junk) == 0)
        (void)local_pending_flag_add(folder, c->uid, "$Junk", junk);
    return c->text;
}

void gmail_label_push(emc_client *mc, const char *uid, const char *label, int on) {
    if (mc) {
        char what[300];
        snprintf(what, sizeof(what), "%s label %.256s", on ? "adding the" : "removing the", label);
        ServerChange c = { what, uid, 1, "" };
        if (server_change_done(emc_modify_label(mc, uid, label, on), mc, &c) == 0) return;
    }
    (void)local_pending_label_add(uid, label, on);   /* a failure is reported by the store */
}

int gmail_queue_change(const char *uid, const char *flag_name, int on) {
    if (!flag_name) {                       /* the junk mark: SPAM in, INBOX out */
        int rc = local_pending_label_add(uid, "SPAM", on);
        return local_pending_label_add(uid, "INBOX", !on) == 0 ? rc : -1;
    }
    if (strcmp(flag_name, "\\Flagged") == 0) return local_pending_label_add(uid, "STARRED", on);
    if (strcmp(flag_name, "\\Seen") == 0)    return local_pending_label_add(uid, "UNREAD", !on);
    char text[256];
    snprintf(text, sizeof(text), "Cannot queue %s of message %s for Gmail: no label stands for it",
             flag_name, uid);
    notice_log_add(NOTICE_ERROR, text);
    return -1;
}
