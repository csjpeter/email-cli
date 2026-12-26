# Command Specification

## Global syntax

```
email-cli [--batch] <command> [command-options]
```

`--batch` is a **global flag** and may appear anywhere in the argument list, before
or after the command name.  It is detected by a pre-scan of all arguments before
dispatching to the command handler.

### Global option: `--help`

`--help` anywhere in the argument list shows the relevant help page and exits:

```
email-cli --help            → general help
email-cli list --help       → same as: email-cli help list
email-cli show --help       → same as: email-cli help show
email-cli list-folders --help    → same as: email-cli help folders
email-cli send --help       → same as: email-cli help send
```

`--help` is processed before any other dispatch logic.

### Global flag: `--batch`

| Condition | Effect |
|-----------|--------|
| `--batch` present | Disables interactive pager; uses fixed default page size (100) |
| stdout is not a terminal (`isatty(STDOUT_FILENO) == 0`) | Same as `--batch` |
| neither | Terminal height is detected via `ioctl TIOCGWINSZ`; interactive pager enabled |

---

## `help`

```
email-cli help [<command>]
email-cli           # equivalent to `help` when no command is given
```

Prints usage text to **stdout** and exits with code **0**.

If `<command>` is given and unknown, prints an error to **stderr** and exits **1**.

Supported topics: `list`, `show`, `list-folders`, `list-labels`, `list-attachments`,
`save-attachment`, `send`, `create-folder`, `delete-folder`, `create-label`, `delete-label`,
`move`, `mark-junk`, `mark-notjunk`, `trash`, `archive`, `reply`, `forward`, `config`.

---

## `list`

```
email-cli [--batch] list [--all] [--folder <name>] [--limit <n>] [--offset <n>]
```

Lists messages in the configured (or overridden) IMAP folder.

### Options

| Option | Default | Description |
|--------|---------|-------------|
| `--all` | off | Show all messages; without it only UNSEEN messages are listed |
| `--folder <name>` | `cfg.folder` | Override the IMAP folder for this invocation only |
| `--limit <n>` | terminal height − 6, or 100 in batch mode | Maximum rows per page; must be a positive integer |
| `--offset <n>` | 1 | 1-based index of the first message to display |
| `--from <text>` | — | Keep only messages whose From contains `<text>` (case-insensitive substring) |
| `--since <YYYY-MM-DD>` | — | Keep only messages dated on or after this day (inclusive) |
| `--before <YYYY-MM-DD>` | — | Keep only messages dated strictly before this day (exclusive) |
| `--json` | off | Emit JSON instead of the text table |
| `--all-accounts` | off | Repeat the listing for every configured account |
| `--columns A,B,C` | all | Print only these columns, in this order (see *`--columns` and `--sort`*) |
| `--sort COL[:asc\|:desc],...` | list order | Order the messages by any column; applied before `--limit` / `--offset` |

### Filters

`--from`, `--since` and `--before` are evaluated against the **local manifest**
before sorting and paging, so `--limit`, `--offset` and the "N more message(s)"
hint all describe the filtered set. They combine with AND.

Dates are compared on the `YYYY-MM-DD` prefix of the manifest's
`YYYY-MM-DD HH:MM` field, which orders correctly as text. A value that is not
in `YYYY-MM-DD` form is rejected with an error rather than silently matching
nothing.

A message whose headers are not cached yet has no manifest row and therefore
cannot be judged; such entries are dropped from a filtered listing, so the
result never claims a match that was not verified.

### Listing across accounts

`--all-accounts` runs the same listing for every configured account, each
preceded by an `=== <account> ===` heading, and skips the usual "which
account?" prompt. Combining it with `--json` is refused: several JSON
documents in sequence would not form one parseable value. To collect JSON per
account, loop in the shell:

```bash
for a in $(email-cli-ro list-accounts --batch); do
    email-cli-ro "$a" --batch list --json
done
```

### JSON output

`--json` writes one object per message:

```json
[
  {"uid": "0000000000000001", "date": "2024-01-10 10:00",
   "from": "Alice <alice@shop.example>", "subject": "Order A",
   "folder": "INBOX", "status": "N-----", "flags": 3073,
   "unread": true, "flagged": false, "attachments": false}
]
```

Guarantees this mode makes:

- **stdout is a single parseable document.** The count line, the paging hint
  and the "no cached data" advice are suppressed or routed to stderr. An empty
  result is `[]`, including for a folder with no cached data.
- **Fields are never truncated**, unlike the terminal table, which fits
  `Subject` and `From` to the window.
- Strings are escaped per RFC 8259; the values are UTF-8, as stored.

### Virtual folders

`--folder` also accepts virtual names that are not IMAP folders. They are
resolved entirely from the local store, span every cached folder, and work
offline. Each selects messages carrying one flag:

| Virtual folder | Selects | Flag bit |
|----------------|---------|----------|
| `__unread__` | Unread messages | `MSG_FLAG_UNSEEN` |
| `__flagged__` | Starred / flagged messages | `MSG_FLAG_FLAGGED` |
| `__answered__` | Messages that were replied to | `MSG_FLAG_ANSWERED` |
| `__forwarded__` | Messages that were forwarded | `MSG_FLAG_FORWARDED` |
| `__junk__` | Messages marked as junk / spam | `MSG_FLAG_JUNK` |
| `__phishing__` | Messages flagged as phishing | `MSG_FLAG_PHISHING` |
| `__all__` | Every cached message, whatever its flags | — (no flag required) |

A message appearing in several folders (e.g. the same UID in `INBOX` and
`INBOX.Sent`) is listed once — the synthesized manifest is deduplicated by UID.

**IMAP only.** These views aggregate per-folder manifests, which exist only for
IMAP accounts. Gmail expresses the same idea as ordinary labels, so select them
by name instead — `--folder UNREAD`, `--folder STARRED`, `--folder SPAM`;
`list-labels` shows every one. Asking for a virtual name on a Gmail account
reports this rather than pretending the view is empty.

