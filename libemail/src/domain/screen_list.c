/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The message list: the batch table and the interactive screen. */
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
 * The TUI screen of a list with no message: the title bar, the column
 * headings, "(empty)" and the keys that still work: Esc, q and Backspace go
 * back, ctrl-c quits, '-' opens the sync menu, '?' the help, c composes, U
 * lists again and l opens the rules editor.
 *
 * @param v  The folder, its display name, the note appended to the title bar
 *           (the no-cache advice, or NULL) and the processes the sync menu
 *           starts (NULL: the real ones).
 * @return 1 back, 0 quit, 2 compose, 4 refresh, 7 rules editor.
 */
typedef struct {
    const char *folder;
    const char *folder_display;
    const char *note;
    const PlatformProcessPort *proc;
} EmptyListView;

static EmailListOutcome list_empty_screen(const Config *cfg, const EmptyListView *v) {
    const char *folder = v->folder, *folder_display = v->folder_display, *note = v->note;
    RAII_TERM_RAW TermRawState *tui_raw = terminal_raw_enter();
    int in_trash = cfg->gmail_mode && strcmp(folder, "_trash") == 0;
    for (;;) {
        int tcols = terminal_cols(); int trows = terminal_rows();
        if (tcols <= 0) tcols = 80;
        if (trows <= 0) trows = 24;
        /* The columns take 30 characters beside Subject and From; one more is
         * left so that the rule never reaches the last column (EMAIL-189). */
        int avail = tcols - 31; if (avail < 40) avail = 40;
        int subj_w = avail * 3 / 5, from_w = avail - subj_w;
        printf("\033[H\033[2J");
        char cl[512];
        snprintf(cl, sizeof(cl), "  0 of 0 message(s) in %s (0 unread) [%s].%s",
                 folder_display, cfg->user ? cfg->user : "?", note ? note : "");
        printf("\033[1;1H" TUI_HDR_ON "%s", cl);
        int used = visible_line_cols(cl, cl + strlen(cl));
        for (int p = used; p < tcols; p++) putchar(' ');
        printf("\033[0m");
        printf("\033[3;1H  %-16s  %-6s  %-*s  %s\n",
               "Date", "Sts", subj_w, "Subject", "From");
        printf("  ");
        print_dbar(16); printf("  ══════  ");
        print_dbar(subj_w); printf("  "); print_dbar(from_w); printf("\n");
        /* Say what fills the list (EMAIL-207). */
        const char *fills = in_trash ? "d on a message moves it here."
                          : (cfg->gmail_mode && strcmp(folder, "_nolabel") == 0)
                            ? "The Archive action of the - menu files a message here."
                            : "U lists again after a sync.";
        printf("\n  \033[2m(empty)\033[0m  %s\n", fills);
        fflush(stdout);
        list_status_line(trows, tcols, cfg->gmail_mode, in_trash, 0, 0, 0, NULL);

        TermKey key = terminal_read_key();
        if (key == TERM_KEY_BACK || key == TERM_KEY_ESC || key == TERM_KEY_LEFT ||
            (key == TERM_KEY_IGNORE && (terminal_last_printable() == 'q' ||
                                        terminal_last_printable() == 'h')))
            return LIST_BACK;     /* back (Esc, q, Backspace, Left, h) */
        if (key == TERM_KEY_QUIT) return LIST_QUIT;   /* ctrl-c: quit at once */
        if (key != TERM_KEY_IGNORE) continue;
        int ch = terminal_last_printable();
        EmailListOutcome out = email_list_outcome_for_key(ch);
        if (out != LIST_STAY && !email_list_outcome_needs_message(out)) return out;
        if (ch == '-') sync_menu(cfg, folder, folder_display, v->proc);
        if (ch == '?')
            ekeys_help(list_view_for(cfg, folder),
                       cfg->gmail_mode ? "Message list shortcuts (Gmail)"
                                       : "Message list shortcuts");
        if (ch == 'H' && history_view_run(cfg, NULL) < 0) return LIST_QUIT;   /* recent changes */
        if (ch == 'L') notice_log_view_run();                         /* the log */
    }
}

/* Nothing is cached for this view: say so, and in the TUI offer a sync.
 *
 * Shared by the IMAP manifest branch and the Gmail label-index branch — both
 * can legitimately find an empty cache, and the advice (run email-sync) is the
 * same either way; only the artifact they looked in differs.  Returns the same
 * codes as email_service_list(): 0 quit, 1 back, 4 refresh, 7 rules editor. */
static EmailListOutcome list_empty_cache_view(const Config *cfg, const EmailListOpts *opts,
                                 const char *folder, const char *folder_display) {
    if (!opts->pager) {
        if (opts->json) {
            /* JSON mode must always emit one parseable document; the
             * advice goes to stderr so stdout stays machine-readable. */
            printf("[\n]\n");
            fprintf(stderr,
                    "No cached data for %s. Run 'email-sync' first.\n", folder);
        } else {
            printf("No cached data for %s. Run 'email-cli sync' first.\n", folder);
        }
        return 0;
    }
    return list_empty_screen(cfg, &(EmptyListView){ folder, folder_display,
                             "  ⚠ No cached data — run 'email-sync'", opts->proc });
}

/* The start of a list: the account's store opened (the right account's
 * manifests and header cache, whichever was selected before), and the
 * --columns / --sort of the batch table resolved (a bad name is a usage
 * error, found before any work; the TUI has no such options). */
static int list_begin(const Config *cfg, const EmailListOpts *opts,
                      CliColumns *out_sel, CliSort *out_sort) {
    if (store_open(cfg) != 0) return -1;
    cli_columns_all(LIST_OUT_NCOLS, out_sel);
    out_sort->n = 0;
    if (opts->pager) return 0;
    return cli_out_resolve(list_out_cols, LIST_OUT_NCOLS, out_sel, out_sort);
}

