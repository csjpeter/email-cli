/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-15 */
/* EMAIL-350: the fuzz target of the Gmail JSON readers (libemail-client json_util.c), which read every reply of the REST API.  Usage: fuzz_json INPUT-FILE.  The security
 * sweep runs it under afl++; gate 1 replays tests/fuzz/seeds/fuzz_json/ and the
 * stored crash inputs of tests/fuzz/crashes/fuzz_json/ (run_fuzz_replay). */

#include "fuzz_input.h"
#include "json_util.h"
#include <string.h>
static void each(const char *o, int i, void *c) { (void)i; (void)c; free(json_get_string(o, "id")); }

int main(int argc, char **argv)
{
    char *in = fuzz_read_input(argc, argv, "fuzz_json");
    if (!in) return 2;
    free(json_get_string(in, "id"));
    free(json_get_nested_string(in, "payload", "mimeType"));
    int v; (void)json_get_int(in, "resultSizeEstimate", &v);
    char **arr = NULL; int n = 0;
    if (json_get_string_array(in, "labelIds", &arr, &n) == 0 && arr) { for (int i = 0; i < n; i++) free(arr[i]); free(arr); }
    json_foreach_object(in, "messages", each, NULL);
    free(in);
    return 0;
}
