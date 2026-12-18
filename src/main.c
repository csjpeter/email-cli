/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-24 */
/* Entry point of email-cli: the batch and interactive command line client. */
#include <stdio.h>
#include <stdlib.h>
#include "cli/cli_app.h"
#include "cli/cli_account.h"
#include "cli/cli_history.h"
#include "cli/cli_read.h"
#include "cli/cli_rules.h"
#include "cli/cli_write.h"
#include "help_gmail.h"

/* ── Help pages ──────────────────────────────────────────────────────── */

static void help_general(void) {
    printf(
        "Usage: email-cli [<account>] <command> [options]\n"
        "\n"
        "Batch-mode email CLI with read and write operations.\n"
        "For the interactive TUI, use email-tui.\n"
        "\n"
        "  <account>  Email address of the account to use (e.g. user@example.com).\n"
        "             Required when multiple accounts are configured.\n"
        "             Alternative: --account <email>.\n"
        "\n"
        "Reading:\n"
        "  list                        List messages in the configured mailbox\n"
        "  show <uid>                  Display the full content of a message\n"
        "  list-folders                List IMAP folders (IMAP only)\n"
        "  list-labels                 List Gmail labels with IDs (Gmail only)\n"
        "  list-attachments <uid>      List attachments in a message\n"
        "  save-attachment <uid>       Save a named attachment to disk\n"
        "\n"
        "Writing:\n"
        "  send                        Send a message non-interactively\n"
        "  reply <uid> [--all]         Reply (to all) to a message\n"
        "  mark-read <uid>             Mark a message as read\n"
        "  mark-unread <uid>           Mark a message as unread\n"
        "  mark-starred <uid>          Star (flag) a message\n"
        "  remove-starred <uid>        Remove star from a message\n"
        "  add-label <uid> <lbl>       Add a Gmail label to a message\n"
        "  remove-label <uid> <lbl>    Remove a Gmail label from a message\n"
        "  create-label <name>         Create a Gmail label (Gmail only)\n"
        "  delete-label <id>           Delete a Gmail label (Gmail only)\n"
        "  create-folder <name>        Create an IMAP folder (IMAP only)\n"
        "  delete-folder <name>        Delete an IMAP folder (IMAP only)\n"
        "  move <uid> <folder>         Move a message to a folder (Gmail: label)\n"
        "  mark-junk <uid>             Mark a message as junk/spam\n"
        "  mark-notjunk <uid>          Mark a message as not-junk (ham)\n"
        "  trash <uid>                 Move a message to the trash\n"
        "  archive <uid>               Archive a message\n"
        "  forward <uid> --to <addr>   Forward a message\n"
        "\n"
        "\n"
        "Finding messages (see 'email-cli help list' for details):\n"
        "  list --from <text>            Filter by sender substring\n"
        "  list --since/--before <date>  Filter by date (YYYY-MM-DD)\n"
        "  list --json                   Machine-readable output\n"
        "  --columns A,B,C / --sort COL[:desc]  On every table command: pick the\n"
        "                                columns, order the rows (also under --json)\n"
        "  list --all-accounts           Every configured account in turn\n"
        "  list --folder __unread__      Virtual folders: __unread__ __flagged__\n"
        "                                __answered__ __forwarded__ __junk__\n"
        "                                __phishing__ __all__\n"
        "  list --folder \"__search__:3:text\"  Search cached mail\n"
        "                                (scope 0=Subject 1=From 2=To 3=Body)\n"
        "  show <uid> --raw              Message source, undecoded\n"
        "Account management:\n"
        "  list-accounts               List all configured accounts\n"
        "  add-account                 Add a new account (runs setup wizard)\n"
        "  remove-account <email>      Remove an account (local data preserved)\n"
        "  config                      View or update configuration (incl. SMTP)\n"
        "  migrate-credentials         Re-encrypt (or decrypt) all stored passwords\n"
        "\n"
        "Rules:\n"
    );
    printf(
        "  rules list                  List sorting rules for the account\n"
        "  rules apply [--dry-run]     Apply rules to locally cached messages\n"
        "  rules test <key>            Which rules match one cached message, and why its labels\n"
        "  rules revert                Take back the last rules apply\n"
        "  rules add --name ...        Add a sorting rule\n"
        "  rules edit --name ...       Change a sorting rule in place\n"
        "  rules copy --name ...       Copy a sorting rule (the copy stands under it)\n"
        "  rules move --name ... --to  Move a sorting rule to a place of the list\n"
        "  rules remove --name ...     Remove a sorting rule by name\n"
        "\n"
        "History:\n"
        "  history [object]            Recorded operations: who, when, old and new value\n"
        "  revert <id>                 Take back a recorded operation\n"
        "\n"
        "Options for every command:\n"
        "  -q, --quiet                 Do not ask before an irreversible operation\n"
        "  --debug                     Write a protocol traffic log\n"
        "\n"
        "Help:\n"
        "  help [command]              Show this help, or detailed help for a command\n"
        "  help gmail                  Step-by-step Gmail OAuth2 setup guide\n"
        "  --help, -h                  Show this help (also: <command> --help)\n"
        "  --version                   Print the version\n"
        "\n"
        "Run 'email-cli help <command>' for more information.\n"
        "For the interactive TUI use email-tui.\n"
        "For background sync and cron management use email-sync.\n"
    );
}

