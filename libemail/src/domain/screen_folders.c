/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The folder tree and the folder browser screen. */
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

/** Read total, unseen and flagged counts for each folder/label from local storage.
 *  Instant — no server connection needed.
 *  IMAP: reads per-folder manifests.
 *  Gmail: total from .idx; unseen = L∩UNREAD, flagged = L∩STARRED (both via
 *         merge-join on sorted index files — accurate, no server contact needed).
 *  Returns heap-allocated array; caller must free(). */
FolderStatus *fetch_all_folder_statuses(const Config *cfg,
                                                char **folders, int count) {
    FolderStatus *st = calloc((size_t)count, sizeof(FolderStatus));
    if (!st || count == 0) return st;
    if (cfg->gmail_mode) {
        /* Load UNREAD and STARRED indexes once; reuse across all labels. */
        char (*unread_uids)[17]  = NULL; int unread_count  = 0;
        char (*starred_uids)[17] = NULL; int starred_count = 0;
        label_idx_load("UNREAD",  &unread_uids,  &unread_count);
        label_idx_load("STARRED", &starred_uids, &starred_count);

        for (int i = 0; i < count; i++) {
            /* TRASH and SPAM use underscore-prefixed local index names. */
            const char *idx_name = folders[i];
            if (strcmp(folders[i], "TRASH") == 0) idx_name = "_trash";
            else if (strcmp(folders[i], "SPAM") == 0) idx_name = "_spam";

            /* User labels have internal IDs ("Label_xxxxxxxx") that differ
             * from their display names ("Felújítás").  .idx files are keyed
             * by ID, so translate display name → ID for the lookup. */
            char *id_alloc = (idx_name == folders[i])
                             ? local_gmail_label_id_lookup(idx_name)
                             : NULL;
            if (id_alloc) idx_name = id_alloc;

            st[i].messages = label_idx_count(idx_name);
            st[i].unseen   = label_idx_intersect_count(idx_name,
                                 (const char (*)[17])unread_uids,  unread_count);
            st[i].flagged  = label_idx_intersect_count(idx_name,
                                 (const char (*)[17])starred_uids, starred_count);
            free(id_alloc);
        }
        free(unread_uids);
        free(starred_uids);
    } else {
        for (int i = 0; i < count; i++)
            manifest_count_folder(folders[i], &st[i].messages,
                                  &st[i].unseen, &st[i].flagged);
    }
    return st;
}

/* ── Folder list helpers ─────────────────────────────────────────────── */

int cmp_str(const void *a, const void *b) {
    return strcmp(*(const char **)a, *(const char **)b);
}

/* Folder order with the hierarchy separator below every other character, so
 * that a folder is followed by its whole subtree (pre-order) whatever the
 * names around it are: "A", "A.b", "A-x" and not "A", "A-x", "A.b".  The tree
 * widget needs this order (EMAIL-200). */
static int cmp_folder(const void *a, const void *b, void *ctx) {
    const unsigned char sep = (unsigned char)*(const char *)ctx;
    const unsigned char *x = *(const unsigned char *const *)a;
    const unsigned char *y = *(const unsigned char *const *)b;
    for (;; x++, y++) {
        unsigned cx = *x == sep ? 1u : *x;
        unsigned cy = *y == sep ? 1u : *y;
        if (cx != cy) return (int)cx - (int)cy;
        if (cx == 0) return 0;
    }
}

/* Sorts folder names in the tree order of separator @p sep. */
static void sort_folders(char **names, int count, char sep) {
    const SortCmp cmp = { cmp_folder, &sep };
    if (count > 1) sort_ctx(names, (size_t)count, sizeof(char *), &cmp);
}

/* The rows of the folder tree for tui_tree: one per folder, in the sorted
 * order, with the depth (existing ancestors) and the number of children
 * (rows whose nearest existing ancestor it is).  The ids point into names. */
/* The branches left open, kept for the next time the browser opens in this
 * run (coming back from a message list): the folder names, and the account
 * they belong to.  A new run starts with every branch closed (EMAIL-200). */
static char  *g_fb_open_acct;
static char **g_fb_open_ids;
static int    g_fb_open_n;

static void fb_open_forget(void) {
    for (int i = 0; i < g_fb_open_n; i++) free(g_fb_open_ids[i]);
    free(g_fb_open_ids);
    free(g_fb_open_acct);
    g_fb_open_ids = NULL;
    g_fb_open_acct = NULL;
    g_fb_open_n = 0;
}

static void fb_open_save(const tui_tree *t, char **names, int count, const char *acct) {
    fb_open_forget();
    g_fb_open_acct = strdup(acct);
    g_fb_open_ids = calloc((size_t)(count > 0 ? count : 1), sizeof *g_fb_open_ids);
    if (!g_fb_open_acct || !g_fb_open_ids) { fb_open_forget(); return; }
    for (int i = 0; i < count; i++)
        if (tui_tree_is_open(t, i) && (g_fb_open_ids[g_fb_open_n] = strdup(names[i])))
            g_fb_open_n++;
}

static void fb_open_restore(tui_tree *t, char **names, int count, const char *acct) {
    if (!g_fb_open_acct || strcmp(g_fb_open_acct, acct) != 0) return;
    for (int k = 0; k < g_fb_open_n; k++)
        for (int i = 0; i < count; i++)
            if (strcmp(names[i], g_fb_open_ids[k]) == 0) {
                tui_tree_set_open(t, i, 1);
                break;
            }
}

tui_treerow *fb_make_rows(char **names, int count, char sep) {
    tui_treerow *rows = calloc((size_t)(count > 0 ? count : 1), sizeof *rows);
    int *parent = malloc((size_t)(count > 0 ? count : 1) * sizeof *parent);
    if (!rows || !parent) { free(rows); free(parent); return NULL; }
    for (int i = 0; i < count; i++) {
        rows[i].id = names[i];
        parent[i] = -1;
        for (const char *p = names[i]; *p; p++) {
            if (*p != sep) continue;
            size_t len = (size_t)(p - names[i]);
            for (int j = i - 1; j >= 0; j--)
                if (strlen(names[j]) == len && strncmp(names[j], names[i], len) == 0) {
                    parent[i] = j;
                    rows[i].depth++;
                    break;
                }
        }
        if (parent[i] >= 0) rows[parent[i]].children++;
    }
    free(parent);
    return rows;
}

/* ── Folder tree renderer ────────────────────────────────────────────── */

/**
 * Returns 1 if names[i] is the last child of its parent in the sorted list.
 * Skips descendants of names[i] before checking for siblings.
 */