### Content search

```
--folder "__search__:<scope>:<query>"
```

| Scope | Field searched |
|-------|----------------|
| `0` | Subject |
| `1` | From |
| `2` | To |
| `3` | Body |

The query is matched case-insensitively as a substring; it is not a glob. The
search reads the local store only, so it needs no server connection, and it
sees only messages already cached (run `email-sync` first for full coverage).

Search works on both account types, reading whichever cache the account keeps:
per-folder manifests for IMAP, and the header records plus message bodies of
the flat store for Gmail. On Gmail the `Folder` column of the result table
names the message's first label.

Scope `3` searches the **decoded** body: `base64` and `quoted-printable` parts
are decoded, non-UTF-8 charsets are converted via `iconv`, and `text/html`
parts are searched as rendered text. This matters for machine-generated mail
such as order confirmations, where the subject is generic and the identifying
detail (a product name, an order number) appears only in the body.

`--all` has no effect on a search: every cached message is considered
regardless of read state.

Quote the argument — it contains colons.

```bash
email-cli-ro --batch list --folder "__search__:3:order number"
```

### Behaviour

1. Issue `UID SEARCH UNSEEN` to obtain the set of unread UIDs.
2. If `--all`: additionally issue `UID SEARCH ALL` to obtain all UIDs.
3. Build a combined entry list tagged with read/unread status.
4. Sort: **unread messages first**, then by **descending UID** within each group
   (higher UID = more recent message).
5. Apply `--offset` (1-based; convert to 0-based cursor position) and `--limit`.
6. For each message in the visible window: fetch headers from cache or server
   (see [local-store.md](local-store.md)), parse `From`, `Subject`, `Date`; render table row.
7. When `--all` and the full UID set was fetched, call `local_hdr_evict_stale` to
   remove cached headers for UIDs no longer present on the server.
8. Paginate / interact according to [pagination.md](pagination.md).

### Interactive cursor mode (default, no `--batch`)

In interactive mode `list` operates as a full-screen TUI with a persistent
cursor:

- A **highlighted row** (reverse video) marks the currently selected entry.
- The visible window scrolls automatically to keep the cursor on screen.
- The cursor starts at the position implied by `--offset` (default: first row).
- **The loop never exits automatically** when the cursor reaches the first or
  last row; the user must press `q`, `ESC` or Ctrl-C to leave it.
- Pressing **Enter** opens the selected message with `show_uid_interactive()`.
  - If the user presses `q`, `ESC` or Backspace inside the message view,
    control returns to the list at the same cursor position; Ctrl-C quits
    the program at once.
- A **status bar** is printed below the table on every redraw with minimal
  key binding hints and the current position (`[cursor+1 / total]`).

### Batch mode

Prints the current window and exits immediately.  If more messages remain
beyond the window a hint line is appended:

```
  -- <remaining> more message(s) --  use --offset <next> for next page
```

### Output truncation policy

**When stdout is a terminal (TTY):** `Subject` and `From` columns are truncated
to fit the terminal width.  Column widths adapt to the terminal size at each
redraw.

**When stdout is not a terminal (pipe / redirect / batch):** `Subject` and
`From` are printed at **full length** without any truncation or right-padding.
The status / count line is also printed without ANSI escape codes or trailing
spaces.  This ensures that downstream scripts and tools (awk, grep, sed, etc.)
receive complete, unambiguous field values.

> **Design principle:** output field completeness is not a cosmetic feature — it
> is a correctness requirement for batch consumers.  Never truncate fields in
> non-TTY mode.

### Status column

Each message row begins with a **5-character status column** (displayed as
`PJNFD` or the relevant characters, with dashes for unset flags).  Each
character position has an independent meaning:

| Position | Characters | Meaning |
|----------|-----------|---------|
| 1 | `P` | **Phishing** warning set by server (`$Phishing` flag).  Shown in red. |
| 1 | `J` | **Junk / spam** (`$Junk` flag).  Shown in yellow.  Priority: P > J. |
| 1 | `N` | **New / unread** (`\Seen` not set).  Shown in green.  Priority: P > J > N. |
| 1 | `-` | Message has been read. |
| 2 | `★` | **Starred / flagged** (`\Flagged`).  Shown in yellow. |
| 2 | `-` | Not starred. |
| 3 | `D` | **Done** — processed / archived (`$Done` keyword). |
| 3 | `-` | Not marked done. |
| 4 | `A` | Has **attachment(s)** (detected from MIME structure). |
| 4 | `-` | No attachments. |
| 5 | `R` | **Replied** — a reply has been sent (`\Answered` flag). |
| 5 | `F` | **Forwarded** (`$Forwarded` flag).  Priority: R > F. |
| 5 | `-` | Neither replied nor forwarded. |

In the TUI, colours are applied only to non-selected rows.  Selected rows use
reverse-video; the colour briefly exits and re-enters reverse-video around the
coloured character to keep both effects visible.

**Key bindings that affect the status column:**

| Key | Effect |
|-----|--------|
| `n` | Toggle Unread/Read (position 1: `N`/`-`) |
| `f` | Toggle Starred (position 2: `★`/`-`) |
| `j` | Toggle Junk (position 1: `J`/`-`; also clears/sets `$NotJunk`) |
| `d` | Toggle Done (position 3: `D`/`-`) |

### Header cache eviction

Eviction is triggered only when `--all` is used and at least one UID was returned
by the server.  It removes `.hdr` files whose numeric basename (UID) is absent from
the current ALL set.

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Command completed (even if mailbox is empty) |
| −1 | IMAP SEARCH failed |

---

## `show`

```
email-cli [--batch] show <uid> [--folder <name>] [--raw]
```

Displays the full content of one message identified by its IMAP UID.

### Arguments

| Argument | Description |
|----------|-------------|
| `<uid>` | Positive integer IMAP UID (as shown in `list` output) |

### Options

