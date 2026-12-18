/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The keys of the message list that change the marked messages. */
#include "screen_internal.h"
#include "sort_ctx.h"
#include "history_service.h"
#include "history_view.h"
#include "sync_lock.h"
#include "sync_flags.h"
#include "server_push.h"
#include "cron_table.h"
#include "notice_log.h"
#include "input_line.h"
#include "view_doc.h"
#include "status_line.h"
#include <tuikit/text.h>
#include <tuikit/dialog.h>
#include "fs_util.h"
#include "html_render.h"
#include "imap_util.h"
#include "raii.h"
#include "logger.h"
#include "platform/path.h"
#include "platform/clock.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <stdint.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <errno.h>

static const char *bulk_folder(const BulkCtx *b, int ei) {
    return b->entries[ei].folder[0] ? b->entries[ei].folder : b->folder;
}

/* Writes the entry's flags to the manifest(s) like the single-key handlers. */
static void bulk_save_flags(BulkCtx *b, int ei) {
    const char *uid = b->entries[ei].uid;
    const char *efolder = bulk_folder(b, ei);
    ManifestEntry *me = manifest_find(b->manifest, uid);
    if (me) me->flags = b->entries[ei].flags;
    if (b->is_virtual_flags) {
        Manifest *fm = manifest_load(efolder);
        if (fm) {
            ManifestEntry *fme = manifest_find(fm, uid);
            if (fme) { fme->flags = b->entries[ei].flags; manifest_save(efolder, fm); }
            manifest_free(fm);
        }
    } else if (!b->is_virtual_search) {
        manifest_save(efolder, b->manifest);
    }
}

/** Sets (@p want_bit 1) or clears (0) one flag bit of entry @p ei; the
 *  server's \Seen goes the other way round for MSG_FLAG_UNSEEN. */
static int bulk_set_flag(BulkCtx *b, int ei, int bit, const char *flag_name,
                         int want_bit) {
    MsgEntry *e = &b->entries[ei];
    int currently = (e->flags & bit) != 0;
    if (currently == (want_bit != 0)) return 0;
    const char *uid = e->uid;
    const char *efolder = bulk_folder(b, ei);
    int add_flag = (bit == MSG_FLAG_UNSEEN) ? !want_bit : want_bit;

    local_pending_flag_add(efolder, uid, flag_name, add_flag);
    e->flags ^= bit;
    bulk_save_flags(b, ei);
    history_note_flag(b->cfg, efolder, uid, bit, currently, want_bit != 0);

    int rc = 0;
    if (b->is_gmail) {
        const char *lbl = (bit == MSG_FLAG_UNSEEN)  ? "UNREAD"
                        : (bit == MSG_FLAG_FLAGGED) ? "STARRED" : NULL;
        if (lbl) {
            if (want_bit) {
                label_idx_add(lbl, uid);
                local_hdr_update_labels("", uid, &lbl, 1, NULL, 0);
            } else {
                label_idx_remove(lbl, uid);
                local_hdr_update_labels("", uid, NULL, 0, &lbl, 1);
            }
        } else {
            local_hdr_update_flags("", uid, e->flags);
        }
        char push_err[256];
        rc = push_background(b->proc, &(PushRequest){ b->cfg, uid, flag_name, add_flag },
                             push_err, sizeof(push_err));
        if (rc != 0) notice_log_add(NOTICE_ERROR, push_err);
    } else if (b->mc) {
        rc = emc_set_flag(b->mc, uid, flag_name, add_flag);
    }
    return rc == 0 ? 0 : -1;
}

/** Adds (@p on 1) or removes (0) a Gmail label on entry @p ei; @p record 0
 *  leaves the history step to the caller (a move is one step). */
static int bulk_label_q(BulkCtx *b, int ei, const char *label, int on, int record) {
    const char *uid = b->entries[ei].uid;
    const int had = label_idx_contains(label, uid) > 0;
    int rc = 0;
    if (b->mc) rc = emc_modify_label(b->mc, uid, label, on);
    else rc = local_pending_label_add(uid, label, on);   /* offline: queue */
    if (on) {
        label_idx_add(label, uid);
        local_hdr_update_labels("", uid, &label, 1, NULL, 0);
    } else {
        label_idx_remove(label, uid);
        local_hdr_update_labels("", uid, NULL, 0, &label, 1);
    }
    if (record && had != (on != 0)) history_note_label(b->cfg, uid, label, on != 0);
    return rc == 0 ? 0 : -1;
}