int is_last_sibling(char **names, int count, int i, char sep) {
    const char *name = names[i];
    size_t name_len  = strlen(name);
    const char *lsep = strrchr(name, sep);
    size_t parent_len = lsep ? (size_t)(lsep - name) : 0;

    /* Find the last position that belongs to names[i]'s subtree */
    int last = i;
    for (int j = i + 1; j < count; j++) {
        if (strncmp(names[j], name, name_len) == 0 &&
            (names[j][name_len] == sep || names[j][name_len] == '\0'))
            last = j;
        else
            break;
    }

    /* After the subtree, look for a sibling */
    for (int j = last + 1; j < count; j++) {
        if (parent_len == 0)
            return 0; /* any following item is a root-level sibling */
        if (strlen(names[j]) > parent_len &&
            strncmp(names[j], name, parent_len) == 0 &&
            names[j][parent_len] == sep)
            return 0;
        return 1; /* jumped to a different parent subtree */
    }
    return 1;
}

/**
 * Returns 1 if the ancestor of names[i] at indent-level 'level'
 * (0 = root component) is the last child of its own parent.
 */
int ancestor_is_last(char **names, int count, int i,
                             int level, char sep) {
    const char *name = names[i];

    /* ancestor prefix length: (level+1) components */
    size_t anc_len = 0;
    int sep_cnt = 0;
    while (name[anc_len]) {
        if (name[anc_len] == sep && sep_cnt++ == level) break;
        anc_len++;
    }

    /* parent prefix length: level components */
    size_t parent_len = 0;
    sep_cnt = 0;
    for (size_t k = 0; k < anc_len; k++) {
        if (name[k] == sep) {
            if (sep_cnt++ == level - 1) { parent_len = k; break; }
        }
    }
    if (level == 0) parent_len = 0;

    /* Last item in ancestor's subtree */
    int last = i;
    for (int j = i + 1; j < count; j++) {
        if (strncmp(names[j], name, anc_len) == 0 &&
            (names[j][anc_len] == sep || names[j][anc_len] == '\0'))
            last = j;
        else
            break;
    }

    /* After subtree, look for sibling of ancestor */
    for (int j = last + 1; j < count; j++) {
        if (parent_len == 0)
            return 0; /* another root-level item */
        if (strlen(names[j]) > parent_len &&
            strncmp(names[j], name, parent_len) == 0 &&
            names[j][parent_len] == sep)
            return 0;
        return 1;
    }
    return 1;
}

/** Returns 1 if folder `name` has any direct or indirect children. */
int folder_has_children(char **names, int count, const char *name, char sep) {
    size_t len = strlen(name);
    for (int i = 0; i < count; i++)
        if (strncmp(names[i], name, len) == 0 && names[i][len] == sep)
            return 1;
    return 0;
}

/** Sum unseen/flagged/messages for a folder and all its descendants. */
void sum_subtree(char **names, int count, char sep,
                        const char *prefix, const FolderStatus *statuses,
                        int *msgs_out, int *unseen_out, int *flagged_out) {
    size_t plen = strlen(prefix);
    int msgs = 0, unseen = 0, flagged = 0;
    for (int i = 0; i < count; i++) {
        const char *n = names[i];
        if (strcmp(n, prefix) == 0 ||
            (strncmp(n, prefix, plen) == 0 && n[plen] == sep)) {
            msgs   += statuses ? statuses[i].messages : 0;
            unseen += statuses ? statuses[i].unseen   : 0;
            flagged+= statuses ? statuses[i].flagged  : 0;
        }
    }
    *msgs_out   = msgs;
    *unseen_out = unseen;
    *flagged_out= flagged;
}

/**
 * Build filtered index (into names[]) of direct children of `prefix`.
 * prefix="" means root level (folders with no sep in their name).  Inside a
 * folder (prefix not empty) the folder itself is the first entry.
 * Returns number of visible entries written into vis_out[].
 */
int build_flat_view(char **names, int count, char sep,
                           const char *prefix, int *vis_out) {
    int vcount = 0;
    size_t plen = strlen(prefix);
    /* Inside a folder the folder itself comes first, so that its own
     * messages can be opened (Enter on a folder with children goes into it). */
    for (int i = 0; plen > 0 && i < count; i++)
        if (strcmp(names[i], prefix) == 0) { vis_out[vcount++] = i; break; }
    for (int i = 0; i < count; i++) {
        const char *name = names[i];
        if (plen == 0) {
            if (strchr(name, sep) == NULL)
                vis_out[vcount++] = i;
        } else {
            if (strncmp(name, prefix, plen) == 0 && name[plen] == sep &&
                strchr(name + plen + 1, sep) == NULL)
                vis_out[vcount++] = i;
        }
    }
    return vcount;
}

/* Index into names[] of table row @p i (>= FB_PREFIX). */
static int fm_name_index(const FolderModel *m, int i) {
    return m->vis[i - FB_PREFIX];
}

/* Totals of a real folder row: own counts, or the subtree's in the flat view
 * when the folder has children. */
static void fm_counts(const FolderModel *m, int ni, int *msgs, int *unseen,
                      int *flagged, int *has_kids) {
    *has_kids = 0;
    /* The folder being looked into shows its own counts, not its subtree's. */
    int is_prefix = !m->tree && m->prefix && m->prefix[0] &&
                    strcmp(m->names[ni], m->prefix) == 0;
    if (!m->tree && !is_prefix && folder_has_children(m->names, m->count, m->names[ni], m->sep)) {
        *has_kids = 1;
        sum_subtree(m->names, m->count, m->sep, m->names[ni], m->statuses,
                    msgs, unseen, flagged);
        return;
    }
    *msgs   = m->statuses ? m->statuses[ni].messages : 0;
    *unseen = m->statuses ? m->statuses[ni].unseen   : 0;
    *flagged= m->statuses ? m->statuses[ni].flagged  : 0;
}

void folders_row(void *ctx, int i, tui_table_row *r) {
    const FolderModel *m = ctx;
    if (i == FB_HDR_FLAGS || i == FB_HDR_FOLD) {
        tui_table_row_kind(r, TUI_ROW_SECTION);
        tui_table_row_text(r, i == FB_HDR_FLAGS ? "Tags / Flags" : "Folders");
        tui_table_row_style(r, tui_style_attrs(TUI_ATTR_DIM));
        return;
    }
    if (i < FB_PREFIX) {
        tui_style st = TUI_STYLE_DEFAULT;
        if (m->vf[i] == 0) {
            if (i != m->selected) st = tui_style_attrs(TUI_ATTR_DIM);
        } else switch (i) {
            case FB_UNREAD:    st.fg = TUI_GREEN;  break;
            case FB_FLAGGED:
            case FB_JUNK:      st.fg = TUI_YELLOW; break;
            case FB_PHISHING:  st.fg = TUI_RED;    break;
            default:           st.fg = TUI_CYAN;   break;   /* answered, forwarded */
        }
        tui_table_row_style(r, st);
        return;
    }
    int msgs, unseen, flagged, kids;
    fm_counts(m, fm_name_index(m, i), &msgs, &unseen, &flagged, &kids);
    if (msgs == 0 && i != m->selected)
        tui_table_row_style(r, tui_style_attrs(TUI_ATTR_DIM));
}