static void help_rules(void) {
    printf(
        "Usage: email-cli [<account>] rules <subcommand> [options]\n"
        "\n"
        "Manage and apply mail sorting rules for an account.\n"
        "\n"
        "Subcommands:\n"
        "  rules list                  List all sorting rules for the account\n"
        "  rules apply [--dry-run]     Apply rules to locally cached messages\n"
        "  rules test <key>            Which rules match one cached message, and why its labels\n"
        "  rules revert                Take back the last rules apply\n"
        "  rules add --name <name>     Add a new sorting rule\n"
        "  rules edit --name <name>    Change a sorting rule in place\n"
        "  rules copy --name <name>    Copy a sorting rule (the copy stands under it)\n"
        "  rules move --name <name> --to <place>\n"
        "                              Move a sorting rule to a place of the list\n"
        "  rules remove --name <name>  Remove a sorting rule by name\n"
        "  rules check                 List every problem of the rules files, with line numbers\n"
        "\n"
        "A rule with an error (unknown key, empty pattern, no condition, invalid when)\n"
        "never fires; a rule that matches every message needs 'when = all'.\n"
        "\n"
        "Rules are stored in:\n"
        "  ~/.config/email-cli/accounts/<account>/rules.ini\n"
        "\n"
        "Options:\n"
        "  --account <email>   Account to operate on (required if multiple configured)\n"
        "  --help, -h          Show help for this command\n"
        "\n"
        "Examples:\n"
        "  email-cli rules list\n"
        "  email-cli rules apply --dry-run\n"
        "  email-cli rules add --name \"GitHub\" --if-from \"*@github.com\" --add-label GitHub\n"
        "  email-cli rules remove --name \"GitHub\"\n"
        "\n"
        "Run 'email-cli help rules <subcommand>' for details on each subcommand.\n"
    );
}

static void help_rules_check(void) {
    printf(
        "Usage: email-cli [<account>] rules check\n"
        "\n"
        "Check the rules file of the account (or of every account) and list every\n"
        "problem with its line number: an unknown key, an empty pattern or value,\n"
        "a rule without a condition, an invalid when expression, too many labels.\n"
        "A rule with a problem is ignored by apply and sync; a rule that matches\n"
        "every message needs 'when = all'.  Exit status 1 when a problem is found.\n"
        "Comments and unknown keys of a rules file are not kept when rules are saved.\n"
    );
}

static void help_rules_list(void) {
    printf(
        "Usage: email-cli [<account>] rules list\n"
        "\n"
        "--json: print JSON, the complete record, instead of the table.\n"
        "A script reads --json, not the table.  Errors stay text on stderr.\n"
        "--columns A,B,C: print only these columns, in this order (also under\n"
        "--json).  --sort COL[:asc|:desc],...: order the rows by any column,\n"
        "shown or not.  Columns: account, nr, name, when, then_add_label,\n"
        "then_remove_label, then_move_folder, then_forward_to, enabled, matches (the\n"
        "cached messages the rule matches), last_change (when an apply last changed\n"
        "something by it), error (either option prints a flat table).\n"
        "\n"
        "List all sorting rules configured for the account.\n"
        "\n"
        "Rules are stored in:\n"
        "  ~/.config/email-cli/accounts/<account>/rules.ini\n"
        "\n"
        "Each rule matches incoming messages by From / Subject / To / Label\n"
        "(glob patterns) and applies label additions, removals, or folder moves.\n"
        "\n"
        "Options:\n"
        "  --account <email>   Account to inspect (required if multiple configured)\n"
        "  --help, -h          Show this help message\n"
        "\n"
        "Examples:\n"
        "  email-cli rules list\n"
        "  email-cli user@example.com rules list\n"
    );
}

static void help_rules_apply(void) {
    printf(
        "Usage: email-cli [<account>] rules apply [--dry-run] [--verbose]\n"
        "\n"
        "Apply mail sorting rules retroactively to all locally cached messages.\n"
        "Does not re-download messages or contact the server.\n"
        "\n"
        "Options:\n"
        "  --dry-run           Print what would change without writing anything\n"
        "  --verbose, -v       Show per-rule output for each matching message\n"
        "  --account <email>   Account to process (required if multiple configured)\n"
        "  --help, -h          Show this help message\n"
        "\n"
        "Examples:\n"
        "  email-cli rules apply\n"
        "  email-cli rules apply --dry-run\n"
        "  email-cli rules apply --verbose\n"
        "  email-cli user@example.com rules apply --dry-run --verbose\n"
    );
}

static void help_rules_revert(void) {
    printf(
        "Usage: email-cli [<account>] rules revert\n"
        "\n"
        "Take back the last 'rules apply' that was not yet reverted: restores the\n"
        "labels and flags of every message it changed and cancels the moves it\n"
        "queued; a move that already ran on the server is moved back, or reported\n"
        "as not revertible.  Prints how many messages were restored.\n"
        "\n"
        "Examples:\n"
        "  email-cli rules apply\n"
        "  email-cli rules revert\n"
    );
}

static void help_rules_test(void) {
    printf(
        "Usage: email-cli [<account>] rules test <key|message-id>\n"
        "\n"
        "Tell which rules match one cached message and what each would do, and\n"
        "which rule gave the labels an earlier 'rules apply' set (\"why this label\").\n"
        "Nothing is changed.  The message is named by its cache key (the UID, with or\n"
        "without leading zeros) or by its Message-ID (<...@...>).\n"
        "\n"
        "Examples:\n"
        "  email-cli rules test 1234\n"
        "  email-cli user@example.com rules test '<abc@example.org>'\n"
    );
}

