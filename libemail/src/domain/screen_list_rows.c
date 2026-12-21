/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The rows of the message list: filters, order, cells. */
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
 * The key-table view of a message list: the IMAP list, or one of the Gmail
 * lists by the folder shown (EMAIL-206): the Trash restores, the Archive
 * cannot archive or take a label off, a view that is no label (Unread,
 * Flagged, a search) cannot take a label off.
 */
const char *list_view_for(const Config *cfg, const char *folder) {
    if (!cfg->gmail_mode) return EKV_LIST_IMAP;
    if (strcmp(folder, "_trash") == 0)   return EKV_LIST_GMAIL_TRASH;
    if (strcmp(folder, "_nolabel") == 0) return EKV_LIST_GMAIL_ARCHIVE;
    if (folder[0] == '_')                return EKV_LIST_GMAIL_VIRTUAL;
    return EKV_LIST_GMAIL;
}

void sync_menu(const Config *cfg, const char *folder, const char *folder_display,
                      const PlatformProcessPort *proc) {
    char t[400];
    const char *tt[EA_COUNT] = { NULL };
    snprintf(t, sizeof(t), "%s (%s)", folder_display ? folder_display : "?",
             cfg->user ? cfg->user : "?");
    tt[EA_SYNC] = t;
    if (ekeys_menu(list_view_for(cfg, folder), tt) == EA_SYNC)
        sync_start_background(proc, NULL, 0);     /* a failure is in the notice log */
}

static int list_filters_off(const EmailListOpts *o) {
    return !(o->filter_from   && o->filter_from[0])
        && !(o->filter_since  && o->filter_since[0])
        && !(o->filter_before && o->filter_before[0]);
}

/* Match one entry against --from / --since / --before.
 *
 * Dates are compared on the "YYYY-MM-DD" prefix of the manifest's
 * "YYYY-MM-DD HH:MM" field, which sorts correctly as text: --since is
 * inclusive, --before exclusive.  Entries with no manifest row (headers not
 * fetched yet) cannot be judged and are dropped, so a filtered list never
 * claims a match it did not verify. */
static int entry_matches_filters(const Manifest *m, const MsgEntry *e,
                                 const EmailListOpts *o) {
    if (list_filters_off(o)) return 1;
    const ManifestEntry *me = manifest_find(m, e->uid);
    if (!me) return 0;

    if (o->filter_from && o->filter_from[0] &&
        (!me->from || !strcasestr(me->from, o->filter_from)))
        return 0;
    if (o->filter_since && o->filter_since[0] &&
        (!me->date || strncmp(me->date, o->filter_since, 10) < 0))
        return 0;
    if (o->filter_before && o->filter_before[0] &&
        (!me->date || strncmp(me->date, o->filter_before, 10) >= 0))
        return 0;
    return 1;
}

/* Remove non-matching entries in place; returns the remaining count. */
int apply_list_filters(const Manifest *m, MsgEntry *entries, int count,
                              const EmailListOpts *o) {
    if (list_filters_off(o)) return count;
    int kept = 0;
    for (int i = 0; i < count; i++)
        if (entry_matches_filters(m, &entries[i], o))
            entries[kept++] = entries[i];
    return kept;
}

/* Parse "YYYY-MM-DD HH:MM" (manifest date format) to time_t in local time.
 * Returns 0 on failure. */