EmailListOutcome email_service_list(const Config *cfg, EmailListOpts *opts) {
    CliColumns out_sel;
    CliSort out_sort;
    if (list_begin(cfg, opts, &out_sel, &out_sort) != 0) return LIST_ERROR;
    const int out_spec = !opts->pager && cli_out_requested();

    const char *raw_folder = opts->folder ? opts->folder : cfg->folder;

    /* Normalise to the server-canonical name so the manifest key matches
     * what sync stored (e.g. config "Inbox" → server "INBOX"). */
    RAII_STRING char *folder_canonical = resolve_folder_name_dup(raw_folder);
    const char *folder = folder_canonical ? folder_canonical : raw_folder;

    /* Gmail: if the folder value looks like a display name rather than a label ID,
     * try to resolve it to the underlying ID via the local label name cache. */
    RAII_STRING char *gmail_resolved_id = NULL;
    if (cfg->gmail_mode && folder) {
        gmail_resolved_id = local_gmail_label_id_lookup(folder);
        if (gmail_resolved_id)
            folder = gmail_resolved_id;
    }

    /* Friendly display name for the folder/label (used in status bar).
     * For Gmail user labels: look up display name from ID.
     * For virtual (underscore) labels: use a human-readable name.
     * For IMAP or system labels: use the ID as-is. */
    RAII_STRING char *folder_display_alloc = NULL;
    if (cfg->gmail_mode && folder)
        folder_display_alloc = local_gmail_label_name_lookup(folder);
    const char *folder_display = folder_display_alloc ? folder_display_alloc : folder;
    /* Virtual label display names (not in gmail_label_names) */
    if (cfg->gmail_mode && folder && !folder_display_alloc) {
        if (strcmp(folder, "_nolabel") == 0) folder_display = "Archive";
        else if (strcmp(folder, "_trash")   == 0) folder_display = "Trash";
        else if (strcmp(folder, "_spam")    == 0) folder_display = "Spam";
    }

    EmailListOutcome list_result = LIST_QUIT;

    /* Virtual cross-folder views for IMAP (aggregate all manifests by flag) */
    int is_virtual_flags = 0;
    int virtual_flag_mask = 0;
    if (!cfg->gmail_mode && folder) {
        if (strcmp(folder, "__unread__")    == 0) { is_virtual_flags = 1; virtual_flag_mask = MSG_FLAG_UNSEEN;    folder_display = "Unread";    }
        if (strcmp(folder, "__flagged__")   == 0) { is_virtual_flags = 1; virtual_flag_mask = MSG_FLAG_FLAGGED;   folder_display = "Flagged";   }
        if (strcmp(folder, "__junk__")      == 0) { is_virtual_flags = 1; virtual_flag_mask = MSG_FLAG_JUNK;      folder_display = "Junk";      }
        if (strcmp(folder, "__phishing__")  == 0) { is_virtual_flags = 1; virtual_flag_mask = MSG_FLAG_PHISHING;  folder_display = "Phishing";  }
        if (strcmp(folder, "__answered__")  == 0) { is_virtual_flags = 1; virtual_flag_mask = MSG_FLAG_ANSWERED;  folder_display = "Answered";  }
        if (strcmp(folder, "__forwarded__") == 0) { is_virtual_flags = 1; virtual_flag_mask = MSG_FLAG_FORWARDED; folder_display = "Forwarded"; }
        /* Mask 0 = no flag requirement, i.e. every cached message in every
         * folder — the cross-folder counterpart of a plain folder listing. */
        if (strcmp(folder, "__all__")       == 0) { is_virtual_flags = 1; virtual_flag_mask = 0;                    folder_display = "All mail";  }
    }

    /* Cross-folder content search: folder = "__search__:<scope>:<query>" */
    int   is_virtual_search = 0;
    int   search_scope      = 0;
    char  search_query[256] = "";
    char  search_display[320] = "";
    if (folder && strncmp(folder, "__search__:", 11) == 0) {
        is_virtual_search = 1;
        search_scope = (folder[11] >= '0' && folder[11] <= '3') ? (folder[11] - '0') : 0;
        snprintf(search_query, sizeof(search_query), "%s",
                 (strlen(folder) > 13) ? folder + 13 : "");
        static const char *snames[] = {"Subject","From","To","Body"};
        snprintf(search_display, sizeof(search_display),
                 "Search: \"%s\" [%s]", search_query, snames[search_scope]);
        folder_display = search_display;
    }

    /* Load manifest (or build synthetic manifest for virtual views) */
    Manifest *manifest = NULL;
    if (is_virtual_flags) {
        manifest = manifest_load_all_with_flag(virtual_flag_mask);
        if (!manifest) return LIST_ERROR;
    } else if (is_virtual_search) {
        manifest = calloc(1, sizeof(Manifest));
        if (!manifest) return LIST_ERROR;
    } else {
        manifest = manifest_load(folder);
        if (!manifest) {
            manifest = calloc(1, sizeof(Manifest));
            if (!manifest) return LIST_ERROR;
        }
    }

    int show_count = 0;
    int unseen_count = 0;
    MsgEntry *entries = NULL;

    /* Shared mail client — populated in online mode, NULL in cron mode.
     * Kept alive for the full rendering loop so header fetches reuse it. */
    EMC_AUTO_CLOSE emc_client *list_mc = NULL;

    if (is_virtual_flags) {
        /* ── Virtual Unread/Flagged: local manifest aggregate (always cache-only).
         * Each entry carries its source folder so Enter, 'n', etc. can route
         * back to the correct per-folder manifest and IMAP SELECT. */
        SearchResult *fr = NULL;
        int fr_count = 0;
        local_flag_search(virtual_flag_mask, &fr, &fr_count);
        show_count = fr_count;
        entries = calloc((size_t)(fr_count > 0 ? fr_count : 1), sizeof(MsgEntry));
        if (!entries) { if (fr) free(fr); manifest_free(manifest); return LIST_ERROR; }
        for (int i = 0; i < fr_count; i++) {
            memcpy(entries[i].uid, fr[i].uid, 17);
            snprintf(entries[i].folder, sizeof(entries[i].folder), "%s", fr[i].folder);
            entries[i].flags = fr[i].flags;
            entries[i].epoch = fr[i].date ? parse_manifest_date(fr[i].date) : 0;
            manifest_upsert(manifest, fr[i].uid,
                            fr[i].from, fr[i].subject, fr[i].date, fr[i].flags);
            fr[i].from = fr[i].subject = fr[i].date = NULL;
            if (entries[i].flags & MSG_FLAG_UNSEEN) unseen_count++;
        }
        free(fr);
    } else if (is_virtual_search) {
        /* ── Cross-folder content search (always local data) ────────────── */
        SearchResult *sr = NULL;
        int sr_count = 0;
        local_search(search_query, search_scope, cfg->gmail_mode, &sr, &sr_count);
        show_count = sr_count;
        entries = calloc((size_t)(sr_count > 0 ? sr_count : 1), sizeof(MsgEntry));
        if (!entries) { local_search_free(sr, sr_count); manifest_free(manifest); return LIST_ERROR; }
        for (int i = 0; i < sr_count; i++) {
            memcpy(entries[i].uid, sr[i].uid, 17);
            snprintf(entries[i].folder, sizeof(entries[i].folder), "%s", sr[i].folder);
            entries[i].flags = sr[i].flags;
            entries[i].epoch = sr[i].date ? parse_manifest_date(sr[i].date) : 0;
            /* Transfer ownership of strings to manifest; null them in sr so free() is safe */
            manifest_upsert(manifest, sr[i].uid,
                            sr[i].from, sr[i].subject, sr[i].date, sr[i].flags);
            sr[i].from = sr[i].subject = sr[i].date = NULL;
            if (entries[i].flags & MSG_FLAG_UNSEEN) unseen_count++;
        }
        local_search_free(sr, sr_count);
    } else if (cfg->sync_interval > 0 && !cfg->gmail_mode) {
        /* ── IMAP cron / cache-only mode: serve entirely from manifest ───
         *
         * Manifests are an IMAP-side artifact: gmail_sync.c writes
         * labels/<label>.idx and headers/<uid>.hdr, never a manifest.  Testing
         * sync_interval before gmail_mode therefore routed every Gmail account
         * with a cron sync into a branch reading a file nothing ever fills,
         * reporting "No cached data" over a fully populated store.  Storage
         * format follows the account type; only the refresh policy follows
         * sync_interval. */
        if (manifest->count == 0) {
            manifest_free(manifest);
            return list_empty_cache_view(cfg, opts, folder, folder_display);
        }
        show_count = manifest->count;
        entries = malloc((size_t)show_count * sizeof(MsgEntry));
        if (!entries) { manifest_free(manifest); return LIST_ERROR; }
        for (int i = 0; i < show_count; i++) {
            memcpy(entries[i].uid, manifest->entries[i].uid, 17);
            entries[i].folder[0] = '\0';
            entries[i].flags = manifest->entries[i].flags;
            entries[i].epoch = parse_manifest_date(manifest->entries[i].date);
        }
        for (int i = 0; i < show_count; i++)
            if (entries[i].flags & MSG_FLAG_UNSEEN) unseen_count++;
    } else if (cfg->gmail_mode) {
        /* ── Gmail offline mode: load from local .idx + .hdr cache ─────── */
        /* SPAM and TRASH are stored under underscore-prefixed local names */
        const char *idx_folder = folder;
        if (strcmp(folder, "TRASH") == 0) idx_folder = "_trash";
        else if (strcmp(folder, "SPAM") == 0) idx_folder = "_spam";

        char (*idx_uids)[17] = NULL;
        int idx_count = 0;
        label_idx_load(idx_folder, &idx_uids, &idx_count);

        /* The cross-folder flag views are an IMAP construct: Gmail expresses
         * the same thing as real labels, which the user selects by name.
         * Saying so beats advising a sync that would change nothing. */
        if (is_virtual_folder_name(folder)) {
            free(idx_uids);
            manifest_free(manifest);
            if (!opts->pager)
                fprintf(stderr,
                        "'%s' is an IMAP-only view. On Gmail use the label "
                        "itself, e.g. --folder UNREAD or --folder STARRED "
                        "('list-labels' shows them all).\n", folder);
            return LIST_BACK;
        }

        /* A missing or empty label index means the label was never synced —
         * the Gmail equivalent of an absent manifest, so give the same advice
         * rather than the flat "no messages" that suggests an empty mailbox.
         *
         * Batch output only: the TUI keeps rendering its normal empty view,
         * whose status bar carries the hints that belong to the label being
         * viewed (Trash offers u=restore, for one).  The generic panel would
         * drop them, and an empty Trash is an ordinary state, not a missing
         * cache. */
        if (idx_count == 0 && !opts->pager) {
            free(idx_uids);
            manifest_free(manifest);
            return list_empty_cache_view(cfg, opts, folder, folder_display);
        }

        /* Only include entries that have a cached .hdr file.
         * UIDs without a .hdr were never fully synced (e.g. sync was
         * interrupted, or they are stale data from a previous format).
         * Skip them silently; a run of email-sync will fetch them. */
        entries = malloc((size_t)(idx_count > 0 ? idx_count : 1) * sizeof(MsgEntry));
        if (!entries) { free(idx_uids); manifest_free(manifest); return LIST_ERROR; }
        show_count = 0;

        for (int i = 0; i < idx_count; i++) {
            /* .hdr format: from\tsubject\tdate\tlabels\tflags */
            char *hdr = local_hdr_load("", idx_uids[i]);
            if (!hdr) continue;   /* not yet synced — skip */

            MsgEntry *e = &entries[show_count];
            memcpy(e->uid, idx_uids[i], 17);
            e->folder[0] = '\0';
            e->flags = 0;
            e->epoch = 0;

            /* Split tab-separated fields */
            char *fields[5] = {0};
            fields[0] = hdr;
            int f = 1;
            for (char *p = hdr; *p && f < 5; p++) {
                if (*p == '\t') { *p = '\0'; fields[f++] = p + 1; }
            }
            const char *from = fields[0] ? fields[0] : "";
            const char *subj = fields[1] ? fields[1] : "";
            const char *date = fields[2] ? fields[2] : "";
            int flags = fields[4] ? atoi(fields[4]) : 0;
            e->flags = flags;
            e->epoch = parse_manifest_date(date);
            /* Populate manifest so the renderer can find from/subject/date.
             * manifest_upsert takes ownership of the strings, so strdup
             * them — the originals point into the hdr buffer freed below. */
            manifest_upsert(manifest, idx_uids[i], strdup(from), strdup(subj), strdup(date), flags);
            free(hdr);

            if (e->flags & MSG_FLAG_UNSEEN) unseen_count++;
            show_count++;
        }
        free(idx_uids);
    } else {
        /* ── IMAP online mode: contact the server ──────────────────────── */

        /* Fetch UNSEEN and ALL UID sets via a shared mail client connection. */
        list_mc = make_mail(cfg);
        if (!list_mc) {
            manifest_free(manifest);
            fprintf(stderr, "Failed to connect.\n");
            return LIST_ERROR;
        }
        if (emc_select(list_mc, folder) != 0) {
            manifest_free(manifest);
            fprintf(stderr, "Failed to select folder %s.\n", folder);
            return LIST_ERROR;
        }

        /* The flags by three searches; a refused flagged or done search
         * leaves that flag as the cache has it (EMAIL-343). */
        SyncFlags lf = { .screen = opts->pager };
        sync_flags_fetch(list_mc, folder, &lf);     /* a refusal is said by it */
        if (lf.unknown & MSG_FLAG_UNSEEN) {
            sync_flags_free(&lf);
            manifest_free(manifest);
            fprintf(stderr, "Failed to search mailbox.\n");
            return LIST_ERROR;
        }

        char (*all_uids)[17] = NULL;
        int  all_count = 0;
        if (emc_search(list_mc, EMC_SEARCH_ALL, &all_uids, &all_count) != 0) {
            sync_flags_free(&lf);
            manifest_free(manifest);
            fprintf(stderr, "Failed to search mailbox.\n");
            return LIST_ERROR;
        }
        /* Evict headers for messages deleted from the server */
        if (all_count > 0)
            local_hdr_evict_stale(folder, (const char (*)[17])all_uids, all_count);

        /* Remove entries for UIDs deleted from the server */
        if (all_count > 0)
            manifest_retain(manifest, (const char (*)[17])all_uids, all_count);

        show_count = all_count;

        if (show_count == 0) {
            manifest_free(manifest);
            sync_flags_free(&lf);
            free(all_uids);
            if (!opts->pager) {
                printf("No messages in %s.\n", folder_display);
                return LIST_QUIT;
            }
            return list_empty_screen(cfg, &(EmptyListView){ folder, folder_display, NULL, opts->proc });
        }

        /* Build tagged entry array */
        entries = malloc((size_t)show_count * sizeof(MsgEntry));
        if (!entries) { sync_flags_free(&lf); free(all_uids); manifest_free(manifest); return LIST_ERROR; }

        for (int i = 0; i < show_count; i++) {
            memcpy(entries[i].uid, all_uids[i], 17);
            entries[i].folder[0] = '\0';
            /* Try to get date from cached manifest (may be 0 if not yet fetched) */
            ManifestEntry *me = manifest_find(manifest, all_uids[i]);
            entries[i].flags = sync_flags_of(&lf, all_uids[i], me ? me->flags : -1);
            entries[i].epoch = me ? parse_manifest_date(me->date) : 0;
        }
        /* Compute unseen_count for the status line */
        for (int i = 0; i < show_count; i++)
            if (entries[i].flags & MSG_FLAG_UNSEEN) unseen_count++;
        sync_flags_free(&lf);
        free(all_uids);
    }

    if (show_count == 0) {
        manifest_free(manifest);
        free(entries);
        if (!opts->pager) {
            printf("No messages in %s.\n", folder_display);
            return LIST_QUIT;
        }
        return list_empty_screen(cfg, &(EmptyListView){ folder, folder_display, NULL, opts->proc });
    }

    /* Batch filters run before sorting and paging so that --limit/--offset and
     * the "N more message(s)" hint all refer to the filtered set. */
    show_count = apply_list_filters(manifest, entries, show_count, opts);

    /* Sort: unseen → flagged → rest, within each group newest (highest UID) first */
    qsort(entries, (size_t)show_count, sizeof(MsgEntry), cmp_uid_entry);

    int limit  = (opts->limit > 0) ? opts->limit : show_count;
    int cursor = (opts->offset > 1) ? opts->offset - 1 : 0;
    if (cursor >= show_count) cursor = 0;
    int wstart = cursor;   /* top of the visible window */
    /* The TUI resumes at the message the user left (EMAIL-186): the window
     * keeps it in the middle instead of at the top. */
    if (opts->pager && cursor > 0) {
        wstart = cursor - limit / 2;
        if (wstart < 0) wstart = 0;
    }

    /* Track entries with pending operations for immediate visual feedback.
     * pending_remove[i] = 1: row will be gone on next refresh (red strikethrough).
     *   Set by: 'D' (trash) only.
     * pending_label[i] = 1: label removed/archived, row may stay (yellow strikethrough).
     *   Set by: 'd' (remove current label), 'a' (archive).
     * pending_restore[i] = 1: row will leave this view on next refresh (green strikethrough).
     *   Set by: 'u' (untrash/restore), 't' label-picker unarchive.
     * Only allocated in TUI (pager) mode; always NULL in CLI/RO mode. */
    int *pending_remove  = opts->pager
                           ? calloc((size_t)(show_count > 0 ? show_count : 1), sizeof(int))
                           : NULL;
    int *pending_label   = opts->pager
                           ? calloc((size_t)(show_count > 0 ? show_count : 1), sizeof(int))
                           : NULL;
    int *pending_restore = opts->pager
                           ? calloc((size_t)(show_count > 0 ? show_count : 1), sizeof(int))
                           : NULL;
    /* Feedback message shown on the second-to-last row after each operation.
     * Cleared only when the list is re-opened (R/ESC/Backspace restart the view). */
    char feedback_msg[256] = "";
    /* An action of the '-' menu that asks for a line (move, add or remove a
     * label) runs after the view has been drawn again, so that no part of the
     * menu is left on the screen under the prompt (EMAIL-175). */
    EmailAction deferred_act = EA_NONE;

    /* ── Live filter state ──────────────────────────────────────────── */
    int   filter_active = 0;   /* filter bar is visible */
    int   filter_input  = 0;   /* typing mode (vs navigation mode) */
    int   filter_scope  = 0;   /* 0=Subject 1=From 2=To 3=Body 4=Since 5=Before */
    int   filter_dirty    = 0;   /* rebuild needed after next render */
    int   filter_scanning = 0;   /* body scan in progress (EMAIL-305): stepped by the loop */
    int   filter_scan_pos = 0;   /* next entry the body scan examines */
    char  filter_buf[256] = "";
    int  *fentries = opts->pager
                     ? calloc((size_t)(show_count > 0 ? show_count : 1), sizeof(int))
                     : NULL;
    int   fcount = show_count;
    if (fentries) { for (int _fi = 0; _fi < show_count; _fi++) fentries[_fi] = _fi; }

    /* Keep the terminal in raw mode for the entire interactive TUI.
     * Without this, each terminal_read_key() call would need to briefly enter
     * and exit raw mode per keystroke, which causes escape sequence echo and
     * ICANON buffering artefacts.  terminal_read_key() requires raw mode to
     * already be active — we enter it once here and exit at list_done. */
    RAII_TERM_RAW TermRawState *tui_raw = opts->pager
                                          ? terminal_raw_enter()
                                          : NULL;

    /* The TUI's table: columns, model and the marks of Space (EMAIL-86). */
    MsgListModel lmodel = { entries, NULL, manifest, pending_remove, pending_label,
                            pending_restore, 0 };
    tui_table_model ltmodel = { msglist_row, msglist_cell, &lmodel };
    tui_table ltbl;
    tui_table_init(&ltbl, EVD_LIST_COLS, 4, &ltmodel);
    ltbl.flags |= TUI_TABLE_RULER | TUI_TABLE_MARKS;
    tui_table_set_row_id(&ltbl, msglist_row_id, &lmodel);

    for (;;) {
        /* Number of rows visible under current filter (= show_count when no filter) */
        int disp_count = filter_active ? fcount : show_count;

        /* Effective row budget: filter bar occupies 2 rows (separator + input) */
        int eff_limit = (opts->pager && filter_active) ? limit - 2 : limit;
        if (eff_limit < 1) eff_limit = 1;

        /* Scroll window to keep cursor visible */
        if (cursor < wstart)                 wstart = cursor;
        if (cursor >= wstart + eff_limit)    wstart = cursor - eff_limit + 1;
        if (wstart < 0)                      wstart = 0;
        int wend = wstart + eff_limit;
        if (wend > disp_count)               wend = disp_count;

        /* Compute adaptive column widths.
         * email-tui (opts->pager==1): date+sts+subject+from, overhead=29
         * email-cli/ro (opts->pager==0): uid+date+sts+subject+from, overhead=47
         * Non-TTY CLI: two-pass — pre-load all entries, use max Subject width. */
        int is_tty   = isatty(STDOUT_FILENO);
        int tcols    = is_tty ? terminal_cols() : 0;
        int is_gmail = cfg->gmail_mode;
        int show_uid = !opts->pager;   /* UID column in CLI/RO mode, not TUI */
        /* Cross-folder views draw rows from several mailboxes; without the
         * folder the UID is not enough to open the message again. */
        int show_folder = !opts->pager && (is_virtual_flags || is_virtual_search);
        int overhead = show_uid ? 48 : 30;  /* 48 = 30 + uid(16) + sep(2) */
        if (show_folder) overhead += 22;    /* folder(20) + sep(2) */
        int subj_w, from_w;
        if (is_tty && !out_spec) {
            int avail = tcols - overhead;
            if (avail < 40) avail = 40;
            subj_w = avail * 3 / 5;
            from_w = avail - subj_w;
        } else {
            subj_w = 0;
            from_w = 0;
        }

        /* Non-TTY CLI mode: pre-load all entries to determine exact Subject column width.
         * This two-pass approach ensures Subject is padded consistently so From starts
         * at a predictable column — required for reliable batch/script processing. */
        int manifest_dirty = 0;
        if (!opts->pager && (!is_tty || out_spec)) {
            /* --sort needs the headers of every message, not only of the page */
            const int pre_from = out_sort.n > 0 ? 0 : wstart;
            const int pre_to   = out_sort.n > 0 ? show_count : wend;
            for (int i = pre_from; i < pre_to; i++) {
                ManifestEntry *cme = manifest_find(manifest, entries[i].uid);
                int need_dmarc  = cme && !(cme->flags & MSG_FLAG_DMARC_CHECKED);
                int need_attach = cme && !(cme->flags & MSG_FLAG_ATTACH_CHECKED);
                if (cme && !need_dmarc && !need_attach) continue;
                /* For Gmail: .hdr files use from\tsubject\tdate\tlabels\tflags format,
                 * not RFC 2822 headers — Content-Type/Authentication-Results are absent.
                 * Read the full local message instead (no network access needed). */
                char *hdrs;
                if (cfg->gmail_mode) {
                    hdrs = local_msg_load("", entries[i].uid);
                } else {
                    hdrs = list_mc
                           ? fetch_uid_headers_via(list_mc, folder, entries[i].uid)
                           : fetch_uid_headers_cached(cfg, folder, entries[i].uid);
                }
                if (!cme) {
                    /* New entry: full header parse */
                    char *fr_raw = hdrs ? mime_get_header(hdrs, "From")    : NULL;
                    char *fr     = fr_raw ? mime_decode_words(fr_raw)      : strdup("");
                    free(fr_raw);
                    char *su_raw = hdrs ? mime_get_header(hdrs, "Subject") : NULL;
                    char *su     = su_raw ? mime_decode_words(su_raw)      : strdup("");
                    free(su_raw);
                    char *dt_raw = hdrs ? mime_get_header(hdrs, "Date")    : NULL;
                    char *dt     = dt_raw ? mime_format_date(dt_raw)       : strdup("");
                    free(dt_raw);
                    char *ct_raw = hdrs ? mime_get_header(hdrs, "Content-Type") : NULL;
                    if (ct_raw && strcasestr(ct_raw, "multipart/mixed"))
                        entries[i].flags |= MSG_FLAG_ATTACH;
                    entries[i].flags |= MSG_FLAG_ATTACH_CHECKED;
                    free(ct_raw);
                    char *ar_raw = hdrs ? mime_get_header(hdrs, "Authentication-Results") : NULL;
                    int dmarc_st = mime_get_dmarc_status(ar_raw);
                    free(ar_raw);
                    if      (dmarc_st ==  1) entries[i].flags |= MSG_FLAG_DMARC_PASS;
                    else if (dmarc_st == -1) entries[i].flags |= MSG_FLAG_DMARC_FAIL;
                    if (dmarc_st != -2) entries[i].flags |= MSG_FLAG_DMARC_CHECKED;
                    free(hdrs);
                    manifest_upsert(manifest, entries[i].uid, fr, su, dt, entries[i].flags);
                } else {
                    /* Existing entry: update DMARC and/or attach bits from local cache */
                    if (need_attach) {
                        char *ct2 = hdrs ? mime_get_header(hdrs, "Content-Type") : NULL;
                        if (ct2 && strcasestr(ct2, "multipart/mixed"))
                            cme->flags |= MSG_FLAG_ATTACH;
                        cme->flags |= MSG_FLAG_ATTACH_CHECKED;
                        free(ct2);
                    }
                    char *ar_raw = hdrs ? mime_get_header(hdrs, "Authentication-Results") : NULL;
                    int dmarc_st = mime_get_dmarc_status(ar_raw);
                    free(ar_raw);
                    free(hdrs);
                    if      (dmarc_st ==  1) cme->flags |= MSG_FLAG_DMARC_PASS;
                    else if (dmarc_st == -1) cme->flags |= MSG_FLAG_DMARC_FAIL;
                    if (dmarc_st != -2) cme->flags |= MSG_FLAG_DMARC_CHECKED;
                    entries[i].flags = cme->flags;
                    /* Persist updated flags so next startup skips backfill */
                    if (cfg->gmail_mode)
                        local_hdr_update_flags("", entries[i].uid, cme->flags);
                }
                manifest_dirty = 1;
            }
            if (out_sort.n > 0) {
                ListOutCtx oc = { entries, manifest, folder };
                int *ord = malloc((size_t)show_count * sizeof *ord);
                MsgEntry *sorted = malloc((size_t)show_count * sizeof *sorted);
                if (ord && sorted) {
                    for (int i = 0; i < show_count; i++) ord[i] = i;
                    cli_sort_rows(ord, show_count, list_out_cols, &out_sort, list_out_cell, &oc);
                    for (int i = 0; i < show_count; i++) sorted[i] = entries[ord[i]];
                    memcpy(entries, sorted, (size_t)show_count * sizeof *sorted);
                }
                free(ord);
                free(sorted);
            }
            /* Compute max Subject display width across all visible entries */
            for (int i = wstart; i < wend; i++) {
                ManifestEntry *me = manifest_find(manifest, entries[i].uid);
                const char *sub = (me && me->subject) ? me->subject : "";
                int w = (int)visible_line_cols(sub, sub + strlen(sub));
                if (w > subj_w) subj_w = w;
            }
            from_w = 0; /* From is the last column — no right-padding needed */
        }

        char pager_hdr[512] = "";

        /* Count / status line — suppressed in JSON mode, where stdout must be
         * a single parseable document and nothing else. */
        if (!opts->json) {
            char cl[512];
            const char *suffix = list_status_suffix(
                bg_sync_done, bg_sync_running || sync_lock_holder(),
                is_gmail && strcmp(folder, "_trash") == 0);
            /* The account in brackets goes first when the line does not fit
             * (the Trash note must stay whole, EMAIL-205). */
            for (int with_user = 1; with_user >= 0; with_user--) {
                char acct[96] = "";
                if (with_user)
                    snprintf(acct, sizeof(acct), " [%s]", cfg->user ? cfg->user : "?");
                if (filter_active) {
                    static const char *scn[] = {"Subject","From","To","Body","Since","Before"};
                    snprintf(cl, sizeof(cl),
                             "  Showing %d of %d  [filter:%s]  %s (%d unread)%s.%s",
                             fcount, show_count, scn[filter_scope],
                             folder_display, unseen_count, acct, suffix);
                } else {
                    snprintf(cl, sizeof(cl),
                             "  %d-%d of %d message(s) in %s (%d unread)%s.%s",
                             wstart + 1, wend, show_count, folder_display,
                             unseen_count, acct, suffix);
                }
                if (!opts->pager || tcols <= 0 ||
                    visible_line_cols(cl, cl + strlen(cl)) <= tcols)
                    break;
            }
            if (opts->pager) {
                /* TUI mode: the header bar is drawn with the table */
                int nm = tui_table_marked_count(&ltbl);
                if (nm > 0) {
                    size_t cl_len = strlen(cl);
                    snprintf(cl + cl_len, sizeof(cl) - cl_len, "  [%d marked]", nm);
                }
                snprintf(pager_hdr, sizeof(pager_hdr), "%s", cl);
            } else {
                printf("%s\n\n", cl);
            }
        }
        if (out_spec && out_sel.set) {
            /* --columns: the named columns in the named order, one renderer
             * for the table and for --json (EMAIL-230). */
            ListOutCtx oc = { entries, manifest, folder };
            if (opts->json) {
                cli_json_print(list_out_cols, &out_sel, NULL, wstart, wend, list_out_cell, &oc);
            } else {
                cli_table_print(list_out_cols, &out_sel, NULL, wstart, wend, list_out_cell, &oc);
                if (wend < show_count)
                    printf("\n  -- %d more message(s) --  use --offset %d for next page\n",
                           show_count - wend, wend + 1);
            }
            fflush(stdout);
            if (manifest_dirty && !is_virtual_flags && !is_virtual_search)
                manifest_save(folder, manifest);
            break;
        }
        if (opts->json) {
            printf("[");
        } else if (!opts->pager) {
        if (show_uid && show_folder)
            printf("  %-16s  %-16s  %-6s  %-20s  %-*s  %s\n",
                   "UID", "Date", "Sts", "Folder", subj_w, "Subject", "From");
        else if (show_uid)
            printf("  %-16s  %-16s  %-6s  %-*s  %s\n",
                   "UID", "Date", "Sts", subj_w, "Subject", "From");
        else
            printf("  %-16s  %-6s  %-*s  %s\n",
                   "Date", "Sts", subj_w, "Subject", "From");
        printf("  ");
        if (show_uid) { print_dbar(16); printf("  "); }
        print_dbar(16); printf("  ");
        printf("\u2550\u2550\u2550\u2550\u2550\u2550  ");
        if (show_folder) { print_dbar(20); printf("  "); }
        print_dbar(subj_w > 0 ? subj_w : 30); printf("  ");
        print_dbar(from_w > 0 ? from_w : 40); printf("\n");
        }

        /* TUI: the rows are drawn by the table, one frame per fetched row so a
         * slow fetch shows progress, and a last frame when the window is full.
         * The table itself (its marks) lives across the iterations. */
        lmodel.fentries = (filter_active && fentries) ? fentries : NULL;
        int pager_frame = opts->pager && !opts->json;
        int pager_rows = terminal_rows();
        int pager_cols = terminal_cols();
        if (pager_rows <= 0) pager_rows = 24;
        if (pager_cols <= 0) pager_cols = 80;
        {
            int lw[4] = { 0, 0, 0, 0 };
            tui_table_widths(&ltbl, pager_cols, lw);
            lmodel.from_w = lw[3];
        }

        /* Data rows: fetch-on-demand + immediate render per row */
        int load_interrupted = 0;
        for (int i = wstart; i < wend; i++) {
            /* Map display index to original entries[] index */
            int ei = (filter_active && fentries) ? fentries[i] : i;
            /* Fetch into manifest if missing; always sync unseen flag */
            ManifestEntry *cached_me = manifest_find(manifest, entries[ei].uid);
            if (!cached_me) {
                /* Check for user interrupt before slow network fetch */
                if (opts->pager) {
                    struct pollfd pfd = {.fd = STDIN_FILENO, .events = POLLIN};
                    if (poll(&pfd, 1, 0) > 0) {
                        TermKey key = terminal_read_key();
                        if (key == TERM_KEY_BACK || key == TERM_KEY_ESC ||
                            (key == TERM_KEY_IGNORE &&
                             terminal_last_printable() == 'q')) {
                            list_result = LIST_BACK; load_interrupted = 1; break;
                        }
                        if (key == TERM_KEY_QUIT) {
                            list_result = LIST_QUIT; load_interrupted = 1; break;
                        }
                    }
                }
                const char *hf = entries[ei].folder[0] ? entries[ei].folder : folder;
                char *hdrs     = list_mc
                                 ? fetch_uid_headers_via(list_mc, hf, entries[ei].uid)
                                 : fetch_uid_headers_cached(cfg, hf, entries[ei].uid);
                char *fr_raw   = hdrs ? mime_get_header(hdrs, "From")    : NULL;
                char *fr       = fr_raw ? mime_decode_words(fr_raw)      : strdup("");
                free(fr_raw);
                char *su_raw   = hdrs ? mime_get_header(hdrs, "Subject") : NULL;
                char *su       = su_raw ? mime_decode_words(su_raw)      : strdup("");
                free(su_raw);
                char *dt_raw   = hdrs ? mime_get_header(hdrs, "Date")    : NULL;
                char *dt       = dt_raw ? mime_format_date(dt_raw)       : strdup("");
                free(dt_raw);
                /* Detect attachment and DMARC result from headers */
                char *ct_raw = hdrs ? mime_get_header(hdrs, "Content-Type") : NULL;
                if (ct_raw && strcasestr(ct_raw, "multipart/mixed"))
                    entries[ei].flags |= MSG_FLAG_ATTACH;
                entries[ei].flags |= MSG_FLAG_ATTACH_CHECKED;
                free(ct_raw);
                char *ar_raw2 = hdrs ? mime_get_header(hdrs, "Authentication-Results") : NULL;
                int dmarc_st2 = mime_get_dmarc_status(ar_raw2);
                free(ar_raw2);
                if      (dmarc_st2 ==  1) entries[ei].flags |= MSG_FLAG_DMARC_PASS;
                else if (dmarc_st2 == -1) entries[ei].flags |= MSG_FLAG_DMARC_FAIL;
                if (dmarc_st2 != -2) entries[ei].flags |= MSG_FLAG_DMARC_CHECKED;
                free(hdrs);
                manifest_upsert(manifest, entries[ei].uid, fr, su, dt, entries[ei].flags);
                manifest_dirty = 1;
            } else if (!(cached_me->flags & MSG_FLAG_DMARC_CHECKED) ||
                       !(cached_me->flags & MSG_FLAG_ATTACH_CHECKED)) {
                /* Cached entry needing DMARC and/or attach check.
                 * For Gmail: headers are in `from\tsubject\tdate\tlabels\tflags` format,
                 * not RFC 2822 — Content-Type/Authentication-Results are not available
                 * there.  Read from the full local message instead (no network).
                 * For IMAP: fall back to the per-folder header cache (may download
                 * if the header file is missing, but that is IMAP-normal). */
                char *hdrs2;
                const char *hf2 = entries[ei].folder[0] ? entries[ei].folder : folder;
                if (cfg->gmail_mode) {
                    hdrs2 = local_msg_load("", entries[ei].uid);
                } else {
                    hdrs2 = fetch_uid_headers_cached(cfg, hf2, entries[ei].uid);
                }
                if (!(cached_me->flags & MSG_FLAG_ATTACH_CHECKED)) {
                    char *ct3 = hdrs2 ? mime_get_header(hdrs2, "Content-Type") : NULL;
                    if (ct3 && strcasestr(ct3, "multipart/mixed"))
                        cached_me->flags |= MSG_FLAG_ATTACH;
                    cached_me->flags |= MSG_FLAG_ATTACH_CHECKED;
                    free(ct3);
                }
                char *ar_raw3 = hdrs2 ? mime_get_header(hdrs2, "Authentication-Results") : NULL;
                int dmarc_st3 = mime_get_dmarc_status(ar_raw3);
                free(ar_raw3);
                free(hdrs2);
                if      (dmarc_st3 ==  1) cached_me->flags |= MSG_FLAG_DMARC_PASS;
                else if (dmarc_st3 == -1) cached_me->flags |= MSG_FLAG_DMARC_FAIL;
                if (dmarc_st3 != -2) cached_me->flags |= MSG_FLAG_DMARC_CHECKED;
                /* Persist updated flags to the .hdr file so next startup skips backfill */
                local_hdr_update_flags(cfg->gmail_mode ? "" : hf2,
                                       entries[ei].uid, cached_me->flags);
                manifest_dirty = 1;
            } else {
                /* Sync server-controlled bits; preserve locally-computed bits */
                int computed = MSG_FLAG_ATTACH | MSG_FLAG_ATTACH_CHECKED |
                               MSG_FLAG_DMARC_PASS | MSG_FLAG_DMARC_FAIL | MSG_FLAG_DMARC_CHECKED;
                int merged = entries[ei].flags | (cached_me->flags & computed);
                if (merged != cached_me->flags) {
                    cached_me->flags = merged;
                    manifest_dirty = 1;
                }
            }

            if (pager_frame) {
                tui_table_set_count(&ltbl, i + 1);
                tui_table_select(&ltbl, cursor);
                ltbl.lv.scroll_top = wstart;
                if (!cached_me) tui_frame_draw_table(pager_hdr, &ltbl, pager_rows, pager_cols, 0, NULL, NULL);
                continue;
            }

            /* Render this row immediately */
            ManifestEntry *me = manifest_find(manifest, entries[ei].uid);
            const char *from    = (me && me->from    && me->from[0])    ? me->from    : "(no from)";
            const char *subject = (me && me->subject && me->subject[0]) ? me->subject : "(no subject)";
            const char *date    = (me && me->date)                       ? me->date    : "";

            int sel             = opts->pager && (i == cursor);
            int remove_pending  = (pending_remove  != NULL) && pending_remove[ei];
            int label_pending   = (pending_label   != NULL) && pending_label[ei];
            int restore_pending = (pending_restore != NULL) && pending_restore[ei];

            /* Pending rows: visible marker prefix + colour (no strikethrough).
             * The marker character is visible in every terminal and survives
             * copy-paste; colour provides additional visual hint where supported.
             * Cursor on pending row: add inverse-video so cursor stays visible.
             *   D + red    = trash pending (destructive, first char 'D')
             *   d + yellow = label-remove / archive pending (neutral)
             *   ↩ + green  = restore / unarchive pending (restorative)
             *     (space)  = normal row */
            const char *row_pfx;  /* 2-byte row prefix (marker + space or 2 spaces) */
            if (opts->pager && remove_pending) {
                row_pfx = "D ";
                printf(sel ? "\033[7m\033[31m" : "\033[31m"); /* red (+ inverse if sel) */
            } else if (opts->pager && label_pending) {
                row_pfx = "d ";
                printf(sel ? "\033[7m\033[33m" : "\033[33m"); /* yellow */
            } else if (opts->pager && restore_pending) {
                row_pfx = "u ";
                printf(sel ? "\033[7m\033[32m" : "\033[32m"); /* green */
            } else {
                row_pfx = "  ";
                if (sel) printf("\033[7m");
            }

            /* Status column (6 chars): [P/J/N/-][star/-][D/-][A/-][R/F/-][✓/✗/-]
             * Position 1: P=phishing(red) > J=junk(yellow) > N=unread(green) > -
             * Position 2: star = flagged (yellow)
             * Position 3: D = done
             * Position 4: A = attachment
             * Position 5: R=answered(cyan), F=forwarded(cyan), - = neither
             * Position 6: ✓=dmarc pass(green), ✗=dmarc fail(red), - = unknown
             *
             * TUI: ANSI colours; sel rows exit/re-enter reverse-video around colour. */
            char sts[128];
            /* Merge server bits (entries[]) with computed bits (manifest) */
            ManifestEntry *me_sts = manifest_find(manifest, entries[ei].uid);
            int computed_mask = MSG_FLAG_ATTACH | MSG_FLAG_ATTACH_CHECKED | MSG_FLAG_DMARC_PASS | MSG_FLAG_DMARC_FAIL;
            int eflags = entries[ei].flags | (me_sts ? (me_sts->flags & computed_mask) : 0);
            if (opts->pager && !remove_pending && !label_pending && !restore_pending) {
                const char *n_s;
                if      (eflags & MSG_FLAG_PHISHING)
                    n_s = sel ? "\033[0m\033[1;31mP\033[7m" : "\033[1;31mP\033[0m";
                else if (eflags & MSG_FLAG_JUNK)
                    n_s = sel ? "\033[0m\033[33mJ\033[7m"   : "\033[33mJ\033[0m";
                else if (eflags & MSG_FLAG_UNSEEN)
                    n_s = sel ? "\033[0m\033[32mN\033[7m"   : "\033[32mN\033[0m";
                else
                    n_s = "-";
                const char *f_s = (eflags & MSG_FLAG_FLAGGED)
                    ? (sel ? "\033[0m\033[33m\xe2\x98\x85\033[7m"
                           : "\033[33m\xe2\x98\x85\033[0m")
                    : "-";
                const char *rf_s;
                if      (eflags & MSG_FLAG_ANSWERED)
                    rf_s = sel ? "\033[0m\033[36mR\033[7m" : "\033[36mR\033[0m";
                else if (eflags & MSG_FLAG_FORWARDED)
                    rf_s = sel ? "\033[0m\033[36mF\033[7m" : "\033[36mF\033[0m";
                else
                    rf_s = "-";
                const char *dm_s;
                if      (eflags & MSG_FLAG_DMARC_PASS)
                    dm_s = sel ? "\033[0m\033[32m\xe2\x9c\x93\033[7m"
                               : "\033[32m\xe2\x9c\x93\033[0m";
                else if (eflags & MSG_FLAG_DMARC_FAIL)
                    dm_s = sel ? "\033[0m\033[1;31m\xe2\x9c\x97\033[7m"
                               : "\033[1;31m\xe2\x9c\x97\033[0m";
                else
                    dm_s = "-";
                snprintf(sts, sizeof(sts), "%s%s%c%c%s%s", n_s, f_s,
                    (eflags & MSG_FLAG_DONE)   ? 'D' : '-',
                    (eflags & MSG_FLAG_ATTACH) ? 'A' : '-',
                    rf_s, dm_s);
            } else {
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
            if (opts->json) {
                /* One object per message, fields untruncated — the whole point
                 * of this mode is that a consumer gets complete values. */
                printf("%s\n  {\"uid\": ", (i > wstart) ? "," : "");
                print_json_string(entries[ei].uid);
                printf(", \"date\": ");    print_json_string(date);
                printf(", \"from\": ");    print_json_string(from);
                printf(", \"subject\": "); print_json_string(subject);
                printf(", \"folder\": ");
                print_json_string(entries[ei].folder[0] ? entries[ei].folder : folder);
                printf(", \"status\": ");  print_json_string(sts);
                printf(", \"flags\": %d", eflags);
                printf(", \"unread\": %s",    (eflags & MSG_FLAG_UNSEEN)   ? "true" : "false");
                printf(", \"flagged\": %s",   (eflags & MSG_FLAG_FLAGGED)  ? "true" : "false");
                printf(", \"attachments\": %s",(eflags & MSG_FLAG_ATTACH)  ? "true" : "false");
                printf("}");
                fflush(stdout);
                continue;
            }
            if (show_uid)
                printf("%s%-16.16s  %-16.16s  %s  ", row_pfx, entries[ei].uid, date, sts);
            else
                printf("%s%-16.16s  %s  ", row_pfx, date, sts);
            if (show_folder)
                printf("%-20.20s  ",
                       entries[ei].folder[0] ? entries[ei].folder : folder);
            print_padded_col(subject, subj_w);
            printf("  ");
            print_padded_col(from,    from_w);

            if (opts->pager && (sel || remove_pending || label_pending || restore_pending))
                printf("\033[K\033[0m");
            printf("\n");
            fflush(stdout); /* show row immediately as it arrives */
        }
        if (manifest_dirty && !is_virtual_flags && !is_virtual_search) manifest_save(folder, manifest);
        if (load_interrupted) goto list_done;
        if (pager_frame) {
            tui_table_set_count(&ltbl, wend);
            tui_table_select(&ltbl, cursor);
            ltbl.lv.scroll_top = wstart;
            tui_frame_draw_table(pager_hdr, &ltbl, pager_rows, pager_cols, 0, NULL, NULL);
        }

        if (opts->json) {
            printf("\n]\n");
            fflush(stdout);
            break;
        }
        if (!opts->pager) {
            if (wend < show_count)
                printf("\n  -- %d more message(s) --  use --offset %d for next page\n",
                       show_count - wend, wend + 1);
            break;
        }

        /* Filter bar — shown when filter is active (separator + input = 2 rows) */
        if (filter_active) {
            static const char *scope_names[] = {"Subject","From","To","Body","Since","Before"};
            printf("\033[%d;1H", 5 + (wend - wstart));
            printf("  \xe2\x94\x80"); /* ─ */
            for (int _p = 3; _p < tcols - 2; _p++) printf("\xe2\x94\x80");
            printf("\n  Filter [");
            for (int _s = 0; _s < 6; _s++) {
                if (_s > 0) printf("|");
                if (_s == filter_scope) printf("\033[7m%s\033[0m", scope_names[_s]);
                else printf("%s", scope_names[_s]);
            }
            if (filter_scanning)
                printf("]: %s_  Searching %d of %d, %d found  (Esc: stop)\033[K\n",
                       filter_buf, filter_scan_pos, show_count, fcount);
            else
                printf("]: %s%s  Showing %d of %d\033[K\n",
                       filter_buf, filter_input ? "_" : " ", fcount, show_count);
        }

        /* Navigation hint (status bar) — anchored at last terminal row */
        fflush(stdout);
        {
            int trows = terminal_rows();
            if (trows <= 0) trows = limit + 6;
            const char *imap_trf = cfg->trash_folder ? cfg->trash_folder : "Trash";
            int in_trash = is_gmail ? strcmp(folder, "_trash") == 0
                                    : strcmp(folder, imap_trf) == 0;
            /* One line: a message replaces the hints until the next key. */
            /* The position counts the rows the list holds: the filtered ones
             * while a filter is on (EMAIL-204). */
            int pos_total = filter_active ? fcount : show_count;
            list_status_line(trows, tcols, is_gmail, in_trash, 1,
                             pos_total > 0 ? cursor + 1 : 0, pos_total,
                             feedback_msg);
        }

        /* After render: a change of the query or the scope (new char,
         * backspace, Tab) cancels the running body search and starts a new
         * one.  The body search is stepped by this loop (EMAIL-305): between
         * two slices a waiting key is read first, so that the keys, the scope
         * switch and the redraw answer at once; the list fills in as the
         * matches arrive. */
        if (filter_dirty) {
            filter_dirty    = 0;
            filter_scanning = 0;
            cursor = 0;
            if (filter_buf[0] && filter_scope == 3) {
                filter_scan_pos = 0;
                fcount          = 0;
                filter_scanning = 1;
                continue;  /* re-render showing the progress */
            }
            list_filter_rebuild(entries, show_count, manifest, cfg, folder,
                                filter_buf, filter_scope, fentries, &fcount);
            continue;
        }
        if (filter_scanning && !terminal_key_pending()) {
            if (list_filter_body_step(entries, show_count, cfg, folder,
                                      filter_buf, &filter_scan_pos,
                                      fentries, &fcount, 30,
                                      terminal_key_pending))
                filter_scanning = 0;
            continue;
        }

        /* terminal_read_key() blocks in read().  When the background sync child
         * exits, SIGCHLD fires (SA_RESTART not set) and interrupts read() with
         * EINTR — terminal_read_key() returns TERM_KEY_IGNORE (last_printable=0).
         * We detect this by checking whether bg_sync_done changed, and if so
         * jump back here to wait for the next real keypress without re-rendering.
         * The notification will appear the next time the user presses a key. */
read_key_again: ;
        int prev_sync_done = bg_sync_done;
        EmailAction deferred_now = deferred_act;
        deferred_act = EA_NONE;
        TermKey key = deferred_now ? TERM_KEY_IGNORE : terminal_read_key();
        fprintf(stderr, "\r\033[K"); fflush(stderr);
        /* The message lives until the next key (not until the next redraw). */
        if (key != TERM_KEY_IGNORE || terminal_last_printable())
            feedback_msg[0] = '\0';
        /* Only loop if read() was actually interrupted by SIGCHLD (EINTR path
         * returns TERM_KEY_IGNORE with no printable char).  If SIGCHLD fired
         * between prev_sync_done and read(), the real key is not TERM_KEY_IGNORE
         * and must be processed — otherwise the keypress is silently consumed. */
        if (!deferred_now && bg_sync_done && !prev_sync_done && key == TERM_KEY_IGNORE
                && !terminal_last_printable()) {
            goto read_key_again;
        }

        /* q is Esc (go back); it never quits.  While a filter is being typed
         * it is just a character. */
        if (key == TERM_KEY_IGNORE && terminal_last_printable() == 'q' &&
            !filter_input)
            key = TERM_KEY_ESC;
        /* h and Left go back like Esc: the list has no horizontal move
         * (EMAIL-202). */
        if (!filter_input && !deferred_now &&
            (key == TERM_KEY_LEFT ||
             (key == TERM_KEY_IGNORE && terminal_last_printable() == 'h')))
            key = TERM_KEY_ESC;

        switch (key) {
        case TERM_KEY_BACK:
            if (filter_input) {
                /* Backspace: remove last UTF-8 character (skip continuation bytes) */
                size_t fl = strlen(filter_buf);
                while (fl > 0 && (filter_buf[fl - 1] & 0xC0) == 0x80) fl--;
                if (fl > 0) fl--;
                filter_buf[fl] = '\0';
                filter_dirty = 1;
                cursor = 0;
                break;
            }
            list_result = LIST_BACK;
            goto list_done;
        case TERM_KEY_QUIT:
            goto list_done;          /* ctrl-c: LIST_QUIT, quit at once */
        case TERM_KEY_ESC:
            if (tui_table_marked_count(&ltbl) > 0) {
                /* First Esc drops the marks; the next goes on */
                tui_table_clear_marks(&ltbl);
                break;
            }
            if (filter_scanning) {
                /* Esc stops the running body search; what it found stays */
                filter_scanning = 0;
                break;
            }
            if (filter_active) {
                /* First Esc clears the filter; the next goes back */
                filter_active   = 0;
                filter_input    = 0;
                filter_scanning = 0;
                filter_dirty    = 0;
                filter_buf[0]   = '\0';
                list_filter_rebuild(entries, show_count, manifest, cfg, folder,
                                    filter_buf, filter_scope, fentries, &fcount);
                cursor = 0;
                break;
            }
            list_result = LIST_BACK; /* back to the folder / label browser */
            goto list_done;
        case TERM_KEY_ENTER:
            if (filter_input) {
                /* Enter commits filter text; switch to navigation mode */
                filter_input = 0;
                break;
            }
            if (disp_count == 0) break;     /* an empty filter result: nothing to open */
            {
                int ei_cur = (filter_active && fentries) ? fentries[cursor] : cursor;
                const char *efolder = entries[ei_cur].folder[0] ? entries[ei_cur].folder : folder;
                int prev_flags = entries[ei_cur].flags;
                ReaderState rst = { prev_flags, 0, opts->proc };
                int ret = show_uid_interactive(cfg, list_mc, efolder,
                                               entries[ei_cur].uid, opts->limit, &rst);
                int new_flags = rst.flags;
                /* Propagate any flag changes made inside the reader */
                if (new_flags != prev_flags) {
                    entries[ei_cur].flags = new_flags;
                    ManifestEntry *rme = manifest_find(manifest, entries[ei_cur].uid);
                    if (rme) rme->flags = new_flags;
                    if (is_virtual_flags) {
                        /* Virtual list: update the per-folder manifest on disk */
                        Manifest *fm = manifest_load(efolder);
                        if (fm) {
                            ManifestEntry *fme = manifest_find(fm, entries[ei_cur].uid);
                            if (fme) { fme->flags = new_flags; manifest_save(efolder, fm); }
                            manifest_free(fm);
                        }
                    } else if (!is_virtual_search) {
                        manifest_save(folder, manifest);
                    }
                }
                if (ret == READER_QUIT) { goto list_done; } /* list_result is LIST_QUIT */
                opts->cursor_out = ei_cur + 1;
                if (ret == READER_REPLY || ret == READER_FORWARD ||
                    ret == READER_REPLY_ALL) {
                    memcpy(opts->action_uid, entries[ei_cur].uid, 17);
                    snprintf(opts->action_folder, sizeof(opts->action_folder), "%s", efolder);
                    list_result = ret == READER_REPLY ? LIST_REPLY
                                : ret == READER_FORWARD ? LIST_FORWARD : LIST_REPLY_ALL;
                    goto list_done;
                }
                if (ret == READER_REMOVED) {
                    /* 'D' in reader → trash or permanent delete; mark entry removed */
                    const char *del_uid = entries[ei_cur].uid;
                    manifest_remove(manifest, del_uid);
                    if (pending_remove) pending_remove[ei_cur] = 1;
                    if (!is_virtual_flags && !is_virtual_search) manifest_save(efolder, manifest);
                }
                /* READER_BACK: back to the list; READER_ERROR: stay */
            }
            break;
        case TERM_KEY_HOME:
            cursor = 0;
            break;
        case TERM_KEY_END:
            cursor = disp_count > 0 ? disp_count - 1 : 0;
            break;
        case TERM_KEY_LEFT:
        case TERM_KEY_RIGHT:
        case TERM_KEY_DELETE:
        case TERM_KEY_TAB:
        case TERM_KEY_BROWSE:
        case TERM_KEY_SHIFT_TAB:
        case TERM_KEY_IGNORE: {
            int ch = terminal_last_printable();

            /* ── Filter input mode: Tab cycles scope, printable chars typed ── */
            if (filter_input && (key == TERM_KEY_TAB || key == TERM_KEY_SHIFT_TAB)) {
                /* Shift+Tab goes the other way round (EMAIL-305) */
                filter_scope = (filter_scope + (key == TERM_KEY_TAB ? 1 : 5)) % 6;
                if (filter_buf[0]) filter_dirty = 1;  /* rebuild after next render */
                break;
            }
            if (filter_input && terminal_last_utf8()[0]) {
                const char *u8 = terminal_last_utf8();
                size_t ulen = strlen(u8);
                size_t fl   = strlen(filter_buf);
                if (fl + ulen < sizeof(filter_buf)) {
                    memcpy(filter_buf + fl, u8, ulen + 1);
                }
                filter_dirty = 1;
                cursor = 0;
                break;
            }
            /* ── Filter activation (/) ──────────────────────────────────── */
            if (ch == '/' && !filter_input) {
                filter_active = 1;
                filter_input  = 1;
                filter_buf[0] = '\0';
                list_filter_rebuild(entries, show_count, manifest, cfg, folder,
                                    filter_buf, filter_scope, fentries, &fcount);
                cursor = 0;
                break;
            }

            /* ── Marks (EMAIL-86): Space marks and steps down, x clears ──── */
            if (ch == ' ' && !filter_input && disp_count > 0) {
                tui_table_set_marked(&ltbl, cursor, !tui_table_marked(&ltbl, cursor));
                if (cursor < disp_count - 1) cursor++;
                break;
            }
            if (ch == 'x' && !filter_input) {
                tui_table_clear_marks(&ltbl);
                break;
            }
            /* ── g and G: first and last message, as Home and End (EMAIL-201) ── */
            if (!filter_input && !deferred_now && ch == 'g') {
                cursor = 0;
                break;
            }
            if (!filter_input && !deferred_now && ch == 'G') {
                cursor = disp_count > 0 ? disp_count - 1 : 0;
                break;
            }
            /* ── Movement: j and k (EMAIL-175) ───────────────────────────── */
            if (!filter_input && ch == 'j') {
                if (cursor < disp_count - 1) cursor++;
                break;
            }
            if (!filter_input && ch == 'k') {
                if (cursor > 0) cursor--;
                break;
            }

            /* ── Keys that change state and the '-' menu (EMAIL-175) ──────
             * Every one of them comes from the key table (key_table.c); the
             * routine ones act at once on the marked rows, or on the row
             * under the cursor, a delete asks first naming the message, and
             * the rest is in the menu. */
            const char *list_view = list_view_for(cfg, folder);
            if (deferred_now) ch = 0;
            EmailAction act = deferred_now ? deferred_now
                            : filter_input ? EA_NONE : ekeys_find(list_view, key, ch);
            if (!filter_input && (ch == '-' || act != EA_NONE)) {
                int *targets = malloc((size_t)(disp_count > 0 ? disp_count : 1) * sizeof(int));
                int nt = 0;
                for (int di = 0; targets && di < disp_count; di++)
                    if (tui_table_marked(&ltbl, di))
                        targets[nt++] = (filter_active && fentries) ? fentries[di] : di;
                int on_marked = nt > 0;
                if (targets && nt == 0 && disp_count > 0)
                    targets[nt++] = (filter_active && fentries) ? fentries[cursor] : cursor;
                BulkCtx bctx = { cfg, list_mc, manifest, entries, folder, is_gmail,
                                 is_virtual_flags, is_virtual_search,
                                 pending_remove, pending_label, pending_restore, opts->proc };
                int confirmed = deferred_now != EA_NONE;
                if (ch == '-') {
                    char sync_t[400], del_t[600];
                    const char *tt[EA_COUNT] = { NULL };
                    snprintf(sync_t, sizeof(sync_t), "%s (%s)", folder_display,
                             cfg->user ? cfg->user : "?");
                    tt[EA_SYNC] = sync_t;
                    if (targets && nt > 0) {
                        delete_question(&bctx, targets, nt, on_marked, del_t, sizeof(del_t));
                        tt[EA_DELETE] = del_t;
                    }
                    act = ekeys_menu(list_view, tt);
                    confirmed = 1;      /* the menu asked what needed asking */
                    if (act == EA_MOVE || act == EA_ADD_LABEL || act == EA_REMOVE_LABEL) {
                        deferred_act = act;         /* draw the list, then ask */
                        free(targets);
                        break;
                    }
                }
                if (act == EA_SYNC) {
                    /* the confirmation was the menu's */
                    sync_start_background(opts->proc, feedback_msg, sizeof(feedback_msg));
                } else if (act == EA_LABELS && targets && nt > 0) {
                    const char *uid = entries[targets[0]].uid;
                    /* Remember whether this message is currently in Archive or Trash
                     * so we can show green feedback if a label addition removes it. */
                    int was_archived = label_idx_contains("_nolabel", uid);
                    int was_trashed  = label_idx_contains("_trash",   uid);
                    show_label_picker(cfg, list_mc, uid, feedback_msg, sizeof(feedback_msg));
                    if ((was_archived && !label_idx_contains("_nolabel", uid)) ||
                        (was_trashed  && !label_idx_contains("_trash",   uid)))
                        if (pending_restore) pending_restore[targets[0]] = 1;
                } else if (act != EA_NONE && targets && nt > 0) {
                    if (list_act(act, &bctx, targets, nt, on_marked, list_view,
                                 confirmed, feedback_msg, sizeof(feedback_msg))
                        && on_marked)
                        tui_table_clear_marks(&ltbl);
                }
                free(targets);
                break;
            }

            /* ── Normal action keys ─────────────────────────────────────── */
            /* With no row on the screen (an empty filter result) there is no
             * message for r, A and F (EMAIL-184). */
            int ei_cur = (filter_active && fentries && disp_count > 0)
                         ? fentries[cursor] : cursor;
            const char *efolder = entries[ei_cur].folder[0] ? entries[ei_cur].folder : folder;
            opts->cursor_out = ei_cur + 1;
            EmailListOutcome out = email_list_outcome_for_key(ch);
            int on_message = email_list_outcome_needs_message(out);
            if (out != LIST_STAY && (!on_message || disp_count > 0)) {
                if (on_message) {
                    memcpy(opts->action_uid, entries[ei_cur].uid, 17);
                    snprintf(opts->action_folder, sizeof(opts->action_folder), "%s", efolder);
                }
                /* Explicit refresh after sync notification */
                if (out == LIST_REFRESH) bg_sync_done = 0;
                list_result = out;
                goto list_done;
            }
            if (ch == 'H') {
                /* Recent changes, with Revert (EMAIL-226) */
                if (history_view_run(cfg, NULL) < 0) { list_result = LIST_QUIT; goto list_done; }
                break;
            }
            if (ch == 'L') {
                notice_log_view_run();             /* the log (EMAIL-325) */
                break;
            }
            if (ch == '?') {
                ekeys_help(list_view, is_gmail ? "Message list shortcuts (Gmail)"
                                               : "Message list shortcuts");
            }
            break;
        }
        case TERM_KEY_NEXT_LINE:
            if (cursor < disp_count - 1) cursor++;
            break;
        case TERM_KEY_PREV_LINE:
            if (cursor > 0) cursor--;
            break;
        case TERM_KEY_NEXT_PAGE:
            cursor += limit;
            if (cursor >= disp_count) cursor = disp_count > 0 ? disp_count - 1 : 0;
            break;
        case TERM_KEY_PREV_PAGE:
            cursor -= limit;
            if (cursor < 0) cursor = 0;
            break;
        }
    }
list_done:
    tui_table_free(&ltbl);
    free(pending_remove);
    free(pending_label);
    free(pending_restore);
    free(fentries);
    /* tui_raw / folder_canonical cleaned up automatically via RAII macros */
    manifest_free(manifest);
    free(entries);
    return list_result;
}