static void help_rules_copy(void) {
    printf(
        "Usage: email-cli [<account>] rules copy --name <name> [--new-name <name>]\n"
        "\n"
        "Copy a sorting rule; the copy stands right under the original (rules run in\n"
        "the order of the list).  The copy is named \"<name> (copy)\" unless --new-name\n"
        "gives another unused name.\n"
        "\n"
        "Options:\n"
        "  --name <name>       Exact name of the rule to copy (required)\n"
        "  --action <n>        Action group of the rule (default 1)\n"
        "  --account <email>   Account of the rule (required if multiple)\n"
        "  --help, -h          Show this help message\n"
    );
}

static void help_rules_move(void) {
    printf(
        "Usage: email-cli [<account>] rules move --name <name> --to <place>\n"
        "\n"
        "Move a sorting rule to a place of the list (1 is the first).  Rules run in\n"
        "the order of the list; a later rule sees the labels an earlier one added.\n"
        "\n"
        "Options:\n"
        "  --name <name>       Exact name of the rule to move (required)\n"
        "  --to <place>        The new place, from 1 to the number of rules (required)\n"
        "  --action <n>        Action group of the rule (default 1)\n"
        "  --account <email>   Account of the rule (required if multiple)\n"
        "  --help, -h          Show this help message\n"
    );
}

static void help_rules_add(void) {
    printf(
        "Usage: email-cli [<account>] rules add --name <name>\n"
        "         [--if-from <glob>] [--if-subject <glob>]\n"
        "         [--if-to <glob>] [--if-label <glob>] [--when <expression>]\n"
        "         [--add-label <label>]... [--remove-label <label>]...\n"
        "         [--move-folder <folder>] [--forward-to <address>] [--match-all]\n"
        "\n"
        "Add a new mail sorting rule for the account.\n"
        "\n"
        "Conditions (at least one, or --match-all; an empty pattern is refused):\n"
        "  --if-from <glob>      Match sender (glob; the address or the whole header)\n"
        "  --if-subject <glob>   Match message subject (glob pattern)\n"
        "  --if-to <glob>        Match recipient (glob; the address or the whole header)\n"
        "  --if-label <glob>     Match an existing label (glob pattern)\n"
        "  --when <expression>   A whole condition: field:pattern joined by and / or, ! for not,\n"
        "                        e.g. '(from:*@a.org or from:*@b.org) and !label:UNREAD'\n"
        "                        (not with --if-*; a pattern over 4095 characters is refused)\n"
        "  --match-all           The rule matches every message (written as 'when = all')\n"
        "\n"
        "Actions:\n"
        "  --add-label <label>      Add this label to matching messages\n"
        "  --remove-label <label>   Remove this label from matching messages\n"
        "  --move-folder <folder>   Move to folder (IMAP only; ignored on Gmail)\n"
        "  --forward-to <address>   Forward to this address (stored; not yet executed)\n"
        "\n"
        "Options:\n"
        "  --name <name>       Rule name (required, must be unique)\n"
        "  --account <email>   Account to add rule to (required if multiple)\n"
        "  --help, -h          Show this help message\n"
        "\n"
        "Examples:\n"
        "  email-cli rules add --name \"GitHub\" --if-from \"*@github.com\"\n"
        "                      --add-label GitHub --remove-label INBOX\n"
        "  email-cli rules add --name \"Newsletters\" --if-subject \"*newsletter*\"\n"
        "                      --add-label Newsletter\n"
    );
}

static void help_rules_edit(void) {
    printf(
        "Usage: email-cli [<account>] rules edit --name <name>\n"
        "         [--new-name <name>]\n"
        "         [--if-from <glob>] [--if-subject <glob>]\n"
        "         [--if-to <glob>] [--if-label <glob>] [--when <expression>]\n"
        "         [--add-label <label>]... [--remove-label <label>]...\n"
        "         [--move-folder <folder>] [--forward-to <address>] [--enable|--disable]\n"
        "\n"
        "Change the named sorting rule in place; its place in the list is kept.\n"
        "Only what you give is changed:\n"
        "  --new-name <name>        Rename the rule (the new name must be unused)\n"
        "  --if-from, --if-subject, --if-to, --if-label\n"
        "                           Replace the rule's whole condition by the ones given\n"
        "  --when <expression>      Replace the whole condition by this expression\n"
        "  --forward-to <address>   Replace the forward target (\"\" clears it)\n"
        "  --enable, --disable      Switch the rule on or off (a rule that is off never fires)\n"
        "  --add-label <label>      Replace the labels to add (repeatable)\n"
        "  --remove-label <label>   Replace the labels to remove (repeatable)\n"
        "  --move-folder <folder>   Replace the destination folder (\"\" clears it)\n"
        "\n"
        "Options:\n"
        "  --name <name>       Exact name of the rule to edit (required)\n"
        "  --action <n>        Action group of the rule (default 1)\n"
        "  --account <email>   Account of the rule (required if multiple)\n"
        "  --help, -h          Show this help message\n"
        "\n"
        "Examples:\n"
        "  email-cli rules edit --name \"GitHub\" --add-label Code\n"
        "  email-cli rules edit --name \"GitHub\" --new-name \"Git hosting\"\n"
    );
}

