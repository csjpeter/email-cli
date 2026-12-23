/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-30 */
/* Interface of the local store. */
#ifndef LOCAL_STORE_H
#define LOCAL_STORE_H

#include <stddef.h>
#include <stdint.h>

/* ── Message flag bitmask constants ─────────────────────────────────────── */

#define MSG_FLAG_UNSEEN    (1 << 0)  /* \Seen not set on server */
#define MSG_FLAG_FLAGGED   (1 << 1)  /* \Flagged — starred / important */
#define MSG_FLAG_DONE      (1 << 2)  /* $Done keyword */
#define MSG_FLAG_ATTACH    (1 << 3)  /* message has at least one attachment */
#define MSG_FLAG_ANSWERED  (1 << 4)  /* \Answered — replied to */
#define MSG_FLAG_FORWARDED (1 << 5)  /* $Forwarded — forwarded */
#define MSG_FLAG_JUNK      (1 << 6)  /* $Junk / SPAM — spam-filtered */
#define MSG_FLAG_PHISHING  (1 << 7)  /* $Phishing — phishing warning */
#define MSG_FLAG_DMARC_PASS    (1 << 8)  /* Authentication-Results: dmarc=pass */
#define MSG_FLAG_DMARC_FAIL    (1 << 9)  /* Authentication-Results: dmarc=fail */
#define MSG_FLAG_DMARC_CHECKED  (1 << 10) /* Authentication-Results header was parsed */
#define MSG_FLAG_ATTACH_CHECKED (1 << 11) /* attachment presence has been determined */

/**
 * @file local_store.h
 * @brief Provider-native local storage with reverse digit bucketing and text indexes.
 *
 * Account layout (IMAP):
 *   ~/.local/share/email-cli/accounts/imap.<host>/
 *     store/<folder>/<d1>/<d2>/<uid>.eml
 *     headers/<folder>/<d1>/<d2>/<uid>.hdr
 *     index/from/<domain>/<localpart>     (one ref per line)
 *     index/date/<year>/<month>/<day>     (one ref per line)
 *
 * Reverse digit bucketing: d1 = uid[last char], d2 = uid[second-to-last char].
 * UIDs are fixed-width 16-character strings (IMAP: zero-padded decimal, Gmail: hex).
 * Reference format: "<folder>/<uid>" per line.
 */

/**
 * @brief Initialises the account base path from an IMAP host URL.
 *
 * Must be called once before any other local_* function.
 * Extracts the hostname from the URL and sets the account directory.
 *
 * @param host_url  IMAP host URL (e.g. "imaps://mail.example.com:993").
 * @return 0 on success, -1 on failure.
 */
int local_store_init(const char *host_url, const char *username);

/**
 * @brief The words of the last local store failure, for the error shown to the
 *        user: what failed, the path and the errno text, e.g.
 *        "cannot create directory /x/y: Permission denied".  Empty when none.
 */
const char *local_store_last_error(void);

/** @brief Returns the account name (email address or hostname) set by local_store_init. */
const char *local_store_account_name(void);

/**
 * @brief The local store of one account (EMAIL-347): its directory and its
 *        name, opaque.  The store functions below still act on the store
 *        the process selected (local_store_init(), local_store_use()); a
 *        caller that works on another account for a while opens that one,
 *        selects it, and selects the one it found back, so that the switch
 *        is never hidden from its caller.
 */
typedef struct LocalStore LocalStore;

/**
 * @brief Opens the store of the account (@p host_url, @p username, as
 *        local_store_init() names it) and makes its directory.
 * @param err      Receives the cause on a failure; may be NULL.
 * @param err_len  Size of @p err.
 * @return the store (release with local_store_close()), or NULL.
 */
LocalStore *local_store_open(const char *host_url, const char *username,
                             char *err, size_t err_len);

/** @brief A copy of the store the process has selected now (NULL when none
 *         is selected, or out of memory); release with local_store_close(). */
LocalStore *local_store_current(void);

/** @brief Selects @p st for the store functions; NULL selects none. */
void local_store_use(const LocalStore *st);

/** @brief Releases @p st; NULL is allowed. */
void local_store_close(LocalStore *st);

/** @brief The directory of @p st ("" for NULL). */
const char *local_store_dir(const LocalStore *st);

/* ── Message store ───────────────────────────────────────────────────── */

