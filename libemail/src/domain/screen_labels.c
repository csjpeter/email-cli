/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The Gmail label picker and label browser screens. */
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

/* ── Gmail Label Picker Popup ────────────────────────────────────────── */

/**
 * Show a popup overlay with checkboxes for each label.
 * The user can toggle labels on/off with Enter/Space, navigate with arrows.
 * Applies changes via emc_set_flag and updates local .idx.
 * Returns when the user presses ESC/Backspace/q.
 */
/** Add (@p adding = 1) or remove label @p lid on message @p uid: the local
 *  index, the .hdr and, with a client, the server.  Adding a real label (not
 *  UNREAD/STARRED/CATEGORY_) implicitly moves the message out of the virtual
 *  archive (_nolabel) and out of the trash. */
void apply_label_change(const Config *cfg, emc_client *mc,
                               const char *uid, const char *lid,
                               int adding) {
    if (adding) {
        label_idx_add(lid, uid);
        local_hdr_update_labels("", uid, &lid, 1, NULL, 0);
        if (strcmp(lid, "UNREAD") != 0 &&
            strcmp(lid, "STARRED") != 0 &&
            strncmp(lid, "CATEGORY_", 9) != 0) {
            /* Unarchive: remove from _nolabel virtual archive index */
            if (label_idx_contains("_nolabel", uid))
                label_idx_remove("_nolabel", uid);
            /* Untrash: remove TRASH label from local index, .hdr, API */
            if (label_idx_contains("_trash", uid)) {
                const char *trash_id = "TRASH";
                label_idx_remove("_trash", uid);
                local_hdr_update_labels("", uid, NULL, 0, &trash_id, 1);
                gmail_label_push(mc, uid, "TRASH", 0);
            }
        }
    } else {
        label_idx_remove(lid, uid);
        local_hdr_update_labels("", uid, NULL, 0, &lid, 1);
    }
    gmail_label_push(mc, uid, lid, adding);   /* a refusal is noted and queued */
    history_note_label(cfg, uid, lid, adding != 0);
}

