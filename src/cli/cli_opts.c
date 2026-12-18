/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The option parser of the commands. */
#include "cli_opts.h"
#include <stdio.h>
#include <string.h>

static const CliOpt *find_opt(const CliOpt *o, const char *word) {
    for (; o && o->name; o++)
        if (strcmp(o->name, word) == 0) return o;
    return NULL;
}

/* One option at argv[*i]; its value is consumed. */
static int take_opt(const CliContext *c, const CliOpt *o, int *i) {
    if (o->flag) {
        *o->flag = o->set ? o->set : 1;
        return 0;
    }
    if (*i + 1 >= c->argc) {
        fprintf(stderr, "Error: %s requires %s.\n", o->name, o->what);
        return -1;
    }
    const char *value = c->argv[++*i];
    if (o->take) return o->take(o->take_arg, o->name, value);
    *o->value = value;
    return 0;
}

/* One positional word; @p filled counts the slots used. */
static int take_word(const CliContext *c, const CliArgs *a, const char *word, int *filled) {
    int dashed = (a->flags & CLI_ARGS_NO_DASH) && word[0] == '-';
    if (!dashed && *filled < a->npos) {
        a->pos[(*filled)++] = word;
        return 0;
    }
    if (!dashed && (a->flags & CLI_ARGS_EXTRA_IGNORED)) return 0;
    cli_unknown_option(c, a->command, word);
    return -1;
}

int cli_args_parse(const CliContext *c, const CliArgs *a, int from) {
    int filled = 0;
    int rc = 0;
    for (int i = from; i < c->argc && rc == 0; i++) {
        const char *word = c->argv[i];
        if (strcmp(word, "--batch") == 0) continue;
        if (a->flags & CLI_ARGS_ACCOUNT) {
            if (strcmp(word, "--account") == 0) { i++; continue; }
            if (i == c->account_arg_idx) continue;
        }
        const CliOpt *o = find_opt(a->opts, word);
        if (o && (a->flags & CLI_ARGS_BARE_UNKNOWN) && !o->flag && i + 1 >= c->argc)
            o = NULL;
        rc = o ? take_opt(c, o, &i) : take_word(c, a, word, &filled);
    }
    return rc;
}