/** @brief Checks whether a locally stored message exists. */
int local_msg_exists(const char *folder, const char *uid);

/**
 * @brief Find which cached folder holds a UID.
 *
 * Useful after a cross-folder search, where the caller knows the UID but not
 * the folder it lives in.  Returns the first match only; callers that must not
 * guess when a UID sits in several folders want local_msg_find_folders().
 *
 * @param uid  Message UID.
 * @return Heap-allocated folder name, or NULL if not found. Caller must free.
 */
char *local_msg_find_folder(const char *uid);

/**
 * @brief List every cached folder that holds a UID.
 *
 * IMAP UIDs are unique only within a mailbox, so the same number routinely
 * names different messages in different folders.  Callers that must not guess
 * use this to detect ambiguity and report it instead of picking one.
 *
 * Names are sorted with strcmp() so the result never depends on readdir order.
 * Per RFC 3501 "INBOX" is case-insensitive, so spellings such as "Inbox" and
 * "INBOX" are reported once, under the spelling closest to the canonical one.
 *
 * @param uid          Message UID.
 * @param folders_out  Output: heap array of folder names (free with
 *                     local_folder_list_free()).
 * @param count_out    Output: number of folders.
 * @return Number of folders found, or -1 on allocation failure.
 */
int local_msg_find_folders(const char *uid, char ***folders_out, int *count_out);

/** @brief Free an array returned by local_msg_find_folders(). */
void local_folder_list_free(char **folders, int count);

/** @brief Writes raw message content to the local store. */
int local_msg_save(const char *folder, const char *uid, const char *content, size_t len);

/** @brief Reads a locally stored message. Caller must free. */
char *local_msg_load(const char *folder, const char *uid);

/** @brief Returns the absolute filesystem path of the cached .eml file.
 *  The file may not exist yet. Caller must free. Returns NULL on error. */
char *local_msg_path(const char *folder, const char *uid);

/** @brief Deletes a locally stored message and its index entries. */
int local_msg_delete(const char *folder, const char *uid);

/* ── Header store ────────────────────────────────────────────────────── */

/** @brief Checks whether a locally stored header exists. */
int   local_hdr_exists(const char *folder, const char *uid);

/** @brief Writes header content to the local store. */
int   local_hdr_save(const char *folder, const char *uid, const char *content, size_t len);

/** @brief Reads a locally stored header. Caller must free. */
char *local_hdr_load(const char *folder, const char *uid);

/** @brief The fields of a Gmail .hdr record: from, subject, date, labels, flags (EMAIL-380).
 *  The strings point into the text given to hdr_record_parse(). */
typedef struct {
    const char *from;
    const char *subject;
    const char *date;
    const char *labels;   /**< comma-separated label ids; "" when absent */
    int         flags;    /**< 0 when absent */
    int         fields;   /**< how many tab-separated fields the record had (1 to 5) */
} HdrRecord;

/** @brief Splits @p text in place into @p rec.  A missing field is "" (flags 0), a trailing
 *  newline is dropped.  The one place that knows the record's layout (with hdr_record_format). */
void  hdr_record_parse(char *text, HdrRecord *rec);

/** @brief The record text `from\tsubject\tdate\tlabels\tflags` (heap; NULL when out of memory). */
char *hdr_record_format(const char *from, const char *subject, const char *date,
                        const char *labels, int flags);

/** @brief Updates the flags integer (5th tab field) in a stored .hdr file. */
int   local_hdr_update_flags(const char *folder, const char *uid, int new_flags);

/**
 * @brief Update the labels field of a Gmail .hdr file in place.
 *
 * Loads the .hdr, adds label IDs from add_ids[], removes those in rm_ids[],
 * then writes the result back.  Either array may be NULL/0 for a one-sided
 * update.  Called by incremental sync on labelsAdded/labelsRemoved events so
 * that .hdr files stay current and rebuild_label_indexes() stays accurate.
 *
 * @param folder    Folder path (empty string for Gmail flat store).
 * @param uid       16-char UID string.
 * @param add_ids   Label IDs to add (NULL = none).
 * @param add_count Number of entries in add_ids.
 * @param rm_ids    Label IDs to remove (NULL = none).
 * @param rm_count  Number of entries in rm_ids.
 * @return 0 on success, -1 on error.
 */
