/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-24 */
/* Entry point of email-tui: the full-screen interactive client. */
/**
 * @file main_tui.c
 * @brief Entry point for email-tui — interactive full-screen TUI email client.
 *
 * email-tui is the interactive client binary.  It presents a full-screen
 * cursor-driven account/folder/message navigator and supports composing,
 * replying to, and sending messages directly from the TUI.
 *
 * It does NOT support subcommands or batch/scriptable mode.
 * For scripting use email-cli; for syncing use email-sync.
 */

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <locale.h>
#include <signal.h>
#include <dirent.h>
#include <sys/stat.h>
#include "config_store.h"
#include "setup_wizard.h"
#include "gmail_login.h"
#include "email_service.h"
#include "help_gmail.h"
#include "platform/terminal.h"
#include "platform/path.h"
#include "raii.h"
#include "logger.h"
#include "local_store.h"
#include "fs_util.h"
#include "mime_util.h"
#include "html_render.h"
#include "mail_account.h"
#include "input_line.h"
#include "tui_frame.h"
#include "key_table.h"
#include "status_line.h"
#include "body_editor.h"
#include "compose_draft.h"
#include "mail_rules.h"
#include "rules_tui.h"

/* Number of non-data lines printed around the message table */
#define LIST_HEADER_LINES 5

static int detect_page_size(void) {
    int rows = terminal_rows();
    if (rows > LIST_HEADER_LINES + 2)
        return rows - LIST_HEADER_LINES;
    return 20; /* safe fallback */
}

/* ── Help ────────────────────────────────────────────────────────────── */

static void help(void) {
    printf(
        "Usage: email-tui\n"
        "\n"
        "Full-screen interactive email client.\n"
        "\n"
        "  Starts with an account selector.  Use arrow keys to navigate,\n"
        "  Enter to open an account, Backspace to go back, ESC/q to quit.\n"
        "\n"
        "  Inside a message list:\n"
        "    c         Compose a new message\n"
        "    r         Reply to the selected message\n"
        "    l         Open rules editor\n"
        "    U         Refresh after sync\n"
        "    Backspace Open the folder browser\n"
        "    ESC/q     Quit\n"
        "\n"
        "Embedding:\n"
        "  email-tui embed show <uid> --account <address> [--folder <name>] [--json]\n"
        "              Start in the message view of one message and end with it\n"
        "  email-tui embed reply <uid> [--all] --account <address> [--folder <name>] [--json]\n"
        "  email-tui embed compose --account <address> [--to <addr>] [--subject <text>]\n"
        "              [--body-file <file>] [--json]\n"
        "              Start in one view of the program and end with it\n"
        "              (see 'email-tui embed --help')\n"
        "\n"
        "Options:\n"
        "  --debug      Write a protocol traffic log\n"
        "  --help, -h   Show this help message\n"
        "\n"
        "For batch/scriptable operations use email-cli.\n"
        "For background sync use email-sync (incl. 'email-sync cron setup').\n"
    );
}

/* ── Pre-compose dialog ──────────────────────────────────────────────── */

#define CD_MAX_CONTACTS   512
#define CD_MAX_MATCH        5
/* Minimum token length that opens the contact autocomplete dropdown
 * (docs/spec/compose-dialog.md: "Typing >= 2 characters ... opens the
 * autocomplete dropdown"; a single character would match almost everything). */
#define CD_AC_MIN_CHARS     2
#define CD_NFIELDS          5
#define CD_FIELD_TO         0
#define CD_FIELD_CC         1
#define CD_FIELD_BCC        2
#define CD_FIELD_SUBJ       3
#define CD_FIELD_ATTACH     4
#define CD_FIELD_BUFSZ    512
#define CD_MAX_ATTACH       8
#define CD_ATTACH_PATH_SZ 4096
#define CD_MAX_FILE_MATCH   8

typedef struct { char addr[256]; char name[128]; } CDContact;
typedef struct {
    char to[CD_FIELD_BUFSZ];
    char cc[CD_FIELD_BUFSZ];
    char bcc[CD_FIELD_BUFSZ];
    char subj[CD_FIELD_BUFSZ];
    char attach_paths[CD_MAX_ATTACH][CD_ATTACH_PATH_SZ];
    int  attach_count;
} CDResult;

typedef struct {
    char paths[CD_MAX_ATTACH][CD_ATTACH_PATH_SZ];
    int  count;
    char matches[CD_MAX_FILE_MATCH][CD_ATTACH_PATH_SZ];
    int  match_count;
    char error[256];
} CDAttachState;

/** List filesystem entries matching a typed path prefix for Attach tab-completion.
 *  If path_so_far ends with '/', list all entries in that directory.
 *  Otherwise splits at last '/' to get dir + prefix and lists matching entries.
 *  Returns number of matches (up to max_matches). */
static int cd_files_match(const char *path_so_far,
                           char matches[CD_MAX_FILE_MATCH][CD_ATTACH_PATH_SZ],
                           int max_matches)
{
    if (!path_so_far || !path_so_far[0] || max_matches <= 0) return 0;
    char dir[CD_ATTACH_PATH_SZ];
    char prefix[CD_ATTACH_PATH_SZ];
    const char *last_slash = strrchr(path_so_far, '/');
    if (last_slash) {
        size_t dir_len = (size_t)(last_slash - path_so_far) + 1;
        if (dir_len >= CD_ATTACH_PATH_SZ) return 0;
        memcpy(dir, path_so_far, dir_len);
        dir[dir_len] = '\0';
        strncpy(prefix, last_slash + 1, CD_ATTACH_PATH_SZ - 1);
        prefix[CD_ATTACH_PATH_SZ - 1] = '\0';
    } else {
        strncpy(dir, "./", CD_ATTACH_PATH_SZ - 1);
        strncpy(prefix, path_so_far, CD_ATTACH_PATH_SZ - 1);
        prefix[CD_ATTACH_PATH_SZ - 1] = '\0';
    }
    DIR *d = opendir(dir);
    if (!d) return 0;
    int found = 0;
    size_t prefix_len = strlen(prefix);
    struct dirent *de;
    while ((de = readdir(d)) != NULL && found < max_matches) {
        if (de->d_name[0] == '.') continue;
        if (prefix_len > 0 && strncmp(de->d_name, prefix, prefix_len) != 0) continue;
        size_t dlen = strlen(dir);
        size_t nlen = strlen(de->d_name);
        if (dlen + nlen >= CD_ATTACH_PATH_SZ) continue;
        memcpy(matches[found], dir, dlen);
        memcpy(matches[found] + dlen, de->d_name, nlen + 1);
        found++;
    }
    closedir(d);
    return found;
}

/** Load contacts from accounts/<user>/contacts.tsv into pre-allocated array.
 *  Format per line: address\tdisplay_name\tfrequency
 *  Returns number of contacts loaded (0 on error or empty file). */
static int cd_contacts_load(const Config *cfg, CDContact *contacts, int maxn) {
    if (!cfg || !cfg->user || !contacts || maxn <= 0) return 0;
    const char *data_base = platform_data_dir();
    if (!data_base) return 0;
    char path[1024];
    snprintf(path, sizeof(path), "%s/email-cli/accounts/%s/contacts.tsv",
             data_base, cfg->user);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int count = 0;
    char line[512];
    while (count < maxn && fgets(line, sizeof(line), f)) {
        /* strip trailing newline */
        size_t ll = strlen(line);
        while (ll > 0 && (line[ll-1] == '\n' || line[ll-1] == '\r'))
            line[--ll] = '\0';
        if (!ll) continue;
        /* parse: addr\tname\tfreq  (name and freq are optional) */
        char *tab1 = strchr(line, '\t');
        if (!tab1) {
            int alen0 = (int)strlen(line);
            if (alen0 >= (int)sizeof(contacts[count].addr))
                alen0 = (int)sizeof(contacts[count].addr) - 1;
            memcpy(contacts[count].addr, line, (size_t)alen0);
            contacts[count].addr[alen0] = '\0';
            contacts[count].name[0] = '\0';
        } else {
            int alen = (int)(tab1 - line);
            if (alen >= (int)sizeof(contacts[count].addr))
                alen = (int)sizeof(contacts[count].addr) - 1;
            memcpy(contacts[count].addr, line, (size_t)alen);
            contacts[count].addr[alen] = '\0';
            char *tab2 = strchr(tab1+1, '\t');
            int nlen;
            if (tab2)
                nlen = (int)(tab2 - (tab1+1));
            else
                nlen = (int)strlen(tab1+1);
            if (nlen >= (int)sizeof(contacts[count].name))
                nlen = (int)sizeof(contacts[count].name) - 1;
            memcpy(contacts[count].name, tab1+1, (size_t)nlen);
            contacts[count].name[nlen] = '\0';
        }
        if (contacts[count].addr[0]) count++;
    }
    fclose(f);
    return count;
}

/** Returns 1 if the account's contacts.tsv exists (even when empty). */
static int cd_contacts_file_exists(const Config *cfg) {
    if (!cfg || !cfg->user) return 0;
    const char *data_base = platform_data_dir();
    if (!data_base) return 0;
    char path[1024];
    snprintf(path, sizeof(path), "%s/email-cli/accounts/%s/contacts.tsv",
             data_base, cfg->user);
    struct stat st;
    return stat(path, &st) == 0;
}

/** Case-insensitive substring match against addr and name.
 *  Fills indices[] with up to max matching indices; returns count. */
static int cd_contacts_match(const CDContact *contacts, int ncontacts,
                              const char *query,
                              int *indices, int max) {
    if (!query || !query[0] || ncontacts <= 0 || max <= 0) return 0;
    int found = 0;
    for (int i = 0; i < ncontacts && found < max; i++) {
        if (strcasestr(contacts[i].addr, query) ||
            (contacts[i].name[0] && strcasestr(contacts[i].name, query))) {
            indices[found++] = i;
        }
    }
    return found;
}

/** Extract the current token (text after last ',' or ';') from buf[0..cur).
 *  Strips leading spaces. Writes into tok[toksz]. */
static void cd_current_token(const char *buf, int cur, char *tok, int toksz) {
    if (toksz <= 0) return;
    tok[0] = '\0';
    if (cur <= 0) return;
    /* find last separator */
    int sep = -1;
    for (int i = cur - 1; i >= 0; i--) {
        if (buf[i] == ',' || buf[i] == ';') { sep = i; break; }
    }
    const char *start = buf + sep + 1;
    /* skip leading spaces */
    while (*start == ' ') start++;
    int len = (int)(buf + cur - start);
    if (len <= 0) { tok[0] = '\0'; return; }
    if (len >= toksz) len = toksz - 1;
    memcpy(tok, start, (size_t)len);
    tok[len] = '\0';
}

/* The directory a typed attachment path names: up to its last '/', so the
 * file chooser opens where the user already is (EMAIL-291).  "" when none. */
static void cd_browse_start(const char *typed, char *dir, size_t sz) {
    dir[0] = '\0';
    const char *sl = strrchr(typed, '/');
    if (!sl) return;
    size_t n = (size_t)(sl - typed) + 1;
    if (n >= sz) return;
    memcpy(dir, typed, n);
    dir[n] = '\0';
}

/** Replace the current token in buf with addr; update *cur.
 *  buf is CD_FIELD_BUFSZ bytes. */
static void cd_complete(char *buf, int *cur, const char *addr) {
    /* find start of current token */
    int sep = -1;
    for (int i = *cur - 1; i >= 0; i--) {
        if (buf[i] == ',' || buf[i] == ';') { sep = i; break; }
    }
    /* token starts at sep+1, skip spaces */
    int tok_start = sep + 1;
    while (tok_start < *cur && buf[tok_start] == ' ') tok_start++;

    int addr_len = (int)strlen(addr);
    int rest_len = (int)strlen(buf + *cur);
    /* new buffer: buf[0..tok_start) + addr + buf[*cur..] */
    int new_len = tok_start + addr_len + rest_len;
    if (new_len >= CD_FIELD_BUFSZ - 1) {
        addr_len = CD_FIELD_BUFSZ - 1 - tok_start - rest_len;
        if (addr_len < 0) addr_len = 0;
        new_len = CD_FIELD_BUFSZ - 1;
    }
    /* shift the rest */
    memmove(buf + tok_start + addr_len, buf + *cur, (size_t)(rest_len + 1));
    memcpy(buf + tok_start, addr, (size_t)addr_len);
    buf[new_len] = '\0';
    *cur = tok_start + addr_len;
}

/* The bottom status line of a screen of this program (EMAIL-111): the hints
 * that fit the width, in reverse video on the last row, a message in their
 * place when there is one.  The same widget as the lists' status line. */
static void screen_bar(const tui_statusline_hint *h, int nh, const char *help_key,
                       const char *msg) {
    int trows = terminal_rows(), tcols = terminal_cols();
    if (trows <= 0) trows = 24;
    if (tcols <= 0) tcols = 80;
    fflush(stdout);
    status_line_draw(trows, tcols, h, nh, help_key, 0, 0, msg);
}

/* The drop-down lists of the dialog are libtuikit tables drawn as an overlay
 * (EMAIL-110): contacts as address and name, files as the file name. */
typedef struct {
    const CDContact *contacts;
    const int       *match_idx;
    char (*files)[CD_ATTACH_PATH_SZ];
} CDDropdown;