static void help_rules_remove(void) {
    printf(
        "Usage: email-cli [<account>] rules remove --name <name>\n"
        "\n"
        "Remove a mail sorting rule by name.\n"
        "\n"
        "Options:\n"
        "  --name <name>       Exact name of the rule to remove (required)\n"
        "  --action <n>        Action group of the rule (default 1)\n"
        "  --account <email>   Account to remove rule from (required if multiple)\n"
        "  --help, -h          Show this help message\n"
        "\n"
        "Examples:\n"
        "  email-cli rules remove --name \"GitHub\"\n"
        "  email-cli user@example.com rules remove --name \"Newsletters\"\n"
    );
}

static void help_list(void) {
    printf(
        "Usage: email-cli [<account>] list [options]\n"
        "\n"
        "Lists messages in the configured mailbox.\n"
        "Shows unread (UNSEEN) messages by default; use --all for everything.\n"
        "\n"
        "Options:\n"
        "  --all                    Show all messages (not just unread).\n"
        "                           Unread messages are marked with 'N' and listed first.\n"
        "  --folder <name>          IMAP: use <name> instead of the configured folder.\n"
        "  --label  <id-or-name>    Gmail: filter by label (alias for --folder).\n"
        "  --limit <n>              Show at most <n> messages (default: %d).\n"
        "  --offset <n>             Start listing from the <n>-th message (1-based).\n"
        "  --from <text>            Only messages whose From contains <text>\n"
        "                           (case-insensitive substring).\n"
        "  --since <YYYY-MM-DD>     Only messages on or after this date.\n"
        "  --before <YYYY-MM-DD>    Only messages strictly before this date.\n"
        "  --all-accounts           List every configured account in turn, each\n"
        "                           under an \"=== <account> ===\" heading.\n"
        "                           Cannot be combined with --json.\n"
        "  --json                   Emit JSON instead of the text table: one\n"
        "                           object per message, fields never truncated.\n"
        "                           stdout stays a single parseable document;\n"
        "                           notices go to stderr.\n"
        "  --columns A,B,C          Print only these columns, in this order (also under\n"
        "                           --json): uid, date, from, subject, folder, status,\n"
        "                           flags, unread, flagged, attachments.\n"
        "  --sort COL[:asc|:desc],...  Order the messages by any column, shown or\n"
        "                           not; with --limit the window is taken after.\n"

        "\n"
        "Virtual folders (pass to --folder; they span every cached folder):\n"
        "  __unread__     Unread messages\n"
        "  __flagged__    Starred / flagged messages\n"
        "  __answered__   Messages that were replied to\n"
        "  __forwarded__  Messages that were forwarded\n"
        "  __junk__       Messages marked as junk / spam\n"
        "  __phishing__   Messages flagged as phishing\n"
        "  __all__        Every cached message, from every folder\n"
        "  IMAP only.  Gmail has the same thing as real labels: use\n"
        "  --folder UNREAD, --folder STARRED, ... ('list-labels' shows them).\n"
        "\n"
        "Content search (pass to --folder):\n"
        "  __search__:<scope>:<query>   scope 0=Subject 1=From 2=To 3=Body\n"
        "  Searches the locally cached messages, so it works offline.  Body\n"
        "  search runs on the decoded text: base64 / quoted-printable parts and\n"
        "  non-UTF-8 charsets are matched too, and HTML mail is searched as\n"
        "  rendered text.  Quote the argument -- it contains colons.\n"
        "\n"
        "Gmail notes:\n"
        "  Use 'email-cli list-labels' to see available labels and their IDs.\n"
        "  Predefined labels: INBOX, SENT, DRAFT, SPAM, TRASH, STARRED, IMPORTANT.\n"
        "\n"
        "Examples (IMAP):\n"
        "  email-cli list\n"
        "  email-cli list --all\n"
        "  email-cli list --all --offset 21\n"
        "  email-cli list --folder INBOX.Sent --limit 50\n"
        "  email-cli list --folder __unread__ --limit 20\n"
        "  email-cli list --all --from @shop.example --since 2024-01-01\n"
        "  email-cli list --all --folder __all__ --json\n"
        "  email-cli list --folder \"__search__:3:invoice\"   (search message bodies)\n"
        "\n"
        "Examples (Gmail):\n"
        "  email-cli list\n"
        "  email-cli list --label INBOX\n"
        "  email-cli list --label SENT\n"
        "  email-cli user@gmail.com list --label Label_42\n",
        CLI_BATCH_DEFAULT_LIMIT
    );
}