void show_label_picker(const Config *cfg, emc_client *mc, const char *uid,
                               char *feedback_out, int feedback_cap) {
    /* Collect available labels from local .idx files */
    char **all_labels = NULL;
    int all_count = 0;
    label_idx_list(&all_labels, &all_count);
    /* In the order of the label browser: by name (EMAIL-213). */
    if (all_count > 1) qsort(all_labels, (size_t)all_count, sizeof(char *), cmp_str);

    /* Build display: system labels (UNREAD, INBOX, STARRED, SENT, DRAFTS) first,
     * then user-defined labels.  Skip _nolabel, _spam, _trash (system-managed). */
    char **pick_ids   = NULL;
    char **pick_names = NULL;
    int  *pick_on     = NULL;
    int  pick_count = 0;

    /* Add system labels first */
    static const char *sys_pick[] = {"UNREAD", "INBOX", "STARRED", "SENT", "DRAFTS"};
    const int sys_count = (int)(sizeof(sys_pick)/sizeof(sys_pick[0]));
    pick_ids   = calloc((size_t)(sys_count + all_count), sizeof(char *));
    pick_names = calloc((size_t)(sys_count + all_count), sizeof(char *));
    pick_on    = calloc((size_t)(sys_count + all_count), sizeof(int));
    if (!pick_ids || !pick_names || !pick_on) {     /* no memory: no picker */
        free(pick_ids); free(pick_names); free(pick_on);
        for (int i = 0; i < all_count; i++) free(all_labels[i]);
        free(all_labels);
        return;
    }
    for (int s = 0; s < sys_count; s++) {
        pick_ids[pick_count]   = strdup(sys_pick[s]);
        pick_names[pick_count] = strdup(sys_pick[s]);
        pick_on[pick_count]    = label_idx_contains(sys_pick[s], uid);
        pick_count++;
    }
    /* Add user labels */
    for (int i = 0; i < all_count; i++) {
        if (is_system_or_special_label(all_labels[i])) {
            free(all_labels[i]);
            continue;
        }
        pick_ids[pick_count]   = all_labels[i]; /* transfer ownership */
        char *resolved = local_gmail_label_name_lookup(all_labels[i]);
        pick_names[pick_count] = resolved ? resolved : strdup(all_labels[i]);
        pick_on[pick_count]    = label_idx_contains(all_labels[i], uid);
        pick_count++;
    }
    free(all_labels);

    if (pick_count == 0) {
        free(pick_ids); free(pick_names); free(pick_on);
        return;
    }

    /* Remember initial label state for post-picker feedback computation */
    int *pick_initial = malloc((size_t)pick_count * sizeof(int));
    if (pick_initial)
        memcpy(pick_initial, pick_on, (size_t)pick_count * sizeof(int));
    /* Capture virtual-folder membership before any changes */
    int was_in_nolabel = label_idx_contains("_nolabel", uid);
    int was_in_trash   = label_idx_contains("_trash", uid);

    /* The labels as a checklist of libtuikit (EMAIL-110): Space ticks, Enter
     * applies what was ticked, Esc leaves everything as it was. */
    unsigned char *ticked = calloc((size_t)pick_count, 1);
    if (ticked) {
        for (int i = 0; i < pick_count; i++) ticked[i] = pick_on[i] ? 1 : 0;
        tui_dialog dlg;
        if (tui_dialog_checklist(&dlg, "Toggle Labels", (const char *const *)pick_names,
                                 pick_count, ticked, 0) == 0) {
            if (tui_frame_run_dialog(&dlg) == TUI_DIALOG_OK) {
                for (int i = 0; i < pick_count; i++) {
                    int now = tui_dialog_is_checked(&dlg, i);
                    if (now == (pick_on[i] ? 1 : 0)) continue;
                    pick_on[i] = now;
                    apply_label_change(cfg, mc, uid, pick_ids[i], now);
                }
            }
            tui_dialog_free(&dlg);
        }
        free(ticked);
    }

    /* Compute feedback: diff pick_initial vs pick_on */
    if (feedback_out && feedback_cap > 0 && pick_initial) {
        int added = 0, removed = 0;
        char added_name[64]   = "";
        char removed_name[64] = "";
        int real_added = 0;
        for (int i = 0; i < pick_count; i++) {
            if (pick_on[i] && !pick_initial[i]) {
                added++;
                if (!added_name[0]) {
                    strncpy(added_name, pick_names[i], sizeof(added_name) - 1);
                    added_name[sizeof(added_name) - 1] = '\0';
                }
                /* "Real" label = not UNREAD/STARRED/CATEGORY_ */
                if (strcmp(pick_ids[i], "UNREAD")    != 0 &&
                    strcmp(pick_ids[i], "STARRED")   != 0 &&
                    strncmp(pick_ids[i], "CATEGORY_", 9) != 0)
                    real_added = 1;
            }
            if (!pick_on[i] && pick_initial[i]) {
                removed++;
                if (!removed_name[0]) {
                    strncpy(removed_name, pick_names[i], sizeof(removed_name) - 1);
                    removed_name[sizeof(removed_name) - 1] = '\0';
                }
            }
        }
        if (added + removed > 0) {
            if (was_in_trash && real_added)
                snprintf(feedback_out, (size_t)feedback_cap,
                         "%s added \xe2\x80\x94 restored from Trash", added_name);
            else if (was_in_nolabel && real_added)
                snprintf(feedback_out, (size_t)feedback_cap,
                         "%s added \xe2\x80\x94 moved out of Archive", added_name);
            else if (added + removed == 1) {
                if (added == 1)
                    snprintf(feedback_out, (size_t)feedback_cap,
                             "Label added: %s", added_name);
                else
                    snprintf(feedback_out, (size_t)feedback_cap,
                             "Label removed: %s", removed_name);
            } else {
                snprintf(feedback_out, (size_t)feedback_cap, "Labels updated");
            }
        }
        /* If no changes, leave feedback_out unchanged (criterion 7) */
    }

    free(pick_initial);
    for (int i = 0; i < pick_count; i++) { free(pick_ids[i]); free(pick_names[i]); }
    free(pick_ids); free(pick_names); free(pick_on);
}

/* ── Gmail Label List (interactive) ──────────────────────────────────── */

/* System labels in display order.  id = .idx filename, name = display name. */
static const struct { const char *id; const char *name; } gmail_system_labels[] = {
    { "UNREAD",   "Unread"  },
    { "STARRED",  "Flagged" },
    { "INBOX",    "Inbox"   },
    { "SENT",     "Sent"    },
    { "DRAFTS",   "Drafts"  },
};
#define GMAIL_SYS_COUNT ((int)(sizeof(gmail_system_labels)/sizeof(gmail_system_labels[0])))
/* First 2 system labels are Tags/Flags; the rest (INBOX, SENT, DRAFTS) are Folders */
#define GMAIL_SYS_FLAGS   2
#define GMAIL_SYS_FOLDERS (GMAIL_SYS_COUNT - GMAIL_SYS_FLAGS)