void folders_cell(void *ctx, int i, int col, tui_table_cell *c) {
    const FolderModel *m = ctx;
    char buf[512];
    if (i < FB_PREFIX) {
        static const char *const vname[FB_PREFIX] = {
            "", "Unread", "Flagged", "Junk", "Phishing", "Answered", "Forwarded", "" };
        switch (col) {
        case 0: fmt_thou(buf, sizeof(buf), m->vf[i]);
                if (m->vf[i] == 0) snprintf(buf, sizeof(buf), "0");
                break;
        case 1: snprintf(buf, sizeof(buf), "-"); break;
        case 2: snprintf(buf, sizeof(buf), "%s", vname[i]); break;
        default: snprintf(buf, sizeof(buf), "-"); break;
        }
        tui_table_cell_put(c, buf, TUI_STYLE_DEFAULT);
        return;
    }
    int ni = fm_name_index(m, i);
    int msgs, unseen, flagged, kids;
    fm_counts(m, ni, &msgs, &unseen, &flagged, &kids);
    const char *comp = strrchr(m->names[ni], m->sep);
    comp = comp ? comp + 1 : m->names[ni];
    switch (col) {
    case 0: fmt_thou(buf, sizeof(buf), unseen);  break;
    case 1: fmt_thou(buf, sizeof(buf), flagged); break;
    case 3: fmt_thou(buf, sizeof(buf), msgs);    break;
    default:
        if (m->tree) {
            /* The marker ("+ ", "- " or blanks) and the indent are a prefix
             * that is never cut (EMAIL-200). */
            char pre[512];
            snprintf(pre, sizeof pre, "%s%*s", tui_tree_marker(m->tw, ni),
                     2 * m->trows[ni].depth, "");
            tui_table_cell_prefix(c, pre, TUI_STYLE_DEFAULT);
            tui_table_cell_put(c, comp, TUI_STYLE_DEFAULT);
        } else {
            snprintf(buf, sizeof(buf), "%s%s", comp, kids ? "/" : "");
            tui_table_cell_put(c, buf, TUI_STYLE_DEFAULT);
        }
        return;
    }
    tui_table_cell_put(c, buf, TUI_STYLE_DEFAULT);
}

/* "tree-prefix + component-name" of names[i] in the pre-ordered list. */
static void folder_tree_label(char **names, int count, int i, char sep,
                              char *name_buf, size_t bufsz) {
    int pos = 0;
    int depth = 0;
    for (const char *p = names[i]; *p; p++)
        if (*p == sep) depth++;
    for (int lv = 0; lv < depth; lv++) {
        int anc_last = ancestor_is_last(names, count, i, lv, sep);
        const char *branch = anc_last ? "    " : "\u2502   ";
        int blen = (int)strlen(branch);
        if (pos + blen < (int)bufsz - 1) {
            memcpy(name_buf + pos, branch, (size_t)blen);
            pos += blen;
        }
    }
    int last = is_last_sibling(names, count, i, sep);
    const char *conn = last ? "\u2514\u2500\u2500 " : "\u251c\u2500\u2500 ";
    int clen = (int)strlen(conn);
    if (pos + clen < (int)bufsz - 1) {
        memcpy(name_buf + pos, conn, (size_t)clen);
        pos += clen;
    }
    const char *comp = strrchr(names[i], sep);
    snprintf(name_buf + pos, bufsz - (size_t)pos, "%s", comp ? comp + 1 : names[i]);
}

static void render_folder_tree(char **names, int count, char sep,
                                const FolderStatus *statuses) {
    int name_w = 40;
    printf("  %6s  %7s  %-*s  %7s\n", "Unread", "Flagged", name_w, "Folder", "Total");
    printf("  \u2550\u2550\u2550\u2550\u2550\u2550  \u2550\u2550\u2550\u2550\u2550\u2550\u2550  ");
    print_dbar(name_w);
    printf("  \u2550\u2550\u2550\u2550\u2550\u2550\u2550\n");

    for (int i = 0; i < count; i++) {
        int unseen   = statuses ? statuses[i].unseen   : 0;
        int flagged  = statuses ? statuses[i].flagged  : 0;
        int messages = statuses ? statuses[i].messages : 0;

        char name_buf[512];
        folder_tree_label(names, count, i, sep, name_buf, sizeof name_buf);

        char u[16], f[16], t[16];
        fmt_thou(u, sizeof(u), unseen);
        fmt_thou(f, sizeof(f), flagged);
        fmt_thou(t, sizeof(t), messages);
        int nw = name_w + utf8_extra_bytes(name_buf);
        if (messages == 0)
            printf("\033[2m  %6s  %7s  %-*s  %7s\033[0m\n", u, f, nw, name_buf, t);
        else
            printf("  %6s  %7s  %-*s  %7s\n", u, f, nw, name_buf, t);
    }
}

/* ── Public API ──────────────────────────────────────────────────────── */

/**
 * Case-insensitive match of `name` against the cached server folder list.
 * Returns a heap-allocated canonical name if the case differs, or NULL if
 * the name is already canonical (or the cache is unavailable).
 * Caller must free() the returned string.
 */
char *resolve_folder_name_dup(const char *name) {
    int fcount = 0;
    char **fl = local_folder_list_load(&fcount, NULL);
    if (!fl) return NULL;
    char *result = NULL;
    for (int i = 0; i < fcount; i++) {
        if (strcasecmp(fl[i], name) == 0 && strcmp(fl[i], name) != 0) {
            result = strdup(fl[i]);   /* canonical differs from input */
            break;
        }
    }
    for (int i = 0; i < fcount; i++) free(fl[i]);
    free(fl);
    return result;
}

/** Fetch the folder list into a heap-allocated array; caller owns entries and array.
 *  @p ok_out (may be NULL) is 1 when the server answered, even with no folder. */
char **fetch_folder_list_from_server(const Config *cfg,
                                             int *count_out, char *sep_out,
                                             int *ok_out) {
    if (ok_out) *ok_out = 0;
    EMC_AUTO_CLOSE emc_client *mc = make_mail(cfg);
    if (!mc) return NULL;

    char **folders = NULL;
    int count = 0;
    char sep = '.';
    if (emc_list_names(mc, &folders, &count, &sep) != 0) return NULL;

    if (ok_out) *ok_out = 1;
    *count_out = count;
    if (sep_out) *sep_out = sep;
    return folders;
}