static void cd_dd_cell(void *ctx, int index, int col, tui_table_cell *c) {
    const CDDropdown *dd = ctx;
    if (dd->contacts) {
        const CDContact *ct = &dd->contacts[dd->match_idx[index]];
        tui_table_cell_put(c, col == 0 ? ct->addr : ct->name,
                           col == 0 ? TUI_STYLE_ACCENT : TUI_STYLE_DEFAULT);
    } else {
        const char *fname = strrchr(dd->files[index], '/');
        fname = fname ? fname + 1 : dd->files[index];
        tui_table_cell_put(c, fname, TUI_STYLE_ACCENT);
    }
}

/** Draw the drop-down of @p n rows with row @p sel selected, from terminal row
 *  @p row and column @p col (1-based). */
static void cd_draw_dropdown(const CDDropdown *dd, int n, int sel, int row, int col, int tcols) {
    static const tui_table_col contact_cols[2] = {
        { NULL, 40, 0, TUI_ALIGN_LEFT, 0, 0, 0 },
        { NULL, 10, 1, TUI_ALIGN_LEFT, 0, 0, 0 },
    };
    static const tui_table_col file_cols[1] = {
        { NULL, 10, 1, TUI_ALIGN_LEFT, 0, 0, 0 },
    };
    tui_table_model model = { NULL, cd_dd_cell, (void *)dd };
    tui_table t;
    if (dd->contacts) tui_table_init(&t, contact_cols, 2, &model);
    else              tui_table_init(&t, file_cols, 1, &model);
    tui_table_set_count(&t, n);
    tui_table_select(&t, sel);
    if (!dd->contacts) t.lv.selected = -1;     /* files: Tab picks, no row is selected */
    int w = tcols - (col - 1);
    if (w < 10) w = 10;
    tui_frame_overlay_rows(&t, row, col, n, w);
    tui_table_free(&t);
}

/** Render the dialog to the terminal. Returns 1-based row of active field. */
static int cd_render(const char *title,
                     char bufs[CD_NFIELDS][CD_FIELD_BUFSZ],
                     int cursors[CD_NFIELDS],
                     int active,
                     const CDContact *contacts,
                     const int *match_idx,
                     int match_count,
                     const CDAttachState *attach,
                     int match_sel,
                     const char *dlg_error) {
    int tcols = terminal_cols();
    if (tcols < 20) tcols = 80;

    char title_line[256];
    snprintf(title_line, sizeof(title_line), "  %s", title);
    tui_frame_print_bar(1, title_line, tcols);

    printf("\033[2;1H\033[K");

    int row = 3;
    int active_row = 3;
    int dd_row = 0, dd_n = 0, dd_files = 0;    /* the drop-down, drawn last */

    static const char *labels[CD_NFIELDS] = {
        "To:      ",
        "Cc:      ",
        "Bcc:     ",
        "Subject: ",
        "Attach:  "
    };

    for (int f = 0; f < CD_NFIELDS; f++) {
        printf("\033[%d;1H\033[K", row);
        if (f == active) {
            printf("\033[1m");
            active_row = row;
        } else {
            printf("\033[2m");
        }
        printf("  %s  ", labels[f]);
        printf("\033[0m");

        const char *val = bufs[f];
        int val_len = (int)strlen(val);
        int avail = tcols - 13;
        if (avail < 1) avail = 1;

        int disp_start = 0;
        if (cursors[f] > avail - 1)
            disp_start = cursors[f] - (avail - 1);

        int print_len = val_len - disp_start;
        if (print_len > avail) print_len = avail;
        if (print_len > 0)
            fwrite(val + disp_start, 1, (size_t)print_len, stdout);
        row++;

        if (f == active && f < CD_FIELD_SUBJ && match_count > 0) {
            /* Contact autocomplete dropdown: the rows are cleared here and
             * drawn as a table overlay at the end */
            dd_row = row;
            dd_n   = match_count;
            for (int m = 0; m < match_count; m++) {
                printf("\033[%d;1H\033[K", row);
                row++;
            }
        } else if (f == active && f == CD_FIELD_ATTACH && attach && attach->match_count > 0) {
            /* File browser dropdown */
            dd_row   = row;
            dd_n     = attach->match_count;
            dd_files = 1;
            for (int m = 0; m < attach->match_count; m++) {
                printf("\033[%d;1H\033[K", row);
                row++;
            }
        }
    }

    /* List of already-added attachments */
    if (attach && attach->count > 0) {
        printf("\033[%d;1H\033[K", row);
        printf("  \033[2mAdded:\033[0m");
        row++;
        for (int i = 0; i < attach->count; i++) {
            const char *fname = strrchr(attach->paths[i], '/');
            fname = fname ? fname + 1 : attach->paths[i];
            printf("\033[%d;1H\033[K", row);
            printf("    \033[32m[%d] %s\033[0m", i + 1, fname);
            row++;
        }
    }

    /* Dialog-level inline error (empty To, no-subject prompt, …) */
    if (dlg_error && dlg_error[0]) {
        printf("\033[%d;1H\033[K", row);
        printf("  \033[31m%s\033[0m", dlg_error);
        row++;
    }

    /* Inline error message */
    if (attach && attach->error[0]) {
        printf("\033[%d;1H\033[K", row);
        printf("  \033[31m%s\033[0m", attach->error);
        row++;
    }

    printf("\033[%d;1H\033[K", row);
    row++;

    printf("\033[%d;1H\033[K", row);
    row++;

    printf("\033[%d;1H\033[J", row);
    fflush(stdout);
    if (active == CD_FIELD_ATTACH) {
        static const tui_statusline_hint h[] = {
            { "Tab", "complete", SL_PRIO_HIGH },
            { "^O", "browse", SL_PRIO_HIGH },
            { "Shift-Tab", "prev", SL_PRIO_LOW },
            { "Enter", "add", SL_PRIO_KEEP },
            { "d", "remove last", SL_PRIO_MID },
            { "Enter (empty)", "ok", SL_PRIO_LOW },
            { "Esc", "cancel", SL_PRIO_KEEP },
        };
        screen_bar(h, 6, NULL, NULL);
    } else {
        static const tui_statusline_hint h[] = {
            { "Tab", "next", SL_PRIO_HIGH },
            { "Shift-Tab", "prev", SL_PRIO_LOW },
            { ";", "add addr", SL_PRIO_MID },
            { "Enter", "ok", SL_PRIO_KEEP },
            { "Esc", "cancel", SL_PRIO_KEEP },
        };
        screen_bar(h, 5, NULL, NULL);
    }
    if (dd_n > 0) {
        CDDropdown dd = { dd_files ? NULL : contacts, match_idx,
                          dd_files ? (char (*)[CD_ATTACH_PATH_SZ])attach->matches : NULL };
        cd_draw_dropdown(&dd, dd_n, dd_files ? 0 : match_sel, dd_row, 13, tcols);
    }
    return active_row;
}

/** 1 when the compose dialog holds anything Esc would throw away. */
static int cd_has_text(char bufs[CD_NFIELDS][CD_FIELD_BUFSZ], int attach_count) {
    if (attach_count > 0) return 1;
    for (int f = 0; f < CD_NFIELDS; f++)
        if (bufs[f][0]) return 1;
    return 0;
}

/** Asks "Discard what was typed?" over the dialog; No is the default (EMAIL-175). */
static int cd_confirm_discard(void) {
    tui_dialog d;
    if (tui_dialog_confirm(&d, "Discard", "Discard what was typed?", 0) != 0) return 1;
    tui_frame_run_dialog(&d);
    int yes = d.state == TUI_DIALOG_OK && d.answer == 1;
    tui_dialog_free(&d);
    return yes;
}

/** Pre-compose dialog: collect To, Cc, Bcc, Subject, and optional Attach paths.
 *  Returns 1 if confirmed, 0 if cancelled (ESC).
 *  out->attach_paths/attach_count on entry are used to pre-populate the attach list. */