/* Gmail automatic inbox category labels (shown as a separate section) */
static const struct { const char *id; const char *name; } gmail_cat_labels[] = {
    { "CATEGORY_PERSONAL",   "Personal"   },
    { "CATEGORY_SOCIAL",     "Social"     },
    { "CATEGORY_PROMOTIONS", "Promotions" },
    { "CATEGORY_UPDATES",    "Updates"    },
    { "CATEGORY_FORUMS",     "Forums"     },
};
#define GMAIL_CAT_COUNT ((int)(sizeof(gmail_cat_labels)/sizeof(gmail_cat_labels[0])))

static const struct { const char *id; const char *name; } gmail_special_labels[] = {
    { "_nolabel", "Archive" },
    { "_spam",    "Spam"    },
    { "_trash",   "Trash (auto-delete: 30 days)" },
};
#define GMAIL_SPECIAL_COUNT ((int)(sizeof(gmail_special_labels)/sizeof(gmail_special_labels[0])))

void labels_row(void *ctx, int i, tui_table_row *r) {
    const LabelModel *m = ctx;
    int li = m->vrow[i];
    if (li < 0) {
        tui_table_row_kind(r, TUI_ROW_SECTION);
        tui_table_row_text(r, "");
        tui_table_row_style(r, tui_style_attrs(TUI_ATTR_DIM));
    } else if (m->hdr[li]) {
        tui_table_row_kind(r, TUI_ROW_SECTION);
        tui_table_row_text(r, m->names[li]);
        tui_table_row_style(r, tui_style_attrs(TUI_ATTR_DIM));
    }
}

void labels_cell(void *ctx, int i, int col, tui_table_cell *c) {
    const LabelModel *m = ctx;
    int li = m->vrow[i];
    char buf[16];
    if (col == 0) {
        fmt_thou(buf, sizeof(buf), label_idx_count(m->ids[li]));
        tui_table_cell_put(c, buf, TUI_STYLE_DEFAULT);
    } else {
        tui_table_cell_put(c, m->names[li], TUI_STYLE_DEFAULT);
    }
}

/* Build a flat label display list.  Returns count.
 * Layout: "── Tags / Flags ──" header, UNREAD+STARRED, user labels,
 *         "── Folders ──" header, INBOX+SENT+DRAFTS, categories, special.
 * is_header[i]=1 marks non-selectable section header rows. */
int build_label_display(
    char ***ids_out, char ***names_out, int **sep_out, int **is_header_out,
    char **user_labels, int user_count,
    char **cat_labels,  int cat_count)
{
    /* 2 section headers + flags + user + folders + cats + special */
    int total = 2 + GMAIL_SYS_FLAGS + user_count
              + GMAIL_SYS_FOLDERS + cat_count + GMAIL_SPECIAL_COUNT;
    char **ids   = calloc((size_t)total, sizeof(char *));
    char **names = calloc((size_t)total, sizeof(char *));
    int  *seps   = calloc((size_t)total, sizeof(int));
    int  *hdrs   = calloc((size_t)total, sizeof(int));
    if (!ids || !names || !seps || !hdrs) {
        free(ids); free(names); free(seps); free(hdrs); return 0;
    }

    int n = 0;

    /* ── Tags / Flags section ──────────────────────────────────────────── */
    ids[n] = strdup("__header__"); names[n] = strdup("Tags / Flags"); hdrs[n] = 1; n++;
    for (int i = 0; i < GMAIL_SYS_FLAGS; i++) {
        ids[n]   = strdup(gmail_system_labels[i].id);
        names[n] = strdup(gmail_system_labels[i].name);
        n++;
    }
    for (int i = 0; i < user_count; i++) {
        ids[n]   = strdup(user_labels[i]);
        char *disp = local_gmail_label_name_lookup(user_labels[i]);
        names[n] = disp ? disp : strdup(user_labels[i]);
        n++;
    }

    /* ── Folders section ───────────────────────────────────────────────── */
    ids[n] = strdup("__header__"); names[n] = strdup("Folders"); hdrs[n] = 1; n++;
    for (int i = GMAIL_SYS_FLAGS; i < GMAIL_SYS_COUNT; i++) {
        ids[n]   = strdup(gmail_system_labels[i].id);
        names[n] = strdup(gmail_system_labels[i].name);
        n++;
    }
    for (int i = 0; i < cat_count; i++) {
        ids[n] = strdup(cat_labels[i]);
        const char *disp = cat_labels[i];
        for (int k = 0; k < GMAIL_CAT_COUNT; k++)
            if (strcmp(cat_labels[i], gmail_cat_labels[k].id) == 0)
                { disp = gmail_cat_labels[k].name; break; }
        names[n] = strdup(disp);
        n++;
    }
    /* Special labels with a thin separator before the first */
    seps[n] = 1;
    for (int i = 0; i < GMAIL_SPECIAL_COUNT; i++) {
        ids[n]   = strdup(gmail_special_labels[i].id);
        names[n] = strdup(gmail_special_labels[i].name);
        n++;
    }

    *ids_out        = ids;
    *names_out      = names;
    *sep_out        = seps;
    *is_header_out  = hdrs;
    return n;
}