static void help_show(void) {
    printf(
        "Usage: email-cli show <uid> [--folder <name>] [--raw]\n"
        "\n"
        "--json: print JSON, the complete record, instead of the table.\n"
        "A script reads --json, not the table.  Errors stay text on stderr.\n"
        "\n"
        "Displays the full content of the message identified by <uid>.\n"
        "\n"
        "  <uid>             Numeric IMAP UID shown by 'email-cli list'\n"
        "  --folder <name>   Folder/label containing the message.\n"
        "                    IMAP UIDs are unique only within a mailbox, so the same UID\n"
        "                    usually means a different message in each folder.  Omitted,\n"
        "                    the folder is resolved from the local store: a UID cached in\n"
        "                    one folder is shown from there; if several hold it the\n"
        "                    configured folder wins and the others are named on stderr;\n"
        "                    if none of them is the configured folder the command fails\n"
        "                    and lists the candidates.  Cross-folder listings print a\n"
        "                    Folder column to pass back here.\n"
        "  --label  <name>   Gmail: alias for --folder.\n"
        "  --raw             Print the message exactly as stored (RFC 2822 source):\n"
        "                    no MIME parsing, no transfer-encoding or charset\n"
        "                    decoding, no HTML rendering.  Use it to inspect the\n"
        "                    real headers when text looks mis-decoded.\n"
        "\n"
        "The message is fetched from the server on first access and stored\n"
        "locally under ~/.local/share/email-cli/accounts/<account>/store/.\n"
        "The exact path of a message is printed by 'show' as the File: line.\n"
        "Subsequent reads are served from the local store.\n"
        "\n"
        "Examples:\n"
        "  email-cli show 42\n"
        "  email-cli show 42 --folder \"Archive\"\n"
    );
}

static void help_folders(void) {
    printf(
        "Usage: email-cli list-folders [options]\n"
        "\n"
        "--json: print JSON, the complete record, instead of the table.\n"
        "A script reads --json, not the table.  Errors stay text on stderr.\n"
        "--columns A,B,C: print only these columns, in this order (also under\n"
        "--json).  --sort COL[:asc|:desc],...: order the rows by any column,\n"
        "shown or not.  Columns: name (alias folder), separator, unread, flagged, total.\n"
        "\n"
        "Lists all IMAP folders on the server. IMAP accounts only.\n"
        "Use 'list-labels' for Gmail accounts.\n"
        "\n"
        "Options:\n"
        "  --tree    Render the folder hierarchy as a tree.\n"
        "\n"
        "Examples:\n"
        "  email-cli list-folders\n"
        "  email-cli list-folders --tree\n"
    );
}

static void help_send(void) {
    printf(
        "Usage: email-cli send --to <addr> --subject <text> --body <text>\n"
        "\n"
        "Sends a message non-interactively (scriptable / batch mode).\n"
        "\n"
        "Options:\n"
        "  --to <addr>       Recipient email address (required)\n"
        "  --subject <text>  Subject line (required)\n"
        "  --body <text>     Message body text (required)\n"
        "  --attach <path>   Attach a file; repeat for several (max 8).\n"
        "                    The MIME type is inferred from the extension.\n"
        "\n"
        "SMTP settings must be configured (run 'email-cli config smtp').\n"
        "\n"
        "Examples:\n"
        "  email-cli send --to friend@example.com --subject \"Hello\" --body \"Hi there!\"\n"
    );
}

static void help_config(void) {
    printf(
        "Usage: email-cli [<account>] config <subcommand>\n"
        "\n"
        "View or update configuration settings.\n"
        "\n"
        "Subcommands:\n"
        "  show      Print current configuration (passwords masked)\n"
        "  password  Change nothing but the password, then test it\n"
        "  reauth    Renew a Gmail account's authorization, then test it\n"
        "              --no-browser    only show the URL (SSH-forward the printed port)\n"
        "              --paste         no listener: paste the redirect address back\n"
        "              --import-token  read a refresh token from stdin (made elsewhere)\n"
        "  imap      Interactively configure IMAP (incoming mail) settings\n"
        "  smtp      Interactively configure SMTP (outgoing mail) settings\n"
        "\n"
        "A password changed at the provider is repaired with 'config password'.\n"
        "A Gmail account has no password here: access is granted by an OAuth2\n"
        "authorization, and changing the Google account password revokes it, so\n"
        "'config reauth' is what puts a Gmail account back to work.  Either\n"
        "subcommand sends you to the right one if you pick the other.\n"
        "\n"
        "SMTP settings are used by email-tui for composing and sending mail.\n"
        "Configuring them here writes to the shared config file.\n"
        "\n"
        "Examples:\n"
        "  email-cli config show\n"
        "  email-cli config password\n"
        "  email-cli config reauth\n"
        "  email-cli config imap\n"
        "  email-cli user@example.com config show\n"
    );
}

static void help_attachments(void) {
    printf(
        "Usage: email-cli list-attachments <uid>\n"
        "\n"
        "--json: print JSON, the complete record, instead of the table.\n"
        "A script reads --json, not the table.  Errors stay text on stderr.\n"
        "--columns A,B,C: print only these columns, in this order (also under\n"
        "--json).  --sort COL[:asc|:desc],...: order the rows by any column,\n"
        "shown or not.  Columns: filename, size.\n"
        "\n"
        "Lists all attachments in the message identified by <uid>.\n"
        "Prints one line per attachment: filename and decoded size.\n"
        "\n"
        "  <uid>   Numeric IMAP UID shown by 'email-cli list'\n"
        "\n"
        "Examples:\n"
        "  email-cli list-attachments 42\n"
    );
}

static void help_save_attachment(void) {
    printf(
        "Usage: email-cli save-attachment <uid> <filename> [dir]\n"
        "\n"
        "Saves the named attachment from message <uid> to disk.\n"
        "\n"
        "  <uid>       Numeric IMAP UID shown by 'email-cli list'\n"
        "  <filename>  Exact attachment filename shown by 'email-cli list-attachments'\n"
        "  [dir]       Destination directory (default: ~/Downloads or ~)\n"
        "\n"
        "Examples:\n"
        "  email-cli save-attachment 42 report.pdf\n"
        "  email-cli save-attachment 42 report.pdf /tmp\n"
    );
}

