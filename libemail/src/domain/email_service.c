/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-24 */
/* The mail service: listing, reading, syncing and applying rules through the mail client. */
#include "email_service.h"
#include "cli_table.h"
#include "sort_ctx.h"
#include "config_store.h"
#include "history_service.h"
#include "sync_lock.h"
#include "sync_flags.h"
#include "server_push.h"
#include "cron_table.h"
#include "notice_log.h"
#include "mail_account.h"
#include "local_store.h"
#include "fs_util.h"
#include "mail_rules.h"
#include "mime_util.h"
#include "html_render.h"
#include "imap_util.h"
#include "raii.h"
#include "logger.h"
#include "platform/terminal.h"
#include "platform/path.h"
#include "platform/process.h"
#include "platform/clock.h"
#include <stdio.h>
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
#include <signal.h>
#include <time.h>
#include "email_internal.h"

/* ── Verbose mode ────────────────────────────────────────────────────── */

static int g_verbose = 0;

/** @brief Set verbose mode for sync and apply-rules operations. */
void email_service_set_verbose(int v) { g_verbose = v; }

/* The processes the service starts (EMAIL-340): the port the caller passed
 * (a test's fake), NULL meaning the real ones.  No global (EMAIL-347). */
static const PlatformProcessPort *proc_or_platform(const PlatformProcessPort *proc) {
    return proc ? proc : platform_process_port();
}

/* Opens the local store of @p cfg's account for what follows (EMAIL-347:
 * checked at every call): 0, or -1 with the cause on stderr. */
int store_open(const Config *cfg) {
    if (local_store_init(cfg->host, cfg->user) == 0) return 0;
    fprintf(stderr, "Error: cannot open the local store of %s: %s\n",
            cfg->user && cfg->user[0] ? cfg->user : (cfg->host ? cfg->host : "?"),
            local_store_last_error());
    return -1;
}

/* The folder a command acts on (@p folder, else the account's, else INBOX),
 * with the account's store opened; NULL (reported) when it cannot be. */
static const char *store_folder(const Config *cfg, const char *folder) {
    if (store_open(cfg) != 0) return NULL;
    if (folder) return folder;
    return cfg->folder ? cfg->folder : "INBOX";
}

/* The configuration of @p account with its store opened; NULL when the
 * account is not configured or its store cannot be opened (reported). */
static Config *account_with_store(const char *account) {
    Config *cfg = config_load_account(account);
    if (cfg && store_open(cfg) != 0) {
        config_free(cfg);
        return NULL;
    }
    return cfg;
}

/* The start of a browser: no "go up" yet, the account's store opened. */
int browser_begin(const Config *cfg, int *go_up) {
    if (go_up) *go_up = 0;
    return store_open(cfg);
}

/* ── Mail client helpers ─────────────────────────────────────────────── */

emc_client *make_mail(const Config *cfg) {
    return mail_connect(cfg);
}

/** Fetches headers or full message for a UID in <folder>.  Caller must free.
 *  Opens a new mail client connection each call.  For bulk fetching (sync), use
 *  a shared connection. */
char *fetch_uid_content_in(const Config *cfg, const char *folder,
                                  const char *uid, int headers_only) {
    EMC_AUTO_CLOSE emc_client *mc = make_mail(cfg);
    if (!mc) return NULL;
    if (emc_select(mc, folder) != 0) return NULL;
    return headers_only ? emc_fetch_headers(mc, uid)
                        : emc_fetch_body(mc, uid);
}

/* ── Cached header fetch ─────────────────────────────────────────────── */

/** Fetches headers for uid/folder, using the header cache. Caller must free. */
char *fetch_uid_headers_cached(const Config *cfg, const char *folder,
                                       const char *uid) {
    if (local_hdr_exists(folder, uid))
        return local_hdr_load(folder, uid);
    char *hdrs = fetch_uid_content_in(cfg, folder, uid, 1);
    if (hdrs)
        local_hdr_save(folder, uid, hdrs, strlen(hdrs));
    return hdrs;
}

/**
 * Like fetch_uid_headers_cached but uses an already-connected and folder-selected
 * emc_client instead of opening a new connection.  Falls back to the cache first.
 * Caller must free the returned string.
 */
char *fetch_uid_headers_via(emc_client *mc, const char *folder, const char *uid) {
    if (local_hdr_exists(folder, uid))
        return local_hdr_load(folder, uid);
    char *hdrs = emc_fetch_headers(mc, uid);
    if (hdrs)
        local_hdr_save(folder, uid, hdrs, strlen(hdrs));
    return hdrs;
}

/* Write s as a JSON string value, escaping what RFC 8259 requires.
 * Bytes are emitted as-is: the manifest already holds UTF-8. */
void print_json_string(const char *s) {
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        switch (*p) {
            case '"':  fputs("\\\"", stdout); break;
            case '\\': fputs("\\\\", stdout); break;
            case '\n': fputs("\\n", stdout);  break;
            case '\r': fputs("\\r", stdout);  break;
            case '\t': fputs("\\t", stdout);  break;
            default:
                if (*p < 0x20) printf("\\u%04x", *p);
                else           putchar((char)*p);
        }
    }
    putchar('"');
}

/* EMAIL-122: when set, the read commands print JSON instead of the table. */
int g_json_out;

void email_service_set_json(int on) { g_json_out = on ? 1 : 0; }

void email_service_print_json_string(const char *s) { print_json_string(s); }

char *email_service_sync_bin(void) {
    char *buf = malloc(1024);
    /* the running binary must be found: a PATH lookup is no cron entry */
    if (!buf || platform_executable_path(buf, 1024) != 0) {
        free(buf);
        return NULL;
    }
    get_sync_bin_path(buf, 1024);
    return buf;
}

/* The background sync: running, and ended since the last refresh.  Both are
 * set from the port's "done" call, which runs in a signal handler. */
volatile sig_atomic_t bg_sync_running = 0;
volatile sig_atomic_t bg_sync_done = 0;

static void bg_sync_finished(void) {
    bg_sync_running = 0;
    bg_sync_done = 1;
}

/* A refused change is noted (the notice log) and, for Gmail, queued as label
 * changes for the sync, which retries it (EMAIL-343). */
static void push_work(void *arg) {
    const PushRequest *q = arg;
    emc_client *mc = make_mail(q->cfg);
    emc_status st = EMC_ERR_CONNECT;
    if (mc && q->flag_name) st = emc_set_flag(mc, q->uid, q->flag_name, q->on);
    else if (mc)            st = q->on ? emc_mark_junk(mc, q->uid) : emc_mark_notjunk(mc, q->uid);
    ServerChange c = { q->flag_name ? q->flag_name : "the junk mark", q->uid, 1, "" };
    if (server_change_done(st, mc, &c) != 0 && q->cfg->gmail_mode)
        (void)gmail_queue_change(q->uid, q->flag_name, q->on);   /* a failed queue write is reported */
    if (mc) emc_close(mc);
}

/**
 * Pushes a single flag change, or the junk mark, to the mail server in a
 * background process of @p proc.  A refusal is noted and queued
 * (push_work()), so the sync retries it.
 * @return 0, or -1 with the cause in @p err.
 */
int push_background(const PlatformProcessPort *proc, const PushRequest *q,
                           char *err, size_t errsize) {
    if (proc_or_platform(proc)->spawn_work(push_work, (void *)q) == 0) return 0;
    if (q->flag_name)
        snprintf(err, errsize, "Cannot send %s of %s now: no background process (%s); "
                 "the next sync sends it", q->flag_name, q->uid, strerror(errno));
    else
        snprintf(err, errsize, "Cannot send the junk mark of %s: no background process (%s); "
                 "mark it again", q->uid, strerror(errno));
    return -1;
}

/**
 * Starts email-sync in the background; bg_sync_done is set when it ends.
 * @return 1 started, 0 a sync is already running, -1 with the cause in
 *         @p err (which is also recorded in the notice log).
 */
int sync_start_background(const PlatformProcessPort *proc, char *err, size_t errsize) {
    if (sync_lock_holder()) return 0;
    char sync_bin[1024];
    get_sync_bin_path(sync_bin, sizeof(sync_bin));
    char *args[] = { sync_bin, NULL };
    bg_sync_running = 1;
    if (proc_or_platform(proc)->spawn_program(args, bg_sync_finished) == 0) return 1;
    int failure = errno;
    bg_sync_running = 0;
    char text[256];
    snprintf(text, sizeof(text), "Cannot start email-sync: %s (%.160s)",
             strerror(failure), sync_bin);
    notice_log_add(NOTICE_ERROR, text);
    if (err) snprintf(err, errsize, "%s", text);
    return -1;
}

/* Load one message: local store first, server on a miss.
 * Returns a heap-allocated RFC 2822 message, or NULL (error already reported). */
/* Locate the folder holding UID when the caller named none.
 *
 * IMAP UIDs are unique per mailbox, not per account, so the same UID routinely
 * names a different message in every folder — an unqualified UID is genuinely
 * under-specified.  "prefer" (the configured folder) is the user's implicit
 * context and wins when it holds a copy, but the other candidates are named on
 * stderr so the choice is never silent: picking one quietly is what made a
 * search hit in one folder open a different message from another.
 *
 * Returns a heap-allocated folder name, or NULL.  *fatal is set when the
 * caller must stop: the UID is ambiguous and no copy sits in "prefer". */
char *resolve_folder_for_uid(const char *uid, const char *prefer,
                                    int *fatal) {
    *fatal = 0;
    char **folders = NULL;
    int n = 0;
    local_msg_find_folders(uid, &folders, &n);

    if (n == 1) {
        char *only = folders[0];
        folders[0] = NULL;
        local_folder_list_free(folders, n);
        return only;
    }
    if (n > 1) {
        int pick = -1;
        if (prefer && prefer[0])
            for (int i = 0; i < n; i++)
                if (strcasecmp(folders[i], prefer) == 0) { pick = i; break; }

        fprintf(stderr, "%s: UID %s exists in %d folders:",
                pick >= 0 ? "Warning" : "Error", uid, n);
        for (int i = 0; i < n; i++)
            fprintf(stderr, "%s %s", i ? "," : "", folders[i]);
        if (pick >= 0)
            fprintf(stderr, "\n         Showing the copy in %s; "
                            "use --folder <name> to pick another.\n",
                    folders[pick]);
        else
            fprintf(stderr, "\n       Re-run with --folder <name> "
                            "to say which one.\n");

        char *chosen = NULL;
        if (pick >= 0) { chosen = folders[pick]; folders[pick] = NULL; }
        else           { *fatal = 1; }
        local_folder_list_free(folders, n);
        return chosen;
    }
    local_folder_list_free(folders, n);
    return NULL;
}

char *load_message(const Config *cfg, const char *folder, const char *uid,
                          char **used_folder_out) {
    char *raw = NULL;
    RAII_STRING char *located = NULL;
    /* Kept for diagnostics: Gmail's storage folder is the empty string, which
     * would read as "in folder ''" in an error message. */
    const char *named_folder = (folder && folder[0]) ? folder : "INBOX";

    if (cfg && cfg->gmail_mode) {
        /* Gmail keeps one copy of each message in a flat store keyed by UID
         * alone — a folder there is a label, not a location.  Resolving a
         * folder from the manifests cannot work (gmail_sync writes none), and
         * asking for the message under a label name looks up a path that was
         * never written: in cron mode that produced "Could not load message"
         * for messages sitting in the store. */
        folder = "";
    } else if (!folder || !folder[0] || is_virtual_folder_name(folder)) {
        /* No folder given, or a virtual view that stores nothing: resolve it. */
        int fatal = 0;
        located = resolve_folder_for_uid(uid, cfg ? cfg->folder : NULL, &fatal);
        if (fatal) return NULL;
        if (located) folder = located;
        else         folder = cfg->folder;   /* not cached — try the default */
        named_folder = (folder && folder[0]) ? folder : "INBOX";
    }

    if (local_msg_exists(folder, uid)) {
        raw = local_msg_load(folder, uid);
    } else if (cfg->sync_interval > 0) {
        /* cron/offline mode: serve only from local cache; do not connect */
        fprintf(stderr, "Could not load message UID %s in folder '%s'.\n",
                uid, named_folder);
        return NULL;
    } else {
        raw = fetch_uid_content_in(cfg, folder, uid, 0);
        if (raw) {
            local_msg_save(folder, uid, raw, strlen(raw));
            local_index_update(folder, uid, raw);
        }
    }

    if (!raw)
        fprintf(stderr, "Could not load message UID %s in folder '%s'.\n",
                uid, named_folder);
    else if (used_folder_out)
        *used_folder_out = strdup(folder);
    return raw;
}

/* Report a charset problem once, on stderr, so the caller sees that the text
 * below is not what the sender wrote.  The core layer records the fact; saying
 * it out loud belongs here, in the layer that owns the user interaction. */
void warn_charset(const MimeTextInfo *info, const char *uid) {
    if (!info) return;
    if (info->unknown_charset)
        fprintf(stderr,
                "Warning: UID %s declares charset '%s', which iconv does not "
                "know — showing undecoded bytes.\n",
                uid ? uid : "?", info->declared_charset);
    else if (info->invalid_sequence)
        fprintf(stderr,
                "Warning: UID %s is not valid %s — conversion failed, showing "
                "undecoded bytes.\n",
                uid ? uid : "?", info->declared_charset);
}

int email_service_read_raw(const Config *cfg, const char *folder, const char *uid) {
    char *raw = load_message(cfg, folder, uid, NULL);
    if (!raw) return -1;

    /* Write the message exactly as stored: headers and body, no MIME parsing,
     * no charset conversion, no rendering.  This is the view needed to debug
     * encoding problems, where the point is what the sender actually sent. */
    fwrite(raw, 1, strlen(raw), stdout);
    if (strlen(raw) > 0 && raw[strlen(raw) - 1] != '\n') putchar('\n');
    fflush(stdout);

    free(raw);
    return 0;
}

void fmt_size(char *buf, size_t bufsz, size_t bytes) {
    if (bytes >= 1024 * 1024)
        snprintf(buf, bufsz, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else
        snprintf(buf, bufsz, "%zu KB", bytes / 1024);
}

void sync_progress_cb(size_t received, size_t total, void *ctx) {
    SyncProgressCtx *p = ctx;
    char recv_s[32], total_s[32];
    fmt_size(recv_s,  sizeof(recv_s),  received);
    fmt_size(total_s, sizeof(total_s), total);
    printf("  [%d/%d] UID %s  %s / %s ...\r",
           p->loop_i, p->loop_total, p->uid, recv_s, total_s);
    fflush(stdout);
}

/** Convert bare LF to CRLF throughout msg, and ensure a trailing CRLF.
 *  RFC 3501 §4.3 requires message literals to use CRLF line endings.
 *  Returns a heap-allocated NUL-terminated string; sets *len_out.
 *  Returns NULL on allocation failure. */
static char *msg_to_crlf(const char *msg, size_t *len_out) {
    size_t in_len = strlen(msg);
    size_t bare_lf = 0;
    for (size_t i = 0; i < in_len; i++)
        if (msg[i] == '\n' && (i == 0 || msg[i-1] != '\r'))
            bare_lf++;
    /* need_trail: does the output need a final CRLF appended?
     * If the input ends with \n (bare or as part of \r\n), the CRLF loop
     * already produces a trailing \r\n in the output — no extra needed.
     * Only add \r\n when the input has no terminal newline at all. */
    int need_trail = (in_len == 0 || msg[in_len - 1] != '\n');
    size_t out_len = in_len + bare_lf + (need_trail ? 2 : 0);
    char *out = malloc(out_len + 1);
    if (!out) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < in_len; i++) {
        if (msg[i] == '\n' && (i == 0 || msg[i-1] != '\r'))
            out[j++] = '\r';
        out[j++] = msg[i];
    }
    if (need_trail) { out[j++] = '\r'; out[j++] = '\n'; }
    out[j] = '\0';
    *len_out = j;
    return out;
}

