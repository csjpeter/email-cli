/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* What the parts of the mail service share among themselves; not for programs. */
#ifndef EMAIL_INTERNAL_H
#define EMAIL_INTERNAL_H

#include <stdio.h>
#include "config_store.h"
#include <signal.h>
#include <time.h>
#include "email_service.h"
#include "mail_account.h"
#include "local_store.h"
#include "mail_rules.h"
#include "mime_util.h"
#include "platform/terminal.h"
#include "platform/process.h"
#include "cli_table.h"

/* One state change to send to the server from a background process. */
typedef struct {
    const Config *cfg;
    const char   *uid;
    const char   *flag_name;   /* NULL: the junk mark */
    int           on;
} PushRequest;

/**
 * ANSI SGR state tracked while scanning skipped body lines.
 * Only the subset emitted by html_render() is handled.
 */
typedef struct {
    int bold, italic, uline, strike;
    int fg_on; int fg_r, fg_g, fg_b;
    int bg_on; int bg_r, bg_g, bg_b;
} AnsiState;

/* ── Folder status ───────────────────────────────────────────────────── */

typedef struct { int messages; int unseen; int flagged; } FolderStatus;

/* Model of the attachment picker's table: name, content type, size. */
typedef struct { const MimeAttachment *atts; } AttachModel;

#define SHOW_WIDTH 80

/** The reader's state across a call (EMAIL-347): the flags of the message,
 *  in and out, and whether it was left with Esc (not q or Backspace), for the
 *  exit code of email_service_show_embedded()'s embedding command. */
typedef struct {
    int flags;
    int left_by_esc;
    const PlatformProcessPort *proc;   /* the processes it starts; NULL: the real ones */
} ReaderState;

/** How the message reader ended. */
enum {
    READER_ERROR = -1, READER_BACK, READER_QUIT, READER_REPLY, READER_FORWARD,
    READER_REPLY_ALL, READER_REMOVED
};

/* ── List helpers ────────────────────────────────────────────────────── */

typedef struct { char uid[17]; int flags; time_t epoch; char folder[256]; } MsgEntry;

/* Model of the folder browser's table (tui_table): the rows are the virtual
 * prefix rows (two section headings and the six tag/flag views) followed by
 * the folders, as a tree or as one level of the flat view.  Columns: Unread,
 * Flagged, Folder, Total. */
enum { FB_HDR_FLAGS = 0, FB_UNREAD = 1, FB_FLAGGED = 2, FB_JUNK = 3, FB_PHISHING = 4,
       FB_ANSWERED = 5, FB_FORWARDED = 6, FB_HDR_FOLD = 7, FB_PREFIX = 8 };

/* Model of the message list's table (tui_table) in the TUI: the rows are the
 * entries shown (through the filter map when a filter is active).  Columns:
 * Date, Sts, Subject, From.  A row with a pending operation carries a mark
 * ("D" red trash, "d" yellow label removed / archived, "u" green restore) and
 * its own colour. */
typedef struct {
    const MsgEntry *entries;
    const int      *fentries;   /* display index -> entries[] index, or NULL */
    Manifest       *manifest;
    const int      *pend_remove;
    const int      *pend_label;
    const int      *pend_restore;
    int             from_w;     /* cells the From column has, 0 when unknown */
} MsgListModel;

/* The number of columns of the batch list, list_out_cols. */
#define LIST_OUT_NCOLS 10

typedef struct {
    const MsgEntry *entries;
    Manifest       *manifest;
    const char     *folder;
} ListOutCtx;

/* Model of the Gmail label browser's table: rows are labels, section
 * headings (group headers) and rules (vrow[i] == -1). */
typedef struct {
    char **ids;
    char **names;
    const int *hdr;
    const int *vrow;
} LabelModel;

/* ── Sync progress callback ──────────────────────────────────────────────── */

typedef struct {
    int    loop_i;     /* 1-based index of current UID in the loop */
    int    loop_total; /* total UIDs in this folder */
    char   uid[17];
} SyncProgressCtx;