static void help_mark_read(void) {
    printf(
        "Usage: email-cli mark-read <uid> [--folder <name>]\n"
        "       email-cli mark-unread <uid> [--folder <name>]\n"
        "\n"
        "Mark a message as read (removes the UNSEEN flag) or unread (adds it).\n"
        "\n"
        "  <uid>            Numeric IMAP UID shown by 'email-cli list'\n"
        "  --folder <name>  Folder/label containing the message (default: configured folder)\n"
        "\n"
        "Examples:\n"
        "  email-cli mark-read 42\n"
        "  email-cli mark-unread 42 --folder INBOX\n"
    );
}

static void help_mark_starred(void) {
    printf(
        "Usage: email-cli mark-starred <uid> [--folder <name>]\n"
        "       email-cli remove-starred <uid> [--folder <name>]\n"
        "\n"
        "Star (flag) or un-star a message.\n"
        "\n"
        "  <uid>            Numeric IMAP UID shown by 'email-cli list'\n"
        "  --folder <name>  Folder/label containing the message\n"
        "\n"
        "Examples:\n"
        "  email-cli mark-starred 42\n"
        "  email-cli remove-starred 42\n"
    );
}

static void help_add_label(void) {
    printf(
        "Usage: email-cli add-label <uid> <label>\n"
        "       email-cli remove-label <uid> <label>\n"
        "\n"
        "Add or remove a Gmail label on a message (Gmail only).\n"
        "\n"
        "  <uid>    Numeric message ID shown by 'email-cli list'\n"
        "  <label>  Gmail label ID (e.g. 'Label_12345' or 'STARRED')\n"
        "\n"
        "Examples:\n"
        "  email-cli add-label 1abc23 Work\n"
        "  email-cli remove-label 1abc23 Work\n"
    );
}

static void help_list_labels(void) {
    printf(
        "Usage: email-cli list-labels\n"
        "\n"
        "--json: print JSON, the complete record, instead of the table.\n"
        "A script reads --json, not the table.  Errors stay text on stderr.\n"
        "--columns A,B,C: print only these columns, in this order (also under\n"
        "--json).  --sort COL[:asc|:desc],...: order the rows by any column,\n"
        "shown or not.  Columns: name (alias label), id.\n"
        "\n"
        "List all Gmail labels with their IDs. Gmail accounts only.\n"
        "Use 'list-folders' for IMAP accounts.\n"
        "\n"
        "Examples:\n"
        "  email-cli list-labels\n"
    );
}

static void help_create_label(void) {
    printf(
        "Usage: email-cli create-label <name>\n"
        "\n"
        "Create a new Gmail label. Gmail accounts only.\n"
        "\n"
        "  <name>  Display name for the new label\n"
        "\n"
        "Examples:\n"
        "  email-cli create-label Work\n"
        "  email-cli create-label \"My Projects\"\n"
    );
}

static void help_delete_label(void) {
    printf(
        "Usage: email-cli delete-label <label-id>\n"
        "\n"
        "Delete a Gmail label. Gmail accounts only.\n"
        "System labels (INBOX, TRASH, etc.) cannot be deleted.\n"
        "\n"
        "  <label-id>  Label ID (from list-labels)\n"
        "\n"
        "Examples:\n"
        "  email-cli delete-label Label_12345\n"
    );
}

static void help_create_folder(void) {
    printf(
        "Usage: email-cli create-folder <name>\n"
        "\n"
        "Create a new IMAP folder. IMAP accounts only.\n"
        "\n"
        "  <name>  Folder path / name\n"
        "\n"
        "Examples:\n"
        "  email-cli create-folder Work\n"
        "  email-cli create-folder Archive/2025\n"
    );
}

static void help_delete_folder(void) {
    printf(
        "Usage: email-cli delete-folder <name>\n"
        "\n"
        "Delete an IMAP folder. IMAP accounts only.\n"
        "System folders (INBOX, Trash, etc.) cannot be deleted.\n"
        "\n"
        "  <name>  Folder path / name\n"
        "\n"
        "Examples:\n"
        "  email-cli delete-folder OldWork\n"
    );
}

static void help_history(void) {
    printf(
        "Usage: email-cli [<account>] history [<object>] [--limit N]\n"
        "\n"
        "Show the recorded operations: who changed what, when, from which value to\n"
        "which.  Without <object> the recent changes are listed (yours; an\n"
        "administrator sees everyone's); with <object> every step of that object.\n"
        "\n"
        "  <object>    As the history names it: \"mail INBOX/000000000000002a\",\n"
        "              \"rule Newsletters\", \"account\", \"settings\", \"folder Work\"\n"
        "  --limit N   At most N steps (default 50)\n"
        "  --columns A,B,C  Print only these columns, in this order: id, when, who,\n"
        "              op, object, what, state.  --sort COL[:asc|:desc],... orders\n"
        "              the steps by any column.  --json prints the steps as JSON.\n"
        "\n"
        "Each step ends in [revertable], [compensable], [not revertable], or says\n"
        "that it was reverted or is the revert of another step.\n"
        "Revert a step with: email-cli revert <id>\n"
        "\n"
        "Examples:\n"
        "  email-cli history\n"
        "  email-cli history \"mail INBOX/000000000000002a\"\n"
    );
}