/* The sync of the current account; the caller holds the sync lock. */
int sync_account(const Config *cfg, int force_reconcile) {
    /* ── Gmail: delegate to gmail_sync (flat store + label indexes) ────── */
    if (cfg->gmail_mode) {
        emc_client *gc = mail_connect(cfg);
        if (!gc) {
            fprintf(stderr, "sync: could not connect to Gmail API.\n");
            return -1;
        }
        int rc = emc_sync(gc, force_reconcile) == EMC_OK ? 0 : -1;
        emc_close(gc);
        return rc;
    }

    /* ── IMAP: sync all folders individually ─────────────────────────── */
    int folder_count = 0;
    char sep = '.';
    /* Always fetch from server during sync to get the latest folder list */
    char **folders = fetch_folder_list_from_server(cfg, &folder_count, &sep, NULL);
    if (!folders || folder_count == 0) {
        fprintf(stderr, "sync: could not retrieve folder list.\n");
        if (folders) free(folders);
        return -1;
    }
    qsort(folders, (size_t)folder_count, sizeof(char *), cmp_str);

    /* Persist folder list so the next 'folders' command is instant */
    local_folder_list_save((const char **)folders, folder_count, sep);

    int total_fetched = 0, total_skipped = 0, errors = 0;

    /* Upload locally-queued outgoing messages (sent/draft) to the server.
     * A dedicated connection is used so that a slow or failed APPEND never
     * corrupts the main sync connection used for folder operations. */
    {
        int pac = 0;
        PendingAppend *pa = local_pending_append_load(&pac);
        if (pa && pac > 0) {
            printf("Uploading %d pending message(s)...\n", pac);
            fflush(stdout);
            EMC_AUTO_CLOSE emc_client *append_mc = make_mail(cfg);
            if (!append_mc) {
                printf("  (Upload skipped: cannot connect; will retry on next sync.)\n");
            } else {
                for (int i = 0; i < pac; i++) {
                    char *raw = local_msg_load(pa[i].folder, pa[i].uid);
                    if (!raw) {
                        local_pending_append_remove(pa[i].folder, pa[i].uid);
                        continue;
                    }
                    /* RFC 3501 requires CRLF line endings throughout the message
                     * body.  Normalise bare LF so strict servers accept the literal. */
                    size_t append_len = 0;
                    char *append_msg = msg_to_crlf(raw, &append_len);
                    if (!append_msg) { append_msg = raw; append_len = strlen(raw); }
                    printf("  → %s ...", pa[i].folder); fflush(stdout);
                    if (emc_append(append_mc, pa[i].folder, append_msg, append_len) == 0) {
                        local_msg_delete(pa[i].folder, pa[i].uid);
                        Manifest *mf = manifest_load(pa[i].folder);
                        if (mf) {
                            manifest_remove(mf, pa[i].uid);
                            manifest_save(pa[i].folder, mf);
                            manifest_free(mf);
                        }
                        local_pending_append_remove(pa[i].folder, pa[i].uid);
                        printf(" uploaded.\n");
                    } else {
                        printf(" failed (retry on next sync).\n");
                    }
                    if (append_msg != raw) free(append_msg);
                    free(raw);
                }
            }
        }
        free(pa);
    }

    /* One shared mail client connection for all folder operations */
    EMC_AUTO_CLOSE emc_client *sync_mc = make_mail(cfg);
    if (!sync_mc) {
        fprintf(stderr, "sync: could not connect to mail server.\n");
        for (int i = 0; i < folder_count; i++) free(folders[i]);
        free(folders);
        return -1;
    }

    MailRules *imap_rules = mail_rules_load(local_store_account_name());
    const time_t rules_now = clock_now();   /* the age conditions of this run (EMAIL-338) */
    mail_rules_report_errors(stderr, local_store_account_name(), imap_rules);   /* EMAIL-314 */

    for (int fi = 0; fi < folder_count; fi++) {
        const char *folder = folders[fi];
        printf("Syncing %s ...\n", folder);
        fflush(stdout);

        /* ── Load saved CONDSTORE sync state ──────────────────────────── */
        FolderSyncState saved_state = {0, 0};
        int have_saved = (!force_reconcile &&
                          local_sync_state_load(folder, &saved_state) == 0);

        emc_select_result sel = {0};
        if (emc_select_ext(sync_mc, folder,
                                   have_saved ? saved_state.uidvalidity : 0,
                                   have_saved ? saved_state.highestmodseq : 0,
                                   &sel) != 0) {
            fprintf(stderr, "  WARN: SELECT failed for %s\n", folder);
            errors++;
            continue;
        }

        /* ── Fast path: no changes since last sync ─────────────────────── */
        if (have_saved && sel.highestmodseq != 0 &&
            sel.highestmodseq == saved_state.highestmodseq &&
            sel.uidvalidity   == saved_state.uidvalidity) {
            printf("  (up to date, modseq=%llu)\n",
                   (unsigned long long)sel.highestmodseq);
            free(sel.vanished_uids);
            continue;
        }

        /* ── UIDVALIDITY changed: clear saved state, force full resync ── */
        if (have_saved && sel.uidvalidity != 0 &&
            sel.uidvalidity != saved_state.uidvalidity) {
            fprintf(stderr,
                    "  WARN: UIDVALIDITY changed for %s (%u→%u) — full resync\n",
                    folder, saved_state.uidvalidity, sel.uidvalidity);
            local_sync_state_clear(folder);
            have_saved = 0;
            saved_state.uidvalidity   = 0;
            saved_state.highestmodseq = 0;
        }

        /* incremental=1 when we have a valid saved modseq to use */
        int incremental = (have_saved && saved_state.highestmodseq != 0 &&
                           sel.highestmodseq != 0);

        /* ── SEARCH ALL: current UID set (needed in all paths) ─────────── */
        char (*uids)[17] = NULL;
        int  uid_count = 0;
        if (emc_search(sync_mc, EMC_SEARCH_ALL, &uids, &uid_count) != 0) {
            fprintf(stderr, "  WARN: SEARCH ALL failed for %s\n", folder);
            free(sel.vanished_uids);
            errors++;
            continue;
        }
        if (uid_count == 0) {
            printf("  (empty)\n");
            free(uids);
            free(sel.vanished_uids);
            /* Persist sync state even for empty folders */
            if (sel.uidvalidity && sel.highestmodseq) {
                FolderSyncState ns = { sel.uidvalidity, sel.highestmodseq };
                local_sync_state_save(folder, &ns);
            }
            continue;
        }

        /* Load or create manifest */
        Manifest *manifest = manifest_load(folder);
        if (!manifest) {
            manifest = calloc(1, sizeof(Manifest));
            if (!manifest) {
                fprintf(stderr, "  WARN: out of memory for manifest %s\n", folder);
                free(uids);
                free(sel.vanished_uids);
                errors++;
                continue;
            }
        }

        /* Flush the queued moves and flag changes before reading server
         * state; what the server refuses stays queued (EMAIL-318, EMAIL-343). */
        if (sync_flush_moves(sync_mc, folder) != 0) errors++;
        if (sync_flush_flags(sync_mc, folder) != 0) errors++;

        /* Evict deleted messages from manifest */
        manifest_retain(manifest, (const char (*)[17])uids, uid_count);

        /* ── Flag acquisition: a refused query leaves the flags unknown, the
         *    stored ones stay and the saved state is kept (EMAIL-343) ── */
        SyncFlags sf = { .incremental = incremental, .since = saved_state.highestmodseq };
        if (sync_flags_fetch(sync_mc, folder, &sf) != 0) errors++;
        sync_flags_apply(&sf, manifest);

        int fetched = 0, skipped = 0;
        for (int i = 0; i < uid_count; i++) {
            const char *uid = uids[i];
            const ManifestEntry *stored = manifest_find(manifest, uid);
            if (incremental && stored) {
                /* Existing entry: flags already updated from CHANGEDSINCE above */
                skipped++;
                printf("  [%d/%d] UID %s\r", i + 1, uid_count, uid);
                fflush(stdout);
                continue;
            }
            int uid_flags = sync_flags_of(&sf, uid, stored ? stored->flags : -1);

            /* Show progress BEFORE the potentially slow network fetch */
            printf("  [%d/%d] UID %s...\r", i + 1, uid_count, uid);
            fflush(stdout);

            /* Fetch full body if not cached */
            if (!local_msg_exists(folder, uid)) {
                SyncProgressCtx pctx = { i + 1, uid_count, {0} };
                memcpy(pctx.uid, uid, 17);
                emc_set_progress(sync_mc, sync_progress_cb, &pctx);
                char *raw = emc_fetch_body(sync_mc, uid);
                emc_set_progress(sync_mc, NULL, NULL);
                if (raw) {
                    /* Cache the header section extracted from the full body so
                     * the subsequent manifest update needs no extra IMAP round-trip. */
                    if (!local_hdr_exists(folder, uid)) {
                        const char *sep4 = strstr(raw, "\r\n\r\n");
                        size_t hlen = sep4 ? (size_t)(sep4 - raw + 4) : strlen(raw);
                        local_hdr_save(folder, uid, raw, hlen);
                    }
                    if (local_msg_save(folder, uid, raw, strlen(raw)) != 0)
                        errors++;                 /* reported by the store */
                    local_index_update(folder, uid, raw);
                    /* Update contact suggestions from newly downloaded message */
                    {
                        char *from_h = mime_get_header(raw, "From");
                        char *to_h   = mime_get_header(raw, "To");
                        char *cc_h   = mime_get_header(raw, "Cc");
                        local_contacts_update(from_h, to_h, cc_h);
                        free(from_h); free(to_h); free(cc_h);
                    }
                    /* Apply sorting rules to new message */
                    if (imap_rules && imap_rules->count > 0) {
                        MailMsgCtx mctx;
                        mail_msg_ctx_from_raw(&mctx, raw, rules_now);   /* EMAIL-313 */
                        char **add_labels = NULL; int add_count = 0;
                        char **rm_labels  = NULL; int rm_count  = 0;
                        int fired_count = mail_rules_apply_ctx(imap_rules, &mctx,
                                             NULL,  /* a new message has no custom labels yet */
                                             &add_labels, &add_count,
                                             &rm_labels,  &rm_count, NULL);
                        if (fired_count > 0) {
                            if (g_verbose) {
                                for (int ri = 0; ri < imap_rules->count; ri++) {
                                    const MailRule *mr = &imap_rules->rules[ri];
                                    if (mail_rule_matches_ctx(mr, &mctx, NULL)) {
                                        printf("  [rule] \"%s\" \xe2\x86\x92 uid:%s",
                                               mr->name ? mr->name : "?", uid);
                                        for (int j = 0; j < mr->then_add_count; j++)
                                            printf("  +%s", mr->then_add_label[j]);
                                        for (int j = 0; j < mr->then_rm_count; j++)
                                            printf("  -%s", mr->then_rm_label[j]);
                                        if (mr->then_move_folder)
                                            printf("  \xe2\x86\x92%s", mr->then_move_folder);
                                        printf("\n");
                                    }
                                }
                            }
                            /* Map label names to IMAP flags for local storage */
                            static const struct { const char *label; int flag; } lmap[] = {
                                { "_junk",      MSG_FLAG_JUNK      },
                                { "_spam",      MSG_FLAG_JUNK      },
                                { "_phishing",  MSG_FLAG_PHISHING  },
                                { "_done",      MSG_FLAG_DONE      },
                                { "_flagged",   MSG_FLAG_FLAGGED   },
                            };
                            for (int ai = 0; ai < add_count; ai++) {
                                for (int li = 0; li < (int)(sizeof(lmap)/sizeof(lmap[0])); li++) {
                                    if (strcasecmp(add_labels[ai], lmap[li].label) == 0)
                                        uid_flags |= lmap[li].flag;
                                }
                                free(add_labels[ai]);
                            }
                            for (int ri = 0; ri < rm_count; ri++) free(rm_labels[ri]);
                            free(add_labels); free(rm_labels);
                        }
                        mail_msg_ctx_free(&mctx);
                    }
                    free(raw);
                    fetched++;
                } else {
                    fprintf(stderr, "  WARN: failed to fetch UID %s in %s\n", uid, folder);
                    errors++;
                    continue;
                }
            } else {
                skipped++;
            }

            /* Update manifest entry (headers from local cache — now always warm) */
            ManifestEntry *me = manifest_find(manifest, uid);
            if (!me) {
                char *hdrs   = fetch_uid_headers_via(sync_mc, folder, uid);
                char *fr_raw = hdrs ? mime_get_header(hdrs, "From")    : NULL;
                char *fr     = fr_raw ? mime_decode_words(fr_raw)      : strdup("");
                free(fr_raw);
                char *su_raw = hdrs ? mime_get_header(hdrs, "Subject") : NULL;
                char *su     = su_raw ? mime_decode_words(su_raw)      : strdup("");
                free(su_raw);
                char *dt_raw = hdrs ? mime_get_header(hdrs, "Date")    : NULL;
                char *dt     = dt_raw ? mime_format_date(dt_raw)       : strdup("");
                free(dt_raw);
                free(hdrs);
                manifest_upsert(manifest, uid, fr, su, dt, uid_flags);
            } else {
                /* update flags on existing entry */
                me->flags = uid_flags;
            }

            printf("  [%d/%d] UID %s   \r", i + 1, uid_count, uid);
            fflush(stdout);
        }
        int flags_known = sf.unknown == 0;
        sync_flags_free(&sf);
        free(sel.vanished_uids);
        if (manifest_save(folder, manifest) != 0) errors++;   /* reported by the store */
        manifest_free(manifest);
        free(uids);

        /* Persist sync state for incremental sync on next run; not when the
         * flags were not known, or the changes before it would never come */
        if (flags_known && sel.uidvalidity && sel.highestmodseq) {
            FolderSyncState new_state = { sel.uidvalidity, sel.highestmodseq };
            local_sync_state_save(folder, &new_state);
        }

        printf("\r\033[K  %d fetched, %d already stored%s\n",
               fetched, skipped, errors ? " (some errors)" : "");
        total_fetched += fetched;
        total_skipped += skipped;
    }

    for (int i = 0; i < folder_count; i++) free(folders[i]);
    free(folders);

    printf("\nSync complete: %d fetched, %d already stored", total_fetched, total_skipped);
    if (errors) printf(", %d errors", errors);
    printf("\n");

    mail_rules_free(imap_rules);
    imap_rules = NULL;

    return errors ? -1 : 0;
}

/* Takes the sync lock, or says who has it.  @return 1 when taken. */
static int sync_begin(void) {
    int holder = sync_lock_take();
    if (holder)
        fprintf(stderr, "email-cli sync is already running (PID %d). Skipping.\n", holder);
    return holder == 0;
}

int email_service_sync(const Config *cfg, int force_reconcile) {
    if (!sync_begin()) return 0;
    int rc = sync_account(cfg, force_reconcile);
    sync_lock_release();
    return rc;
}

int email_service_sync_all(const char *only_account, int force_reconcile) {
    int count = 0;
    AccountEntry *accounts = config_list_accounts(&count);
    if (!accounts || count == 0) {
        fprintf(stderr, "No accounts configured.\n");
        config_free_account_list(accounts, count);
        return -1;
    }

    /* one lock for the whole run, so that none can start between two accounts */
    if (!sync_begin()) {
        config_free_account_list(accounts, count);
        return 0;
    }

    int errors = 0;
    int synced = 0;
    for (int i = 0; i < count; i++) {
        if (only_account && only_account[0] &&
            strcmp(accounts[i].name, only_account) != 0)
            continue;
        if (count > 1)
            printf("\n=== Syncing account: %s ===\n", accounts[i].name);
        if (store_open(accounts[i].cfg) != 0 ||
            sync_account(accounts[i].cfg, force_reconcile) < 0)
            errors++;
        synced++;
    }
    sync_lock_release();
    config_free_account_list(accounts, count);

    if (synced == 0) {
        fprintf(stderr, "Account '%s' not found.\n",
                only_account ? only_account : "");
        return -1;
    }
    return errors > 0 ? -1 : 0;
}

int email_service_rebuild_indexes(const char *only_account) {
    int count = 0;
    AccountEntry *accounts = config_list_accounts(&count);
    if (!accounts || count == 0) {
        fprintf(stderr, "No accounts configured.\n");
        config_free_account_list(accounts, count);
        return -1;
    }

    int errors = 0, done = 0;
    for (int i = 0; i < count; i++) {
        if (only_account && only_account[0] &&
            strcmp(accounts[i].name, only_account) != 0)
            continue;
        if (!accounts[i].cfg->gmail_mode) {
            printf("Account %s: IMAP accounts do not use label indexes — skipping.\n",
                   accounts[i].name);
            done++;
            continue;
        }
        printf("=== Rebuilding indexes: %s ===\n", accounts[i].name);
        if (store_open(accounts[i].cfg) != 0) {
            errors++;
            done++;
            continue;
        }
        {
            emc_account ra;
            mail_account_from_config(accounts[i].cfg, &ra);
            if (emc_rebuild_indexes(&ra) != EMC_OK)
                errors++;
        }
        done++;
    }
    config_free_account_list(accounts, count);

    if (done == 0) {
        fprintf(stderr, "Account '%s' not found.\n",
                only_account ? only_account : "");
        return -1;
    }
    return errors > 0 ? -1 : 0;
}

/* ── IMAP per-account custom label helpers for apply_rules ──────────── */

typedef struct { char uid[17]; char *labels; } UidLabel;

static void ul_free_all(UidLabel *arr, int count) {
    for (int i = 0; i < count; i++) free(arr[i].labels);
    free(arr);
}

static const char *ul_get(const UidLabel *arr, int count, const char *uid) {
    for (int i = 0; i < count; i++)
        if (strcmp(arr[i].uid, uid) == 0) return arr[i].labels;
    return NULL;
}

