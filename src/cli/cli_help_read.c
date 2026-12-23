/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-23 */
/* The help pages of the commands both programs have, written once (EMAIL-380). */
#include <stdio.h>
#include <string.h>
#include "cli_help_read.h"
#include "cli_app.h"

/* A page names the program as @PROG@ (email-cli or email-cli-ro) and the default
 * limit of a list as @LIMIT@; put() writes it with both filled in. */
static void put(const char *prog, const char *text) {
    while (*text) {
        const char *at = strchr(text, '@');
        if (!at) { fputs(text, stdout); return; }
        fwrite(text, 1, (size_t)(at - text), stdout);
        if (strncmp(at, "@PROG@", 6) == 0)       { fputs(prog, stdout); text = at + 6; }
        else if (strncmp(at, "@LIMIT@", 7) == 0) { printf("%d", CLI_BATCH_DEFAULT_LIMIT); text = at + 7; }
        else                                     { fputc('@', stdout); text = at + 1; }
    }
}

void cli_help_list(const char *prog) {
    put(prog,
        "Usage: @PROG@ [<account>] list [options]\n"
        "\n"
        "Lists messages in the configured mailbox.\n"
        "Shows unread (UNSEEN) messages by default; use --all for everything.\n"
        "\n"
        "Options:\n"
        "  --all                    Show all messages (not just unread).\n"
        "                           Unread messages are marked with 'N' and listed first.\n"
        "  --folder <name>          IMAP: use <name> instead of the configured folder.\n"
        "  --label  <id-or-name>    Gmail: filter by label (alias for --folder).\n"
        "  --limit <n>              Show at most <n> messages (default: @LIMIT@).\n"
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
        "  Use '@PROG@ list-labels' to see available labels and their IDs.\n"
        "  Predefined labels: INBOX, SENT, DRAFT, SPAM, TRASH, STARRED, IMPORTANT.\n"
        "\n"
        "Examples (IMAP):\n"
        "  @PROG@ list\n"
        "  @PROG@ list --all\n"
        "  @PROG@ list --all --offset 21\n"
        "  @PROG@ list --folder INBOX.Sent --limit 50\n"
        "  @PROG@ list --folder __unread__ --limit 20\n"
        "  @PROG@ list --all --from @shop.example --since 2024-01-01\n"
        "  @PROG@ list --all --folder __all__ --json\n"
        "  @PROG@ list --folder \"__search__:3:invoice\"   (search message bodies)\n"
        "\n"
        "Examples (Gmail):\n"
        "  @PROG@ list\n"
        "  @PROG@ list --label INBOX\n"
        "  @PROG@ list --label SENT\n"
        "  @PROG@ user@gmail.com list --label Label_42\n"
    );
}

void cli_help_show(const char *prog) {
    put(prog,
        "Usage: @PROG@ show <uid> [--folder <name>] [--raw]\n"
        "\n"
        "--json: print JSON, the complete record, instead of the table.\n"
        "A script reads --json, not the table.  Errors stay text on stderr.\n"
        "\n"
        "Displays the full content of the message identified by <uid>.\n"
        "\n"
        "  <uid>             Numeric IMAP UID shown by '@PROG@ list'\n"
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
        "  @PROG@ show 42\n"
        "  @PROG@ show 42 --folder \"Archive\"\n"
    );
}

void cli_help_folders(const char *prog) {
    put(prog,
        "Usage: @PROG@ list-folders [options]\n"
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
        "  @PROG@ list-folders\n"
        "  @PROG@ list-folders --tree\n"
    );
}

void cli_help_attachments(const char *prog) {
    put(prog,
        "Usage: @PROG@ list-attachments <uid>\n"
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
        "  <uid>   Numeric IMAP UID shown by '@PROG@ list'\n"
        "\n"
        "Examples:\n"
        "  @PROG@ list-attachments 42\n"
    );
}

void cli_help_save_attachment(const char *prog) {
    put(prog,
        "Usage: @PROG@ save-attachment <uid> <filename> [dir]\n"
        "\n"
        "Saves the named attachment from message <uid> to disk.\n"
        "\n"
        "  <uid>       Numeric IMAP UID shown by '@PROG@ list'\n"
        "  <filename>  Exact attachment filename shown by '@PROG@ list-attachments'\n"
        "  [dir]       Destination directory (default: ~/Downloads or ~)\n"
        "\n"
        "Examples:\n"
        "  @PROG@ save-attachment 42 report.pdf\n"
        "  @PROG@ save-attachment 42 report.pdf /tmp\n"
    );
}

void cli_help_list_labels(const char *prog) {
    put(prog,
        "Usage: @PROG@ list-labels\n"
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
        "  @PROG@ list-labels\n"
    );
}

void cli_help_list_accounts(const char *prog) {
    put(prog,
        "Usage: @PROG@ list-accounts\n"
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
        "  @PROG@ list-accounts\n"
    );
}

const CliSharedTopic cli_read_help_topics[] = {
    { "list", cli_help_list },
    { "show", cli_help_show },
    { "list-folders", cli_help_folders },
    { "list-attachments", cli_help_attachments },
    { "save-attachment", cli_help_save_attachment },
    { "list-labels", cli_help_list_labels },
    { "list-accounts", cli_help_list_accounts },
    { NULL, NULL }
};
