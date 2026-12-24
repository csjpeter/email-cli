/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* What email-cli and email-cli-ro share: the parsed command line and the command tables. */
#ifndef CLI_APP_H
#define CLI_APP_H

#include <stddef.h>
#include "config_store.h"

/** Exit path marker: the failure has already been explained on stderr. */
#define CLI_REPORTED (-2)
/** Exit path marker: a help page was printed instead of running (success). */
#define CLI_HELPED 1

/* Default limit for batch output */
#define CLI_BATCH_DEFAULT_LIMIT 100

/** A command needs no account to be loaded before it runs. */
#define CLI_NO_ACCOUNT    1u
/** A command prints a table: it takes --columns and --sort. */
#define CLI_TABLE         2u
/** A command's service prints JSON when --json is given. */
#define CLI_SERVICE_JSON  4u

typedef struct CliContext CliContext;

/** A message UID as the store writes it: 16 characters. */
typedef struct {
    char text[17];
} CliUid;

/** One command of the command line. */
typedef struct {
    const char *name;
    int       (*run)(CliContext *c);  /**< >= 0 success, -1 or CLI_REPORTED */
    unsigned    flags;
} CliCommand;

/** A table of commands; it ends with an entry whose name is NULL. */
typedef const CliCommand *CliCommandTable;

/** A help page: `help <name>` and `<name> --help`. */
typedef struct {
    const char *name;
    void      (*show)(void);
} CliHelpTopic;

/** A help page both programs show: it is given the program's name (EMAIL-380). */
typedef struct {
    const char *name;
    void      (*show)(const char *prog);
} CliSharedTopic;

/** What differs between the two programs. */
typedef struct {
    const char            *name;         /**< "email-cli" or "email-cli-ro" */
    const char            *version;
    int                    read_only;
    void                 (*general_help)(void);
    /** No account is configured: the one to work with, or NULL (reported). */
    Config              *(*first_account)(void);
    const CliHelpTopic    *topics;       /**< ends with a NULL name */
    const CliHelpTopic    *rules_topics; /**< `help rules <name>`; or NULL */
    const CliCommandTable *tables;       /**< ends with NULL */
    const char *const     *blocked;      /**< write commands refused; or NULL */
} CliProgram;

struct CliContext {
    const CliProgram *program;
    int               argc;
    char            **argv;
    const char       *account_arg;       /**< --account or the positional one */
    int               account_arg_idx;   /**< its index in argv, -1 if none */
    const char       *cmd;               /**< NULL: none given */
    int               cmd_idx;
    int               json;              /**< --json given (EMAIL-122) */
    int               all_accounts;      /**< --all-accounts given */
    Config           *cfg;               /**< NULL when none was loaded */
    int               quiet;             /**< -q: no confirmation (EMAIL-226) */
};

/** The whole program: finds the command, loads the account and runs it.
 *  Returns the exit status. */
int cli_app_run(const CliProgram *program, int argc, char **argv);

/** Show the help page of @p name. */
void cli_help(const CliContext *c, const char *name);

/** Parse a UID argument into @p out; -1 (reported) when it is none. */
int cli_uid(const CliContext *c, const char *s, CliUid *out);

/** Report an option the command does not have. */
void cli_unknown_option(const CliContext *c, const char *cmd, const char *opt);

/** `help rules <name>`. */
void cli_rules_help(const CliContext *c, const char *name);

/** Ask before a step that cannot be taken back; the default is No, -q skips.
 *  @return 1 to go on. */
int cli_confirm(const CliContext *c, const char *what);

/** The confirmation of a revert (itself revertable). */
int cli_confirm_revert(const CliContext *c, const char *what);

/** Writes the answer "declined" and returns the result code for it. */
int cli_declined(void);

#endif /* CLI_APP_H */