void free_label_display(char **ids, char **names, int *seps, int *hdrs, int count) {
    for (int i = 0; i < count; i++) { free(ids[i]); free(names[i]); }
    free(ids); free(names); free(seps); free(hdrs);
}

/* Check if a label name is a system or special label (skip for user list). */
int is_system_or_special_label(const char *name) {
    for (int i = 0; i < GMAIL_SYS_COUNT; i++)
        if (strcmp(name, gmail_system_labels[i].id) == 0) return 1;
    for (int i = 0; i < GMAIL_SPECIAL_COUNT; i++)
        if (strcmp(name, gmail_special_labels[i].id) == 0) return 1;
    /* Also filter out IMPORTANT and CATEGORY_* which gmail_sync already filters */
    if (strcmp(name, "IMPORTANT") == 0) return 1;
    if (strncmp(name, "CATEGORY_", 9) == 0) return 1;
    if (strcmp(name, "TRASH") == 0 || strcmp(name, "SPAM") == 0) return 1;
    return 0;
}

/* The labels of the local .idx files: the user's and the inbox categories.
 * Without memory none is listed. */
static void collect_labels(char ***user, int *user_count, char ***cat, int *cat_count) {
    char **all = NULL;
    int count = 0;
    label_idx_list(&all, &count);
    *user = calloc(count > 0 ? (size_t)count : 1, sizeof(char *));
    *cat  = calloc(count > 0 ? (size_t)count : 1, sizeof(char *));
    for (int i = 0; i < count; i++) {
        if (*user && *cat) {
            if (strncmp(all[i], "CATEGORY_", 9) == 0)
                (*cat)[(*cat_count)++] = strdup(all[i]);
            else if (!is_system_or_special_label(all[i]))
                (*user)[(*user_count)++] = strdup(all[i]);
        }
        free(all[i]);
    }
    free(all);
}

/** Asks for a label name and creates the label.  Returns 1 when it was
 *  created; a failure is put in @p flash for the status line (EMAIL-162). */
static int label_create_prompt(const Config *cfg, int prompt_row,
                               char *flash, size_t flash_sz) {
    char new_name[256] = "";
    InputLine il;
    input_line_init(&il, new_name, sizeof(new_name), "");
    {
        /* the prompt's own keys, not the browser's (EMAIL-215) */
        tui_statusline_hint sh[2] = {
            { "Enter", "create", 90 },
            { "Esc", "cancel", SL_PRIO_KEEP },
        };
        int rr = terminal_rows(), cc = terminal_cols();
        status_line_draw(rr > 0 ? rr : 24, cc > 0 ? cc : 80, sh, 2, NULL, 0, 0, NULL);
    }
    int confirmed = input_line_run(&il, prompt_row, "New label name: ");
    if (input_line_ctrl_c()) terminal_request_quit();     /* ctrl-c quits (EMAIL-219) */
    if (!confirmed || !new_name[0]) return 0;
    if (email_service_create_label(cfg, new_name) == 0) return 1;
    snprintf(flash, flash_sz, "  Could not create the label %s.", new_name);
    return 0;
}

