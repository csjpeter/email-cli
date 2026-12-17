/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-24 */
/* Interface of the high-level mail service. */
#ifndef EMAIL_SERVICE_H
#define EMAIL_SERVICE_H

#include "platform/process.h"
#include <stdio.h>
#include <stddef.h>
#include "config.h"
#include "op_history.h"
#include "mail_rules.h"
#include "history_service.h"

/**
 * @file email_service.h
 * @brief High-level service for listing and reading email messages.
 */

/**
 * @brief Options for email_service_list().
 *
 * all        0 = show UNSEEN messages only (default)
 *            1 = show ALL messages; unread ones are marked in the table
 * folder     NULL = use cfg->folder; non-NULL overrides for this call only
 * limit      Maximum number of rows to display per page (0 = no limit)
 * offset     1-based index of the first message to show (0 or 1 = start)
 * pager      1 = interactive pager (less-like); 0 = one-shot with hint line
 * action_uid    Output: UID of the message the user acted on (set when return
 *              value is 3/5/6 = reply/fwd/reply-all). Unused otherwise.
 * action_folder Output: physical IMAP folder of action_uid (may differ from
 *              the virtual/search folder the list was opened with).
 * cursor_out    Output (pager): 1-based index of the message under the cursor
 *              when the list returned 2/3/5/6/7 (compose, reply, forward,
 *              reply-all, rules).  The caller passes it as @c offset when it
 *              lists again, so the cursor is where the user left it.
 */
typedef struct {
    int         all;
    const char *folder;
    int         limit;
    int         offset;
    int         pager;
    /* Batch-mode filters, applied to the local manifest before paging.
     * NULL / empty means "no filter". */
    const char *filter_from;    /**< Case-insensitive substring of the From field */
    const char *filter_since;   /**< YYYY-MM-DD, inclusive lower bound on Date */
    const char *filter_before;  /**< YYYY-MM-DD, exclusive upper bound on Date */
    int         json;           /**< 1 = emit JSON instead of the text table */
    char        action_uid[17];  /**< Output: UID for reply/fwd/reply-all */
    char        action_folder[512]; /**< Output: physical folder for action_uid */
    int         cursor_out;     /**< Output (pager): cursor message, 1-based */
    /** The processes the list starts (background pushes and sync, EMAIL-347);
     *  NULL: the real ones (platform_process_port()), a test gives a fake. */
    const PlatformProcessPort *proc;
} EmailListOpts;

/**
 * @brief Lists messages in a mailbox folder.
 *
 * In default mode (all=0) only UNSEEN messages are shown.
 * With all=1 all messages are shown; unread ones are prefixed with 'N'.
 * Unread messages always appear before read ones.
 * Prints a table of Status, UID, From, Subject and Date to stdout.
 *
 * @param cfg   Connection configuration.
 * @param opts  Listing options.
 * @return  0 = user quit normally,
 *          1 = user pressed Backspace (go to folder list, pager mode only),
 *          2 = user pressed 'c' (compose new message),
 *          3 = user pressed 'r' (reply; opts->action_uid holds the target UID),
 *          4 = background sync finished; caller should re-list to show new mail,
 *         -1 = error.
 */
int email_service_list(const Config *cfg, EmailListOpts *opts);

/**
 * @brief Lists all available IMAP folders.
 *
 * Issues IMAP LIST "" "*" and prints the results.
 * With tree=1 the hierarchy is rendered using box-drawing characters.
 *
 * @param cfg   Connection configuration.
 * @param tree  0 = flat list, 1 = tree view.
 * @return 0 on success, -1 on failure.
 */
int email_service_list_folders(const Config *cfg, int tree);

/**
 * @brief Make the read commands print JSON instead of the table (EMAIL-122).
 *
 * Affects email_service_list_folders(), email_service_list_labels(),
 * email_service_list_attachments() and email_service_read().  Errors still go
 * to stderr as text.
 *
 * @param on  1 = JSON, 0 = the human-readable form (the default).
 */
void email_service_set_json(int on);

/** @brief Write @p s as a JSON string value (quotes included) to stdout. */
void email_service_print_json_string(const char *s);