| Option | Description |
|--------|-------------|
| `--folder <name>` | Folder/label holding the message; UIDs are unique only within a mailbox |
| `--label <name>` | Gmail alias for `--folder` |
| `--raw` | Print the stored message verbatim (see below) |

### Which folder a bare UID means

IMAP UIDs are unique **within a mailbox**, not within an account, so the same
UID usually names a different message in every folder. When `--folder` is
omitted the folder is resolved from the local store:

| Situation | Behaviour |
|-----------|-----------|
| The UID is cached in exactly one folder | That message is shown |
| Several folders hold it, one being the configured folder | The configured folder's copy is shown; the other candidates are listed on **stderr** as a `Warning` |
| Several folders hold it, none configured | **Error** on stderr listing every candidate; exit status is non-zero and nothing is printed |
| The UID is cached nowhere | The configured folder is queried on the server |

`Inbox` and `INBOX` count as one mailbox, per RFC 3501.

None of this applies to Gmail accounts: they store one copy of each message in
a flat store keyed by UID alone, so a UID is never ambiguous there and
`--folder` selects a label for display only.

Diagnostics go to stderr only, so piped stdout stays clean. To avoid the
question entirely, pass the folder shown in the `Folder` column of a
cross-folder listing:

```
email-cli-ro list --folder '__search__:0:invoice'
email-cli-ro show 837 --folder vasarlas
```

### `--raw`

Writes the RFC 2822 source exactly as stored: no MIME parsing, no
transfer-encoding or charset decoding, no HTML rendering, no header
reformatting. The message is still fetched and cached the same way.

This is the view for diagnosing encoding problems, where the question is what
the sender actually transmitted — for example reading the real `Content-Type`
line to see which charset was declared and in what syntax.

### Charset diagnostics

When a text body declares a charset that `iconv` does not know, or the
conversion hits an invalid byte sequence, the body is emitted **undecoded**.
Because that is otherwise indistinguishable from correctly decoded output, a
warning is written to **stderr** naming the UID and the declared charset;
stdout still carries the message. The detection lives in `core/mime_util`
(which reports outcomes via `MimeTextInfo` and never writes to the user), and
the message is emitted by the domain layer.

### Behaviour

1. Check the **local message store** (`~/.local/share/email-cli/accounts/imap.<host>/store/<folder>/<uid>.eml`).
2. **Local store hit**: load from disk.
3. **Miss**:
   a. Check whether the message currently has `\Seen` (via `UID FETCH uid (FLAGS)`).
   b. Fetch full message via `UID FETCH uid BODY[]` which sets `\Seen` on the server.
   c. If the message was **not** `\Seen` before step (b): immediately issue
      `UID STORE uid -FLAGS (\Seen)` to restore the unread state.
   d. Save fetched content to the local message store.
4. Parse MIME headers (`From`, `To`, `Cc`, `Bcc`, `Subject`, `Date`; folded lines
   joined, encoded display names decoded) and extract plain-text body.
5. Print headers + separator + body.  The `To:`, `Cc:` and `Bcc:` lines are printed only
   when the header is present and not empty (EMAIL-310); a received message normally has
   no `Bcc`, a sent copy or a draft does.  `--json` carries `to`, `cc` and `bcc`.
   The headers are read from the stored raw message, so nothing extra is stored.
   `email-tui` reader and the embedded read command show the same lines.
6. Paginate the body according to [pagination.md](pagination.md).

### Read-status policy

**Viewing a message with `show` must never permanently alter its `\Seen` flag.**
The user's explicit action (e.g. a future `mark-read` command) is the only
legitimate way to change read status.  The fetch-and-restore in step 3 implements
this invariant.  If the message was already `\Seen` before the fetch, no STORE is
issued (no-op).

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Message displayed successfully |
| −1 | Fetch or cache load failed |

---

## Concepts: folders, labels, and flags

### Folders (IMAP)

IMAP organises messages into a **server-side folder hierarchy** (e.g. `INBOX`,
`INBOX/Work`, `Sent`, `Trash`).  Each message lives in exactly one folder.
Folders are created with `create-folder` and removed with `delete-folder`.

### Labels (Gmail)

Gmail has **no folders** in the IMAP sense.  Every message is stored once and
can carry zero or more **labels** (e.g. `INBOX`, `Work`, `Invoices`).  Labels
are created with `create-label` and removed with `delete-label`.  The label
ID (needed for `delete-label`) is obtained from `list-labels`.

In the label browser, deleting a label is a row of the `-` menu; it asks
(No is the default), deletes by the label's ID, and shows "Could not delete the
label X." on the status line when the server refuses (EMAIL-161).

### Flags as a fixed label set (IMAP)

IMAP defines a small, **server-defined** set of message flags.  The set
includes RFC 3501 system flags and well-known keyword flags (RFC 5788):

| IMAP flag      | Meaning                                | CLI / TUI              | Status col |
|----------------|----------------------------------------|------------------------|-----------|
| `\Seen`        | Message has been read                  | `mark-read` / `mark-unread` | pos 1: `N`/`-` |
| `\Flagged`     | Starred / important                    | `mark-starred` / `remove-starred` | pos 2: `★`/`-` |
| `\Answered`    | A reply has been sent for this message | (automatic, set by MUA) | pos 5: `R` |
| `$Forwarded`   | Message was forwarded                  | (automatic, set by MUA) | pos 5: `F` |
| `$Done`        | Processed / archived                   | 'd' in TUI              | pos 3: `D` |
| `$Junk`        | Spam / junk mail                       | `mark-junk` / TUI 'j'  | pos 1: `J` |
| `$NotJunk`     | Confirmed as not spam                  | `mark-notjunk`         | (clears `J`) |
| `$Phishing`    | Phishing warning (set by server)       | (automatic)             | pos 1: `P` |

**Status column priority** (position 1): `P` (phishing) > `J` (junk) > `N` (unread) > `-`.
**Position 5** (reply/forward): `R` (answered) > `F` (forwarded) > `-`.

