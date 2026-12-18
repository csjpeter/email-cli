/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The accounts screen. */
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

/* The counts of the store selected now (see get_account_totals()). */
static void count_selected_store(const Config *cfg, int *unseen_out, int *flagged_out) {
    if (cfg->gmail_mode) {
        /* Gmail: count from local label index files */
        *unseen_out  = label_idx_count("UNREAD");
        *flagged_out = label_idx_count("STARRED");
        return;
    }
    if (!cfg->host) return;
    int fcount = 0;
    char **flist = local_folder_list_load(&fcount, NULL);
    if (!flist) return;
    for (int i = 0; i < fcount; i++) {
        int total = 0, unseen = 0, flagged = 0;
        manifest_count_folder(flist[i], &total, &unseen, &flagged);
        *unseen_out  += unseen;
        *flagged_out += flagged;
        free(flist[i]);
    }
    free(flist);
}

/**
 * Sum unread and flagged counts across all locally-cached folders for one
 * account.  The store of @p cfg is selected for the count and the one
 * selected before is selected back (EMAIL-347: no switch hidden from the
 * caller).  A store that cannot be opened counts 0.
 */
void get_account_totals(const Config *cfg, int *unseen_out, int *flagged_out) {
    if (!unseen_out || !flagged_out) return;     /* no memory for the totals */
    *unseen_out = 0; *flagged_out = 0;
    if (!cfg) return;
    LocalStore *st = local_store_open(cfg->host, cfg->user, NULL, 0);
    if (!st) return;
    LocalStore *prev = local_store_current();
    local_store_use(st);
    count_selected_store(cfg, unseen_out, flagged_out);
    local_store_use(prev);
    local_store_close(prev);
    local_store_close(st);
}

/** Print one account row; cursor=1 draws the selection arrow. */
/**
 * Format a URL for display, appending the default port if none is present.
 * defport is used when the URL has no ":port" after the host.
 */
void fmt_url_with_port(const char *url, int defport, char *out, size_t size) {
    if (!url || !url[0]) { out[0] = '\0'; return; }
    const char *proto_end = strstr(url, "://");
    const char *host = proto_end ? proto_end + 3 : url;
    if (strchr(host, ':')) {
        /* Port already present in URL */
        snprintf(out, size, "%s", url);
    } else {
        snprintf(out, size, "%s:%d", url, defport);
    }
}

/* The Server and Send-via texts of an account row.  *smtp_configured is 0
 * when an IMAP account has no SMTP host (the cell is shown dim). */
static void account_server_texts(const Config *cfg, char *server, size_t server_sz,
                                 char *smtp, size_t smtp_sz, int *smtp_configured) {
    /* Server: Gmail shows "Gmail API", IMAP shows host:port */
    if (cfg->gmail_mode) {
        snprintf(server, server_sz, "Gmail API");
        snprintf(smtp, smtp_sz, "Gmail API");
        *smtp_configured = 1;
        return;
    }
    fmt_url_with_port(cfg->host, 993, server, server_sz);
    *smtp_configured = cfg->smtp_host && cfg->smtp_host[0];
    if (!*smtp_configured) {
        snprintf(smtp, smtp_sz, "\u2014");
    } else if (cfg->smtp_port) {
        const char *proto_end = strstr(cfg->smtp_host, "://");
        const char *smtp_host_part = proto_end ? proto_end + 3 : cfg->smtp_host;
        if (strchr(smtp_host_part, ':'))
            snprintf(smtp, smtp_sz, "%s", cfg->smtp_host);
        else
            snprintf(smtp, smtp_sz, "%s:%d", cfg->smtp_host, cfg->smtp_port);
    } else {
        int defport = (strncmp(cfg->smtp_host, "smtps://", 8) == 0) ? 465 : 587;
        fmt_url_with_port(cfg->smtp_host, defport, smtp, smtp_sz);
    }
}

void accounts_cell(void *ctx, int i, int col, tui_table_cell *cell) {
    const AccountsModel *m = ctx;
    const Config *cfg = m->accounts[i].cfg;
    char buf[256], server[256], smtp[256];
    int smtp_configured;
    account_server_texts(cfg, server, sizeof(server), smtp, sizeof(smtp),
                         &smtp_configured);
    switch (col) {
    case 0: fmt_thou(buf, sizeof(buf), m->unseen[i]);  break;
    case 1: fmt_thou(buf, sizeof(buf), m->flagged[i]); break;
    case 2: snprintf(buf, sizeof(buf), "%s", cfg->user ? cfg->user : "(unknown)"); break;
    case 3: snprintf(buf, sizeof(buf), "%s", cfg->gmail_mode ? "Gmail" : "IMAP"); break;
    case 4: snprintf(buf, sizeof(buf), "%s", server); break;
    default: snprintf(buf, sizeof(buf), "%s", smtp);
        tui_table_cell_put(cell, buf,
            smtp_configured ? TUI_STYLE_DEFAULT : tui_style_attrs(TUI_ATTR_DIM));
        return;
    }
    tui_table_cell_put(cell, buf, TUI_STYLE_DEFAULT);
}