/**
 * @brief `list-accounts`: the configured accounts as a table, or with @p json
 *        as a JSON array.  Honours --columns and --sort (cli_table.h).
 * @return 0, or -1 on a usage error (bad column name).
 */
int email_service_list_accounts(int json);

/**
 * @brief `rules list --columns/--sort`: the rules as one flat table (or JSON
 *        array), one row per rule with the account in a column.
 * @return 0, or -1 on a usage error or an unknown account.
 */
int email_service_rules_table(const char *only_account, int json);

/**
 * @brief `rules list --json`: a JSON array of accounts with their rules.
 * @param only_account  Restrict to this account name (NULL/"" = all).
 * @return the number of accounts printed (0 when @p only_account is unknown).
 */
int email_service_rules_json(const char *only_account);

/**
 * @brief Interactive folder browser (TUI).
 *
 * Displays a full-screen cursor-driven folder list with tree/flat toggle.
 * In flat mode the browser opens at the level containing @p current_folder
 * so the user lands back where they came from.
 * Backspace navigates up one level in flat mode; at root it signals "go up"
 * by setting @p *go_up (if non-NULL) to 1 and returning NULL.
 *
 * @param cfg            Connection configuration.
 * @param current_folder Folder active before opening the browser; used to
 *                       pre-position the flat-mode view. May be NULL.
 * @param go_up          Optional output flag.  Set to 1 when Backspace is
 *                       pressed at the root level (caller should navigate to
 *                       the accounts screen).  Set to 0 on ESC/select.
 *                       If NULL the old behaviour is preserved: Backspace at
 *                       root returns the current folder unchanged.
 * @return Heap-allocated selected folder name, or NULL if the user quit or
 *         pressed Backspace at root.  Caller must free() the returned string.
 */
char *email_service_list_folders_interactive(const Config *cfg,
                                             const char *current_folder,
                                             int *go_up);

/**
 * @brief Interactive label browser for Gmail accounts (TUI).
 *
 * Displays labels in three sections:
 *   1. System labels (INBOX, Starred, Unread, Sent, Drafts)
 *   2. User-defined labels (alphabetical)
 *   3. Special (Archive, Spam, Trash)
 *
 * Each label shows a message count from the local .idx files.
 * Navigation: arrows, Enter to select, Backspace to go up.
 *
 * @param cfg            Connection configuration (must have gmail_mode=1).
 * @param current_label  Label active before opening; used for pre-positioning.
 * @param go_up          Output: set to 1 when Backspace pressed (go to accounts).
 * @return Heap-allocated selected label ID string, or NULL on ESC/quit.
 *         Caller must free().
 */
char *email_service_list_labels_interactive(const Config *cfg,
                                            const char *current_label,
                                            int *go_up);

/**
 * @brief Interactive accounts list screen (TUI).
 *
 * Shows all configured accounts in a navigable cursor list.
 * This is the top-level TUI entry point, sitting above the message list
 * in the navigation hierarchy.
 *
 * Keys:
 *   ↑/↓    — move cursor
 *   Enter   — open selected account: returns 1, *cfg_out set
 *   n       — add new account: returns 3, *cfg_out NULL
 *   d       — delete selected account: re-displays list
 *   e       — edit SMTP for selected account: returns 2, *cfg_out set
 *   ESC / q / Backspace — quit: returns 0
 *
 * @param cfg_out      Output: heap-allocated selected account Config (ret 1 or 2).
 *                     Caller must config_free() it.  NULL on ret 0 or 3.
 * @param cursor_inout Optional in/out cursor position.  On entry the cursor is
 *                     placed at this index (clamped to valid range).  On any
 *                     return the current cursor index is written back so the
 *                     caller can restore it on the next call.  Pass NULL to
 *                     always start at position 0.
 * @return 0 = quit, 1 = open account, 2 = edit SMTP, 3 = add new account,
 *         4 = edit IMAP, 5 = renew the Gmail authorization ('-' menu, EMAIL-130).
 */
int email_service_account_interactive(Config **cfg_out, int *cursor_inout,
                                      const char *flash_msg);