time_t parse_manifest_date(const char *d) {
    if (!d || !*d) return 0;
    struct tm tm = {0};
    if (sscanf(d, "%d-%d-%d %d:%d",
               &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
               &tm.tm_hour, &tm.tm_min) != 5) return 0;
    tm.tm_year -= 1900;
    tm.tm_mon  -= 1;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

/* Build path to email-sync binary (same directory as the running binary). */
void get_sync_bin_path(char *buf, size_t size) {
    snprintf(buf, size, "email-sync"); /* fallback: PATH lookup */
    RAII_STRING char *self = calloc(1, 1024);
    if (self && platform_executable_path(self, 1024) == 0) {
        char *slash = strrchr(self, '/');
        if (slash)
            snprintf(buf, size, "%.*s/email-sync", (int)(slash - self), self);
    }
}

/* What the count line of the list says after the count. */
const char *list_status_suffix(int sync_done, int sync_running, int gmail_trash) {
    if (sync_done)    return "  ✉ New mail may have arrived!  U=refresh";
    if (sync_running) return "  ↻ syncing...";
    if (gmail_trash)  return "  ⚠ auto-delete: 30 days";
    return "";
}

/* Sort group: 0=unseen, 1=flagged (read), 2=rest */
static int msg_group(int flags) {
    if (flags & MSG_FLAG_UNSEEN)  return 0;
    if (flags & MSG_FLAG_FLAGGED) return 1;
    return 2;
}

int cmp_uid_entry(const void *a, const void *b) {
    const MsgEntry *ea = a, *eb = b;
    int ga = msg_group(ea->flags);
    int gb = msg_group(eb->flags);
    if (ga != gb) return ga - gb;         /* group order: unseen, flagged, rest */
    /* Within group: newer date first; fall back to UID if date unavailable */
    if (eb->epoch != ea->epoch) return (eb->epoch > ea->epoch) ? 1 : -1;
    return strcmp(eb->uid, ea->uid);
}

/* TUI date scopes (EMAIL-128): same semantics as the CLI --since (inclusive)
 * and --before (exclusive).  Only a complete YYYY-MM-DD is a date; while the
 * text is incomplete the filter does not narrow the list. */
static int tui_date_text_valid(const char *s) {
    for (int i = 0; i < 10; i++) {
        if (i == 4 || i == 7) { if (s[i] != '-') return 0; }
        else if (s[i] < '0' || s[i] > '9') return 0;
    }
    return s[10] == '\0';
}

/* Rebuild filtered entry index.
 * fentries[0..fcount-1] holds original indices from entries[] that match fbuf.
 * Empty fbuf = identity (all entries match). */
void list_filter_rebuild(
    const MsgEntry *entries, int show_count,
    Manifest *manifest, const Config *cfg,
    const char *folder,
    const char *fbuf, int fscope,
    int *fentries, int *fcount_out)
{
    if (!fbuf || fbuf[0] == '\0' ||
        (fscope >= 4 && !tui_date_text_valid(fbuf))) {
        for (int i = 0; i < show_count; i++) fentries[i] = i;
        *fcount_out = show_count;
        return;
    }
    int fc = 0;
    for (int i = 0; i < show_count; i++) {
        ManifestEntry *me = manifest_find(manifest, entries[i].uid);
        int match = 0;
        if (fscope == 0) {
            const char *s = (me && me->subject) ? me->subject : "";
            match = strcasestr(s, fbuf) != NULL;
        } else if (fscope == 1) {
            const char *s = (me && me->from) ? me->from : "";
            match = strcasestr(s, fbuf) != NULL;
        } else if (fscope == 4) {
            match = me && me->date && strncmp(me->date, fbuf, 10) >= 0;
        } else if (fscope == 5) {
            match = me && me->date && strncmp(me->date, fbuf, 10) < 0;
        } else if (fscope == 2) {
            char *hdrs = fetch_uid_headers_cached(cfg, folder, entries[i].uid);
            if (hdrs) {
                char *to_raw = mime_get_header(hdrs, "To");
                if (to_raw) {
                    char *to_dec = mime_decode_words(to_raw);
                    if (to_dec) { match = strcasestr(to_dec, fbuf) != NULL; free(to_dec); }
                    free(to_raw);
                }
                free(hdrs);
            }
        } else {
            const char *lf = cfg->gmail_mode ? "" : folder;
            char *body = local_msg_load(lf, entries[i].uid);
            if (body) { match = strcasestr(body, fbuf) != NULL; free(body); }
        }
        if (match) fentries[fc++] = i;
    }
    *fcount_out = fc;
}

/**
 * One slice of the body search of the list filter (EMAIL-305).  The scan is
 * driven by the event loop, not run in one go: it examines entries[*pos ..]
 * until @p budget_ms has passed or the end is reached, appends the matches to
 * fentries and advances *pos, so that the caller can look for a key press and
 * redraw between slices.  A message is read from the cache at the moment it is
 * examined, so one that was deleted meanwhile is not found and not read.
 *
 * @param pos        Next entry to examine; advanced.
 * @param fentries   Matching entry indices; appended to.
 * @param fcount     Number of matches so far; updated.
 * @param budget_ms  Time the slice may take (at least one message is examined).
 * @return 1 when the whole list has been examined, 0 when more is left.
 */
int list_filter_body_step(const MsgEntry *entries, int show_count,
                                 const Config *cfg, const char *folder,
                                 const char *fbuf, int *pos,
                                 int *fentries, int *fcount, long budget_ms,
                                 int (*key_waiting)(void))
{
    const long long t0 = clock_mono_ms();
    const char *lf = cfg->gmail_mode ? "" : folder;
    while (*pos < show_count) {
        int i = (*pos)++;
        char *body = local_msg_load(lf, entries[i].uid);
        if (body) {
            if (strcasestr(body, fbuf)) fentries[(*fcount)++] = i;
            free(body);
        }
        /* the slice ends on its time, and at once for a waiting key */
        if (clock_check(t0, budget_ms) != CLOCK_BEFORE || (key_waiting && key_waiting())) break;
    }
    return *pos >= show_count;
}

/* A virtual name is a view, not a mailbox: no message is stored under it. */
int is_virtual_folder_name(const char *f) {
    return f && f[0] == '_' && f[1] == '_';
}

static int mlm_index(const MsgListModel *m, int i) {
    return m->fentries ? m->fentries[i] : i;
}

void msglist_row(void *ctx, int i, tui_table_row *r) {
    const MsgListModel *m = ctx;
    int ei = mlm_index(m, i);
    if (m->pend_remove && m->pend_remove[ei]) {
        tui_table_row_mark(r, "D", TUI_STYLE_ERROR);
        tui_table_row_style(r, (tui_style){ TUI_RED, TUI_COLOR_DEFAULT, 0 });
    } else if (m->pend_label && m->pend_label[ei]) {
        tui_table_row_mark(r, "d", (tui_style){ TUI_YELLOW, TUI_COLOR_DEFAULT, TUI_ATTR_BOLD });
        tui_table_row_style(r, (tui_style){ TUI_YELLOW, TUI_COLOR_DEFAULT, 0 });
    } else if (m->pend_restore && m->pend_restore[ei]) {
        tui_table_row_mark(r, "u", TUI_STYLE_OK);
        tui_table_row_style(r, (tui_style){ TUI_GREEN, TUI_COLOR_DEFAULT, 0 });
    }
}

void msglist_cell(void *ctx, int i, int col, tui_table_cell *c) {
    const MsgListModel *m = ctx;
    int ei = mlm_index(m, i);
    const MsgEntry *e = &m->entries[ei];
    ManifestEntry *me = manifest_find(m->manifest, e->uid);
    if (col == 0) {
        tui_table_cell_put(c, (me && me->date) ? me->date : "", TUI_STYLE_DEFAULT);
        return;
    }
    if (col == 2) {
        tui_table_cell_put(c, (me && me->subject && me->subject[0]) ? me->subject
                                                                    : "(no subject)",
                           TUI_STYLE_DEFAULT);
        return;
    }
    if (col == 3) {
        const char *from = (me && me->from && me->from[0]) ? me->from : "(no from)";
        /* A column too narrow for "Name <address>" shows the name alone: a
         * cut address is unreadable, a whole name is not. */
        if (m->from_w > 0 && tui_str_width(from) > m->from_w) {
            const char *lt = strstr(from, " <");
            if (lt && lt > from) {
                char name[256];
                size_t n = (size_t)(lt - from);
                if (n >= sizeof(name)) n = sizeof(name) - 1;
                memcpy(name, from, n);
                name[n] = '\0';
                /* strip the quotes of "Doe, John" <j@example.org> */
                char *q = name;
                size_t ql = strlen(q);
                if (ql >= 2 && q[0] == '"' && q[ql - 1] == '"') { q[ql - 1] = '\0'; q++; }
                tui_table_cell_put(c, q, TUI_STYLE_DEFAULT);
                return;
            }
        }
        tui_table_cell_put(c, from, TUI_STYLE_DEFAULT);
        return;
    }
    /* Status column (6 cells): [P/J/N/-][star/-][D/-][A/-][R/F/-][v/x/-];
     * the status letters carry their colour only while no operation is
     * pending on the row (the row's own colour shows that instead). */
    int computed = MSG_FLAG_ATTACH | MSG_FLAG_ATTACH_CHECKED |
                   MSG_FLAG_DMARC_PASS | MSG_FLAG_DMARC_FAIL;
    int f = e->flags | (me ? (me->flags & computed) : 0);
    int pending = (m->pend_remove && m->pend_remove[ei]) ||
                  (m->pend_label && m->pend_label[ei]) ||
                  (m->pend_restore && m->pend_restore[ei]);
    tui_style plain = TUI_STYLE_DEFAULT;
    tui_style red = { TUI_RED, TUI_COLOR_DEFAULT, TUI_ATTR_BOLD };
    tui_style yel = { TUI_YELLOW, TUI_COLOR_DEFAULT, 0 };
    tui_style grn = { TUI_GREEN, TUI_COLOR_DEFAULT, 0 };
    tui_style cya = { TUI_CYAN, TUI_COLOR_DEFAULT, 0 };
    if (pending) { red = yel = grn = cya = plain; }
    if      (f & MSG_FLAG_PHISHING) tui_table_cell_put(c, "P", red);
    else if (f & MSG_FLAG_JUNK)     tui_table_cell_put(c, "J", yel);
    else if (f & MSG_FLAG_UNSEEN)   tui_table_cell_put(c, "N", grn);
    else                            tui_table_cell_put(c, "-", plain);
    if (f & MSG_FLAG_FLAGGED) tui_table_cell_put(c, pending ? "*" : "\xe2\x98\x85", yel);
    else                      tui_table_cell_put(c, "-", plain);
    tui_table_cell_put(c, (f & MSG_FLAG_DONE)   ? "D" : "-", plain);
    tui_table_cell_put(c, (f & MSG_FLAG_ATTACH) ? "A" : "-", plain);
    if      (f & MSG_FLAG_ANSWERED)  tui_table_cell_put(c, "R", cya);
    else if (f & MSG_FLAG_FORWARDED) tui_table_cell_put(c, "F", cya);
    else                             tui_table_cell_put(c, "-", plain);
    if (f & MSG_FLAG_DMARC_PASS)
        tui_table_cell_put(c, pending ? "v" : "\xe2\x9c\x93", grn);
    else if (f & MSG_FLAG_DMARC_FAIL)
        tui_table_cell_put(c, pending ? "x" : "\xe2\x9c\x97", red);
    else
        tui_table_cell_put(c, "-", plain);
}
/* Identity of a table row for the marks: the entry's UID, so the marks stay
 * with the message when a filter hides or reorders rows. */
uint64_t msglist_row_id(void *ctx, int index) {
    const MsgListModel *m = ctx;
    const char *uid = m->entries[mlm_index(m, index)].uid;
    uint64_t h = 1469598103934665603ULL;            /* FNV-1a */
    for (const unsigned char *p = (const unsigned char *)uid; *p; p++) {
        h ^= *p;
        h *= 1099511628211ULL;
    }
    return h;
}

/* ── --columns / --sort of the batch list (EMAIL-230) ────────────────── */

const CliCol list_out_cols[LIST_OUT_NCOLS] = {
    { "uid",         "UID",         NULL, CLI_COL_TEXT, NULL },
    { "date",        "DATE",        NULL, CLI_COL_TEXT, NULL },
    { "from",        "FROM",        NULL, CLI_COL_TEXT, NULL },
    { "subject",     "SUBJECT",     NULL, CLI_COL_TEXT, NULL },
    { "folder",      "FOLDER",      NULL, CLI_COL_TEXT, NULL },
    { "status",      "STATUS",      "sts", CLI_COL_TEXT, NULL },
    { "flags",       "FLAGS",       NULL, CLI_COL_NUM,  NULL },
    { "unread",      "UNREAD",      NULL, CLI_COL_BOOL, NULL },
    { "flagged",     "FLAGGED",     NULL, CLI_COL_BOOL, NULL },
    { "attachments", "ATTACHMENTS", NULL, CLI_COL_BOOL, NULL },
};

/* The 6-character status of a message in plain text (also the JSON "status"). */
void list_sts_plain(int eflags, char sts[8]) {
    sts[0] = (eflags & MSG_FLAG_PHISHING)  ? 'P'
           : (eflags & MSG_FLAG_JUNK)       ? 'J'
           : (eflags & MSG_FLAG_UNSEEN)     ? 'N' : '-';
    sts[1] = (eflags & MSG_FLAG_FLAGGED)   ? '*' : '-';
    sts[2] = (eflags & MSG_FLAG_DONE)      ? 'D' : '-';
    sts[3] = (eflags & MSG_FLAG_ATTACH)    ? 'A' : '-';
    sts[4] = (eflags & MSG_FLAG_ANSWERED)  ? 'R'
           : (eflags & MSG_FLAG_FORWARDED) ? 'F' : '-';
    sts[5] = (eflags & MSG_FLAG_DMARC_PASS) ? 'v'
           : (eflags & MSG_FLAG_DMARC_FAIL)  ? 'x' : '-';
    sts[6] = '\0';
}

void list_out_cell(void *ctx, int row, int col, char *buf, size_t n) {
    const ListOutCtx *c = ctx;
    const MsgEntry *e = &c->entries[row];
    ManifestEntry *me = manifest_find(c->manifest, e->uid);
    int computed = MSG_FLAG_ATTACH | MSG_FLAG_ATTACH_CHECKED |
                   MSG_FLAG_DMARC_PASS | MSG_FLAG_DMARC_FAIL;
    int eflags = e->flags | (me ? (me->flags & computed) : 0);
    switch (col) {
    case 0: snprintf(buf, n, "%s", e->uid); break;
    case 1: snprintf(buf, n, "%s", (me && me->date) ? me->date : ""); break;
    case 2: snprintf(buf, n, "%s", (me && me->from && me->from[0]) ? me->from : "(no from)"); break;
    case 3: snprintf(buf, n, "%s", (me && me->subject && me->subject[0]) ? me->subject : "(no subject)"); break;
    case 4: snprintf(buf, n, "%s", e->folder[0] ? e->folder : c->folder); break;
    case 5: { char sts[8]; list_sts_plain(eflags, sts); snprintf(buf, n, "%s", sts); break; }
    case 6: snprintf(buf, n, "%d", eflags); break;
    case 7: snprintf(buf, n, "%s", (eflags & MSG_FLAG_UNSEEN) ? "true" : "false"); break;
    case 8: snprintf(buf, n, "%s", (eflags & MSG_FLAG_FLAGGED) ? "true" : "false"); break;
    default: snprintf(buf, n, "%s", (eflags & MSG_FLAG_ATTACH) ? "true" : "false"); break;
    }
}
