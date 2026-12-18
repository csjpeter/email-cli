/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-24 */
/* Entry point of email-cli-ro: the read-only, non-interactive client. */
/**
 * @file main_ro.c
 * @brief Entry point for email-cli-ro — read-only, non-interactive CLI.
 *
 * email-cli-ro is a strict subset of email-cli:
 *   - All output is batch/non-interactive (no TUI, no pager prompts).
 *   - No write operations (no SMTP, no IMAP flag changes, no cron writes).
 *   - No setup wizard — configuration must already exist.
 *   - Safe to give to AI agents: there is no code path that sends email.
 *
 * Supported commands: list, show, folders, attachments, save-attachment, help.
 */

#include <stdio.h>
#include <stdlib.h>
#include "cli/cli_app.h"
#include "cli/cli_read.h"

/* ── Help pages ──────────────────────────────────────────────────────── */

static void help_general(void) {
    printf(
        "Usage: email-cli-ro [<account>] <command> [options]\n"
        "\n"
        "Read-only email CLI. All output is non-interactive (batch mode).\n"
        "Safe for use by AI agents: no send or write operations are available.\n"
        "\n"
        "  <account>  Email address of the account to use (e.g. user@example.com).\n"
        "             Required when multiple accounts are configured.\n"
        "             Alternative: --account <email>.\n"
        "\n"
        "Reading:\n"
        "  list                       List messages in the configured mailbox\n"
        "  show <uid>                 Display the full content of a message\n"
        "  list-folders               List available IMAP folders / Gmail labels\n"
        "  list-labels                List all labels (Gmail) or folders (IMAP)\n"
        "  list-attachments <uid>     List attachments in a message\n"
        "  save-attachment <uid> <filename> [dir]\n"
        "                             Save an attachment to disk\n"
        "\n"
        "\n"
        "Finding messages (see 'email-cli-ro help list' for details):\n"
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
        "  list-accounts              List all configured accounts\n"
        "\n"
        "Help:\n"
        "  help [command]             Show this help, or detailed help for a command\n"
        "  --debug                    Write a protocol traffic log\n"
        "  --help, -h                 Show this help (also: <command> --help)\n"
        "  --version                  Print the version\n"
        "\n"
        "Run 'email-cli-ro help <command>' for more information.\n"
        "For write operations (send, mark-read, add-label, etc.) use 'email-cli'.\n"
    );
}

static void help_list(void) {
    printf(
        "Usage: email-cli-ro [<account>] list [options]\n"
        "\n"
        "Lists messages in the configured mailbox.\n"
        "Shows unread (UNSEEN) messages by default; use --all for everything.\n"
        "\n"
        "Options:\n"
        "  --all                    Show all messages (not just unread).\n"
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
        "  Use 'email-cli-ro list-labels' to see available labels and their IDs.\n"
        "  Predefined labels: INBOX, SENT, DRAFT, SPAM, TRASH, STARRED, IMPORTANT.\n"
        "\n"
        "Examples (IMAP):\n"
        "  email-cli-ro list\n"
        "  email-cli-ro list --folder INBOX.Sent --limit 50\n"
        "  email-cli-ro list --folder __unread__ --limit 20\n"
        "  email-cli-ro list --all --from @shop.example --since 2024-01-01\n"
        "  email-cli-ro list --all --folder __all__ --json\n"
        "  email-cli-ro list --folder \"__search__:3:invoice\"   (search message bodies)\n"
        "\n"
        "Examples (Gmail):\n"
        "  email-cli-ro list\n"
        "  email-cli-ro list --label INBOX\n"
        "  email-cli-ro list --label SENT\n"
        "  email-cli-ro user@gmail.com list --label Label_42\n",
        CLI_BATCH_DEFAULT_LIMIT
    );
}

static void help_show(void) {
    printf(
        "Usage: email-cli-ro show <uid> [--folder <name>] [--raw]\n"
        "\n"
        "--json: print JSON, the complete record, instead of the table.\n"
        "A script reads --json, not the table.  Errors stay text on stderr.\n"
        "\n"
        "Displays the full content of the message identified by <uid>.\n"
        "\n"
        "  <uid>             Numeric IMAP UID shown by 'email-cli-ro list'\n"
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
    );
}

