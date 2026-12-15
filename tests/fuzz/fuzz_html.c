/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-15 */
/* EMAIL-350: the fuzz target of the HTML parser (core/html_parser.c) and renderer, which read the HTML part of a received message.  Usage: fuzz_html INPUT-FILE.  The security
 * sweep runs it under afl++; gate 1 replays tests/fuzz/seeds/fuzz_html/ and the
 * stored crash inputs of tests/fuzz/crashes/fuzz_html/ (run_fuzz_replay). */

#include "fuzz_input.h"
#include "html_parser.h"

int main(int argc, char **argv)
{
    char *in = fuzz_read_input(argc, argv, "fuzz_html");
    if (!in) return 2;
    html_node_free(html_parse(in));
    free(in);
    return 0;
}