static int compose_dialog(const Config *cfg,
                           const char *title,
                           const char *prefill_to,
                           const char *prefill_cc,
                           const char *prefill_subject,
                           CDResult *out) {
    printf("\033[2J\033[H");
    fflush(stdout);

    CDContact *contacts = calloc((size_t)CD_MAX_CONTACTS, sizeof(CDContact));
    if (!contacts) return 0;
    int ncontacts = cd_contacts_load(cfg, contacts, CD_MAX_CONTACTS);
    if (ncontacts == 0 && cfg && cfg->user && !cd_contacts_file_exists(cfg)) {
        /* No contacts cache yet — build it once from the cached headers so the
         * very first compose already offers autocomplete.  Keyed on the file's
         * existence, not on the entry count: an account with no cached headers
         * yields an empty file, and re-scanning on every open would be slow. */
        local_contacts_rebuild();
        ncontacts = cd_contacts_load(cfg, contacts, CD_MAX_CONTACTS);
    }

    char bufs[CD_NFIELDS][CD_FIELD_BUFSZ];
    memset(bufs, 0, sizeof(bufs));
    if (prefill_to      && prefill_to[0])      strncpy(bufs[CD_FIELD_TO],   prefill_to,      CD_FIELD_BUFSZ - 1);
    if (prefill_cc      && prefill_cc[0])      strncpy(bufs[CD_FIELD_CC],   prefill_cc,      CD_FIELD_BUFSZ - 1);
    if (prefill_subject && prefill_subject[0]) strncpy(bufs[CD_FIELD_SUBJ], prefill_subject, CD_FIELD_BUFSZ - 1);

    int cursors[CD_NFIELDS];
    for (int i = 0; i < CD_NFIELDS; i++)
        cursors[i] = (int)strlen(bufs[i]);

    int active = (prefill_to && prefill_to[0]) ? CD_FIELD_CC : CD_FIELD_TO;

    /* Attachment state — pre-populate from out if caller passed existing attachments */
    CDAttachState attach_state;
    memset(&attach_state, 0, sizeof(attach_state));
    if (out && out->attach_count > 0 && out->attach_count <= CD_MAX_ATTACH) {
        memcpy(attach_state.paths, out->attach_paths, sizeof(attach_state.paths));
        attach_state.count = out->attach_count;
    }

    int result = 0;

    {
        RAII_TERM_RAW TermRawState *raw = terminal_raw_enter();
        if (!raw) { free(contacts); return 0; }

        int match_idx[CD_MAX_MATCH];
        int match_count = 0;
        int match_sel   = 0;   /* highlighted dropdown row */
        int dd_hidden   = 0;   /* Esc dismissed the dropdown for this token */
        char dlg_error[256] = "";

        for (;;) {
            /* Autocomplete: contacts for address fields, files for Attach */
            match_count = 0;
            attach_state.match_count = 0;
            if (active < CD_FIELD_SUBJ && !dd_hidden) {
                char tok[256];
                cd_current_token(bufs[active], cursors[active], tok, sizeof(tok));
                if (strlen(tok) >= CD_AC_MIN_CHARS)
                    match_count = cd_contacts_match(contacts, ncontacts, tok,
                                                    match_idx, CD_MAX_MATCH);
            }
            else if (active == CD_FIELD_ATTACH && bufs[CD_FIELD_ATTACH][0]) {
                attach_state.match_count = cd_files_match(bufs[CD_FIELD_ATTACH],
                                                           attach_state.matches,
                                                           CD_MAX_FILE_MATCH);
            }
            if (match_sel >= match_count) match_sel = 0;

            int active_row = cd_render(title, bufs, cursors, active,
                                       contacts, match_idx, match_count,
                                       &attach_state, match_sel, dlg_error);

            int tcols = terminal_cols();
            if (tcols < 20) tcols = 80;
            int avail = tcols - 13;
            if (avail < 1) avail = 1;
            int disp_start = 0;
            if (cursors[active] > avail - 1)
                disp_start = cursors[active] - (avail - 1);
            int cursor_col = 13 + (cursors[active] - disp_start) + 1;
            printf("\033[%d;%dH", active_row, cursor_col);
            fflush(stdout);

            TermKey key = terminal_read_key();

            if (key == TERM_KEY_ESC || key == TERM_KEY_QUIT) {
                if (match_count > 0) {
                    dd_hidden = 1;      /* dismiss dropdown, keep typed text */
                    continue;
                }
                /* Esc asks before it throws typed text away (EMAIL-175);
                 * ctrl-c leaves at once. */
                if (key == TERM_KEY_ESC && cd_has_text(bufs, attach_state.count) &&
                    !cd_confirm_discard())
                    continue;
                result = 0;
                goto dialog_done;
            }

            if (key == TERM_KEY_ENTER) {
                if (match_count > 0 && active < CD_FIELD_SUBJ) {
                    /* Dropdown open: commit the highlighted address instead of
                     * confirming the dialog. */
                    cd_complete(bufs[active], &cursors[active],
                                contacts[match_idx[match_sel]].addr);
                    dd_hidden = 1;
                    match_sel = 0;
                    continue;
                }
                if (active == CD_FIELD_ATTACH) {
                    if (bufs[CD_FIELD_ATTACH][0]) {
                        /* Validate and add the typed path */
                        struct stat st;
                        if (stat(bufs[CD_FIELD_ATTACH], &st) != 0) {
                            snprintf(attach_state.error, sizeof(attach_state.error),
                                     "File not found: %.200s", bufs[CD_FIELD_ATTACH]);
                        } else if (!S_ISREG(st.st_mode)) {
                            snprintf(attach_state.error, sizeof(attach_state.error),
                                     "Not a file: %.220s", bufs[CD_FIELD_ATTACH]);
                        } else if (attach_state.count >= CD_MAX_ATTACH) {
                            snprintf(attach_state.error, sizeof(attach_state.error),
                                     "Max attachments (%d) reached", CD_MAX_ATTACH);
                        } else {
                            strncpy(attach_state.paths[attach_state.count],
                                    bufs[CD_FIELD_ATTACH], CD_ATTACH_PATH_SZ - 1);
                            attach_state.count++;
                            bufs[CD_FIELD_ATTACH][0] = '\0';
                            cursors[CD_FIELD_ATTACH] = 0;
                            attach_state.match_count = 0;
                            attach_state.error[0] = '\0';
                        }
                    } else {
                        /* Empty Attach field + Enter → confirm dialog */
                        goto confirm_dialog;
                    }
                } else {
                    goto confirm_dialog;
                }
                continue;
            }

            if (key == TERM_KEY_BROWSE && active == CD_FIELD_ATTACH) {
                /* The file chooser (EMAIL-291): the typed path starts it. */
                char chosen[CD_FIELD_BUFSZ], from[CD_FIELD_BUFSZ];
                cd_browse_start(bufs[CD_FIELD_ATTACH], from, sizeof(from));
                if (tui_frame_run_filechooser("Attach file", TUI_FC_OPEN,
                                              from[0] ? from : NULL, NULL,
                                              chosen, sizeof(chosen)) == 0) {
                    snprintf(bufs[CD_FIELD_ATTACH], CD_FIELD_BUFSZ, "%s", chosen);
                    cursors[CD_FIELD_ATTACH] = (int)strlen(bufs[CD_FIELD_ATTACH]);
                    attach_state.error[0] = '\0';
                }
                dd_hidden = 0;
                printf("\033[2J");
                continue;
            }

            if (key == TERM_KEY_TAB) {
                if (match_count > 0 && active < CD_FIELD_SUBJ) {
                    cd_complete(bufs[active], &cursors[active],
                                contacts[match_idx[match_sel]].addr);
                    dd_hidden = 1;
                    match_sel = 0;
                } else if (active == CD_FIELD_ATTACH && attach_state.match_count > 0) {
                    size_t _ml = strlen(attach_state.matches[0]);
                    if (_ml >= CD_FIELD_BUFSZ) _ml = CD_FIELD_BUFSZ - 1;
                    memcpy(bufs[CD_FIELD_ATTACH], attach_state.matches[0], _ml);
                    bufs[CD_FIELD_ATTACH][_ml] = '\0';
                    /* A directory ends in '/', so that Tab goes on into it (EMAIL-150). */
                    struct stat _dst;
                    if (_ml + 1 < CD_FIELD_BUFSZ && stat(bufs[CD_FIELD_ATTACH], &_dst) == 0 &&
                        S_ISDIR(_dst.st_mode)) {
                        bufs[CD_FIELD_ATTACH][_ml] = '/';
                        bufs[CD_FIELD_ATTACH][_ml + 1] = '\0';
                    }
                    cursors[CD_FIELD_ATTACH] = (int)strlen(bufs[CD_FIELD_ATTACH]);
                    attach_state.error[0] = '\0';
                } else {
                    active = (active + 1) % CD_NFIELDS;
                }
                continue;
            }

            if (key == TERM_KEY_NEXT_LINE && match_count > 0) {
                if (match_sel < match_count - 1) match_sel++;
                continue;
            }

            if (key == TERM_KEY_PREV_LINE && match_count > 0) {
                if (match_sel > 0) match_sel--;
                continue;
            }

            if (key == TERM_KEY_SHIFT_TAB) {
                active = (active - 1 + CD_NFIELDS) % CD_NFIELDS;
                continue;
            }

            if (key == TERM_KEY_BACK) {
                dd_hidden = 0;
                if (active < CD_FIELD_SUBJ && cursors[active] > 0) {
                    /* If the caret sits right after a separator the current
                     * token is empty — drop the whole preceding address. */
                    char tok[256];
                    cd_current_token(bufs[active], cursors[active], tok, sizeof(tok));
                    if (!tok[0]) {
                        int i = cursors[active] - 1;
                        while (i >= 0 && (bufs[active][i] == ' ' ||
                                          bufs[active][i] == ';' ||
                                          bufs[active][i] == ',')) i--;
                        while (i >= 0 && bufs[active][i] != ';' &&
                                         bufs[active][i] != ',') i--;
                        i++;                        /* first byte of that address */
                        while (bufs[active][i] == ' ') i++;
                        int rest = (int)strlen(bufs[active]) - cursors[active];
                        memmove(bufs[active] + i, bufs[active] + cursors[active],
                                (size_t)(rest + 1));
                        cursors[active] = i;
                        continue;
                    }
                }
                if (cursors[active] > 0) {
                    int i = cursors[active] - 1;
                    while (i > 0 && ((unsigned char)bufs[active][i] & 0xC0) == 0x80)
                        i--;
                    int rest = (int)strlen(bufs[active]) - cursors[active];
                    memmove(bufs[active] + i, bufs[active] + cursors[active],
                            (size_t)(rest + 1));
                    cursors[active] = i;
                    if (active == CD_FIELD_ATTACH) attach_state.error[0] = '\0';
                }
                continue;
            }

            if (key == TERM_KEY_DELETE) {
                int len = (int)strlen(bufs[active]);
                if (cursors[active] < len) {
                    int i = cursors[active] + 1;
                    while (i < len && ((unsigned char)bufs[active][i] & 0xC0) == 0x80)
                        i++;
                    memmove(bufs[active] + cursors[active],
                            bufs[active] + i,
                            (size_t)(len - i + 1));
                }
                continue;
            }

            if (key == TERM_KEY_LEFT) {
                if (cursors[active] > 0) {
                    cursors[active]--;
                    while (cursors[active] > 0 &&
                           ((unsigned char)bufs[active][cursors[active]] & 0xC0) == 0x80)
                        cursors[active]--;
                }
                continue;
            }

            if (key == TERM_KEY_RIGHT) {
                int len = (int)strlen(bufs[active]);
                if (cursors[active] < len) {
                    cursors[active]++;
                    while (cursors[active] < len &&
                           ((unsigned char)bufs[active][cursors[active]] & 0xC0) == 0x80)
                        cursors[active]++;
                }
                continue;
            }

            if (key == TERM_KEY_HOME) { cursors[active] = 0; continue; }
            if (key == TERM_KEY_END)  { cursors[active] = (int)strlen(bufs[active]); continue; }

            if (0) {
confirm_dialog:
                /* Empty-To guard: inline error, focus stays on To. */
                if (!bufs[CD_FIELD_TO][0]) {
                    snprintf(dlg_error, sizeof(dlg_error),
                             "To: is empty \xe2\x80\x94 enter at least one recipient.");
                    active = CD_FIELD_TO;
                    continue;
                }
                /* No-subject warning: 'y' or Enter proceeds, anything else
                 * returns focus to the Subject field. */
                if (!bufs[CD_FIELD_SUBJ][0]) {
                    snprintf(dlg_error, sizeof(dlg_error),
                             "Subject is empty \xe2\x80\x94 send anyway? (y/n)");
                    cd_render(title, bufs, cursors, active, contacts,
                              match_idx, 0, &attach_state, 0, dlg_error);
                    TermKey ck = terminal_read_key();
                    int cch = (ck == TERM_KEY_IGNORE) ? terminal_last_printable() : 0;
                    dlg_error[0] = '\0';
                    if (!(cch == 'y' || cch == 'Y' || ck == TERM_KEY_ENTER)) {
                        active = CD_FIELD_SUBJ;
                        continue;
                    }
                }
                result = 1;
                goto dialog_done;
            }

            if (key == TERM_KEY_IGNORE) {
                int ch = terminal_last_printable();
                if (ch) { dd_hidden = 0; match_sel = 0; dlg_error[0] = '\0'; }
                if (ch == 'd' && active == CD_FIELD_ATTACH &&
                    bufs[CD_FIELD_ATTACH][0] == '\0' && attach_state.count > 0) {
                    /* Remove the last attachment: only when the input field is
                     * empty and there is one, so that a path can start with d
                     * (EMAIL-150). */
                    attach_state.count--;
                    attach_state.paths[attach_state.count][0] = '\0';
                    attach_state.error[0] = '\0';
                } else if (ch == ';' && active < CD_FIELD_SUBJ) {
                    int len = (int)strlen(bufs[active]);
                    while (len > 0 && bufs[active][len-1] == ' ')
                        bufs[active][--len] = '\0';
                    if (len + 2 < CD_FIELD_BUFSZ - 1) {
                        bufs[active][len]   = ';';
                        bufs[active][len+1] = ' ';
                        bufs[active][len+2] = '\0';
                        cursors[active] = len + 2;
                    }
                } else {
                    const char *seq = terminal_last_utf8();
                    if (seq && seq[0]) {
                        int slen = (int)strlen(seq);
                        int cur_len = (int)strlen(bufs[active]);
                        if (cur_len + slen < CD_FIELD_BUFSZ - 1) {
                            memmove(bufs[active] + cursors[active] + slen,
                                    bufs[active] + cursors[active],
                                    (size_t)(cur_len - cursors[active] + 1));
                            memcpy(bufs[active] + cursors[active], seq, (size_t)slen);
                            cursors[active] += slen;
                            if (active == CD_FIELD_ATTACH) attach_state.error[0] = '\0';
                        }
                    }
                }
                continue;
            }
        }

dialog_done:;
    } /* RAII_TERM_RAW scope ends */

    printf("\033[2J\033[H");
    fflush(stdout);

    if (result) {
        memcpy(out->to,   bufs[CD_FIELD_TO],   CD_FIELD_BUFSZ);
        memcpy(out->cc,   bufs[CD_FIELD_CC],   CD_FIELD_BUFSZ);
        memcpy(out->bcc,  bufs[CD_FIELD_BCC],  CD_FIELD_BUFSZ);
        memcpy(out->subj, bufs[CD_FIELD_SUBJ], CD_FIELD_BUFSZ);
        memcpy(out->attach_paths, attach_state.paths, sizeof(out->attach_paths));
        out->attach_count = attach_state.count;
    }

    free(contacts);
    return result;
}

/* ── Post-compose review screen ─────────────────────────────────────── */

#define PCR_SEND         0
#define PCR_CANCEL       (-1)
#define PCR_QUIT         (-2)    /* ctrl-c: the program quits, the draft stays (EMAIL-151) */
#define PCR_EDIT_BODY    1
#define PCR_EDIT_HEADERS 2

/** Number of characters (not bytes) of the UTF-8 text s[0..n). */
static int pcr_chars(const char *s, size_t n)
{
    int c = 0;
    for (size_t i = 0; i < n; i++)
        if (((unsigned char)s[i] & 0xC0) != 0x80) c++;
    return c;
}

/**
 * Print an address-list header line of the review screen.  A line that does
 * not fit is broken between addresses (after the ";" or "," that ends one,
 * outside < >), never inside an address; a continuation line is indented to
 * the value column (EMAIL-107).  One address wider than the line is left to
 * the terminal.
 */
static void pcr_print_addresses(const char *label, const char *value, int tcols)
{
    const int indent = 11;                      /* "  Label:    ", as the Subject line */
    int room = tcols - indent;
    if (room < 10) room = 10;
    printf("  \033[2m%s\033[0m", label);
    for (int pad = pcr_chars(label, strlen(label)) + 2; pad < indent; pad++) putchar(' ');
    if (!value) value = "";

    int used = 0, first = 1;
    const char *p = value;
    while (*p) {
        const char *e = p;                      /* end of this address */
        int angle = 0;
        while (*e) {
            if (*e == '<') angle = 1;
            else if (*e == '>') angle = 0;
            else if (!angle && (*e == ';' || *e == ',')) { e++; break; }
            e++;
        }
        const char *next = e;                   /* skip the blanks after the separator */
        while (*next == ' ' || *next == '\t') next++;
        const char *te = e;                     /* item without trailing blanks */
        while (te > p && (te[-1] == ' ' || te[-1] == '\t')) te--;
        int w = pcr_chars(p, (size_t)(te - p));
        if (!first && used + 1 + w > room) {
            printf("\n%*s", indent, "");
            used = 0;
            first = 1;
        }
        if (!first) { putchar(' '); used++; }
        fwrite(p, 1, (size_t)(te - p), stdout);
        used += w;
        first = 0;
        p = next;
    }
    putchar('\n');
}