int bulk_label(BulkCtx *b, int ei, const char *label, int on) {
    return bulk_label_q(b, ei, label, on, 1);
}

/** Moves entry @p ei to folder @p target (IMAP) or to the label @p target
 *  taking the current label away (Gmail). */
int bulk_move(BulkCtx *b, int ei, const char *target) {
    const char *uid = b->entries[ei].uid;
    const char *efolder = bulk_folder(b, ei);
    int rc = 0;
    if (b->is_gmail) {
        const int leaves = efolder[0] != '_' && strcmp(efolder, target) != 0;
        if (leaves)
            rc |= bulk_label_q(b, ei, efolder, 0, 0);
        rc |= bulk_label_q(b, ei, target, 1, !leaves);
        if (leaves && rc == 0) history_note_gmail_move(b->cfg, uid, efolder, target);
        if (b->pend_label && efolder[0] != '_') b->pend_label[ei] = 1;
        return rc == 0 ? 0 : -1;
    }
    char *hist_msgid = history_message_id(efolder, uid);
    if (b->mc) rc = emc_move_to_folder(b->mc, uid, target);
    if (rc != 0 || !b->mc)   /* no connection or refused: queue for the sync */
        rc = local_pending_move_add(efolder, uid, target);
    if (rc == 0) history_note_move(b->cfg, "move", efolder, uid, target, hist_msgid);
    free(hist_msgid);
    if (rc == 0) {
        manifest_remove(b->manifest, uid);
        if (b->pend_remove) b->pend_remove[ei] = 1;
        if (!b->is_virtual_flags && !b->is_virtual_search)
            manifest_save(efolder, b->manifest);
    }
    return rc == 0 ? 0 : -1;
}

/** Trash (or, in the trash, delete for good) entry @p ei. */
static int bulk_delete(BulkCtx *b, int ei) {
    const char *uid = b->entries[ei].uid;
    const char *efolder = bulk_folder(b, ei);
    int rc = 0;
    if (b->is_gmail) {
        int in_trash = strcmp(b->folder, "_trash") == 0;
        if (in_trash) {
            rc = gmail_delete_now(b->cfg, b->mc, uid);
            if (rc == 0) {
                label_idx_remove("_trash", uid);
                history_note_delete(b->cfg, b->folder, uid, NULL);
            }
        } else {
            gmail_trash_or_queue(b->mc, uid);
            char **all_labels = NULL;
            int all_count = 0;
            char *held = calloc(1, 1);
            size_t held_len = 0;
            label_idx_list(&all_labels, &all_count);
            for (int j = 0; j < all_count; j++) {
                if (held && strcmp(all_labels[j], "_trash") != 0 &&
                    label_idx_contains(all_labels[j], uid) > 0) {
                    char *t = realloc(held, held_len + strlen(all_labels[j]) + 2);
                    if (t) {
                        held = t;
                        held_len += (size_t)sprintf(held + held_len, "%s%s",
                                                    held_len ? "," : "", all_labels[j]);
                    }
                }
                label_idx_remove(all_labels[j], uid);
                free(all_labels[j]);
            }
            free(all_labels);
            label_idx_add("_trash", uid);
            history_note_gmail_trash(b->cfg, uid, held);
            free(held);
        }
    } else {
        char msg[80];
        char *hist_msgid = history_message_id(efolder, uid);
        const char *trf = b->cfg->trash_folder ? b->cfg->trash_folder : "Trash";
        rc = imap_trash_or_queue(b->mc, b->cfg, efolder, uid, msg, sizeof(msg));
        if (rc == 0) {
            if (strcmp(efolder, trf) == 0)
                history_note_delete(b->cfg, efolder, uid, hist_msgid);
            else
                history_note_move(b->cfg, "trash", efolder, uid, trf, hist_msgid);
        }
        free(hist_msgid);
    }
    if (rc == 0) {
        manifest_remove(b->manifest, uid);
        if (b->pend_remove) b->pend_remove[ei] = 1;
        if (!b->is_virtual_flags && !b->is_virtual_search)
            manifest_save(efolder, b->manifest);
    }
    return rc == 0 ? 0 : -1;
}

/* ── The keys that change state in the message list (EMAIL-175) ──────────
 *
 * The registry keys ('*', '+', '-', '!', 'd', Delete) and the actions of the
 * '-' menu act on the marked rows, or on the row under the cursor when none
 * is marked.  Routine ones happen at once, in the list and on the server; a
 * delete asks first, naming the message; the actions that start a process
 * or cannot be undone are confirmed by the table (key_table.c). */