static void ul_set(UidLabel **arr, int *count, int *cap, const char *uid, const char *lbl) {
    for (int i = 0; i < *count; i++) {
        if (strcmp((*arr)[i].uid, uid) != 0) continue;
        free((*arr)[i].labels);
        (*arr)[i].labels = strdup(lbl);
        return;
    }
    if (*count >= *cap) {
        int nc = *cap ? *cap * 2 : 64;
        UidLabel *tmp = realloc(*arr, (size_t)nc * sizeof(UidLabel));
        if (!tmp) return;
        *arr = tmp; *cap = nc;
    }
    snprintf((*arr)[*count].uid, sizeof((*arr)[*count].uid), "%s", uid);
    (*arr)[*count].labels = strdup(lbl);
    (*count)++;
}

static UidLabel *ul_load(const char *path, int *count_out) {
    *count_out = 0;
    FILE *fp = fopen(path, "r");
    if (!fp) return NULL;
    int cap = 64;
    UidLabel *arr = malloc((size_t)cap * sizeof(UidLabel));
    if (!arr) { fclose(fp); return NULL; }
    char line[4096];
    while (fgets(line, sizeof(line), fp)) {
        char *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = '\0';
        char *lbl = tab + 1;
        char *nl = strchr(lbl, '\n');
        if (nl) *nl = '\0';
        if (*count_out >= cap) {
            cap *= 2;
            UidLabel *tmp = realloc(arr, (size_t)cap * sizeof(UidLabel));
            if (!tmp) break;
            arr = tmp;
        }
        snprintf(arr[*count_out].uid, 17, "%.16s", line);
        arr[*count_out].labels = strdup(lbl);
        (*count_out)++;
    }
    fclose(fp);
    return arr;
}

/* Writes the uid-label list; a failure is said on stderr and gives -1, and
 * then the old list stays (EMAIL-343). */
static int ul_save(const char *path, const UidLabel *arr, int count) {
    char tmp[8300];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *fp = fopen(tmp, "w");
    if (fp) {
        for (int i = 0; i < count; i++)
            fprintf(fp, "%s\t%s\n", arr[i].uid, arr[i].labels ? arr[i].labels : "");
    }
    if (!fp || fs_commit(&fp, tmp, path) != 0) {
        fprintf(stderr, "  WARN: cannot write %s: %s\n", path, strerror(errno));
        return -1;
    }
    return 0;
}

/* Return 1 if label s is present in comma-separated labels_csv */
static int csv_has_label(const char *csv, const char *s) {
    if (!csv || !s || !*s) return 0;
    size_t slen = strlen(s);
    const char *p = csv;
    while (*p) {
        const char *comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        if (len == slen && strncasecmp(p, s, slen) == 0) return 1;
        if (!comma) break;
        p = comma + 1;
    }
    return 0;
}

/* Build updated labels CSV: existing + add - rm */
char *csv_update_labels(const char *existing,
                                char **add, int add_n,
                                char **rm,  int rm_n) {
    char buf[4096] = "";
    /* Keep existing labels that are not in rm */
    if (existing && existing[0]) {
        char *copy = strdup(existing);
        char *tok = copy, *s;
        while (tok && *tok) {
            s = strchr(tok, ',');
            if (s) *s = '\0';
            int do_rm = 0;
            for (int i = 0; i < rm_n; i++)
                if (rm[i] && strcasecmp(tok, rm[i]) == 0) { do_rm = 1; break; }
            if (!do_rm) {
                if (buf[0]) strncat(buf, ",", sizeof(buf) - strlen(buf) - 1);
                strncat(buf, tok, sizeof(buf) - strlen(buf) - 1);
            }
            tok = s ? s + 1 : NULL;
        }
        free(copy);
    }
    /* Append add labels (skip duplicates) */
    for (int i = 0; i < add_n; i++) {
        if (!add[i] || !add[i][0]) continue;
        if (!csv_has_label(buf, add[i])) {
            if (buf[0]) strncat(buf, ",", sizeof(buf) - strlen(buf) - 1);
            strncat(buf, add[i], sizeof(buf) - strlen(buf) - 1);
        }
    }
    return strdup(buf);
}

/* ── apply_rules: history of one apply (EMAIL-315) ───────────────────── */

/* One step "ruleapply" per changed message, all of one apply sharing the apply
 * id in `ref`.  old_value: "labels=CSV flags=N"; new_value: the same, plus
 * " move=FOLDER" when a move was queued and " mid=MESSAGE-ID" (to find the
 * mail again when the move has run).  flags=-1: the account has no flags
 * (Gmail). */

/** True when a move of @p uid to @p target is already in the pending queue of @p folder. */
static int move_is_queued(const char *folder, const char *uid, const char *target) {
    int n = 0, found = 0;
    PendingMove *q = local_pending_move_load(folder, &n);
    for (int i = 0; q && i < n; i++)
        if (strcmp(q[i].uid, uid) == 0 && strcmp(q[i].target_folder, target) == 0) found = 1;
    free(q);
    return found;
}

static void rules_apply_id(char *buf, size_t size) {
    static int seq;
    snprintf(buf, size, "A%lx-%d-%d", (unsigned long)clock_now(), (int)getpid(), ++seq);
}

/* EMAIL-312: the step's `thing` says which rules gave the changes: "rules: NAME => +A -B | NAME2 => +C".
 * Only the changes that really happened are named (a label the message had already is not). */
static char *rules_why(const MailRules *rules, const int *idx, int n, const char *labels_csv,
                       const char *move) {
    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    if (!fp) return NULL;
    fputs("rules:", fp);
    int named = 0;
    for (int k = 0; k < n; k++) {
        const MailRule *r = &rules->rules[idx[k]];
        char ch[2048] = "";
        size_t cl = 0;
        for (int j = 0; j < r->then_add_count && cl + 300 < sizeof(ch); j++)
            if (!csv_has_label(labels_csv, r->then_add_label[j]))
                cl += (size_t)snprintf(ch + cl, sizeof(ch) - cl, " +%s", r->then_add_label[j]);
        for (int j = 0; j < r->then_rm_count && cl + 300 < sizeof(ch); j++)
            if (csv_has_label(labels_csv, r->then_rm_label[j]))
                cl += (size_t)snprintf(ch + cl, sizeof(ch) - cl, " -%s", r->then_rm_label[j]);
        if (r->then_move_folder && move && strcmp(r->then_move_folder, move) == 0 && cl + 300 < sizeof(ch))
            cl += (size_t)snprintf(ch + cl, sizeof(ch) - cl, " move=%s", r->then_move_folder);
        if (!cl) continue;
        fprintf(fp, "%s %s =>%s", named ? " |" : "", r->name ? r->name : "?", ch);
        named++;
    }
    fclose(fp);
    return buf;
}

static void note_rule_apply(const Config *cfg, const char *apply_id,
                            const char *folder, const char *uid,
                            const char *old_labels, int old_flags,
                            const char *new_labels, int new_flags,
                            const char *move, const char *mid, const char *why) {
    char obj[512];
    history_mail_object(cfg, folder, uid, obj, sizeof(obj));
    char *ov = NULL, *nv = NULL;
    size_t n = strlen(old_labels ? old_labels : "") + strlen(new_labels ? new_labels : "") +
               strlen(move ? move : "") + strlen(mid ? mid : "") + 128;
    ov = malloc(n); nv = malloc(n);
    if (ov && nv) {
        snprintf(ov, n, "labels=%s flags=%d", old_labels ? old_labels : "", old_flags);
        int w = snprintf(nv, n, "labels=%s flags=%d", new_labels ? new_labels : "", new_flags);
        if (move && move[0]) w += snprintf(nv + w, n - (size_t)w, " move=%s", move);
        if (mid && mid[0] && move && move[0]) snprintf(nv + w, n - (size_t)w, " mid=%s", mid);
        OpRecord r = { cfg->user ? cfg->user : "", "ruleapply", obj, why && why[0] ? why : "rules", ov, nv,
                       apply_id, OPH_REVERTABLE, 0 };
        op_history_record(&r);
    }
    free(ov); free(nv);
}

typedef struct { char *labels; int flags; char *move; char *mid; } RuleState;

static void rule_state_free(RuleState *st) {
    free(st->labels); free(st->move); free(st->mid);
    memset(st, 0, sizeof(*st));
}

static int rule_state_parse(const char *v, RuleState *st) {
    memset(st, 0, sizeof(*st));
    if (strncmp(v, "labels=", 7) != 0) return -1;
    const char *fl = strstr(v + 7, " flags=");
    if (!fl) return -1;
    st->labels = strndup(v + 7, (size_t)(fl - (v + 7)));
    st->flags = atoi(fl + 7);
    const char *mv = strstr(fl, " move=");
    const char *mi = strstr(fl, " mid=");
    if (mv) st->move = mi && mi > mv ? strndup(mv + 6, (size_t)(mi - (mv + 6))) : strdup(mv + 6);
    if (mi) st->mid = strdup(mi + 5);
    return st->labels ? 0 : -1;
}

/** Splits "mail FOLDER/UID" or "mail UID"; heap strings. */
static int rule_object_parse(const char *object, char **folder, char **uid) {
    if (strncmp(object, "mail ", 5) != 0) return -1;
    const char *p = object + 5, *slash = strrchr(p, '/');
    *folder = slash ? strndup(p, (size_t)(slash - p)) : strdup("");
    *uid = strdup(slash ? slash + 1 : p);
    return *folder && *uid ? 0 : -1;
}

/** Path of the account's applied_labels.tsv; "" when unknown. */
static void applied_labels_path(const Config *cfg, char *buf, size_t size) {
    const char *data_dir = platform_data_dir();
    buf[0] = '\0';
    if (data_dir && cfg->user && cfg->user[0])
        snprintf(buf, size, "%s/email-cli/accounts/%s/applied_labels.tsv", data_dir, cfg->user);
}

/** Queues the server side of taking back the label @p label (was added when
 *  @p was_added, removed otherwise) on an IMAP mail. */
static void queue_label_undo(const char *folder, const char *uid, const char *label,
                             int was_added) {
    if (was_added) {
        if (strcmp(label, "UNREAD") == 0)
            local_pending_flag_add(folder, uid, "\\Seen", 1);
        else if (strcasecmp(label, "_flagged") == 0)
            local_pending_flag_add(folder, uid, "\\Flagged", 0);
        else if (strcasecmp(label, "_junk") == 0 || strcasecmp(label, "_spam") == 0)
            local_pending_flag_add(folder, uid, "$Junk", 0);
        else if (strcasecmp(label, "_done") == 0)
            local_pending_flag_add(folder, uid, "$Done", 0);
        else if (strcasecmp(label, "_trash") == 0)
            local_pending_flag_add(folder, uid, "\\Deleted", 0);
    } else {
        if (strcmp(label, "UNREAD") == 0)
            local_pending_flag_add(folder, uid, "\\Seen", 0);
        else if (strcasecmp(label, "_flagged") == 0)
            local_pending_flag_add(folder, uid, "\\Flagged", 1);
    }
}

/** Calls fn(label, add, ctx) for each label of @p a not in @p b (add = @p add_a)
 *  and each label of @p b not in @p a (!add_a). */
typedef void (*label_diff_fn)(const char *label, int add, void *ctx);
static void label_diff(const char *from_csv, const char *to_csv, label_diff_fn fn, void *ctx) {
    for (int pass = 0; pass < 2; pass++) {
        const char *src = pass == 0 ? to_csv : from_csv;
        const char *other = pass == 0 ? from_csv : to_csv;
        char *copy = strdup(src ? src : "");
        if (!copy) return;
        char *save = NULL;
        for (char *t = strtok_r(copy, ",", &save); t; t = strtok_r(NULL, ",", &save))
            if (t[0] && !csv_has_label(other, t)) fn(t, pass == 0, ctx);
        free(copy);
    }
}

typedef struct { const char *folder, *uid; int gmail; } UndoCtx;

static void undo_label_cb(const char *label, int add, void *vctx) {
    UndoCtx *c = vctx;
    /* The step went from→to; `add` here is for undoing: a label in `from`
     * missing in `to` was removed by the rules, so it is added back. */
    if (c->gmail) {
        if (add) {
            label_idx_add(label, c->uid);
            local_hdr_update_labels("", c->uid, &label, 1, NULL, 0);
        } else {
            label_idx_remove(label, c->uid);
            local_hdr_update_labels("", c->uid, NULL, 0, &label, 1);
        }
        local_pending_label_add(c->uid, label, add);
    } else {
        queue_label_undo(c->folder, c->uid, label, !add);
    }
}

/** Reads the labels field of a Gmail .hdr into @p buf; -1 when no such mail. */
static int gmail_hdr_labels(const char *uid, char *buf, size_t size) {
    char *hdr = local_hdr_load("", uid);
    if (!hdr) return -1;
    char *p = hdr;
    for (int f = 0; f < 3; f++) {
        char *tab = strchr(p, '\t');
        if (!tab) { p += strlen(p); break; }
        p = tab + 1;
    }
    char *end = strchr(p, '\t');
    if (end) *end = '\0';
    char *nl = strchr(p, '\n');
    if (nl) *nl = '\0';
    snprintf(buf, size, "%s", p);
    free(hdr);
    return 0;
}

static int rules_overtaken(const OpStep *s, const char *what, char *refusal, size_t size) {
    snprintf(refusal, size, "step %lu was overtaken: %s of %s changed since the apply",
             s->id, what, s->object);
    return -1;
}

int email_service_rules_revert_step(const RevertEnv *env, const OpStep *s, char *refusal, size_t size) {
    const Config *cfg = env->cfg;
    RuleState was = {0}, now = {0};
    char *folder = NULL, *uid = NULL;
    int rc = -1;
    if (rule_state_parse(s->old_value, &was) != 0 || rule_state_parse(s->new_value, &now) != 0 ||
        rule_object_parse(s->object, &folder, &uid) != 0) {
        snprintf(refusal, size, "step %lu is not a rules apply step", s->id);
        goto out;
    }
    UndoCtx ctx = { folder, uid, cfg->gmail_mode };
    if (cfg->gmail_mode) {
        char cur[4096];
        if (gmail_hdr_labels(uid, cur, sizeof(cur)) != 0) {
            snprintf(refusal, size, "the local store has not the mail %s any more", uid);
            goto out;
        }
        if (strcmp(cur, now.labels) != 0) { rules_overtaken(s, "the labels", refusal, size); goto out; }
        label_diff(now.labels, was.labels, undo_label_cb, &ctx);
    } else {
        char lpath[8192];
        applied_labels_path(cfg, lpath, sizeof(lpath));
        int ul_count = 0, ul_cap = 0;
        UidLabel *ul = lpath[0] ? ul_load(lpath, &ul_count) : NULL;
        const char *cur = ul ? ul_get(ul, ul_count, uid) : NULL;
        Manifest *mf = manifest_load(folder);
        ManifestEntry *e = mf ? manifest_find(mf, uid) : NULL;
        if (strcmp(cur ? cur : "", now.labels) != 0) {
            rules_overtaken(s, "the labels", refusal, size);
        } else if (e && now.flags >= 0 && e->flags != now.flags) {
            rules_overtaken(s, "the flags", refusal, size);
        } else {
            int ok = 1, moved_back = 0;
            if (now.move) {
                int pn = 0, found = 0;
                PendingMove *pm = local_pending_move_load(folder, &pn);
                for (int i = 0; i < pn; i++)
                    if (strcmp(pm[i].uid, uid) == 0 && strcmp(pm[i].target_folder, now.move) == 0)
                        found = 1;
                if (found) {
                    local_pending_move_clear(folder);
                    int skipped = 0;
                    for (int i = 0; i < pn; i++) {
                        if (!skipped && strcmp(pm[i].uid, uid) == 0 &&
                            strcmp(pm[i].target_folder, now.move) == 0) { skipped = 1; continue; }
                        local_pending_move_add(folder, pm[i].uid, pm[i].target_folder);
                    }
                } else if (!now.mid || !now.mid[0]) {
                    snprintf(refusal, size, "the move of %s to '%s' already ran on the server "
                             "and the mail has no recorded Message-ID: not revertible",
                             s->object, now.move);
                    ok = 0;
                } else if (history_move_back(env, now.mid, now.move, folder, refusal, size) != 0) {
                    ok = 0;
                } else {
                    moved_back = 1;
                }
                free(pm);
            }
            if (ok) {
                ul_set(&ul, &ul_count, &ul_cap, uid, was.labels);
                if (lpath[0]) ul_save(lpath, ul, ul_count);
                if (e && was.flags >= 0 && e->flags != was.flags) {
                    e->flags = was.flags;
                    local_hdr_update_flags(folder, uid, was.flags);
                    manifest_save(folder, mf);
                }
                if (!moved_back) label_diff(now.labels, was.labels, undo_label_cb, &ctx);
                rc = 0;
            }
        }
        manifest_free(mf);
        if (ul) ul_free_all(ul, ul_count);
        if (rc != 0) goto out;
    }
    {
        OpRecord r = { s->account, s->op, s->object, s->thing, s->new_value, s->old_value,
                       s->ref, OPH_IRREVERSIBLE, 0 };
        op_history_record(&r);
    }
    rc = 0;
out:
    rule_state_free(&was); rule_state_free(&now);
    free(folder); free(uid);
    return rc;
}

