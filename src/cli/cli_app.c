/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The command line of email-cli and email-cli-ro: command, account, help, run. */
#include "cli_app.h"
#include "cli_help_read.h"
#include "cli_table.h"
#include "email_service.h"
#include "fs_util.h"
#include "local_store.h"
#include "logger.h"
#include "mail_account.h"
#include "platform/path.h"
#include "platform/terminal.h"
#include "raii.h"
#include <ctype.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void cli_unknown_option(const CliContext *c, const char *cmd, const char *opt) {
    fprintf(stderr, "Unknown option '%s' for '%s'.\n", opt, cmd);
    fprintf(stderr, "Run '%s help %s' for usage.\n", c->program->name, cmd);
}

/* "y" or "yes" in any case goes on; everything else, and no input, does not. */
static int answered_yes(void) {
    fflush(stdout);
    char line[64];
    terminal_idle_mark(STDIN_FILENO);
    if (!fgets(line, sizeof(line), stdin)) {
        printf("\n");
        return 0;
    }
    for (char *p = line; *p; p++) *p = (char)tolower((unsigned char)*p);
    line[strcspn(line, "\n")] = '\0';
    return strcmp(line, "y") == 0 || strcmp(line, "yes") == 0;
}

int cli_confirm(const CliContext *c, const char *what) {
    if (c->quiet) return 1;
    printf("%s\nThis cannot be undone and is not revertable. Continue? [y/N] ", what);
    return answered_yes();
}

int cli_confirm_revert(const CliContext *c, const char *what) {
    if (c->quiet) return 1;
    printf("%s\nContinue? [y/N] ", what);
    return answered_yes();
}

int cli_declined(void) {
    printf("Not done.\n");
    return CLI_REPORTED;
}

static int parse_uid(const char *s, CliUid *out) {
    if (!s || !*s) return -1;
    /* Accept 16-character hex strings directly (Gmail message IDs shown by list). */
    if (strlen(s) == 16) {
        int all_hex = 1;
        for (int i = 0; i < 16; i++) {
            if (!isxdigit((unsigned char)s[i])) { all_hex = 0; break; }
        }
        if (all_hex) {
            snprintf(out->text, sizeof(out->text), "%s", s);
            return 0;
        }
    }
    /* Accept positive decimal integers (IMAP UIDs). */
    char *end;
    unsigned long v = strtoul(s, &end, 10);
    if (*end != '\0' || v == 0 || v > 4294967295UL) return -1;
    snprintf(out->text, sizeof(out->text), "%016lu", v);
    return 0;
}

int cli_uid(const CliContext *c, const char *s, CliUid *out) {
    if (parse_uid(s, out) == 0) return 0;
    if (c->program->read_only)
        fprintf(stderr, "Error: UID must be a positive integer (got '%s').\n", s);
    else
        fprintf(stderr, "Error: invalid UID '%s' (expected decimal integer or 16-char hex).\n", s);
    return -1;
}

static const CliHelpTopic *find_topic(const CliHelpTopic *t, const char *name) {
    for (; t && t->name; t++)
        if (strcmp(t->name, name) == 0) return t;
    return NULL;
}

static const CliSharedTopic *find_shared(const char *name) {
    for (const CliSharedTopic *t = cli_read_help_topics; t->name; t++)
        if (strcmp(t->name, name) == 0) return t;
    return NULL;
}

/* Show the page of a command: the program's own table, then the shared one.
 * @return 1 when there is one. */
static int show_command_page(const CliContext *c, const char *name) {
    const CliHelpTopic *t = find_topic(c->program->topics, name);
    if (t) { t->show(); return 1; }
    const CliSharedTopic *st = find_shared(name);
    if (st) { st->show(c->program->name); return 1; }
    return 0;
}

void cli_help(const CliContext *c, const char *name) {
    if (!show_command_page(c, name)) c->program->general_help();
}

void cli_rules_help(const CliContext *c, const char *name) {
    const CliHelpTopic *t = find_topic(c->program->rules_topics, name);
    if (t) t->show();
}

/* -q / --quiet is taken out of argv so that no command has to know it; the
 * read-only program has nothing to confirm and does not take it. */
static void take_quiet(CliContext *c) {
    if (c->program->read_only) return;
    int w = 1;
    for (int r = 1; r < c->argc; r++) {
        if (strcmp(c->argv[r], "-q") == 0 || strcmp(c->argv[r], "--quiet") == 0) {
            c->quiet = 1;
            continue;
        }
        c->argv[w++] = c->argv[r];
    }
    c->argc = w;
    c->argv[w] = NULL;
}