/* Render the review screen — called in a loop from post_compose_review. */
static void pcr_render(const char *from, const char *to, const char *cc,
                        const char *bcc, const char *subject,
                        const char *body,
                        char attach_paths[][CD_ATTACH_PATH_SZ],
                        int attach_count, const char *status_msg)
{
    int tcols = terminal_cols();
    if (tcols < 20) tcols = 80;

    printf("\033[2J\033[H");
    tui_frame_print_bar(1, "  Review: Message", tcols);
    printf("\n\n");

    printf("  \033[2mFrom:\033[0m    %s\n", from   ? from    : "");
    pcr_print_addresses("To:", to, tcols);
    if (cc  && cc[0])  pcr_print_addresses("Cc:", cc, tcols);
    if (bcc && bcc[0]) pcr_print_addresses("Bcc:", bcc, tcols);
    printf("  \033[2mSubject:\033[0m %s\n", subject ? subject : "(no subject)");

    int body_lines = 0;
    if (body && body[0]) {
        for (const char *p = body; *p; p++)
            if (*p == '\n') body_lines++;
        if (body[strlen(body) - 1] != '\n') body_lines++;
    }
    printf("  \033[2mBody:\033[0m    %d line%s\n", body_lines, body_lines != 1 ? "s" : "");

    if (attach_count == 0) {
        printf("  \033[2mAttach:\033[0m  (none)\n");
    } else {
        for (int i = 0; i < attach_count; i++) {
            const char *fname = strrchr(attach_paths[i], '/');
            fname = fname ? fname + 1 : attach_paths[i];
            if (i == 0) printf("  \033[2mAttach:\033[0m  %s\n", fname);
            else        printf("           %s\n", fname);
        }
    }

    printf("\n");
    if (status_msg && status_msg[0])
        printf("  \033[31m%s\033[0m\n\n", status_msg);

    static const tui_statusline_hint h[] = {
        { "-", "actions (send)", SL_PRIO_KEEP },
        { "e", "edit headers", SL_PRIO_HIGH },
        { "b", "edit body", SL_PRIO_HIGH },
        { "a", "add attachment", SL_PRIO_MID },
        { "?", "help", SL_PRIO_LOW },
        { "q", "discard", SL_PRIO_KEEP },
    };
    screen_bar(h, 6, NULL, NULL);
}

/* [a] in the review: the file chooser opens at once (EMAIL-309); its typing
 * field is the path editor (cursor, ~ expansion, Tab).  It starts in the
 * directory of the last attachment, or the current directory.
 * Returns 1 if a file was added, 0 if cancelled; a refusal is put in err. */
static int pcr_pick_attach_raw(char attach_paths[CD_MAX_ATTACH][CD_ATTACH_PATH_SZ],
                                int *attach_count, char *err, size_t errsz)
{
    char chosen[CD_FIELD_BUFSZ], from[CD_FIELD_BUFSZ] = "";
    if (*attach_count > 0)
        cd_browse_start(attach_paths[*attach_count - 1], from, sizeof(from));
    if (!from[0]) {                     /* the current directory, else the home */
        char cwd[CD_FIELD_BUFSZ - 2];
        const char *home = getenv("HOME");
        if (getcwd(cwd, sizeof(cwd)))
            snprintf(from, sizeof(from), "%s/", cwd);
        else if (home && home[0])
            snprintf(from, sizeof(from), "%s/", home);
    }
    if (tui_frame_run_filechooser("Add Attachment", TUI_FC_OPEN,
                                  from[0] ? from : NULL, NULL,
                                  chosen, sizeof(chosen)) != 0)
        return 0;
    if (!chosen[0]) return 0;
    struct stat st;
    if (stat(chosen, &st) != 0) {
        snprintf(err, errsz, "File not found: %.200s", chosen);
        return 0;
    }
    if (!S_ISREG(st.st_mode)) {
        snprintf(err, errsz, "Not a file: %.220s", chosen);
        return 0;
    }
    if (*attach_count >= CD_MAX_ATTACH) {
        snprintf(err, errsz, "Max attachments (%d) reached", CD_MAX_ATTACH);
        return 0;
    }
    snprintf(attach_paths[*attach_count], CD_ATTACH_PATH_SZ, "%s", chosen);
    (*attach_count)++;
    return 1;
}

/* Ask which attachment to remove: the numbers on the screen, 1..count.
 * Returns the index, or -1 when cancelled (Esc or any other key). */
static int pcr_ask_attachment(char attach_paths[CD_MAX_ATTACH][CD_ATTACH_PATH_SZ],
                              int count)
{
    (void)attach_paths;
    printf("\033[2J\033[H");
    for (int i = 0; i < count; i++) {
        const char *fname = strrchr(attach_paths[i], '/');
        fname = fname ? fname + 1 : attach_paths[i];
        printf("  %d  %s\n", i + 1, fname);
    }
    printf("\n  Remove which attachment? [1-%d, Esc cancels] ", count);
    fflush(stdout);
    TermKey k = terminal_read_key();
    int ch = (k == TERM_KEY_IGNORE) ? terminal_last_printable() : 0;
    if (ch >= '1' && ch < '1' + count) return ch - '1';
    return -1;
}

/* Post-compose review screen.
 * Runs its own key loop; attach_paths/attach_count are modified in place.
 * Returns PCR_SEND, PCR_CANCEL, PCR_EDIT_BODY, or PCR_EDIT_HEADERS. */
static int post_compose_review(const char *from, const char *to,
                                const char *cc, const char *bcc,
                                const char *subject, const char *body,
                                char attach_paths[CD_MAX_ATTACH][CD_ATTACH_PATH_SZ],
                                int *attach_count)
{
    char status_msg[256] = "";

    RAII_TERM_RAW TermRawState *raw = terminal_raw_enter();
    if (!raw) return PCR_CANCEL;

    for (;;) {
        pcr_render(from, to, cc, bcc, subject, body,
                   attach_paths, *attach_count, status_msg);
        status_msg[0] = '\0';

        TermKey key = terminal_read_key();
        int ch = (key == TERM_KEY_IGNORE) ? terminal_last_printable() : 0;

        if (ch == '-') {
            /* Sending, and removing an attachment, are in the action menu;
             * sending asks first, naming the recipients (EMAIL-175). */
            const char *tt[EA_COUNT] = { NULL };
            tt[EA_SEND] = (to && to[0]) ? to : "(nobody)";
            EmailAction act = ekeys_menu(EKV_REVIEW, tt);
            if (act == EA_SEND) {
                if (!to || !to[0]) {
                    snprintf(status_msg, sizeof(status_msg),
                             "To: is empty — fill in recipient before sending.");
                    continue;
                }
                return PCR_SEND;
            }
            if (act == EA_UNATTACH && *attach_count > 0) {
                int which = *attach_count - 1;
                if (*attach_count > 1) {
                    which = pcr_ask_attachment(attach_paths, *attach_count);
                    if (which < 0) continue;
                }
                for (int i = which; i < *attach_count - 1; i++)
                    memcpy(attach_paths[i], attach_paths[i + 1], CD_ATTACH_PATH_SZ);
                (*attach_count)--;
                attach_paths[*attach_count][0] = '\0';
            }
            continue;
        }

        if (ch == '?') {
            ekeys_help(EKV_REVIEW, "Review shortcuts");
            continue;
        }

        if (ch == 'e') return PCR_EDIT_HEADERS;
        if (ch == 'b') return PCR_EDIT_BODY;

        if (ch == 'a') {
            pcr_pick_attach_raw(attach_paths, attach_count,
                                status_msg, sizeof(status_msg));
            continue;
        }

        if (key == TERM_KEY_QUIT) {
            terminal_request_quit();        /* ctrl-c quits at once, as in every view */
            return PCR_QUIT;
        }

        if (ch == 'q' || key == TERM_KEY_ESC) {
            printf("\033[2J\033[H");
            {
                int nl = 0;
                for (const char *p = body; p && *p; p++) if (*p == '\n') nl++;
                if (body && body[0] && body[strlen(body) - 1] != '\n') nl++;
                printf("\n  Discard draft? To: %s, Subject: %s, %d line(s), %d attachment(s) [y/n] ",
                       to ? to : "", subject ? subject : "", nl, *attach_count);
            }
            fflush(stdout);
            TermKey k2 = terminal_read_key();
            int ch2 = (k2 == TERM_KEY_IGNORE) ? terminal_last_printable() : 0;
            if (ch2 == 'y' || ch2 == 'Y') return PCR_CANCEL;
            /* 'n' or anything else → stay in review */
        }
    }
}

/* ── Compose / send helpers ──────────────────────────────────────────── */

/**
 * @brief Ensure SMTP is explicitly configured.
 *
 * If smtp_host is NULL (not configured — auto-derived from IMAP host at send
 * time, which may not work), the user is offered an inline SMTP configuration
 * wizard.  The updated config is saved automatically if the user confirms.
 * Never blocks the compose attempt: always returns 0.
 */
static void ensure_smtp_configured(Config *cfg) {
    if (cfg->gmail_mode) return; /* Gmail uses REST API, not SMTP */
    if (cfg->smtp_host) return; /* Already explicitly configured */

    printf("\n"
           "  SMTP (outgoing mail) is not explicitly configured.\n"
           "  Without it the system will guess settings from your IMAP host,\n"
           "  which often does not work (e.g. Gmail, Yahoo, Outlook).\n\n"
           "  Configure SMTP now? [Y/n] ");
    fflush(stdout);

    char ans[8] = "";
    terminal_idle_mark(STDIN_FILENO);
    if (!fgets(ans, sizeof(ans), stdin) || ans[0] == 'n' || ans[0] == 'N') {
        printf("  Skipping — send may fail if settings cannot be derived.\n\n");
        return;
    }

    if (setup_wizard_smtp(cfg) == 0) {
        if (config_save_to_store(cfg) == 0)
            printf("  SMTP settings saved.\n\n");
        else
            fprintf(stderr, "  Warning: SMTP configured but could not save to disk.\n\n");
    } else {
        fprintf(stderr, "  Cancelled — SMTP was left unconfigured.\n\n");
    }
}

/**
 * @brief Build from address from config (SMTP user or IMAP user).
 * Returns a pointer into cfg — do NOT free.
 */
static const char *from_address(const Config *cfg) {
    return cfg->smtp_user ? cfg->smtp_user : cfg->user;
}

/* The compose state the autosave writes out (EMAIL-87). */
typedef struct {
    const char *to, *cc, *bcc, *subj, *msgid;
    char (*attach)[CD_ATTACH_PATH_SZ];
    const int *attach_count;
} DraftCtx;

static void draft_autosave_cb(const char *text, void *ctx) {
    const DraftCtx *dc = ctx;
    ComposeDraft d;
    memset(&d, 0, sizeof(d));
    snprintf(d.to, sizeof(d.to), "%s", dc->to);
    snprintf(d.cc, sizeof(d.cc), "%s", dc->cc);
    snprintf(d.bcc, sizeof(d.bcc), "%s", dc->bcc);
    snprintf(d.subject, sizeof(d.subject), "%s", dc->subj);
    snprintf(d.in_reply_to, sizeof(d.in_reply_to), "%s", dc->msgid);
    for (int i = 0; i < *dc->attach_count && i < 16; i++) {
        snprintf(d.attach[i], sizeof(d.attach[i]), "%s", dc->attach[i]);
        d.attach_count++;
    }
    d.body = (char *)text;
    compose_draft_save(&d);
}

/* The send screen (EMAIL-227): while a message is sent the TUI owns the
 * terminal, so the progress and the result are drawn as a whole screen --
 * title bar, the lines so far, the last one repeated in the status line --
 * never printed raw at the cursor under whatever was drawn before. */
#define SEND_SCREEN_MAX 6
typedef struct {
    char lines[SEND_SCREEN_MAX][160];
    int  n;
} SendScreen;

static void send_screen_draw(const SendScreen *ss) {
    int tcols = terminal_cols();
    if (tcols < 20) tcols = 80;
    printf("\033[2J\033[H");
    tui_frame_print_bar(1, "  Send: Message", tcols);
    for (int i = 0; i < ss->n; i++)
        printf("\033[%d;1H  %s", 3 + i, ss->lines[i]);
    static const tui_statusline_hint none[1] = { { "", "", SL_PRIO_KEEP } };
    screen_bar(none, 0, NULL, ss->n > 0 ? ss->lines[ss->n - 1] : "");
    /* The cursor stays under the lines, so what the caller prints next (the
     * pause line) lands there and nothing scrolls the bar off the screen. */
    printf("\033[%d;1H", 3 + ss->n);
    fflush(stdout);
}

static void send_screen_say(SendScreen *ss, const char *text) {
    if (ss->n < SEND_SCREEN_MAX)
        snprintf(ss->lines[ss->n++], sizeof(ss->lines[0]), "%s", text);
    send_screen_draw(ss);
}

/**
 * @brief Interactive compose form — the built-in body editor (tui_textedit,
 *        autosaved draft, EMAIL-87), then the post-compose review screen
 *        (US-85).
 *
 * Supports iterative editing: 's' sends, 'b' reopens editor, 'e' reopens
 * header dialog, 'a'/'d' manage attachments, 'q' discards.
 *
 * @param init_cd   Optional initial CDResult for attachments (may be NULL).
 * Returns 0 on successful send, -1 on abort or SMTP error.
 */
/* What the last compose did, for the embedded reply (EMAIL-307): the editor
 * was entered, a send was tried and failed, and the Message-ID of a sent one. */
static int  g_compose_entered;
static int  g_compose_send_failed;
static char g_compose_sent_id[512];