Gmail translates flags to labels: `$Junk` ↔ SPAM label, `\Seen` ↔ removing
UNREAD label, `\Flagged` ↔ STARRED label.

These are not user-extensible folders; they are effectively a fixed label
vocabulary.  The folder browser surfaces them as virtual rows under
"Tags / Flags" alongside Gmail user labels.

---

## `list-folders`

```
email-cli [--batch] list-folders [--tree]
```

**IMAP only.** Lists all IMAP folders available on the server.
Use `list-labels` for Gmail accounts.

### Options

| Option | Default | Description |
|--------|---------|-------------|
| `--tree` | off | Render the folder hierarchy as a Unicode box-drawing tree |

### Behaviour

1. Issue IMAP `LIST "" "*"` on the IMAP connection (libemail-client).
2. Parse each `* LIST (flags) sep mailbox` response line.
3. Decode IMAP Modified UTF-7 folder names (see [imap-protocol.md](imap-protocol.md)).
4. Sort folder names lexicographically.
5. Print flat list (one per line) or tree (see [output-formats.md](output-formats.md)).

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Folders listed (even if list is empty) |
| −1 | IMAP LIST failed or called on a Gmail account |

---

## `list-labels`

```
email-cli [--batch] list-labels
```

**Gmail only.** Lists all Gmail labels with their display name and label ID.
Use `list-folders` for IMAP accounts.

### Behaviour

1. Call Gmail REST API `GET /gmail/v1/users/me/labels`.
2. Print table: `Label` (display name) | `ID` (opaque label ID string).

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Labels listed |
| −1 | API call failed or called on an IMAP account |

---

## `create-folder`

```
email-cli create-folder <name>
```

**IMAP only.** Creates a new IMAP folder on the server.
Use `create-label` for Gmail accounts.

### Arguments

| Argument | Description |
|----------|-------------|
| `<name>` | Folder path / name (e.g. `Work` or `Archive/2025`) |

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Folder created |
| −1 | IMAP CREATE failed or called on a Gmail account |

---

## `delete-folder`

```
email-cli delete-folder <name>
```

**IMAP only.** Deletes an IMAP folder on the server.
System folders (INBOX, Trash, Sent, etc.) cannot be deleted.
Use `delete-label` for Gmail accounts.

### Arguments

| Argument | Description |
|----------|-------------|
| `<name>` | Folder path / name |

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Folder deleted |
| −1 | IMAP DELETE failed or called on a Gmail account |

---

## `create-label`

```
email-cli create-label <name>
```

**Gmail only.** Creates a new Gmail label.
Use `create-folder` for IMAP accounts.

### Arguments

| Argument | Description |
|----------|-------------|
| `<name>` | Display name for the new label |

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Label created |
| −1 | API call failed or called on an IMAP account |

---

## `delete-label`

```
email-cli delete-label <label-id>
```

**Gmail only.** Deletes a Gmail label.
System labels (INBOX, TRASH, SENT, etc.) cannot be deleted.
Use `delete-folder` for IMAP accounts.

### Arguments

| Argument | Description |
|----------|-------------|
| `<label-id>` | Label ID as shown by `list-labels` |

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Label deleted |
| −1 | API call failed or called on an IMAP account |

---

## `move`

```
email-cli [<account>] move <uid> <folder> [--folder <name>]
```

**User story:** As a user I want to move a message to another folder from a
script, as the `m` key does in the TUI.

* **IMAP:** selects the source mailbox (`--folder`, default the account's
  folder), copies the message to `<folder>`, flags it `\Deleted` there and
  expunges; the local manifest entry of the source is removed.
* **Gmail:** adds the label `<folder>` and removes the source label.

Moving a message to the mailbox it is already in is an error. Not available in
`email-cli-ro`.

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Moved |
| −1 | Missing or invalid argument, IMAP / API error |

---

## `mark-junk`

```
email-cli [<account>] mark-junk <uid>
```

**User story:** As a user I want to report a message as junk/spam so that my
mail server and clients know it is unwanted mail.

Mark the message identified by `<uid>` as junk/spam.

* **IMAP:** sets `$Junk` and clears `$NotJunk` on the server.
* **Gmail:** adds the `SPAM` label and removes `INBOX`.

After the operation the status column shows `J` in the TUI list view.

### Arguments

| Argument | Description |
|----------|-------------|
| `<uid>` | Positive integer IMAP UID (as shown in `list` output) |

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Flag set successfully |
| −1 | IMAP / API error |

---

## `mark-notjunk`

```
email-cli [<account>] mark-notjunk <uid>
```

**User story:** As a user I want to mark a message as not-junk (ham) so that
false-positive spam filtering is corrected.

Mark the message identified by `<uid>` as not junk.

* **IMAP:** sets `$NotJunk` and clears `$Junk` on the server.
* **Gmail:** removes the `SPAM` label and adds `INBOX`.

### Arguments

| Argument | Description |
|----------|-------------|
| `<uid>` | Positive integer IMAP UID (as shown in `list` output) |

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Flag set successfully |
| −1 | IMAP / API error |

---

## `trash` and `archive`

```
email-cli [<account>] trash <uid> [--folder <folder>]
email-cli [<account>] archive <uid> [--folder <folder>]
```

**User story:** As a user I want to delete or archive a message from a script
with the result the TUI keys `D` and `a` give.