static const CliCommand *find_command(const CliProgram *p, const char *name) {
    for (const CliCommandTable *t = p->tables; *t; t++)
        for (const CliCommand *cmd = *t; cmd->name; cmd++)
            if (strcmp(cmd->name, name) == 0) return cmd;
    return NULL;
}

/* The --account flag anywhere, else a first positional word with an '@'. */
static void find_account(CliContext *c) {
    c->account_arg_idx = -1;
    for (int i = 1; i < c->argc; i++)
        if (strcmp(c->argv[i], "--account") == 0 && i + 1 < c->argc)
            c->account_arg = c->argv[++i];
    if (c->account_arg) return;
    for (int i = 1; i < c->argc; i++) {
        if (c->argv[i][0] == '-') {
            if (strcmp(c->argv[i], "--account") == 0) i++; /* skip --account pair */
            continue;
        }
        if (strchr(c->argv[i], '@')) {
            c->account_arg = c->argv[i];
            c->account_arg_idx = i;
        }
        return; /* stop after the first non-flag argument */
    }
}

/* The command is the first non-flag, non-account argument. */
static void find_command_word(CliContext *c) {
    for (int i = 1; i < c->argc; i++) {
        if (strcmp(c->argv[i], "--batch") == 0) continue;
        if (strcmp(c->argv[i], "--help") == 0) continue;
        if (strcmp(c->argv[i], "--account") == 0) { i++; continue; }
        if (i == c->account_arg_idx) continue;
        c->cmd = c->argv[i];
        c->cmd_idx = i;
        return;
    }
}

/* --help anywhere in the arguments: "help <cmd>". */
static int help_flag(const CliContext *c) {
    for (int i = 1; i < c->argc; i++) {
        if (strcmp(c->argv[i], "--account") == 0) { i++; continue; }
        if (i == c->account_arg_idx) continue;
        if (strcmp(c->argv[i], "--help") != 0) continue;
        if (c->cmd) cli_help(c, c->cmd);
        else c->program->general_help();
        return 1;
    }
    return 0;
}

/* `help [<topic> [<word>]]`; returns the exit status. */
static int help_command(const CliContext *c) {
    const char *topic = NULL, *second = NULL;
    for (int i = c->cmd_idx + 1; i < c->argc && !second; i++) {
        if (strcmp(c->argv[i], "--batch") == 0) continue;
        if (!topic) topic = c->argv[i];
        else second = c->argv[i];
    }
    if (!topic) {
        c->program->general_help();
        return EXIT_SUCCESS;
    }
    const CliHelpTopic *t = NULL;
    if (second && strcmp(topic, "rules") == 0)
        t = find_topic(c->program->rules_topics, second);
    if (t) {
        t->show();
        return EXIT_SUCCESS;
    }
    if (show_command_page(c, topic)) return EXIT_SUCCESS;
    fprintf(stderr, "Unknown command '%s'.\n", topic);
    fprintf(stderr, "Run '%s help' for available commands.\n", c->program->name);
    return EXIT_FAILURE;
}

static int start_logger(int debug_trace, const char *log_dir, const char *log_file) {
    if (!debug_trace) {
        logger_stderr_only();        /* no file: errors still reach the user */
        return 0;
    }
    if (fs_mkdir_p(log_dir, 0700) != 0)
        fprintf(stderr, "Warning: Could not create log directory %s\n", log_dir);
    if (logger_init(log_file) != 0)
        fprintf(stderr, "Warning: Logging system failed to initialize.\n");
    emc_log_open(log_file, 1);   /* libemail-client logs into the same file */
    return 0;
}

/* No account was named: the only one, or the first run. */
static Config *only_account(const CliContext *c) {
    int count = 0;
    AccountEntry *list = config_list_accounts(&count);
    if (count == 1) {
        Config *cfg = list[0].cfg;
        list[0].cfg = NULL;
        config_free_account_list(list, count);
        return cfg;
    }
    if (count > 1) {
        fprintf(stderr, "Multiple accounts configured. Specify which to use:\n");
        for (int i = 0; i < count; i++)
            fprintf(stderr, "  %s %s %s\n", c->program->name,
                    list[i].name ? list[i].name : "?", c->cmd);
        fprintf(stderr, "Run '%s list-accounts' for the full list.\n", c->program->name);
        config_free_account_list(list, count);
        return NULL;
    }
    config_free_account_list(list, count);
    return c->program->first_account();
}

static Config *load_account(const CliContext *c) {
    if (!c->account_arg) return only_account(c);
    Config *cfg = config_load_account(c->account_arg);
    if (!cfg)
        fprintf(stderr,
                "Error: Account '%s' not found.\n"
                "Run '%s list-accounts' to list configured accounts.\n",
                c->account_arg, c->program->name);
    return cfg;
}