char *email_service_list_labels_interactive(const Config *cfg,
                                            const char *current_label,
                                            int *go_up) {
    if (browser_begin(cfg, go_up) != 0) return NULL;
    if (current_label && strncmp(current_label, "__search__:", 11) == 0)
        current_label = g_lb_row;       /* back from a search: the row it started from */
    EmailAction lbl_defer = EA_NONE;   /* a menu action that prompts runs after a redraw */

    /* Collect user and category labels from locally synced .idx files. */
    char **user_labels = NULL;
    int user_count = 0;
    char **cat_labels = NULL;
    int cat_count = 0;
    collect_labels(&user_labels, &user_count, &cat_labels, &cat_count);

    /* Sort user labels alphabetically */
    if (user_count > 1)
        qsort(user_labels, (size_t)user_count, sizeof(char *), cmp_str);

    char **lbl_ids = NULL, **lbl_names = NULL;
    int *lbl_seps = NULL, *lbl_hdr = NULL;
    int lbl_count = build_label_display(&lbl_ids, &lbl_names, &lbl_seps, &lbl_hdr,
                                        user_labels, user_count,
                                        cat_labels, cat_count);
    for (int i = 0; i < user_count; i++) free(user_labels[i]);
    free(user_labels);
    for (int i = 0; i < cat_count; i++) free(cat_labels[i]);
    free(cat_labels);

    if (lbl_count == 0) {
        free_label_display(lbl_ids, lbl_names, lbl_seps, lbl_hdr, 0);
        /* Show an empty "Labels" screen so the user can press Backspace to return. */
        RAII_TERM_RAW TermRawState *_raw = terminal_raw_enter();
        (void)_raw;
        int _tc = terminal_cols(), _tr = terminal_rows();
        if (_tc <= 0) _tc = 80;
        if (_tr <= 0) _tr = 24;
        printf("\033[H\033[2J");
        {
            char _cl[256];
            snprintf(_cl, sizeof(_cl), "  Labels \u2014 %s  (0)",
                     cfg->user ? cfg->user : "?");
            printf(TUI_HDR_ON "%s", _cl);
            int _used = visible_line_cols(_cl, _cl + strlen(_cl));
            for (int _p = _used; _p < _tc; _p++) putchar(' ');
            printf("\033[0m\n\n");
        }
        printf("  No labels synced yet. Run 'email-sync' to populate.\n");
        fflush(stdout);
        {
            tui_statusline_hint h[1] = {{ "Esc/q/BS", "back", SL_PRIO_KEEP }};
            status_line_draw(_tr, _tc, h, 1, NULL, 0, 0, NULL);
        }
        for (;;) {
            TermKey _k = terminal_read_key();
            if (_k == TERM_KEY_BACK || _k == TERM_KEY_ESC ||
                (_k == TERM_KEY_IGNORE && terminal_last_printable() == 'q')) {
                if (go_up) *go_up = 1;
                return NULL;
            }
            if (_k == TERM_KEY_QUIT) return NULL;
        }
    }

    int cursor = 0, wstart = 0;
    char *selected = NULL;

    /* Pre-position cursor on current_label; skip header rows */
    if (current_label && *current_label) {
        for (int i = 0; i < lbl_count; i++) {
            if (!lbl_hdr[i] && strcmp(lbl_ids[i], current_label) == 0) {
                cursor = i; break;
            }
        }
    }
    /* Ensure initial cursor is not on a header row */
    while (cursor < lbl_count - 1 && lbl_hdr[cursor]) cursor++;

    RAII_TERM_RAW TermRawState *tui_raw = terminal_raw_enter();
    char lbl_flash[300] = "";

    for (;;) {
        int trows = terminal_rows();
        int tcols = terminal_cols();
        if (trows <= 0) trows = 24;
        if (tcols <= 0) tcols = 80;
        /* Name column width: "  " + 6(count) + "  " + name_w = name_w + 10 */
        int name_w = tcols - 12;
        if (name_w < 20) name_w = 20;

        /* Fixed overhead: 1 title + 1 blank + 1 col-header + 1 separator + 1 statusbar = 5.
         * Remaining rows are shared between items and section-separator lines. */
        int avail = (trows > 6) ? trows - 5 : 5;

        if (cursor >= lbl_count) cursor = lbl_count - 1;
        if (cursor < 0) cursor = 0;
        /* Never land on a section header: header rows are drawn without the
         * selection highlight, so a cursor parked there would be invisible. */
        while (cursor < lbl_count - 1 && lbl_hdr[cursor]) cursor++;
        if (cursor < wstart) wstart = cursor;
        /* Advance wstart until cursor is within the visible window, counting
         * separator rows so the window never overflows the terminal. */
        for (;;) {
            int rows = 0, found = 0;
            for (int i = wstart; i < lbl_count && rows < avail; i++) {
                if (lbl_seps[i] && i > wstart) rows++;   /* separator line */
                rows++;                                    /* item line */
                if (i == cursor) { found = 1; break; }
            }
            if (found) break;
            wstart++;
        }

        /* The table's rows: every label, a section heading for a group header
         * and a rule where a group starts after other labels. */
        int *vrow = malloc(((size_t)lbl_count * 2 + 1) * sizeof(int));
        int nvrow = 0, cursor_vrow = 0;
        for (int i = 0; vrow && i < lbl_count; i++) {
            if (!lbl_hdr[i] && lbl_seps[i] && nvrow > 0 &&
                !(vrow[nvrow - 1] >= 0 && lbl_hdr[vrow[nvrow - 1]]))
                vrow[nvrow++] = -1;
            if (i == cursor) cursor_vrow = nvrow;
            vrow[nvrow++] = i;
        }
        LabelModel lmod = { lbl_ids, lbl_names, lbl_hdr, vrow };
        tui_table_model lt = { labels_row, labels_cell, &lmod };
        tui_table ltb;
        tui_table_init(&ltb, EVD_LABELS_COLS, 2, &lt);
        ltb.flags |= TUI_TABLE_RULER;
        tui_table_set_count(&ltb, nvrow);
        tui_table_select(&ltb, cursor_vrow);
        {
            char cl[512];
            snprintf(cl, sizeof(cl), "  Labels \u2014 %s  (%d)",
                     cfg->user ? cfg->user : "?", lbl_count);
            tui_frame_draw_table(cl, &ltb, trows, tcols, 0, NULL, NULL);
        }
        free(vrow);
        fflush(stdout);

        {
            tui_statusline_hint h[8];
            int nh = 0;
            #define HINT(k, l, p) do { h[nh].key = (k); h[nh].label = (l); h[nh].priority = (p); nh++; } while (0)
            HINT("j/k", "select", 60);
            HINT("PgDn/PgUp", "page", 40);
            HINT("Enter", "open", 90);
            HINT("/", "search", 50);
            HINT("-", "actions", 80);
            HINT("Esc/q/BS", "accounts", SL_PRIO_KEEP);
            nh = status_line_log_hint(h, nh, 45);  /* the log and its counts (EMAIL-325) */
#undef HINT
            status_line_draw(trows, tcols, h, nh, "?", cursor + 1, lbl_count,
                             lbl_flash[0] ? lbl_flash : NULL);
        }
        lbl_flash[0] = '\0';           /* the notice lives until the next key */

        EmailAction lbl_deferred = lbl_defer;
        lbl_defer = EA_NONE;
        TermKey key = lbl_deferred ? TERM_KEY_IGNORE : terminal_read_key();
        fprintf(stderr, "\r\033[K"); fflush(stderr);
        if (key == TERM_KEY_IGNORE && !lbl_deferred && terminal_last_printable() == 'q')
            key = TERM_KEY_ESC;      /* q is Esc: back, never quit */
        if (key == TERM_KEY_IGNORE && !lbl_deferred && terminal_last_printable() == 'j')
            key = TERM_KEY_NEXT_LINE;    /* j and k move (EMAIL-175) */
        if (key == TERM_KEY_IGNORE && terminal_last_printable() == 'k')
            key = TERM_KEY_PREV_LINE;
        if (key == TERM_KEY_LEFT) key = TERM_KEY_ESC;      /* Left goes back (EMAIL-209) */
        if (key == TERM_KEY_IGNORE && !lbl_deferred) {
            int pc = terminal_last_printable();
            if (pc == 'h') key = TERM_KEY_ESC;              /* h as Left */
            else if (pc == 'g') key = TERM_KEY_HOME;        /* g, G (EMAIL-208) */
            else if (pc == 'G') key = TERM_KEY_END;
        }

        switch (key) {
        case TERM_KEY_BACK:
        case TERM_KEY_ESC:
            if (go_up) *go_up = 1;
            goto labels_done;
        case TERM_KEY_QUIT:          /* ctrl-c: out at once */
            goto labels_done;
        case TERM_KEY_HOME:
            cursor = 0; wstart = 0;
            while (cursor < lbl_count - 1 && lbl_hdr[cursor]) cursor++;
            break;
        case TERM_KEY_END:
            cursor = lbl_count > 0 ? lbl_count - 1 : 0;
            while (cursor > 0 && lbl_hdr[cursor]) cursor--;
            break;
        case TERM_KEY_NEXT_LINE: {
            /* Move to the next selectable row; stay put if there is none. */
            int p = cursor + 1;
            while (p < lbl_count && lbl_hdr[p]) p++;
            if (p < lbl_count) cursor = p;
            break;
        }
        case TERM_KEY_PREV_LINE: {
            /* Move to the previous selectable row; stay put if there is none —
             * without this the cursor lands on the leading section header. */
            int p = cursor - 1;
            while (p >= 0 && lbl_hdr[p]) p--;
            if (p >= 0) cursor = p;
            break;
        }
        case TERM_KEY_NEXT_PAGE:
            cursor += avail;
            if (cursor >= lbl_count) cursor = lbl_count - 1;
            while (cursor > 0 && lbl_hdr[cursor]) cursor--;
            break;
        case TERM_KEY_PREV_PAGE:
            cursor -= avail;
            if (cursor < 0) cursor = 0;
            while (cursor < lbl_count - 1 && lbl_hdr[cursor]) cursor++;
            break;
        case TERM_KEY_ENTER:
            if (!lbl_hdr[cursor])
                selected = strdup(lbl_ids[cursor]);
            goto labels_done;
        default: {
            int ch = terminal_last_printable();
            if (ch == '/') {
                /* Cross-folder content search */
                static const char *snames[] = {"Subject","From","To","Body"};
                int sscope = 0;
                char sbuf[256] = "";
                int slen = 0;
                int srows = trows;
                for (;;) {
                    {
                        /* the prompt's own keys, not the browser's (EMAIL-215);
                         * drawn first, so the cursor ends in the prompt */
                        tui_statusline_hint sh[3] = {
                            { "Enter", "search", 90 },
                            { "Tab", "scope", 70 },
                            { "Esc", "cancel", SL_PRIO_KEEP },
                        };
                        status_line_draw(srows, tcols, sh, 3, NULL, 0, 0, NULL);
                    }
                    printf("\033[%d;1H\033[K  Search [%s]: %s_",
                           srows - 1, snames[sscope], sbuf);
                    fflush(stdout);
                    TermKey ikey = terminal_read_key();
                    if (ikey == TERM_KEY_QUIT)          /* ctrl-c quits at once (EMAIL-214) */
                        goto labels_done;
                    if (ikey == TERM_KEY_ESC) break;
                    if (ikey == TERM_KEY_ENTER) {
                        if (sbuf[0]) {
                            char sfolder[512];
                            snprintf(g_lb_row, sizeof g_lb_row, "%s", lbl_ids[cursor]);
                            snprintf(sfolder, sizeof(sfolder),
                                     "__search__:%d:%s", sscope, sbuf);
                            selected = strdup(sfolder);
                            goto labels_done;
                        }
                        break;
                    }
                    if (ikey == TERM_KEY_TAB) {
                        sscope = (sscope + 1) % 4;
                    } else if (ikey == TERM_KEY_BACK) {
                        while (slen > 0 && (sbuf[slen - 1] & 0xC0) == 0x80) slen--;
                        if (slen > 0) sbuf[--slen] = '\0';
                    } else if (terminal_last_utf8()[0]) {
                        const char *u8 = terminal_last_utf8();
                        size_t ulen = strlen(u8);
                        if (slen + (int)ulen < (int)sizeof(sbuf)) {
                            memcpy(sbuf + slen, u8, ulen + 1);
                            slen += (int)ulen;
                        }
                    }
                }
                break;
            }
            EmailAction lact = EA_NONE;
            if (lbl_deferred) { ch = 0; lact = lbl_deferred; }
            if (ch == '?')
                ekeys_help(EKV_LABELS, "Label browser shortcuts");
            if (ch == 'L')
                notice_log_view_run();             /* the log (EMAIL-325) */
            if (ch == '-') {
                /* Creating and deleting a label are in the menu (EMAIL-175);
                 * deleting names the label and asks, No being the default. */
                const char *tt[EA_COUNT] = { NULL };
                /* Only a label of the user's own can be deleted (EMAIL-218). */
                int own_label = lbl_count > 0 && !lbl_hdr[cursor] &&
                                !is_system_or_special_label(lbl_ids[cursor]);
                if (own_label) tt[EA_LABEL_DELETE] = lbl_names[cursor];
                lact = ekeys_menu(own_label ? EKV_LABELS : EKV_LABELS_SYSTEM, tt);
                if (lact == EA_LABEL_CREATE) {
                    lbl_defer = lact;       /* draw the labels, then ask for the name */
                    lact = EA_NONE;
                }
            }
            if (lact == EA_LABEL_CREATE) {
                /* Create new label */
                {
                    if (label_create_prompt(cfg, trows - 2, lbl_flash, sizeof(lbl_flash))) {
                        /* Reload label list on next iteration */
                        free_label_display(lbl_ids, lbl_names, lbl_seps, lbl_hdr, lbl_count);
                        lbl_hdr = NULL;
                        /* Rebuild label list */
                        char **ul2 = NULL, **cl2 = NULL;
                        int uc2 = 0, cc2 = 0;
                        {
                            char **al2 = NULL;
                            int ac2 = 0;
                            label_idx_list(&al2, &ac2);
                            ul2 = calloc(ac2 > 0 ? (size_t)ac2 : 1, sizeof(char *));
                            cl2 = calloc(ac2 > 0 ? (size_t)ac2 : 1, sizeof(char *));
                            for (int i = 0; i < ac2; i++) {
                                if (strncmp(al2[i], "CATEGORY_", 9) == 0)
                                    cl2[cc2++] = strdup(al2[i]);
                                else if (!is_system_or_special_label(al2[i]))
                                    ul2[uc2++] = strdup(al2[i]);
                                free(al2[i]);
                            }
                            free(al2);
                        }
                        if (uc2 > 1)
                            qsort(ul2, (size_t)uc2, sizeof(char *), cmp_str);
                        lbl_count = build_label_display(&lbl_ids, &lbl_names, &lbl_seps, &lbl_hdr,
                                                        ul2, uc2, cl2, cc2);
                        for (int i = 0; i < uc2; i++) free(ul2[i]);
                        free(ul2);
                        for (int i = 0; i < cc2; i++) free(cl2[i]);
                        free(cl2);
                        if (lbl_count == 0) {
                            free_label_display(lbl_ids, lbl_names, lbl_seps, lbl_hdr, 0);
                            goto labels_done;
                        }
                    }
                }
            }
            if (lact == EA_LABEL_DELETE && lbl_count > 0 && !lbl_hdr[cursor]) {
                /* Gmail deletes a label by its id, which differs from the
                 * name shown for a user label (EMAIL-135). */
                const char *del_id = lbl_ids[cursor];
                if (del_id) {
                    if (email_service_delete_label(cfg, del_id) != 0)
                        snprintf(lbl_flash, sizeof(lbl_flash),
                                 "  Could not delete the label %s.",
                                 lbl_names[cursor]);
                    /* Rebuild display after deletion */
                    free_label_display(lbl_ids, lbl_names, lbl_seps, lbl_hdr, lbl_count);
                    lbl_hdr = NULL;
                    char **ul3 = NULL, **cl3 = NULL;
                    int uc3 = 0, cc3 = 0;
                    {
                        char **al3 = NULL;
                        int ac3 = 0;
                        label_idx_list(&al3, &ac3);
                        ul3 = calloc(ac3 > 0 ? (size_t)ac3 : 1, sizeof(char *));
                        cl3 = calloc(ac3 > 0 ? (size_t)ac3 : 1, sizeof(char *));
                        for (int i = 0; i < ac3; i++) {
                            if (strncmp(al3[i], "CATEGORY_", 9) == 0)
                                cl3[cc3++] = strdup(al3[i]);
                            else if (!is_system_or_special_label(al3[i]))
                                ul3[uc3++] = strdup(al3[i]);
                            free(al3[i]);
                        }
                        free(al3);
                    }
                    if (uc3 > 1)
                        qsort(ul3, (size_t)uc3, sizeof(char *), cmp_str);
                    lbl_count = build_label_display(&lbl_ids, &lbl_names, &lbl_seps, &lbl_hdr,
                                                    ul3, uc3, cl3, cc3);
                    for (int i = 0; i < uc3; i++) free(ul3[i]);
                    free(ul3);
                    for (int i = 0; i < cc3; i++) free(cl3[i]);
                    free(cl3);
                    if (cursor >= lbl_count) cursor = lbl_count - 1;
                    if (cursor < 0) cursor = 0;
                    while (cursor < lbl_count - 1 && lbl_hdr[cursor]) cursor++;
                    if (lbl_count == 0) {
                        free_label_display(lbl_ids, lbl_names, lbl_seps, lbl_hdr, 0);
                        goto labels_done;
                    }
                }
            }
            break;
        }
        }
    }
labels_done:
    free_label_display(lbl_ids, lbl_names, lbl_seps, lbl_hdr, lbl_count);
    return selected;
}