* `trash` -- **IMAP:** moves the message from `--folder` (default: the
  account's folder) to the trash folder (`TRASH_FOLDER`, default `Trash`).
  **Gmail:** adds the `TRASH` label and removes the others. A message that is
  already in the trash (`--folder` is the trash folder, or `TRASH` on Gmail) is
  **deleted for good**, as `D` does in the TUI.
* `archive` -- **IMAP:** moves the message to the archive folder
  (`ARCHIVE_FOLDER`, default `Archive`). **Gmail:** removes the message's
  labels (`INBOX` included) and marks it read, as `a` does in the TUI. A
  message already in the archive is left alone (exit 0).

Both are refused by `email-cli-ro`. The local cache is updated after the
server accepted the change; with no connection the command fails (exit 1).

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Done (or nothing to do for `archive`) |
| 1 | Missing or bad UID, no connection, IMAP / API error |

---

## `history` and `revert`

```
email-cli [<account>] history [<object>] [--limit N]
email-cli revert <id> [-q]
```

**User story:** As a user I want to see what was changed, by whom and when, and
to take a change back, from a script or a terminal, as the TUI's history page
does.

* `history` -- lists the recorded steps newest first (`ID WHEN WHO OP WHAT`),
  with `[revertable]`, `[compensable]`, `[not revertable]`, `reverted by N` or
  `revert of N` at the end.  Without `<object>` the caller's recent changes (an
  administrator: everyone's); with `<object>` (`mail INBOX/000000000000002a`,
  `rule Name`, `account`, ...) every step of it.  `--limit N` (default 50).
* `revert <id>` -- asks `Continue? [y/N]` (No by default, also at the end of
  input), performs the inverse on the server, prints `Step N reverted.`, and
  records the revert as a new step.  `-q` skips the question.  A refusal
  (`Refused: ...`, on standard error) exits 1.
* `-q`, `--quiet` -- also answers Yes to the confirmation of the irreversible
  operations (`delete-folder`, `delete-label`, `remove-account`, permanent
  `trash`, `reply`, `forward`, `send`), which otherwise ask with No as default.

* `rules revert` -- takes back the last `rules apply` that was not reverted
  (labels, flags, a queued move; a move that ran on the server is moved back or
  reported as not revertible) and prints `Rules apply ID reverted: N message(s)
  restored, M not restorable.`; exit 1 when M > 0 or there is nothing to revert.
  `rules apply` prints the count of changed messages per rule.

### Rules: the overview data, the test on one message and the editing options (EMAIL-312)

* `rules list` -- every rule with `[off]` when it is switched off
  (`enabled = no` in `rules.ini`; such a rule never fires), the number of cached
  messages it matches now (an off rule: what it would match; the same data
  `email-tui`'s overview shows) and when an apply last changed a message by it.
* `rules test KEY|MESSAGE-ID` -- for one cached message (its cache key, with or
  without leading zeros, or its Message-ID): the From, Subject and labels, the
  rules that match it in order with their actions, the switched-off rules that
  would match, and "Changed by an earlier apply": which rule gave which label
  (the apply records the rules in the history step).  Exit 1 and a message when
  no cached message has that key.
* `rules add` and `rules edit` take `--when EXPRESSION` (a whole condition,
  `field:pattern` joined by `and` / `or`, `!` for not, parentheses; not with
  `--if-*`; an invalid expression, or a pattern over 4095 characters, is refused
  with the reason) and `--forward-to ADDRESS`; `rules edit` takes `--enable` and
  `--disable`.
* `rules copy --name N [--new-name X]` -- a copy right under the rule;
  `rules move --name N --to PLACE` -- moves the rule (place 1 is the first; the
  order is the order the rules run in).

`email-cli-ro` refuses both.  Full rules: `operation-history.md`.

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Listed, reverted, or declined (`Not done.`) |
| 1 | No such step, refused, history unreadable, bad arguments |

---

## `reply`

```
email-cli [<account>] reply <uid> [--all] [--body <text>] [--folder <folder>]
```

**User story:** As a user I want to reply to a message from a script with the
result the TUI keys `r` and `R` give.

The composition is the TUI's own (`email_service_reply_quote`,
`email_service_reply_all_cc`): the reply goes to the Reply-To or From address,
the subject is `Re: <subject>` (no second `Re:`), `In-Reply-To` and
`References` carry the original Message-ID, and the text is `--body`, a blank
line, then `On <date>, <from> wrote:` and the original with every line prefixed
`> `. With `--all` the original To and Cc, minus the account's own address,
become the Cc, and every one of them is a recipient of the SMTP envelope. The
message is sent, saved in the Sent folder, and the original is marked answered
in the local manifest. **The answered mark is local until the next sync**, which
overwrites the manifest from the server.

Refused by `email-cli-ro`.

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Sent |
| 1 | Missing or bad UID, message not found, no SMTP, send failed |

---

## `forward`

```
email-cli [<account>] forward <uid> --to <addr> [--cc <addr>] [--body <text>] [--folder <folder>]
```

**User story:** As a user I want to forward a message from a script with the
result the TUI key `F` gives.

Composes the message exactly as the TUI does (one shared function,
`email_service_forward_compose`): subject `Fwd: <original subject>`, and a body
made of the optional `--body` note, a `--- Forwarded message ---` header with
the original From and Date, and the original text. The message is sent to
`--to` (and `--cc`) over SMTP (Gmail: the Gmail API), a copy is saved in the
Sent folder, and the original gets the `$Forwarded` flag (locally and on the
IMAP server). `--folder` names the folder (IMAP) or label (Gmail) the message
is in; default: the account's folder. Refused by `email-cli-ro`.

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Forwarded |
| 1 | Missing UID or `--to`, bad UID, message not found, send failure |

---

## `list-attachments`

```
email-cli list-attachments <uid>
```

Lists all MIME attachments in the message identified by its UID.

### Arguments

| Argument | Description |
|----------|-------------|
| `<uid>` | Positive integer IMAP UID (as shown in `list` output) |

### Behaviour

1. Fetch or load the message from the local store (same resolution as `show`).
2. Parse the MIME structure to enumerate attachment parts
   (content-disposition `attachment` or non-text content types).
3. Print one line per attachment: filename and decoded size.

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Attachments listed (even if none found) |
| −1 | Fetch or parse failed |

---

## `save-attachment`

```
email-cli save-attachment <uid> <filename> [dir]
```

Saves a single attachment from a message to disk.

### Arguments