/** Sets (@p want 1) or clears (0) the junk flag of entry @p ei, locally and on the server. */
static int bulk_junk(BulkCtx *b, int ei, int want) {
    MsgEntry *e = &b->entries[ei];
    int is_junk = (e->flags & MSG_FLAG_JUNK) != 0;
    if (is_junk == (want != 0)) return 0;
    const char *uid = e->uid;
    if (want) e->flags |= MSG_FLAG_JUNK;
    else      e->flags &= ~MSG_FLAG_JUNK;
    bulk_save_flags(b, ei);
    history_note_junk(b->cfg, uid, want != 0);
    int rc = 0;
    if (b->is_gmail) {
        char push_err[256];
        rc = push_background(b->proc, &(PushRequest){ b->cfg, uid, NULL, want != 0 },
                             push_err, sizeof(push_err));
        if (rc != 0) notice_log_add(NOTICE_ERROR, push_err);
    } else if (b->mc)
        rc = want ? emc_mark_junk(b->mc, uid) : emc_mark_notjunk(b->mc, uid);
    return rc == 0 ? 0 : -1;
}

/** Gmail archive: takes every label off entry @p ei and files it as archived. */
static void gmail_archive_one(BulkCtx *b, int ei) {
    const char *uid = b->entries[ei].uid;
    char *lbl_str = local_hdr_get_labels("", uid);
    const int hist_unread = label_idx_contains("UNREAD", uid) > 0;
    char hist_removed[1024] = "";
    if (lbl_str) {
        int n = 1;
        for (const char *p = lbl_str; *p; p++) if (*p == ',') n++;
        char **rm   = malloc((size_t)n * sizeof(char *));
        char *copy  = strdup(lbl_str);
        int   rm_n  = 0;
        if (rm && copy) {
            char *tok = copy, *sep;
            while (tok && *tok) {
                sep = strchr(tok, ',');
                if (sep) *sep = '\0';
                if (tok[0]) {
                    if (tok[0] != '_') {
                        label_idx_remove(tok, uid);
                        size_t hl = strlen(hist_removed);
                        if (hl + strlen(tok) + 2 < sizeof(hist_removed))
                            snprintf(hist_removed + hl, sizeof(hist_removed) - hl,
                                     "%s%s", hl ? "," : "", tok);
                    }
                    rm[rm_n++] = tok;
                    if (strcmp(tok, "IMPORTANT") != 0 &&
                        strncmp(tok, "CATEGORY_", 9) != 0) {
                        gmail_label_push(b->mc, uid, tok, 0);
                    }
                }
                tok = sep ? sep + 1 : NULL;
            }
            local_hdr_update_labels("", uid, NULL, 0, (const char **)rm, rm_n);
        }
        free(copy); free(rm); free(lbl_str);
    }
    label_idx_remove("UNREAD", uid);
    {
        int new_flags = b->entries[ei].flags & ~MSG_FLAG_UNSEEN;
        local_hdr_update_flags("", uid, new_flags);
        b->entries[ei].flags = new_flags;
    }
    gmail_label_push(b->mc, uid, "UNREAD", 0);
    label_idx_add("_nolabel", uid);
    history_note_gmail_archive(b->cfg, uid, hist_removed, hist_unread);
    if (b->pend_label) b->pend_label[ei] = 1;
}

/** Gmail restore from Trash to the inbox. */
static void gmail_restore_one(BulkCtx *b, int ei) {
    const char *uid = b->entries[ei].uid;
    label_idx_remove("_trash", uid);
    label_idx_add("INBOX", uid);
    history_note_gmail_move(b->cfg, uid, "_trash", "INBOX");
    {
        const char *add_lbl = "INBOX";
        const char *rm_lbl  = "TRASH";
        local_hdr_update_labels("", uid, &add_lbl, 1, &rm_lbl, 1);
    }
    if (b->mc) {
        gmail_label_push(b->mc, uid, "TRASH", 0);
        gmail_label_push(b->mc, uid, "INBOX", 1);
    } else {
        /* Offline: a trash still queued is cancelled, else queue the restore */
        if (!gmail_unqueue_label(uid, "_trash", 1))
            local_pending_label_add(uid, "_trash", 0);
        local_pending_label_add(uid, "INBOX", 1);
    }
    if (b->pend_restore) b->pend_restore[ei] = 1;
}

/** Gmail: takes the current label (the list's folder) off entry @p ei; the
 *  second time on the same row puts it back. */