/**
 * @brief Reads and displays one message identified by its IMAP UID.
 *
 * Checks the local cache first; fetches from the server on a cache miss.
 * The full RFC 2822 message is MIME-parsed and the plain-text body printed.
 *
 * @param cfg        Connection configuration.
 * @param uid        IMAP UID of the message.
 * @param folder     Folder/label containing the message, or NULL to use cfg->folder.
 *                   IMAP UIDs are unique only within a mailbox, so the caller must
 *                   supply the folder the UID was listed in.
 * @param pager      1 = interactive pager for long bodies; 0 = print all at once.
 * @param page_size  Lines per page when pager=1.
 * @return 0 on success, -1 on failure.
 */
int email_service_read(const Config *cfg, const char *folder, const char *uid, int pager, int page_size);

/**
 * @brief The message view alone, for `email-tui embed show` (EMAIL-306).
 *
 * Checks that the message can be loaded (local store, then the server) and
 * prints a clear error on stderr when not, before any screen is drawn.  Then
 * runs the interactive reader and returns when it is left.
 *
 * @param cfg         Account.
 * @param folder      Folder, or NULL for the folder the uid is found in / INBOX.
 * @param uid         Message uid, as `email-cli list --json` prints it.
 * @param page_size   Rows to fall back on when the terminal size is unknown.
 * @param esc_out     Set to 1 when the view was left with Esc (may be NULL).
 * @param folder_out  Set to the folder used, heap-allocated (may be NULL).
 * @return 0 when the view was shown and left, -1 on error.
 */
int email_service_show_embedded(const Config *cfg, const char *folder,
                                const char *uid, int page_size, int *esc_out,
                                char **folder_out);

/**
 * @brief Print one message verbatim, as stored (RFC 2822 source).
 *
 * Same lookup as email_service_read() — local store first, server on a miss —
 * but the message is written to stdout unmodified: no MIME parsing, no
 * transfer-encoding or charset decoding, no HTML rendering, no header
 * formatting.  Intended for diagnosing encoding problems, where the question
 * is what the sender actually transmitted.
 *
 * @param cfg     Connection configuration.
 * @param folder  Folder/label containing the message, or NULL for cfg->folder.
 * @param uid     IMAP UID of the message.
 * @return 0 on success, -1 on failure.
 */
int email_service_read_raw(const Config *cfg, const char *folder, const char *uid);

/**
 * @brief Downloads all messages in all folders to the local cache.
 *
 * Iterates over every folder returned by LIST, fetches each message that is
 * not yet in the full-message cache (BODY.PEEK[]), and saves it locally.
 * Messages already cached are skipped.  Progress is printed to stdout.
 * Attachments are stored as part of the raw RFC 2822 data (not extracted).
 *
 * @param cfg  Connection configuration.
 * @return 0 on success, -1 on error.
 */
int email_service_sync(const Config *cfg, int force_reconcile);

/**
 * @brief Sync all configured accounts, or only the one matching only_account.
 *
 * Iterates config_list_accounts() in alphabetical order.  For each account
 * (or the single matching account when only_account is non-NULL) it calls
 * local_store_init() then email_service_sync().
 *
 * @param only_account    Email address to restrict sync to, or NULL for all.
 * @param force_reconcile Non-zero to force a full reconcile for Gmail accounts
 *                        (bypass the incremental fast path).
 * @return 0 if every account synced successfully, -1 if any failed or the
 *         requested account was not found.
 */
int email_service_sync_all(const char *only_account, int force_reconcile);

/**
 * @brief Rebuild label .idx files from cached .hdr files for Gmail accounts.
 *
 * Does NOT contact the Gmail API.  Reads every .hdr file in the local
 * message store and reconstructs the label indexes from scratch.
 *
 * If @p only_account is non-NULL, only that account is processed.
 * IMAP accounts are skipped (they do not use label indexes).
 *
 * @param only_account  Email address to process, or NULL for all accounts.
 * @return 0 on success, -1 on error or account not found.
 */
int email_service_rebuild_indexes(const char *only_account);

/**
 * @brief Set verbose mode for sync and apply-rules operations.
 *
 * When verbose is non-zero, per-rule firing details are printed to stdout
 * during email_service_sync() and email_service_apply_rules().
 *
 * @param verbose  Non-zero to enable verbose output, 0 to disable.
 */
void email_service_set_verbose(int verbose);