static int cmd_compose_interactive(Config *cfg,
                                   const char *prefill_to,
                                   const char *prefill_cc,
                                   const char *prefill_bcc,
                                   const char *prefill_subject,
                                   const char *reply_to_msg_id,
                                   const char *prefill_body,
                                   const CDResult *init_cd) {
    ensure_smtp_configured(cfg);
    g_compose_entered = 1;

    /* Mutable header state */
    char from_buf[512]  = "";
    char to_buf[512]    = "";
    char cc_buf[512]    = "";
    char bcc_buf[512]   = "";
    char subj_buf[512]  = "";
    char msgid_buf[512] = "";

    const char *from = from_address(cfg);
    if (from) strncpy(from_buf, from, sizeof(from_buf) - 1);
    if (prefill_to)      strncpy(to_buf,    prefill_to,      sizeof(to_buf)    - 1);
    if (prefill_cc)      strncpy(cc_buf,    prefill_cc,      sizeof(cc_buf)    - 1);
    if (prefill_bcc)     strncpy(bcc_buf,   prefill_bcc,     sizeof(bcc_buf)   - 1);
    if (prefill_subject) strncpy(subj_buf,  prefill_subject, sizeof(subj_buf)  - 1);
    if (reply_to_msg_id) strncpy(msgid_buf, reply_to_msg_id, sizeof(msgid_buf) - 1);

    /* Attachment list from initial compose dialog */
    char attach_paths[CD_MAX_ATTACH][CD_ATTACH_PATH_SZ];
    memset(attach_paths, 0, sizeof(attach_paths));
    int attach_count = 0;
    if (init_cd && init_cd->attach_count > 0 && init_cd->attach_count <= CD_MAX_ATTACH) {
        memcpy(attach_paths, init_cd->attach_paths, sizeof(attach_paths));
        attach_count = init_cd->attach_count;
    }

    /* An unsent draft left by an earlier compose (EMAIL-87): offer it. */
    char *body = NULL;
    int first_write = 1;
    int need_edit = 1;
    int send_rc = -1;
    {
        ComposeDraft old;
        if (compose_draft_load(&old) == 0) {
            char qtext[2048];
            snprintf(qtext, sizeof qtext, "To: %s\nSubject: %s\n\nResume it?",
                     old.to, old.subject);
            int resume = 0;
            tui_dialog qd;
            if (tui_dialog_confirm(&qd, "Unsent draft found", qtext, 0) == 0) {
                RAII_TERM_RAW TermRawState *rawq = terminal_raw_enter();
                tui_frame_run_dialog(&qd);
                resume = qd.state == TUI_DIALOG_OK && qd.answer == 1;
                tui_dialog_free(&qd);
            }
            if (resume) {
                snprintf(to_buf, sizeof(to_buf), "%s", old.to);
                snprintf(cc_buf, sizeof(cc_buf), "%s", old.cc);
                snprintf(bcc_buf, sizeof(bcc_buf), "%s", old.bcc);
                snprintf(subj_buf, sizeof(subj_buf), "%s", old.subject);
                snprintf(msgid_buf, sizeof(msgid_buf), "%s", old.in_reply_to);
                attach_count = 0;
                for (int i = 0; i < old.attach_count && i < CD_MAX_ATTACH; i++) {
                    snprintf(attach_paths[i], CD_ATTACH_PATH_SZ, "%s", old.attach[i]);
                    attach_count++;
                }
                body = old.body ? strdup(old.body) : NULL;
                first_write = 0;
            }
            compose_draft_free(&old);
        }
    }

    for (;;) {
        if (need_edit) {
            if (first_write && !body && prefill_body && prefill_body[0])
                body = strdup(prefill_body);
            first_write = 0;
            DraftCtx dc = { to_buf, cc_buf, bcc_buf, subj_buf, msgid_buf,
                            attach_paths, &attach_count };
            char hdr[1100];
            snprintf(hdr, sizeof(hdr), "  Message body — To: %s  Subject: %s",
                     to_buf, subj_buf);
            if (body_editor_run(&body, hdr, draft_autosave_cb, &dc) != 0) {
                fprintf(stderr, "Error: Could not open the editor.\n");
                free(body);
                return -1;
            }
            need_edit = 0;
        }

        /* Show post-compose review screen */
        int action = post_compose_review(
            from_buf[0] ? from_buf : (from ? from : ""),
            to_buf, cc_buf, bcc_buf, subj_buf,
            body ? body : "",
            attach_paths, &attach_count);

        if (action == PCR_SEND) {
            if (!to_buf[0]) { send_rc = -1; break; }

            const char *from_send = from_buf[0] ? from_buf : from_address(cfg);
            const char *reply_id  = msgid_buf[0] ? msgid_buf : reply_to_msg_id;
            const char *body_str  = body ? body : "";

            const char *attach_ptrs[CD_MAX_ATTACH + 1];
            for (int i = 0; i < attach_count; i++)
                attach_ptrs[i] = attach_paths[i];
            attach_ptrs[attach_count] = NULL;

            emc_message p = {.from = from_send, .to = to_buf,
                             .cc  = cc_buf[0]  ? cc_buf  : NULL,
                             .bcc = bcc_buf[0] ? bcc_buf : NULL,
                             .subject = subj_buf, .body = body_str,
                             .in_reply_to = reply_id,
                             .attachments = attach_count > 0 ? attach_ptrs : NULL,
                             .attachment_count = attach_count};
            char *msg = NULL;
            size_t msg_len = 0;
            if (mail_compose(&p, &msg, &msg_len) != 0) {
                SendScreen bad = { .n = 0 };
                send_screen_say(&bad, "Error: Failed to build message.");
                send_rc = -1;
                break;
            }
            SendScreen ss = { .n = 0 };
            logger_set_stderr(0);      /* the screen is drawn, not scrolled */
            send_screen_say(&ss, "Sending...");
            if (cfg->gmail_mode) {
                send_rc = mail_send_wire(cfg, from_send, to_buf, msg, msg_len);
                if (send_rc == 0) {
                    compose_draft_remove();
                    send_screen_say(&ss, "Message sent.");
                }
            } else {
                send_rc = mail_send_wire(cfg, from_send, to_buf, msg, msg_len);
                if (send_rc == 0) {
                    compose_draft_remove();   /* before anything can be cut short */
                    send_screen_say(&ss, "Message sent.");
                    if (email_service_save_sent(cfg, msg, msg_len) == 0)
                        send_screen_say(&ss, "Saved locally.");
                    else
                        send_screen_say(&ss, "Warning: could not save to Sent folder.");
                } else {
                    send_screen_say(&ss, "Send failed. Saving to Drafts...");
                    if (email_service_save_draft(cfg, msg, msg_len) == 0) {
                        compose_draft_remove();
                        send_screen_say(&ss, "Saved to Drafts (will retry on next sync).");
                    }
                    else
                        send_screen_say(&ss, "Warning: could not save to local Drafts folder.");
                }
            }
            logger_set_stderr(1);
            if (send_rc == 0) {
                char *sid = mime_get_header(msg, "Message-ID");
                snprintf(g_compose_sent_id, sizeof(g_compose_sent_id), "%s", sid ? sid : "");
                free(sid);
            } else {
                g_compose_send_failed = 1;
            }
            free(msg);
            break;
        }

        if (action == PCR_QUIT) {          /* the draft stays for the next session */
            send_rc = -1;
            break;
        }

        if (action == PCR_CANCEL) {
            compose_draft_remove();
            printf("\n  Cancelled. Draft discarded.\n");
            fflush(stdout);
            send_rc = -1;
            break;
        }

        if (action == PCR_EDIT_BODY) {
            need_edit = 1;
            continue;
        }

        if (action == PCR_EDIT_HEADERS) {
            /* Reopen compose dialog pre-filled with current values + attachments */
            CDResult cdresult;
            memset(&cdresult, 0, sizeof(cdresult));
            memcpy(cdresult.to,   to_buf,   sizeof(cdresult.to));
            memcpy(cdresult.cc,   cc_buf,   sizeof(cdresult.cc));
            memcpy(cdresult.bcc,  bcc_buf,  sizeof(cdresult.bcc));
            memcpy(cdresult.subj, subj_buf, sizeof(cdresult.subj));
            memcpy(cdresult.attach_paths, attach_paths, sizeof(cdresult.attach_paths));
            cdresult.attach_count = attach_count;
            if (compose_dialog(cfg, "Edit Message", to_buf, cc_buf, subj_buf, &cdresult)) {
                memcpy(to_buf,   cdresult.to,   sizeof(to_buf));
                memcpy(cc_buf,   cdresult.cc,   sizeof(cc_buf));
                memcpy(bcc_buf,  cdresult.bcc,  sizeof(bcc_buf));
                memcpy(subj_buf, cdresult.subj, sizeof(subj_buf));
                memcpy(attach_paths, cdresult.attach_paths, sizeof(attach_paths));
                attach_count = cdresult.attach_count;
            }
            continue;
        }
    }

    free(body);
    return send_rc;
}

/** Returned by cmd_reply, cmd_forward and cmd_reply_all when the compose dialog
 *  was cancelled: nothing was sent and there is nothing to read (EMAIL-222). */
#define CMD_DIALOG_CANCELLED 2

/**
 * @brief Reply to a message identified by UID in the given folder.
 * Loads the message, extracts reply metadata, opens compose form.
 */
static int cmd_reply(Config *cfg, const char *uid, const char *folder) {
    ensure_smtp_configured(cfg);

    /* Load raw message from the actual current folder */
    char *raw = NULL;
    if (local_msg_exists(folder, uid))
        raw = local_msg_load(folder, uid);
    else {
        /* Temporarily override cfg->folder so fetch uses the right mailbox */
        char *saved_folder = cfg->folder;
        cfg->folder = (char *)folder;
        raw = email_service_fetch_raw(cfg, uid);
        cfg->folder = saved_folder;
    }

    if (!raw) {
        fprintf(stderr, "Error: Could not load message UID %s.\n", uid);
        return -1;
    }

    char *reply_to = NULL, *subject = NULL, *msg_id = NULL;
    int rc = emc_reply_meta(raw, &reply_to, &subject, &msg_id) == EMC_OK ? 0 : -1;
    if (rc != 0) {
        free(raw);
        fprintf(stderr, "Error: Could not parse message headers.\n");
        return -1;
    }

    char *quoted = email_service_reply_quote(raw);
    free(raw);

    CDResult dlg = {0};
    if (!compose_dialog(cfg, "Reply", reply_to, NULL, subject, &dlg)) {
        rc = CMD_DIALOG_CANCELLED;
    } else {
        rc = cmd_compose_interactive(cfg, dlg.to, dlg.cc, dlg.bcc, dlg.subj, msg_id, quoted, &dlg);
        if (rc == 0)
            email_service_mark_answered(cfg, folder, uid);
    }
    free(quoted);
    free(reply_to);
    free(subject);
    free(msg_id);
    return rc;
}

/**
 * @brief Forward a message identified by UID in the given folder.
 * Shows pre-compose dialog with prefilled subject, opens editor for body.
 */
static int cmd_forward(Config *cfg, const char *uid, const char *folder) {
    ensure_smtp_configured(cfg);

    /* Load raw message */
    char *raw = NULL;
    if (local_msg_exists(folder, uid))
        raw = local_msg_load(folder, uid);
    else {
        char *saved_folder = cfg->folder;
        cfg->folder = (char *)folder;
        raw = email_service_fetch_raw(cfg, uid);
        cfg->folder = saved_folder;
    }

    if (!raw) {
        fprintf(stderr, "Error: Could not load message UID %s.\n", uid);
        return -1;
    }

    /* The composition is shared with `email-cli forward` (EMAIL-134). */
    char *fwd_subj = NULL, *quoted = NULL;
    int crc = email_service_forward_compose(raw, NULL, &fwd_subj, &quoted);
    free(raw);
    if (crc != 0) {
        fprintf(stderr, "Error: Could not compose the forward of UID %s.\n", uid);
        return -1;
    }
    char fwd_subject[512];
    snprintf(fwd_subject, sizeof(fwd_subject), "%s", fwd_subj);
    free(fwd_subj);

    /* Show dialog with empty To, prefilled Subject */
    CDResult dlg = {0};
    if (!compose_dialog(cfg, "Forward", NULL, NULL, fwd_subject, &dlg)) {
        free(quoted);
        return CMD_DIALOG_CANCELLED;
    }
    int rc = cmd_compose_interactive(cfg, dlg.to, dlg.cc, dlg.bcc, dlg.subj, NULL, quoted, &dlg);
    if (rc == 0) {
        /* Mark original message as Forwarded */
        Manifest *mf = manifest_load(folder);
        if (mf) {
            ManifestEntry *me = manifest_find(mf, uid);
            if (me) {
                me->flags |= MSG_FLAG_FORWARDED;
                manifest_save(folder, mf);
            }
            manifest_free(mf);
        }
    }
    free(quoted);
    return rc;
}

/**
 * @brief Reply-all to a message identified by UID in the given folder.
 * Extracts From → To, original To+Cc (minus own addr) → Cc.
 */
static int cmd_reply_all(Config *cfg, const char *uid, const char *folder) {
    ensure_smtp_configured(cfg);

    /* Load raw message */
    char *raw = NULL;
    if (local_msg_exists(folder, uid))
        raw = local_msg_load(folder, uid);
    else {
        char *saved_folder = cfg->folder;
        cfg->folder = (char *)folder;
        raw = email_service_fetch_raw(cfg, uid);
        cfg->folder = saved_folder;
    }

    if (!raw) {
        fprintf(stderr, "Error: Could not load message UID %s.\n", uid);
        return -1;
    }

    /* Extract reply metadata (from, subject, msg_id) */
    char *reply_to = NULL, *subject = NULL, *msg_id = NULL;
    int rc = emc_reply_meta(raw, &reply_to, &subject, &msg_id) == EMC_OK ? 0 : -1;
    if (rc != 0) {
        free(raw);
        fprintf(stderr, "Error: Could not parse message headers.\n");
        return -1;
    }

    /* Original To + Cc minus own address, joined with "; " */
    char *cc_all = email_service_reply_all_cc(raw, from_address(cfg));
    char cc_buf[1024] = "";
    if (cc_all) snprintf(cc_buf, sizeof(cc_buf), "%s", cc_all);
    free(cc_all);
    char *quoted = email_service_reply_quote(raw);
    free(raw);

    CDResult dlg = {0};
    if (!compose_dialog(cfg, "Reply All", reply_to, cc_buf[0] ? cc_buf : NULL, subject, &dlg)) {
        rc = CMD_DIALOG_CANCELLED;
    } else {
        rc = cmd_compose_interactive(cfg, dlg.to, dlg.cc, dlg.bcc, dlg.subj, msg_id, quoted, &dlg);
        if (rc == 0)
            email_service_mark_answered(cfg, folder, uid);
    }
    free(quoted);
    free(reply_to);
    free(subject);
    free(msg_id);
    return rc;
}

