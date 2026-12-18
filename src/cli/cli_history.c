/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The history and revert commands of email-cli. */
#include "cli_history.h"
#include "cli_opts.h"
#include "cli_table.h"
#include "history_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HISTORY_LIMIT 50

static int history_colour(void) {
    return isatty(STDOUT_FILENO) && getenv("NO_COLOR") == NULL;
}

/** The state text of step @p s ("revertable", "reverted by N", ...). */
static const char *history_state(const OpHistory *h, const OpStep *s, char *tail, size_t n) {
    if (s->reverts) {
        snprintf(tail, n, "revert of %lu", s->reverts);
        return tail;
    }
    if (s->kind == OPH_IRREVERSIBLE)
        return "not revertable";
    if (op_history_reverted_by(h, s->id)) {
        snprintf(tail, n, "reverted by %lu", op_history_reverted_by(h, s->id));
        return tail;
    }
    return s->kind == OPH_COMPENSABLE ? "compensable" : "revertable";
}

/* --columns / --sort / --json view of the history (EMAIL-230). */
static const CliCol history_cols[] = {
    { "id",     "ID",     NULL, CLI_COL_NUM,  NULL },
    { "when",   "WHEN",   NULL, CLI_COL_TEXT, NULL },
    { "who",    "WHO",    NULL, CLI_COL_TEXT, NULL },
    { "op",     "OP",     NULL, CLI_COL_TEXT, NULL },
    { "object", "OBJECT", NULL, CLI_COL_TEXT, NULL },
    { "what",   "WHAT",   NULL, CLI_COL_TEXT, NULL },
    { "state",  "STATE",  NULL, CLI_COL_TEXT, NULL },
};
#define HISTORY_NCOLS ((int)(sizeof(history_cols) / sizeof(history_cols[0])))

typedef struct {
    const OpHistory *h;
    const OpStep   **rows;
} HistoryRows;

/* What is printed: the steps of one object, or the recent changes. */
typedef struct {
    const char *object;
    int         limit;
    int         json;
} HistoryView;

static void history_cell(void *ctx, int row, int col, char *buf, size_t n) {
    const HistoryRows *r = ctx;
    const OpStep *s = r->rows[row];
    char tail[64];
    switch (col) {
    case 0: snprintf(buf, n, "%lu", s->id); break;
    case 1: snprintf(buf, n, "%s", s->time); break;
    case 2: snprintf(buf, n, "%s", s->who); break;
    case 3: snprintf(buf, n, "%s", s->op); break;
    case 4: snprintf(buf, n, "%s", s->object); break;
    case 5: history_describe(s, buf, n); break;
    default: snprintf(buf, n, "%s", history_state(r->h, s, tail, sizeof(tail))); break;
    }
}

static int in_view(const OpStep *s, const HistoryView *v) {
    if (v->object && strcmp(s->object, v->object) != 0) return 0;
    return history_shown(s, v->object == NULL);
}

/** The --columns / --sort / --json form of print_history(). */
static int print_history_table(const OpHistory *h, const HistoryView *v) {
    CliColumns sel;
    CliSort sort;
    if (cli_out_resolve(history_cols, HISTORY_NCOLS, &sel, &sort) != 0)
        return CLI_REPORTED;
    if (!sel.set) cli_columns_all(HISTORY_NCOLS, &sel);
    const OpStep **rows = calloc((size_t)(h->count > 0 ? h->count : 1), sizeof(*rows));
    int *order = calloc((size_t)(h->count > 0 ? h->count : 1), sizeof(*order));
    if (!rows || !order) { free(rows); free(order); return -1; }
    int n = 0;
    for (int i = 0; i < h->count && n < v->limit; i++) {   /* newest first */
        if (!in_view(&h->steps[i], v)) continue;
        order[n] = n;
        rows[n++] = &h->steps[i];
    }
    HistoryRows ctx = { h, rows };
    cli_sort_rows(order, n, history_cols, &sort, history_cell, &ctx);
    if (v->json) cli_json_print(history_cols, &sel, order, 0, n, history_cell, &ctx);
    else if (n == 0) printf("No operations recorded.\n");
    else cli_table_print(history_cols, &sel, order, 0, n, history_cell, &ctx);
    free(rows);
    free(order);
    return 0;
}