int   local_hdr_update_labels(const char *folder, const char *uid,
                               const char **add_ids, int add_count,
                               const char **rm_ids,  int rm_count);

/** @brief Removes header files whose UID is not in @p keep_uids. */
void  local_hdr_evict_stale(const char *folder,
                              const char (*keep_uids)[17], int keep_count);

/**
 * @brief List all UIDs that have a .hdr file for the given folder.
 *
 * Scans all 100 bucket directories under headers/<folder>/ and collects
 * the UID (filename stem) for every .hdr file found.
 *
 * @param folder      IMAP folder name, or "" for Gmail.
 * @param uids_out    Set to heap-allocated array of char[17] UID strings (caller frees).
 * @param count_out   Set to the number of entries in *uids_out.
 * @return 0 on success, -1 on allocation failure.
 */
int local_hdr_list_all_uids(const char *folder,
                             char (**uids_out)[17], int *count_out);

/* ── Index ───────────────────────────────────────────────────────────── */

/**
 * @brief Updates from/ and date/ indexes for a stored message.
 *
 * Parses From and Date headers from raw_msg and appends the reference
 * "<folder>/<uid>" to the appropriate index files.
 * Duplicate references are silently skipped.
 *
 * @param folder   Mailbox folder name.
 * @param uid      IMAP UID.
 * @param raw_msg  Raw RFC 2822 message content.
 * @return 0 on success, -1 on error.
 */
int local_index_update(const char *folder, const char *uid, const char *raw_msg);

/* ── Folder manifest (fast list cache) ────────────────────────────────── */

typedef struct {
    char  uid[17];   /**< 16-char UID string + NUL (IMAP: zero-padded decimal, Gmail: hex) */
    char *from;      /**< MIME-decoded, display-ready */
    char *subject;   /**< MIME-decoded, display-ready */
    char *date;      /**< Formatted "YYYY-MM-DD HH:MM" */
    int   flags;     /**< Bitmask of MSG_FLAG_* constants */
} ManifestEntry;

typedef struct {
    ManifestEntry *entries;
    int count;
    int capacity;
} Manifest;

/** @brief Loads the manifest for a folder. Returns NULL if not found. */
Manifest *manifest_load(const char *folder);

/** @brief Saves the manifest for a folder. Returns 0 on success. */
int manifest_save(const char *folder, const Manifest *m);

/** @brief Frees a manifest and all its entries. */
void manifest_free(Manifest *m);

/** @brief Finds an entry by UID. Returns pointer into manifest or NULL. */
ManifestEntry *manifest_find(const Manifest *m, const char *uid);

/** @brief Adds or updates a manifest entry (takes ownership of strings). */
void manifest_upsert(Manifest *m, const char *uid,
                     char *from, char *subject, char *date, int flags);

/** @brief Removes entries whose UID is not in keep_uids (sorted). */
void manifest_retain(Manifest *m, const char (*keep_uids)[17], int keep_count);

/** @brief Removes the entry with the given UID (no-op if not found). */
void manifest_remove(Manifest *m, const char *uid);

/* ── Folder list cache ───────────────────────────────────────────────── */

/**
 * @brief Saves the list of folder names to a local cache file.
 *
 * @param folders  Array of UTF-8 folder name strings.
 * @param count    Number of entries.
 * @param sep      Hierarchy separator character (e.g. '.').
 * @return 0 on success, -1 on error.
 */
int local_folder_list_save(const char **folders, int count, char sep);

/**
 * @brief Loads the cached folder list.
 *
 * @param count_out  Set to the number of folders returned.
 * @param sep_out    Set to the hierarchy separator (may be NULL).
 * @return Heap-allocated array of heap-allocated strings, or NULL if not cached.
 *         Caller must free each string and then the array.
 */
char **local_folder_list_load(int *count_out, char *sep_out);

/**
 * @brief Counts total and unseen messages in a folder from its manifest.
 *
 * Loads the manifest (if present) and counts entries.  If the manifest does
 * not exist both outputs are set to 0.
 *
 * @param folder     Folder name.
 * @param total_out    Set to total message count.
 * @param unseen_out   Set to unseen message count.
 * @param flagged_out  Set to flagged message count.
 */
void manifest_count_folder(const char *folder, int *total_out,
                            int *unseen_out, int *flagged_out);

/** @brief Count messages by flag across ALL local manifests.
 *  Any output pointer may be NULL if the caller does not need that count. */