static void help_folders(void) {
    printf(
        "Usage: email-cli-ro list-folders [options]\n"
        "\n"
        "--json: print JSON, the complete record, instead of the table.\n"
        "A script reads --json, not the table.  Errors stay text on stderr.\n"
        "--columns A,B,C: print only these columns, in this order (also under\n"
        "--json).  --sort COL[:asc|:desc],...: order the rows by any column,\n"
        "shown or not.  Columns: name (alias folder), separator, unread, flagged, total.\n"
        "\n"
        "Lists all available IMAP folders on the server.\n"
        "\n"
        "Options:\n"
        "  --tree    Render the folder hierarchy as a tree.\n"
        "\n"
        "Examples:\n"
        "  email-cli-ro list-folders\n"
        "  email-cli-ro list-folders --tree\n"
    );
}

static void help_attachments(void) {
    printf(
        "Usage: email-cli-ro list-attachments <uid>\n"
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
        "  <uid>   Numeric IMAP UID shown by 'email-cli-ro list'\n"
        "\n"
        "Examples:\n"
        "  email-cli-ro list-attachments 42\n"
    );
}

static void help_save_attachment(void) {
    printf(
        "Usage: email-cli-ro save-attachment <uid> <filename> [dir]\n"
        "\n"
        "Saves the named attachment from message <uid> to disk.\n"
        "\n"
        "  <uid>       Numeric IMAP UID shown by 'email-cli-ro list'\n"
        "  <filename>  Exact attachment filename shown by 'email-cli-ro list-attachments'\n"
        "  [dir]       Destination directory (default: ~/Downloads or ~)\n"
        "\n"
        "Examples:\n"
        "  email-cli-ro save-attachment 42 report.pdf\n"
        "  email-cli-ro save-attachment 42 report.pdf /tmp\n"
    );
}

static void help_list_labels(void) {
    printf(
        "Usage: email-cli-ro list-labels\n"
        "\n"
        "--json: print JSON, the complete record, instead of the table.\n"
        "A script reads --json, not the table.  Errors stay text on stderr.\n"
        "--columns A,B,C: print only these columns, in this order (also under\n"
        "--json).  --sort COL[:asc|:desc],...: order the rows by any column,\n"
        "shown or not.  Columns: name (alias label), id.\n"
        "\n"
        "List all available labels (Gmail) or folders (IMAP).\n"
        "For Gmail, shows both the display name and the label ID.\n"
        "\n"
        "Examples:\n"
        "  email-cli-ro list-labels\n"
    );
}

static void help_list_accounts(void) {
    printf(
        "Usage: email-cli-ro list-accounts\n"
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
        "  email-cli-ro list-accounts\n"
    );
}

static void help_help(void) {
    printf(
        "Usage: email-cli-ro help [<command>]\n"
        "\n"
        "Show the general help, or the detailed help page of one command.\n"
        "'email-cli-ro <command> --help' shows the same page as 'email-cli-ro help <command>'.\n"
        "\n"
        "  <command>  A command word, e.g. list, show or list-folders\n"
        "\n"
        "Examples:\n"
        "  email-cli-ro help\n"
        "  email-cli-ro help list\n"
    );
}

/* ── Helpers ─────────────────────────────────────────────────────────── */

static const CliHelpTopic help_topics[] = {
    { "list",             help_list },
    { "show",             help_show },
    { "list-folders",     help_folders },
    { "list-attachments", help_attachments },
    { "save-attachment",  help_save_attachment },
    { "list-labels",      help_list_labels },
    { "list-accounts",    help_list_accounts },
    { "help",             help_help },
    { NULL, NULL }
};

/* Only the commands that read; no table of a writing command is linked in. */
static const CliCommandTable command_tables[] = { cli_read_commands, NULL };

/* The write commands of email-cli, refused by name. */
static const char *const write_commands[] = {
    "mark-read", "mark-unread", "mark-starred", "remove-starred",
    "add-label", "remove-label", "create-label", "delete-label",
    "create-folder", "delete-folder",
    "mark-junk", "mark-notjunk", "trash", "archive", "move", "reply", "forward",
    "add-account", "remove-account", NULL
};

/* This program has no setup wizard: the configuration must exist. */
static Config *no_account(void) {
    fprintf(stderr,
            "Error: No configuration found.\n"
            "Run 'email-cli' once to complete the setup wizard.\n");
    return NULL;
}

/* ── Entry point ─────────────────────────────────────────────────────── */

#ifndef EMAIL_CLI_VERSION
#define EMAIL_CLI_VERSION "unknown"
#endif

int main(int argc, char *argv[]) {
    static const CliProgram program = {
        .name = "email-cli-ro", .version = EMAIL_CLI_VERSION, .read_only = 1,
        .general_help = help_general, .first_account = no_account,
        .topics = help_topics,
        .tables = command_tables, .blocked = write_commands
    };
    return cli_app_run(&program, argc, argv);
}
