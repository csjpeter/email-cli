/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* What the screens of the mail service share among themselves. */
#ifndef SCREEN_INTERNAL_H
#define SCREEN_INTERNAL_H

#include <tuikit/tree.h>
#include "email_internal.h"
#include "tui_frame.h"
#include "key_table.h"

/* ── Show helpers ────────────────────────────────────────────────────── */

/* Header bar: bold white on blue (policies/tui-interface-model.md, Palette). */
#define TUI_HDR_ON "\033[1;37;44m"

typedef struct {
    char               **names;
    int                  count;
    char                 sep;
    const FolderStatus  *statuses;
    int                  tree;        /* 1 tree, 0 flat */
    const int           *vis;         /* flat: indexes into names[] */
    int                  vf[FB_PREFIX]; /* counts of the virtual rows */
    int                  selected;    /* the cursor row: never dimmed */
    const char          *prefix;      /* flat: the folder being looked into, or NULL */
    const tui_tree      *tw;          /* tree: which branches are open */
    const tui_treerow   *trows;       /* tree: the depth of each folder */
} FolderModel;

/* ── Bulk actions on the marked messages of the TUI list (EMAIL-86) ─────
 *
 * The marked rows are the table's marks (Space marks and steps down); the
 * action menu (m) applies one change to every marked message, or to the
 * message under the cursor when none is marked.  Each function does what the
 * single-message key does for one entry, and returns 0 or -1; a failure is
 * counted and the rest are still done. */
typedef struct {
    const Config *cfg;
    emc_client   *mc;               /* may be NULL (offline: queued for sync) */
    Manifest     *manifest;
    MsgEntry     *entries;
    const char   *folder;
    int           is_gmail;
    int           is_virtual_flags;
    int           is_virtual_search;
    int          *pend_remove;      /* may be NULL */
    int          *pend_label;       /* may be NULL */
    int          *pend_restore;     /* may be NULL */
    const PlatformProcessPort *proc; /* the background pushes; NULL: the real ones */
} BulkCtx;

/* Model of the accounts table (tui_table): the rows are the accounts. */
typedef struct {
    const AccountEntry *accounts;
    const int          *unseen;
    const int          *flagged;
} AccountsModel;

void attach_cell(void *ctx, int i, int col, tui_table_cell *c);

tui_treerow *fb_make_rows(char **names, int count, char sep);

void folders_row(void *ctx, int i, tui_table_row *r);

void folders_cell(void *ctx, int i, int col, tui_table_cell *c);

int bulk_label(BulkCtx *b, int ei, const char *label, int on);

/** Moves entry @p ei to folder @p target (IMAP) or to the label @p target
 *  taking the current label away (Gmail). */
int bulk_move(BulkCtx *b, int ei, const char *target);

/** The question of the delete dialog: it names the message (sender and
 *  subject), or the count of messages. */
void delete_question(const BulkCtx *b, const int *tg, int nt, int marked,
                            char *out, size_t sz);

/**
 * Performs @p act on the @p nt entries @p tg (indexes into the entries), the
 * marked rows or the row under the cursor, and leaves a message in @p fb.
 * @param view       The table's view, for the confirmation.
 * @param confirmed  1 when the '-' menu has asked already.
 * @return 1 when the marks should be cleared (something was done), else 0.
 */
int list_act(EmailAction act, BulkCtx *b, const int *tg, int nt, int marked,
                    const char *view, int confirmed, char *fb, size_t fsz);

void msglist_row(void *ctx, int i, tui_table_row *r);

void msglist_cell(void *ctx, int i, int col, tui_table_cell *c);

void labels_row(void *ctx, int i, tui_table_row *r);

void labels_cell(void *ctx, int i, int col, tui_table_cell *c);

void accounts_cell(void *ctx, int i, int col, tui_table_cell *cell);

#endif /* SCREEN_INTERNAL_H */