static void help_revert(void) {
    printf(
        "Usage: email-cli revert <id> [-q]\n"
        "\n"
        "Take back the operation recorded as step <id> (see 'history').  The\n"
        "revert is a new step naming the step it reverts; nothing is rewritten, and\n"
        "the revert can itself be reverted.\n"
        "\n"
        "Refused when: the step is not revertable (a sent mail, a permanent delete,\n"
        "a secret); the state has changed since (the reason names what is there\n"
        "now, or is the server's own words); the mail is not in the local store; or\n"
        "the step is another user's and you are not an administrator.\n"
        "\n"
        "  -q, --quiet   Do not ask for confirmation\n"
        "\n"
        "Examples:\n"
        "  email-cli revert 12\n"
    );
}

static void help_move(void) {
    printf(
        "Usage: email-cli move <uid> <folder> [--folder <name>]\n"
        "\n"
        "Move a message to another folder.\n"
        "IMAP: copies it to <folder> and removes it from the source mailbox.\n"
        "Gmail: adds the label <folder> and removes the source label.\n"
        "\n"
        "  <uid>             UID of the message (decimal or 16-char hex)\n"
        "  <folder>          Destination folder (Gmail: label ID)\n"
        "  --folder <name>   Source mailbox (default: the account's folder)\n"
        "\n"
        "Examples:\n"
        "  email-cli move 12345 Archive\n"
        "  email-cli move 12345 Archive --folder INBOX\n"
    );
}

static void help_mark_junk(void) {
    printf(
        "Usage: email-cli mark-junk <uid>\n"
        "\n"
        "Mark a message as junk/spam.\n"
        "IMAP: sets $Junk and clears $NotJunk.\n"
        "Gmail: adds SPAM label and removes INBOX.\n"
        "\n"
        "  <uid>  UID of the message (decimal or 16-char hex)\n"
        "\n"
        "Examples:\n"
        "  email-cli mark-junk 12345\n"
    );
}

static void help_trash(void) {
    printf(
        "Usage: email-cli trash <uid> [--folder <folder>]\n"
        "       email-cli archive <uid> [--folder <folder>]\n"
        "\n"
        "trash: move a message to the trash (the TUI's 'D').\n"
        "  IMAP:  moves it to the trash folder (TRASH_FOLDER, default Trash).\n"
        "  Gmail: adds the TRASH label and removes the others.\n"
        "  A message that is already in the trash is deleted for good.\n"
        "\n"
        "archive: take a message out of the inbox (the TUI's 'a').\n"
        "  IMAP:  moves it to the archive folder (ARCHIVE_FOLDER, default Archive).\n"
        "  Gmail: removes its labels (INBOX included) and marks it read.\n"
        "\n"
        "  <uid>                Message UID (decimal or 16-char hex)\n"
        "  --folder <folder>    Folder (IMAP) or label (Gmail) the message is in;\n"
        "                       default: the account's folder\n"
        "\n"
        "Examples:\n"
        "  email-cli trash 12345\n"
        "  email-cli archive 12345 --folder INBOX\n"
    );
}

static void help_reply(void) {
    printf(
        "Usage: email-cli reply <uid> [--all] [--body <text>] [--folder <folder>]\n"
        "\n"
        "Reply to a message without interaction (the TUI's 'r' and 'R').\n"
        "The reply goes to the Reply-To or From address with the subject\n"
        "'Re: ...', In-Reply-To and References set, and the original quoted\n"
        "under your text. It is saved in Sent and the original is marked\n"
        "answered; that mark is local until the next sync.\n"
        "\n"
        "  <uid>                Message UID (decimal or 16-char hex)\n"
        "  --all                Reply to all: the original To and Cc (minus\n"
        "                       your own address) become the Cc\n"
        "  --body <text>        Your reply text (default: only the quote)\n"
        "  --folder <folder>    Folder (IMAP) or label (Gmail) the message is in;\n"
        "                       default: the account's folder\n"
        "\n"
        "Examples:\n"
        "  email-cli reply 12345 --body \"Thanks, done.\"\n"
        "  email-cli reply 12345 --all --body \"Agreed.\"\n"
    );
}

static void help_forward(void) {
    printf(
        "Usage: email-cli forward <uid> --to <addr> [--cc <addr>] [--body <text>]\n"
        "                         [--folder <folder>]\n"
        "\n"
        "Forwards a message (the TUI's 'F'): sends \"Fwd: <subject>\" with the\n"
        "original From, Date and text included, saves a copy in the Sent folder\n"
        "and flags the original $Forwarded.\n"
        "\n"
        "  <uid>              Message UID (decimal or 16-char hex)\n"
        "  --to <addr>        Recipient(s), comma separated (required)\n"
        "  --cc <addr>        Cc recipient(s)\n"
        "  --body <text>      A note placed above the forwarded message\n"
        "  --folder <folder>  Folder (IMAP) or label (Gmail) the message is in;\n"
        "                     default: the account's folder\n"
        "\n"
        "SMTP settings must be configured (run 'email-cli config smtp').\n"
        "\n"
        "Examples:\n"
        "  email-cli forward 12345 --to friend@example.org\n"
        "  email-cli forward 12345 --to a@example.org --body \"FYI\" --folder INBOX\n"
    );
}