| Argument | Description |
|----------|-------------|
| `<uid>` | Positive integer IMAP UID |
| `<filename>` | Exact attachment filename (as shown by `list-attachments`) |
| `[dir]` | Destination directory (default: `~/Downloads` if it exists, otherwise `~`) |

### Behaviour

1. Fetch or load the message from the local store.
2. Locate the MIME part whose filename matches `<filename>` exactly.
3. Decode the attachment body (base64 or quoted-printable).
4. Write to `<dir>/<filename>`.  An existing regular file is overwritten; a symlink at that path (or any
   non-regular file) is refused with an error and nothing it points at is touched (EMAIL-375).

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Attachment saved successfully |
| −1 | Message not found, no matching attachment, or write failed |

---

## `send`

```
email-cli send --to <addr> --subject <text> --body <text>
```

Sends a message non-interactively (scriptable / batch mode).

### Options

| Option | Description |
|--------|-------------|
| `--to <addr>` | Recipient email address (required) |
| `--subject <text>` | Subject line (required) |
| `--body <text>` | Message body text (required) |

All three options are mandatory.

### Behaviour

1. Validate that all three required options are present.
2. Determine the sender address: `cfg.smtp_user` if set, otherwise `cfg.user`.
3. Build a complete RFC 2822 message via `compose_build_message()` (adds Date,
   Message-ID, MIME-Version, Content-Type headers; converts LF to CRLF).
4. Send via `smtp_send()` using the account's SMTP configuration.
5. On success, save the sent message to the local Sent folder via
   `email_service_save_sent()`.

### Prerequisites

SMTP settings must be configured before using this command.  Run
`email-cli config smtp` to set up outgoing mail.

### Gmail accounts

For Gmail accounts (`GMAIL_MODE=1`), the send dispatch uses the Gmail REST
API (`gmail_send_message()`) instead of SMTP.  No SMTP configuration is
needed.

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Message sent (and optionally saved to Sent folder) |
| −1 | Missing options, build failure, or SMTP/API error |

---

## `config`

```
email-cli [--account <email>] config <subcommand>
```

View or update configuration settings.

### Global options

| Option | Description |
|--------|-------------|
| `--account <email>` | Select a specific account by email address.  Required when multiple accounts are configured. |

### Subcommands

#### `config show`

Prints the current configuration to stdout.  Passwords are masked as `****`.
A `Settings:` block shows each global setting and where its value comes from
(`shipped`, `drop-in <path>` or `operator (<path>)`).

Output format:

```
email-cli configuration (user@example.com):

  IMAP:
    Host:     imaps://imap.example.com
    User:     user@example.com
    Password: ****
    Folder:   INBOX

  SMTP:
    Host:     smtps://smtp.example.com
    Port:     587
    User:     user@example.com
    Password: ****
```

If SMTP is not configured:

```
  SMTP:
    (not configured — will be derived from IMAP host)
```

For a **Gmail account** none of those fields are used, so none are shown.  A
Gmail account is reached through the Gmail API with an OAuth2 authorization;
it has no password here at all:

```
email-cli configuration (user@gmail.com):

  Account type: Gmail (Gmail API over OAuth2)
    Email:         user@gmail.com
    Password:      none — Gmail accounts do not use one
    Authorization: stored (refresh token)
    OAuth2 client: built into this build
    Default label: INBOX

  A changed Google account password revokes the authorization.
  'email-cli config reauth' renews it.
```

`Authorization` reads `missing — run 'email-cli config reauth'` when no refresh
token is stored.  `OAuth2 client` says whether the client_id comes from this
account's config or from the build.

#### `add-account` for a program

`email-cli add-account --type imap --email ADDR --imap-host HOST[:PORT]
--smtp-host HOST[:PORT] [--user NAME] --password-stdin [--json]` adds an IMAP
account with no wizard and no prompt.  The login is `--user`, else the address;
the account is stored under the login name.  The password is read as for
`config password --password-stdin`; IMAP and SMTP are signed in to before the
account is saved, and a failure saves nothing.  An existing account, a missing
or unknown option, `--type gmail`, a Gmail host and a missing password are
refused with a message.  Without options `add-account` is the wizard.

#### `config password`

Changes nothing but the account's password, then tests it.

A password changed at the provider is the one reconfiguration users actually
need, and `config imap` makes them walk the host, the username and the folder
to reach it.  This prompt asks for the password alone, saves it, and then
connects once to find out whether the server accepts it — because a password
accepted by a prompt is not a password that works.

```
--- Password for user@example.com ---
New password [Enter=keep current]: *********
  → password updated (9 characters)
Password saved.
Checking the connection to imaps://imap.example.com...
Connected: user@example.com accepted by imaps://imap.example.com.
```

An empty field keeps the stored password and still runs the check, since
"does the one I have still work?" is the other half of the same question.

**For a program (EMAIL-382):** `email-cli ADDR config password --password-stdin
[--json]` asks nothing: the new password is the first line of standard input (never
an argument or the environment; never printed, logged or in the `--debug` trace).
IMAP and SMTP are both signed in to with it before anything is saved; on a refusal
the stored password is kept, the exit status is 1 and the message names the step,
host, port and the server's words.  A missing or empty password is refused.  A
Gmail account is refused.  `--json` prints `{"status":"ok","account":...}` or
`{"status":"error","step":...,"error":...}` on standard output.

On a **Gmail account** there is no password to change: access is granted by an
OAuth2 authorization, and changing the Google account password revokes it.
`config password` says so and carries out the renewal, which is what
`config reauth` does.

Exit status is non-zero when the server did not accept the credential.

#### `config reauth`

Renews a **Gmail** account's OAuth2 authorization and stores the new refresh
token, then tests it.

Google revokes refresh tokens that carry Gmail scopes when the account password
changes, so `email-sync` starts failing with *"Gmail refresh token expired"*.
Before this subcommand existed the only way back was to remove the account and
add it again, which also discarded its local store.