/* ── Column-aware printing ───────────────────────────────────────────── */

/**
 * Print a UTF-8 string left-aligned in exactly `width` terminal columns.
 * Truncates at character boundaries so that the output never exceeds `width`
 * columns, then pads with spaces to reach exactly `width` columns.
 * Uses wcwidth(3) for per-character column measurement (handles multi-byte
 * UTF-8, wide/emoji characters, and combining marks correctly).
 * Requires setlocale(LC_ALL, "") to have been called in main().
 */
void print_padded_col(const char *s, int width);

/** Print n copies of the double-horizontal-bar character ═ (U+2550). */
void print_dbar(int n);

/**
 * Count extra bytes introduced by multi-byte UTF-8 sequences in s.
 * printf("%-*s", w, s) pads by byte count; adding this value corrects
 * the width for strings containing accented/non-ASCII characters.
 */
int utf8_extra_bytes(const char *s);

/**
 * Format an integer with space as thousands separator into buf (size >= 16).
 * Returns buf.  Zero → empty string (blank cell).
 */
char *fmt_thou(char *buf, size_t sz, int n);

/**
 * Soft-wrap text at word boundaries so no output line exceeds `width`
 * terminal columns (measured by wcwidth).  Long words that exceed `width`
 * are emitted on a line of their own.  Returns a heap-allocated string;
 * caller must free.  Returns strdup(text) on allocation failure.
 */
char *word_wrap(const char *text, int width);

/* Opens the local store of @p cfg's account for what follows (EMAIL-347:
 * checked at every call): 0, or -1 with the cause on stderr. */
int store_open(const Config *cfg);

/* The start of a browser: no "go up" yet, the account's store opened. */
int browser_begin(const Config *cfg, int *go_up);

/**
 * Pager prompt for the standalone `show` command.
 * Returns scroll delta: 0 = quit, positive = forward N lines, negative = back N.
 */
int pager_prompt(int cur_page, int total_pages, int page_size,
                        int term_rows, int sb_width);

/** Count newlines in s (= number of lines). */
/**
 * Count visible terminal columns in bytes [p, end), skipping ANSI SGR
 * and OSC escape sequences.  Uses terminal_wcwidth for multi-byte chars.
 */
int visible_line_cols(const char *p, const char *end);

/**
 * Count total visual (physical terminal) rows that 'body' occupies when
 * rendered in a terminal of 'term_cols' columns.  A logical line whose
 * visible width exceeds term_cols wraps onto ceil(width/term_cols) rows.
 * Semantics mirror count_lines: each newline-terminated segment plus the
 * final segment (even if empty) each contribute at least 1 visual row.
 */
int count_visual_rows(const char *body, int term_cols);

/* ── Interactive pager helpers ───────────────────────────────────────── */

/**
 * Print a reverse-video status bar at terminal row trows, exactly width columns wide.
 * text must not contain ANSI escapes that move the cursor off the line.
 */
/**
 * Show @p text on the status line (the last row), replacing the hints, as a
 * prompt or a message (EMAIL-98: one line).  Empty text draws an empty bar.
 */
void print_infoline(int trows, int width, const char *text);

/** Copies @p src into @p dst (size @p n), cutting at a character boundary. */
void cut_utf8(char *dst, size_t n, const char *src, size_t max);

/**
 * The status line of a message list: the key hints of the list (Gmail or
 * IMAP, Trash or not), the position [cur/total] and an optional message that
 * replaces them until the next key.  @p items is 0 for an empty list (no
 * marking, no bulk menu).
 */
void list_status_line(int trows, int tcols, int is_gmail, int in_trash,
                             int items, int cur, int total, const char *msg);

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
                            const char *rows[][2], int n);

/** Scan bytes [begin, end) for SGR sequences and update *st. */
void ansi_scan(const char *begin, const char *end, AnsiState *st);

