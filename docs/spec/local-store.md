# Local Store Specification

`email-cli` stores messages and headers locally under
`~/.local/share/email-cli/accounts/imap.<host>/` using reverse digit bucketing.
Text-based indexes provide efficient lookup by sender and date.

---

## Account layout

Each IMAP server gets its own account directory, derived from the host URL:

```
~/.local/share/email-cli/
  accounts/
    imap.<hostname>/
      store/<folder>/<d1>/<d2>/<uid>.eml     ← full RFC 2822 messages
      headers/<folder>/<d1>/<d2>/<uid>.hdr   ← header-only copies
      index/from/<domain>/<localpart>        ← sender index
      index/date/<year>/<month>/<day>        ← date index
  ui.ini                                     ← UI state (last account, folder cursors, time of the
                                               last scheduled sync); the view mode is not here but a
                                               key of settings.d/99-operator.conf (EMAIL-351)
```

`<hostname>` is the lowercased hostname extracted from the IMAP URL
(e.g. `imaps://mail.example.com:993` → `imap.mail.example.com`).

Logs remain at `~/.cache/email-cli/logs/` (transient data).

---

## Reverse digit bucketing

Messages and headers are distributed into subdirectories based on the
**last two decimal digits** of the UID:

```
d1 = uid % 10        (last digit)
d2 = (uid / 10) % 10 (second-to-last)
```

Examples:

| UID | d1 | d2 | Path |
|-----|----|----|------|
| 137 | 7 | 3 | `store/INBOX/7/3/137.eml` |
| 42 | 2 | 4 | `store/INBOX/2/4/42.eml` |
| 5 | 5 | 0 | `store/INBOX/5/0/5.eml` |
| 10002 | 2 | 0 | `store/INBOX/2/0/10002.eml` |

This yields 100 buckets (10 × 10), each holding at most ~100 files per
10,000 messages.

**Key advantage: scalability.** If a bucket grows too large, it can be
further split by a third digit (e.g. `7/3/` → `7/3/1/`, `7/3/2/`)
without reorganising the entire tree.  The total number of messages need
not be known in advance.

IMAP folder paths map naturally to filesystem directories:
`munka/ai` → `store/munka/ai/<d1>/<d2>/<uid>.eml`.

---

## Text indexes

Indexes are plain text files, one reference per line.  The reference
format for IMAP is `<folder>/<uid>` (e.g. `INBOX/42`).

### Sender index (`index/from/<domain>/<localpart>`)

Created when a message is first stored.  The `From:` header is parsed to
extract the email address; `@` becomes a directory boundary:

```
index/from/github.com/noreply     ← "INBOX/42\nINBOX/1042\n"
index/from/amazon.de/versand      ← "INBOX/891\n"
```