/**
 * @brief Apply mail sorting rules retroactively to all locally cached messages.
 *
 * Loads the rules.ini for each configured account, iterates all cached
 * .hdr files, and applies matching rules (label add/remove).
 * Does not re-download messages or contact the server.
 *
 * @param only_account  Email address to process, or NULL for all accounts.
 * @param dry_run       Non-zero to print changes without writing them.
 * @param verbose       Non-zero to print per-rule firing details.
 * @return Number of messages modified (or would be modified), or -1 on error.
 */
int email_service_apply_rules(const char *only_account, int dry_run, int verbose);

/**
 * @brief Like email_service_apply_rules(), writing the report to @p out
 *        (the TUI shows it in a screen) instead of stdout.
 */
int email_service_apply_rules_to(FILE *out, const char *only_account,
                                 int dry_run, int verbose);

/**
 * @brief Takes back the last rules apply that was not yet reverted (EMAIL-315).
 *
 * Restores labels, flags and a queued move of every message the apply changed
 * (a move that already ran on the server is moved back by Message-ID, or
 * reported as not revertible) and prints how many were restored.
 *
 * @param out           Where the summary goes.
 * @param only_account  Only an apply of this account; NULL: any.
 * @return 0 when every message was restored, -1 otherwise (also: nothing to revert).
 */
int email_service_rules_revert(FILE *out, const char *only_account);

/** @brief Like email_service_rules_revert(), the refusals go to @p err (the TUI shows them);
 *         a move that already ran is moved back through @p backend (NULL: the
 *         real server calls; a test passes a fake, EMAIL-347). */
int email_service_rules_revert_to(FILE *out, FILE *err, const char *only_account,
                                  const HistoryBackend *backend);

/* ── The rules overview, preview and test (EMAIL-312) ────────────────── */

/** One cached message as the rules see it. */
typedef struct {
    const char *uid;      /**< the cache key (16 characters) */
    const char *folder;   /**< IMAP folder; "" on Gmail */
    const char *from;     /**< decoded From (never NULL) */
    const char *subject;  /**< decoded Subject (never NULL) */
    const char *labels;   /**< comma-separated custom labels (may be NULL) */
} RuleScanMsg;

/** Called once per cached message; a non-zero return stops the scan. */
typedef int (*RuleScanFn)(const RuleScanMsg *m, void *ctx);

/**
 * @brief Walks the locally cached messages of the account, as `rules apply` does.
 * @return The number of messages seen, or -1 when the account is not configured.
 */
int email_service_rules_scan(const char *account, RuleScanFn fn, void *ctx);

/** What the overview shows of one rule besides its definition. */
typedef struct {
    int  matches;        /**< cached messages the rule matches now */
    char last[20];       /**< "YYYY-MM-DD HH:MM" of the last apply that changed something by it; "" = never */
} RuleStat;

/**
 * @brief The cached-message count and the last change of every rule.
 * @param stats  An array of @p rules->count entries.
 * @return 0, or -1 when the account is not configured.
 */
int email_service_rules_stats(const char *account, const MailRules *rules, RuleStat *stats);

/** The first messages a condition matches (the live preview of the rule form). */
typedef struct { char uid[40]; char from[96]; char subject[96]; } RulePreviewMsg;

/**
 * @brief Counts the cached messages a condition matches and returns the first few.
 * @param total  Receives the number of cached messages looked at.
 * @param count  Receives the number that match.
 * @param first  Receives up to @p max_first of them, in cache order.
 * @return 0, or -1 when the condition is invalid or the account unknown.
 */
int email_service_rules_preview(const char *account, const char *when, int *total, int *count,
                                RulePreviewMsg *first, int max_first);

/**
 * @brief Tells which rules match one cached message and what each would do,
 *        and which rule gave the labels an earlier apply set ("why this label").
 * @param key  The message's cache key (a UID, with or without leading zeros)
 *             or its Message-ID.
 * @return 0, or -1 when the message is not in the cache.
 */
int email_service_rules_test(FILE *out, const char *account, const char *key);

/** @brief The labels the account's cached messages carry and the rules use; heap array of heap strings. */
char **email_service_rules_known_labels(const char *account, int *count);

/**
 * @brief Reverts one "ruleapply" history step.  Used by history_revert().
 * @return 0, or -1 with the reason in @p refusal.
 */