static void print_step(const OpHistory *h, const OpStep *s, int colour) {
    char desc[512];
    char tail[64];
    history_describe(s, desc, sizeof(desc));
    const char *state = history_state(h, s, tail, sizeof(tail));
    const int dim = s->kind == OPH_IRREVERSIBLE && colour;
    if (dim) printf("\033[2m");
    printf("%-5lu %-20.20s %-8.8s %-9.9s %s: %s [%s]\n", s->id, s->time,
           s->who, s->op, s->object, desc, state);
    if (dim) printf("\033[0m");
}

/** Prints the steps of @p h (newest first) that belong in the view. */
static int print_history(const OpHistory *h, const HistoryView *v) {
    if (v->json || cli_out_requested())
        return print_history_table(h, v);
    const int colour = history_colour();
    int shown = 0;
    if (colour) printf("\033[1m");
    printf("%-5s %-20s %-8s %-9s %s\n", "ID", "WHEN", "WHO", "OP", "WHAT");
    if (colour) printf("\033[0m");
    for (int i = 0; i < h->count && shown < v->limit; i++) {   /* newest first */
        if (!in_view(&h->steps[i], v)) continue;
        print_step(h, &h->steps[i], colour);
        shown++;
    }
    if (shown == 0) printf("No operations recorded.\n");
    return 0;
}

static int take_limit(void *arg, const char *name, const char *value) {
    long v = strtol(value, NULL, 10);
    if (v <= 0) {
        fprintf(stderr, "Error: %s requires a positive number.\n", name);
        return -1;
    }
    *(int *)arg = (int)v;
    return 0;
}

static int run_history(CliContext *c) {
    int limit = HISTORY_LIMIT, json = 0;
    const char *object = NULL;
    const CliOpt opts[] = {
        { .name = "--json", .flag = &json },
        { .name = "--limit", .what = "a positive number", .take = take_limit, .take_arg = &limit },
        { .name = NULL }
    };
    const CliArgs args = { "history", opts, &object, 1, CLI_ARGS_NO_DASH | CLI_ARGS_ACCOUNT };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    OpHistory h = {0};
    if (history_load(c->account_arg, NULL, &h) != 0) {
        fprintf(stderr, "Error: the history could not be read.\n");
        return -1;
    }
    const HistoryView view = { object, limit, c->json };
    int result = print_history(&h, &view);
    op_history_free(&h);
    return result;
}

/* Revert step @p id of the loaded history, after asking. */
static int revert_step(const CliContext *c, unsigned long id, const OpStep *st) {
    char desc[512];
    char q[600];
    history_describe(st, desc, sizeof(desc));
    snprintf(q, sizeof(q), "Revert step %lu: %s %s", id, st->object, desc);
    if (!cli_confirm_revert(c, q)) return cli_declined();
    char refusal[512] = "";
    if (history_revert(NULL, id, refusal, sizeof(refusal)) != 0) {
        fprintf(stderr, "Refused: %s\n", refusal);
        return CLI_REPORTED;
    }
    printf("Step %lu reverted.\n", id);
    return 0;
}

static int run_revert(CliContext *c) {
    const char *id_str = NULL;
    const CliArgs args = { "revert", NULL, &id_str, 1, CLI_ARGS_NO_DASH | CLI_ARGS_ACCOUNT };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    char *end = NULL;
    unsigned long id = id_str ? strtoul(id_str, &end, 10) : 0;
    if (!id_str || *end != '\0' || id == 0) {
        fprintf(stderr, "Error: 'revert' requires a step number.\n");
        cli_help(c, "revert");
        return -1;
    }
    OpHistory h = {0};
    const OpStep *st = NULL;
    if (history_load(NULL, NULL, &h) == 0) st = op_history_step(&h, id);
    int result = CLI_REPORTED;
    if (st) result = revert_step(c, id, st);
    else fprintf(stderr, "Error: no step %lu in the history.\n", id);
    op_history_free(&h);
    return result;
}

const CliCommand cli_history_commands[] = {
    { "history", run_history, CLI_TABLE | CLI_NO_ACCOUNT },
    { "revert",  run_revert,  CLI_NO_ACCOUNT },
    { NULL, NULL, 0 }
};
