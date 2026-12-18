/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The message reader, its pager and attachment picker. */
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

/**
 * Pager prompt for the standalone `show` command.
 * Returns scroll delta: 0 = quit, positive = forward N lines, negative = back N.
 */
int pager_prompt(int cur_page, int total_pages, int page_size,
                        int term_rows, int sb_width) {
    for (;;) {
        tui_statusline_hint h[4];
        int nh = 0;
        #define HINT(k, l, p) do { h[nh].key = (k); h[nh].label = (l); h[nh].priority = (p); nh++; } while (0)
        HINT("PgDn/\u2193", "scroll", 60);
        HINT("PgUp/\u2191", "back", 60);
        HINT("ESC", "quit", SL_PRIO_KEEP);
#undef HINT
        status_line_draw(term_rows, sb_width, h, nh, NULL, cur_page, total_pages, NULL);
        TermKey key = terminal_read_key();
        fprintf(stderr, "\r\033[K");
        fflush(stderr);

        switch (key) {
        case TERM_KEY_QUIT:
        case TERM_KEY_ESC:
        case TERM_KEY_BACK:      return 0;
        case TERM_KEY_NEXT_PAGE: return  page_size;
        case TERM_KEY_PREV_PAGE: return -page_size;
        case TERM_KEY_NEXT_LINE: return  1;
        case TERM_KEY_PREV_LINE: return -1;
        case TERM_KEY_ENTER:
        case TERM_KEY_TAB:
        case TERM_KEY_BROWSE:
        case TERM_KEY_SHIFT_TAB:
        case TERM_KEY_LEFT:
        case TERM_KEY_RIGHT:
        case TERM_KEY_HOME:
        case TERM_KEY_END:
        case TERM_KEY_DELETE:
        case TERM_KEY_IGNORE:    continue;
        }
    }
}

/* ── Interactive pager helpers ───────────────────────────────────────── */

/**
 * Print a reverse-video status bar at terminal row trows, exactly width columns wide.
 * text must not contain ANSI escapes that move the cursor off the line.
 */
/**
 * Show @p text on the status line (the last row), replacing the hints, as a
 * prompt or a message (EMAIL-98: one line).  Empty text draws an empty bar.
 */
void print_infoline(int trows, int width, const char *text) {
    status_line_draw(trows, width, NULL, 0, NULL, 0, 0, text);
}

/**
 * The status line of a message list: the key hints of the list (Gmail or
 * IMAP, Trash or not), the position [cur/total] and an optional message that
 * replaces them until the next key.  @p items is 0 for an empty list (no
 * marking, no bulk menu).
 */
void list_status_line(int trows, int tcols, int is_gmail, int in_trash,
                             int items, int cur, int total, const char *msg) {
    tui_statusline_hint h[STATUS_LINE_MAX_HINTS];
    int nh = 0;
#define HINT(k, l, p) do { h[nh].key = (k); h[nh].label = (l); h[nh].priority = (p); nh++; } while (0)
    /* With no message in the list only the keys that still work are offered
     * (EMAIL-188). */
    if (items) {
        HINT("j/k", "step", 60);
        HINT("PgDn/PgUp", "page", 40);
        HINT("Enter", "open", 90);
    }
    HINT("Esc/q/BS", is_gmail ? "labels" : "folders", SL_PRIO_KEEP);
    HINT("-", "actions", 80);
    HINT("c", "compose", 50);
    if (items) {
        HINT("r", "reply", 50);
        HINT("F", "fwd", 30);
        HINT("A", "r-all", 30);
        HINT("*", "star", 45);
        HINT("+", "read", 45);
        HINT("!", "junk", 45);
        HINT("d", in_trash ? "del" : "trash", 55);
        if (is_gmail) HINT("t", "labels", 35);
    }
    HINT("U", "refresh", 35);
    HINT("l", "rules", 30);
    if (items) {
        HINT("Space", "mark", 35);
    }
    nh = status_line_log_hint(h, nh, 45);      /* the log and its counts (EMAIL-325) */
#undef HINT
    status_line_draw(trows, tcols, h, nh, "?", cur, total, msg);
}

/**
 * Show a help popup over the view and wait until it is closed.
 *
 * A modal of libtuikit (tui_dialog_help, EMAIL-110): two columns, the keys in
 * bold, the title naming the view; Esc, q and Backspace close it, the
 * movement keys scroll it when it is longer than the screen, any other key
 * changes nothing (policies/tui-interface-model.md, "The help screen").
 *
 * @param title  Title displayed in the popup header.
 * @param rows   Array of {key_label, description} string pairs.
 * @param n      Number of rows.
 */
void show_help_popup(const char *view, const char *title,
                            const char *rows[][2], int n) {
    ekeys_help_rows(view, title, (const char *const (*)[2])rows, n);
}

void attach_cell(void *ctx, int i, int col, tui_table_cell *c) {
    const AttachModel *m = ctx;
    const MimeAttachment *a = &m->atts[i];
    char buf[256];
    if (col == 0) {
        tui_table_cell_put(c, a->filename ? a->filename : "(no name)", TUI_STYLE_DEFAULT);
    } else if (col == 1) {
        tui_table_cell_put(c, a->content_type ? a->content_type : "", TUI_STYLE_DEFAULT);
    } else {
        if (a->size >= 1024 * 1024)
            snprintf(buf, sizeof(buf), "%.1f MB", (double)a->size / (1024.0 * 1024.0));
        else if (a->size >= 1024)
            snprintf(buf, sizeof(buf), "%.0f KB", (double)a->size / 1024.0);
        else
            snprintf(buf, sizeof(buf), "%zu B", a->size);
        tui_table_cell_put(c, buf, TUI_STYLE_DEFAULT);
    }
}

/* ── Attachment picker ───────────────────────────────────────────────── */

/* Determine the best directory to save attachments into.
 * Prefers ~/Downloads if it exists, else falls back to ~.
 * Returns a heap-allocated string the caller must free(). */
char *attachment_save_dir(void) {
    const char *home = platform_home_dir();
    if (!home) return strdup(".");
    char dl[1024];
    snprintf(dl, sizeof(dl), "%s/Downloads", home);
    struct stat st;
    if (stat(dl, &st) == 0 && S_ISDIR(st.st_mode))
        return strdup(dl);
    return strdup(home);
}

/* Sanitise a filename component for use in a path (strip path separators). */
char *safe_filename_for_path(const char *name) {
    if (!name || !*name) return strdup("attachment");
    char *s = strdup(name);
    if (!s) return NULL;
    for (char *p = s; *p; p++)
        if (*p == '/' || *p == '\\') *p = '_';
    return s;
}

/* Attachment picker: full-screen list, navigate with arrows, Enter to select.
 * Returns selected index (0-based), -1 for Backspace (back), -2 for Esc/q
 * (back), -3 for ctrl-c (quit the program). */