/**
 * Print up to 'vrow_budget' visual rows from 'body', starting at visual
 * row 'from_vrow'.  A logical line whose visible width exceeds 'term_cols'
 * counts as ceil(width/term_cols) visual rows.
 *
 * Replays any ANSI SGR state accumulated in skipped content so that
 * multi-line styled spans remain correct across page boundaries.
 *
 * At least one logical line is always shown even if it alone exceeds the
 * budget (ensures very long URLs are never silently skipped).
 */
void print_body_page(const char *body, int from_vrow, int vrow_budget,
                             int term_cols);

/* ── Mail client helpers ─────────────────────────────────────────────── */

emc_client *make_mail(const Config *cfg);

/** Read total, unseen and flagged counts for each folder/label from local storage.
 *  Instant — no server connection needed.
 *  IMAP: reads per-folder manifests.
 *  Gmail: total from .idx; unseen = L∩UNREAD, flagged = L∩STARRED (both via
 *         merge-join on sorted index files — accurate, no server contact needed).
 *  Returns heap-allocated array; caller must free(). */
FolderStatus *fetch_all_folder_statuses(const Config *cfg,
                                                char **folders, int count);

/** Fetches headers or full message for a UID in <folder>.  Caller must free.
 *  Opens a new mail client connection each call.  For bulk fetching (sync), use
 *  a shared connection. */
char *fetch_uid_content_in(const Config *cfg, const char *folder,
                                  const char *uid, int headers_only);

/* ── Cached header fetch ─────────────────────────────────────────────── */

/** Fetches headers for uid/folder, using the header cache. Caller must free. */
char *fetch_uid_headers_cached(const Config *cfg, const char *folder,
                                       const char *uid);

/**
 * Like fetch_uid_headers_cached but uses an already-connected and folder-selected
 * emc_client instead of opening a new connection.  Falls back to the cache first.
 * Caller must free the returned string.
 */
char *fetch_uid_headers_via(emc_client *mc, const char *folder, const char *uid);

/*
 * Print s (cleaning control chars), truncating at max_cols display columns.
 * Falls back to `fallback` if s is NULL.  Uses terminal_wcwidth for accurate
 * multi-byte / wide-character measurement.
 */
void print_clean(const char *s, const char *fallback, int max_cols);

/** Decoded display text of an optional address header (Cc, Bcc); NULL when absent or empty. */
char *show_addr_header(const char *raw, const char *name);

/** Rows a header line printed whole takes ("Label:   " and @p text) on a
 *  terminal of @p cols columns; 0 when the line is not printed. */
int show_line_rows(const char *text, int cols);

void print_show_headers(const char *from, const char *to,
                                const char *cc, const char *bcc,
                                const char *subject,
                                const char *date, const char *uid,
                                const char *labels,
                                const char *file_path,
                                const char *dmarc_desc,
                                const char *attachments);

/* Find the line number (0-based) in body containing term.
 * Searches forward (dir >= 0) or backward (dir < 0) from from_line.
 * Wraps around. Returns -1 if no match. */
int find_match_line(const char *body, const char *term, int from_line, int dir);

/* ── Attachment picker ───────────────────────────────────────────────── */

/* Determine the best directory to save attachments into.
 * Prefers ~/Downloads if it exists, else falls back to ~.
 * Returns a heap-allocated string the caller must free(). */
char *attachment_save_dir(void);

/* Sanitise a filename component for use in a path (strip path separators). */
char *safe_filename_for_path(const char *name);

/* Attachment picker: full-screen list, navigate with arrows, Enter to select.
 * Returns selected index (0-based), -1 for Backspace (back), -2 for Esc/q
 * (back), -3 for ctrl-c (quit the program). */
int show_attachment_picker(const MimeAttachment *atts, int count,
                                  int tcols, int trows);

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
                               char *msg, size_t msg_sz);

/** Drops one queued label change of @p uid; returns 1 when it was queued.
 *  Used by undo, so a trash that never reached the server is cancelled
 *  instead of followed by its opposite in the same push. */
int gmail_unqueue_label(const char *uid, const char *label, int add);

/** Gmail TUI trash: with a connection the server is told at once, without
 *  one the trash is queued for the next sync. */