void manifest_count_all_flags(int *unread_out, int *flagged_out,
                               int *junk_out, int *phishing_out,
                               int *answered_out, int *forwarded_out);

/** @brief Build a synthetic manifest with entries from ALL folders matching flag_mask. */
/* flag_mask 0 selects every cached message, not none. */
Manifest *manifest_load_all_with_flag(int flag_mask);

/**
 * @brief Update the per-account contacts suggestion cache from message headers.
 *
 * Parses From / To / Cc RFC 2822 header values, extracts addresses, and
 * upserts them into  accounts/<user>/contacts.tsv  (addr TAB display_name TAB
 * frequency).  The file is kept sorted by frequency descending so the most
 * frequently seen contacts appear first.
 *
 * This is a best-effort helper: it silently ignores any I/O errors.
 *
 * @param from_hdr  Raw (undecoded) From header value, e.g. "Alice <alice@x.com>".  May be NULL.
 * @param to_hdr    Raw To header value.  May be NULL.
 * @param cc_hdr    Raw Cc header value.  May be NULL.
 */
void local_contacts_update(const char *from_hdr,
                            const char *to_hdr,
                            const char *cc_hdr);

/**
 * @brief Rebuild the contact suggestion cache from all locally cached headers.
 *
 * Scans every .hdr file under the current account's headers/ directory,
 * extracts From / To / Cc addresses, and writes a fresh contacts.tsv sorted
 * by frequency descending.  Existing contacts.tsv is replaced.
 *
 * For IMAP accounts the .hdr files contain raw RFC 2822 headers.
 * For Gmail accounts (no folder cache) the full .eml files are used instead.
 *
 * This is a best-effort helper: it silently ignores any I/O errors.
 */
void local_contacts_rebuild(void);

/* ── Outgoing message queue (local → IMAP upload on sync) ────────────── */

/**
 * @brief Save an outgoing message to the local store and queue it for
 * IMAP APPEND on the next sync.  Does NOT open an IMAP connection.
 *
 * Generates a temporary local UID, saves the full message and its
 * RFC 2822 headers, updates the folder manifest, and appends the entry
 * to pending_appends.tsv so the sync process can upload it.
 *
 * @param folder   IMAP folder name (e.g. "Sent", "Drafts").
 * @param msg      Full RFC 2822 message.
 * @param msg_len  Message length in bytes.
 * @return 0 on success, -1 on I/O error.
 */
int local_save_outgoing(const char *folder, const char *msg, size_t msg_len);

/**
 * One pending IMAP APPEND entry: a locally-saved message that has not yet
 * been uploaded to the server.
 */
typedef struct {
    char folder[256]; /**< IMAP folder to append to */
    char uid[17];     /**< Local temp UID (format: t<ms_timestamp>) */
} PendingAppend;

/** @brief Appends one entry to the pending-APPEND queue. */
int local_pending_append_add(const char *folder, const char *uid);

/** @brief Loads all pending-APPEND entries.
 *  Returns heap-allocated array (caller must free), or NULL if none. */
PendingAppend *local_pending_append_load(int *count_out);

/** @brief Removes a single entry from the pending-APPEND queue.
 *  @return 0 (also when there is no queue), -1 when the shorter queue could
 *          not be written: the old queue stays whole and the failure is
 *          reported (local_store_last_error()). */
int local_pending_append_remove(const char *folder, const char *uid);

/* ── Pending flag changes (server sync queue) ────────────────────────── */

/**
 * One pending IMAP flag change that has not yet been pushed to the server.
 */
typedef struct {
    char uid[17];        /**< 16-char UID string + NUL */
    char flag_name[64];  /**< e.g. "\\Seen", "\\Flagged", "$Done" */
    int  add;            /**< 1 = add flag, 0 = remove flag */
} PendingFlag;

/** @brief Appends a flag change to the pending queue for a folder. */
int local_pending_flag_add(const char *folder, const char *uid,
                            const char *flag_name, int add);

/** @brief Loads all pending flag changes for a folder.
 *  Returns heap-allocated array (caller must free), or NULL if none. */
PendingFlag *local_pending_flag_load(const char *folder, int *count_out);

/** @brief Removes the pending flag queue file for a folder. */
void local_pending_flag_clear(const char *folder);