int email_service_rules_revert_step(const RevertEnv *env, const OpStep *s,
                                    char *refusal, size_t size);

/**
 * @brief Rebuild the contact suggestion cache from all locally cached headers.
 *
 * Iterates every configured account (or a single one if @p only_account is
 * set), scans all cached .hdr files, extracts From / To / Cc addresses, and
 * writes a fresh contacts.tsv.  Does not contact the server.
 *
 * @param only_account  Email address to process, or NULL for all accounts.
 * @return 0 on success, -1 on error or account not found.
 */
int email_service_rebuild_contacts(const char *only_account);

/** @brief The path of email-sync beside the running binary; heap string,
 *         NULL when the running binary cannot be found (or out of memory). */
char *email_service_sync_bin(void);

/**
 * @brief Installs a user crontab entry to run 'email-cli sync' periodically.
 *
 * The line runs email-sync --scheduled every minute; the interval is read from
 * the configuration at each beat (email_service_sync_due), never baked in.  An
 * older line with a baked-in interval is replaced in the same step.
 * Does nothing if an entry already exists; prints guidance to remove it first.
 *
 * @param cfg  Connection configuration.  cfg->sync_interval must be > 0;
 *             the caller is responsible for setting a default before calling.
 * @param proc The processes it runs (crontab); NULL: the real ones.
 * @return 0 on success or already-exists, -1 on error.
 */
int email_service_cron_setup(const Config *cfg, const PlatformProcessPort *proc);

/**
 * @brief Removes the 'email-cli sync' crontab entry added by cron_setup.
 *
 * @param proc The processes it runs (crontab); NULL: the real ones.
 * @return 0 on success or not-found, -1 on error.
 */
int email_service_cron_remove(const PlatformProcessPort *proc);

/**
 * @brief Whether a scheduled run (email-sync --scheduled) is due: the shortest
 *        positive SYNC_INTERVAL of the accounts has passed since the last
 *        one.  Records the time of a due run.  1 = run, 0 = skip.
 */
int email_service_sync_due(void);

/**
 * @brief Prints the current status of the 'email-cli sync' crontab entry.
 *
 * Shows whether an entry exists and what it looks like.
 * @param proc The processes it runs (crontab); NULL: the real ones.
 * @return 0 always.
 */
int email_service_cron_status(const PlatformProcessPort *proc);

/**
 * @brief Try the account's credential against its server and say what happened.
 *
 * A credential that was accepted by a prompt is not a credential that works:
 * the only thing that settles it is a connection.  This connects once (Gmail
 * API or IMAP, by account type), reports the outcome on stdout/stderr, and
 * disconnects.  Nothing is fetched and nothing is written.
 *
 * @param cfg  Account configuration to test.  Must not be NULL.
 * @return 0 when the server accepted the credential, -1 otherwise.
 */
int email_service_check_credential(const Config *cfg);

/**
 * @brief Load (or fetch) the raw RFC 2822 message for a given UID.
 *
 * Checks the local cache first; fetches from the server on a cache miss
 * and caches the result.  Returns a heap-allocated string the caller must
 * free(), or NULL on error.
 *
 * @param cfg  Connection configuration.
 * @param uid  IMAP UID of the message.
 * @return Heap-allocated raw message, or NULL on failure.
 */
char *email_service_fetch_raw(const Config *cfg, const char *uid);

/**
 * @brief Saves a sent message to the Sent folder on the IMAP server.
 *
 * Connects to the IMAP server, appends @p msg to the folder configured in
 * cfg->sent_folder (default: "Sent"), and marks it as \\Seen.
 * A non-fatal warning is printed on failure — the message was already sent.
 *
 * @param cfg      Connection configuration.
 * @param msg      Raw RFC 2822 message bytes (as returned by compose_build_message).
 * @param msg_len  Length of @p msg in bytes.
 * @return 0 on success, -1 on error.
 */
int email_service_save_sent(const Config *cfg, const char *msg, size_t msg_len);

/**
 * @brief Save a message to the local Drafts folder and queue for IMAP APPEND.
 *
 * Saves the message locally (no IMAP connection required) and records it in
 * pending_appends.tsv so the next sync uploads it to the server's Drafts folder.
 *
 * @param cfg      Account configuration.
 * @param msg      Raw RFC 2822 message bytes.
 * @param msg_len  Length in bytes.
 * @return 0 on success, -1 on error.
 */