/* ── Subcommand help pages ───────────────────────────────────────────── */

static void help_compose(void) {
    printf(
        "Usage: email-tui compose\n"
        "\n"
        "Compose a new message: a form for To, Cc, Bcc, Subject and attachments,\n"
        "then the built-in body editor.\n"
        "\n"
        "Esc leaves the editor and saves the draft; Ctrl-S saves and stays.\n"
        "The text is also saved after a few idle seconds, so nothing is lost\n"
        "if the terminal dies; the next compose offers the draft again.  The\n"
        "review screen then sends (s), edits (e, b, a, d) or discards (q).\n"
        "\n"
        "Options:\n"
        "  --help, -h   Show this help message\n"
    );
}

static void help_send(void) {
    printf(
        "Usage: email-tui send --to <addr> --subject <text> --body <text>\n"
        "\n"
        "Sends a message non-interactively (batch/scriptable mode).\n"
        "\n"
        "Options:\n"
        "  --to <addr>       Recipient email address (required)\n"
        "  --subject <text>  Subject line (required)\n"
        "  --body <text>     Message body text (required)\n"
        "\n"
        "SMTP settings must be configured (run 'email-cli config smtp').\n"
        "\n"
        "Options:\n"
        "  --help, -h   Show this help message\n"
    );
}

static void help_reply(void) {
    printf(
        "Usage: email-tui reply <uid>\n"
        "\n"
        "Reply to a message identified by its UID.\n"
        "\n"
        "Arguments:\n"
        "  <uid>  Message UID to reply to (required)\n"
        "\n"
        "Opens the form, then the built-in body editor with the quoted message.\n"
        "Esc leaves the editor and saves the draft; the review screen sends it.\n"
        "\n"
        "Options:\n"
        "  --help, -h   Show this help message\n"
    );
}

static void help_embed(void) {
    printf(
        "Usage: email-tui embed show <uid> --account <address> [--folder <name>] [--json]\n"
        "       email-tui embed reply <uid> [--all] --account <address> [--folder <name>] [--json]\n"
        "       email-tui embed compose --account <address> [--to <addr>] [--subject <text>]\n"
        "                              [--body-file <file>] [--json]\n"
        "\n"
        "For use inside another program: starts in one view and ends with it.\n"
        "\n"
        "  show   The message view of <uid>; the account selector and the lists are\n"
        "         skipped.  Backspace and q leave the view and the program (exit 0),\n"
        "         Esc cancels (exit 2).  No other view is entered.\n"
        "  reply  The reply editor of <uid>, as 'email-tui reply' (--all: reply to all);\n"
        "         the program ends after the send (exit 0).  Esc cancels (exit 2) and\n"
        "         sends nothing; a send error is shown, the draft is kept, exit 1.\n"
        "  compose  A new message: the form with To and Subject filled, the body from\n"
        "         a file, then the editor; the program ends after the send (exit 0).\n"
        "         Esc cancels (exit 2), a send error is shown and the draft is kept (1).\n"
        "\n"
        "Options:\n"
        "  --account <address>  The account (required)\n"
        "  --folder <name>      The folder; default: the one holding the uid, else INBOX\n"
        "  --json               One JSON line on stdout when the view is left:\n"
        "                       {\"viewed\":true,\"uid\":\"..\",\"folder\":\"..\",\"cancelled\":false}\n"
        "                       reply: {\"sent\":true,\"uid\":\"..\",\"folder\":\"..\",\"id\":\"<message-id>\",\"cancelled\":false}\n"
        "                       compose: {\"sent\":true,\"id\":\"<message-id>\",\"cancelled\":false}\n"
        "  --all                reply only: reply to all\n"
        "  --to <addr>          compose only: the recipient\n"
        "  --subject <text>     compose only: the subject\n"
        "  --body-file <file>   compose only: the file holding the start of the body\n"
        "  --help, -h           Show this help message\n"
        "\n"
        "Exit codes: 0 done, 2 cancelled (Esc), 1 error (message on stderr, nothing\n"
        "changed on the server).\n"
        "\n"
        "The <uid> is the one 'email-cli list --json' prints.  Example, from a todo page:\n"
        "  email-tui embed show 4711 --account me@example.org --json\n"
    );
}

/** The embedding command (EMAIL-306): `embed show UID --account A [--folder F]
 *  [--json]`.  Returns the exit code: 0 done, 2 cancelled, 1 error. */
static int run_embed(int argc, char **argv, int sub_i) {
    const char *view = NULL, *uid = NULL, *account = NULL, *folder = NULL;
    const char *to = NULL, *subject = NULL, *body_file = NULL;
    int json = 0, all = 0;
    for (int i = sub_i + 1; i < argc; i++) {
        int has_val = i + 1 < argc;
        if (strcmp(argv[i], "--account") == 0 && has_val) account = argv[++i];
        else if (strcmp(argv[i], "--folder") == 0 && has_val) folder = argv[++i];
        else if (strcmp(argv[i], "--json") == 0) json = 1;
        else if (strcmp(argv[i], "--all") == 0) all = 1;
        else if (strcmp(argv[i], "--to") == 0 && has_val) to = argv[++i];
        else if (strcmp(argv[i], "--subject") == 0 && has_val) subject = argv[++i];
        else if (strcmp(argv[i], "--body-file") == 0 && has_val) body_file = argv[++i];
        else if (strcmp(argv[i], "--account") == 0 || strcmp(argv[i], "--folder") == 0 ||
                 strcmp(argv[i], "--to") == 0 || strcmp(argv[i], "--subject") == 0 ||
                 strcmp(argv[i], "--body-file") == 0) {
            fprintf(stderr, "Error: %s needs a value.\n", argv[i]);
            return EXIT_FAILURE;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Error: unknown option '%s'.\n"
                            "Run 'email-tui embed --help' for usage.\n", argv[i]);
            return EXIT_FAILURE;
        } else if (!view) view = argv[i];
        else if (!uid) uid = argv[i];
        else {
            fprintf(stderr, "Error: unexpected argument '%s'.\n", argv[i]);
            return EXIT_FAILURE;
        }
    }
    int is_reply = view && strcmp(view, "reply") == 0;
    int is_compose = view && strcmp(view, "compose") == 0;
    if (!view || (strcmp(view, "show") != 0 && !is_reply && !is_compose)) {
        fprintf(stderr, "Error: embed needs a view: 'show', 'reply' or 'compose'.\n"
                        "Run 'email-tui embed --help' for usage.\n");
        return EXIT_FAILURE;
    }
    if (all && !is_reply) {
        fprintf(stderr, "Error: --all belongs to 'embed reply'.\n"
                        "Run 'email-tui embed --help' for usage.\n");
        return EXIT_FAILURE;
    }
    if (!is_compose && (to || subject || body_file)) {
        fprintf(stderr, "Error: --to, --subject and --body-file belong to 'embed compose'.\n"
                        "Run 'email-tui embed --help' for usage.\n");
        return EXIT_FAILURE;
    }
    if (is_compose && (uid || folder || all)) {
        fprintf(stderr, "Error: embed compose takes no <uid>, --folder or --all.\n"
                        "Run 'email-tui embed --help' for usage.\n");
        return EXIT_FAILURE;
    }
    if ((!is_compose && !uid) || !account) {
        fprintf(stderr, is_compose
                    ? "Error: embed compose needs --account <address>.\n"
                      "Run 'email-tui embed --help' for usage.\n"
                    : "Error: embed %s needs a <uid> and --account <address>.\n"
                      "Run 'email-tui embed --help' for usage.\n", view);
        return EXIT_FAILURE;
    }
    /* The body file is read before anything is shown (bounded: 1 MiB). */
    char *file_body = NULL;
    if (body_file) {
        FILE *bf = fopen(body_file, "r");
        if (!bf) {
            fprintf(stderr, "Error: cannot read --body-file '%s': %s\n",
                    body_file, strerror(errno));
            return EXIT_FAILURE;
        }
        const size_t cap = 1024 * 1024;
        file_body = malloc(cap + 1);
        size_t got = file_body ? fread(file_body, 1, cap, bf) : 0;
        int ferr = ferror(bf);
        fclose(bf);
        if (!file_body || ferr) {
            fprintf(stderr, "Error: cannot read --body-file '%s'.\n", body_file);
            free(file_body);
            return EXIT_FAILURE;
        }
        file_body[got] = '\0';
    }
    Config *cfg = config_load_account(account);
    if (!cfg) {
        fprintf(stderr, "Error: Account '%s' not found.\n"
                        "Run 'email-cli list-accounts' to list configured accounts.\n",
                account);
        free(file_body);
        return EXIT_FAILURE;
    }
    if (local_store_init(cfg->host, cfg->user) != 0) {
        fprintf(stderr, "Error: cannot open the local store of %s: %s\n",
                cfg->user ? cfg->user : cfg->host, local_store_last_error());
        config_free(cfg);
        free(file_body);
        return EXIT_FAILURE;
    }
    if (is_compose) {
        g_compose_entered = g_compose_send_failed = 0;
        g_compose_sent_id[0] = '\0';
        TermRawState *rs = terminal_raw_enter();
        CDResult dlg;
        memset(&dlg, 0, sizeof(dlg));
        int cr = CMD_DIALOG_CANCELLED;
        if (compose_dialog(cfg, "New Message", to, NULL, subject, &dlg))
            cr = cmd_compose_interactive(cfg, dlg.to, dlg.cc, dlg.bcc, dlg.subj,
                                         NULL, file_body, &dlg);
        terminal_raw_exit(&rs);
        if (isatty(STDOUT_FILENO)) {
            printf("\033[?25h\033[2J\033[H");
            fflush(stdout);
        }
        int cancelled = cr == CMD_DIALOG_CANCELLED ||
                        (cr != 0 && g_compose_entered && !g_compose_send_failed);
        int rcode = cr == 0 ? EXIT_SUCCESS : (cancelled ? 2 : EXIT_FAILURE);
        if (cr != 0 && !cancelled)
            fprintf(stderr, "Error: the new message was not sent.\n");
        if (json && (cr == 0 || cancelled)) {
            printf("{\"sent\":%s,\"id\":", cr == 0 ? "true" : "false");
            email_service_print_json_string(cr == 0 ? g_compose_sent_id : "");
            printf(",\"cancelled\":%s}\n", cancelled ? "true" : "false");
            fflush(stdout);
        }
        config_free(cfg);
        free(file_body);
        return rcode;
    }
    if (is_reply) {
        const char *rf = folder ? folder : (cfg->folder ? cfg->folder : "INBOX");
        g_compose_entered = g_compose_send_failed = 0;
        g_compose_sent_id[0] = '\0';
        TermRawState *rs = terminal_raw_enter();
        int rr = all ? cmd_reply_all(cfg, uid, rf) : cmd_reply(cfg, uid, rf);
        terminal_raw_exit(&rs);
        if (isatty(STDOUT_FILENO)) {
            printf("\033[?25h\033[2J\033[H");
            fflush(stdout);
        }
        /* 0 sent; the dialog or the editor left without a send: cancelled;
         * a message that could not be loaded or a failed send: error. */
        int cancelled = rr == CMD_DIALOG_CANCELLED ||
                        (rr != 0 && g_compose_entered && !g_compose_send_failed);
        int rcode = rr == 0 ? EXIT_SUCCESS : (cancelled ? 2 : EXIT_FAILURE);
        if (rr != 0 && !cancelled)
            fprintf(stderr, "Error: the reply to UID %s in folder %s was not sent.\n",
                    uid, rf);
        if (json && (rr == 0 || cancelled)) {
            printf("{\"sent\":%s,\"uid\":", rr == 0 ? "true" : "false");
            email_service_print_json_string(uid);
            printf(",\"folder\":");
            email_service_print_json_string(rf);
            printf(",\"id\":");
            email_service_print_json_string(rr == 0 ? g_compose_sent_id : "");
            printf(",\"cancelled\":%s}\n", cancelled ? "true" : "false");
            fflush(stdout);
        }
        config_free(cfg);
        return rcode;
    }
    int esc = 0;
    char *used = NULL;
    /* The reader expects raw keys, as the list that normally starts it sets up. */
    TermRawState *raw_state = terminal_raw_enter();
    int rc = email_service_show_embedded(cfg, folder, uid, detect_page_size(),
                                         &esc, &used);
    terminal_raw_exit(&raw_state);
    /* The reader leaves the cursor hidden; the caller gets the terminal back. */
    if (rc == 0 && isatty(STDOUT_FILENO)) {
        printf("\033[?25h\033[2J\033[H");
        fflush(stdout);
    }
    int code = (rc != 0) ? EXIT_FAILURE : (esc ? 2 : EXIT_SUCCESS);
    if (rc == 0 && json) {
        printf("{\"viewed\":true,\"uid\":");
        email_service_print_json_string(uid);
        printf(",\"folder\":");
        email_service_print_json_string(used ? used : "");
        printf(",\"cancelled\":%s}\n", esc ? "true" : "false");
        fflush(stdout);
    }
    free(used);
    config_free(cfg);
    return code;
}