static char **fetch_folder_list_ex(const Config *cfg, int *count_out, char *sep_out,
                                   int *ok_out) {
    if (ok_out) *ok_out = 1;
    /* Try local cache first (populated by sync). */
    char **cached = local_folder_list_load(count_out, sep_out);
    if (cached && *count_out > 0) return cached;
    if (cached) { free(cached); }

    /* Fall back to server. */
    char sep = '.';
    char **folders = fetch_folder_list_from_server(cfg, count_out, &sep, ok_out);
    if (folders && *count_out > 0) {
        local_folder_list_save((const char **)folders, *count_out, sep);
        if (sep_out) *sep_out = sep;
    }
    return folders;
}

static char **fetch_folder_list(const Config *cfg, int *count_out, char *sep_out) {
    return fetch_folder_list_ex(cfg, count_out, sep_out, NULL);
}

static const CliCol folder_cols[] = {
    { "name",      "FOLDER",    "folder", CLI_COL_TEXT, NULL },
    { "separator", "SEPARATOR", NULL,     CLI_COL_TEXT, NULL },
    { "unread",    "UNREAD",    NULL,     CLI_COL_NUM,  NULL },
    { "flagged",   "FLAGGED",   NULL,     CLI_COL_NUM,  NULL },
    { "total",     "TOTAL",     NULL,     CLI_COL_NUM,  NULL },
};

typedef struct {
    char **names;
    const FolderStatus *st;
    int count;
    char sep;
    int tree;       /* the name cell is the tree label (names in pre-order) */
} FolderRows;

static void folder_cell(void *ctx, int row, int col, char *buf, size_t n) {
    const FolderRows *f = ctx;
    switch (col) {
    case 0:
        if (f->tree) folder_tree_label(f->names, f->count, row, f->sep, buf, n);
        else snprintf(buf, n, "%s", f->names[row]);
        break;
    case 1: snprintf(buf, n, "%c", f->sep); break;
    case 2: snprintf(buf, n, "%d", f->st ? f->st[row].unseen : 0); break;
    case 3: snprintf(buf, n, "%d", f->st ? f->st[row].flagged : 0); break;
    default: snprintf(buf, n, "%d", f->st ? f->st[row].messages : 0); break;
    }
}

/* The sort of a tree orders the siblings under every parent and the roots: two
 * folders are compared at the first path component where they differ, by the
 * rows of the two ancestors (or, with no such row, by the component text); an
 * ancestor comes before its descendants. */
typedef struct { const FolderRows *f; const CliSort *sort; } TreeSortCtx;

static int folder_row_of(const FolderRows *f, const char *path, size_t len) {
    for (int i = 0; i < f->count; i++)
        if (strlen(f->names[i]) == len && strncmp(f->names[i], path, len) == 0)
            return i;
    return -1;
}

static int tree_cmp(const void *pa, const void *pb, void *ctx) {
    const TreeSortCtx *tsc = ctx;
    const FolderRows *f = tsc->f;
    int a = *(const int *)pa, b = *(const int *)pb;
    const char *na = f->names[a], *nb = f->names[b];
    size_t i = 0;            /* start of the component being compared */
    for (;;) {
        const char *ea = strchr(na + i, f->sep), *eb = strchr(nb + i, f->sep);
        size_t la = ea ? (size_t)(ea - na) - i : strlen(na + i);
        size_t lb = eb ? (size_t)(eb - nb) - i : strlen(nb + i);
        if (la == lb && strncmp(na + i, nb + i, la) == 0) {
            if (!ea && !eb) return a < b ? -1 : a > b ? 1 : 0;
            if (!ea) return -1;          /* a is the ancestor of b */
            if (!eb) return 1;
            i += la + 1;
            continue;
        }
        int ra = folder_row_of(f, na, i + la), rb = folder_row_of(f, nb, i + lb);
        if (ra >= 0 && rb >= 0) {
            int c = cli_row_compare(folder_cols, tsc->sort, folder_cell, (void *)f, ra, rb);
            if (c) return c;
        }
        size_t m = la < lb ? la : lb;
        int c = strncmp(na + i, nb + i, m);
        if (c) return c;
        return la < lb ? -1 : 1;
    }
}

int email_service_list_folders(const Config *cfg, int tree) {
    if (cfg->gmail_mode) {
        fprintf(stderr, "Error: 'list-folders' is IMAP-only. Use 'list-labels' for Gmail.\n");
        return -1;
    }
    CliColumns sel;
    CliSort srt;
    if (cli_out_resolve(folder_cols, 5, &sel, &srt) != 0) return -1;
    int count = 0;
    char sep = '.';
    char **folders = fetch_folder_list(cfg, &count, &sep);

    if (!folders || count == 0) {
        if (g_json_out && folders) printf("[]\n");
        else printf("No folders found.\n");
        if (folders) free(folders);
        return folders ? 0 : -1;
    }

    qsort(folders, (size_t)count, sizeof(char *), cmp_str);

    FolderStatus *statuses = fetch_all_folder_statuses(cfg, folders, count);

    /* --sort: put the folders (and their counters) in the requested order, so
     * every view below reads them front to back. */
    if (srt.n > 0) {
        FolderRows plain = { folders, statuses, count, sep, 0 };
        int *order = malloc((size_t)count * sizeof *order);
        char **nf = calloc((size_t)count, sizeof *nf);
        FolderStatus *ns = statuses ? malloc((size_t)count * sizeof *ns) : NULL;
        if (order && nf && (ns || !statuses)) {
            for (int i = 0; i < count; i++) order[i] = i;
            if (tree) {
                const SortCmp cmp = { tree_cmp, &(TreeSortCtx){ &plain, &srt } };
                sort_ctx(order, (size_t)count, sizeof(int), &cmp);
            } else {
                cli_sort_rows(order, count, folder_cols, &srt, folder_cell, &plain);
            }
            for (int i = 0; i < count; i++) {
                nf[i] = folders[order[i]];
                if (ns) ns[i] = statuses[order[i]];
            }
            memcpy(folders, nf, (size_t)count * sizeof *nf);
            if (ns) memcpy(statuses, ns, (size_t)count * sizeof *ns);
        }
        free(order);
        free(nf);
        free(ns);
    }

    FolderRows rows = { folders, statuses, count, sep, tree };

    if (g_json_out && sel.set) {
        FolderRows jrows = rows;
        jrows.tree = 0;     /* the JSON name is the folder's full name */
        cli_json_print(folder_cols, &sel, NULL, 0, count, folder_cell, &jrows);
    } else if (g_json_out) {
        /* the complete record: every folder with its counters; the tree is
         * the folder names split at "separator" */
        printf("[");
        for (int i = 0; i < count; i++) {
            printf("%s\n  {\"name\": ", i ? "," : "");
            print_json_string(folders[i]);
            printf(", \"separator\": \"%c\", \"unread\": %d, \"flagged\": %d, \"total\": %d}",
                   sep, statuses ? statuses[i].unseen : 0,
                   statuses ? statuses[i].flagged : 0,
                   statuses ? statuses[i].messages : 0);
        }
        printf("\n]\n");
    } else if (sel.set) {
        cli_table_print(folder_cols, &sel, NULL, 0, count, folder_cell, &rows);
    } else if (tree) {
        render_folder_tree(folders, count, sep, statuses);
    } else {
        /* Batch flat view: Unread | Flagged | Folder | Total */
        int name_w = 40;
        printf("  %6s  %7s  %-*s  %7s\n",
               "Unread", "Flagged", name_w, "Folder", "Total");
        printf("  \u2550\u2550\u2550\u2550\u2550\u2550  \u2550\u2550\u2550\u2550\u2550\u2550\u2550  ");
        print_dbar(name_w);
        printf("  \u2550\u2550\u2550\u2550\u2550\u2550\u2550\n");
        for (int i = 0; i < count; i++) {
            int unseen   = statuses ? statuses[i].unseen   : 0;
            int flagged  = statuses ? statuses[i].flagged  : 0;
            int messages = statuses ? statuses[i].messages : 0;
            char u[16], f[16], t[16];
            fmt_thou(u, sizeof(u), unseen);
            fmt_thou(f, sizeof(f), flagged);
            fmt_thou(t, sizeof(t), messages);
            int nw = name_w + utf8_extra_bytes(folders[i]);
            if (messages == 0)
                printf("\033[2m  %6s  %7s  %-*s  %7s\033[0m\n",
                       u, f, nw, folders[i], t);
            else
                printf("  %6s  %7s  %-*s  %7s\n",
                       u, f, nw, folders[i], t);
        }
    }

    free(statuses);
    for (int i = 0; i < count; i++) free(folders[i]);
    free(folders);
    return 0;
}

