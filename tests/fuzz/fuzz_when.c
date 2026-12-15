/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-15 */
/* EMAIL-350: the fuzz target of the rule condition parser (infrastructure/when_expr.c), which reads the conditions of the rules file.  Usage: fuzz_when INPUT-FILE.  The security
 * sweep runs it under afl++; gate 1 replays tests/fuzz/seeds/fuzz_when/ and the
 * stored crash inputs of tests/fuzz/crashes/fuzz_when/ (run_fuzz_replay). */

#include "fuzz_input.h"
#include "when_expr.h"

int main(int argc, char **argv)
{
    char *in = fuzz_read_input(argc, argv, "fuzz_when");
    if (!in) return 2;
    char reason[200];
    when_node_free(when_parse(in));
    (void)when_check(in, reason, sizeof reason);
    free(when_describe(in));
    WhenClause *c = NULL; int n = 0;
    if (when_clauses_parse(in, &c, &n) == 0) { free(when_clauses_build(c, n)); when_clauses_free(c, n); free(c); }
    free(in);
    return 0;
}