int show_attachment_picker(const MimeAttachment *atts, int count,
                                  int tcols, int trows) {
    int cursor = 0;
    for (;;) {
        AttachModel am = { atts };
        tui_table_model amod = { NULL, attach_cell, &am };
        tui_table atbl;
        tui_table_init(&atbl, EVD_ATTACH_COLS, 3, &amod);
        atbl.flags |= TUI_TABLE_NO_HEADER;
        tui_table_set_count(&atbl, count);
        tui_table_select(&atbl, cursor);
        char title[64];
        snprintf(title, sizeof(title), "  Attachments (%d):", count);
        tui_frame_draw_table(title, &atbl, trows, tcols, 0, NULL, NULL);
        {
            tui_statusline_hint h[3];
            int nh = 0;
            #define HINT(k, l, p) do { h[nh].key = (k); h[nh].label = (l); h[nh].priority = (p); nh++; } while (0)
            HINT("\u2191\u2193", "select", 60);
            HINT("Enter", "choose", 90);
            HINT("Esc/q/BS", "back", SL_PRIO_KEEP);
#undef HINT
            status_line_draw(trows, tcols, h, nh, NULL, cursor + 1, count, NULL);
        }

        TermKey key = terminal_read_key();
        int ch = key == TERM_KEY_IGNORE ? terminal_last_printable() : 0;
        int page = trows > 6 ? trows - 4 : 1;
        if (ch == 'q') return -2;
        if (ch == 'j') key = TERM_KEY_NEXT_LINE;
        else if (ch == 'k') key = TERM_KEY_PREV_LINE;
        else if (ch == 'g') key = TERM_KEY_HOME;
        else if (ch == 'G') key = TERM_KEY_END;
        else if (ch == '?') {
            ekeys_help(EKV_ATTACH, "Attachment picker shortcuts");
            continue;
        }
        switch (key) {
        case TERM_KEY_BACK:    return -1;
        case TERM_KEY_ESC:     return -2;
        case TERM_KEY_QUIT:    return -3;
        case TERM_KEY_ENTER:   return cursor;
        case TERM_KEY_NEXT_LINE:
            if (cursor < count - 1) cursor++;
            break;
        case TERM_KEY_PREV_LINE:
            if (cursor > 0) cursor--;
            break;
        case TERM_KEY_NEXT_PAGE:
            cursor = cursor + page < count ? cursor + page : count - 1;
            break;
        case TERM_KEY_PREV_PAGE:
            cursor = cursor - page > 0 ? cursor - page : 0;
            break;
        case TERM_KEY_HOME:    cursor = 0; break;
        case TERM_KEY_END:     cursor = count - 1; break;
        default: break;
        }
    }
}

/**
 * Show a message in interactive pager mode.
 * Returns 0 = back to list (Backspace/ESC/q), 2 = reply, 5 = forward, -1 = error.
 * mc may be NULL (operations then queue for background sync).
 * initial_flags: caller-supplied MSG_FLAG_* bitmask (used for IMAP where .hdr
 *   does not carry a flags field).
 * flags_out: if non-NULL, receives the final flag state on exit.
 */
/** IMAP trash / permanent delete of @p uid in @p folder from the TUI.
 *  With a connection the server is told at once; without one (offline
 *  mode) a move to the trash is queued as a pending move for the next sync,
 *  and a permanent delete, which cannot be queued, is refused.
 *  Fills @p msg with the feedback.  Returns 0 when the message is done or
 *  queued (the caller may drop it locally), -1 when nothing was done. */
int imap_trash_or_queue(emc_client *mc, const Config *cfg,
                               const char *folder, const char *uid,
                               char *msg, size_t msg_sz) {
    const char *trf = cfg->trash_folder ? cfg->trash_folder : "Trash";
    if (strcmp(folder, trf) == 0) {
        if (!mc) {
            snprintf(msg, msg_sz, "No connection: not deleted");
            return -1;
        }
        if (emc_delete(mc, uid) != 0) {
            snprintf(msg, msg_sz, "Could not delete the message");
            return -1;
        }
        snprintf(msg, msg_sz, "Permanently deleted");
        return 0;
    }
    if (mc && emc_move_to_folder(mc, uid, trf) == 0) {
        snprintf(msg, msg_sz, "Moved to Trash");
        return 0;
    }
    if (local_pending_move_add(folder, uid, trf) != 0) {
        snprintf(msg, msg_sz, "Could not move to Trash");
        return -1;
    }
    snprintf(msg, msg_sz, "Moved to Trash (queued, no connection)");
    return 0;
}

/** Gmail without a connection in the TUI: queue the removal of every real
 *  label the message carries (the same set the online archive removes) for
 *  the next sync.  Must run before the .hdr labels are rewritten. */
static void gmail_queue_label_removals(const char *uid) {
    char *labels = local_hdr_get_labels("", uid);
    if (!labels) return;
    char *tok = labels, *sep;
    while (tok && *tok) {
        sep = strchr(tok, ',');
        if (sep) *sep = '\0';
        if (tok[0] && tok[0] != '_' && strcmp(tok, "IMPORTANT") != 0 &&
            strncmp(tok, "CATEGORY_", 9) != 0)
            local_pending_label_add(uid, tok, 0);
        tok = sep ? sep + 1 : NULL;
    }
    free(labels);
}

/** Drops one queued label change of @p uid; returns 1 when it was queued.
 *  Used by undo, so a trash that never reached the server is cancelled
 *  instead of followed by its opposite in the same push. */
int gmail_unqueue_label(const char *uid, const char *label, int add) {
    int n = 0, found = 0;
    PendingLabel *q = local_pending_label_load(&n);
    if (!q || n == 0) { free(q); return 0; }
    int keep = 0;
    for (int i = 0; i < n; i++) {
        if (!found && strcmp(q[i].uid, uid) == 0 && q[i].add == add &&
            strcmp(q[i].label, label) == 0) { found = 1; continue; }
        q[keep++] = q[i];
    }
    /* a queue that cannot be written stays whole: the change is not taken back */
    if (found && local_pending_label_save(q, keep) != 0) found = 0;
    free(q);
    return found;
}

/** Gmail TUI trash: with a connection the server is told at once, without
 *  one the trash is queued for the next sync. */
void gmail_trash_or_queue(emc_client *mc, const char *uid) {
    if (mc && emc_trash(mc, uid) == 0) return;
    gmail_queue_label_removals(uid);
    local_pending_label_add(uid, "_trash", 1);
}

/** Gmail permanent delete: cannot be queued, so it needs a connection (the
 *  list's own, or a one-shot one).  Returns 0 when the server did it. */
int gmail_delete_now(const Config *cfg, emc_client *mc, const char *uid) {
    emc_client *c = mc ? mc : mail_connect(cfg);
    if (!c) return -1;
    int rc = emc_delete(c, uid);
    if (!mc) emc_close(c);
    return rc;
}