int email_service_rules_revert_to(FILE *out, FILE *err, const char *only_account,
                                  const HistoryBackend *backend) {
    OpHistory h = {0};
    if (op_history_load(NULL, NULL, &h) != 0) {
        fprintf(err, "The history could not be read.\n");
        return -1;
    }
    const OpStep *last = NULL;
    for (int i = h.count - 1; i >= 0 && !last; i--) {
        const OpStep *s = &h.steps[i];
        if (strcmp(s->op, "ruleapply") != 0 || s->kind != OPH_REVERTABLE ||
            op_history_reverted_by(&h, s->id) != 0 || s->reverts != 0)
            continue;
        if (only_account && only_account[0] && strcmp(s->account, only_account) != 0) continue;
        last = s;
    }
    if (!last) {
        fprintf(err, "No rules apply to revert.\n");
        op_history_free(&h);
        return -1;
    }
    char apply_id[128], account[512];
    snprintf(apply_id, sizeof(apply_id), "%s", last->ref);
    snprintf(account, sizeof(account), "%s", last->account);
    Config *cfg = account_with_store(account);
    if (!cfg) {
        fprintf(err, "The account '%s' of the last rules apply is not configured, "
                "or its local store cannot be opened.\n", account);
        op_history_free(&h);
        return -1;
    }
    int restored = 0, failed = 0;
    for (int i = h.count - 1; i >= 0; i--) {
        const OpStep *s = &h.steps[i];
        if (strcmp(s->op, "ruleapply") != 0 || s->kind != OPH_REVERTABLE || s->reverts != 0 ||
            strcmp(s->ref, apply_id) != 0 || strcmp(s->account, account) != 0 ||
            op_history_reverted_by(&h, s->id) != 0)
            continue;
        char refusal[1024] = "";
        if (op_history_may_revert(&h, s, refusal, sizeof(refusal)) != 0) {
            failed++;
            if (failed <= 10) fprintf(err, "  not restored: %s\n", refusal);
            continue;
        }
        op_history_revert_begin(s->id);
        const RevertEnv env = { cfg, backend };
        int rc = email_service_rules_revert_step(&env, s, refusal, sizeof(refusal));
        op_history_revert_end();
        if (rc == 0) restored++;
        else {
            failed++;
            if (failed <= 10) fprintf(err, "  not restored: %s\n", refusal);
        }
    }
    config_free(cfg);
    op_history_free(&h);
    fprintf(out, "Rules apply %s reverted: %d message(s) restored, %d not restorable.\n",
            apply_id, restored, failed);
    return failed ? -1 : 0;
}

int email_service_rules_revert(FILE *out, const char *only_account) {
    return email_service_rules_revert_to(out, stderr, only_account, NULL);
}

/* ── apply_rules: print rule match lines ─────────────────────────────── */
static void count_rule_matches(const MailRules *rules, int *counts,
                               const MailMsgCtx *ctx, const char *labels) {
    if (!counts) return;
    for (int r = 0; r < rules->count; r++)
        if (mail_rule_matches_ctx(&rules->rules[r], ctx, labels))
            counts[r]++;
}

/* EMAIL-313: the context of a stored message for rules apply: the raw message
 * when the local store has it (body and date included), else the cached
 * decoded From and Subject. */