void gmail_trash_or_queue(emc_client *mc, const char *uid);

/** Gmail permanent delete: cannot be queued, so it needs a connection (the
 *  list's own, or a one-shot one).  Returns 0 when the server did it. */
int gmail_delete_now(const Config *cfg, emc_client *mc, const char *uid);

int show_uid_interactive(const Config *cfg, emc_client *mc,
                                const char *folder,
                                const char *uid, int page_size,
                                ReaderState *state);

/* Write s as a JSON string value, escaping what RFC 8259 requires.
 * Bytes are emitted as-is: the manifest already holds UTF-8. */
void print_json_string(const char *s);

extern int g_json_out;

/**
 * The key-table view of a message list: the IMAP list, or one of the Gmail
 * lists by the folder shown (EMAIL-206): the Trash restores, the Archive
 * cannot archive or take a label off, a view that is no label (Unread,
 * Flagged, a search) cannot take a label off.
 */
const char *list_view_for(const Config *cfg, const char *folder);

void sync_menu(const Config *cfg, const char *folder, const char *folder_display,
                      const PlatformProcessPort *proc);

/* Remove non-matching entries in place; returns the remaining count. */
int apply_list_filters(const Manifest *m, MsgEntry *entries, int count,
                              const EmailListOpts *o);

/* Parse "YYYY-MM-DD HH:MM" (manifest date format) to time_t in local time.
 * Returns 0 on failure. */
time_t parse_manifest_date(const char *d);

/* Build path to email-sync binary (same directory as the running binary). */
void get_sync_bin_path(char *buf, size_t size);

extern volatile sig_atomic_t bg_sync_running;

extern volatile sig_atomic_t bg_sync_done;

/**
 * Pushes a single flag change, or the junk mark, to the mail server in a
 * background process of @p proc.  A refusal is noted and queued
 * (push_work()), so the sync retries it.
 * @return 0, or -1 with the cause in @p err.
 */
int push_background(const PlatformProcessPort *proc, const PushRequest *q,
                           char *err, size_t errsize);

/**
 * Starts email-sync in the background; bg_sync_done is set when it ends.
 * @return 1 started, 0 a sync is already running, -1 with the cause in
 *         @p err (which is also recorded in the notice log).
 */
int sync_start_background(const PlatformProcessPort *proc, char *err, size_t errsize);

/* What the count line of the list says after the count. */
const char *list_status_suffix(int sync_done, int sync_running, int gmail_trash);

int cmp_uid_entry(const void *a, const void *b);

/* ── Folder list helpers ─────────────────────────────────────────────── */

int cmp_str(const void *a, const void *b);

/* ── Folder tree renderer ────────────────────────────────────────────── */

/**
 * Returns 1 if names[i] is the last child of its parent in the sorted list.
 * Skips descendants of names[i] before checking for siblings.
 */
int is_last_sibling(char **names, int count, int i, char sep);

/**
 * Returns 1 if the ancestor of names[i] at indent-level 'level'
 * (0 = root component) is the last child of its own parent.
 */
int ancestor_is_last(char **names, int count, int i,
                             int level, char sep);

/** Returns 1 if folder `name` has any direct or indirect children. */
int folder_has_children(char **names, int count, const char *name, char sep);

/** Sum unseen/flagged/messages for a folder and all its descendants. */
void sum_subtree(char **names, int count, char sep,
                        const char *prefix, const FolderStatus *statuses,
                        int *msgs_out, int *unseen_out, int *flagged_out);

/**
 * Build filtered index (into names[]) of direct children of `prefix`.
 * prefix="" means root level (folders with no sep in their name).  Inside a
 * folder (prefix not empty) the folder itself is the first entry.
 * Returns number of visible entries written into vis_out[].
 */
int build_flat_view(char **names, int count, char sep,
                           const char *prefix, int *vis_out);

/* ── Public API ──────────────────────────────────────────────────────── */