/** @brief Replaces the pending flag queue of @p folder with @p count entries
 *         (none: the queue is removed), in one step (EMAIL-343).
 *  @return 0, or -1 with the failure reported (local_store_last_error());
 *          then the old queue stays whole. */
int local_pending_flag_save(const char *folder, const PendingFlag *entries, int count);

/* ── Pending Gmail label changes (server sync queue) ─────────────────── */

/**
 * One pending Gmail label change that has not yet been pushed to Google.
 * The label is a display name (user label), a system label ID (UNREAD, ...)
 * or a local pseudo label (_flagged, _junk, ...); resolution to API label
 * IDs happens when the queue is flushed.
 */
typedef struct {
    char uid[17];     /**< 16-char UID string + NUL */
    char label[256];  /**< label name as the mail rules produced it */
    int  add;         /**< 1 = add label, 0 = remove label */
} PendingLabel;

/** @brief Appends a label change to the account's pending-label queue. */
int local_pending_label_add(const char *uid, const char *label, int add);

/** @brief Loads the pending-label queue.
 *  Returns heap-allocated array (caller must free), or NULL if none. */
PendingLabel *local_pending_label_load(int *count_out);

/** @brief Removes the pending-label queue file. */
void local_pending_label_clear(void);

/** @brief Replaces the pending-label queue with @p count entries (none: the
 *         queue is removed), in one step (EMAIL-343).
 *  @return 0, or -1 with the failure reported; then the old queue stays. */
int local_pending_label_save(const PendingLabel *entries, int count);

/* ── Pending folder moves (server sync queue) ────────────────────────── */

typedef struct {
    char uid[17];           /**< 16-char UID string + NUL */
    char target_folder[256]; /**< Destination IMAP folder name */
} PendingMove;

/** @brief Appends a folder-move to the pending queue for a source folder. */
int local_pending_move_add(const char *folder, const char *uid,
                            const char *target_folder);

/** @brief Loads all pending moves for a source folder.
 *  Returns heap-allocated array (caller must free), or NULL if none. */
PendingMove *local_pending_move_load(const char *folder, int *count_out);

/** @brief Removes the pending move queue file for a source folder. */
void local_pending_move_clear(const char *folder);

/** @brief Replaces the pending move queue of @p folder with @p count entries
 *         (none: the queue is removed), in one step (EMAIL-343).
 *  @return 0, or -1 with the failure reported; then the old queue stays. */
int local_pending_move_save(const char *folder, const PendingMove *entries, int count);

/* ── Pending Gmail fetch queue (missing .eml/.hdr to download) ───────── */

/**
 * @brief Add a Gmail message UID to the pending-fetch queue.
 *
 * The pending-fetch queue (pending_fetch.tsv) lists Gmail message UIDs
 * whose .eml or .hdr file is missing locally.  The sync process downloads
 * them on the next run before attempting incremental sync.
 *
 * @param uid  16-char Gmail message UID.
 * @return 0 on success, -1 on error.
 */
int local_pending_fetch_add(const char *uid);

/**
 * @brief Load all UIDs from the pending-fetch queue.
 *
 * @param count_out  Set to number of entries.
 * @return Heap-allocated array of char[17] (caller must free), or NULL if empty.
 */
char (*local_pending_fetch_load(int *count_out))[17];

/**
 * @brief Remove a single UID from the pending-fetch queue.
 *
 * @param uid  16-char Gmail message UID.
 */
void local_pending_fetch_remove(const char *uid);

/**
 * @brief Return the number of UIDs in the pending-fetch queue.
 *
 * Reads the file without allocating a full array.
 *
 * @return Number of entries, or 0 if the file is absent or empty.
 */
int local_pending_fetch_count(void);

/**
 * @brief Remove the pending-fetch queue file entirely.
 */
void local_pending_fetch_clear(void);

/* ── Gmail label index files (.idx) ──────────────────────────────────── */

/**
 * Label index files store sorted 16-char UIDs (one per line, 17 bytes each).
 * Path: accounts/<email>/labels/<label>.idx
 *
 * Binary search: O(log N) via fixed 17-byte records.
 * A message with multiple labels appears in multiple .idx files.
 */

/** @brief Checks whether a UID is in a label's index (O(log N) binary search). */
int label_idx_contains(const char *label, const char *uid);

/** @brief Inserts a UID into a label's sorted index. No-op if already present. */
int label_idx_add(const char *label, const char *uid);