/* The row the cursor of the folder browser was on when it last went to a
 * search (EMAIL-195): a search result is no row, so the browser, called again
 * with the search as the current folder, comes back to this one. */
static char g_fb_row[512];
/* The label the browser stood on when a search started, for the way back
 * (EMAIL-216). */
char g_lb_row[512];

/* The name that identifies table row @p cursor of the folder browser, for a
 * return to it: a virtual list, or a folder; NULL for a heading. */
static const char *fb_row_name(int cursor, int tree_mode, char **folders, int count,
                               const int *vis, int vcount) {
    switch (cursor) {
    case FB_UNREAD:    return "__unread__";
    case FB_FLAGGED:   return "__flagged__";
    case FB_JUNK:      return "__junk__";
    case FB_PHISHING:  return "__phishing__";
    case FB_ANSWERED:  return "__answered__";
    case FB_FORWARDED: return "__forwarded__";
    default: break;
    }
    if (cursor < FB_PREFIX) return NULL;
    (void)tree_mode; (void)count;
    return cursor - FB_PREFIX < vcount ? folders[vis[cursor - FB_PREFIX]] : NULL;
}

char *email_service_list_folders_interactive(const Config *cfg,
                                             const char *current_folder,
                                             int *go_up) {
    if (browser_begin(cfg, go_up) != 0) return NULL;
    int count = 0;
    char sep = '.';
    int read_ok = 0;
    char **folders = fetch_folder_list_ex(cfg, &count, &sep, &read_ok);
    if (!read_ok) {
        /* The list could not be read: that is not the same as a quit */
        if (folders) free(folders);
        if (go_up) *go_up = -1;
        return NULL;
    }
    /* A list that was read and is empty opens the browser with the virtual
     * rows alone; the menu creates a folder (EMAIL-193). */
    sort_folders(folders, count, sep);

    FolderStatus *statuses = fetch_all_folder_statuses(cfg, folders, count);

    char fb_acct[1024];
    snprintf(fb_acct, sizeof fb_acct, "%s@%s", cfg->user ? cfg->user : "",
             cfg->host ? cfg->host : "");
    int *vis = malloc((size_t)(count > 0 ? count : 1) * sizeof(int));
    tui_treerow *trows = fb_make_rows(folders, count, sep);
    tui_tree ftree;
    tui_tree_init(&ftree);
    if (!vis || !trows || tui_tree_set_rows(&ftree, trows, count) != 0) {
        free(statuses);
        free(vis);
        free(trows);
        tui_tree_free(&ftree);
        for (int i = 0; i < count; i++) free(folders[i]);
        free(folders);
        return NULL;
    }
    fb_open_restore(&ftree, folders, count, fb_acct);

    /* Virtual prefix rows: [0] "Tags / Flags" header, [1] Unread,
     *                      [2] Flagged,              [3] "Folders" header */
    enum { VP_HDR_FLAGS = FB_HDR_FLAGS, VP_UNREAD = FB_UNREAD, VP_FLAGGED = FB_FLAGGED,
           VP_JUNK = FB_JUNK, VP_PHISHING = FB_PHISHING, VP_ANSWERED = FB_ANSWERED,
           VP_FORWARDED = FB_FORWARDED, VP_HDR_FOLD = FB_HDR_FOLD, VPREFIX = FB_PREFIX };
    int vf_unread=0, vf_flagged=0, vf_junk=0, vf_phishing=0, vf_answered=0, vf_forwarded=0;
    manifest_count_all_flags(&vf_unread, &vf_flagged, &vf_junk, &vf_phishing,
                             &vf_answered, &vf_forwarded);

    int cursor = VPREFIX, wstart = 0;  /* default: first real folder */
    int tree_mode = app_settings_get_folder_view_mode();
    char current_prefix[512] = "";   /* flat mode: current navigation level */

    /* Pre-position cursor on current_folder (offset by VPREFIX).
     * Virtual folders (__unread__, __flagged__, …) map to their prefix row.
     * Real folders: INBOX is case-insensitive per RFC 3501. */
    if (current_folder && strncmp(current_folder, "__search__:", 11) == 0)
        current_folder = g_fb_row;      /* back from a search: the row it started from */
    if (current_folder && *current_folder) {
        if      (strcmp(current_folder, "__unread__")    == 0) cursor = VP_UNREAD;
        else if (strcmp(current_folder, "__flagged__")   == 0) cursor = VP_FLAGGED;
        else if (strcmp(current_folder, "__junk__")      == 0) cursor = VP_JUNK;
        else if (strcmp(current_folder, "__phishing__")  == 0) cursor = VP_PHISHING;
        else if (strcmp(current_folder, "__answered__")  == 0) cursor = VP_ANSWERED;
        else if (strcmp(current_folder, "__forwarded__") == 0) cursor = VP_FORWARDED;
        else if (tree_mode) {
            for (int i = 0; i < count; i++) {
                if (strcasecmp(folders[i], current_folder) == 0) {
                    /* opens the branches above it: the cursor is never hidden */
                    if (tui_tree_select_row(&ftree, i) == 0)
                        cursor = VPREFIX + ftree.list.selected;
                    break;
                }
            }
        } else {
            const char *last = strrchr(current_folder, sep);
            if (last) {
                size_t plen = (size_t)(last - current_folder);
                if (plen < sizeof(current_prefix)) {
                    memcpy(current_prefix, current_folder, plen);
                    current_prefix[plen] = '\0';
                }
            }
            int tv = build_flat_view(folders, count, sep, current_prefix, vis);
            for (int i = 0; i < tv; i++) {
                if (strcasecmp(folders[vis[i]], current_folder) == 0) {
                    cursor = VPREFIX + i; break;
                }
            }
        }
    }
    int vcount = 0;                  /* flat view: number of visible entries */
    char *selected = NULL;
    EmailAction fdefer = EA_NONE;   /* a menu action that prompts runs after a redraw */
    char fmsg[600] = "";            /* the result of the last folder action */

    RAII_TERM_RAW TermRawState *tui_raw = terminal_raw_enter();

    for (;;) {
        int rows  = terminal_rows();
        int limit = (rows > 5) ? rows - 5 : 3;

        /* Rebuild flat view on each iteration (alphabetical order) */
        int display_count;
        if (tree_mode) {
            /* the visible rows: the closed branches hide their folders */
            vcount = ftree.list.count;
            for (int v = 0; v < vcount; v++) vis[v] = tui_tree_row_at(&ftree, v);
            display_count = VPREFIX + vcount;
        } else {
            vcount = build_flat_view(folders, count, sep, current_prefix, vis);
            display_count = VPREFIX + vcount;
        }
        if (cursor >= display_count && display_count > 0)
            cursor = display_count - 1;
        /* Never land on a section header */
        if (cursor == VP_HDR_FLAGS || cursor == VP_HDR_FOLD) cursor = VP_UNREAD;

        if (cursor < wstart) wstart = cursor;
        if (cursor >= wstart + limit) wstart = cursor - limit + 1;
        /* On the first selectable row the section heading above it is shown */
        if (cursor <= VP_UNREAD) wstart = 0;
        int wend = wstart + limit;
        if (wend > display_count) wend = display_count;

        int tcols_f = terminal_cols();
        if (tcols_f <= 0) tcols_f = 80;
        int trows_d = terminal_rows();
        if (trows_d <= 0) trows_d = 24;

        FolderModel fmodel = { folders, count, sep, statuses, tree_mode, vis,
                               { 0, vf_unread, vf_flagged, vf_junk, vf_phishing,
                                 vf_answered, vf_forwarded, 0 }, cursor,
                               tree_mode ? NULL : current_prefix,
                               tree_mode ? &ftree : NULL, trows };
        tui_table_model tmodel = { folders_row, folders_cell, &fmodel };
        tui_table tbl;
        tui_table_init(&tbl, EVD_FOLDERS_COLS, 4, &tmodel);
        tbl.flags |= TUI_TABLE_RULER;
        tui_table_set_count(&tbl, display_count);
        tui_table_select(&tbl, cursor);
        tbl.lv.scroll_top = wstart;

        {
            char cl[1024];
            if (!tree_mode && current_prefix[0])
                snprintf(cl, sizeof(cl), "  Folders \u2014 %s  \u203a %s/  (%d)",
                         cfg->user ? cfg->user : "?",
                         current_prefix, display_count);
            else
                snprintf(cl, sizeof(cl), "  Folders \u2014 %s  (%d)",
                         cfg->user ? cfg->user : "?",
                         display_count);
            tui_frame_draw_table(cl, &tbl, trows_d, tcols_f, 0, NULL, NULL);
            if (count == 0) {
                /* an empty list says so and names what fills it (EMAIL-193) */
                int mrow = 5 + display_count - wstart;
                if (mrow < trows_d)
                    printf("\033[%d;3H\033[2mNo folders in this account.  "
                           "Create one in the - menu.\033[0m",
                           mrow);
            }
        }

        fflush(stdout);
        {
            int trows_f = terminal_rows();
            if (trows_f <= 0) trows_f = limit + 4;
            int tcols_f = terminal_cols();
            tui_statusline_hint h[8];
            int nh = 0;
            #define HINT(k, l, p) do { h[nh].key = (k); h[nh].label = (l); h[nh].priority = (p); nh++; } while (0)
            int up = !tree_mode && current_prefix[0];
            HINT("\u2191\u2193", "step", 60);
            HINT("PgDn/PgUp", "page", 40);
            HINT("Enter", "open/select", 90);
            HINT("-", "actions", 80);
            HINT("t", up ? "tree" : (tree_mode ? "flat" : "tree"), 50);
            HINT("Esc/q/BS", up ? "up" : "back", SL_PRIO_KEEP);
            nh = status_line_log_hint(h, nh, 45);  /* the log and its counts (EMAIL-325) */
#undef HINT
            status_line_draw(trows_f, tcols_f, h, nh, "?",
                             display_count > 0 ? cursor + 1 : 0, display_count,
                             fmsg[0] ? fmsg : NULL);
            fmsg[0] = '\0';          /* shown until the next key */
        }

        EmailAction fdeferred = fdefer;
        fdefer = EA_NONE;
        TermKey key = fdeferred ? TERM_KEY_IGNORE : terminal_read_key();
        if (key == TERM_KEY_IGNORE && !fdeferred && terminal_last_printable() == 'q')
            key = TERM_KEY_ESC;      /* q is Esc: back, never quit */
        if (key == TERM_KEY_IGNORE && !fdeferred && terminal_last_printable() == 'j')
            key = TERM_KEY_NEXT_LINE;    /* j and k move (EMAIL-175) */
        if (key == TERM_KEY_IGNORE && !fdeferred && terminal_last_printable() == 'k')
            key = TERM_KEY_PREV_LINE;
        if (key == TERM_KEY_IGNORE && !fdeferred && terminal_last_printable() == 'g')
            key = TERM_KEY_HOME;         /* g and G: first and last (EMAIL-198) */
        if (key == TERM_KEY_IGNORE && !fdeferred && terminal_last_printable() == 'G')
            key = TERM_KEY_END;
        if (!tree_mode && !fdeferred) {
            /* The flat view has no horizontal move: Left goes back like Esc
             * and Right opens like Enter (EMAIL-197) */
            if (key == TERM_KEY_LEFT ||
                (key == TERM_KEY_IGNORE && terminal_last_printable() == 'h'))
                key = TERM_KEY_ESC;
            else if (key == TERM_KEY_RIGHT ||
                     (key == TERM_KEY_IGNORE && terminal_last_printable() == 'l'))
                key = TERM_KEY_ENTER;
        }

        if (tree_mode && !fdeferred && cursor >= VPREFIX && vcount > 0) {
            /* Right and l open a branch, Left and h close it, or go to the
             * parent; the tree widget decides (EMAIL-200).  Enter is not
             * the widget's: it opens the folder. */
            int pc = key == TERM_KEY_IGNORE ? terminal_last_printable() : 0;
            tui_event tev = { 0 };
            tev.type = TUI_EV_KEY;
            if (key == TERM_KEY_RIGHT || pc == 'l')     tev.key = TUI_KEY_RIGHT;
            else if (key == TERM_KEY_LEFT || pc == 'h') tev.key = TUI_KEY_LEFT;
            if (tev.key) {
                ftree.list.selected = cursor - VPREFIX;
                tui_tree_handle(&ftree, &tev);
                cursor = VPREFIX + ftree.list.selected;
                continue;
            }
        }

        switch (key) {
        case TERM_KEY_QUIT:          /* ctrl-c: out at once, no go_up */
            goto folders_int_done;
        case TERM_KEY_ESC:
        case TERM_KEY_BACK:
            if (!tree_mode && current_prefix[0]) {
                /* navigate up one level */
                char *last_sep = strrchr(current_prefix, sep);
                if (last_sep) *last_sep = '\0';
                else          current_prefix[0] = '\0';
                cursor = VPREFIX; wstart = 0;
            } else {
                if (go_up) {
                    *go_up = 1;
                } else {
                    if (current_folder && *current_folder)
                        selected = strdup(current_folder);
                }
                goto folders_int_done;
            }
            break;
        case TERM_KEY_ENTER:
            if (cursor == VP_UNREAD) {
                selected = strdup("__unread__");    goto folders_int_done;
            } else if (cursor == VP_FLAGGED) {
                selected = strdup("__flagged__");   goto folders_int_done;
            } else if (cursor == VP_JUNK) {
                selected = strdup("__junk__");      goto folders_int_done;
            } else if (cursor == VP_PHISHING) {
                selected = strdup("__phishing__");  goto folders_int_done;
            } else if (cursor == VP_ANSWERED) {
                selected = strdup("__answered__");  goto folders_int_done;
            } else if (cursor == VP_FORWARDED) {
                selected = strdup("__forwarded__"); goto folders_int_done;
            } else if (cursor == VP_HDR_FLAGS || cursor == VP_HDR_FOLD) {
                break; /* header row — ignore */
            } else if (tree_mode) {
                if (cursor - VPREFIX < vcount) {
                    selected = strdup(folders[vis[cursor - VPREFIX]]);
                    goto folders_int_done;
                }
            } else if (display_count > VPREFIX) {
                int ri = cursor - VPREFIX;
                int fi = vis[ri];
                if (current_prefix[0] && strcmp(folders[fi], current_prefix) == 0) {
                    /* the folder itself, listed first inside it: open it */
                    selected = strdup(folders[fi]);
                    goto folders_int_done;
                }
                if (folder_has_children(folders, count, folders[fi], sep)) {
                    strncpy(current_prefix, folders[fi], sizeof(current_prefix) - 1);
                    current_prefix[sizeof(current_prefix) - 1] = '\0';
                    cursor = VPREFIX; wstart = 0;
                } else {
                    selected = strdup(folders[fi]);
                    goto folders_int_done;
                }
            }
            break;
        case TERM_KEY_NEXT_LINE:
            if (cursor < display_count - 1) {
                cursor++;
                if (cursor == VP_HDR_FLAGS || cursor == VP_HDR_FOLD) cursor++;
            }
            break;
        case TERM_KEY_PREV_LINE:
            if (cursor > 0) {
                cursor--;
                if (cursor == VP_HDR_FLAGS || cursor == VP_HDR_FOLD) {
                    if (cursor > 0) cursor--;
                }
            }
            break;
        case TERM_KEY_NEXT_PAGE:
            cursor += limit;
            if (cursor >= display_count) cursor = display_count > 0 ? display_count - 1 : 0;
            if (cursor == VP_HDR_FLAGS || cursor == VP_HDR_FOLD) cursor++;
            break;
        case TERM_KEY_PREV_PAGE:
            cursor -= limit;
            if (cursor < 0) cursor = 0;
            if (cursor == VP_HDR_FLAGS || cursor == VP_HDR_FOLD) cursor++;
            break;
        case TERM_KEY_HOME:
            cursor = VP_UNREAD; wstart = 0;
            break;
        case TERM_KEY_END:
            cursor = display_count > 0 ? display_count - 1 : VP_UNREAD;
            break;
        case TERM_KEY_LEFT:
        case TERM_KEY_RIGHT:
        case TERM_KEY_DELETE:
        case TERM_KEY_TAB:
        case TERM_KEY_BROWSE:
        case TERM_KEY_SHIFT_TAB:
        case TERM_KEY_IGNORE: {
            int ch = fdeferred ? 0 : terminal_last_printable();
            EmailAction fact = fdeferred;
            int do_toggle = 0;
            if (ch == '-') {
                /* Creating and deleting a folder are in the menu (EMAIL-129);
                 * deleting names the folder and asks, No being the default. */
                const char *tt[EA_COUNT] = { NULL };
                const char *at = NULL;
                if (cursor >= VPREFIX && cursor - VPREFIX < vcount)
                    at = folders[vis[cursor - VPREFIX]];
                tt[EA_FOLDER_DELETE] = at ? at : "(no folder selected)";
                fact = ekeys_menu(EKV_FOLDERS, tt);
                if (fact == EA_FOLDER_VIEW) { do_toggle = 1; fact = EA_NONE; }
                if (fact == EA_FOLDER_OPEN_ALL || fact == EA_FOLDER_CLOSE_ALL) {
                    /* the tree's own calls; the cursor stays on its folder,
                     * or moves to the nearest visible parent (EMAIL-200) */
                    if (tree_mode && cursor >= VPREFIX && vcount > 0)
                        ftree.list.selected = cursor - VPREFIX;
                    if (fact == EA_FOLDER_OPEN_ALL) tui_tree_open_all(&ftree);
                    else                            tui_tree_close_all(&ftree);
                    if (tree_mode && cursor >= VPREFIX && vcount > 0)
                        cursor = VPREFIX + ftree.list.selected;
                    fact = EA_NONE;
                }
                if (fact == EA_FOLDER_DELETE && !at) {
                    snprintf(fmsg, sizeof(fmsg), "Select a folder to delete");
                    fact = EA_NONE;
                }
                if (fact == EA_FOLDER_CREATE) {
                    fdefer = fact;      /* draw the folders, then ask for the name */
                    fact = EA_NONE;
                }
                if (fact == EA_FOLDER_DELETE) {
                    char dname[512];
                    snprintf(dname, sizeof(dname), "%s", at);
                    if (change_folder(cfg, dname, 0, 1) == 0)
                        snprintf(fmsg, sizeof(fmsg), "Folder %s deleted", dname);
                    else
                        snprintf(fmsg, sizeof(fmsg), "Could not delete %s", dname);
                    goto folders_reload;
                }
            } else if (fact == EA_FOLDER_CREATE) {
                char nname[512] = "";
                if (!tree_mode && current_prefix[0])
                    snprintf(nname, sizeof(nname), "%.500s%c", current_prefix, sep);
                InputLine il;
                input_line_init(&il, nname, sizeof(nname), nname);
                int trw = terminal_rows();
                if (trw <= 0) trw = 24;
                int okn = input_line_run(&il, trw - 2, "New folder name: ");
                if (okn && nname[0]) {
                    if (change_folder(cfg, nname, 1, 1) == 0)
                        snprintf(fmsg, sizeof(fmsg), "Folder %s created", nname);
                    else
                        snprintf(fmsg, sizeof(fmsg), "Could not create %s", nname);
                    goto folders_reload;
                }
            } else if (ch == '/') {
                /* Cross-folder content search */
                static const char *snames[] = {"Subject","From","To","Body"};
                int sscope = 0;
                char sbuf[256] = "";
                int slen = 0;
                int srows = terminal_rows(), scols = terminal_cols();
                if (srows <= 0) srows = 24;
                for (;;) {
                    {
                        /* the prompt's own keys, not the browser's (EMAIL-192);
                         * drawn first, so the cursor ends in the prompt */
                        tui_statusline_hint sh[3] = {
                            { "Enter", "search", 90 },
                            { "Tab", "scope", 70 },
                            { "Esc", "cancel", SL_PRIO_KEEP },
                        };
                        status_line_draw(srows, terminal_cols() > 0 ? terminal_cols() : 80,
                                         sh, 3, NULL, 0, 0, NULL);
                    }
                    printf("\033[%d;1H\033[K  Search [%s]: %s_",
                           srows - 1, snames[sscope], sbuf);
                    fflush(stdout);
                    TermKey ikey = terminal_read_key();
                    if (ikey == TERM_KEY_QUIT)          /* ctrl-c quits at once (EMAIL-191) */
                        goto folders_int_done;
                    if (ikey == TERM_KEY_ESC) break;
                    if (ikey == TERM_KEY_ENTER) {
                        if (sbuf[0]) {
                            char sfolder[512];
                            const char *rn = fb_row_name(cursor, tree_mode, folders, count,
                                                         vis, vcount);
                            snprintf(g_fb_row, sizeof g_fb_row, "%s", rn ? rn : "");
                            snprintf(sfolder, sizeof(sfolder),
                                     "__search__:%d:%s", sscope, sbuf);
                            selected = strdup(sfolder);
                            goto folders_int_done;
                        }
                        break;
                    }
                    if (ikey == TERM_KEY_TAB) {
                        sscope = (sscope + 1) % 4;
                    } else if (ikey == TERM_KEY_BACK) {
                        /* Remove last UTF-8 character */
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
                (void)scols;
            } else if (ch == 't') {
                do_toggle = 1;
            } else if (ch == 'c') {
                /* the row is carried along, so the browser comes back on it */
                const char *rn = fb_row_name(cursor, tree_mode, folders, count, vis, vcount);
                char cbuf[560];
                snprintf(cbuf, sizeof cbuf, "__compose__:%s", rn ? rn : "");
                selected = strdup(cbuf);
                goto folders_int_done;
            } else if (ch == '?') {
                ekeys_help(EKV_FOLDERS, "Folder browser shortcuts");
            } else if (ch == 'L') {
                notice_log_view_run();             /* the log (EMAIL-325) */
            }
            if (do_toggle) {
                tree_mode = !tree_mode;
                app_settings_set_folder_view_mode(tree_mode);
                cursor = VPREFIX; wstart = 0;
                if (!tree_mode) current_prefix[0] = '\0';
            }
            break;
        }
        }
        continue;

    folders_reload: {
        /* A folder was created or deleted: read the list again (the cache
         * was refreshed by the change) and the counters of every folder.
         * The tree keeps its open branches by folder name; the old rows
         * stay valid until it has the new ones. */
        int ncount = 0;
        char nsep = sep;
        char **nfolders = fetch_folder_list_ex(cfg, &ncount, &nsep, &read_ok);
        if (!read_ok) {
            free(nfolders);
            free(statuses);
            free(vis);
            free(trows);
            tui_tree_free(&ftree);
            for (int i = 0; i < count; i++) free(folders[i]);
            free(folders);
            if (go_up) *go_up = -1;
            return NULL;
        }
        sort_folders(nfolders, ncount, nsep);
        tui_treerow *ntrows = fb_make_rows(nfolders, ncount, nsep);
        int *nvis = malloc((size_t)(ncount > 0 ? ncount : 1) * sizeof(int));
        if (!ntrows || !nvis || tui_tree_set_rows(&ftree, ntrows, ncount) != 0) {
            free(ntrows);
            free(nvis);
            for (int i = 0; i < ncount; i++) free(nfolders[i]);
            free(nfolders);
            free(statuses);
            free(vis);
            free(trows);
            tui_tree_free(&ftree);
            for (int i = 0; i < count; i++) free(folders[i]);
            free(folders);
            return NULL;
        }
        free(statuses);
        free(vis);
        free(trows);
        for (int i = 0; i < count; i++) free(folders[i]);
        free(folders);
        folders = nfolders;
        count = ncount;
        sep = nsep;
        trows = ntrows;
        vis = nvis;
        statuses = fetch_all_folder_statuses(cfg, folders, count);
    }
    }
folders_int_done:
    fb_open_save(&ftree, folders, count, fb_acct);
    tui_tree_free(&ftree);
    free(trows);
    free(statuses);
    free(vis);
    for (int i = 0; i < count; i++) free(folders[i]);
    free(folders);
    return selected;
}