The browser flow is the same as the one the first-run wizard uses: a loopback
listener on ports 8089–8099, the authorization URL opened in the default
browser (by the program, not the library), and the redirect carrying the code.

Options for a machine without a browser (EMAIL-113):

- `--no-browser`: only show the URL; the hint names the port, so an SSH
  forward `ssh -L PORT:localhost:PORT <this-host>` run on the machine that has
  the browser carries the redirect back to the listener.
- `--paste`: no listener; the URL is shown, the person opens it anywhere and
  pastes the address the browser ends up on (or just the code) at the prompt.
- `--import-token`: read a refresh token made on another machine from standard
  input (one line).  It is tested against Google first; a refused token leaves
  the stored one untouched.

Details of the flow, and why it is not the device flow: `docs/spec/gmail-api.md`,
section 2.

On an **IMAP account** it refuses and points at `config password`.

#### `config imap`

Runs the interactive IMAP setup wizard for the selected account.  On
success, the updated configuration is saved to
`~/.config/email-cli/accounts/<email>/config.ini`.

A **Gmail host** (`gmail.com`, `googlemail.com`, `google.com`) is refused in
the host field, exactly as the first-run wizard refuses it: Gmail is reached
through the API, never over IMAP.

On a **Gmail account** the subcommand refuses outright and names
`config reauth` and `config show`.  It used to run: it accepted a new
password, wrote `EMAIL_HOST` and `EMAIL_PASS` into the config and reported
*"IMAP configuration saved"*, while `GMAIL_MODE=1` stayed and sync kept using
the API.  Nothing changed and nothing said so.

#### `config smtp`

Runs the interactive SMTP setup wizard for the selected account.  On
success, the SMTP fields are appended/updated in the account's config file.

On a **Gmail account** it refuses: outgoing mail goes through the Gmail API,
not SMTP.

### A refused credential

A server that answers and says no is a different fact from a server that could
not be reached, and it is the one the user can act on.  An IMAP login refusal
names the server, the username, what the server itself said, and the command
that changes the stored password:

```
ERROR: imap.example.com rejected the login for user@example.com.
  The server said: NO [AUTHENTICATIONFAILED] Invalid credentials
  The stored username or password is not accepted.
  Change the stored password with: email-cli config password
```

This is written to stderr directly rather than relying on the logger's
`LOG_ERROR` mirror: what a user is told about their own credential must not
depend on a global toggle.  The log keeps the record at `WARN`, next to the
server's exact answer.

`email-sync` prints the same block before its own `sync: could not retrieve
folder list.` and exits non-zero.

For Gmail the equivalent is the revoked-authorization message in
[gmail-api.md](gmail-api.md) §11.

### Credential fields

A password is never echoed in clear, but it is never answered with silence
either: a blind field leaves the user unable to tell a stored password from a
dropped keystroke.

On a terminal:

* each accepted character is acknowledged with one `*` (one per character, so
  a multi-byte UTF-8 character counts once);
* **Backspace** erases one character, **Ctrl-U** erases the whole field;
* escape sequences (arrow keys, Home, function keys) are discarded instead of
  being taken as password bytes;
* anything typed ahead of the prompt is discarded — those keystrokes were
  echoed in clear by the previous, canonical-mode field and must not silently
  become part of a password;
* **Ctrl-C** cancels the wizard: the terminal mode is restored, nothing is
  saved, and `Cancelled — the configuration was left unchanged.` is printed on
  stderr without the "check the logs" pointer that a real malfunction gets.

When stdin is not a terminal the line is read as-is, with no masking and no
type-ahead handling.

Either way the field then states what it did:

```
IMAP Password [Enter=keep current]: *********
  → password updated (9 characters)
```

```
IMAP Password [Enter=keep current]:
  → password unchanged
```

EOF anywhere in a wizard field is a cancel with the same guarantee: nothing is
written to the config file.

### Multi-account dispatch

When multiple accounts are configured and `--account` is omitted, the
command lists the available accounts on stderr and exits with code 1:

```
Multiple accounts configured. Re-run with --account <email>:
  alice@example.com
  bob@work.example
```

### Exit codes

| Code | Condition |
|------|-----------|
| 0 | Subcommand completed successfully |
| 1 | Unknown subcommand, missing account, or wizard aborted or cancelled |

---

> **Note:** The `sync` command and cron management have moved to the separate
> `email-sync` binary. See [email-sync.md](email-sync.md) for the specification.

---

## Binary-specific defaults

| Binary | `list` default | Interactive pager | Write operations |
|--------|---------------|-------------------|-----------------|
| `email-cli` | UNSEEN only | No (batch) | send, config imap/smtp |
| `email-cli-ro` | UNSEEN only | No (batch) | None |
| `email-tui` | UNSEEN only | Yes (TUI) | All (compose, reply, send, flag) |

---

## First-run setup wizard

When no configuration file exists at `~/.config/email-cli/config.ini`, the
**setup wizard** runs interactively before any command is dispatched.  It prompts
for IMAP host, username, password, and folder, then writes the config file with
mode `0600`.  If the user aborts (EOF / empty host), the program exits with code 1.

---

## Exit codes summary

| Code | Meaning |
|------|---------|
| 0 (`EXIT_SUCCESS`) | Command completed successfully |
| 1 (`EXIT_FAILURE`) | Fatal error, bad argument, or command failed |

The `main` function maps the internal `0` / `−1` return to `EXIT_SUCCESS` /
`EXIT_FAILURE` and prints a trailing `"\nSuccess: Fetch complete.\n"` on success
or `"\nFailed. Check logs in <path>\n"` on failure.

## `--json` on the read commands (EMAIL-122)

Policy: `cli-output-model.md`.  A command prints for a person by default; a
script reads `--json`, which carries the complete record, keeps errors as text
on stderr and exits non-zero on failure.  `email-cli` and `email-cli-ro` offer
it on:

