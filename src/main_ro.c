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
#include "cli/cli_refused.h"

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
    { "help",             help_help },
    { NULL, NULL }
};

/* Only the commands that read; no table of a writing command is linked in. */
static const CliCommandTable command_tables[] = { cli_read_commands, NULL };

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
        .tables = command_tables, .blocked = cli_refused_commands
    };
    return cli_app_run(&program, argc, argv);
}