int show_uid_interactive(const Config *cfg, emc_client *mc,
                                const char *folder,
                                const char *uid, int page_size,
                                ReaderState *state) {
    char *raw = NULL;
    /* For Gmail (and virtual flag views) the .eml is stored under the empty
     * folder regardless of which label manifest the entry came from. */
    const char *load_folder = folder;
    if (!local_msg_exists(folder, uid) && cfg->gmail_mode
            && local_msg_exists("", uid))
        load_folder = "";
    if (local_msg_exists(load_folder, uid)) {
        raw = local_msg_load(load_folder, uid);
    } else if (mc) {
        if (emc_select(mc, folder) == 0)
            raw = emc_fetch_body(mc, uid);
        if (raw) {
            local_msg_save(folder, uid, raw, strlen(raw));
            local_index_update(folder, uid, raw);
        }
    } else {
        raw = fetch_uid_content_in(cfg, folder, uid, 0);
        if (raw) {
            local_msg_save(folder, uid, raw, strlen(raw));
            local_index_update(folder, uid, raw);
        }
    }
    if (!raw) {
        fprintf(stderr, "Could not load UID %s.\n", uid);
        return -1;
    }

    char *from_raw = mime_get_header(raw, "From");
    char *from     = from_raw ? mime_decode_words(from_raw) : NULL;
    free(from_raw);
    char *subj_raw = mime_get_header(raw, "Subject");
    char *subject  = subj_raw ? mime_decode_words(subj_raw) : NULL;
    free(subj_raw);
    char *date_raw = mime_get_header(raw, "Date");
    char *date     = date_raw ? mime_format_date(date_raw) : NULL;
    free(date_raw);
    /* Gmail: load labels from .hdr cache for display in reader header */
    char *show_labels = cfg->gmail_mode ? local_hdr_get_labels("", uid) : NULL;
    /* To: field for reader header */
    char *to_raw  = mime_get_header(raw, "To");
    char *show_to = to_raw ? mime_decode_words(to_raw) : NULL;
    free(to_raw);
    char *show_cc  = show_addr_header(raw, "Cc");
    char *show_bcc = show_addr_header(raw, "Bcc");
    /* Local .eml file path and DMARC description for the reader header */
    char *show_path = local_msg_path(folder, uid);
    char *ar_hdr    = mime_get_header(raw, "Authentication-Results");
    char *show_dmarc = mime_describe_dmarc(ar_hdr);
    free(ar_hdr);
    /* Load current flags for the star / read / delete operations.
     * For Gmail: .hdr contains a flags field — use it if available.
     * For IMAP:  .hdr contains raw RFC 2822 headers without flags — use
     *            the caller-supplied initial_flags instead. */
    int reader_flags = state->flags;
    if (cfg->gmail_mode) {
        char *hdr = local_hdr_load("", uid);
        if (hdr) {
            char *last_tab = strrchr(hdr, '\t');
            if (last_tab) reader_flags = atoi(last_tab + 1);
            free(hdr);
        }
    }
    int term_cols = terminal_cols();
    int term_rows = terminal_rows();
    if (term_cols <= 0) term_cols = 80;
    if (term_rows <= 0) term_rows = page_size;
    int wrap_cols = term_cols > SHOW_WIDTH ? SHOW_WIDTH : term_cols;
    char *body = NULL;
    char *html_raw = mime_get_html_part(raw);
    if (html_raw) {
        body = html_render(html_raw, wrap_cols, 1);
        free(html_raw);
    } else {
        MimeTextInfo tinfo;
        char *plain = mime_get_text_body_ex(raw, &tinfo);
        if (plain) {
            warn_charset(&tinfo, uid);
            char *wrapped = word_wrap(plain, wrap_cols);
            if (wrapped) { free(plain); body = wrapped; }
            else body = plain;
        }
    }
    const char *body_text = body ? body : "(no readable text body)";
    char *body_wrapped = NULL; /* kept for free() at cleanup */
    char *raw_safe = NULL;     /* terminal-safe copy of raw for the source view */

    /* Detect attachments once */
    int att_count = 0;
    MimeAttachment *atts = mime_list_attachments(raw, &att_count);
    /* Propagate attachment result back to caller via reader_flags */
    if (att_count > 0)
        reader_flags |= MSG_FLAG_ATTACH | MSG_FLAG_ATTACH_CHECKED;
    else
        reader_flags |= MSG_FLAG_ATTACH_CHECKED;
    /* Build single-line attachment summary for reader header */
    char attach_buf[256] = "";
    if (att_count > 0) {
        int pos = snprintf(attach_buf, sizeof(attach_buf),
                           "%d file%s: ", att_count, att_count == 1 ? "" : "s");
        for (int _i = 0; _i < att_count && pos < (int)sizeof(attach_buf) - 2; _i++) {
            const char *fn = atts[_i].filename ? atts[_i].filename : "?";
            if (_i > 0) { attach_buf[pos++] = ','; attach_buf[pos++] = ' '; attach_buf[pos] = '\0'; }
            if (pos + (int)strlen(fn) > SHOW_WIDTH - 12) {
                snprintf(attach_buf + pos, sizeof(attach_buf) - (size_t)pos,
                         "(+%d more)", att_count - _i);
                break;
            }
            size_t av = sizeof(attach_buf) - (size_t)pos - 1;
            strncpy(attach_buf + pos, fn, av);
            attach_buf[sizeof(attach_buf) - 1] = '\0';
            pos += (int)strlen(fn);
        }
    }

/* Header: From+Subject+Date+UID+separator = 5 base rows; optional To/Labels/File/DMARC/Attach.
 * Footer: info line (trows-1) + statusbar (trows) = 2 rows. */
#define SHOW_HDR_LINES_INT 8  /* kept for #undef below */
    int hdr_rows = 5;  /* From + Subject + Date + UID + separator */
    if (show_to    && show_to[0])    hdr_rows++;
    if (show_cc)                     hdr_rows++;
    if (show_bcc)                    hdr_rows++;
    if (show_dmarc && show_dmarc[0]) hdr_rows++;
    if (att_count > 0)               hdr_rows++;
    /* The Labels and File lines are printed whole: a long one wraps */
    int hdr_fixed = hdr_rows;
    hdr_rows = hdr_fixed + show_line_rows(show_labels, term_cols)
                         + show_line_rows(show_path, term_cols);
    int rows_avail  = (term_rows > hdr_rows + 2) ? term_rows - hdr_rows - 2 : 1;
    int view_raw    = 0; /* 0=rendered, 1=raw source */
    int body_vrows  = count_visual_rows(body_text, term_cols);
    int total_pages = (body_vrows + rows_avail - 1) / rows_avail;
    if (total_pages < 1) total_pages = 1;

    char search_buf[256] = ""; /* last search term; empty = none */

    /* Persistent info message — stays until replaced by a newer one */
    char info_msg[2048] = "";
    EmailAction deferred_act = EA_NONE;   /* a menu action that prompts runs after a redraw */

    int result = READER_BACK;
    for (int cur_line = 0;;) {
        /* A resize (EMAIL-97): take the new size and lay the message out
         * again; the position in the text is kept, within the new length. */
        {
            int nc = terminal_cols(), nr = terminal_rows();
            if (nc > 0 && nr > 0 && (nc != term_cols || nr != term_rows)) {
                int old_wrap = wrap_cols;
                term_cols = nc;
                term_rows = nr;
                wrap_cols = term_cols > SHOW_WIDTH ? SHOW_WIDTH : term_cols;
                hdr_rows = hdr_fixed + show_line_rows(show_labels, term_cols)
                                     + show_line_rows(show_path, term_cols);
                rows_avail = (term_rows > hdr_rows + 2) ? term_rows - hdr_rows - 2 : 1;
                if (wrap_cols != old_wrap) {
                    char *nb = NULL;
                    char *hr = mime_get_html_part(raw);
                    if (hr) {
                        nb = html_render(hr, wrap_cols, 1);
                        free(hr);
                    } else {
                        MimeTextInfo ti;
                        char *pl = mime_get_text_body_ex(raw, &ti);
                        if (pl) {
                            char *w = word_wrap(pl, wrap_cols);
                            if (w) { free(pl); nb = w; }
                            else nb = pl;
                        }
                    }
                    free(body);
                    body = nb;
                }
            }
        }
        /* Recompute active body text and pagination for current view mode */
        if (view_raw && !raw_safe) {
            raw_safe = raw ? strdup(raw) : NULL;
            html_sanitize_display(raw_safe);
        }
        body_text  = view_raw ? (raw_safe ? raw_safe : "") : (body ? body : "(no readable text body)");
        body_vrows = count_visual_rows(body_text, term_cols);
        if (cur_line >= body_vrows) cur_line = body_vrows > 0 ? body_vrows - 1 : 0;
        total_pages = (body_vrows + rows_avail - 1) / rows_avail;
        if (total_pages < 1) total_pages = 1;

        printf("\033[0m\033[H\033[2J");     /* reset attrs + clear screen */
        print_show_headers(from, show_to, show_cc, show_bcc, subject, date, uid, show_labels, show_path, show_dmarc, attach_buf);
        print_body_page(body_text, cur_line, rows_avail, term_cols);
        printf("\033[0m");                  /* close any open ANSI from body */
        fflush(stdout);

        /* At the bottom of the message it is the last page, wherever the
         * lines of the pages fall. */
        int cur_page = (body_vrows > rows_avail && cur_line >= body_vrows - rows_avail)
                           ? total_pages : cur_line / rows_avail + 1;

        /* One status line: a message replaces the hints until the next key. */
        {
            tui_statusline_hint h[STATUS_LINE_MAX_HINTS];
            int nh = 0;
            char attlbl[32];
#define HINT(k, l, p) do { h[nh].key = (k); h[nh].label = (l); h[nh].priority = (p); nh++; } while (0)
            snprintf(attlbl, sizeof(attlbl), "save-all(%d)", att_count);
            HINT("j/k", "scroll", 60);
            HINT("Esc/q/BS", "list", SL_PRIO_KEEP);
            HINT("-", "actions", 80);
            HINT("r", "reply", 50);
            HINT("F", "fwd", 40);
            HINT("*", "star", 45);
            HINT("+", "read", 45);
            HINT("!", "junk", 45);
            HINT("d", "del", 55);
            if (cfg->gmail_mode) HINT("t", "labels", 35);
            if (att_count > 0) {
                snprintf(attlbl, sizeof(attlbl), "save(%d)", att_count);
                HINT("a", attlbl, 55);
            }
            HINT("/", "search", 55);
            HINT("v", view_raw ? "rendered" : "source", 35);
            HINT("R", "rules", 30);
            /* The reader has no header bar: a notice goes on the last body row. */
            status_line_set_header_width(term_cols);
            status_line_set_notice_row(term_rows - 1);
            status_line_draw(term_rows, term_cols, h, nh, "?", cur_page,
                             total_pages, info_msg);
        }

        EmailAction deferred_now = deferred_act;
        deferred_act = EA_NONE;
        TermKey key = deferred_now ? TERM_KEY_IGNORE : terminal_read_key();
        fprintf(stderr, "\r\033[K");
        fflush(stderr);
        /* The message lives until the next key. */
        if (key != TERM_KEY_IGNORE || terminal_last_printable())
            info_msg[0] = '\0';

        switch (key) {
        case TERM_KEY_BACK:
        case TERM_KEY_ESC:
            state->left_by_esc = (key == TERM_KEY_ESC);
            result = READER_BACK;          /* back to list (Esc, q and Backspace alike) */
            goto show_int_done;
        case TERM_KEY_QUIT:
            result = READER_QUIT;          /* ctrl-c: leave the program at once */
            goto show_int_done;
        case TERM_KEY_NEXT_PAGE:
        {
            /* One page, but never past the last full page: the last rows
             * of the message are not shown alone on an empty screen. */
            int last_top = body_vrows > rows_avail ? body_vrows - rows_avail : 0;
            int next = cur_line + rows_avail;
            if (cur_line < last_top) cur_line = next < last_top ? next : last_top;
        }
            break;
        case TERM_KEY_ENTER:
            break;
        case TERM_KEY_PREV_PAGE:
            cur_line -= rows_avail;
            if (cur_line < 0) cur_line = 0;
            break;
        case TERM_KEY_NEXT_LINE:
            if (cur_line < body_vrows - rows_avail) cur_line++;   /* stops at the bottom, as End */
            break;
        case TERM_KEY_PREV_LINE:
            if (cur_line > 0) cur_line--;
            break;
        case TERM_KEY_HOME:
            cur_line = 0;
            break;
        case TERM_KEY_END:
            cur_line = body_vrows > rows_avail ? body_vrows - rows_avail : 0;
            break;
        case TERM_KEY_LEFT:
        case TERM_KEY_RIGHT:
        case TERM_KEY_DELETE:
        case TERM_KEY_TAB:
        case TERM_KEY_BROWSE:
        case TERM_KEY_SHIFT_TAB:
        case TERM_KEY_IGNORE: {
            int ch = terminal_last_printable();
            int is_gmail = cfg->gmail_mode;
            /* The keys that change state come from the key table, and so
             * does the '-' menu (EMAIL-175). */
            const char *rview = is_gmail ? EKV_READ_GMAIL : EKV_READ_IMAP;
            if (deferred_now) ch = 0;
            EmailAction act = deferred_now ? deferred_now : ekeys_find(rview, key, ch);
            char del_q[600] = "";
            {
                char fr[128], su[160];
                cut_utf8(fr, sizeof(fr), from ? from : "(no from)", 80);
                cut_utf8(su, sizeof(su), subject ? subject : "(no subject)", 120);
                int trash_here = is_gmail ? strcmp(folder, "_trash") == 0
                    : strcmp(folder, cfg->trash_folder ? cfg->trash_folder : "Trash") == 0;
                snprintf(del_q, sizeof(del_q), trash_here ? "Delete \"%s - %s\" for good"
                                                          : "Move \"%s - %s\" to Trash",
                         fr, su);
            }
            int menu_confirmed = deferred_now != EA_NONE;
            if (ch == '-') {
                const char *tt[EA_COUNT] = { NULL };
                tt[EA_DELETE] = del_q;
                act = ekeys_menu(rview, tt);
                menu_confirmed = 1;
                if (act == EA_SAVE_ALL) {
                    deferred_act = act;      /* draw the message, then ask */
                    break;
                }
            }
            if (ch == 'q' || ch == 'h' || key == TERM_KEY_LEFT) {
                result = READER_BACK;      /* back to list: Left and h as in the lists (EMAIL-146) */
                goto show_int_done;
            } else if (ch == 'g' && key == TERM_KEY_IGNORE) {
                cur_line = 0;    /* as Home (EMAIL-146) */
                break;
            } else if (ch == 'G' && key == TERM_KEY_IGNORE) {
                cur_line = body_vrows > rows_avail ? body_vrows - rows_avail : 0;
                break;           /* as End */
            } else if (ch == 'j') {
                if (cur_line < body_vrows - rows_avail) cur_line++;   /* stops at the bottom, as End */
                break;
            } else if (ch == 'k') {
                if (cur_line > 0) cur_line--;
                break;
            } else if (ch == 'v') {
                view_raw = !view_raw;
                cur_line = 0;
                break;
            } else if (ch == '/') {
                /* Inline search prompt on the status row */
                printf("\033[%d;1H\033[2K/", term_rows);
                fflush(stdout);
                size_t slen = 0; search_buf[0] = '\0';
                int srch_cancel = 0;
                for (;;) {
                    TermKey sk = terminal_read_key();
                    if (sk == TERM_KEY_QUIT) {        /* ctrl-c quits at once (EMAIL-146) */
                        result = READER_QUIT;
                        goto show_int_done;
                    }
                    if (sk == TERM_KEY_ESC) { srch_cancel = 1; break; }
                    if (sk == TERM_KEY_ENTER) break;
                    if (sk == TERM_KEY_BACK) {
                        if (slen > 0) search_buf[--slen] = '\0';
                    } else if (sk == TERM_KEY_IGNORE) {
                        int sc = terminal_last_printable();
                        if (sc == 127 || sc == 8) {
                            if (slen > 0) search_buf[--slen] = '\0';
                        } else if (sc >= 32 && sc < 127 && slen + 1 < sizeof(search_buf)) {
                            search_buf[slen++] = (char)sc; search_buf[slen] = '\0';
                        }
                    }
                    printf("\033[%d;1H\033[2K/%s_", term_rows, search_buf);
                    fflush(stdout);
                }
                if (!srch_cancel && search_buf[0]) {
                    int ml = find_match_line(body_text, search_buf, cur_line - 1, 1);
                    if (ml >= 0) { cur_line = ml; info_msg[0] = '\0'; }
                    else snprintf(info_msg, sizeof(info_msg), "No match: %s", search_buf);
                } else if (srch_cancel) {
                    search_buf[0] = '\0';
                }
                break;
            } else if (ch == 'n' && search_buf[0]) {
                int ml = find_match_line(body_text, search_buf, cur_line, 1);
                if (ml >= 0) { cur_line = ml; info_msg[0] = '\0'; }
                else snprintf(info_msg, sizeof(info_msg), "No more matches");
                break;
            } else if (ch == 'N' && search_buf[0]) {
                int ml = find_match_line(body_text, search_buf, cur_line, -1);
                if (ml >= 0) { cur_line = ml; info_msg[0] = '\0'; }
                else snprintf(info_msg, sizeof(info_msg), "No more matches");
                break;
            } else if (ch == 'H') {
                /* The history of this message, with Revert (EMAIL-226) */
                char hobj[256];
                history_mail_object(cfg, folder, uid, hobj, sizeof(hobj));
                if (history_view_run(cfg, hobj) < 0) {
                    result = READER_QUIT;
                    goto show_int_done;
                }
                break;
            } else if (ch == 'R') {
                /* Which rules match this message, and which gave its labels (EMAIL-312) */
                char *rep = NULL;
                size_t rl = 0;
                FILE *ro = open_memstream(&rep, &rl);
                if (ro) {
                    int rc = email_service_rules_test(ro, cfg->user ? cfg->user : "", uid);
                    if (rc != 0) fprintf(ro, "This message is not in the local cache.\n");
                    fclose(ro);
                    tui_frame_run_textview("  Rules for this message", rep ? rep : "", NULL, NULL);
                    free(rep);
                }
                break;
            } else if (ch == '?') {
                ekeys_help(rview, is_gmail ? "Message reader shortcuts (Gmail)"
                                           : "Message reader shortcuts");
                break;
            } else if (act == EA_RM_LABEL && folder[0] != '_') {
                /* Remove current label from this message */
                const char *lbl = folder;
                label_idx_remove(lbl, uid);
                local_hdr_update_labels("", uid, NULL, 0, &lbl, 1);
                gmail_label_push(mc, uid, lbl, 0);   /* a refusal is queued (EMAIL-343) */
                history_note_label(cfg, uid, lbl, 0);
                snprintf(info_msg, sizeof(info_msg), "Label removed: %s", lbl);
                /* Reload show_labels to reflect the change */
                free(show_labels);
                show_labels = local_hdr_get_labels("", uid);
                break;
            } else if (act == EA_DELETE && is_gmail) {
                if (!menu_confirmed && !ekeys_confirm(rview, EA_DELETE, del_q)) {
                    snprintf(info_msg, sizeof(info_msg), "Not deleted");
                    break;
                }
                if (strcmp(folder, "_trash") == 0) {
                    /* In Trash: permanently delete (needs a connection) */
                    if (gmail_delete_now(cfg, mc, uid) != 0) {
                        snprintf(info_msg, sizeof(info_msg),
                                 "No connection: not deleted");
                        break;
                    }
                    label_idx_remove("_trash", uid);
                    history_note_delete(cfg, folder, uid, NULL);
                    result = READER_REMOVED;   /* signal list loop to mark entry removed */
                    goto show_int_done;
                }
                /* Trash: Gmail compound trash operation (queued offline) */
                gmail_trash_or_queue(mc, uid);
                char **all_labels = NULL; int all_count = 0;
                char hist_held[1024] = "";
                label_idx_list(&all_labels, &all_count);
                for (int j = 0; j < all_count; j++) {
                    if (strcmp(all_labels[j], "_trash") != 0 &&
                        label_idx_contains(all_labels[j], uid) > 0) {
                        size_t hl = strlen(hist_held);
                        if (hl + strlen(all_labels[j]) + 2 < sizeof(hist_held))
                            snprintf(hist_held + hl, sizeof(hist_held) - hl, "%s%s",
                                     hl ? "," : "", all_labels[j]);
                    }
                    label_idx_remove(all_labels[j], uid);
                    free(all_labels[j]);
                }
                free(all_labels);
                label_idx_add("_trash", uid);
                history_note_gmail_trash(cfg, uid, hist_held);
                result = READER_REMOVED;   /* go back to list; entry will be marked removed */
                goto show_int_done;
            } else if (act == EA_ARCHIVE) {
                /* Archive: remove all labels from this message */
                if (strcmp(folder, "_nolabel") == 0) {
                    snprintf(info_msg, sizeof(info_msg),
                             "Already in Archive \xe2\x80\x94 no change");
                    break;
                }
                char *lbl_str = local_hdr_get_labels("", uid);
                const int hist_unread = label_idx_contains("UNREAD", uid) > 0;
                char hist_removed[1024] = "";
                if (lbl_str) {
                    int n = 1;
                    for (const char *p = lbl_str; *p; p++) if (*p == ',') n++;
                    char **rm  = malloc((size_t)n * sizeof(char *));
                    char *copy = strdup(lbl_str);
                    int   rm_n = 0;
                    if (rm && copy) {
                        char *tok = copy, *sep;
                        while (tok && *tok) {
                            sep = strchr(tok, ',');
                            if (sep) *sep = '\0';
                            if (tok[0] && tok[0] != '_') {
                                label_idx_remove(tok, uid);
                                {
                                    size_t hl = strlen(hist_removed);
                                    if (hl + strlen(tok) + 2 < sizeof(hist_removed))
                                        snprintf(hist_removed + hl,
                                                 sizeof(hist_removed) - hl,
                                                 "%s%s", hl ? "," : "", tok);
                                }
                                rm[rm_n++] = tok;
                                if (strcmp(tok, "IMPORTANT") != 0 &&
                                    strncmp(tok, "CATEGORY_", 9) != 0) {
                                    gmail_label_push(mc, uid, tok, 0);
                                }
                            }
                            tok = sep ? sep + 1 : NULL;
                        }
                        local_hdr_update_labels("", uid, NULL, 0,
                                                (const char **)rm, rm_n);
                    }
                    free(copy); free(rm); free(lbl_str);
                }
                label_idx_remove("UNREAD", uid);
                int new_flags = reader_flags & ~MSG_FLAG_UNSEEN;
                local_hdr_update_flags("", uid, new_flags);
                reader_flags = new_flags;
                gmail_label_push(mc, uid, "UNREAD", 0);
                label_idx_add("_nolabel", uid);
                history_note_gmail_archive(cfg, uid, hist_removed, hist_unread);
                free(show_labels);
                show_labels = local_hdr_get_labels("", uid);
                snprintf(info_msg, sizeof(info_msg), "Archived");
                break;
            } else if (act == EA_LABELS) {
                show_label_picker(cfg, mc, uid, info_msg, sizeof(info_msg));
                free(show_labels);
                show_labels = local_hdr_get_labels("", uid);
                break;
            } else if (act == EA_STAR) {
                /* Toggle starred / flagged */
                int currently = reader_flags & MSG_FLAG_FLAGGED;
                int add_flag  = currently ? 0 : 1;
                reader_flags ^= MSG_FLAG_FLAGGED;
                char push_err[256] = "";
                if (is_gmail) local_hdr_update_flags("", uid, reader_flags);
                local_pending_flag_add(folder, uid, "\\Flagged", add_flag);
                if (is_gmail) {
                    const char *lbl = "STARRED";
                    if (currently) {
                        label_idx_remove(lbl, uid);
                        local_hdr_update_labels("", uid, NULL, 0, &lbl, 1);
                    } else {
                        label_idx_add(lbl, uid);
                        local_hdr_update_labels("", uid, &lbl, 1, NULL, 0);
                    }
                    push_background(state->proc, &(PushRequest){ cfg, uid, "\\Flagged", add_flag },
                                    push_err, sizeof(push_err));
                    free(show_labels);
                    show_labels = local_hdr_get_labels("", uid);
                } else if (mc) {
                    snprintf(push_err, sizeof(push_err), "%.255s", server_flag_push(mc, "\\Flagged",
                             add_flag, &(ServerChange){ "the star", uid, 1, "" }));
                }
                history_note_flag(cfg, folder, uid, MSG_FLAG_FLAGGED,
                                  currently != 0, add_flag);
                snprintf(info_msg, sizeof(info_msg),
                         currently ? "Unstarred" : "Starred");
                if (push_err[0]) snprintf(info_msg, sizeof(info_msg), "%s", push_err);
                break;
            } else if (act == EA_READ) {
                /* Toggle read / unread ('+') */
                int currently = reader_flags & MSG_FLAG_UNSEEN;
                int add_flag  = currently ? 1 : 0; /* add \\Seen if currently unseen */
                reader_flags ^= MSG_FLAG_UNSEEN;
                char push_err[256] = "";
                if (is_gmail) local_hdr_update_flags("", uid, reader_flags);
                local_pending_flag_add(folder, uid, "\\Seen", add_flag);
                if (is_gmail) {
                    const char *lbl = "UNREAD";
                    if (currently) {
                        label_idx_remove(lbl, uid);
                        local_hdr_update_labels("", uid, NULL, 0, &lbl, 1);
                    } else {
                        label_idx_add(lbl, uid);
                        local_hdr_update_labels("", uid, &lbl, 1, NULL, 0);
                    }
                    push_background(state->proc, &(PushRequest){ cfg, uid, "\\Seen", add_flag },
                                    push_err, sizeof(push_err));
                    free(show_labels);
                    show_labels = local_hdr_get_labels("", uid);
                } else if (mc) {
                    snprintf(push_err, sizeof(push_err), "%.255s", server_flag_push(mc, "\\Seen",
                             add_flag, &(ServerChange){ "the read mark", uid, 1, "" }));
                }
                history_note_flag(cfg, folder, uid, MSG_FLAG_UNSEEN,
                                  currently != 0, !add_flag);
                snprintf(info_msg, sizeof(info_msg),
                         currently ? "Marked as read" : "Marked as unread");
                if (push_err[0]) snprintf(info_msg, sizeof(info_msg), "%s", push_err);
                break;
            } else if (act == EA_DONE) {
                /* IMAP only: toggle Done flag */
                int currently = reader_flags & MSG_FLAG_DONE;
                int add_flag  = currently ? 0 : 1;
                reader_flags ^= MSG_FLAG_DONE;
                /* .hdr flags field is not used for IMAP; skip local_hdr_update_flags */
                local_pending_flag_add(folder, uid, "$Done", add_flag);
                const char *done_err = mc ? server_flag_push(mc, "$Done", add_flag,
                    &(ServerChange){ "the done mark", uid, 1, "" }) : "";
                history_note_flag(cfg, folder, uid, MSG_FLAG_DONE,
                                  currently != 0, add_flag);
                snprintf(info_msg, sizeof(info_msg),
                         currently ? "Marked not done" : "Marked done");
                if (done_err[0]) snprintf(info_msg, sizeof(info_msg), "%s", done_err);
                break;
            } else if (act == EA_JUNK) {
                int want = !(reader_flags & MSG_FLAG_JUNK);
                reader_flags ^= MSG_FLAG_JUNK;
                char push_err[256] = "";
                if (is_gmail)
                    push_background(state->proc, &(PushRequest){ cfg, uid, NULL, want }, push_err, sizeof(push_err));
                else if (mc) snprintf(push_err, sizeof(push_err), "%.255s", server_junk_push(mc,
                         folder, want, &(ServerChange){ "the junk mark", uid, 1, "" }));
                history_note_junk(cfg, uid, want != 0);
                snprintf(info_msg, sizeof(info_msg),
                         want ? "Marked as junk" : "Marked as not-junk");
                if (push_err[0]) snprintf(info_msg, sizeof(info_msg), "%s", push_err);
                break;
            } else if (act == EA_DELETE) {
                /* IMAP trash / permanent delete from reader */
                if (!menu_confirmed && !ekeys_confirm(rview, EA_DELETE, del_q)) {
                    snprintf(info_msg, sizeof(info_msg), "Not deleted");
                    break;
                }
                char *hist_msgid = history_message_id(folder, uid);
                if (imap_trash_or_queue(mc, cfg, folder, uid,
                                        info_msg, sizeof(info_msg)) != 0) {
                    free(hist_msgid);
                    break;    /* nothing done: stay in the reader */
                }
                {
                    const char *trf = cfg->trash_folder ? cfg->trash_folder : "Trash";
                    if (strcmp(folder, trf) == 0)
                        history_note_delete(cfg, folder, uid, hist_msgid);
                    else
                        history_note_move(cfg, "trash", folder, uid, trf, hist_msgid);
                }
                free(hist_msgid);
                result = READER_REMOVED;   /* signal list loop to mark entry removed */
                goto show_int_done;
            } else if (ch == 'r') {
                /* Ensure the raw message is in the local cache so cmd_reply
                 * can reload it without requiring a live IMAP connection. */
                if (!local_msg_exists(folder, uid))
                    local_msg_save(folder, uid, raw, strlen(raw));
                result = READER_REPLY;      /* reply to this message */
                goto show_int_done;
            } else if (ch == 'F') {
                /* Forward: cache the raw message so cmd_forward can read it
                 * without a live connection, then signal the list loop. */
                if (!local_msg_exists(folder, uid))
                    local_msg_save(folder, uid, raw, strlen(raw));
                result = READER_FORWARD;      /* forward this message */
                goto show_int_done;
            } else if (ch == 'A') {
                /* Reply-all: same key as in the list (EMAIL-155). */
                if (!local_msg_exists(folder, uid))
                    local_msg_save(folder, uid, raw, strlen(raw));
                result = READER_REPLY_ALL;      /* reply to all of this message */
                goto show_int_done;
            } else if (att_count > 0 && ch == 'a') {
                int sel = 0;
                if (att_count > 1) {
                    sel = show_attachment_picker(atts, att_count,
                                                 term_cols, term_rows);
                    if (sel == -3) {
                        result = READER_QUIT;  /* ctrl-c: leave the program at once */
                        goto show_int_done;
                    }
                    if (sel == -2) {
                        break;       /* ESC/q → back to show view */
                    }
                    if (sel < 0) break;  /* Backspace → back to show */
                }
                /* Build suggested path and let user edit it */
                {
                    char *dir  = attachment_save_dir();
                    char *fname = safe_filename_for_path(atts[sel].filename);
                    char dest[2048];
                    snprintf(dest, sizeof(dest), "%s/%s",
                             dir ? dir : ".", fname ? fname : "attachment");
                    free(dir);
                    free(fname);
                    char ddir[2048];
                    snprintf(ddir, sizeof(ddir), "%s", dest);
                    char *slash = strrchr(ddir, '/');
                    const char *dname = slash ? slash + 1 : ddir;
                    if (slash) *slash = '\0';
                    int ok = tui_frame_run_filechooser("Save attachment as", TUI_FC_SAVE,
                                                       slash ? ddir : NULL, dname,
                                                       dest, sizeof(dest)) == 0;
                    printf("\033[2J\033[?25l");   /* the view is drawn again */
                    if (ok) {
                        int r = mime_save_attachment(&atts[sel], dest);
                        snprintf(info_msg, sizeof(info_msg),
                                 r == 0 ? "  Saved: %.1900s"
                                        : "  Save FAILED: %.1900s", dest);
                    }
                }
            } else if (ch == 'a') {
                snprintf(info_msg, sizeof(info_msg), "No attachments");
                break;
            } else if (act == EA_SAVE_ALL && att_count == 0) {
                snprintf(info_msg, sizeof(info_msg), "No attachments");
                break;
            } else if (act == EA_SAVE_ALL) {
                /* Save ALL attachments to a chosen directory */
                char *def_dir = attachment_save_dir();
                char dest_dir[2048];
                snprintf(dest_dir, sizeof(dest_dir), "%s",
                         def_dir ? def_dir : ".");
                free(def_dir);
                int ok = tui_frame_run_filechooser("Save all to", TUI_FC_DIR,
                                                   dest_dir, NULL,
                                                   dest_dir, sizeof(dest_dir)) == 0;
                printf("\033[2J\033[?25l");   /* the view is drawn again */
                if (ok) {
                    int saved = 0;
                    for (int i = 0; i < att_count; i++) {
                        char *fname = safe_filename_for_path(atts[i].filename);
                        char fpath[4096];
                        snprintf(fpath, sizeof(fpath), "%s/%s",
                                 dest_dir, fname ? fname : "attachment");
                        free(fname);
                        if (mime_save_attachment(&atts[i], fpath) == 0)
                            saved++;
                    }
                    snprintf(info_msg, sizeof(info_msg),
                             saved == att_count
                             ? "  Saved %d/%d files to: %.1900s"
                             : "  Saved %d/%d (errors) to: %.1900s",
                             saved, att_count, dest_dir);
                }
            }
            break;
        }
        }
    }
show_int_done:
#undef SHOW_HDR_LINES_INT
    mime_free_attachments(atts, att_count);
    free(show_path); free(show_dmarc); free(show_to); free(show_cc); free(show_bcc);
    free(body); free(body_wrapped); free(raw_safe); free(from); free(subject); free(date); free(show_labels); free(raw);
    state->flags = reader_flags;
    return result;
}