static void apply_ctx_for(MailMsgCtx *ctx, const char *folder, const char *uid,
                          const char *from, const char *subject, time_t now) {
    char *raw = local_msg_load(folder, uid);
    if (raw) {
        mail_msg_ctx_from_raw(ctx, raw, now);
        free(raw);
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->now     = now;
    ctx->from    = from    ? strdup(from)    : NULL;
    ctx->subject = subject ? strdup(subject) : NULL;
}

/* Gmail .hdr holds label ids; the rules see label names (as on sync). */
static char *gmail_label_names_csv(const char *ids_csv) {
    size_t cap = (ids_csv ? strlen(ids_csv) : 0) + 1;
    char *out = calloc(cap + 1, 1);
    if (!out || !ids_csv) return out;
    char *copy = strdup(ids_csv);
    if (!copy) return out;
    char *tok = copy, *sep;
    while (tok && *tok) {
        sep = strchr(tok, ',');
        if (sep) *sep = '\0';
        char *name = local_gmail_label_name_lookup(tok);
        const char *use = name ? name : tok;
        size_t need = strlen(out) + strlen(use) + 2;
        if (need > cap) {
            char *nb = realloc(out, need + 1);
            if (!nb) { free(name); break; }
            out = nb; cap = need;
        }
        if (out[0]) strcat(out, ",");
        strcat(out, use);
        free(name);
        tok = sep ? sep + 1 : NULL;
    }
    free(copy);
    return out;
}

static void print_rule_matches(FILE *out, const MailRules *rules,
                                const MailMsgCtx *ctx, const char *labels,
                                const char *uid, int dry_run) {
    for (int r = 0; r < rules->count; r++) {
        if (!mail_rule_matches_ctx(&rules->rules[r], ctx, labels))
            continue;
        const MailRule *mr = &rules->rules[r];
        fprintf(out, "  %s \"%s\" \xe2\x86\x92 uid:%s",
               dry_run ? "[dry-run]" : "[rule]",
               mr->name ? mr->name : "?", uid);
        for (int j = 0; j < mr->then_add_count; j++)
            fprintf(out, "  +%s", mr->then_add_label[j]);
        for (int j = 0; j < mr->then_rm_count; j++)
            fprintf(out, "  -%s", mr->then_rm_label[j]);
        if (mr->then_move_folder)
            fprintf(out, "  \xe2\x86\x92%s", mr->then_move_folder);
        fprintf(out, "\n");
    }
}

/* The rules of account @p a with its store opened, the faults of the rules
 * file said on @p out (EMAIL-314); NULL with @p store_failed 1 when the store
 * cannot be opened (reported). */
static MailRules *account_rules(FILE *out, const AccountEntry *a, int *store_failed) {
    *store_failed = store_open(a->cfg) != 0;
    if (*store_failed) return NULL;
    MailRules *rules = mail_rules_load(a->name);
    mail_rules_report_errors(out, a->name, rules);
    return rules;
}

int email_service_apply_rules_to(FILE *out, const char *only_account,
                                 int dry_run, int verbose) {
    const time_t rules_now = clock_now();   /* the age conditions of this run (EMAIL-338) */
    int count = 0;
    AccountEntry *accounts = config_list_accounts(&count);
    if (!accounts || count == 0) {
        fprintf(stderr, "No accounts configured.\n");
        config_free_account_list(accounts, count);
        return -1;
    }

    int errors = 0, done = 0;
    int total_fired = 0;
    for (int i = 0; i < count; i++) {
        if (only_account && only_account[0] &&
            strcmp(accounts[i].name, only_account) != 0)
            continue;

        fprintf(out, "=== %s rules: %s ===\n",
               dry_run ? "Dry-run" : "Applying", accounts[i].name);
        int store_failed = 0;
        MailRules *rules = account_rules(out, &accounts[i], &store_failed);
        errors += store_failed;
        if (!rules || rules->count == 0) {
            fprintf(out, "  No rules found for %s.\n", accounts[i].name);
            mail_rules_free(rules);
            done++;
            continue;
        }

        int fired_total = 0;
        int *rule_counts = calloc((size_t)rules->count, sizeof(int));
        char apply_id[96] = "";
        rules_apply_id(apply_id, sizeof(apply_id));

        if (accounts[i].cfg->gmail_mode) {
            /* ── Gmail path: .hdr files are tab-separated ── */
            char (*uids)[17] = NULL;
            int uid_count = 0;
            local_hdr_list_all_uids("", &uids, &uid_count);

            for (int u = 0; u < uid_count; u++) {
                const char *uid = uids[u];
                char *hdr = local_hdr_load("", uid);
                if (!hdr) continue;

                /* Parse: from\tsubject\tdate\tlabels\tflags */
                char *fields[5] = {NULL};
                char *p = hdr;
                for (int f = 0; f < 5; f++) {
                    fields[f] = p;
                    char *tab = strchr(p, '\t');
                    if (tab) { *tab = '\0'; p = tab + 1; }
                    else     { p += strlen(p); }
                }
                for (int f = 0; f < 5; f++) {
                    if (fields[f]) {
                        char *nl = strchr(fields[f], '\n');
                        if (nl) *nl = '\0';
                    }
                }

                char **add_out = NULL; int add_count = 0;
                char **rm_out  = NULL; int rm_count  = 0;
                MailMsgCtx mctx;
                apply_ctx_for(&mctx, "", uid, fields[0], fields[1], rules_now);
                char *lnames = gmail_label_names_csv(fields[3]);
                int fired_idx[64];
                int fired = mail_rules_apply_ctx_trace(rules, &mctx, lnames,
                                                       &add_out, &add_count,
                                                       &rm_out,  &rm_count, NULL,
                                                       fired_idx, 64);
                if (fired > 0) {
                    /* Idempotency: skip if all changes already applied */
                    int has_new = 0;
                    for (int j = 0; j < add_count && !has_new; j++)
                        if (!csv_has_label(fields[3], add_out[j])) has_new = 1;
                    for (int j = 0; j < rm_count && !has_new; j++)
                        if (csv_has_label(fields[3], rm_out[j])) has_new = 1;

                    if (has_new) {
                        if (verbose || dry_run)
                            print_rule_matches(out, rules, &mctx, lnames, uid, dry_run);
                        fired_total++;
                        count_rule_matches(rules, rule_counts, &mctx, lnames);
                        if (!dry_run) {
                            char old_lbl[4096];
                            snprintf(old_lbl, sizeof(old_lbl), "%s", fields[3] ? fields[3] : "");
                            local_hdr_update_labels("", uid,
                                                     (const char **)add_out, add_count,
                                                     (const char **)rm_out,  rm_count);
                            char new_lbl[4096] = "";
                            gmail_hdr_labels(uid, new_lbl, sizeof(new_lbl));
                            char *why = rules_why(rules, fired_idx, fired < 64 ? fired : 64,
                                                  old_lbl, NULL);
                            note_rule_apply(accounts[i].cfg, apply_id, "", uid,
                                            old_lbl, -1, new_lbl, -1, NULL, NULL, why);
                            free(why);
                            for (int j = 0; j < add_count; j++) {
                                label_idx_add(add_out[j], uid);
                                local_pending_label_add(uid, add_out[j], 1);
                            }
                            for (int j = 0; j < rm_count;  j++) {
                                label_idx_remove(rm_out[j], uid);
                                local_pending_label_add(uid, rm_out[j], 0);
                            }
                        }
                    }
                    for (int j = 0; j < add_count; j++) free(add_out[j]);
                    for (int j = 0; j < rm_count;  j++) free(rm_out[j]);
                    free(add_out); free(rm_out);
                }
                free(lnames);
                mail_msg_ctx_free(&mctx);
                free(hdr);
            }
            free(uids);

        } else {
            /* ── IMAP path: use manifest + per-account applied_labels.tsv ── */
            const char *imap_folder = (accounts[i].cfg->folder && accounts[i].cfg->folder[0])
                                      ? accounts[i].cfg->folder : "INBOX";

            /* Path to applied labels persistence file */
            const char *data_dir = platform_data_dir();
            char lpath[8192] = "";
            if (data_dir && accounts[i].cfg->user && accounts[i].cfg->user[0])
                snprintf(lpath, sizeof(lpath), "%s/email-cli/accounts/%s/applied_labels.tsv",
                         data_dir, accounts[i].cfg->user);

            /* Load existing custom labels */
            int ul_count = 0, ul_cap = 0;
            UidLabel *ul_arr = NULL;
            if (lpath[0]) ul_arr = ul_load(lpath, &ul_count);
            int ul_dirty = 0;

            /* Iterate over manifest entries (decoded from/subject + flags) */
            Manifest *mf = manifest_load(imap_folder);
            if (!mf || mf->count == 0) {
                fprintf(out, "  No messages found in folder %s.\n", imap_folder);
                manifest_free(mf);
                if (ul_arr) ul_free_all(ul_arr, ul_count);
                free(rule_counts);
                mail_rules_free(rules);
                done++;
                continue;
            }

            int mf_dirty = 0;
            /* Standard label→flag mapping */
            static const struct { const char *lbl; int flag; } lmap[] = {
                { "_junk",     MSG_FLAG_JUNK     },
                { "_spam",     MSG_FLAG_JUNK     },
                { "_phishing", MSG_FLAG_PHISHING },
                { "_done",     MSG_FLAG_DONE     },
                { "_flagged",  MSG_FLAG_FLAGGED  },
            };
            const int lmap_n = (int)(sizeof(lmap) / sizeof(lmap[0]));

            /* Label→IMAP flag mapping for pending_flags queue */
            static const struct {
                const char *lbl;
                const char *imap_flag;
                int add;
            } fmap[] = {
                { "UNREAD",    "\\Seen",     0 },
                { "_flagged",  "\\Flagged",  1 },
                { "_junk",     "$Junk",      1 },
                { "_spam",     "$Junk",      1 },
                { "_done",     "$Done",      1 },
                { "_trash",    "\\Deleted",  1 },
            };
            const int fmap_n = (int)(sizeof(fmap) / sizeof(fmap[0]));

            char *move_folder = NULL;

            for (int u = 0; u < mf->count; u++) {
                ManifestEntry *e = &mf->entries[u];

                /* Existing labels: custom (from persistence file) */
                const char *existing = ul_arr ? ul_get(ul_arr, ul_count, e->uid) : NULL;

                char **add_out = NULL; int add_count = 0;
                char **rm_out  = NULL; int rm_count  = 0;
                MailMsgCtx mctx;
                apply_ctx_for(&mctx, imap_folder, e->uid, e->from, e->subject, rules_now);
                int fired_idx[64];
                int fired = mail_rules_apply_ctx_trace(rules, &mctx, existing,
                                                       &add_out, &add_count,
                                                       &rm_out,  &rm_count,
                                                       &move_folder, fired_idx, 64);
                if (fired > 0) {
                    /* Check if any new custom labels would be added/removed */
                    int has_new = 0;
                    for (int j = 0; j < add_count && !has_new; j++)
                        if (!csv_has_label(existing, add_out[j])) has_new = 1;
                    for (int j = 0; j < rm_count && !has_new; j++)
                        if (csv_has_label(existing, rm_out[j])) has_new = 1;

                    /* Also check if any standard flag labels would change */
                    int new_flags = e->flags;
                    for (int j = 0; j < add_count; j++)
                        for (int k = 0; k < lmap_n; k++)
                            if (strcasecmp(add_out[j], lmap[k].lbl) == 0)
                                new_flags |= lmap[k].flag;
                    for (int j = 0; j < rm_count; j++)
                        for (int k = 0; k < lmap_n; k++)
                            if (strcasecmp(rm_out[j], lmap[k].lbl) == 0)
                                new_flags &= ~lmap[k].flag;
                    if (new_flags != e->flags) has_new = 1;

                    /* Also fire if a folder move is requested and is not yet
                     * queued (a second apply changes nothing, EMAIL-318). */
                    if (move_folder && !move_is_queued(imap_folder, e->uid, move_folder) &&
                        strcmp(move_folder, imap_folder) != 0)
                        has_new = 1;

                    if (has_new) {
                        if (verbose || dry_run)
                            print_rule_matches(out, rules, &mctx, existing, e->uid, dry_run);
                        fired_total++;
                        count_rule_matches(rules, rule_counts, &mctx, existing);
                        if (!dry_run) {
                            int old_flags = e->flags;
                            /* Persist custom labels */
                            char *new_lbl = csv_update_labels(existing,
                                                               add_out, add_count,
                                                               rm_out,  rm_count);
                            char *mid = move_folder ? history_message_id(imap_folder, e->uid) : NULL;
                            char *why = rules_why(rules, fired_idx, fired < 64 ? fired : 64,
                                                  existing, move_folder);
                            note_rule_apply(accounts[i].cfg, apply_id, imap_folder, e->uid,
                                            existing, old_flags, new_lbl, new_flags,
                                            move_folder, mid, why);
                            free(why);
                            free(mid);
                            ul_set(&ul_arr, &ul_count, &ul_cap, e->uid,
                                   new_lbl ? new_lbl : "");
                            free(new_lbl);
                            ul_dirty = 1;

                            /* Update manifest flags for standard labels */
                            if (new_flags != e->flags) {
                                e->flags = new_flags;
                                local_hdr_update_flags(imap_folder, e->uid, new_flags);
                                mf_dirty = 1;
                            }

                            /* Queue pending IMAP operations for server push */
                            for (int j = 0; j < add_count; j++) {
                                if (strcmp(add_out[j], "UNREAD") == 0)
                                    local_pending_flag_add(imap_folder, e->uid, "\\Seen", 0);
                                for (int k = 1; k < fmap_n; k++)
                                    if (strcasecmp(add_out[j], fmap[k].lbl) == 0)
                                        local_pending_flag_add(imap_folder, e->uid,
                                                               fmap[k].imap_flag, 1);
                            }
                            for (int j = 0; j < rm_count; j++) {
                                if (strcmp(rm_out[j], "UNREAD") == 0)
                                    local_pending_flag_add(imap_folder, e->uid, "\\Seen", 1);
                                if (strcasecmp(rm_out[j], "_flagged") == 0)
                                    local_pending_flag_add(imap_folder, e->uid, "\\Flagged", 0);
                            }
                            if (move_folder)
                                local_pending_move_add(imap_folder, e->uid, move_folder);
                        }
                    }
                    for (int j = 0; j < add_count; j++) free(add_out[j]);
                    for (int j = 0; j < rm_count;  j++) free(rm_out[j]);
                    free(add_out); free(rm_out);
                }
                mail_msg_ctx_free(&mctx);
                free(move_folder); move_folder = NULL;
            }

            if (!dry_run && mf_dirty) manifest_save(imap_folder, mf);
            if (!dry_run && ul_dirty && lpath[0]) ul_save(lpath, ul_arr, ul_count);
            manifest_free(mf);
            if (ul_arr) ul_free_all(ul_arr, ul_count);
        }

        for (int r = 0; rule_counts && r < rules->count; r++)
            if (rule_counts[r] > 0)
                fprintf(out, "  Rule \"%s\": %d message(s)\n",
                        rules->rules[r].name ? rules->rules[r].name : "?", rule_counts[r]);
        free(rule_counts);
        mail_rules_free(rules);
        if (dry_run)
            fprintf(out, "  Rules dry-run: %d message(s) would be modified.\n", fired_total);
        else {
            fprintf(out, "  Rules applied: %d message(s) modified.\n", fired_total);
            if (fired_total > 0)
                fprintf(out, "  Undo with: email-cli rules revert\n");
        }
        total_fired += fired_total;
        done++;
    }
    config_free_account_list(accounts, count);

    if (done == 0) {
        fprintf(stderr, "Account '%s' not found.\n",
                only_account ? only_account : "");
        return -1;
    }
    return errors > 0 ? -1 : total_fired;
}

int email_service_apply_rules(const char *only_account, int dry_run, int verbose) {
    return email_service_apply_rules_to(stdout, only_account, dry_run, verbose);
}

/* ── The rules overview, preview and test (EMAIL-312) ────────────────── */

/** 1 when two cache keys name the same message ("42" == "0000000000000042"; hex ignores case). */
static int rule_uid_equal(const char *a, const char *b) {
    while (*a == '0') a++;
    while (*b == '0') b++;
    return strcasecmp(a, b) == 0;
}

int email_service_rules_scan(const char *account, RuleScanFn fn, void *ctx) {
    Config *cfg = account_with_store(account);
    if (!cfg) return -1;
    int seen = 0, stop = 0;
    if (cfg->gmail_mode) {
        char (*uids)[17] = NULL;
        int uid_count = 0;
        local_hdr_list_all_uids("", &uids, &uid_count);
        for (int u = 0; u < uid_count && !stop; u++) {
            char *hdr = local_hdr_load("", uids[u]);
            if (!hdr) continue;
            char *fields[5] = {NULL};
            char *p = hdr;
            for (int f = 0; f < 5; f++) {
                fields[f] = p;
                char *tab = strchr(p, '\t');
                if (tab) { *tab = '\0'; p = tab + 1; }
                else     { p += strlen(p); }
            }
            for (int f = 0; f < 5; f++) {
                char *nl = fields[f] ? strchr(fields[f], '\n') : NULL;
                if (nl) *nl = '\0';
            }
            char *lnames = gmail_label_names_csv(fields[3]);
            RuleScanMsg m = { uids[u], "", fields[0] ? fields[0] : "", fields[1] ? fields[1] : "",
                              lnames };
            seen++;
            stop = fn(&m, ctx);
            free(lnames);
            free(hdr);
        }
        free(uids);
    } else {
        const char *folder = (cfg->folder && cfg->folder[0]) ? cfg->folder : "INBOX";
        const char *data_dir = platform_data_dir();
        char lpath[8192] = "";
        if (data_dir && cfg->user && cfg->user[0])
            snprintf(lpath, sizeof(lpath), "%s/email-cli/accounts/%s/applied_labels.tsv",
                     data_dir, cfg->user);
        int ul_count = 0;
        UidLabel *ul = lpath[0] ? ul_load(lpath, &ul_count) : NULL;
        Manifest *mf = manifest_load(folder);
        for (int u = 0; mf && u < mf->count && !stop; u++) {
            const ManifestEntry *e = &mf->entries[u];
            RuleScanMsg m = { e->uid, folder, e->from ? e->from : "", e->subject ? e->subject : "",
                              ul ? ul_get(ul, ul_count, e->uid) : NULL };
            seen++;
            stop = fn(&m, ctx);
        }
        manifest_free(mf);
        if (ul) ul_free_all(ul, ul_count);
    }
    config_free(cfg);
    return seen;
}

/** The rule names a ruleapply step's `thing` names ("rules: A => +x | B => -y"). */
static int rule_step_names(const char *thing, int (*fn)(const char *name, size_t len, void *ctx),
                           void *ctx) {
    if (strncmp(thing, "rules:", 6) != 0) return 0;
    const char *p = thing + 6;
    while (*p) {
        while (*p == ' ') p++;
        const char *arrow = strstr(p, " =>");
        if (!arrow) break;
        if (fn(p, (size_t)(arrow - p), ctx)) return 1;
        const char *bar = strstr(arrow, " | ");
        if (!bar) break;
        p = bar + 3;
    }
    return 0;
}

typedef struct { const char *name; } NameCtx;
static int rule_name_is(const char *name, size_t len, void *vctx) {
    const NameCtx *c = vctx;
    return strlen(c->name) == len && strncmp(c->name, name, len) == 0;
}

typedef struct { const MailRules *rules; RuleStat *stats; time_t now; } StatsCtx;
static int stats_cb(const RuleScanMsg *m, void *vctx) {
    StatsCtx *c = vctx;
    MailMsgCtx mc;
    apply_ctx_for(&mc, m->folder, m->uid, m->from, m->subject, c->now);
    for (int r = 0; r < c->rules->count; r++) {
        MailRule probe = c->rules->rules[r];
        probe.disabled = 0;           /* an off rule shows what it would match */
        if (mail_rule_matches_ctx(&probe, &mc, m->labels))
            c->stats[r].matches++;
    }
    mail_msg_ctx_free(&mc);
    return 0;
}

int email_service_rules_stats(const char *account, const MailRules *rules, RuleStat *stats) {
    memset(stats, 0, (size_t)rules->count * sizeof(RuleStat));
    StatsCtx c = { rules, stats, clock_now() };
    if (email_service_rules_scan(account, stats_cb, &c) < 0) return -1;
    OpHistory h = {0};
    if (op_history_load(account, NULL, &h) == 0) {
        for (int i = 0; i < h.count; i++) {
            const OpStep *s = &h.steps[i];
            if (strcmp(s->op, "ruleapply") != 0 || s->reverts != 0 ||
                op_history_reverted_by(&h, s->id) != 0 || !s->time || strlen(s->time) < 16)
                continue;
            for (int r = 0; r < rules->count; r++) {
                NameCtx nc = { rules->rules[r].name ? rules->rules[r].name : "" };
                if (rule_step_names(s->thing, rule_name_is, &nc)) {
                    snprintf(stats[r].last, sizeof(stats[r].last), "%.10s %.5s", s->time, s->time + 11);
                }
            }
        }
        op_history_free(&h);
    }
    return 0;
}

typedef struct {
    MailRule rule;
    int total, count, max_first;
    RulePreviewMsg *first;
    time_t now;
} PreviewCtx;

static int preview_cb(const RuleScanMsg *m, void *vctx) {
    PreviewCtx *c = vctx;
    c->total++;
    MailMsgCtx mc;
    apply_ctx_for(&mc, m->folder, m->uid, m->from, m->subject, c->now);
    int hit = mail_rule_matches_ctx(&c->rule, &mc, m->labels);
    mail_msg_ctx_free(&mc);
    if (!hit)
        return 0;
    if (c->count < c->max_first) {
        RulePreviewMsg *o = &c->first[c->count];
        snprintf(o->uid, sizeof(o->uid), "%s", m->uid);
        snprintf(o->from, sizeof(o->from), "%s", m->from);
        snprintf(o->subject, sizeof(o->subject), "%s", m->subject);
    }
    c->count++;
    return 0;
}

int email_service_rules_preview(const char *account, const char *when, int *total, int *count,
                                RulePreviewMsg *first, int max_first) {
    *total = 0; *count = 0;
    WhenNode *t = when_parse(when);
    if (!t) return -1;
    when_node_free(t);
    PreviewCtx c = { {0}, 0, 0, max_first, first, clock_now() };
    c.rule.when = (char *)when;
    if (email_service_rules_scan(account, preview_cb, &c) < 0) return -1;
    *total = c.total;
    *count = c.count;
    return 0;
}

typedef struct { const char *key; int by_id; RuleScanMsg msg; char *from, *subject, *labels, *uid, *folder; int found; } FindCtx;

static int find_cb(const RuleScanMsg *m, void *vctx) {
    FindCtx *c = vctx;
    int hit = 0;
    if (c->by_id) {
        char *id = history_message_id(m->folder, m->uid);
        hit = id && strcmp(id, c->key) == 0;
        free(id);
    } else {
        hit = rule_uid_equal(m->uid, c->key);
    }
    if (!hit) return 0;
    c->found = 1;
    c->uid = strdup(m->uid); c->folder = strdup(m->folder);
    c->from = strdup(m->from); c->subject = strdup(m->subject);
    c->labels = m->labels ? strdup(m->labels) : NULL;
    return 1;
}

/** Prints the earlier applies' reasons for the mail at @p uid: "label X added by rule Y". */
static void rules_print_history(FILE *out, const char *account, const char *uid) {
    OpHistory h = {0};
    if (op_history_load(account, NULL, &h) != 0) return;
    int printed = 0;
    for (int i = h.count - 1; i >= 0; i--) {
        const OpStep *s = &h.steps[i];
        if (strcmp(s->op, "ruleapply") != 0 || s->reverts != 0 ||
            op_history_reverted_by(&h, s->id) != 0 || strncmp(s->object, "mail ", 5) != 0)
            continue;
        const char *slash = strrchr(s->object, '/');
        if (!rule_uid_equal(slash ? slash + 1 : s->object + 5, uid)) continue;
        if (!printed) fprintf(out, "Changed by an earlier apply:\n");
        printed++;
        fprintf(out, "  %.10s %.5s  ", s->time ? s->time : "", s->time && strlen(s->time) > 11 ? s->time + 11 : "");
        if (strncmp(s->thing, "rules:", 6) == 0) {
            const char *p = s->thing + 6;
            while (*p) {
                while (*p == ' ') p++;
                const char *bar = strstr(p, " | ");
                int n = bar ? (int)(bar - p) : (int)strlen(p);
                const char *arrow = strstr(p, " =>");
                if (arrow && arrow >= p + n) arrow = NULL;
                if (arrow)
                    fprintf(out, "rule \"%.*s\" gave%.*s; ", (int)(arrow - p), p,
                            n - (int)(arrow - p) - 3, arrow + 3);
                else
                    fprintf(out, "%.*s; ", n, p);
                if (!bar) break;
                p = bar + 3;
            }
        } else {
            fprintf(out, "a rule (not recorded which)");
        }
        fprintf(out, "\n");
    }
    if (!printed) fprintf(out, "No apply has changed this message yet.\n");
    op_history_free(&h);
}

int email_service_rules_test(FILE *out, const char *account, const char *key) {
    FindCtx fc = { key, key && (key[0] == '<' || strchr(key, '@')), {0}, NULL, NULL, NULL, NULL, NULL, 0 };
    if (email_service_rules_scan(account, find_cb, &fc) < 0 || !fc.found) {
        free(fc.from); free(fc.subject); free(fc.labels); free(fc.uid); free(fc.folder);
        return -1;
    }
    const char *const head[] = { fc.uid, fc.from, fc.subject, fc.labels && fc.labels[0] ? fc.labels : "(none)" };
    cli_print_clean(out, "Message %s\n  From:    %s\n  Subject: %s\n  Labels:  %s\n\n", head);
    MailRules *rules = mail_rules_load(account);
    int n = rules ? rules->count : 0;
    int fired_idx[64];
    char **add = NULL, **rm = NULL;
    int na = 0, nr = 0, fired = 0;
    char *move = NULL;
    MailMsgCtx mc;
    apply_ctx_for(&mc, fc.folder ? fc.folder : "", fc.uid, fc.from, fc.subject,
                  clock_now());
    if (n > 0)
        fired = mail_rules_apply_ctx_trace(rules, &mc, fc.labels,
                                           &add, &na, &rm, &nr, &move, fired_idx, 64);
    if (fired > 64) fired = 64;
    if (fired <= 0) {
        fprintf(out, "No rule matches this message.\n");
    } else {
        fprintf(out, "%d rule%s match this message:\n", fired, fired == 1 ? "" : "s");
        for (int k = 0; k < fired; k++) {
            char *sum = mail_rule_summary(&rules->rules[fired_idx[k]]);
            fprintf(out, "  %d. \"%s\": %s\n", fired_idx[k] + 1,
                    rules->rules[fired_idx[k]].name ? rules->rules[fired_idx[k]].name : "?",
                    sum ? sum : "");
            free(sum);
        }
    }
    for (int i = 0; i < n; i++)
        if (rules->rules[i].disabled &&
            mail_rule_matches_ctx(&(MailRule){ .when = rules->rules[i].when }, &mc, fc.labels))
            fprintf(out, "  (rule %d \"%s\" would match but is switched off)\n", i + 1,
                    rules->rules[i].name ? rules->rules[i].name : "?");
    for (int j = 0; j < na; j++) free(add[j]);
    for (int j = 0; j < nr; j++) free(rm[j]);
    free(add); free(rm); free(move);
    mail_msg_ctx_free(&mc);
    fprintf(out, "\n");
    rules_print_history(out, account, fc.uid);
    mail_rules_free(rules);
    free(fc.from); free(fc.subject); free(fc.labels); free(fc.uid); free(fc.folder);
    return 0;
}

typedef struct { char **v; int n, cap; } LabelSet;
static int labels_cb(const RuleScanMsg *m, void *vctx) {
    LabelSet *ls = vctx;
    if (!m->labels || !m->labels[0]) return 0;
    char *copy = strdup(m->labels), *save = NULL;
    if (!copy) return 0;
    for (char *t = strtok_r(copy, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
        int have = 0;
        for (int i = 0; i < ls->n && !have; i++) have = strcmp(ls->v[i], t) == 0;
        if (have || ls->n >= 500) continue;
        if (ls->n == ls->cap) {
            int nc = ls->cap ? ls->cap * 2 : 16;
            char **x = realloc(ls->v, (size_t)nc * sizeof(char *));
            if (!x) break;
            ls->v = x; ls->cap = nc;
        }
        ls->v[ls->n++] = strdup(t);
    }
    free(copy);
    return 0;
}

char **email_service_rules_known_labels(const char *account, int *count) {
    LabelSet ls = {0};
    email_service_rules_scan(account, labels_cb, &ls);
    *count = ls.n;
    return ls.v;
}

int email_service_rebuild_contacts(const char *only_account) {
    int count = 0;
    AccountEntry *accounts = config_list_accounts(&count);
    if (!accounts || count == 0) {
        fprintf(stderr, "No accounts configured.\n");
        config_free_account_list(accounts, count);
        return -1;
    }

    int done = 0, errors = 0;
    for (int i = 0; i < count; i++) {
        if (only_account && only_account[0] &&
            strcmp(accounts[i].name, only_account) != 0)
            continue;
        printf("=== Rebuilding contacts: %s ===\n", accounts[i].name);
        done++;
        if (store_open(accounts[i].cfg) != 0) { errors++; continue; }
        local_contacts_rebuild();
        printf("Contacts rebuilt for %s\n", accounts[i].name);
    }
    config_free_account_list(accounts, count);

    if (done == 0) {
        fprintf(stderr, "Account '%s' not found.\n",
                only_account ? only_account : "");
        return -1;
    }
    return errors > 0 ? -1 : 0;
}

/* ── Credential check ────────────────────────────────────────────────── */

int email_service_check_credential(const Config *cfg) {
    if (!cfg) return -1;

    const char *who   = cfg->user ? cfg->user : "(no username set)";
    const char *where = cfg->gmail_mode ? "the Gmail API"
                                        : (cfg->host ? cfg->host : "(no host set)");

    printf("Checking the connection to %s...\n", where);
    fflush(stdout);

    EMC_AUTO_CLOSE emc_client *mc = make_mail(cfg);
    if (!mc) {
        /* Why it failed is reported by the layer that knows: imap_connect()
         * names a rejected login, gmail_auth_refresh() names a revoked
         * authorization.  Here we only say which answer we got. */
        fprintf(stderr, "The server did not accept the connection for %s.\n", who);
        return -1;
    }

    printf("Connected: %s accepted by %s.\n", who, where);
    return 0;
}

/* ── Attachment service functions ───────────────────────────────────── */

/* Load raw message for uid (cache or fetch). Returns heap string or NULL. */
static char *load_raw_message(const Config *cfg, const char *uid) {
    if (local_msg_exists(cfg->folder, uid)) {
        return local_msg_load(cfg->folder, uid);
    }
    char *raw = fetch_uid_content_in(cfg, cfg->folder, uid, 0);
    if (raw) {
        local_msg_save(cfg->folder, uid, raw, strlen(raw));
        local_index_update(cfg->folder, uid, raw);
    }
    return raw;
}

char *email_service_fetch_raw(const Config *cfg, const char *uid) {
    return load_raw_message(cfg, uid);
}

static const CliCol att_cols[] = {
    { "filename", "FILENAME", NULL, CLI_COL_TEXT, NULL },
    { "size",     "SIZE",     NULL, CLI_COL_NUM,  NULL },
};

static void att_cell(void *ctx, int row, int col, char *buf, size_t n) {
    const MimeAttachment *a = ctx;
    if (col == 0) snprintf(buf, n, "%s", a[row].filename ? a[row].filename : "(no name)");
    else          snprintf(buf, n, "%zu", a[row].size);
}

int email_service_list_attachments(const Config *cfg, const char *uid) {
    /* a bad --columns / --sort is a usage error, found before any work */
    CliColumns sel;
    CliSort srt;
    if (cli_out_resolve(att_cols, 2, &sel, &srt) != 0) return -1;
    char *raw = load_raw_message(cfg, uid);
    if (!raw) {
        fprintf(stderr, "Could not load message UID %s.\n", uid);
        return -1;
    }
    int count = 0;
    MimeAttachment *atts = mime_list_attachments(raw, &count);
    free(raw);
    int *order = malloc((size_t)(count > 0 ? count : 1) * sizeof *order);
    if (!order) { mime_free_attachments(atts, count); return -1; }
    for (int i = 0; i < count; i++) order[i] = i;
    cli_sort_rows(order, count, att_cols, &srt, att_cell, atts);
    if (g_json_out) {
        if (sel.set) {
            cli_json_print(att_cols, &sel, order, 0, count, att_cell, atts);
        } else {
            printf("[");
            for (int k = 0; k < count; k++) {
                int i = order[k];
                printf("%s\n  {\"filename\": ", k ? "," : "");
                print_json_string(atts[i].filename);
                printf(", \"size\": %zu}", atts[i].size);
            }
            printf("%s]\n", count ? "\n" : "");
        }
        free(order);
        mime_free_attachments(atts, count);
        return 0;
    }
    if (count == 0) {
        printf("No attachments.\n");
        free(order);
        mime_free_attachments(atts, count);
        return 0;
    }
    if (sel.set) {
        cli_table_print(att_cols, &sel, order, 0, count, att_cell, atts);
        free(order);
        mime_free_attachments(atts, count);
        return 0;
    }
    for (int k = 0; k < count; k++) {
        int i = order[k];
        const char *name = atts[i].filename ? atts[i].filename : "(no name)";
        size_t sz = atts[i].size;
        if (sz >= 1024 * 1024)
            printf("%-40s  %.1f MB\n", name, (double)sz / (1024.0 * 1024.0));
        else if (sz >= 1024)
            printf("%-40s  %.0f KB\n", name, (double)sz / 1024.0);
        else
            printf("%-40s  %zu B\n", name, sz);
    }
    free(order);
    mime_free_attachments(atts, count);
    return 0;
}

int email_service_save_attachment(const Config *cfg, const char *uid,
                                  const char *name, const char *outdir) {
    char *raw = load_raw_message(cfg, uid);
    if (!raw) {
        fprintf(stderr, "Could not load message UID %s.\n", uid);
        return -1;
    }
    int count = 0;
    MimeAttachment *atts = mime_list_attachments(raw, &count);
    free(raw);
    if (count == 0) {
        fprintf(stderr, "Message UID %s has no attachments.\n", uid);
        mime_free_attachments(atts, count);
        return -1;
    }

    /* Find attachment by filename (case-sensitive). */
    int idx = -1;
    for (int i = 0; i < count; i++) {
        const char *fn = atts[i].filename ? atts[i].filename : "";
        if (strcmp(fn, name) == 0) { idx = i; break; }
    }
    if (idx < 0) {
        fprintf(stderr, "Attachment '%s' not found in message UID %s.\n", name, uid);
        mime_free_attachments(atts, count);
        return -1;
    }

    /* Build destination path. */
    const char *dir = outdir ? outdir : attachment_save_dir();
    char *dir_heap = NULL;
    if (!outdir) dir_heap = (char *)dir; /* attachment_save_dir returns heap */

    char *safe = safe_filename_for_path(name);
    char dest[2048];
    snprintf(dest, sizeof(dest), "%s/%s", dir, safe ? safe : "attachment");
    free(safe);

    int rc = mime_save_attachment(&atts[idx], dest);
    if (rc == 0)
        printf("Saved: %s\n", dest);
    else
        fprintf(stderr, "Failed to save attachment to %s\n", dest);

    mime_free_attachments(atts, count);
    free(dir_heap);
    return rc;
}

/* ── Flag / label service functions ─────────────────────────────────── */

int email_service_set_flag(const Config *cfg, const char *uid,
                           const char *folder, int flag_bit, int add) {
    const char *use_folder = folder ? folder : (cfg->folder ? cfg->folder : "INBOX");

    /* Determine IMAP flag name and effective add direction */
    const char *flag_name;
    int imap_add;
    if (flag_bit == MSG_FLAG_UNSEEN) {
        flag_name = "\\Seen";
        imap_add  = !add;  /* add UNSEEN = remove \Seen */
    } else if (flag_bit == MSG_FLAG_FLAGGED) {
        flag_name = "\\Flagged";
        imap_add  = add;
    } else if (flag_bit == MSG_FLAG_DONE) {
        flag_name = "$Done";
        imap_add  = add;
    } else if (flag_bit == MSG_FLAG_FORWARDED) {
        flag_name = "$Forwarded";
        imap_add  = add;
    } else {
        fprintf(stderr, "Error: Unknown flag bit %d.\n", flag_bit);
        return -1;
    }

    /* The state before, for the operation history. */
    const int hist_old = history_flag_state(cfg, use_folder, uid, flag_bit);

    /* Update local manifest */
    Manifest *m = manifest_load(use_folder);
    if (m) {
        ManifestEntry *me = manifest_find(m, uid);
        if (me) {
            if (add)
                me->flags |= flag_bit;
            else
                me->flags &= ~flag_bit;
        }
        manifest_save(use_folder, m);
        manifest_free(m);
    }

    /* Update Gmail label indexes and .hdr labels CSV if in Gmail mode.
     * Both .idx AND the labels field in .hdr must be kept in sync so that
     * rebuild_label_indexes() (run during every full sync) does not undo
     * locally applied flag changes. */
    if (cfg->gmail_mode) {
        const char *lbl = NULL;
        if (flag_bit == MSG_FLAG_UNSEEN)  lbl = "UNREAD";
        else if (flag_bit == MSG_FLAG_FLAGGED) lbl = "STARRED";

        if (lbl) {
            if (add) {
                label_idx_add(lbl, uid);
                local_hdr_update_labels("", uid, &lbl, 1, NULL, 0);
            } else {
                label_idx_remove(lbl, uid);
                local_hdr_update_labels("", uid, NULL, 0, &lbl, 1);
            }
        }

        /* Also update the flags integer field in .hdr */
        Manifest *m2 = manifest_load(use_folder);
        if (m2) {
            ManifestEntry *me2 = manifest_find(m2, uid);
            if (me2)
                local_hdr_update_flags("", uid, me2->flags);
            manifest_free(m2);
        }
    }

    /* The local state is the state now: record the step (a change that
     * changes nothing records nothing). */
    if (hist_old != (add ? 1 : 0))
        history_note_flag(cfg, use_folder, uid, flag_bit, hist_old, add ? 1 : 0);

    /* Gmail has no pending_flags drain: its sync path flushes
     * pending_labels.tsv instead.  Queue the change there, and only when the
     * synchronous push below did not get through. */
    const char *gmail_label = NULL;
    if (cfg->gmail_mode) {
        if (flag_bit == MSG_FLAG_UNSEEN)       gmail_label = "UNREAD";
        else if (flag_bit == MSG_FLAG_FLAGGED) gmail_label = "STARRED";
    } else {
        /* Enqueue to pending flag queue */
        local_pending_flag_add(use_folder, uid, flag_name, imap_add);
    }

    /* Synchronous server push */
    int pushed = 0;
    emc_client *mc = make_mail(cfg);
    const int connected = mc != NULL;
    if (mc) {
        if (emc_select(mc, use_folder) == 0 &&
            emc_set_flag(mc, uid, flag_name, imap_add) == 0)
            pushed = 1;
        emc_close(mc);
    }

    if (cfg->gmail_mode) {
        if (pushed) return 0;
        if (!gmail_label) {
            fprintf(stderr, "Warning: Could not reach Gmail. The %s change "
                    "has no Gmail counterpart and was kept locally only.\n",
                    flag_name);
        } else if (local_pending_label_add(uid, gmail_label, add) == 0) {
            fprintf(stderr, "Warning: Could not reach Gmail. Change queued "
                    "for next sync.\n");
        } else {
            fprintf(stderr, "Error: Could not reach Gmail and could not "
                    "queue the change; it exists only locally.\n");
            return -1;
        }
    } else if (!connected) {
        fprintf(stderr, "Warning: Could not connect. Change queued for next sync.\n");
    }

    return 0;
}

int email_service_set_label(const Config *cfg, const char *uid,
                            const char *label, int add) {
    if (!cfg->gmail_mode) {
        fprintf(stderr, "Error: label operations require Gmail mode.\n");
        return -1;
    }

    emc_client *mc = make_mail(cfg);
    if (!mc) {
        fprintf(stderr, "Error: Could not connect to server.\n");
        return -1;
    }
    if (store_open(cfg) != 0) { emc_close(mc); return -1; }
    const int had_label = label_idx_contains(label, uid) > 0;
    int rc = emc_modify_label(mc, uid, label, add);
    emc_close(mc);
    if (rc == 0 && had_label != (add ? 1 : 0))
        history_note_label(cfg, uid, label, add ? 1 : 0);

    if (add) {
        label_idx_add(label, uid);
        local_hdr_update_labels("", uid, &label, 1, NULL, 0);
    } else {
        label_idx_remove(label, uid);
        local_hdr_update_labels("", uid, NULL, 0, &label, 1);
    }

    return rc;
}

static const CliCol label_cols[] = {
    { "name", "LABEL", "label", CLI_COL_TEXT, NULL },
    { "id",   "ID",    NULL,    CLI_COL_TEXT, NULL },
};

typedef struct { char **names; char **ids; } LabelRows;

static void label_cell(void *ctx, int row, int col, char *buf, size_t n) {
    const LabelRows *l = ctx;
    const char *v = col == 0 ? l->names[row] : l->ids[row];
    snprintf(buf, n, "%s", v ? v : "");
}

int email_service_list_labels(const Config *cfg) {
    if (!cfg->gmail_mode) {
        fprintf(stderr, "Error: 'list-labels' is Gmail-only. Use 'list-folders' for IMAP.\n");
        return -1;
    }
    CliColumns sel;
    CliSort srt;
    if (cli_out_resolve(label_cols, 2, &sel, &srt) != 0) return -1;
    emc_client *mc = make_mail(cfg);
    if (!mc) {
        fprintf(stderr, "Error: Could not connect.\n");
        return -1;
    }

    char **names = NULL, **ids = NULL;
    int count = 0;
    int rc = emc_list_with_ids(mc, &names, &ids, &count);
    emc_close(mc);

    LabelRows lr = { names, ids };
    int *order = malloc((size_t)(count > 0 ? count : 1) * sizeof *order);
    if (!order) count = 0;
    for (int i = 0; i < count; i++) order[i] = i;
    if (rc == 0) cli_sort_rows(order, count, label_cols, &srt, label_cell, &lr);

    if (rc == 0 && g_json_out) {
        if (sel.set) {
            cli_json_print(label_cols, &sel, order, 0, count, label_cell, &lr);
        } else {
            printf("[");
            for (int k = 0; k < count; k++) {
                int i = order[k];
                printf("%s\n  {\"name\": ", k ? "," : "");
                print_json_string(names[i]);
                printf(", \"id\": ");
                print_json_string(ids[i]);
                printf("}");
            }
            printf("%s]\n", count ? "\n" : "");
        }
        for (int i = 0; i < count; i++) { free(names[i]); free(ids[i]); }
        free(names);
        free(ids);
        free(order);
        return 0;
    }
    if (rc != 0 || count == 0) {
        if (rc == 0) printf("No labels found.\n");
        /* free any partial results */
        for (int i = 0; i < count; i++) {
            if (names) free(names[i]);
            if (ids)   free(ids[i]);
        }
        free(names);
        free(ids);
        free(order);
        return rc;
    }

    if (sel.set) {
        cli_table_print(label_cols, &sel, order, 0, count, label_cell, &lr);
    } else {
        printf("%-30s  %s\n", "Label", "ID");
        printf("%-30s  %s\n", "------------------------------",
               "------------------------------");
        for (int k = 0; k < count; k++) {
            int i = order[k];
            printf("%-30s  %s\n",
                   names[i] ? names[i] : "",
                   ids[i]   ? ids[i]   : "");
        }
    }

    for (int i = 0; i < count; i++) {
        free(names[i]);
        free(ids[i]);
    }
    free(names);
    free(ids);
    free(order);
    return 0;
}

int email_service_create_label(const Config *cfg, const char *name) {
    if (!cfg->gmail_mode) {
        fprintf(stderr, "Error: 'create-label' is Gmail-only. Use 'create-folder' for IMAP.\n");
        return -1;
    }
    emc_client *mc = make_mail(cfg);
    if (!mc) {
        fprintf(stderr, "Error: Could not connect.\n");
        return -1;
    }
    char *new_id = NULL;
    int rc = emc_create_label(mc, name, &new_id);
    emc_close(mc);

    if (rc == 0) {
        if (store_open(cfg) != 0) { free(new_id); return -1; }
        history_note_folder(cfg, name, new_id ? new_id : name, 1);
        printf("Label '%s' created (ID: %s).\n", name, new_id ? new_id : name);
    }
    free(new_id);
    return rc;
}

int email_service_delete_label(const Config *cfg, const char *label_id) {
    if (!cfg->gmail_mode) {
        fprintf(stderr, "Error: 'delete-label' is Gmail-only. Use 'delete-folder' for IMAP.\n");
        return -1;
    }
    emc_client *mc = make_mail(cfg);
    if (!mc) {
        fprintf(stderr, "Error: Could not connect.\n");
        return -1;
    }
    int rc = emc_delete_label(mc, label_id);
    emc_close(mc);

    if (rc == 0) {
        if (store_open(cfg) != 0) return -1;
        history_note_folder(cfg, label_id, label_id, 0);
        printf("Label '%s' deleted.\n", label_id);
    }
    return rc;
}

int email_service_mark_junk(const Config *cfg, const char *uid) {
    if (store_open(cfg) != 0) return -1;
    emc_client *mc = make_mail(cfg);
    if (!mc) { fprintf(stderr, "Error: Could not connect.\n"); return -1; }
    int rc = emc_mark_junk(mc, uid);
    emc_close(mc);
    if (rc == 0) {
        history_note_junk(cfg, uid, 1);
        printf("Message %s marked as junk.\n", uid);
    }
    return rc;
}

int email_service_mark_notjunk(const Config *cfg, const char *uid) {
    if (store_open(cfg) != 0) return -1;
    emc_client *mc = make_mail(cfg);
    if (!mc) { fprintf(stderr, "Error: Could not connect.\n"); return -1; }
    int rc = emc_mark_notjunk(mc, uid);
    emc_close(mc);
    if (rc == 0) {
        history_note_junk(cfg, uid, 0);
        printf("Message %s marked as not-junk.\n", uid);
    }
    return rc;
}

int email_service_move(const Config *cfg, const char *uid,
                       const char *folder, const char *target) {
    const char *src = folder ? folder : (cfg->folder ? cfg->folder : "INBOX");
    if (strcmp(src, target) == 0) {
        fprintf(stderr, "Error: the message is already in '%s'.\n", target);
        return -1;
    }
    if (store_open(cfg) != 0) return -1;
    emc_client *mc = make_mail(cfg);
    if (!mc) { fprintf(stderr, "Error: Could not connect.\n"); return -1; }

    /* The Message-ID finds the mail again after the server gave it a new UID. */
    char *hist_msgid = cfg->gmail_mode ? NULL : history_message_id(src, uid);
    int rc;
    if (cfg->gmail_mode) {
        rc = emc_modify_label(mc, uid, target, 1);
        if (rc == 0) rc = emc_modify_label(mc, uid, src, 0);
        if (rc == 0) {
            label_idx_add(target, uid);
            local_hdr_update_labels("", uid, &target, 1, NULL, 0);
            label_idx_remove(src, uid);
            local_hdr_update_labels("", uid, NULL, 0, &src, 1);
            history_note_gmail_move(cfg, uid, src, target);
        }
    } else {
        rc = emc_select(mc, src);
        if (rc == 0) rc = emc_move_to_folder(mc, uid, target);
        if (rc == 0) {
            history_note_move(cfg, "move", src, uid, target, hist_msgid);
            Manifest *m = manifest_load(src);
            if (m) {
                manifest_remove(m, uid);
                manifest_save(src, m);
                manifest_free(m);
            }
        }
    }
    emc_close(mc);
    free(hist_msgid);
    if (rc == 0) printf("Message %s moved to '%s'.\n", uid, target);
    else fprintf(stderr, "Error: could not move message %s to '%s'.\n", uid, target);
    return rc == 0 ? 0 : -1;
}

/* ── trash and archive from the command line (EMAIL-132) ─────────────── */

/** True when @p folder names the Gmail trash (the label id or the local index). */
static int gmail_folder_is_trash(const char *folder) {
    return folder && (strcmp(folder, "TRASH") == 0 || strcmp(folder, "_trash") == 0);
}

/** Drop @p uid from the local manifest of @p folder. */
static void manifest_drop_uid(const char *folder, const char *uid) {
    Manifest *m = manifest_load(folder);
    if (!m) return;
    manifest_remove(m, uid);
    manifest_save(folder, m);
    manifest_free(m);
}

int email_service_trash_is_permanent(const Config *cfg, const char *folder) {
    const char *use = folder ? folder : (cfg->folder ? cfg->folder : "INBOX");
    if (cfg->gmail_mode) return gmail_folder_is_trash(use);
    return strcmp(use, cfg->trash_folder ? cfg->trash_folder : "Trash") == 0;
}

int email_service_trash(const Config *cfg, const char *uid, const char *folder) {
    const char *use_folder = store_folder(cfg, folder);
    if (!use_folder) return -1;
    emc_client *mc = make_mail(cfg);
    if (!mc) { fprintf(stderr, "Error: Could not connect.\n"); return -1; }
    char *hist_msgid = cfg->gmail_mode ? NULL : history_message_id(use_folder, uid);
    int rc;
    int permanent;
    if (cfg->gmail_mode) {
        permanent = gmail_folder_is_trash(use_folder);
        rc = permanent ? emc_delete(mc, uid) : emc_trash(mc, uid);
    } else {
        const char *trf = cfg->trash_folder ? cfg->trash_folder : "Trash";
        permanent = strcmp(use_folder, trf) == 0;
        rc = emc_select(mc, use_folder);
        if (rc == 0)
            rc = permanent ? emc_delete(mc, uid) : emc_move_to_folder(mc, uid, trf);
    }
    emc_close(mc);
    if (rc != 0) {
        fprintf(stderr, "Error: Could not %s message %s.\n",
                permanent ? "delete" : "move to the trash", uid);
        free(hist_msgid);
        return -1;
    }

    if (cfg->gmail_mode) {
        char **all_labels = NULL; int all_count = 0;
        char *held = calloc(1, 1);
        size_t held_len = 0;
        label_idx_list(&all_labels, &all_count);
        for (int j = 0; j < all_count; j++) {
            if (held && label_idx_contains(all_labels[j], uid) > 0 &&
                strcmp(all_labels[j], "_trash") != 0) {
                size_t l = strlen(all_labels[j]);
                char *t = realloc(held, held_len + l + 2);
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
        if (!permanent) label_idx_add("_trash", uid);
        if (permanent) history_note_delete(cfg, use_folder, uid, NULL);
        else history_note_gmail_trash(cfg, uid, held);
        free(held);
    } else {
        const char *trf = cfg->trash_folder ? cfg->trash_folder : "Trash";
        if (permanent) history_note_delete(cfg, use_folder, uid, hist_msgid);
        else history_note_move(cfg, "trash", use_folder, uid, trf, hist_msgid);
        manifest_drop_uid(use_folder, uid);
    }
    free(hist_msgid);
    if (permanent) printf("Message %s deleted for good.\n", uid);
    else           printf("Message %s moved to the trash.\n", uid);
    return 0;
}

int email_service_archive(const Config *cfg, const char *uid, const char *folder) {
    const char *use_folder = store_folder(cfg, folder);
    if (!use_folder) return -1;

    if (!cfg->gmail_mode) {
        const char *arf = cfg->archive_folder ? cfg->archive_folder : "Archive";
        if (strcmp(use_folder, arf) == 0) {
            printf("Message %s is already in %s \xe2\x80\x94 no change.\n", uid, arf);
            return 0;
        }
        emc_client *mc = make_mail(cfg);
        if (!mc) { fprintf(stderr, "Error: Could not connect.\n"); return -1; }
        char *hist_msgid = history_message_id(use_folder, uid);
        int rc = emc_select(mc, use_folder);
        if (rc == 0) rc = emc_move_to_folder(mc, uid, arf);
        emc_close(mc);
        if (rc != 0) {
            fprintf(stderr, "Error: Could not move message %s to %s.\n", uid, arf);
            free(hist_msgid);
            return -1;
        }
        history_note_move(cfg, "archive", use_folder, uid, arf, hist_msgid);
        free(hist_msgid);
        manifest_drop_uid(use_folder, uid);
        printf("Message %s archived (moved to %s).\n", uid, arf);
        return 0;
    }

    /* Gmail: remove every user-visible label (the TUI's 'a'), mark read. */
    if (strcmp(use_folder, "_nolabel") == 0) {
        printf("Message %s is already in the archive \xe2\x80\x94 no change.\n", uid);
        return 0;
    }
    emc_client *mc = make_mail(cfg);
    if (!mc) { fprintf(stderr, "Error: Could not connect.\n"); return -1; }
    int rc = 0;
    char *lbl_str = local_hdr_get_labels("", uid);
    char *copy = lbl_str ? strdup(lbl_str) : NULL;
    int n = 1;
    if (lbl_str) for (const char *p = lbl_str; *p; p++) if (*p == ',') n++;
    const char **rm = malloc((size_t)n * sizeof(char *));
    int rm_n = 0;
    if (copy && rm) {
        char *tok = copy, *sep;
        while (tok && *tok) {
            sep = strchr(tok, ',');
            if (sep) *sep = '\0';
            if (tok[0] && tok[0] != '_') {
                rm[rm_n++] = tok;
                if (strcmp(tok, "IMPORTANT") != 0 &&
                    strncmp(tok, "CATEGORY_", 9) != 0 &&
                    emc_modify_label(mc, uid, tok, 0) != 0)
                    rc = -1;
            }
            tok = sep ? sep + 1 : NULL;
        }
    }
    if (rc == 0 && emc_set_flag(mc, uid, "\\Seen", 1) != 0) rc = -1;
    emc_close(mc);
    if (rc != 0) {
        fprintf(stderr, "Error: Could not archive message %s.\n", uid);
        free(copy); free(rm); free(lbl_str);
        return -1;
    }
    {
        char removed[1024] = "";
        size_t rl = 0;
        for (int i = 0; i < rm_n; i++)
            rl += (size_t)snprintf(removed + rl, rl < sizeof(removed) ? sizeof(removed) - rl : 0,
                                   "%s%s", rl ? "," : "", rm[i]);
        history_note_gmail_archive(cfg, uid, removed,
                                   label_idx_contains("UNREAD", uid) > 0);
    }
    for (int i = 0; i < rm_n; i++) label_idx_remove(rm[i], uid);
    if (rm_n > 0) local_hdr_update_labels("", uid, NULL, 0, rm, rm_n);
    label_idx_remove("UNREAD", uid);
    label_idx_add("_nolabel", uid);
    free(copy); free(rm); free(lbl_str);
    printf("Message %s archived.\n", uid);
    return 0;
}

/* Re-reads the folder list from the server into the local cache, so that
 * the lists the programs show (cached after the first read) follow a folder
 * that was just created or deleted (EMAIL-129). */
static void refresh_folder_cache(emc_client *mc) {
    char **names = NULL;
    int n = 0;
    char sep = '.';
    if (emc_list_names(mc, &names, &n, &sep) != 0) return;
    if (n > 0) local_folder_list_save((const char **)names, n, sep);
    for (int i = 0; i < n; i++) free(names[i]);
    free(names);
}

/* Creates (@p create = 1) or deletes the IMAP folder @p name.  @p quiet:
 * no text on stdout (the TUI shows its own message). */
int change_folder(const Config *cfg, const char *name, int create, int quiet) {
    const char *verb = create ? "create-folder" : "delete-folder";
    if (cfg->gmail_mode) {
        fprintf(stderr, "Error: '%s' is IMAP-only. Use '%s' for Gmail.\n", verb,
                create ? "create-label" : "delete-label");
        return -1;
    }
    emc_client *mc = make_mail(cfg);
    if (!mc) {
        fprintf(stderr, "Error: Could not connect.\n");
        return -1;
    }
    int rc = create ? emc_create_folder(mc, name) : emc_delete_folder(mc, name);
    if (rc == 0) {
        if (store_open(cfg) != 0) { emc_close(mc); return -1; }
        refresh_folder_cache(mc);
        history_note_folder(cfg, name, "", create);
    }
    emc_close(mc);

    if (rc == 0 && !quiet)
        printf("Folder '%s' %s.\n", name, create ? "created" : "deleted");
    return rc;
}

int email_service_create_folder(const Config *cfg, const char *name) {
    return change_folder(cfg, name, 1, 0);
}

int email_service_delete_folder(const Config *cfg, const char *name) {
    return change_folder(cfg, name, 0, 0);
}

/* The text of a message as the reply quote and the forward show it: the
 * rendered HTML part when there is one, else the plain text.  free()able. */
static char *original_text(const char *raw) {
    char *body_text = NULL;
    char *html_raw = mime_get_html_part(raw);
    if (html_raw) {
        body_text = html_render(html_raw, 72, 0);
        free(html_raw);
    }
    if (!body_text) body_text = mime_get_text_body(raw);
    return body_text;
}

/* A decoded header value is one line (EMAIL-341): an encoded word may hold CR,
 * LF or any other control character.  TAB becomes a space, the rest is dropped. */
static void strip_header_controls(char *s) {
    if (!s) return;
    char *w = s;
    for (const char *r = s; *r; r++) {
        unsigned char c = (unsigned char)*r;
        if (c == '\t') *w++ = ' ';
        else if (c >= 0x20 && c != 0x7f) *w++ = (char)c;
    }
    *w = '\0';
}

/* ── Forward (the TUI's 'F', EMAIL-134) ───────────────────────────────── */

int email_service_forward_compose(const char *raw, const char *note,
                                  char **subject_out, char **body_out) {
    if (!raw || !subject_out || !body_out) return -1;
    *subject_out = NULL;
    *body_out = NULL;

    char *subj_raw = mime_get_header(raw, "Subject");
    char *subj_dec = subj_raw ? mime_decode_words(subj_raw) : strdup("");
    free(subj_raw);
    strip_header_controls(subj_dec);
    size_t slen = strlen("Fwd: ") + (subj_dec ? strlen(subj_dec) : 0) + 1;
    char *subject = malloc(slen);
    if (!subject) { free(subj_dec); return -1; }
    snprintf(subject, slen, "Fwd: %s", subj_dec ? subj_dec : "");
    free(subj_dec);

    char *body_text = original_text(raw);

    char *from_raw = mime_get_header(raw, "From");
    char *from_dec = from_raw ? mime_decode_words(from_raw) : NULL;
    free(from_raw);
    char *date_raw = mime_get_header(raw, "Date");
    char *date_fmt = date_raw ? mime_format_date(date_raw) : NULL;
    free(date_raw);

    const char *n = note ? note : "";
    size_t qcap = 4096 + strlen(n) + (body_text ? strlen(body_text) * 2 : 0);
    char *quoted = malloc(qcap);
    if (quoted) {
        int off = snprintf(quoted, qcap,
                           "%s\n\n--- Forwarded message ---\nFrom: %s\nDate: %s\n\n",
                           n, from_dec ? from_dec : "?",
                           date_fmt ? date_fmt : "?");
        if (body_text && off > 0) {
            int rest = (int)strlen(body_text);
            if (off + rest < (int)qcap - 1) {
                memcpy(quoted + off, body_text, (size_t)rest);
                off += rest;
                quoted[off] = '\0';
            }
        }
    }
    free(from_dec);
    free(date_fmt);
    free(body_text);
    if (!quoted) { free(subject); return -1; }
    *subject_out = subject;
    *body_out = quoted;
    return 0;
}

int email_service_forward(const Config *cfg, const char *uid,
                          const char *folder, const char *to, const char *cc,
                          const char *note) {
    if (!to || !to[0]) {
        fprintf(stderr, "Error: forward requires a recipient (--to).\n");
        return -1;
    }
    const char *use_folder = store_folder(cfg, folder);
    if (!use_folder) return -1;

    char *raw = NULL;
    if (local_msg_exists(use_folder, uid)) {
        raw = local_msg_load(use_folder, uid);
    } else {
        Config tmp = *cfg;
        tmp.folder = (char *)use_folder;
        raw = load_raw_message(&tmp, uid);
    }
    if (!raw) {
        fprintf(stderr, "Error: Could not load message UID %s.\n", uid);
        return -1;
    }

    char *subject = NULL, *body = NULL;
    int rc = email_service_forward_compose(raw, note, &subject, &body);
    free(raw);
    if (rc != 0) {
        fprintf(stderr, "Error: Failed to build the forwarded message.\n");
        return -1;
    }

    const char *from = cfg->smtp_user ? cfg->smtp_user : cfg->user;
    emc_message p = {.from = from, .to = to, .cc = cc,
                     .subject = subject, .body = body};
    char *msg = NULL;
    size_t msg_len = 0;
    if (mail_compose(&p, &msg, &msg_len) != 0) {
        fprintf(stderr, "Error: Failed to build message.\n");
        free(subject); free(body);
        return -1;
    }
    free(subject); free(body);

    /* The envelope carries every recipient, To and Cc; the library sends to
     * all of them in one session (EMAIL-133). */
    char rcpt[2048];
    snprintf(rcpt, sizeof(rcpt), "%s%s%s", to,
             (cc && cc[0]) ? "," : "", (cc && cc[0]) ? cc : "");
    rc = mail_send_wire(cfg, from, rcpt, msg, msg_len);
    if (rc == 0) {
        printf("Message forwarded.\n");
        if (email_service_save_sent(cfg, msg, msg_len) == 0)
            printf("Saved.\n");
        else
            fprintf(stderr, "(Could not save to Sent folder - "
                    "check EMAIL_SENT_FOLDER in config.)\n");
        email_service_set_flag(cfg, uid, use_folder, MSG_FLAG_FORWARDED, 1);
    }
    free(msg);
    return rc;
}

int email_service_save_sent(const Config *cfg, const char *msg, size_t msg_len) {
    if (store_open(cfg) != 0) return -1;
    const char *folder = cfg->sent_folder ? cfg->sent_folder : "Sent";
    return local_save_outgoing(folder, msg, msg_len);
}

int email_service_save_draft(const Config *cfg, const char *msg, size_t msg_len) {
    if (store_open(cfg) != 0) return -1;
    return local_save_outgoing("Drafts", msg, msg_len);
}

/* ── Reply composition, shared by email-cli and email-tui (EMAIL-133) ─── */

char *email_service_reply_quote(const char *raw) {
    char *body_text = original_text(raw);

    char *from_raw = mime_get_header(raw, "From");
    char *from_dec = from_raw ? mime_decode_words(from_raw) : NULL;
    free(from_raw);
    char *date_raw = mime_get_header(raw, "Date");
    char *date_fmt = date_raw ? mime_format_date(date_raw) : NULL;
    free(date_raw);

    /* "On <date>, <from> wrote:\n> line1\n> line2\n..." */
    size_t qcap = 4096 + (body_text ? strlen(body_text) * 2 : 0);
    char *quoted = malloc(qcap);
    if (quoted) {
        int off = snprintf(quoted, qcap, "On %s, %s wrote:\n",
                           date_fmt ? date_fmt : "?", from_dec ? from_dec : "?");
        if (body_text) {
            const char *p = body_text;
            while (*p && off < (int)qcap - 4) {
                const char *nl = strchr(p, '\n');
                size_t len = nl ? (size_t)(nl - p) : strlen(p);
                size_t advance = len + (nl ? 1 : 0);
                if (len > 0 && p[len - 1] == '\r') len--;
                if (off + 2 + (int)len + 1 < (int)qcap) {
                    quoted[off++] = '>';
                    quoted[off++] = ' ';
                    memcpy(quoted + off, p, len);
                    off += (int)len;
                    quoted[off++] = '\n';
                    quoted[off]   = '\0';
                }
                p += advance;
                if (!nl) break;
            }
        }
    }
    free(from_dec);
    free(date_fmt);
    free(body_text);
    return quoted;
}

char *email_service_reply_all_cc(const char *raw, const char *own) {
    char *orig_to = mime_get_header(raw, "To");
    char *orig_cc = mime_get_header(raw, "Cc");
    char *dec_to  = orig_to ? mime_decode_words(orig_to) : NULL;
    char *dec_cc  = orig_cc ? mime_decode_words(orig_cc) : NULL;
    free(orig_to); free(orig_cc);
    strip_header_controls(dec_to);
    strip_header_controls(dec_cc);

    char combined[2048] = "";
    if (dec_to && dec_to[0])
        strncpy(combined, dec_to, sizeof(combined) - 1);
    if (dec_cc && dec_cc[0]) {
        if (combined[0])
            strncat(combined, ", ", sizeof(combined) - strlen(combined) - 1);
        strncat(combined, dec_cc, sizeof(combined) - strlen(combined) - 1);
    }
    free(dec_to); free(dec_cc);

    char cc_buf[1024] = "";
    int cc_len = 0;
    char *p = combined;
    while (p && *p) {
        while (*p == ' ') p++;
        char *sep = strchr(p, ',');
        int elen = sep ? (int)(sep - p) : (int)strlen(p);
        while (elen > 0 && p[elen - 1] == ' ') elen--;
        /* only this entry is searched for the own address, not the rest of the list */
        char entry[512];
        snprintf(entry, sizeof(entry), "%.*s", elen, p);
        if (elen > 0 && !(own && own[0] && strcasestr(entry, own))) {
            if (cc_len + elen + 3 < (int)sizeof(cc_buf) - 1) {
                if (cc_len > 0) {
                    cc_buf[cc_len++] = ';';
                    cc_buf[cc_len++] = ' ';
                }
                memcpy(cc_buf + cc_len, p, (size_t)elen);
                cc_len += elen;
                cc_buf[cc_len] = '\0';
            }
        }
        if (!sep) break;
        p = sep + 1;
    }
    return strdup(cc_buf);
}

int email_service_mark_answered(const Config *cfg, const char *folder, const char *uid) {
    if (store_open(cfg) != 0) return -1;
    Manifest *mf = manifest_load(folder);
    if (!mf) return -1;
    int rc = -1;
    ManifestEntry *me = manifest_find(mf, uid);
    if (me) {
        me->flags |= MSG_FLAG_ANSWERED;
        manifest_save(folder, mf);
        rc = 0;
    }
    manifest_free(mf);
    return rc;
}

int email_service_reply(const Config *cfg, const char *uid, const char *folder,
                        int all, const char *body) {
    const char *use_folder = store_folder(cfg, folder);
    if (!use_folder) return -1;
    char *raw = local_msg_exists(use_folder, uid)
                    ? local_msg_load(use_folder, uid)
                    : fetch_uid_content_in(cfg, use_folder, uid, 0);
    if (!raw) {
        fprintf(stderr, "Error: Could not load message UID %s.\n", uid);
        return -1;
    }
    char *reply_to = NULL, *subject = NULL, *msg_id = NULL;
    if (emc_reply_meta(raw, &reply_to, &subject, &msg_id) != EMC_OK) {
        free(raw);
        fprintf(stderr, "Error: Could not parse message headers.\n");
        return -1;
    }
    const char *from = cfg->smtp_user ? cfg->smtp_user : cfg->user;
    char *cc = all ? email_service_reply_all_cc(raw, from) : NULL;
    char *quoted = email_service_reply_quote(raw);
    free(raw);

    size_t blen = (body ? strlen(body) : 0) + (quoted ? strlen(quoted) : 0) + 4;
    char *text = malloc(blen);
    char *rcpt = malloc(strlen(reply_to) + (cc ? strlen(cc) : 0) + 4);
    if (!text || !rcpt) {
        free(text); free(rcpt); free(cc); free(quoted);
        free(reply_to); free(subject); free(msg_id);
        return -1;
    }
    snprintf(text, blen, "%s%s%s", body ? body : "", body && body[0] ? "\n\n" : "",
             quoted ? quoted : "");
    snprintf(rcpt, strlen(reply_to) + (cc ? strlen(cc) : 0) + 4, "%s%s%s",
             reply_to, cc && cc[0] ? "; " : "", cc ? cc : "");

    int rc = -1;
    /* the header list is comma separated (the dialog's "; " is for the eye) */
    char *cc_hdr = cc && cc[0] ? strdup(cc) : NULL;
    for (char *q = cc_hdr; q && *q; q++)
        if (*q == ';') *q = ',';
    emc_message p = {.from = from, .to = reply_to,
                     .cc = cc_hdr,
                     .subject = subject, .body = text,
                     .in_reply_to = msg_id};
    char *msg = NULL;
    size_t msg_len = 0;
    if (mail_compose(&p, &msg, &msg_len) != 0) {
        fprintf(stderr, "Error: Failed to build message.\n");
    } else if (mail_send_wire(cfg, from, rcpt, msg, msg_len) == 0) {
        printf("Reply sent.\n");
        if (email_service_save_sent(cfg, msg, msg_len) == 0)
            printf("Saved.\n");
        else
            fprintf(stderr, "(Could not save to Sent folder \xe2\x80\x94 "
                    "check EMAIL_SENT_FOLDER in config.)\n");
        if (email_service_mark_answered(cfg, use_folder, uid) == 0)
            printf("Message %s marked as answered (local until the next sync).\n", uid);
        rc = 0;
    }
    free(msg); free(text); free(rcpt); free(cc); free(cc_hdr); free(quoted);
    free(reply_to); free(subject); free(msg_id);
    return rc;
}

void email_service_help_popup(const char *view, const char *title, const char *rows[][2], int n) {
    show_help_popup(view, title, rows, n);
}

/* ── JSON for the account and rule listings (EMAIL-122) ──────────────── */

static const CliCol acct_cols[] = {
    { "account", "ACCOUNT", NULL, CLI_COL_TEXT, NULL },
    { "type",    "TYPE",    NULL, CLI_COL_TEXT, NULL },
    { "server",  "SERVER",  NULL, CLI_COL_TEXT, NULL },
};

static void acct_cell(void *ctx, int row, int col, char *buf, size_t n) {
    const AccountEntry *a = ctx;
    const char *v;
    switch (col) {
    case 0:  v = a[row].name ? a[row].name : "?"; break;
    case 1:  v = (a[row].cfg && a[row].cfg->gmail_mode) ? "Gmail" : "IMAP"; break;
    default: v = (a[row].cfg && a[row].cfg->host) ? a[row].cfg->host : "-"; break;
    }
    snprintf(buf, n, "%s", v);
}

int email_service_list_accounts(int json) {
    CliColumns sel;
    CliSort srt;
    if (cli_out_resolve(acct_cols, 3, &sel, &srt) != 0) return -1;
    int count = 0;
    AccountEntry *accs = config_list_accounts(&count);
    int *order = malloc((size_t)(count > 0 ? count : 1) * sizeof *order);
    if (!order) { if (accs) config_free_account_list(accs, count); return -1; }
    for (int i = 0; i < count; i++) order[i] = i;
    cli_sort_rows(order, count, acct_cols, &srt, acct_cell, accs);
    if (json && sel.set) {
        cli_json_print(acct_cols, &sel, order, 0, count, acct_cell, accs);
    } else if (json) {
        printf("[");
        for (int k = 0; k < count; k++) {
            int i = order[k];
            printf("%s\n  {\"account\": ", k ? "," : "");
            print_json_string(accs[i].name);
            printf(", \"type\": \"%s\", \"server\": ",
                   (accs[i].cfg && accs[i].cfg->gmail_mode) ? "Gmail" : "IMAP");
            print_json_string(accs[i].cfg ? accs[i].cfg->host : NULL);
            printf("}");
        }
        printf("%s]\n", count ? "\n" : "");
    } else if (count == 0) {
        printf("No accounts configured.\n");
    } else if (sel.set) {
        cli_table_print(acct_cols, &sel, order, 0, count, acct_cell, accs);
    } else {
        printf("%-40s  %-8s  %s\n", "Account", "Type", "Server");
        printf("%-40s  %-8s  %s\n",
               "----------------------------------------",
               "--------",
               "----------------------------");
        for (int k = 0; k < count; k++) {
            int i = order[k];
            const char *type   = (accs[i].cfg && accs[i].cfg->gmail_mode) ? "Gmail" : "IMAP";
            const char *server = accs[i].cfg ? (accs[i].cfg->host ? accs[i].cfg->host : "-") : "-";
            printf("%-40s  %-8s  %s\n", accs[i].name ? accs[i].name : "?", type, server);
        }
    }
    free(order);
    if (accs) config_free_account_list(accs, count);
    return 0;
}

/* The rules as one flat table: one row per rule, the account in a column. */
static const CliCol rule_cols[] = {
    { "account",            "ACCOUNT",            NULL, CLI_COL_TEXT, NULL },
    { "nr",                 "NR",                 NULL, CLI_COL_NUM,  NULL },
    { "name",               "NAME",               NULL, CLI_COL_TEXT, NULL },
    { "when",               "WHEN",               NULL, CLI_COL_TEXT, NULL },
    { "then_add_label",     "THEN_ADD_LABEL",     NULL, CLI_COL_TEXT, NULL },
    { "then_remove_label",  "THEN_REMOVE_LABEL",  NULL, CLI_COL_TEXT, NULL },
    { "then_move_folder",   "THEN_MOVE_FOLDER",   NULL, CLI_COL_TEXT, NULL },
    { "then_forward_to",    "THEN_FORWARD_TO",    NULL, CLI_COL_TEXT, NULL },
    { "enabled",            "ENABLED",            NULL, CLI_COL_TEXT, NULL },
    { "matches",            "MATCHES",            NULL, CLI_COL_NUM,  NULL },
    { "last_change",        "LAST_CHANGE",        NULL, CLI_COL_TEXT, NULL },
    { "error",              "ERROR",              NULL, CLI_COL_TEXT, NULL },
};

typedef struct { const char *account; int nr; const MailRule *rule; RuleStat stat; } RuleRow;

static void join_labels(char *buf, size_t n, char *const *v, int count) {
    size_t off = 0;
    buf[0] = '\0';
    for (int j = 0; j < count && off + 1 < n; j++)
        off += (size_t)snprintf(buf + off, n - off, "%s%s", j ? ", " : "", v[j]);
}

static void rule_cell(void *ctx, int row, int col, char *buf, size_t n) {
    const RuleRow *r = ctx;
    const MailRule *m = r[row].rule;
    switch (col) {
    case 0: snprintf(buf, n, "%s", r[row].account); break;
    case 1: snprintf(buf, n, "%d", r[row].nr); break;
    case 2: snprintf(buf, n, "%s", m->name && m->name[0] ? m->name : "(unnamed)"); break;
    case 3: snprintf(buf, n, "%s", m->when ? m->when : ""); break;
    case 4: join_labels(buf, n, (char *const *)m->then_add_label, m->then_add_count); break;
    case 5: join_labels(buf, n, (char *const *)m->then_rm_label, m->then_rm_count); break;
    case 6: snprintf(buf, n, "%s", m->then_move_folder ? m->then_move_folder : ""); break;
    case 7: snprintf(buf, n, "%s", m->then_forward_to ? m->then_forward_to : ""); break;
    case 8: snprintf(buf, n, "%s", m->disabled ? "no" : "yes"); break;
    case 9: snprintf(buf, n, "%d", r[row].stat.matches); break;
    case 10: snprintf(buf, n, "%s", r[row].stat.last); break;
    default: snprintf(buf, n, "%s", m->error ? m->error : ""); break;
    }
}

int email_service_rules_table(const char *only_account, int json) {
    CliColumns sel;
    CliSort srt;
    if (cli_out_resolve(rule_cols, 12, &sel, &srt) != 0) return -1;
    int count = 0;
    AccountEntry *accs = config_list_accounts(&count);
    MailRules **loaded = calloc((size_t)(count > 0 ? count : 1), sizeof *loaded);
    int nrows = 0, found = 0;
    for (int i = 0; loaded && i < count; i++) {
        if (only_account && only_account[0] && strcmp(accs[i].name, only_account) != 0)
            continue;
        found++;
        loaded[i] = mail_rules_load(accs[i].name);
        if (loaded[i]) nrows += loaded[i]->count;
    }
    RuleRow *rows = calloc((size_t)(nrows > 0 ? nrows : 1), sizeof *rows);
    int *order = malloc((size_t)(nrows > 0 ? nrows : 1) * sizeof *order);
    int rc = 0;
    if (!loaded || !rows || !order) {
        rc = -1;
    } else if (!found) {
        fprintf(stderr, "Error: Account '%s' not found.\n", only_account ? only_account : "");
        rc = -1;
    } else {
        int k = 0;
        for (int i = 0; i < count; i++)
            for (int r = 0; loaded[i] && r < loaded[i]->count; r++) {
                rows[k] = (RuleRow){ accs[i].name, r + 1, &loaded[i]->rules[r], {0, ""} };
                order[k] = k;
                k++;
            }
        /* EMAIL-312: the cached-message count and the last change of every rule */
        k = 0;
        for (int i = 0; i < count; i++) {
            if (!loaded[i] || loaded[i]->count == 0) continue;
            RuleStat *st = calloc((size_t)loaded[i]->count, sizeof *st);
            if (st && email_service_rules_stats(accs[i].name, loaded[i], st) == 0)
                for (int r = 0; r < loaded[i]->count; r++) rows[k + r].stat = st[r];
            free(st);
            k += loaded[i]->count;
        }
        cli_sort_rows(order, nrows, rule_cols, &srt, rule_cell, rows);
        if (json)
            cli_json_print(rule_cols, &sel, order, 0, nrows, rule_cell, rows);
        else if (nrows == 0)
            printf("No rules configured.\n");
        else
            cli_table_print(rule_cols, &sel, order, 0, nrows, rule_cell, rows);
    }
    for (int i = 0; loaded && i < count; i++) mail_rules_free(loaded[i]);
    free(loaded);
    free(rows);
    free(order);
    if (accs) config_free_account_list(accs, count);
    return rc;
}

int email_service_rules_json(const char *only_account) {
    int count = 0;
    AccountEntry *accs = config_list_accounts(&count);
    int printed = 0;
    printf("[");
    for (int i = 0; i < count; i++) {
        if (only_account && only_account[0] && strcmp(accs[i].name, only_account) != 0)
            continue;
        MailRules *rules = mail_rules_load(accs[i].name);
        RuleStat *stats = rules && rules->count ? calloc((size_t)rules->count, sizeof *stats) : NULL;
        if (stats && email_service_rules_stats(accs[i].name, rules, stats) != 0) memset(stats, 0, (size_t)rules->count * sizeof *stats);
        printf("%s\n  {\"account\": ", printed ? "," : "");
        print_json_string(accs[i].name);
        printf(", \"rules\": [");
        for (int r = 0; rules && r < rules->count; r++) {
            const MailRule *rule = &rules->rules[r];
            printf("%s\n    {\"name\": ", r ? "," : "");
            print_json_string(rule->name);
            printf(", \"when\": ");
            print_json_string(rule->when);
            printf(", \"then_add_label\": [");
            for (int j = 0; j < rule->then_add_count; j++) {
                printf("%s", j ? ", " : "");
                print_json_string(rule->then_add_label[j]);
            }
            printf("], \"then_remove_label\": [");
            for (int j = 0; j < rule->then_rm_count; j++) {
                printf("%s", j ? ", " : "");
                print_json_string(rule->then_rm_label[j]);
            }
            printf("], \"then_move_folder\": ");
            print_json_string(rule->then_move_folder);
            printf(", \"then_forward_to\": ");
            print_json_string(rule->then_forward_to);
            printf(", \"enabled\": %s, \"matches\": %d, \"last_change\": ",
                   rule->disabled ? "false" : "true", stats ? stats[r].matches : 0);
            print_json_string(stats ? stats[r].last : "");
            printf("}");
        }
        printf("]}");
        free(stats);
        mail_rules_free(rules);
        printed++;
    }
    printf("%s]\n", printed ? "\n" : "");
    if (accs) config_free_account_list(accs, count);
    return printed;
}