/**
 * Case-insensitive match of `name` against the cached server folder list.
 * Returns a heap-allocated canonical name if the case differs, or NULL if
 * the name is already canonical (or the cache is unavailable).
 * Caller must free() the returned string.
 */
char *resolve_folder_name_dup(const char *name);

/* Rebuild filtered entry index.
 * fentries[0..fcount-1] holds original indices from entries[] that match fbuf.
 * Empty fbuf = identity (all entries match). */
void list_filter_rebuild(
    const MsgEntry *entries, int show_count,
    Manifest *manifest, const Config *cfg,
    const char *folder,
    const char *fbuf, int fscope,
    int *fentries, int *fcount_out);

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
                                 int (*key_waiting)(void));

/* A virtual name is a view, not a mailbox: no message is stored under it. */
int is_virtual_folder_name(const char *f);

/* Identity of a table row for the marks: the entry's UID, so the marks stay
 * with the message when a filter hides or reorders rows. */
uint64_t msglist_row_id(void *ctx, int index);

extern const CliCol list_out_cols[LIST_OUT_NCOLS];

/* The 6-character status of a message in plain text (also the JSON "status"). */
void list_sts_plain(int eflags, char sts[8]);

void list_out_cell(void *ctx, int row, int col, char *buf, size_t n);

/** Fetch the folder list into a heap-allocated array; caller owns entries and array.
 *  @p ok_out (may be NULL) is 1 when the server answered, even with no folder. */
char **fetch_folder_list_from_server(const Config *cfg,
                                             int *count_out, char *sep_out,
                                             int *ok_out);

extern char g_lb_row[512];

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
                               int adding);

void show_label_picker(const Config *cfg, emc_client *mc, const char *uid,
                               char *feedback_out, int feedback_cap);

/* Build a flat label display list.  Returns count.
 * Layout: "── Tags / Flags ──" header, UNREAD+STARRED, user labels,
 *         "── Folders ──" header, INBOX+SENT+DRAFTS, categories, special.
 * is_header[i]=1 marks non-selectable section header rows. */
int build_label_display(
    char ***ids_out, char ***names_out, int **sep_out, int **is_header_out,
    char **user_labels, int user_count,
    char **cat_labels,  int cat_count);

void free_label_display(char **ids, char **names, int *seps, int *hdrs, int count);

/* Check if a label name is a system or special label (skip for user list). */
int is_system_or_special_label(const char *name);

/**
 * Sum unread and flagged counts across all locally-cached folders for one
 * account.  The store of @p cfg is selected for the count and the one
 * selected before is selected back (EMAIL-347: no switch hidden from the
 * caller).  A store that cannot be opened counts 0.
 */
void get_account_totals(const Config *cfg, int *unseen_out, int *flagged_out);

/** Print one account row; cursor=1 draws the selection arrow. */
/**
 * Format a URL for display, appending the default port if none is present.
 * defport is used when the URL has no ":port" after the host.
 */
void fmt_url_with_port(const char *url, int defport, char *out, size_t size);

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
                                    int *fatal);

char *load_message(const Config *cfg, const char *folder, const char *uid,
                          char **used_folder_out);

/* Report a charset problem once, on stderr, so the caller sees that the text
 * below is not what the sender wrote.  The core layer records the fact; saying
 * it out loud belongs here, in the layer that owns the user interaction. */
void warn_charset(const MimeTextInfo *info, const char *uid);

void fmt_size(char *buf, size_t bufsz, size_t bytes);

void sync_progress_cb(size_t received, size_t total, void *ctx);

/* The sync of the current account; the caller holds the sync lock. */
int sync_account(const Config *cfg, int force_reconcile);

/* Build updated labels CSV: existing + add - rm */
char *csv_update_labels(const char *existing,
                                char **add, int add_n,
                                char **rm,  int rm_n);

/* Creates (@p create = 1) or deletes the IMAP folder @p name.  @p quiet:
 * no text on stdout (the TUI shows its own message). */
int change_folder(const Config *cfg, const char *name, int create, int quiet);

#endif /* EMAIL_INTERNAL_H */