static void help_mark_notjunk(void) {
    printf(
        "Usage: email-cli mark-notjunk <uid>\n"
        "\n"
        "Mark a message as not-junk (ham).\n"
        "IMAP: sets $NotJunk and clears $Junk.\n"
        "Gmail: removes SPAM label and adds INBOX.\n"
        "\n"
        "  <uid>  UID of the message (decimal or 16-char hex)\n"
        "\n"
        "Examples:\n"
        "  email-cli mark-notjunk 12345\n"
    );
}

static void help_list_accounts(void) {
    printf(
        "Usage: email-cli list-accounts\n"
        "\n"
        "--json: print JSON, the complete record, instead of the table.\n"
        "A script reads --json, not the table.  Errors stay text on stderr.\n"
        "--columns A,B,C: print only these columns, in this order (also under\n"
        "--json).  --sort COL[:asc|:desc],...: order the rows by any column,\n"
        "shown or not.  Columns: account, type, server.\n"
        "\n"
        "List all configured accounts with their type and server.\n"
        "\n"
        "Examples:\n"
        "  email-cli list-accounts\n"
    );
}

static void help_add_account(void) {
    printf(
        "Usage: email-cli add-account\n"
        "\n"
        "Run the interactive setup wizard to add a new account.\n"
        "Supports both IMAP and Gmail (OAuth2) accounts.\n"
        "\n"
        "Examples:\n"
        "  email-cli add-account\n"
    );
}

static void help_remove_account(void) {
    printf(
        "Usage: email-cli remove-account <email>\n"
        "\n"
        "Remove a configured account by email address.\n"
        "Local messages are NOT deleted — they are preserved on disk.\n"
        "\n"
        "  <email>  Account email address shown by 'email-cli list-accounts'\n"
        "\n"
        "Examples:\n"
        "  email-cli remove-account user@example.com\n"
    );
}

static void help_migrate_credentials(void) {
    printf(
        "Usage: email-cli migrate-credentials\n"
        "\n"
        "Re-encrypt (or decrypt) the stored passwords of all accounts so that\n"
        "they match the current credential obfuscation setting.\n"
        "\n"
        "  obfuscation on   Stored passwords are written with the enc: prefix.\n"
        "  obfuscation off  Stored passwords are written as plaintext.\n"
        "\n"
        "The command takes no arguments and acts on every configured account.\n"
        "\n"
        "Examples:\n"
        "  email-cli migrate-credentials\n"
    );
}

static void help_help(void) {
    printf(
        "Usage: email-cli help [<command>]\n"
        "\n"
        "Show the general help, or the detailed help page of one command.\n"
        "'email-cli <command> --help' shows the same page as 'email-cli help <command>'.\n"
        "\n"
        "  <command>  A command word, e.g. list, send or rules apply\n"
        "\n"
        "Examples:\n"
        "  email-cli help\n"
        "  email-cli help list\n"
        "  email-cli help rules apply\n"
    );
}

/* ── Helpers ─────────────────────────────────────────────────────────── */

static const CliHelpTopic help_topics[] = {
    { "list",                help_list },
    { "show",                help_show },
    { "list-folders",        help_folders },
    { "list-attachments",    help_attachments },
    { "save-attachment",     help_save_attachment },
    { "send",                help_send },
    { "config",              help_config },
    { "gmail",               help_gmail },
    { "mark-read",           help_mark_read },
    { "mark-unread",         help_mark_read },
    { "mark-starred",        help_mark_starred },
    { "remove-starred",      help_mark_starred },
    { "add-label",           help_add_label },
    { "remove-label",        help_add_label },
    { "list-labels",         help_list_labels },
    { "create-label",        help_create_label },
    { "delete-label",        help_delete_label },
    { "create-folder",       help_create_folder },
    { "delete-folder",       help_delete_folder },
    { "move",                help_move },
    { "mark-junk",           help_mark_junk },
    { "trash",               help_trash },
    { "archive",             help_trash },
    { "reply",               help_reply },
    { "forward",             help_forward },
    { "mark-notjunk",        help_mark_notjunk },
    { "list-accounts",       help_list_accounts },
    { "add-account",         help_add_account },
    { "remove-account",      help_remove_account },
    { "rules",               help_rules },
    { "history",             help_history },
    { "revert",              help_revert },
    { "migrate-credentials", help_migrate_credentials },
    { "help",                help_help },
    { NULL, NULL }
};

static const CliHelpTopic rules_help_topics[] = {
    { "apply",  help_rules_apply },
    { "add",    help_rules_add },
    { "edit",   help_rules_edit },
    { "remove", help_rules_remove },
    { "revert", help_rules_revert },
    { "test",   help_rules_test },
    { "copy",   help_rules_copy },
    { "move",   help_rules_move },
    { "list",   help_rules_list },
    { "check",  help_rules_check },
    { NULL, NULL }
};

/* Every command: what reads is shared with email-cli-ro, the rest writes. */
static const CliCommandTable command_tables[] = {
    cli_read_commands, cli_write_commands, cli_account_commands,
    cli_history_commands, cli_rules_commands, NULL
};

/* ── Entry point ─────────────────────────────────────────────────────── */

#ifndef EMAIL_CLI_VERSION
#define EMAIL_CLI_VERSION "unknown"
#endif

int main(int argc, char *argv[]) {
    static const CliProgram program = {
        .name = "email-cli", .version = EMAIL_CLI_VERSION,
        .general_help = help_general, .first_account = cli_first_account_wizard,
        .topics = help_topics,
        .rules_topics = rules_help_topics, .tables = command_tables
    };
    return cli_app_run(&program, argc, argv);
}