| Command | JSON |
|---------|------|
| `list` | array of messages (see *JSON output* above) |
| `show <uid>` | object: `uid`, `folder`, `from`, `to`, `subject`, `date`, `labels`, `dmarc`, `attachments` (names), `body`.  Refused with `--raw`. |
| `list-folders` | array of `{name, separator, unread, flagged, total}`; `--tree` is ignored (the tree is the names split at `separator`) |
| `list-labels` | array of `{name, id}` |
| `list-attachments <uid>` | array of `{filename, size}` (bytes) |
| `list-accounts` | array of `{account, type, server}` |
| `rules list` (email-cli) | array of `{account, rules: [{name, when, then_add_label[], then_remove_label[], then_move_folder, then_forward_to, enabled, matches, last_change}]}` |

Not offered: `config show` (a human summary of settings that include credential
state; a script reads `config.ini`), the writing commands (`send`, `mark-*`,
`add-label`, `create-*`, `delete-*`), which print a single status line, and
`save-attachment`, which writes a file.

## `--columns` and `--sort` on every table (EMAIL-230)

Policy: `cli-output-model.md`.  One implementation (`libemail/src/core/cli_table.c`)
serves `list`, `list-folders`, `list-labels`, `list-attachments`,
`list-accounts`, `history` and `rules list`, in `email-cli` and `email-cli-ro`.
A command describes its columns (name, header, kind); the module parses the two
options against them.  Both are taken out of the argument list before the
command runs, so they may stand anywhere on the line, as `--columns A,B`,
`--columns=A,B`, `--sort X` or `--sort=X`.

| Command | Columns (the first is the default order) |
|---------|------------------------------------------|
| `list` | `uid`, `date`, `from`, `subject`, `folder`, `status` (alias `sts`), `flags`, `unread`, `flagged`, `attachments` |
| `list-folders` | `name` (alias `folder`), `separator`, `unread`, `flagged`, `total` |
| `list-labels` | `name` (alias `label`), `id` |
| `list-attachments` | `filename`, `size` |
| `list-accounts` | `account`, `type`, `server` |
| `history` | `id`, `when`, `who`, `op`, `object`, `what`, `state` |
| `rules list` | `account`, `nr`, `name`, `when`, `then_add_label`, `then_remove_label`, `then_move_folder`, `then_forward_to`, `enabled`, `matches`, `last_change`, `error` |

* `--columns A,B,C` prints exactly these columns in this order, in every format:
  the table has only these columns and `--json` has only these fields.  Names
  are case-insensitive.  An unknown name is a usage error
  (exit 1, nothing printed on stdout) that lists the valid names.
* `--sort COL[:asc|:desc],...` orders the rows by columns that need not be
  displayed and may differ from the display order; later keys break ties.
  A bad direction is a usage error.  The sort is stable.
* Comparison: a vocabulary column sorts by the order of its vocabulary (a
  priority sorts CRITICAL, HIGH, MEDIUM, LOW); a key such as `PROJ-12` by its
  project, then its number (so `PROJ-2` precedes `PROJ-10`); a number as a
  number; a text of digits only (a UID) as a number; other text without regard
  to case; booleans false before true.
* With `--sort` alone the default view is kept, only reordered.  With
  `--columns` the generic table is printed: a header, a `═` rule under it,
  two-space indent and two spaces between columns, numbers right-aligned.
* `list-folders --sort` reorders the folder tree among siblings, so a child
  stays under its parent; with `--columns` the table is flat.
* `list --sort` loads the headers of every matching message, sorts, then applies
  `--offset` and `--limit`.  It is meant for batch output; the interactive pager
  keeps the manifest order.
* `rules list` with either option prints one flat row per rule (the default
  blocks and nested `--json` are kept without them).
* `history --json` prints the steps as an array of the chosen fields.
* Text that came from a message never acts on the terminal (EMAIL-355): in every
  table cell, in the From column of the batch `list` and in the header of
  `rules test`, each C0 control except TAB, DEL and each C1 control is shown as
  `?` (a line break too).  `--json` escapes the text instead, as before.
* Given to a command that prints no table, either option is a usage error:
  `Error: --columns is only for the commands that print a table; 'X' prints none.`

## Rule validation (EMAIL-314)

A rules file is checked when it is loaded; a rule with a problem keeps its
error (with the line number) and **never fires**, so no mail is touched by it.

* Errors: an unknown key (a typo such as `if-form`), a line without `=`, a
  section that is not `[rule "name"]`, an empty value (`when =`, `if-from =`),
  an empty pattern inside `when` (`from:`, `from:""`), an invalid `when`
  expression, more than 32 `then-add-label` / `then-remove-label` lines, and a
  rule with **no condition**.
* A rule that matches every message needs the explicit `when = all`
  (`rules add --match-all`); `rules add` refuses an empty `--if-*` pattern and
  a missing condition.
* The error is shown by `rules list` (an `ERROR` line, the `error` column and
  JSON field), `rules apply` and the Gmail and IMAP sync (a `[warn]` line on
  stderr) and the TUI rule detail (red line).
* `rules check [--account A]` lists every problem with its line number; exit
  status 1 when there is one.
* Not kept when rules are saved: comments and unknown keys of the file.

## What a rule sees of a message (EMAIL-313)

One builder (`MailMsgCtx`, `mail_msg_ctx_from_raw()`) gives the rules the same
input on the IMAP sync, the Gmail sync and `rules apply`:

* `from:` and `to:` match the whole decoded header **or any one bare address in
  it**: `*@github.com` matches `GitHub <noreply@github.com>`.
* `body:` matches the plain-text body and `age-gt:` / `age-lt:` use the parsed
  `Date` header; `rules apply` reads them from the stored message (when the
  message is not stored, only from and subject are known).
* `label:` sees label **names** on both paths (Gmail `rules apply` translates
  the ids), compared case-insensitively.
* Each fired rule's adds and removes go onto the working labels in rule order,
  so a later rule's `label:` sees the net state; a label a later rule removes is
  not in the net add list.