static void gmail_rm_label_one(BulkCtx *b, int ei, char *fb, size_t fsz) {
    const char *folder = b->folder;
    if (folder[0] == '_') return;
    const char *uid = b->entries[ei].uid;
    if (b->pend_label && b->pend_label[ei]) {
        gmail_label_push(b->mc, uid, folder, 1);
        label_idx_add(folder, uid);
        local_hdr_update_labels("", uid, &folder, 1, NULL, 0);
        label_idx_remove("_nolabel", uid);
        b->pend_label[ei] = 0;
        history_note_label(b->cfg, uid, folder, 1);
        snprintf(fb, fsz, "Undo: %s restored", folder);
        return;
    }
    gmail_label_push(b->mc, uid, folder, 0);
    label_idx_remove(folder, uid);
    local_hdr_update_labels("", uid, NULL, 0, &folder, 1);
    history_note_label(b->cfg, uid, folder, 0);
    char *lbl = local_hdr_get_labels("", uid);
    int has_real = 0;
    if (lbl) {
        char *tok = lbl, *s;
        while (tok && *tok) {
            s = strchr(tok, ',');
            size_t tl = s ? (size_t)(s - tok) : strlen(tok);
            char lb[64];
            if (tl >= sizeof(lb)) tl = sizeof(lb) - 1;
            memcpy(lb, tok, tl); lb[tl] = '\0';
            if (strcmp(lb, folder) != 0 && strcmp(lb, "UNREAD") != 0 &&
                strcmp(lb, "IMPORTANT") != 0 && strncmp(lb, "CATEGORY_", 9) != 0)
                has_real = 1;
            tok = s ? s + 1 : NULL;
        }
        free(lbl);
    }
    if (!has_real) label_idx_add("_nolabel", uid);
    if (b->pend_remove) b->pend_remove[ei] = 0;
    if (b->pend_label)  b->pend_label[ei]  = 1;
    snprintf(fb, fsz, "Label removed: %s", folder);
}

/** "Sender - Subject" of entry @p ei, for a dialog that names the message. */
static void msg_describe(const BulkCtx *b, int ei, char *out, size_t sz) {
    ManifestEntry *me = manifest_find(b->manifest, b->entries[ei].uid);
    char from[128], subj[160];
    cut_utf8(from, sizeof(from),
             (me && me->from && me->from[0]) ? me->from : "(no from)", 80);
    cut_utf8(subj, sizeof(subj),
             (me && me->subject && me->subject[0]) ? me->subject : "(no subject)", 120);
    snprintf(out, sz, "\"%s - %s\"", from, subj);
}

/** Whether entry @p ei lies in the Trash (a delete there is for good). */
static int bulk_in_trash(const BulkCtx *b, int ei) {
    if (b->is_gmail) return strcmp(b->folder, "_trash") == 0;
    const char *trf = b->cfg->trash_folder ? b->cfg->trash_folder : "Trash";
    return strcmp(bulk_folder(b, ei), trf) == 0;
}

/** The question of the delete dialog: it names the message (sender and
 *  subject), or the count of messages. */
void delete_question(const BulkCtx *b, const int *tg, int nt, int marked,
                            char *out, size_t sz) {
    int for_good = bulk_in_trash(b, tg[0]);
    if (nt == 1) {
        char d[400];
        msg_describe(b, tg[0], d, sizeof(d));
        snprintf(out, sz, for_good ? "Delete %s for good" : "Move %s to Trash", d);
    } else {
        snprintf(out, sz, for_good ? "Delete %d %smessages for good"
                                   : "Move %d %smessages to Trash",
                 nt, marked ? "marked " : "");
    }
}

/** Asks for one line on the bottom rows; returns 1 when entered and not empty. */
static int ask_line(const char *prompt, char *buf, size_t size) {
    int trows = terminal_rows();
    if (trows <= 0) trows = 24;
    InputLine il = {0};
    buf[0] = '\0';
    input_line_init(&il, buf, size, NULL);
    return input_line_run(&il, trows - 1, prompt) && buf[0];
}

/**
 * Performs @p act on the @p nt entries @p tg (indexes into the entries), the
 * marked rows or the row under the cursor, and leaves a message in @p fb.
 * @param view       The table's view, for the confirmation.
 * @param confirmed  1 when the '-' menu has asked already.
 * @return 1 when the marks should be cleared (something was done), else 0.
 */