Domain and local part are lowercased.  A part that is empty, starts with a dot,
contains `..`, `/`, `\` or a control character is refused and the message is
not entered in the sender index (EMAIL-295): the index never writes outside
`<account>/index/`.

### Date index (`index/date/<year>/<month>/<day>`)

Created from the `Date:` header, converted to local timezone:

```
index/date/2024/03/15     ← "INBOX/42\nmunka/ai/137\n"
index/date/2024/04/01     ← "INBOX/1042\n"
```

### Duplicate prevention

Before appending a reference, the index file is scanned for an existing
identical line.  Duplicates are silently skipped.

### Querying indexes

Indexes are designed for use with standard shell tools and AI agents:

```bash
cat index/from/github.com/noreply      # all emails from noreply@github.com
cat index/date/2024/03/*               # all emails from March 2024
grep "INBOX/" index/from/github.com/*  # github emails in INBOX
```

---

## Header store (`headers/<folder>/<d1>/<d2>/<uid>.hdr`)

Avoids fetching `BODY[HEADER]` on every `list` invocation.

### Write policy

Written immediately after a successful `BODY[HEADER]` fetch.

### Eviction

Stale entries are evicted when `list --all` is invoked.  All 100 bucket
directories are scanned; any `.hdr` file whose UID is absent from the
current ALL set is removed.

---

## Gmail header records and label indexes

A Gmail `.hdr` file is one record of five TAB-separated fields:
`from`, `subject`, `date`, comma-separated labels, flags.  TAB, CR, LF and
every other control character inside a field is replaced with a space before
the record is written, so a sender cannot forge further fields.

A label is the file name `labels/<label>.idx`; `/` nests directories.  A
label with a control character, or with an empty, `.` or `..` part between
the slashes, is not a plain name: no index is read or written for it.

---

## Message store (`store/<folder>/<d1>/<d2>/<uid>.eml`)

Stores the complete RFC 2822 message including MIME parts (attachments
are stored as base64-encoded data within the message, not extracted).

### Write policy

Written on first access (cache miss in `show` or `sync`).  The index is
updated immediately after a successful save.

### Eviction

No automatic eviction.  Messages persist indefinitely.

---

## Initialisation

`local_store_init(host_url, user)` selects the store of an account before
any other `local_*` function: it extracts the account key, makes the account
directory and returns 0, or -1 with the cause in `local_store_last_error()`.
Every call checks the result (EMAIL-347).

**The store as an object (EMAIL-347).** `LocalStore` (opaque) is the store
of one account: `local_store_open(host, user, err, len)` makes it,
`local_store_dir()` reads it, `local_store_close()` releases it.  The `local_*` functions still act on the store the process has
selected; `local_store_current()` takes a copy of the selection and
`local_store_use()` selects a store (or none).  A call that works on another
account for a while (the account totals of the account list, a history
revert, `emc_sync()`, `emc_rebuild_indexes()`) selects the caller's store
back, so the switch is never hidden from the caller.  The functions move to
a `LocalStore` argument call site by call site.

---

## Implementation

| Function | Location | Description |
|----------|----------|-------------|
| `local_store_init(host_url)` | `src/infrastructure/local_store.c` | Set account base from IMAP URL |
| `local_msg_exists(folder, uid)` | same | Check if `.eml` exists |
| `local_msg_save(folder, uid, data, len)` | same | Write `.eml` file |
| `local_msg_load(folder, uid)` | same | Read `.eml`; caller frees |
| `local_msg_delete(folder, uid)` | same | Remove `.eml` and `.hdr` |
| `local_hdr_exists(folder, uid)` | same | Check if `.hdr` exists |
| `local_hdr_save(folder, uid, data, len)` | same | Write `.hdr` file |
| `local_hdr_load(folder, uid)` | same | Read `.hdr`; caller frees |
| `local_hdr_evict_stale(folder, uids, n)` | same | Evict stale `.hdr` files |
| `local_index_update(folder, uid, raw)` | same | Update from/ and date/ indexes |
| `ui_pref_get_int(key, default)` | same | Read UI preference |
| `ui_pref_set_int(key, value)` | same | Write UI preference |

---

## File format

Both `.hdr` and `.eml` files store raw bytes as returned by the IMAP client,
NUL-terminated.  No additional framing or metadata.  Index files are
UTF-8 plain text with Unix line endings.

---

## Folder manifest integrity (EMAIL-296)

`manifests/<folder>.tsv` holds one row per message: `uid TAB from TAB subject TAB date TAB flags`.

- On save every field has tabs and control characters (CR, LF, ...) replaced by a space, so a decoded header cannot forge a row.
- On load a row whose UID is not a plain token (letters, digits, `-`, `_`; so never `1:*` or text with spaces) is dropped.
- The IMAP layer (`imap_uid_*`) refuses a UID that is not a decimal number, so a set such as `1:*` is never sent in `UID STORE/COPY/FETCH`.

## Writes are checked to their end (EMAIL-343)

A write of the store fails loudly instead of reporting success before the
data is on disk:

- **Every written file is closed by `fs_close_written()`** (`core/fs_util.c`):
  the error flag of the stream, the flush and the close are checked, so a
  full disk (`ENOSPC`) or an I/O error shows as -1 with `errno`.
- **A file rewritten whole goes through a temporary file** (`<path>.tmp`,
  then `fs_commit()`: close checked, then `rename()`): the manifest, the
  label indexes, the sync state, the message and header files, the folder
  list, the contacts, the UI preferences and every queue rewrite
  (`local_pending_{flag,move,label}_save()`, `local_pending_append_remove()`).
  On a failure the old file keeps its content and the temporary file is
  removed: a short queue never replaces a good one.
- **An append to a queue** (`local_pending_*_add()`) returns -1 when its line
  did not reach the file.
- **Each failure is reported where it happens**: recorded as
  `local_store_last_error()` ("cannot write PATH: No space left on device")
  and said at once on the error line of the programs (`logger_error()`).  So
  a caller that goes on after a failed write of the cache (an index, a
  manifest, a downloaded message: the next sync rewrites them) does not hide
  it; the sync counts such a failure in its "errors" and ends with -1.
- The helpers live in `infrastructure/local_store_io.c` (`local_store_io.h`,
  for the store only); the queues in `infrastructure/local_queue.c`.

### The sync queues

`pending_flags/<folder>.tsv`, `pending_moves/<folder>.tsv`,
`pending_labels.tsv`, `pending_appends.tsv` and `pending_fetch.tsv` hold the
changes waiting for the server.  A flush (`domain/server_push.c`) sends each
entry and **rewrites the queue with the entries the server refused**
(`pending_after_push()`, a pure function of the entries and the results), in
one step: a refused change stays queued and is said with the server's own
words; it is never dropped after a network error.

## Thread safety

The local store is not thread-safe.  `email-cli` is single-threaded.