/* --json and --all-accounts anywhere after the command. */
static void read_switches(CliContext *c, const CliCommand *command) {
    for (int i = c->cmd_idx + 1; i < c->argc; i++)
        if (strcmp(c->argv[i], "--json") == 0) c->json = 1;
    if (c->json && command && (command->flags & CLI_SERVICE_JSON))
        email_service_set_json(1);
}

static int unknown_command(const CliContext *c) {
    for (const char *const *b = c->program->blocked; b && *b; b++) {
        if (strcmp(c->cmd, *b) != 0) continue;
        fprintf(stderr, "Error: '%s' is not available in read-only mode (%s).\n",
                c->cmd, c->program->name);
        fprintf(stderr, "Use 'email-cli' for write operations.\n");
        return CLI_REPORTED;
    }
    fprintf(stderr, "Unknown command '%s'.\n", c->cmd);
    fprintf(stderr, "Run '%s help' for available commands.\n", c->program->name);
    return -1;
}

/* Load the account the command works on, run it and free it. */
static int run_command(CliContext *c, const CliCommand *command) {
    for (int i = 1; i < c->argc; i++)
        if (strcmp(c->argv[i], "--all-accounts") == 0) c->all_accounts = 1;
    int needs_account = !command || !(command->flags & CLI_NO_ACCOUNT);
    if (needs_account && !c->all_accounts) {
        c->cfg = load_account(c);
        if (!c->cfg) return CLI_REPORTED;
    }
    if (c->cfg && local_store_init(c->cfg->host, c->cfg->user) != 0)
        fprintf(stderr, "Warning: cannot open the local store of %s: %s\n",
                c->cfg->user ? c->cfg->user : c->cfg->host, local_store_last_error());
    read_switches(c, command);
    int result = command ? command->run(c) : unknown_command(c);
    config_free(c->cfg);
    c->cfg = NULL;
    return result;
}

/* The exit status of a command's result, with the pointer to the trace. */
static int exit_status(int result, int debug_trace, const char *log_file) {
    if (result >= 0) return EXIT_SUCCESS;
    if (result == CLI_REPORTED) return EXIT_FAILURE;
    if (debug_trace)
        fprintf(stderr, "\nFailed. Check logs in %s\n", log_file);
    else
        fprintf(stderr, "\nFailed. Run again with --debug to write a trace to %s\n", log_file);
    return EXIT_FAILURE;
}

/* Run the command with the session logger open. */
static int run_logged(CliContext *c, const CliCommand *command, int debug_trace) {
    const char *cache_base = platform_cache_dir();
    if (!cache_base) {
        fprintf(stderr, "Fatal: Could not determine cache directory.\n");
        return EXIT_FAILURE;
    }
    RAII_STRING char *log_dir  = NULL;
    RAII_STRING char *log_file = NULL;
    if (asprintf(&log_dir,  "%s/email-cli/logs", cache_base) == -1 ||
        asprintf(&log_file, "%s/session.log", log_dir)        == -1) {
        fprintf(stderr, "Fatal: Memory allocation failed.\n");
        return EXIT_FAILURE;
    }
    start_logger(debug_trace, log_dir, log_file);
    int result = run_command(c, command);
    logger_close();
    return exit_status(result, debug_trace, log_file);
}

int cli_app_run(const CliProgram *program, int argc, char **argv) {
    /* --debug: the traffic log is written only on request (EMAIL-284). */
    int debug_trace = logger_debug_requested(&argc, argv);
    /* Set the locale so wcwidth() and mbsrtowcs() work for multi-byte UTF-8
     * (needed for column widths). */
    setlocale(LC_ALL, "");
    /* TERM unset or dumb: no colour or erase codes in the output (EMAIL-108). */
    terminal_plain_output_if_needed();
    if (argc >= 2 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0)) {
        printf("%s %s\n", program->name, program->version);
        return EXIT_SUCCESS;
    }
    CliContext c = { .program = program, .argc = argc, .argv = argv };
    take_quiet(&c);
    /* --columns / --sort (EMAIL-230): taken out of argv; the commands that
     * print a table resolve them against their own columns. */
    if (cli_out_extract(&c.argc, c.argv) != 0) return EXIT_FAILURE;
    find_account(&c);
    find_command_word(&c);
    if (help_flag(&c)) return EXIT_SUCCESS;
    if (c.cmd && strcmp(c.cmd, "help") == 0) return help_command(&c);
    if (!c.cmd) {
        program->general_help();
        return EXIT_SUCCESS;
    }
    const CliCommand *command = find_command(program, c.cmd);
    if (!(command && (command->flags & CLI_TABLE)) && cli_out_reject(c.cmd) != 0)
        return EXIT_FAILURE;
    return run_logged(&c, command, debug_trace);
}