int email_service_show_embedded(const Config *cfg, const char *folder,
                                const char *uid, int page_size, int *esc_out,
                                char **folder_out) {
    if (esc_out) *esc_out = 0;
    if (!cfg || !uid || !uid[0]) return -1;
    /* Load first: a wrong folder or uid ends here with a message, before any
     * screen is drawn and without a write to the server. */
    RAII_STRING char *used_folder = NULL;
    char *raw = load_message(cfg, folder, uid, &used_folder);
    if (!raw) return -1;
    free(raw);
    const char *f = used_folder ? used_folder : "";
    int flags = 0;
    Manifest *m = cfg->gmail_mode ? NULL : manifest_load(f);
    if (m) {
        ManifestEntry *e = manifest_find(m, uid);
        if (e) flags = e->flags;
        manifest_free(m);
    }
    ReaderState rst = { flags, 0, NULL };   /* the platform's processes */
    int ret = show_uid_interactive(cfg, NULL, f, uid, page_size, &rst);
    if (ret < 0) return -1;
    if (esc_out) *esc_out = rst.left_by_esc;
    if (folder_out) *folder_out = strdup(f);
    return 0;
}

int email_service_read(const Config *cfg, const char *folder, const char *uid, int pager, int page_size) {
    /* load_message resolves the folder when none was given; take its answer so
     * that everything below (the File: line, flag updates) refers to the
     * mailbox the message actually came from. */
    RAII_STRING char *used_folder = NULL;
    char *raw = load_message(cfg, folder, uid, &used_folder);
    if (!raw) return -1;
    if (used_folder) folder = used_folder;

    char *from_raw = mime_get_header(raw, "From");
    char *from     = from_raw ? mime_decode_words(from_raw) : NULL;
    free(from_raw);
    char *subj_raw = mime_get_header(raw, "Subject");
    char *subject  = subj_raw ? mime_decode_words(subj_raw) : NULL;
    free(subj_raw);
    char *date_raw = mime_get_header(raw, "Date");
    char *date     = date_raw ? mime_format_date(date_raw) : NULL;
    free(date_raw);
    char *ro_labels  = cfg->gmail_mode ? local_hdr_get_labels("", uid) : NULL;
    char *ro_path    = local_msg_path(folder, uid);
    char *ro_ar      = mime_get_header(raw, "Authentication-Results");
    char *ro_dmarc   = mime_describe_dmarc(ro_ar);
    free(ro_ar);
    char *ro_to_raw  = mime_get_header(raw, "To");
    char *ro_to      = ro_to_raw ? mime_decode_words(ro_to_raw) : NULL;
    free(ro_to_raw);
    char *ro_cc  = show_addr_header(raw, "Cc");
    char *ro_bcc = show_addr_header(raw, "Bcc");
    /* Build attachment summary */
    int ro_att_count = 0;
    MimeAttachment *ro_atts = mime_list_attachments(raw, &ro_att_count);
    char ro_attach_buf[256] = "";
    if (ro_att_count > 0) {
        int pos = snprintf(ro_attach_buf, sizeof(ro_attach_buf),
                           "%d file%s: ", ro_att_count, ro_att_count == 1 ? "" : "s");
        for (int _i = 0; _i < ro_att_count && pos < (int)sizeof(ro_attach_buf) - 2; _i++) {
            const char *fn = ro_atts[_i].filename ? ro_atts[_i].filename : "?";
            if (_i > 0) { ro_attach_buf[pos++] = ','; ro_attach_buf[pos++] = ' '; ro_attach_buf[pos] = '\0'; }
            if (pos + (int)strlen(fn) > SHOW_WIDTH - 12) {
                snprintf(ro_attach_buf + pos, sizeof(ro_attach_buf) - (size_t)pos,
                         "(+%d more)", ro_att_count - _i);
                break;
            }
            size_t av = sizeof(ro_attach_buf) - (size_t)pos - 1;
            strncpy(ro_attach_buf + pos, fn, av);
            ro_attach_buf[sizeof(ro_attach_buf) - 1] = '\0';
            pos += (int)strlen(fn);
        }
    }
    mime_free_attachments(ro_atts, ro_att_count);

    if (!g_json_out)
        print_show_headers(from, ro_to, ro_cc, ro_bcc, subject, date, uid, ro_labels, ro_path, ro_dmarc, ro_attach_buf);

    int term_cols_show = pager ? terminal_cols() : SHOW_WIDTH;
    int wrap_cols = term_cols_show > SHOW_WIDTH ? SHOW_WIDTH : term_cols_show;

    char *body = NULL;
    char *html_raw = mime_get_html_part(raw);
    if (html_raw) {
        body = html_render(html_raw, wrap_cols, pager ? 1 : 0);
        free(html_raw);
    }
    if (!body) {
        MimeTextInfo tinfo;
        char *plain = mime_get_text_body_ex(raw, &tinfo);
        if (plain) {
            warn_charset(&tinfo, uid);
            body = word_wrap(plain, wrap_cols);
            if (!body) body = plain;
            else free(plain);
        }
    }
    const char *body_text = body ? body : "(no readable text body)";

    if (g_json_out) {
        /* the complete record of the message: headers, attachment names, body */
        printf("{\"uid\": ");     print_json_string(uid);
        printf(",\n \"folder\": "); print_json_string(folder);
        printf(",\n \"from\": ");   print_json_string(from);
        printf(",\n \"to\": ");     print_json_string(ro_to);
        printf(",\n \"cc\": ");     print_json_string(ro_cc);
        printf(",\n \"bcc\": ");    print_json_string(ro_bcc);
        printf(",\n \"subject\": "); print_json_string(subject);
        printf(",\n \"date\": ");   print_json_string(date);
        printf(",\n \"labels\": "); print_json_string(ro_labels);
        printf(",\n \"dmarc\": ");  print_json_string(ro_dmarc);
        int jn = 0;
        MimeAttachment *jat = mime_list_attachments(raw, &jn);
        printf(",\n \"attachments\": [");
        for (int i = 0; i < jn; i++) {
            printf("%s", i ? ", " : "");
            print_json_string(jat[i].filename);
        }
        mime_free_attachments(jat, jn);
        printf("],\n \"body\": ");
        print_json_string(body ? body : "");
        printf("}\n");
        free(ro_path); free(ro_dmarc); free(ro_to); free(ro_cc); free(ro_bcc);
        free(body); free(from); free(subject); free(date); free(ro_labels); free(raw);
        return 0;
    }

#define SHOW_HDR_LINES 8
    if (!pager || page_size <= SHOW_HDR_LINES) {
        printf("%s\n", body_text);
    } else {
        int body_vrows  = count_visual_rows(body_text, term_cols_show);
        int rows_avail  = page_size - SHOW_HDR_LINES;
        int total_pages = (body_vrows + rows_avail - 1) / rows_avail;
        if (total_pages < 1) total_pages = 1;

        /* Enter raw mode for the pager loop; pager_prompt calls terminal_read_key
         * which requires raw mode to be already active. */
        RAII_TERM_RAW TermRawState *show_raw = terminal_raw_enter();

        for (int cur_line = 0, show_displayed = 0; ; ) {
            if (show_displayed) {
                printf("\033[0m\033[H\033[2J");   /* reset attrs + clear screen */
                print_show_headers(from, ro_to, ro_cc, ro_bcc, subject, date, uid, ro_labels, ro_path, ro_dmarc, ro_attach_buf);
            }
            show_displayed = 1;
            print_body_page(body_text, cur_line, rows_avail, term_cols_show);
            printf("\033[0m");                     /* close any open ANSI from body */
            fflush(stdout);

            if (cur_line == 0 && cur_line + rows_avail >= body_vrows) break;

            int cur_page = cur_line / rows_avail + 1;
            int delta = pager_prompt(cur_page, total_pages, rows_avail, page_size, wrap_cols);
            if (delta == 0) break;
            cur_line += delta;
            if (cur_line < 0) cur_line = 0;
            if (cur_line >= body_vrows) break;
        }
        (void)show_raw; /* cleaned up automatically via RAII_TERM_RAW */
    }
#undef SHOW_HDR_LINES

    free(ro_path); free(ro_dmarc); free(ro_to); free(ro_cc); free(ro_bcc);
    free(body); free(from); free(subject); free(date); free(ro_labels); free(raw);
    return 0;
}