AccountsOutcome email_service_account_interactive(Config **cfg_out, int *cursor_inout,
                                      const char *flash_msg) {
    *cfg_out = NULL;
    RAII_TERM_RAW TermRawState *tui_raw = terminal_raw_enter();
    (void)tui_raw;

    int cursor = (cursor_inout && *cursor_inout > 0) ? *cursor_inout : 0;
    char flash_note[600] = "";
    /* The message handed in is the result of an action just done (a wizard,
     * a dialog): a new notice, even when it repeats the last one. */
    if (flash_msg && *flash_msg) status_line_notice_forget();

    for (;;) {
        /* Reload account list on every iteration (list may change after add/delete) */
        int count = 0;
        AccountEntry *accounts = config_list_accounts(&count);

        int trows = terminal_rows();
        int tcols = terminal_cols();
        if (trows <= 0) trows = 24;
        if (tcols <= 0) tcols = 80;
        if (cursor >= count) cursor = count > 0 ? count - 1 : 0;

        /* Compute unread/flagged totals for each account (local manifests only) */
        int *acc_unseen  = calloc(count > 0 ? (size_t)count : 1, sizeof(int));
        int *acc_flagged = calloc(count > 0 ? (size_t)count : 1, sizeof(int));
        for (int i = 0; i < count; i++)
            get_account_totals(accounts[i].cfg, &acc_unseen[i], &acc_flagged[i]);

        AccountsModel am = { accounts, acc_unseen, acc_flagged };
        tui_table_model model = { NULL, accounts_cell, &am };
        tui_table tbl;
        tui_table_init(&tbl, EVD_ACCOUNTS_COLS, 6, &model);
        tbl.flags |= TUI_TABLE_RULER;
        tui_table_set_count(&tbl, count);
        tui_table_select(&tbl, cursor);
        if (count == 0)
            tui_table_set_message(&tbl, "No accounts configured.", TUI_STYLE_DEFAULT);

        char cl[128];
        snprintf(cl, sizeof(cl), "  Email Accounts (%d)", count);
        tui_frame_draw_table(cl, &tbl, trows, tcols, 0, NULL, NULL);

        {
            tui_statusline_hint h[10];
            int nh = 0;
            #define HINT(k, l, p) do { h[nh].key = (k); h[nh].label = (l); h[nh].priority = (p); nh++; } while (0)
            HINT("j/k", "select", 60);
            HINT("Enter", "open", 90);
            HINT("n", "add", 50);
            HINT("d", "delete", 45);
            HINT("i", "IMAP", 40);
            HINT("e", "SMTP", 40);
            if (count > 0 && accounts[cursor].cfg->gmail_mode)
                HINT("-", "actions", 40);
            HINT("ESC", "quit", SL_PRIO_KEEP);
            nh = status_line_log_hint(h, nh, 45);  /* the log and its counts (EMAIL-325) */
#undef HINT
            status_line_draw(trows, tcols, h, nh, "?", count > 0 ? cursor + 1 : 0,
                             count, flash_msg);
        }

        TermKey key = terminal_read_key();
        fprintf(stderr, "\r\033[K"); fflush(stderr);
        if (key != TERM_KEY_IGNORE || terminal_last_printable())
            flash_msg = NULL;          /* the notice lives until the next key */

        int ch = terminal_last_printable();
        if (key == TERM_KEY_IGNORE && ch == 'j') key = TERM_KEY_NEXT_LINE;  /* EMAIL-175 */
        if (key == TERM_KEY_IGNORE && ch == 'k') key = TERM_KEY_PREV_LINE;

#define ACC_FREE() do { free(acc_unseen); free(acc_flagged); \
                        config_free_account_list(accounts, count); } while(0)

        /* The top-level view: Esc and q quit, Backspace never (EMAIL-285). */
        if (key == TERM_KEY_QUIT || key == TERM_KEY_ESC || ch == 'q') {
            if (cursor_inout) *cursor_inout = cursor;
            ACC_FREE(); return ACCOUNTS_QUIT;
        }
        if (key == TERM_KEY_BACK) {
            /* Backspace has no meaning at the top-level accounts screen; ignore. */
            ACC_FREE(); continue;
        }
        if (key == TERM_KEY_HOME) {
            cursor = 0;
            ACC_FREE(); continue;
        }
        if (key == TERM_KEY_END) {
            cursor = count > 0 ? count - 1 : 0;
            ACC_FREE(); continue;
        }
        if (key == TERM_KEY_NEXT_LINE) {
            if (cursor < count - 1) cursor++;
            ACC_FREE(); continue;
        }
        if (key == TERM_KEY_PREV_LINE) {
            if (cursor > 0) cursor--;
            ACC_FREE(); continue;
        }
        /* EMAIL-159: PgDn/PgUp move by the visible rows, as in the other lists */
        if (key == TERM_KEY_NEXT_PAGE) {
            int page = (trows > 5) ? trows - 5 : 3;
            cursor += page;
            if (cursor > count - 1) cursor = count > 0 ? count - 1 : 0;
            ACC_FREE(); continue;
        }
        if (key == TERM_KEY_PREV_PAGE) {
            int page = (trows > 5) ? trows - 5 : 3;
            cursor -= page;
            if (cursor < 0) cursor = 0;
            ACC_FREE(); continue;
        }
        if (key == TERM_KEY_ENTER && count > 0) {
            if (cursor_inout) *cursor_inout = cursor;
            *cfg_out = accounts[cursor].cfg;
            accounts[cursor].cfg = NULL; /* transfer ownership */
            ACC_FREE(); return ACCOUNTS_OPEN;
        }

        /* Printable keys */
        if (ch == '?') {
            static const char *help[][2] = {
                { "j / k",           "Move cursor down / up (also the arrows)" },
                { "PgUp / PgDn",      "Move cursor up / down"       },
                { "Home / End",       "First / last account"        },
                { "Enter",            "Open selected account"       },
                { "n",               "Add new account"             },
                { "d",               "Delete selected account"     },
                { "i",               "Edit IMAP for account"       },
                { "e",               "Edit SMTP for account"       },
                { "Esc / q",         "Quit (Backspace does nothing here)" },
                { "?",               "Show this help"              },
                { "L",               "The log: notices, warnings, errors" },
                { "-",               "Actions of a Gmail account"  },
            };
            int nhelp = (int)(sizeof(help)/sizeof(help[0]));
            if (!(count > 0 && accounts[cursor].cfg->gmail_mode)) nhelp--;
            show_help_popup(EKV_ACCOUNTS, "Accounts shortcuts", help, nhelp);
            ACC_FREE(); continue;
        }
        if (ch == 'L') {
            notice_log_view_run();                 /* the log (EMAIL-325) */
            ACC_FREE(); continue;
        }
        AccountsOutcome out = email_accounts_outcome_for_key(ch, count > 0);
        if (out == ACCOUNTS_ADD) {
            ACC_FREE(); return out;  /* caller runs setup wizard */
        }
        if (out != ACCOUNTS_STAY) {
            if (cursor_inout) *cursor_inout = cursor;
            *cfg_out = accounts[cursor].cfg;
            accounts[cursor].cfg = NULL;
            ACC_FREE(); return out;
        }
        if (ch == '-' && count > 0) {
            if (!accounts[cursor].cfg->gmail_mode) {
                snprintf(flash_note, sizeof(flash_note),
                         "  No actions for an IMAP account here (i, e edit its settings).");
                flash_msg = flash_note;
                status_line_notice_forget();   /* a new action: a new notice */
                ACC_FREE(); continue;
            }
            const char *tt[EA_COUNT] = { NULL };
            tt[EA_REAUTH] = accounts[cursor].name ? accounts[cursor].name : "?";
            if (ekeys_menu(EKV_ACCOUNTS_GMAIL, tt) == EA_REAUTH) {
                if (cursor_inout) *cursor_inout = cursor;
                *cfg_out = accounts[cursor].cfg;
                accounts[cursor].cfg = NULL;
                ACC_FREE(); return ACCOUNTS_REAUTH;  /* caller renews the authorization */
            }
            ACC_FREE(); continue;
        }
        if (ch == 'd' && count > 0) {
            const char *name = accounts[cursor].name;

            /* Deleting an account takes a confirmation: y or Y deletes, any
             * other key keeps it. */
            {
                char ask[512];
                snprintf(ask, sizeof(ask), "  Delete account %s? (y/N)",
                         name ? name : "?");
                print_infoline(trows, tcols, ask);
                TermKey ck = terminal_read_key();
                int cch = terminal_last_printable();
                fprintf(stderr, "\r\033[K"); fflush(stderr);
                if (!(ck == TERM_KEY_IGNORE && (cch == 'y' || cch == 'Y'))) {
                    snprintf(flash_note, sizeof(flash_note),
                             "  Account %s kept.", name ? name : "?");
                    flash_msg = flash_note;
                    status_line_notice_forget();   /* a new action: a new notice */
                    ACC_FREE();
                    continue;
                }
            }

            /* Compute local data directory (NOT deleted) */
            const char *data_base = platform_data_dir();
            char data_path[2048] = "";
            if (data_base && name && name[0])
                snprintf(data_path, sizeof(data_path),
                         "%s/email-cli/accounts/%s", data_base, name);

            RAII_STRING char *why = NULL;
            if (config_delete_account_why(name, &why) != 0) {
                snprintf(flash_note, sizeof(flash_note), "  Could not remove account %.60s: %.300s", name, config_why(why));
                flash_msg = flash_note;
                status_line_notice_forget();   /* a new action: a new notice */
                ACC_FREE();
                continue;
            }
            ACC_FREE();
            if (cursor > 0) cursor--;

            /* Preservation notice: the next redraw owns the last row, so the
             * notice goes out as the status line message (EMAIL-141). */
            if (data_path[0]) {
                snprintf(flash_note, sizeof(flash_note),
                         "  Account removed. Local messages preserved: %.500s", data_path);
                flash_msg = flash_note;
                status_line_notice_forget();   /* a new action: a new notice */
            }
            continue;  /* re-render */
        }

        ACC_FREE();
    }
#undef ACC_FREE
}