/** @brief Removes a UID from a label's index. No-op if not present. */
int label_idx_remove(const char *label, const char *uid);

/** @brief Returns the count of UIDs in a label's index. */
int label_idx_count(const char *label);

/**
 * @brief Count UIDs present in both label_a's index and a pre-loaded sorted array.
 *
 * Performs an O(N+M) merge-join.  Load the second array once with
 * label_idx_load() and reuse it across many calls.
 *
 * @param label_a   Label name — its .idx is loaded from disk.
 * @param b_uids    Pre-loaded, sorted UID array for the second label.
 * @param b_count   Number of entries in b_uids.
 * @return Number of UIDs common to both indexes, or 0 on error / empty.
 */
int label_idx_intersect_count(const char *label_a,
                               const char (*b_uids)[17], int b_count);

/**
 * @brief Load all UIDs from a label index.
 *
 * @param label      Label name (e.g. "INBOX", "Work", "_nolabel").
 * @param uids_out   Set to heap-allocated array of char[17]. Caller must free().
 * @param count_out  Set to number of UIDs.
 * @return 0 on success, -1 on error.
 */
int label_idx_load(const char *label, char (**uids_out)[17], int *count_out);

/**
 * @brief Write a complete sorted label index from an array of UIDs.
 *
 * Overwrites the existing .idx file.  The input array must already be sorted.
 *
 * @param label  Label name.
 * @param uids   Sorted array of 16-char UID strings.
 * @param count  Number of UIDs.
 * @return 0 on success, -1 on error.
 */
int label_idx_write(const char *label, const char (*uids)[17], int count);

/**
 * @brief Make sure the label has an index file, empty when new.
 *
 * A label that exists on the server but carries no synced message is listed by
 * label_idx_list() only once it has this file.  An existing index is left as
 * it is.
 * @return 0 on success, -1 on error.
 */
int label_idx_ensure(const char *label);

/**
 * @brief Extract the labels field from a Gmail .hdr file.
 *
 * The .hdr format is: from\tsubject\tdate\tlabels\tflags
 * Returns a heap-allocated copy of the labels field (4th tab-separated field),
 * or NULL if the header is not in Gmail format.  Caller must free().
 *
 * @param folder  Folder/label name (empty string for Gmail flat store).
 * @param uid     16-char UID string.
 * @return Comma-separated labels string, or NULL.
 */
char *local_hdr_get_labels(const char *folder, const char *uid);

/**
 * @brief List all label names that have .idx files in the labels/ directory.
 *
 * Scans accounts/<email>/labels/ and returns label names (without .idx extension).
 *
 * @param labels_out  Set to heap-allocated array of strings. Caller frees each + array.
 * @param count_out   Set to number of labels.
 * @return 0 on success, -1 on error.
 */
int label_idx_list(char ***labels_out, int *count_out);

/**
 * @brief Save pre-trash labels for a message (for untrash restore).
 *
 * Before trashing, the comma-separated label string is saved so that
 * untrash can restore the original labels.
 *
 * @param uid     16-char UID string.
 * @param labels  Comma-separated label string (from .hdr).
 * @return 0 on success, -1 on error.
 */
int local_trash_labels_save(const char *uid, const char *labels);

/**
 * @brief Load pre-trash labels for untrash restore.
 * @return Heap-allocated comma-separated label string, or NULL. Caller frees.
 */
char *local_trash_labels_load(const char *uid);

/** @brief Remove pre-trash labels file after successful untrash. */
void local_trash_labels_remove(const char *uid);

/* ── IMAP CONDSTORE folder sync state ────────────────────────────────────── */

/**
 * Per-folder CONDSTORE sync state: persisted UIDVALIDITY and HIGHESTMODSEQ.
 * Zero values mean "no saved state".
 */
typedef struct {
    uint32_t uidvalidity;
    uint64_t highestmodseq;
} FolderSyncState;

/** @brief Persist the CONDSTORE sync state for a folder. */
int local_sync_state_save(const char *folder, const FolderSyncState *state);

/** @brief Load the saved sync state. Returns 0 on success, -1 if absent. */
int local_sync_state_load(const char *folder, FolderSyncState *state);

/** @brief Delete the saved sync state file for a folder. */
void local_sync_state_clear(const char *folder);

/**
 * @brief Saves the gmail_history_id for incremental sync.
 * @return 0 on success, -1 on error.
 */