int email_service_save_draft(const Config *cfg, const char *msg, size_t msg_len);

/**
 * @brief Set or clear a flag on a message (batch mode — synchronous push).
 *
 * Updates local manifest, Gmail label indexes (gmail_mode), pending queue,
 * then synchronously connects and pushes to server.
 * If server connection fails the pending queue ensures retry on next sync.
 *
 * @param cfg        Account configuration.
 * @param uid        16-char padded UID string.
 * @param folder     Folder/label the message is in (NULL = cfg->folder).
 * @param flag_bit   MSG_FLAG_UNSEEN, MSG_FLAG_FLAGGED, or MSG_FLAG_DONE.
 * @param add        1 = set the flag, 0 = clear it.
 * @return 0 on success, -1 on error.
 */
int email_service_set_flag(const Config *cfg, const char *uid,
                           const char *folder, int flag_bit, int add);

/**
 * @brief Add or remove a label/folder on a message (Gmail) or copy/move (IMAP).
 *
 * For Gmail: calls mail_client_modify_label.
 * For IMAP: not supported (returns -1 with message).
 *
 * @param cfg    Account configuration.
 * @param uid    16-char padded UID string.
 * @param label  Label ID (Gmail) or folder name (IMAP).
 * @param add    1 = add label, 0 = remove label.
 * @return 0 on success, -1 on error.
 */
int email_service_set_label(const Config *cfg, const char *uid,
                            const char *label, int add);

/**
 * @brief Print all available labels/folders to stdout.
 * Gmail: lists all labels with their IDs.
 * IMAP: lists all folders.
 * @return 0 on success, -1 on error.
 */
int email_service_list_labels(const Config *cfg);

/**
 * @brief Create a new Gmail label. Fails on IMAP accounts.
 * @param name  Display name for the new label.
 * @return 0 on success, -1 on error.
 */
int email_service_create_label(const Config *cfg, const char *name);

/**
 * @brief Delete a Gmail label. Fails on IMAP accounts.
 * @param label_id  Label ID (from list-labels).
 * @return 0 on success, -1 on error.
 */
int email_service_delete_label(const Config *cfg, const char *label_id);

/**
 * @brief Move a message to another folder (IMAP) or label (Gmail).
 *
 * IMAP: selects the source mailbox, copies the message to @p target and
 * removes it from the source (also from the local manifest).
 * Gmail: adds the label @p target and removes the source label.
 *
 * @param uid     16-char padded UID string.
 * @param folder  Source mailbox (NULL = cfg->folder, else INBOX).
 * @param target  Destination folder / label.
 * @return 0 on success, -1 on error.
 */
int email_service_move(const Config *cfg, const char *uid,
                       const char *folder, const char *target);

/**
 * @brief Mark a message as junk/spam ($Junk / Gmail SPAM).
 * @return 0 on success, -1 on error.
 */
int email_service_mark_junk(const Config *cfg, const char *uid);

/**
 * @brief Build the quoted original for a reply: "On <date>, <from> wrote:"
 *        and the body, each line prefixed "> ".  Shared by email-cli and
 *        email-tui.
 * @return Heap string (caller frees), NULL on error.
 */
char *email_service_reply_quote(const char *raw);

/**
 * @brief The Cc list of a reply to all: the original To and Cc minus @p own,
 *        joined with "; ".
 * @return Heap string (caller frees; may be empty), NULL on error.
 */
char *email_service_reply_all_cc(const char *raw, const char *own);

/**
 * @brief Set the local "answered" flag of a message in the folder's manifest.
 *        Local until the next sync (the manifest is rewritten from the server).
 * @return 0 on success, -1 when the manifest or the message is not there.
 */
int email_service_mark_answered(const Config *cfg, const char *folder, const char *uid);

/**
 * @brief Reply to a message without interaction (email-cli reply [--all]):
 *        quoted original, "Re:" subject, In-Reply-To/References, sent, saved
 *        in Sent, the original marked answered.
 * @param folder NULL = the account's folder.
 * @param all    1 = reply to all (original To/Cc, minus the account's address).
 * @param body   Reply text placed above the quote; may be NULL.
 * @return 0 on success, -1 on error.
 */