int list_act(EmailAction act, BulkCtx *b, const int *tg, int nt, int marked,
                    const char *view, int confirmed, char *fb, size_t fsz) {
    int done = 0, failed = 0;
    const char *one = "", *many = "";      /* the message for one / several */
    char argbuf[256] = "";
    int first_flags = b->entries[tg[0]].flags;

    switch (act) {
    case EA_STAR: {
        int want = !(first_flags & MSG_FLAG_FLAGGED);
        for (int i = 0; i < nt; i++)
            if (bulk_set_flag(b, tg[i], MSG_FLAG_FLAGGED, "\\Flagged", want) == 0) done++; else failed++;
        one = want ? "Starred" : "Unstarred";
        many = want ? "starred" : "unstarred";
        break;
    }
    case EA_READ: {
        int unseen = !(first_flags & MSG_FLAG_UNSEEN);   /* '+' toggles */
        for (int i = 0; i < nt; i++)
            if (bulk_set_flag(b, tg[i], MSG_FLAG_UNSEEN, "\\Seen", unseen) == 0) done++; else failed++;
        one = unseen ? "Marked as unread" : "Marked as read";
        many = unseen ? "marked unread" : "marked read";
        break;
    }
    case EA_DONE: {
        int want = !(first_flags & MSG_FLAG_DONE);
        for (int i = 0; i < nt; i++)
            if (bulk_set_flag(b, tg[i], MSG_FLAG_DONE, "$Done", want) == 0) done++; else failed++;
        one = want ? "Marked done" : "Marked not done";
        many = want ? "marked done" : "marked not done";
        break;
    }
    case EA_JUNK: {
        int want = !(first_flags & MSG_FLAG_JUNK);
        for (int i = 0; i < nt; i++)
            if (bulk_junk(b, tg[i], want) == 0) done++; else failed++;
        one = want ? "Marked as junk" : "Marked as not-junk";
        many = want ? "marked junk" : "marked not junk";
        break;
    }
    case EA_DELETE: {
        char q[600];
        delete_question(b, tg, nt, marked, q, sizeof(q));
        if (!confirmed && !ekeys_confirm(view, EA_DELETE, q)) {
            snprintf(fb, fsz, "Not deleted");
            return 0;
        }
        int for_good = bulk_in_trash(b, tg[0]);
        for (int i = 0; i < nt; i++)
            if (bulk_delete(b, tg[i]) == 0) done++; else failed++;
        one = for_good ? "Permanently deleted" : "Moved to Trash";
        many = for_good ? "deleted for good" : "moved to Trash";
        break;
    }
    case EA_ARCHIVE:
        if (strcmp(b->folder, "_nolabel") == 0) {
            snprintf(fb, fsz, "Already in Archive \xe2\x80\x94 no change");
            return 0;
        }
        for (int i = 0; i < nt; i++) { gmail_archive_one(b, tg[i]); done++; }
        one = "Archived"; many = "archived";
        break;
    case EA_RESTORE:
        for (int i = 0; i < nt; i++) { gmail_restore_one(b, tg[i]); done++; }
        one = "Restored to Inbox"; many = "restored to Inbox";
        break;
    case EA_RM_LABEL:
        if (b->folder[0] == '_') {
            snprintf(fb, fsz, "Not in a label \xe2\x80\x94 no change");
            return 0;
        }
        if (nt == 1) {
            gmail_rm_label_one(b, tg[0], fb, fsz);
            return 1;
        }
        for (int i = 0; i < nt; i++) { gmail_rm_label_one(b, tg[i], fb, fsz); done++; }
        many = "label removed from";
        break;
    case EA_ADD_LABEL:
    case EA_REMOVE_LABEL:
        if (!ask_line(act == EA_ADD_LABEL ? "Add label: " : "Remove label: ",
                      argbuf, sizeof(argbuf)))
            return 0;
        for (int i = 0; i < nt; i++)
            if (bulk_label(b, tg[i], argbuf, act == EA_ADD_LABEL) == 0) done++; else failed++;
        one = many = act == EA_ADD_LABEL ? "labelled" : "label removed from";
        break;
    case EA_MOVE:
        if (!ask_line(b->is_gmail ? "Move to label: " : "Move to folder: ",
                      argbuf, sizeof(argbuf)))
            return 0;
        for (int i = 0; i < nt; i++)
            if (bulk_move(b, tg[i], argbuf) == 0) done++; else failed++;
        one = many = "moved";
        break;
    default:
        return 0;
    }
    if (failed)
        snprintf(fb, fsz, "%d message(s) %s, %d failed", done, many, failed);
    else if (nt == 1 && one[0])
        snprintf(fb, fsz, "%s", one);
    else
        snprintf(fb, fsz, "%d message(s) %s", done, many);
    return done > 0;
}