/* ── Entry point ─────────────────────────────────────────────────────── */

#ifndef EMAIL_CLI_VERSION
#define EMAIL_CLI_VERSION "unknown"
#endif

/* ── Renew a Gmail authorization (EMAIL-130) ─────────────────────────── */

static volatile sig_atomic_t g_reauth_cancelled;

static void reauth_on_sigint(int sig) { (void)sig; g_reauth_cancelled = 1; }

/**
 * Renews the OAuth2 authorization of the Gmail account @p cfg: the flow of
 * 'email-cli config reauth' (browser, loopback without a browser, paste),
 * run on the plain terminal so that its messages and the pasted line work as
 * they do in the CLI.  Every step that waits says so on the screen.
 *
 * @return a one-line notice for the accounts screen (static storage).
 */
static const char *tui_reauth_gmail(Config *cfg) {
    static char note[300];
    printf("\033[2J\033[H\n  Renew the Gmail authorization of %s\n\n"
           "    b   open the browser here, wait for the authorization\n"
           "    l   show the address only (no browser; for an SSH forward)\n"
           "    p   paste the redirect address (browser on another machine)\n"
           "    Esc cancel\n\n"
           "  Choose: ", cfg->user ? cfg->user : "(unknown)");
    fflush(stdout);

    GmailLoginMode mode = GMAIL_LOGIN_BROWSER;
    for (;;) {
        TermRawState *raw = terminal_raw_enter();
        TermKey k = terminal_read_key();
        int ch = terminal_last_printable();
        terminal_raw_exit(&raw);
        if (k == TERM_KEY_ESC || k == TERM_KEY_QUIT) return "  Cancelled — the authorization is unchanged.";
        if (k != TERM_KEY_IGNORE) continue;
        if (ch == 'b') { mode = GMAIL_LOGIN_BROWSER;  break; }
        if (ch == 'l') { mode = GMAIL_LOGIN_LOOPBACK; break; }
        if (ch == 'p') { mode = GMAIL_LOGIN_PASTE;    break; }
    }
    printf("%c\n", mode == GMAIL_LOGIN_BROWSER ? 'b'
                    : mode == GMAIL_LOGIN_LOOPBACK ? 'l' : 'p');
    if (mode != GMAIL_LOGIN_PASTE)
        printf("\n  Waiting for Google: the screen stays here until the browser has\n"
               "  returned the authorization, or Ctrl-C cancels (5 minutes at most).\n");
    fflush(stdout);

    /* Ctrl-C ends the wait, not the program: a handler without SA_RESTART
     * makes the blocking accept() return, which the library reports as a
     * failure. */
    struct sigaction sa, old;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = reauth_on_sigint;
    sigemptyset(&sa.sa_mask);
    g_reauth_cancelled = 0;
    sigaction(SIGINT, &sa, &old);
    int rc = gmail_login(cfg, mode, stdin);
    sigaction(SIGINT, &old, NULL);

    if (rc != 0) {
        snprintf(note, sizeof note, "  %s — the account is unchanged.",
                 g_reauth_cancelled ? "Cancelled" : "Authorization was not completed");
        fprintf(stderr, "\n  Press any key to return to accounts...\n");
        fflush(stderr);
        TermRawState *raw = terminal_raw_enter();
        terminal_idle_mark(STDIN_FILENO);
        char c; ssize_t n = read(STDIN_FILENO, &c, 1); (void)n;
        terminal_raw_exit(&raw);
        return note;
    }
    if (config_save_account(cfg) != 0) {
        fprintf(stderr, "  Error: the authorization succeeded but the new token"
                        " could not be saved.\n  Press any key to return to accounts...\n");
        fflush(stderr);
        TermRawState *raw = terminal_raw_enter();
        terminal_idle_mark(STDIN_FILENO);
        char c; ssize_t n = read(STDIN_FILENO, &c, 1); (void)n;
        terminal_raw_exit(&raw);
        return "  The new token could not be saved.";
    }
    if (email_service_check_credential(cfg) != 0)
        return "  Authorization renewed, but the account does not answer yet.";
    return "  Gmail authorization renewed.";
}

/* The pause after a compose, reply or forward, so the result can be read
 * before the list redraws.  Ctrl-C in the editor or the review has asked the
 * program to quit (EMAIL-151): then there is nothing to read and no pause. */
static void pause_return_to_inbox(void)
{
    if (terminal_quit_requested()) return;
    printf("\n  [Press any key to return to inbox]\n");
    fflush(stdout);
    TermRawState *r = terminal_raw_enter();
    char c;
    terminal_idle_mark(STDIN_FILENO);
    ssize_t n = read(STDIN_FILENO, &c, 1);
    (void)n;
    terminal_raw_exit(&r);
}

/**
 * @brief Run the folder (or label) browser of an account, with the compose
 *        dialog behind its 'c' key.
 *
 * The browser returns "__compose__:ROW" for 'c'; the dialog runs and the
 * browser is opened again on ROW (EMAIL-194), until it returns something else.
 *
 * @param init   Row to put the cursor on (a folder name or a virtual list).
 * @param go_up  Out: 1 back to the accounts, 0 quit or a choice, -1 the list
 *               could not be read (IMAP browser only).
 * @return The chosen folder (heap), or NULL.
 */
static char *run_browser(Config *sel_cfg, const char *init, int *go_up) {
    char row[512];
    snprintf(row, sizeof row, "%s", init ? init : "");
    for (;;) {
        char *sel = sel_cfg->gmail_mode
            ? email_service_list_labels_interactive(sel_cfg, row, go_up)
            : email_service_list_folders_interactive(sel_cfg, row, go_up);
        if (!sel || strncmp(sel, "__compose__", 11) != 0) return sel;
        if (sel[11] == ':') snprintf(row, sizeof row, "%s", sel + 12);
        free(sel);
        CDResult dlg = {0};
        if (compose_dialog(sel_cfg, "New Message", NULL, NULL, NULL, &dlg)) {
            cmd_compose_interactive(sel_cfg, dlg.to, dlg.cc, dlg.bcc,
                                    dlg.subj, NULL, NULL, &dlg);
            pause_return_to_inbox();
        }
    }
}

/** @brief SIGTERM handler: leave with status 128 + SIGTERM, running no cleanup code
 *  (a coverage build calls exit() instead, so that gcov flushes its counters). */
static void on_sigterm(int sig) {
#ifdef ENABLE_GCOV
    exit(128 + sig);
#else
    _exit(128 + sig);
#endif
}