int email_service_reply(const Config *cfg, const char *uid, const char *folder,
                        int all, const char *body);

/**
 * @brief Move a message to the trash, or delete it for good when it is
 *        already there (the TUI's 'D').  Gmail: TRASH label; IMAP: move to
 *        the configured trash folder.
 * @param folder Folder (IMAP) or label the message is in; NULL = the account's.
 * @return 0 on success, -1 on error.
 */
int email_service_trash(const Config *cfg, const char *uid, const char *folder);

/**
 * @brief Whether email_service_trash() on @p folder deletes for good (the
 *        message is in the trash already): the CLI confirms before that.
 * @param folder Folder or label the message is in; NULL = the account's.
 */
int email_service_trash_is_permanent(const Config *cfg, const char *folder);

/**
 * @brief Archive a message (the TUI's 'a').  Gmail: remove its labels and mark
 *        it read; IMAP: move it to the configured archive folder.
 * @param folder Folder (IMAP) or label the message is in; NULL = the account's.
 * @return 0 on success, -1 on error.
 */
int email_service_archive(const Config *cfg, const char *uid, const char *folder);

/**
 * @brief The forward composition shared by the TUI ('F') and `email-cli
 *        forward`: the subject "Fwd: <original>" and a body made of @p note
 *        (may be NULL), a "--- Forwarded message ---" header (From, Date) and
 *        the original text.
 * @param raw  The original message, raw.
 * @param subject_out,body_out  Set on success; release with free().
 * @return 0 on success, -1 on error.
 */
int email_service_forward_compose(const char *raw, const char *note,
                                  char **subject_out, char **body_out);

/**
 * @brief Forward a message (`email-cli forward`): compose as above, send it
 *        to @p to (and @p cc), save it to Sent and set the original's
 *        $Forwarded flag.
 * @param folder  Folder the message is in; NULL = the account's.
 * @param cc,note May be NULL.
 * @return 0 on success, -1 on error.
 */
int email_service_forward(const Config *cfg, const char *uid,
                          const char *folder, const char *to, const char *cc,
                          const char *note);

/**
 * @brief Mark a message as not-junk/ham ($NotJunk / remove Gmail SPAM).
 * @return 0 on success, -1 on error.
 */
int email_service_mark_notjunk(const Config *cfg, const char *uid);

/**
 * @brief Create a new IMAP folder. Fails on Gmail accounts.
 * @param name  Folder path / name.
 * @return 0 on success, -1 on error.
 */
int email_service_create_folder(const Config *cfg, const char *name);

/**
 * @brief Delete an IMAP folder. Fails on Gmail accounts.
 * @param name  Folder path / name.
 * @return 0 on success, -1 on error.
 */
int email_service_delete_folder(const Config *cfg, const char *name);

/**
 * @brief Lists all attachments in a message identified by IMAP UID.
 *
 * Loads the message from local cache or fetches it from the server.
 * Prints one line per attachment: filename and decoded size.
 *
 * @param cfg  Connection configuration.
 * @param uid  IMAP UID of the message.
 * @return 0 on success, -1 on failure.
 */
int email_service_list_attachments(const Config *cfg, const char *uid);

/**
 * @brief Saves one named attachment from a message to a directory.
 *
 * Loads the message, finds the attachment by filename, and writes the
 * decoded content to @p outdir/@p name.
 *
 * @param cfg     Connection configuration.
 * @param uid     IMAP UID of the message.
 * @param name    Exact filename of the attachment to save.
 * @param outdir  Destination directory path, or NULL to use ~/Downloads
 *                (falling back to ~).
 * @return 0 on success, -1 on failure.
 */
int email_service_save_attachment(const Config *cfg, const char *uid,
                                  const char *name, const char *outdir);

/**
 * @brief Shows the help popup of the list, reader and browser screens (a
 *        two-column key/description box) and waits for any key; for the
 *        screens of the application layer (rules editor).
 * @param title  Popup title.
 * @param rows   {key, description} pairs.
 * @param n      Number of rows.
 */
void email_service_help_popup(const char *view, const char *title, const char *rows[][2], int n);

#endif /* EMAIL_SERVICE_H */
