/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The option parser of the commands: flags, values and positional arguments. */
#ifndef CLI_OPTS_H
#define CLI_OPTS_H

#include "cli_app.h"

/** One option.  A table of them ends with a NULL name. */
typedef struct {
    const char  *name;          /**< "--folder" */
    int         *flag;          /**< a flag: set to 1, or to set */
    int          set;
    const char **value;         /**< an option with a value */
    const char  *what;          /**< "Error: <name> requires <what>." */
    /** A value that is checked: 0, or -1 after reporting why. */
    int        (*take)(void *arg, const char *name, const char *value);
    void        *take_arg;
} CliOpt;

/** Dashed words are never positional arguments. */
#define CLI_ARGS_NO_DASH       1u
/** Words past the last positional slot are ignored, not refused. */
#define CLI_ARGS_EXTRA_IGNORED 2u
/** --account <a> and the positional account may follow the command. */
#define CLI_ARGS_ACCOUNT       4u
/** An option that lacks its value is reported as unknown. */
#define CLI_ARGS_BARE_UNKNOWN  8u

/** What a command takes after its name. */
typedef struct {
    const char    *command;     /**< named in "Unknown option" */
    const CliOpt  *opts;        /**< may be NULL */
    const char   **pos;         /**< positional slots, filled in order */
    int            npos;
    unsigned       flags;
} CliArgs;

/** Parse the words after the command from argv[@p from].  "--batch" is always
 *  accepted.  Returns 0, or -1 with the error reported. */
int cli_args_parse(const CliContext *c, const CliArgs *a, int from);

#endif /* CLI_OPTS_H */