int main(int argc, char *argv[]) {
    /* --debug: the traffic log is written only on request (EMAIL-284). */
    int debug_trace = logger_debug_requested(&argc, argv);
    /* 0. Set locale so wcwidth() and mbsrtowcs() work correctly for
     *    multi-byte UTF-8 characters (needed for column-width calculations). */
    setlocale(LC_ALL, "");
    {
        /* The key table is checked against the keyboard policy at start. */
        char why[200] = "";
        if (ekeys_init(why, sizeof(why)) != 0) {
            fprintf(stderr, "email-tui: key table: %s\n", why);
            return EXIT_FAILURE;
        }
    }

    /* SIGTERM ends the program at once.  exit() is not async-signal-safe: its
     * cleanup handlers free memory and hit a block that the interrupted
     * free()/malloc() was changing (a double free under AddressSanitizer,
     * EMAIL-224).  Only a coverage build keeps exit(), to flush its counters. */
    signal(SIGTERM, on_sigterm);

    /* Parse command line: handle --help/--version and detect subcommands */
    const char *subcmd = NULL;  /* "compose" | "send" | "reply" | NULL */
    int    sub_i       = 0;     /* index in argv[] where subcommand starts */

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-V") == 0) {
            printf("email-tui %s\n", EMAIL_CLI_VERSION);
            return EXIT_SUCCESS;
        }
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            help();
            return EXIT_SUCCESS;
        }
        if (strcmp(argv[i], "--batch") == 0) {
            continue;
        }
        if (strcmp(argv[i], "compose") == 0 ||
            strcmp(argv[i], "send")    == 0 ||
            strcmp(argv[i], "reply")   == 0 ||
            strcmp(argv[i], "embed")   == 0) {
            subcmd = argv[i];
            sub_i  = i;
            break;
        }
        if (argv[i][0] == '-') {
            fprintf(stderr, "Unknown option '%s'.\nRun 'email-tui --help' for usage.\n",
                    argv[i]);
            return EXIT_FAILURE;
        }
        fprintf(stderr, "email-tui does not accept arguments.\n"
                        "Run 'email-tui --help' for usage.\n");
        return EXIT_FAILURE;
    }

    /* Handle subcommand --help early (before loading config) */
    if (subcmd) {
        for (int i = sub_i + 1; i < argc; i++) {
            if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
                if (strcmp(subcmd, "compose") == 0) help_compose();
                else if (strcmp(subcmd, "send") == 0) help_send();
                else if (strcmp(subcmd, "reply") == 0) help_reply();
                else if (strcmp(subcmd, "embed") == 0) help_embed();
                return EXIT_SUCCESS;
            }
        }
    }

    /* The full-screen interface cannot be drawn on a terminal that does not
     * understand escape sequences (TERM unset or dumb); the non-interactive
     * send still works, with the codes dropped from its output (EMAIL-108). */
    if (!terminal_understands_escapes()) {
        if (subcmd && strcmp(subcmd, "send") == 0) {
            terminal_plain_output_if_needed();
        } else {
            fprintf(stderr, "email-tui draws a full-screen interface and needs a terminal that\n"
                            "understands escape sequences; TERM is unset or 'dumb'.\n"
                            "Use email-cli instead, or set TERM (for example xterm-256color).\n");
            return EXIT_FAILURE;
        }
    }

    /* 1. Determine cache directory for logs */
    const char *cache_base = platform_cache_dir();
    if (!cache_base) {
        fprintf(stderr, "Fatal: Could not determine cache directory.\n");
        return EXIT_FAILURE;
    }

    RAII_STRING char *log_dir  = NULL;
    RAII_STRING char *log_file = NULL;
    if (asprintf(&log_dir,  "%s/email-cli/logs", cache_base) == -1 ||
        asprintf(&log_file, "%s/tui-session.log", log_dir)   == -1) {
        fprintf(stderr, "Fatal: Memory allocation failed.\n");
        return EXIT_FAILURE;
    }

    /* 2. Initialize logger */
    if (debug_trace) {
        if (fs_mkdir_p(log_dir, 0700) != 0)
            fprintf(stderr, "Warning: Could not create log directory %s\n", log_dir);
        if (logger_init(log_file) != 0)
            fprintf(stderr, "Warning: Logging system failed to initialize.\n");
        emc_log_open(log_file, 1);   /* libemail-client logs into the same file */
    } else {
        logger_stderr_only();        /* no file: errors still reach the user */
    }

    /* 2b. embed: its own account, no wizard, no other view (EMAIL-306) */
    if (subcmd && strcmp(subcmd, "embed") == 0) {
        int erc = run_embed(argc, argv, sub_i);
        logger_close();
        return erc;
    }

    /* 3. Load configuration */
    Config *cfg = config_load_from_store();
    if (!cfg) {
        cfg = setup_wizard_run();
        if (cfg) {
            if (config_save_to_store(cfg) != 0) {
                logger_error("Failed to save configuration: %s", config_last_error());
                fprintf(stderr, "Error: Failed to save configuration to disk: %s\n",
                        config_last_error()[0] ? config_last_error() : "unknown cause");
            } else {
                printf("Configuration saved. Run 'email-sync' to download your mail.\n");
                /* Test the credential now rather than letting the first sync
                 * be the thing that discovers a typo. */
                email_service_check_credential(cfg);
            }
        } else {
            logger_error("Configuration aborted by user.");
            fprintf(stderr, "Configuration aborted. Exiting.\n");
            logger_close();
            return EXIT_FAILURE;
        }
    }

    /* 4. Initialize local store for the first/default account */
    if (local_store_init(cfg->host, cfg->user) != 0)
        fprintf(stderr, "Warning: cannot open the local store of %s: %s\n",
                cfg->user ? cfg->user : cfg->host, local_store_last_error());

    /* 4b. Subcommand dispatch (compose / send / reply) — exits here; TUI not started */
    if (subcmd) {
        int rc = EXIT_FAILURE;

        if (strcmp(subcmd, "compose") == 0) {
            /* The headers are the dialog's; the editor holds the body only. */
            CDResult dlg;
            memset(&dlg, 0, sizeof(dlg));
            int cr = -1;
            if (compose_dialog(cfg, "New Message", NULL, NULL, NULL, &dlg))
                cr = cmd_compose_interactive(cfg, dlg.to, dlg.cc, dlg.bcc,
                                             dlg.subj, NULL, NULL, &dlg);
            rc = (cr == 0) ? EXIT_SUCCESS : EXIT_FAILURE;

        } else if (strcmp(subcmd, "send") == 0) {
            const char *to = NULL, *subject = NULL, *body_text = NULL;
            const char *attach_arr[8];
            int attach_count = 0;
            int send_args_ok = 1;
            for (int i = sub_i + 1; i < argc; i++) {
                int has_val = i + 1 < argc;
                if (strcmp(argv[i], "--to") == 0 && has_val) to = argv[++i];
                else if (strcmp(argv[i], "--subject") == 0 && has_val) subject = argv[++i];
                else if (strcmp(argv[i], "--body") == 0 && has_val) body_text = argv[++i];
                else if (strcmp(argv[i], "--batch") == 0) (void)0;
                else if (strcmp(argv[i], "--attach") == 0) {
                    if (!has_val) {
                        fprintf(stderr, "Error: --attach requires a file path.\n");
                        send_args_ok = 0;
                    } else if (attach_count < 8) {
                        attach_arr[attach_count++] = argv[++i];
                    } else {
                        fprintf(stderr, "Error: maximum 8 attachments allowed.\n");
                        send_args_ok = 0;
                    }
                }
            }
            if (!send_args_ok) {
                /* already reported */
            } else if (!to) {
                fprintf(stderr, "Error: --to is required for send.\n"
                                "Run 'email-tui send --help' for usage.\n");
            } else {
                const char *from = from_address(cfg);
                emc_message p = {.from = from, .to = to,
                                 .subject = subject   ? subject   : "",
                                 .body    = body_text ? body_text : "",
                                 .attachments = attach_count > 0 ? attach_arr : NULL,
                                 .attachment_count = attach_count};
                char *msg = NULL; size_t msg_len = 0;
                if (mail_compose(&p, &msg, &msg_len) != 0) {
                    fprintf(stderr, "Error: Failed to build message.\n");
                } else {
                    int sr = mail_send_wire(cfg, from, to, msg, msg_len);
                    free(msg);
                    if (sr == 0) {
                        printf("Message sent.\n");
                        rc = EXIT_SUCCESS;
                    } else {
                        fprintf(stderr, "Error: Send failed.\n");
                    }
                }
            }

        } else if (strcmp(subcmd, "reply") == 0) {
            const char *uid = NULL;
            for (int i = sub_i + 1; i < argc; i++) {
                if (argv[i][0] != '-') { uid = argv[i]; break; }
            }
            if (!uid) {
                fprintf(stderr, "Error: reply requires a UID argument.\n"
                                "Run 'email-tui reply --help' for usage.\n");
            } else {
                const char *folder = cfg->folder ? cfg->folder : "INBOX";
                int rr = cmd_reply(cfg, uid, folder);
                rc = (rr == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
            }
        }

        config_free(cfg);
        logger_close();
        return rc;
    }

    int page_size = detect_page_size();

    /* 5. Interactive TUI — navigation hierarchy:
     *   Accounts screen  (top, skipped on warm start if last_account is set)
     *     └─ Folder browser  (Enter on account; also Backspace from message list)
     *           └─ Message list  (Enter on folder)
     *   Backspace at folder-root → back to Accounts
     *   ESC anywhere → quit
     */
    int result = 0;
    int account_cursor = 0;  /* persists across re-entries to accounts screen */

    /* Restore account cursor position from last session. */
    {
        char *last = ui_pref_get_str("last_account");
        if (last) {
            int acount = 0;
            AccountEntry *alist = config_list_accounts(&acount);
            if (alist) {
                for (int i = 0; i < acount; i++) {
                    if (alist[i].cfg && alist[i].cfg->user &&
                        strcmp(alist[i].cfg->user, last) == 0) {
                        account_cursor = i;
                        break;
                    }
                }
                config_free_account_list(alist, acount);
            }
            free(last);
        }
    }

    const char *acc_flash = NULL;
    for (;;) {  /* outer: accounts screen */
        Config *sel_cfg = NULL;

        {
            int acc = email_service_account_interactive(&sel_cfg, &account_cursor,
                                                        acc_flash);
            acc_flash = NULL;
            if (acc == 0) break;  /* ESC/quit */
            if (acc == 3) {
                /* 'n' → add new account via wizard */
                Config *new_cfg = setup_wizard_run();
                if (new_cfg) {
                    if (config_save_account(new_cfg) != 0)
                        fprintf(stderr, "Warning: Failed to save new account.\n");
                    config_free(new_cfg);
                } else {
                    acc_flash = "  Wizard aborted.";
                }
                continue;  /* re-display accounts screen */
            }
            if (!sel_cfg) continue;
            if (acc == 5) {
                /* '-' menu → renew the Gmail authorization of the account */
                acc_flash = tui_reauth_gmail(sel_cfg);
                config_free(sel_cfg);
                continue;
            }
            if (acc == 4) {
                /* 'i' → edit IMAP settings for selected account */
                if (setup_wizard_imap(sel_cfg) == 0) {
                    config_save_account(sel_cfg);
                    acc_flash = "  IMAP settings saved.";
                } else {
                    acc_flash = "  Cancelled — nothing was changed.";
                }
                config_free(sel_cfg);
                continue;  /* re-display accounts screen with updated info */
            }
            if (acc == 2) {
                /* 'e' → edit SMTP settings for selected account */
                if (setup_wizard_smtp(sel_cfg) == 0) {
                    config_save_account(sel_cfg);
                    acc_flash = "  SMTP settings saved.";
                } else {
                    acc_flash = "  Cancelled — nothing was changed.";
                }
                config_free(sel_cfg);
                continue;  /* re-display accounts screen with updated info */
            }
            /* acc == 1: Enter → open account */
        }

        local_store_init(sel_cfg->host, sel_cfg->user);

        /* Remember this as the last-used account for next startup */
        if (sel_cfg->user)
            ui_pref_set_str("last_account", sel_cfg->user);

        /* Per-account folder cursor: restore last used folder for this account */
        char fc_key[256];
        snprintf(fc_key, sizeof(fc_key), "folder_cursor_%s",
                 sel_cfg->user ? sel_cfg->user : "default");
        char *saved_folder = ui_pref_get_str(fc_key);

        const char *init_folder = (saved_folder && saved_folder[0])
                                  ? saved_folder
                                  : "__unread__";

        /* Open folder/label browser — user picks which folder/label to enter.
         * 'c' (compose) runs the dialog and re-enters the browser. */
        int go_up = 0;
        unsigned errors_before = logger_stderr_error_count();
        char *tui_folder = run_browser(sel_cfg, init_folder, &go_up);
        free(saved_folder);
        if (tui_folder && strncmp(tui_folder, "__search__:", 11) != 0)
            ui_pref_set_str(fc_key, tui_folder);  /* persist selected folder */

        if (!tui_folder && go_up == 0) {
            /* ctrl-c in the folder or label browser: out at once (EMAIL-190,
             * EMAIL-220); the label browser reads the local store only and has no
             * other way to end without a choice */
            config_free(sel_cfg);
            break;
        }
        if (!tui_folder && go_up <= 0) {
            /* Connection error or an unreadable folder list.  A specific error line
             * (login rejected, TLS failure, ...) already says why: print it
             * once and no generic block after it (EMAIL-105). */
            if (logger_stderr_error_count() != errors_before) {
                fprintf(stderr, "\n");
            } else {
                fprintf(stderr, "\n  Connection failed.\n\n");
                if (sel_cfg->gmail_mode) {
                    fprintf(stderr,
                        "  Possible causes:\n"
                        "  - OAuth2 credentials missing or expired\n"
                        "  - Network issue\n\n"
                        "  To fix: check GMAIL_CLIENT_ID and GMAIL_REFRESH_TOKEN in\n"
                        "    ~/.config/email-cli/accounts/%s/config.ini\n"
                        "  Run 'email-cli help gmail' for the setup guide.\n",
                        sel_cfg->user ? sel_cfg->user : "(unknown)");
                } else if (sel_cfg->host &&
                           (strstr(sel_cfg->host, "gmail.com") ||
                            strstr(sel_cfg->host, "google.com") ||
                            strstr(sel_cfg->host, "googlemail.com"))) {
                    fprintf(stderr,
                        "  Gmail is not supported via IMAP in email-cli.\n\n"
                        "  To fix: delete this account ('d' on accounts screen) and\n"
                        "  re-add it ('n') as Gmail type (option 2), which uses the\n"
                        "  Gmail API with OAuth2 instead of IMAP.\n\n"
                        "  Run 'email-cli help gmail' for the setup guide.\n");
                } else {
                    fprintf(stderr,
                        "  Possible causes:\n"
                        "  - Wrong password or username\n"
                        "  - Server requires app-specific password (e.g. Gmail with 2FA)\n"
                        "  - Server address or port is incorrect\n"
                        "  - Network issue\n\n"
                        "  To fix: press 'i' on accounts screen to edit IMAP settings,\n"
                        "  or delete and re-add the account with 'd' then 'n'.\n");
                }
            }
            fprintf(stderr, "\n  Press any key to return to accounts...\n");
            fflush(stderr);
            {
                TermRawState *_r = terminal_raw_enter();
                terminal_idle_mark(STDIN_FILENO);
                char _c; ssize_t _n = read(STDIN_FILENO, &_c, 1); (void)_n;
                terminal_raw_exit(&_r);
            }
            config_free(sel_cfg);
            continue;
        }
        if (go_up > 0) {
            /* Backspace at folder root → back to accounts screen */
            config_free(sel_cfg);
            continue;
        }

        int back_to_accounts = 0;
        int resume_at = 0;      /* 1-based message to put the cursor on again */
        for (;;) {  /* inner: message list + folder browser */
            EmailListOpts opts = {0};
            opts.folder = tui_folder;
            opts.limit  = page_size;
            opts.pager  = 1;
            opts.offset = resume_at;
            resume_at   = 0;
            int ret = email_service_list(sel_cfg, &opts);
            /* After a compose, a reply, a forward, U or the rules editor the list
             * comes back with the cursor where it was (EMAIL-186). */
            if (ret == 2 || ret == 3 || ret == 4 || ret == 5 || ret == 6 || ret == 7)
                resume_at = opts.cursor_out;
            if (ret == 1) {
                /* Backspace from message list → folder/label browser */
                char *sel = run_browser(sel_cfg, tui_folder, &go_up);
                free(tui_folder);
                tui_folder = sel;
                if (tui_folder && strncmp(tui_folder, "__search__:", 11) != 0)
                    ui_pref_set_str(fc_key, tui_folder);  /* persist new folder */
                if (go_up > 0) {
                    /* Backspace at folder root → back to accounts */
                    back_to_accounts = 1;
                    break;
                }
                if (!tui_folder) break;  /* ESC from folder browser → quit */
            } else if (ret == 2) {
                /* 'c' → compose new message via pre-compose dialog */
                CDResult dlg = {0};
                if (compose_dialog(sel_cfg, "New Message", NULL, NULL, NULL, &dlg)) {
                    cmd_compose_interactive(sel_cfg, dlg.to, dlg.cc, dlg.bcc,
                                            dlg.subj, NULL, NULL, &dlg);
                    /* Pause so the user can read the send result before the
                     * list re-renders and clears the screen.  A cancelled
                     * dialog has nothing to read (EMAIL-222). */
                    pause_return_to_inbox();
                }
            } else if (ret == 3) {
                /* 'r' → reply to current message */
                const char *af = opts.action_folder[0] ? opts.action_folder : tui_folder;
                if (cmd_reply(sel_cfg, opts.action_uid, af) != CMD_DIALOG_CANCELLED)
                    pause_return_to_inbox();
            } else if (ret == 4) {
                /* background sync finished → re-list to show new messages */
                continue;
            } else if (ret == 7) {
                /* 'l' → rules editor */
                rules_tui_editor(sel_cfg);
                continue;
            } else if (ret == 5) {
                /* 'F' → forward current message */
                {
                    const char *af = opts.action_folder[0] ? opts.action_folder : tui_folder;
                    if (cmd_forward(sel_cfg, opts.action_uid, af) != CMD_DIALOG_CANCELLED)
                        pause_return_to_inbox();
                }
            } else if (ret == 6) {
                /* 'A' → reply-all */
                {
                    const char *af = opts.action_folder[0] ? opts.action_folder : tui_folder;
                    if (cmd_reply_all(sel_cfg, opts.action_uid, af) != CMD_DIALOG_CANCELLED)
                        pause_return_to_inbox();
                }
            } else if (ret < 0) {
                /* Connection or command failed — show actionable advice */
                fprintf(stderr, "\n  Operation failed. Check the error above.\n"
                                "  Press 'i' on accounts screen to edit IMAP settings.\n\n"
                                "  Press any key to return to accounts...\n");
                fflush(stderr);
                {
                    TermRawState *_r = terminal_raw_enter();
                    terminal_idle_mark(STDIN_FILENO);
                    char _c; ssize_t _n = read(STDIN_FILENO, &_c, 1); (void)_n;
                    terminal_raw_exit(&_r);
                }
                back_to_accounts = 1;
                break;
            } else {
                /* ret == 0: normal quit (ESC/q) */
                result = 0;
                break;
            }
        }
        free(tui_folder);
        config_free(sel_cfg);
        if (!back_to_accounts) break;  /* ESC/quit → exit outer loop too */
    }

    /* 6. Cleanup */
    config_free(cfg);
    logger_close();

    return result >= 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
