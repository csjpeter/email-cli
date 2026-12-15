/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-15 */
/* EMAIL-350: the fuzz target of the MIME readers (core/mime_util.c), which read a received message: headers, bodies, parts, attachments, dates, encoded words.  Usage: fuzz_mime INPUT-FILE.  The security
 * sweep runs it under afl++; gate 1 replays tests/fuzz/seeds/fuzz_mime/ and the
 * stored crash inputs of tests/fuzz/crashes/fuzz_mime/ (run_fuzz_replay). */

#include "fuzz_input.h"
#include "mime_util.h"
#include <time.h>

int main(int argc, char **argv)
{
    char *in = fuzz_read_input(argc, argv, "fuzz_mime");
    if (!in) return 2;
    free(mime_get_header(in, "Subject"));
    free(mime_get_text_body(in));
    free(mime_get_html_part(in));
    free(mime_decode_words(in));
    free(mime_format_date(in));
    (void)mime_parse_date(in);
    free(mime_extract_imap_literal(in));
    free(mime_describe_dmarc(in));
    int cnt = 0; MimeAttachment *a = mime_list_attachments(in, &cnt); mime_free_attachments(a, cnt);
    free(in);
    return 0;
}