int local_gmail_history_save(const char *history_id);

/**
 * @brief Loads the gmail_history_id. Returns heap-allocated string or NULL.
 */
char *local_gmail_history_load(void);

/**
 * @brief Saves Gmail label ID→display-name mapping to local cache.
 * Format: one line per label: "<id>\t<name>\n"
 * @return 0 on success, -1 on error.
 */
int local_gmail_label_names_save(char **ids, char **names, int count);

/**
 * @brief Look up a Gmail label display name by ID from local cache.
 * Returns heap-allocated display name, or NULL if not found. Caller must free().
 */
char *local_gmail_label_name_lookup(const char *id);

/**
 * @brief Look up a Gmail label ID by display name from local cache (reverse lookup).
 * Returns heap-allocated label ID, or NULL if not found. Caller must free().
 */
char *local_gmail_label_id_lookup(const char *name);

/* ── Cross-folder text search ────────────────────────────────────────── */

/**
 * One matching entry returned by local_search().
 * Strings (from, subject, date) are heap-allocated; caller must either
 * free them or transfer ownership to manifest_upsert().
 */
typedef struct {
    char  uid[17];
    char  folder[256];  /**< Empty string for Gmail flat store */
    int   flags;
    char *from;         /**< Heap-allocated, MIME-decoded display string */
    char *subject;      /**< Heap-allocated, MIME-decoded display string */
    char *date;         /**< Heap-allocated "YYYY-MM-DD HH:MM" string */
} SearchResult;

/**
 * @brief Search the local cache for entries matching @p query in @p scope.
 *
 * scope: 0=Subject, 1=From, 2=To, 3=Body (decoded text).
 *
 * The two account types cache mail in different shapes, so each is walked in
 * its own terms:
 *
 *   - IMAP  — one manifest per folder; subject/from come from the manifest
 *             row, To from the RFC 2822 `.hdr`, the body from `store/<folder>`.
 *   - Gmail — no manifests exist (gmail_sync writes none).  Every message is
 *             cached once in a flat store keyed by UID, with subject/from/date
 *             in a TSV `.hdr` record; To and body come from that one `.eml`.
 *             `folder` in the result carries the message's first Gmail label.
 *
 * Passing the wrong mode is not an error, it simply finds nothing: a Gmail
 * account has no manifests to walk, and an IMAP account has no TSV headers.
 *
 * @param query       Search term (case-insensitive substring).
 * @param scope       0-3, see above.
 * @param gmail_mode  Non-zero to walk the Gmail cache instead of manifests.
 * @param results_out Heap-allocated array of SearchResult.  Caller frees with
 *                    local_search_free() — or may steal strings first.
 * @param count_out   Number of entries in *results_out.
 * @return 0 on success, -1 on allocation error.
 */
int  local_search(const char *query, int scope, int gmail_mode,
                  SearchResult **results_out, int *count_out);

/**
 * @brief Free a SearchResult array returned by local_search().
 * Frees each string field and then the array itself.
 */
void local_search_free(SearchResult *results, int count);

/**
 * @brief Collect entries from ALL local manifests matching flag_mask.
 *
 * Like local_search() but filters by flag bits rather than text.  Each
 * SearchResult carries the source folder so callers can route operations
 * (manifest saves, IMAP commands) back to the correct per-folder store.
 *
 * @param flag_mask    Bitmask of MSG_FLAG_* bits to match (any matching bit passes).
 * @param results_out  Heap-allocated array of SearchResult.  Free with
 *                     local_search_free() after stealing or copying strings.
 * @param count_out    Number of entries in *results_out.
 * @return 0 on success, -1 on allocation error.
 */
int local_flag_search(int flag_mask,
                      SearchResult **results_out, int *count_out);

/* ── UI preferences ──────────────────────────────────────────────────── */

/** @brief Reads an integer UI preference. */
int ui_pref_get_int(const char *key, int default_val);

/** @brief Writes an integer UI preference. */
int ui_pref_set_int(const char *key, int value);

/** @brief Reads a string UI preference.  Returns heap-allocated string or NULL. Caller must free(). */
char *ui_pref_get_str(const char *key);

/** @brief Writes a string UI preference; a NULL value removes the key. */
int ui_pref_set_str(const char *key, const char *value);

#endif /* LOCAL_STORE_H */
