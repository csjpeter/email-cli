/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-26 */
/* Unit tests of the header and MIME utilities. */
#include "test_helpers.h"
#include "mime_util.h"
#include "raii.h"
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

/* ── mime_get_header ───────────────────────────────────────────── */
static void test_mime_mime_get_header(void) {
    /* Basic header extraction */
    const char *msg1 =
        "From: Alice <alice@example.com>\r\n"
        "Subject: Hello World\r\n"
        "Date: Mon, 25 Mar 2026 10:00:00 +0000\r\n"
        "\r\n"
        "Body text here.";

    {
        RAII_STRING char *from = mime_get_header(msg1, "From");
        ASSERT(from != NULL, "mime_get_header: From should not be NULL");
        ASSERT(strcmp(from, "Alice <alice@example.com>") == 0, "From header value mismatch");
    }

    {
        RAII_STRING char *subject = mime_get_header(msg1, "Subject");
        ASSERT(subject != NULL, "mime_get_header: Subject should not be NULL");
        ASSERT(strcmp(subject, "Hello World") == 0, "Subject header value mismatch");
    }

    /* Header folding */
    {
        const char *folded =
            "Subject: This is a very\r\n"
            " long subject\r\n"
            "\r\n";
        RAII_STRING char *subj = mime_get_header(folded, "Subject");
        ASSERT(subj != NULL, "Folded subject should not be NULL");
        ASSERT(strcmp(subj, "This is a very long subject") == 0, "Folded subject mismatch");
    }

    /* Case-insensitive lookup */
    {
        RAII_STRING char *date = mime_get_header(msg1, "date");
        ASSERT(date != NULL, "mime_get_header: case-insensitive lookup should work");
    }

    /* Missing header returns NULL */
    {
        RAII_STRING char *cc = mime_get_header(msg1, "Cc");
        ASSERT(cc == NULL, "mime_get_header: missing header should return NULL");
    }

    /* NULL inputs */
    ASSERT(mime_get_header(NULL, "From") == NULL, "NULL msg should return NULL");
    ASSERT(mime_get_header(msg1, NULL) == NULL, "NULL name should return NULL");

    /* Headers stop at blank line — body should not be searched */
    {
        const char *msg2 =
            "Subject: Real\r\n"
            "\r\n"
            "Fake: Header\r\n";
        RAII_STRING char *fake = mime_get_header(msg2, "Fake");
        ASSERT(fake == NULL, "mime_get_header: should not find headers in body");
    }
}

/* ── mime_get_text_body — plain text ───────────────────────────── */
static void test_mime_mime_get_text_body_plain_text(void) {
    {
        const char *plain =
            "Content-Type: text/plain\r\n"
            "\r\n"
            "Simple body.";
        RAII_STRING char *body = mime_get_text_body(plain);
        ASSERT(body != NULL, "mime_get_text_body: plain should not be NULL");
        ASSERT(strstr(body, "Simple body.") != NULL, "Plain body content mismatch");
    }

    /* No Content-Type defaults to text/plain */
    {
        const char *no_ct =
            "Subject: test\r\n"
            "\r\n"
            "Hello!";
        RAII_STRING char *body = mime_get_text_body(no_ct);
        ASSERT(body != NULL, "mime_get_text_body: no Content-Type should default to plain");
        ASSERT(strstr(body, "Hello!") != NULL, "Default plain body content mismatch");
    }
}

/* ── mime_get_text_body — base64 ───────────────────────────────── */

/* "Hello, base64!" base64-encoded */
static void test_mime_mime_get_text_body_base64(void) {
    const char *b64msg =
        "Content-Type: text/plain\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "\r\n"
        "SGVsbG8sIGJhc2U2NCE=\r\n";
    RAII_STRING char *body = mime_get_text_body(b64msg);
    ASSERT(body != NULL, "mime_get_text_body: base64 should not be NULL");
    ASSERT(strstr(body, "Hello, base64!") != NULL, "Base64 decoded content mismatch");
}

/* ── mime_get_text_body — quoted-printable ─────────────────────── */
static void test_mime_mime_get_text_body_quoted_printable(void) {
    const char *qpmsg =
        "Content-Type: text/plain\r\n"
        "Content-Transfer-Encoding: quoted-printable\r\n"
        "\r\n"
        "Hello=2C=20QP=21\r\n";  /* "Hello, QP!" */
    RAII_STRING char *body = mime_get_text_body(qpmsg);
    ASSERT(body != NULL, "mime_get_text_body: QP should not be NULL");
    ASSERT(strstr(body, "Hello, QP!") != NULL, "QP decoded content mismatch");
}

/* ── mime_get_text_body — HTML fallback ────────────────────────── */
static void test_mime_mime_get_text_body_html_fallback(void) {
    const char *html =
        "Content-Type: text/html\r\n"
        "\r\n"
        "<html><body><p>HTML body</p></body></html>";
    RAII_STRING char *body = mime_get_text_body(html);
    ASSERT(body != NULL, "mime_get_text_body: HTML fallback should not be NULL");
    ASSERT(strstr(body, "HTML body") != NULL, "HTML stripped content mismatch");
}

/* ── mime_get_text_body — multipart ────────────────────────────── */
static void test_mime_mime_get_text_body_multipart(void) {
    {
        const char *mp =
            "Content-Type: multipart/mixed; boundary=\"BOUND\"\r\n"
            "\r\n"
            "--BOUND\r\n"
            "Content-Type: text/plain\r\n"
            "\r\n"
            "Multipart plain text\r\n"
            "--BOUND--\r\n";
        RAII_STRING char *body = mime_get_text_body(mp);
        ASSERT(body != NULL, "mime_get_text_body: multipart should not be NULL");
        ASSERT(strstr(body, "Multipart plain text") != NULL, "Multipart body content mismatch");
    }

    /* NULL input */
    ASSERT(mime_get_text_body(NULL) == NULL, "NULL msg should return NULL");
}

/* ── EMAIL-380: the three walks read the same multipart the same way ── */
static void test_mime_email_380_one_part_walk_for_text_html_attachments(void) {
    static const char *const quoted =
        "Content-Type: multipart/mixed; boundary=\"outer\"\r\n\r\n"
        "--outer\r\n"
        "Content-Type: multipart/alternative; boundary=inner; charset=x\r\n\r\n"
        "--inner\r\nContent-Type: text/plain\r\n\r\nplain words\r\n"
        "--inner\r\nContent-Type: text/html\r\n\r\n<p>html words</p>\r\n"
        "--inner--\r\n"
        "--outer\r\nContent-Type: application/pdf; name=\"a.pdf\"\r\n"
        "Content-Disposition: attachment; filename=\"a.pdf\"\r\n\r\nPDF\r\n"
        "--outer--\r\n";
    char *t = mime_get_text_body(quoted);
    ASSERT(t && strstr(t, "plain words"), "text walk: the nested plain part, unquoted inner boundary");
    free(t);
    char *h = mime_get_html_part(quoted);
    ASSERT(h && strstr(h, "html words"), "html walk: the nested html part");
    free(h);
    int cnt = 0;
    MimeAttachment *al = mime_list_attachments(quoted, &cnt);
    ASSERT(cnt == 1 && al && strcmp(al[0].filename, "a.pdf") == 0, "attachment walk: the one attachment");
    mime_free_attachments(al, cnt);

    static const char *const no_boundary =
        "Content-Type: multipart/mixed\r\n\r\n--x\r\nContent-Type: text/plain\r\n\r\nhi\r\n--x--\r\n";
    char *n = mime_get_html_part(no_boundary);
    ASSERT(n == NULL, "a multipart without a boundary has no parts");
    free(n);
}

/* ── EMAIL-299: deeply nested multipart must not overflow the stack ── */
static void test_mime_email_299_deeply_nested_multipart_must_not(void) {
    enum { DEPTH = 8000 };
    size_t cap = (size_t)DEPTH * 160 + 256;
    char *msg = malloc(cap);
    ASSERT(msg != NULL, "deep nest: allocation");
    size_t n = 0;
    n += (size_t)snprintf(msg + n, cap - n, "MIME-Version: 1.0\r\n");
    for (int i = 0; i < DEPTH; i++) {
        n += (size_t)snprintf(msg + n, cap - n,
            "Content-Type: multipart/mixed; boundary=\"b%d\"\r\n\r\n--b%d\r\n", i, i);
    }
    n += (size_t)snprintf(msg + n, cap - n,
        "Content-Type: text/plain\r\n\r\nx\r\n");
    for (int i = DEPTH - 1; i >= 0; i--)
        n += (size_t)snprintf(msg + n, cap - n, "--b%d--\r\n", i);
    char *t = mime_get_text_body(msg);
    free(t);
    char *h = mime_get_html_part(msg);
    free(h);
    int cnt = 0;
    MimeAttachment *al = mime_list_attachments(msg, &cnt);
    mime_free_attachments(al, cnt);
    ASSERT(1, "deep nest: survived 8000 nested multiparts");
    free(msg);
}

/* ── mime_decode_words ──────────────────────────────────────────── */
static void test_mime_mime_decode_words(void) {
    /* Plain string — no encoded words, returned verbatim */
    {
        RAII_STRING char *r = mime_decode_words("Hello World");
        ASSERT(r != NULL, "mime_decode_words: plain should not be NULL");
        ASSERT(strcmp(r, "Hello World") == 0, "plain string should be unchanged");
    }

    /* UTF-8 Q-encoding: Bí-Bor-Ász Kft. - Borászati Szaküzlet */
    {
        RAII_STRING char *r = mime_decode_words(
            "=?utf-8?Q?B=C3=AD-Bor-=C3=81sz_Kft=2E_-_Bor=C3=A1szati"
            "_Szak=C3=BCzlet?=");
        ASSERT(r != NULL, "mime_decode_words: Q UTF-8 should not be NULL");
        ASSERT(strcmp(r, "B\xc3\xad-Bor-\xc3\x81sz Kft. - Bor\xc3\xa1szati"
                         " Szak\xc3\xbczlet") == 0,
               "Q UTF-8 decode mismatch");
    }

    /* UTF-8 B-encoding: "Hello" → base64 "SGVsbG8=" */
    {
        RAII_STRING char *r = mime_decode_words("=?utf-8?B?SGVsbG8=?=");
        ASSERT(r != NULL, "mime_decode_words: B UTF-8 should not be NULL");
        ASSERT(strcmp(r, "Hello") == 0, "B UTF-8 decode mismatch");
    }

    /* Multiple encoded words: whitespace between them must be stripped */
    {
        RAII_STRING char *r = mime_decode_words(
            "=?utf-8?Q?foo?= =?utf-8?Q?bar?=");
        ASSERT(r != NULL, "mime_decode_words: multi-word should not be NULL");
        ASSERT(strcmp(r, "foobar") == 0,
               "whitespace between encoded words should be stripped");
    }

    /* Mixed: encoded word followed by literal suffix */
    {
        RAII_STRING char *r = mime_decode_words(
            "=?utf-8?Q?Hello?= <user@example.com>");
        ASSERT(r != NULL, "mime_decode_words: mixed should not be NULL");
        ASSERT(strcmp(r, "Hello <user@example.com>") == 0,
               "mixed encoded + literal mismatch");
    }

    /* NULL input */
    ASSERT(mime_decode_words(NULL) == NULL,
           "mime_decode_words: NULL input should return NULL");
}

/* ── mime_extract_imap_literal ──────────────────────────────────── */
static void test_mime_mime_extract_imap_literal(void) {
    {
        const char *imap_resp =
            "* 1 FETCH (BODY[HEADER] {23}\r\n"
            "Subject: Test\r\n"
            "\r\n"
            ")\r\n"
            "A1 OK FETCH completed\r\n";
        RAII_STRING char *lit = mime_extract_imap_literal(imap_resp);
        ASSERT(lit != NULL, "mime_extract_imap_literal: should not be NULL");
        ASSERT(strncmp(lit, "Subject: Test", 13) == 0, "Literal content mismatch");
    }

    /* No literal in response */
    {
        RAII_STRING char *no_lit = mime_extract_imap_literal("* OK no literal here\r\n");
        ASSERT(no_lit == NULL, "No literal should return NULL");
    }

    /* NULL input */
    ASSERT(mime_extract_imap_literal(NULL) == NULL,
           "NULL response should return NULL");
}

/* ── mime_format_date ───────────────────────────────────────────── */
static void test_mime_mime_format_date(void) {
    /* Force UTC so the expected output is timezone-independent. */
    const char *saved_tz = getenv("TZ");
    setenv("TZ", "UTC", 1);
    tzset();

    /* Standard RFC 2822 with weekday, UTC offset */
    {
        RAII_STRING char *r = mime_format_date("Tue, 10 Mar 2026 15:07:40 +0000");
        ASSERT(r != NULL, "mime_format_date: should not return NULL");
        ASSERT(strcmp(r, "2026-03-10 15:07") == 0, "UTC date format mismatch");
    }

    /* Date with +0100 offset: local (UTC) output should subtract 1 hour */
    {
        RAII_STRING char *r = mime_format_date("Thu, 26 Mar 2026 12:00:00 +0100");
        ASSERT(r != NULL, "mime_format_date: offset date should not return NULL");
        ASSERT(strcmp(r, "2026-03-26 11:00") == 0, "Offset date format mismatch");
    }

    /* Trailing timezone comment in parentheses */
    {
        RAII_STRING char *r = mime_format_date("Mon, 1 Jan 2026 00:00:00 +0000 (UTC)");
        ASSERT(r != NULL, "mime_format_date: comment date should not return NULL");
        ASSERT(strcmp(r, "2026-01-01 00:00") == 0, "Date with comment format mismatch");
    }

    /* Without day-of-week */
    {
        RAII_STRING char *r = mime_format_date("1 Jan 2026 10:30:00 +0000");
        ASSERT(r != NULL, "mime_format_date: no-weekday date should not return NULL");
        ASSERT(strcmp(r, "2026-01-01 10:30") == 0, "No-weekday date format mismatch");
    }

    /* Timezone name instead of numeric offset */
    {
        RAII_STRING char *r = mime_format_date("Tue, 24 Mar 2026 16:38:21 GMT");
        ASSERT(r != NULL, "mime_format_date: GMT date should not return NULL");
        ASSERT(strcmp(r, "2026-03-24 16:38") == 0, "GMT timezone date format mismatch");
    }

    /* Unparseable input: returns a copy of the raw string */
    {
        RAII_STRING char *r = mime_format_date("not a date");
        ASSERT(r != NULL, "mime_format_date: bad date should return raw copy");
        ASSERT(strcmp(r, "not a date") == 0, "Bad date should return raw input");
    }

    /* NULL input */
    ASSERT(mime_format_date(NULL) == NULL, "mime_format_date: NULL should return NULL");

    /* Restore original TZ */
    if (saved_tz)
        setenv("TZ", saved_tz, 1);
    else
        unsetenv("TZ");
    tzset();
}

/* ── QP soft line break (=\r\n) ────────────────────────────────── */
static void test_mime_qp_soft_break_r_n(void) {
    /* "=" followed by \r\n is a soft break: the line ending is removed */
    const char *qp_soft =
        "Content-Type: text/plain\r\n"
        "Content-Transfer-Encoding: quoted-printable\r\n"
        "\r\n"
        "First=\r\n"
        "Second";
    RAII_STRING char *body = mime_get_text_body(qp_soft);
    ASSERT(body != NULL, "mime_get_text_body: QP soft break should not return NULL");
    ASSERT(strstr(body, "FirstSecond") != NULL,
           "QP soft line break should be removed");
}

/* ── body_start: LF-only separator ─────────────────────────────── */
static void test_mime_body_start_lf_only_separator(void) {
    /* Message with \n\n instead of \r\n\r\n as header/body separator */
    const char *lf_msg =
        "Content-Type: text/plain\n"
        "\n"
        "LF-only body";
    RAII_STRING char *body = mime_get_text_body(lf_msg);
    ASSERT(body != NULL, "mime_get_text_body: LF-only separator should work");
    ASSERT(strstr(body, "LF-only body") != NULL, "LF-only body content mismatch");
}

/* ── body_start: no separator → returns NULL ────────────────────── */
static void test_mime_body_start_separator_returns_null(void) {
    /* No blank line at all → body_start() returns NULL */
    RAII_STRING char *body = mime_get_text_body("Subject: no body");
    ASSERT(body == NULL,
           "mime_get_text_body: message without body separator should return NULL");
}

/* ── extract_charset: unquoted value ────────────────────────────── */
static void test_mime_extract_charset_unquoted_value(void) {
    const char *ct_plain =
        "Content-Type: text/plain; charset=utf-8\r\n"
        "\r\n"
        "explicit UTF-8";
    RAII_STRING char *body = mime_get_text_body(ct_plain);
    ASSERT(body != NULL, "mime_get_text_body: unquoted charset=utf-8 should work");
    ASSERT(strstr(body, "explicit UTF-8") != NULL,
           "unquoted charset body mismatch");
}

/* ── extract_charset: quoted value ──────────────────────────────── */
static void test_mime_extract_charset_quoted_value(void) {
    const char *ct_quoted =
        "Content-Type: text/plain; charset=\"utf-8\"\r\n"
        "\r\n"
        "quoted charset";
    RAII_STRING char *body = mime_get_text_body(ct_quoted);
    ASSERT(body != NULL, "mime_get_text_body: quoted charset should work");
    ASSERT(strstr(body, "quoted charset") != NULL,
           "quoted charset body mismatch");
}

/* ── extract_charset: RFC 2045 allows LWSP around '=' ──────────── */
static void test_mime_extract_charset_rfc_2045_allows_lwsp_around(void) {
    /* A real message from a webshop used  charset = "iso-8859-2"  with
     * spaces.  extract_charset() matched the literal "charset=" only, so
     * the parameter went unnoticed, the iconv step was skipped silently,
     * and the raw bytes reached the terminal.  Every spelling below must
     * decode identically. */
    static const char *headers[] = {
        "Content-Type: text/plain; charset=iso-8859-2\r\n",
        "Content-Type: text/plain; charset=\"iso-8859-2\"\r\n",
        "Content-Type: text/plain; charset = \"iso-8859-2\"\r\n",
        "Content-Type: text/plain; charset\t=\tiso-8859-2\r\n",
    };
    /* 0xE9 is 'é' in ISO-8859-2; in UTF-8 that is C3 A9. */
    for (size_t i = 0; i < sizeof(headers) / sizeof(headers[0]); i++) {
        char msg[256];
        snprintf(msg, sizeof(msg), "%s\r\nX\xe9Y", headers[i]);
        RAII_STRING char *body = mime_get_text_body(msg);
        ASSERT(body != NULL, "latin-2 charset spelling: body decoded");
        ASSERT(body && strstr(body, "X\xc3\xa9Y") != NULL,
               "latin-2 charset spelling: 0xE9 must become UTF-8 C3 A9");
    }
}

/* ── MimeTextInfo: charset handling must be visible to the caller ── */
static void test_mime_mimetextinfo_charset_handling_must_be_visible(void) {
    {
        /* Successful conversion: latin-2 in, UTF-8 out, no problem reported. */
        MimeTextInfo info;
        RAII_STRING char *body = mime_get_text_body_ex(
            "Content-Type: text/plain; charset=iso-8859-2\r\n\r\nX\xe9Y", &info);
        ASSERT(body != NULL, "text info: latin-2 body decoded");
        ASSERT(info.converted == 1, "text info: converted flag set");
        ASSERT(info.unknown_charset == 0, "text info: charset was known");
        ASSERT(info.invalid_sequence == 0, "text info: no invalid sequence");
        ASSERT(strcmp(info.declared_charset, "iso-8859-2") == 0,
               "text info: declared charset recorded");
    }

    {
        /* Unknown charset: iconv cannot open it, so the raw bytes pass through.
         * Without this flag the caller cannot tell that happened. */
        MimeTextInfo info;
        RAII_STRING char *body = mime_get_text_body_ex(
            "Content-Type: text/plain; charset=x-nonexistent-charset-42\r\n\r\nX\xe9Y",
            &info);
        ASSERT(body != NULL, "text info: unknown charset still returns text");
        ASSERT(info.unknown_charset == 1, "text info: unknown charset reported");
        ASSERT(info.converted == 0, "text info: nothing was converted");
        ASSERT(body && strstr(body, "X\xe9Y") != NULL,
               "text info: unknown charset passes bytes through unchanged");
    }

    {
        /* No charset parameter at all: nothing declared, nothing converted,
         * and no problem to report. */
        MimeTextInfo info;
        RAII_STRING char *body = mime_get_text_body_ex(
            "Content-Type: text/plain\r\n\r\nplain ascii", &info);
        ASSERT(body != NULL, "text info: body without charset decoded");
        ASSERT(info.declared_charset[0] == '\0',
               "text info: no charset declared");
        ASSERT(info.unknown_charset == 0 && info.invalid_sequence == 0,
               "text info: absent charset is not an error");
    }

    {
        /* The convenience wrapper must keep working with no info requested. */
        RAII_STRING char *body = mime_get_text_body(
            "Content-Type: text/plain; charset=iso-8859-2\r\n\r\nX\xe9Y");
        ASSERT(body != NULL && strstr(body, "X\xc3\xa9Y") != NULL,
               "text info: NULL info argument still decodes");
    }
}

/* ── extract_charset: must not match a different parameter ──────── */
static void test_mime_extract_charset_must_not_match_different(void) {
    /* "x-charset" is not the charset parameter; treating it as one would
     * convert from the wrong encoding. */
    const char *ct_other =
        "Content-Type: text/plain; x-charset=iso-8859-2\r\n"
        "\r\n"
        "plain \xc3\xa9 text";
    RAII_STRING char *body = mime_get_text_body(ct_other);
    ASSERT(body != NULL, "x-charset: body returned");
    ASSERT(body && strstr(body, "\xc3\xa9") != NULL,
           "x-charset must not be treated as charset (bytes unchanged)");
}

/* ── extract_charset: empty quoted value → NULL (p == start) ────── */
static void test_mime_extract_charset_empty_quoted_value_null_p(void) {
    /* charset="" → extract_charset returns NULL → charset_to_utf8 is
     * called with NULL charset and simply returns strdup(body). */
    const char *ct_empty =
        "Content-Type: text/plain; charset=\"\"\r\n"
        "\r\n"
        "empty charset";
    RAII_STRING char *body = mime_get_text_body(ct_empty);
    ASSERT(body != NULL, "mime_get_text_body: empty charset should not crash");
    ASSERT(strstr(body, "empty charset") != NULL,
           "empty charset body mismatch");
}

/* ── charset_to_utf8: ISO-8859-1 body via iconv ──────────────────── */
static void test_mime_charset_utf8_iso_8859_1_body_iconv(void) {
    /* \xE9 = 'é' in ISO-8859-1; UTF-8 encoding: \xC3\xA9 */
    const char *iso_msg =
        "Content-Type: text/plain; charset=iso-8859-1\r\n"
        "\r\n"
        "\xE9t\xE9";   /* "été" in ISO-8859-1 */
    RAII_STRING char *body = mime_get_text_body(iso_msg);
    ASSERT(body != NULL,
           "mime_get_text_body: iso-8859-1 should not return NULL");
    ASSERT(strstr(body, "\xC3\xA9t\xC3\xA9") != NULL,
           "ISO-8859-1 to UTF-8 body conversion mismatch");
}

/* ── text_from_multipart: unquoted boundary ──────────────────────── */
static void test_mime_text_from_multipart_unquoted_boundary(void) {
    const char *mp_unquoted =
        "Content-Type: multipart/mixed; boundary=NOBOUND\r\n"
        "\r\n"
        "--NOBOUND\r\n"
        "Content-Type: text/plain\r\n"
        "\r\n"
        "Unquoted boundary text\r\n"
        "--NOBOUND--\r\n";
    RAII_STRING char *body = mime_get_text_body(mp_unquoted);
    ASSERT(body != NULL,
           "mime_get_text_body: unquoted boundary should work");
    ASSERT(strstr(body, "Unquoted boundary text") != NULL,
           "Unquoted boundary multipart content mismatch");
}

/* ── text_from_multipart: two non-text parts → exercises loop-continue
 *    path (lines 256-259) and closing-boundary break (line 257 final),
 *    then returns NULL (line 261). ──────────────────────────────────── */
static void test_mime_text_from_multipart_two_non_text_parts(void) {
    /* Both parts are application/octet-stream → text_from_part returns NULL
     * for each.  After the first part the loop continues (lines 258-259),
     * then the second delimiter turns out to be the closing "--B3--" →
     * break → return NULL. */
    const char *mp_none =
        "Content-Type: multipart/mixed; boundary=B3\r\n"
        "\r\n"
        "--B3\r\n"
        "Content-Type: application/octet-stream\r\n"
        "\r\n"
        "binary1\r\n"
        "--B3\r\n"
        "Content-Type: application/octet-stream\r\n"
        "\r\n"
        "binary2\r\n"
        "--B3--\r\n";
    RAII_STRING char *body = mime_get_text_body(mp_none);
    ASSERT(body == NULL,
           "mime_get_text_body: all-binary multipart should return NULL");
}

/* ── mime_decode_words: ISO-8859-1 encoded word via iconv ─────────── */
static void test_mime_mime_decode_words_iso_8859_1_encoded_word(void) {
    /* "été": \xE9=é, \xE9=é in ISO-8859-1 Q-encoding */
    RAII_STRING char *r = mime_decode_words("=?iso-8859-1?Q?=E9t=E9?=");
    ASSERT(r != NULL,
           "mime_decode_words: iso-8859-1 word should not return NULL");
    ASSERT(strcmp(r, "\xC3\xA9t\xC3\xA9") == 0,
           "ISO-8859-1 Q-encoded word UTF-8 decode mismatch");
}

/* ── mime_decode_words: unknown charset → raw bytes fallback ─────── */
static void test_mime_mime_decode_words_unknown_charset_raw_bytes(void) {
    /* iconv_open fails for unknown charset: raw decoded bytes returned */
    RAII_STRING char *r = mime_decode_words("=?x-unknown-charset?Q?hello?=");
    ASSERT(r != NULL,
           "mime_decode_words: unknown charset should not return NULL");
    ASSERT(strcmp(r, "hello") == 0,
           "Unknown charset encoded word should pass through raw bytes");
}

/* ── mime_extract_imap_literal: content shorter than claimed size ── */
static void test_mime_mime_extract_imap_literal_content_shorter_than(void) {
    /* {100} claims 100 bytes but only 5 are present */
    const char *trunc = "* FETCH {100}\r\nhello";
    RAII_STRING char *lit = mime_extract_imap_literal(trunc);
    ASSERT(lit != NULL,
           "mime_extract_imap_literal: truncated should not return NULL");
    ASSERT(strcmp(lit, "hello") == 0,
           "Truncated literal should return all available bytes");
}

/* ── mime_get_header: long value triggers realloc (>512 bytes) ───── */
static void test_mime_mime_get_header_long_value_triggers_realloc(void) {
    /* 580 Z's exceed the initial 512-byte buffer → realloc required */
    char big_msg[700];
    strcpy(big_msg, "X-Big: ");
    memset(big_msg + 7, 'Z', 580);
    strcpy(big_msg + 587, "\r\n\r\n");
    RAII_STRING char *val = mime_get_header(big_msg, "X-Big");
    ASSERT(val != NULL,
           "mime_get_header: 580-char value should not return NULL");
    ASSERT(strlen(val) == 580, "Long header value length mismatch");
}

/* ── mime_get_header: folded long value triggers realloc ─────────── */
static void test_mime_mime_get_header_folded_long_value_triggers(void) {
    /* 511 A's fill the buffer, then a folded continuation adds space+X.
     * When the fold handler tries to add the separator space, n+1==512==cap
     * → realloc is triggered inside the fold branch. */
    char fold_msg[700];
    strcpy(fold_msg, "X-Fold: ");       /* 8 chars */
    memset(fold_msg + 8, 'A', 511);     /* 511 A's */
    strcpy(fold_msg + 519, "\r\n X\r\n\r\n");
    RAII_STRING char *val = mime_get_header(fold_msg, "X-Fold");
    ASSERT(val != NULL,
           "mime_get_header: folded long value should not return NULL");
    ASSERT(strlen(val) == 513,
           "Folded long header value length mismatch (511 A + space + X)");
}

/* ── mime_get_html_part ─────────────────────────────────────────── */
static void test_mime_mime_get_html_part(void) {
    /* HTML-only message */
    {
        const char *html_msg =
            "Content-Type: text/html\r\n"
            "\r\n"
            "<html><body><b>Bold</b></body></html>";
        RAII_STRING char *html = mime_get_html_part(html_msg);
        ASSERT(html != NULL, "mime_get_html_part: html-only should not be NULL");
        ASSERT(strstr(html, "<b>Bold</b>") != NULL,
               "mime_get_html_part: html content present");
    }

    /* Plain-only message → NULL */
    {
        const char *plain_msg =
            "Content-Type: text/plain\r\n"
            "\r\n"
            "Plain only";
        RAII_STRING char *html = mime_get_html_part(plain_msg);
        ASSERT(html == NULL, "mime_get_html_part: plain-only should return NULL");
    }

    /* NULL input → NULL */
    ASSERT(mime_get_html_part(NULL) == NULL,
           "mime_get_html_part: NULL should return NULL");

    /* multipart/alternative with html part */
    {
        const char *alt_msg =
            "Content-Type: multipart/alternative; boundary=\"ALT\"\r\n"
            "\r\n"
            "--ALT\r\n"
            "Content-Type: text/plain\r\n"
            "\r\n"
            "Plain fallback\r\n"
            "--ALT\r\n"
            "Content-Type: text/html\r\n"
            "\r\n"
            "<p>HTML part</p>\r\n"
            "--ALT--\r\n";
        RAII_STRING char *html = mime_get_html_part(alt_msg);
        ASSERT(html != NULL, "mime_get_html_part: multipart/alt html should not be NULL");
        ASSERT(strstr(html, "<p>HTML part</p>") != NULL,
               "mime_get_html_part: multipart html content present");
    }

    /* multipart with unquoted boundary (covers html_from_multipart unquoted path) */
    {
        const char *unquoted_msg =
            "Content-Type: multipart/alternative; boundary=UNQUOTED\r\n"
            "\r\n"
            "--UNQUOTED\r\n"
            "Content-Type: text/html\r\n"
            "\r\n"
            "<b>unquoted</b>\r\n"
            "--UNQUOTED--\r\n";
        RAII_STRING char *html = mime_get_html_part(unquoted_msg);
        ASSERT(html != NULL, "mime_get_html_part: unquoted boundary not NULL");
        ASSERT(strstr(html, "<b>unquoted</b>") != NULL,
               "mime_get_html_part: unquoted boundary content present");
    }
}

/* multipart with no HTML parts → NULL (covers html_from_multipart return NULL) */
static void test_mime_multipart_html_parts_null_covers_html_from(void) {
    const char *no_html_msg =
        "Content-Type: multipart/mixed; boundary=\"NOHTML\"\r\n"
        "\r\n"
        "--NOHTML\r\n"
        "Content-Type: text/plain\r\n"
        "\r\n"
        "plain only\r\n"
        "--NOHTML--\r\n";
    RAII_STRING char *html = mime_get_html_part(no_html_msg);
    ASSERT(html == NULL, "mime_get_html_part: no-html multipart should return NULL");
}

/* ── mime_list_attachments: single base64 attachment ─────────────── */
static void test_mime_mime_list_attachments_single_base64_attachment(void) {
    /* "dGVzdA==" is base64 for "test" */
    const char *mime =
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/mixed; boundary=\"B001\"\r\n"
        "\r\n"
        "--B001\r\n"
        "Content-Type: text/plain\r\n"
        "\r\n"
        "Body\r\n"
        "--B001\r\n"
        "Content-Type: application/octet-stream; name=\"file.bin\"\r\n"
        "Content-Disposition: attachment; filename=\"file.bin\"\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "\r\n"
        "dGVzdA==\r\n"
        "--B001--\r\n";

    int count = 0;
    MimeAttachment *list = mime_list_attachments(mime, &count);
    ASSERT(list != NULL, "list_attachments: not NULL");
    ASSERT(count == 1, "list_attachments: count=1");
    if (list && count > 0) {
        ASSERT(strcmp(list[0].filename, "file.bin") == 0,
               "list_attachments: filename is file.bin");
        ASSERT(list[0].data != NULL, "list_attachments: data not NULL");
    }
    mime_free_attachments(list, count);
}

/* ── EMAIL-78: later sub-parts keep their first header lines ─────── */
static void test_mime_email_78_later_sub_parts_keep_their_first(void) {
    /* Long boundary, three parts: the second and third part must be
     * parsed from their first header line.  "/9j/4A==" is the base64 of
     * the JPEG magic FF D8 FF E0. */
    const char *mime =
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/mixed; boundary=\"EdoMail6acdce82_327b23c6_736d\"\r\n"
        "\r\n"
        "--EdoMail6acdce82_327b23c6_736d\r\n"
        "Content-Type: multipart/alternative; boundary=\"ALT\"\r\n"
        "\r\n"
        "--ALT\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n"
        "\r\n"
        "plain\r\n"
        "--ALT\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "\r\n"
        "<p>html</p>\r\n"
        "--ALT--\r\n"
        "--EdoMail6acdce82_327b23c6_736d\r\n"
        "Content-Type: image/jpeg; name=\"IMG_1.jpg\"\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "Content-Disposition: attachment; filename=\"IMG_1.jpg\"\r\n"
        "\r\n"
        "/9j/4A==\r\n"
        "--EdoMail6acdce82_327b23c6_736d\r\n"
        "Content-Type: application/pdf; name=\"doc.pdf\"\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "Content-Disposition: attachment; filename=\"doc.pdf\"\r\n"
        "\r\n"
        "dGVzdA==\r\n"
        "--EdoMail6acdce82_327b23c6_736d--\r\n";

    int count = 0;
    MimeAttachment *list = mime_list_attachments(mime, &count);
    ASSERT(count == 2, "EMAIL-78: two attachments after the first part");
    if (list && count == 2) {
        ASSERT(strcmp(list[0].filename, "IMG_1.jpg") == 0,
               "EMAIL-78: first attachment name kept");
        ASSERT(strncmp(list[0].content_type, "image/jpeg", 10) == 0,
               "EMAIL-78: content type of later part kept");
        ASSERT(list[0].size == 4 &&
               memcmp(list[0].data, "\xff\xd8\xff\xe0", 4) == 0,
               "EMAIL-78: base64 of later part is decoded");
        ASSERT(strcmp(list[1].filename, "doc.pdf") == 0 &&
               list[1].size == 4 &&
               memcmp(list[1].data, "test", 4) == 0,
               "EMAIL-78: third part decoded too");
    }
    mime_free_attachments(list, count);
}

static void test_mime_hello_world(void) {
    /* Text body in the second part, long boundary: the part's own
     * Content-Type line must not be dropped. */
    const char *mime =
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/mixed; boundary=\"EdoMail6acdce82_327b23c6_736d\"\r\n"
        "\r\n"
        "--EdoMail6acdce82_327b23c6_736d\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "\r\n"
        "dGVzdA==\r\n"
        "--EdoMail6acdce82_327b23c6_736d\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "\r\n"
        "SGVsbG8gd29ybGQ=\r\n"
        "--EdoMail6acdce82_327b23c6_736d--\r\n";
    RAII_STRING char *text = mime_get_text_body(mime);
    ASSERT(text != NULL && strstr(text, "Hello world") != NULL,
           "EMAIL-78: text body of a later part is decoded");
}

/* ── mime_list_attachments: NULL input ───────────────────────────── */
static void test_mime_mime_list_attachments_null_input(void) {
    int count = -1;
    MimeAttachment *list = mime_list_attachments(NULL, &count);
    ASSERT(list == NULL, "list_attachments: NULL msg returns NULL");
    ASSERT(count == 0, "list_attachments: NULL msg sets count=0");
}

/* ── mime_list_attachments: plain text — no attachments ──────────── */
static void test_mime_mime_list_attachments_plain_text_attachments(void) {
    const char *plain = "Content-Type: text/plain\r\n\r\nHello";
    int count = 0;
    MimeAttachment *list = mime_list_attachments(plain, &count);
    ASSERT(count == 0, "no attachments: count=0");
    mime_free_attachments(list, count);
}

/* ── mime_list_attachments: quoted filename ───────────────────────── */
static void test_mime_mime_list_attachments_quoted_filename(void) {
    const char *mime_q =
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/mixed; boundary=\"B002\"\r\n"
        "\r\n"
        "--B002\r\n"
        "Content-Type: application/pdf; name=\"quoted file.pdf\"\r\n"
        "Content-Disposition: attachment; filename=\"quoted file.pdf\"\r\n"
        "\r\n"
        "data\r\n"
        "--B002--\r\n";
    int count2 = 0;
    MimeAttachment *list2 = mime_list_attachments(mime_q, &count2);
    ASSERT(count2 == 1, "quoted filename: count=1");
    if (list2 && count2 > 0)
        ASSERT(strstr(list2[0].filename, "quoted") != NULL,
               "quoted filename: name contains 'quoted'");
    mime_free_attachments(list2, count2);
}

/* ── mime_list_attachments: multiple attachments ─────────────────── */
static void test_mime_mime_list_attachments_multiple_attachments(void) {
    const char *mime2 =
        "Content-Type: multipart/mixed; boundary=\"B003\"\r\n"
        "\r\n"
        "--B003\r\n"
        "Content-Type: application/pdf; name=\"doc.pdf\"\r\n"
        "Content-Disposition: attachment; filename=\"doc.pdf\"\r\n"
        "\r\n"
        "pdfdata\r\n"
        "--B003\r\n"
        "Content-Type: image/png; name=\"img.png\"\r\n"
        "Content-Disposition: attachment; filename=\"img.png\"\r\n"
        "\r\n"
        "imgdata\r\n"
        "--B003--\r\n";
    int cnt = 0;
    MimeAttachment *ml = mime_list_attachments(mime2, &cnt);
    ASSERT(cnt == 2, "multi attachments: count=2");
    mime_free_attachments(ml, cnt);
}

/* ── mime_save_attachment: write decoded content to disk ─────────── */
static void test_mime_mime_save_attachment_write_decoded_content(void) {
    /* base64 "dGVzdA==" = "test" (4 bytes) */
    const char *mime3 =
        "Content-Type: multipart/mixed; boundary=\"B004\"\r\n"
        "\r\n"
        "--B004\r\n"
        "Content-Type: application/octet-stream; name=\"save.bin\"\r\n"
        "Content-Disposition: attachment; filename=\"save.bin\"\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "\r\n"
        "dGVzdA==\r\n"
        "--B004--\r\n";

    int cnt3 = 0;
    MimeAttachment *list3 = mime_list_attachments(mime3, &cnt3);
    ASSERT(cnt3 == 1, "save_attachment: list count=1");
    if (list3 && cnt3 > 0) {
        char tmpdir[PATH_MAX];
        char *dir = test_mkdtemp(tmpdir, sizeof(tmpdir), "mime_test");
        ASSERT(dir != NULL, "save_attachment: mkdtemp succeeded");
        if (dir) {
            char path[256];
            snprintf(path, sizeof(path), "%s/%s", dir, list3[0].filename);
            int saved = mime_save_attachment(&list3[0], path);
            ASSERT(saved == 0, "save_attachment: returns 0");
            ASSERT(access(path, F_OK) == 0, "save_attachment: file exists");
            unlink(path);
            rmdir(dir);
        }
    }
    mime_free_attachments(list3, cnt3);
}

/* ── mime_save_attachment: NULL inputs ───────────────────────────── */
static void test_mime_mime_save_attachment_null_inputs(void) {
    int rc_null = mime_save_attachment(NULL, TP("irrelevant"));
    ASSERT(rc_null == -1, "save_attachment: NULL att returns -1");
}

/* ── mime_list_attachments: explicit attachment, no filename → auto-name */
static void test_mime_mime_list_attachments_explicit_attachment(void) {
    const char *mime4 =
        "Content-Type: multipart/mixed; boundary=\"B005\"\r\n"
        "\r\n"
        "--B005\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Disposition: attachment\r\n"
        "\r\n"
        "binarydata\r\n"
        "--B005--\r\n";
    int cnt4 = 0;
    MimeAttachment *list4 = mime_list_attachments(mime4, &cnt4);
    ASSERT(cnt4 == 1, "auto-name attachment: count=1");
    if (list4 && cnt4 > 0)
        ASSERT(list4[0].filename != NULL, "auto-name attachment: filename not NULL");
    mime_free_attachments(list4, cnt4);
}

/* ── mime_list_attachments: unquoted boundary ─────────────────────── */
static void test_mime_mime_list_attachments_unquoted_boundary(void) {
    const char *mime5 =
        "Content-Type: multipart/mixed; boundary=UBND\r\n"
        "\r\n"
        "--UBND\r\n"
        "Content-Type: application/zip; name=\"archive.zip\"\r\n"
        "Content-Disposition: attachment; filename=\"archive.zip\"\r\n"
        "\r\n"
        "zipdata\r\n"
        "--UBND--\r\n";
    int cnt5 = 0;
    MimeAttachment *list5 = mime_list_attachments(mime5, &cnt5);
    ASSERT(cnt5 == 1, "unquoted boundary attachment: count=1");
    if (list5 && cnt5 > 0)
        ASSERT(strcmp(list5[0].filename, "archive.zip") == 0,
               "unquoted boundary attachment: filename correct");
    mime_free_attachments(list5, cnt5);
}

/* ── extract_param: unquoted value (lines 590-595) ───────────────── */
/* A Content-Disposition with unquoted filename triggers the unquoted
 * extraction path in extract_param. */
static void test_mime_extract_param_unquoted_value_590_595(void) {
    const char *mime6 =
        "Content-Type: multipart/mixed; boundary=\"B006\"\r\n"
        "\r\n"
        "--B006\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Disposition: attachment; filename=unquoted.bin\r\n"
        "\r\n"
        "binarydata\r\n"
        "--B006--\r\n";
    int cnt6 = 0;
    MimeAttachment *list6 = mime_list_attachments(mime6, &cnt6);
    ASSERT(cnt6 == 1, "unquoted filename param: count=1");
    if (list6 && cnt6 > 0)
        ASSERT(strcmp(list6[0].filename, "unquoted.bin") == 0,
               "unquoted filename param: name correct");
    mime_free_attachments(list6, cnt6);
}

/* ── collect_parts: text/plain with name= but no attachment disp
 *    → body part, skip (lines 715-718) ───────────────────────────── */
static void test_mime_collect_parts_text_plain_name_but_attachment(void) {
    /* text/plain with a name parameter but Content-Disposition: inline
     * (not "attachment") → should be treated as a body part, not an
     * attachment.  count must be 0. */
    const char *mime7 =
        "Content-Type: multipart/mixed; boundary=\"B007\"\r\n"
        "\r\n"
        "--B007\r\n"
        "Content-Type: text/plain; name=readme.txt\r\n"
        "Content-Disposition: inline\r\n"
        "\r\n"
        "inline text\r\n"
        "--B007--\r\n";
    int cnt7 = 0;
    MimeAttachment *list7 = mime_list_attachments(mime7, &cnt7);
    ASSERT(cnt7 == 0, "text/plain name= no attachment disp: count=0");
    mime_free_attachments(list7, cnt7);
}

/* ── collect_parts: text/html with name= but no attachment disp
 *    → body part, skip (hits text/html branch of || on line 716) ─── */
static void test_mime_collect_parts_text_html_name_but_attachment(void) {
    const char *mime7b =
        "Content-Type: multipart/mixed; boundary=\"B007B\"\r\n"
        "\r\n"
        "--B007B\r\n"
        "Content-Type: text/html; name=page.html\r\n"
        "Content-Disposition: inline\r\n"
        "\r\n"
        "<p>inline html</p>\r\n"
        "--B007B--\r\n";
    int cnt7b = 0;
    MimeAttachment *list7b = mime_list_attachments(mime7b, &cnt7b);
    ASSERT(cnt7b == 0, "text/html name= no attachment disp: count=0");
    mime_free_attachments(list7b, cnt7b);
}

/* ── collect_parts: no body separator → early return (lines 724-725) */
static void test_mime_collect_parts_body_separator_early_return_724(void) {
    /* An attachment part that has no blank line (no body separator) —
     * body_start() returns NULL → collect_parts returns without adding. */
    const char *mime8 =
        "Content-Type: multipart/mixed; boundary=\"B008\"\r\n"
        "\r\n"
        "--B008\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Disposition: attachment; filename=noseq.bin\r\n"
        "--B008--\r\n";
    int cnt8 = 0;
    MimeAttachment *list8 = mime_list_attachments(mime8, &cnt8);
    ASSERT(cnt8 == 0, "attachment no body separator: count=0");
    mime_free_attachments(list8, cnt8);
}

/* ── mime_decode_words: realloc when decoded output exceeds cap
 *    (lines 429-432) ───────────────────────────────────────────────── */
static void test_mime_mime_decode_words_realloc_when_decoded_output(void) {
    /* Build a subject with two back-to-back encoded words whose combined
     * decoded length exceeds the initial cap (vlen*4+1 where vlen is the
     * input length).  We achieve this by using a B-encoded word that
     * decodes to a longer string than the encoded representation. */

    /* 60 'A's base64-encoded = "QUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFA"
     * Actually, base64 of N bytes = ceil(N/3)*4 chars, so 60 bytes → 80 chars.
     * The encoded word =?utf-8?B?...?= has 88 chars.
     * After the first word the cap shrinks; the second word reuses the same
     * to overflow.  Simpler: use a single short header but make vlen small
     * by wrapping in a very short value parameter to mime_decode_words. */

    /* A 48-byte payload base64-encodes to 64 chars.
     * Input to mime_decode_words:  "=?utf-8?B?<64-char-b64>?="
     * vlen = 2+5+1+64+2 = 74 chars.  Initial cap = 74*4+1 = 297.
     * Decoded output = 48 bytes.  297 > 48 so no realloc yet.
     *
     * Two consecutive encoded words:  vlen = 2*(74+1) = 150.
     * cap = 150*4+1 = 601.  Both decode to 48 bytes = 96 total.  Still fits.
     *
     * To force realloc we need dlen > cap - n, i.e. decoded output larger
     * than the initial cap estimate.  cap = vlen*4+1.  For a B-encoded word
     * the decoded length equals the base64 input size * 3/4.  We need:
     *   (encoded_text_len * 3 / 4) > vlen * 4
     * which means the encoded text must be about 5.3× the total wrapper length.
     * That cannot happen with normal base64.
     *
     * The realloc branch is genuinely hard to reach with valid UTF-8 input.
     * Instead, we test via many concatenated short encoded words so that
     * the cumulative n approaches and then exceeds cap during a late word. */

    /* Create a value whose first encoded word already decodes near cap. */
    /* 300 'X' chars base64-encoded = 400 chars.
     * Wrapper: "=?utf-8?B?" + 400 + "?=" = 410 chars.
     * vlen = 410.  cap = 410*4+1 = 1641.
     * decoded = 300.  n = 300.
     * Second word: same → n = 600.  Still < 1641.
     *
     * We need at least 5 such words to exceed cap (5*300 = 1500 < 1641).
     * Use 6 words: n = 1800 > 1641 → realloc triggered on 6th word. */

    /* 300 bytes of 'X' */
    char payload[301];
    memset(payload, 'X', 300);
    payload[300] = '\0';

    /* base64-encode payload into b64buf */
    static const char b64chars[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char b64buf[401];
    size_t bi = 0;
    for (int i = 0; i < 300; i += 3) {
        unsigned int grp = ((unsigned char)payload[i]   << 16) |
                           ((unsigned char)payload[i+1] <<  8) |
                            (unsigned char)payload[i+2];
        b64buf[bi++] = b64chars[(grp >> 18) & 0x3F];
        b64buf[bi++] = b64chars[(grp >> 12) & 0x3F];
        b64buf[bi++] = b64chars[(grp >>  6) & 0x3F];
        b64buf[bi++] = b64chars[(grp      ) & 0x3F];
    }
    b64buf[bi] = '\0';

    /* Build 6 adjacent encoded words (no space between them = adjacent,
     * so whitespace-stripping logic does not drop them). */
    char many_words[4096];
    int pos = 0;
    for (int w = 0; w < 6; w++) {
        pos += snprintf(many_words + pos, sizeof(many_words) - (size_t)pos,
                        "=?utf-8?B?%s?=", b64buf);
    }

    RAII_STRING char *r = mime_decode_words(many_words);
    ASSERT(r != NULL, "mime_decode_words realloc: not NULL");
    /* Each word decodes to 300 X's; 6 words = 1800 X's */
    ASSERT(strlen(r) == 1800,
           "mime_decode_words realloc: total length = 1800");
}

/* ── mime_get_dmarc_status ──────────────────────────────────────── */
static void test_mime_mime_get_dmarc_status(void) {
    ASSERT(mime_get_dmarc_status(NULL) == 0,
           "dmarc_status: NULL → 0");
    ASSERT(mime_get_dmarc_status("") == 0,
           "dmarc_status: empty → 0");
    ASSERT(mime_get_dmarc_status("spf=pass smtp.mailfrom=example.com") == 0,
           "dmarc_status: no dmarc token → 0");
    ASSERT(mime_get_dmarc_status("dmarc=pass") == 1,
           "dmarc_status: dmarc=pass → 1");
    ASSERT(mime_get_dmarc_status("DMARC=PASS") == 1,
           "dmarc_status: DMARC=PASS case-insensitive → 1");
    ASSERT(mime_get_dmarc_status("dmarc=fail") == -1,
           "dmarc_status: dmarc=fail → -1");
    ASSERT(mime_get_dmarc_status("spf=pass dmarc=pass dkim=pass") == 1,
           "dmarc_status: embedded dmarc=pass → 1");
    ASSERT(mime_get_dmarc_status("spf=pass dmarc=fail dkim=none") == -1,
           "dmarc_status: embedded dmarc=fail → -1");
    {
        /* Full realistic Authentication-Results header value */
        const char *ar = "mx.google.com;\n"
                         "       dkim=pass header.i=@example.com;\n"
                         "       spf=pass smtp.mailfrom=example.com;\n"
                         "       dmarc=pass (p=REJECT sp=REJECT dis=NONE)"
                         " header.from=example.com";
        ASSERT(mime_get_dmarc_status(ar) == 1,
               "dmarc_status: realistic AR header with dmarc=pass → 1");
    }
    {
        const char *ar = "mx.example.net;\n"
                         "       dmarc=fail (p=REJECT) header.from=spoofed.com";
        ASSERT(mime_get_dmarc_status(ar) == -1,
               "dmarc_status: realistic AR header with dmarc=fail → -1");
    }
    /* temperror returns -2 (transient — must not be cached as checked) */
    ASSERT(mime_get_dmarc_status("dmarc=temperror") == -2,
           "dmarc_status: dmarc=temperror → -2");
    ASSERT(mime_get_dmarc_status("DMARC=TEMPERROR") == -2,
           "dmarc_status: DMARC=TEMPERROR case-insensitive → -2");
    ASSERT(mime_get_dmarc_status("spf=pass dmarc=temperror dkim=fail") == -2,
           "dmarc_status: embedded dmarc=temperror → -2");
    /* permerror and none are permanent → 0, not -2 */
    ASSERT(mime_get_dmarc_status("dmarc=permerror") == 0,
           "dmarc_status: dmarc=permerror → 0 (permanent, cached)");
    ASSERT(mime_get_dmarc_status("dmarc=none") == 0,
           "dmarc_status: dmarc=none → 0 (permanent, cached)");
}

/* ── mime_describe_dmarc ────────────────────────────────────────── */
static void test_mime_mime_describe_dmarc(void) {
    {
        RAII_STRING char *d = mime_describe_dmarc(NULL);
        ASSERT(d && strstr(d, "no Authentication-Results"),
               "describe_dmarc: NULL → mentions no Authentication-Results");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("spf=pass smtp.mailfrom=x.com");
        ASSERT(d && strstr(d, "no dmarc entry"),
               "describe_dmarc: no dmarc token → no dmarc entry");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("dmarc=pass header.from=good.com");
        ASSERT(d && strncmp(d, "Pass", 4) == 0,
               "describe_dmarc: dmarc=pass starts with Pass");
        ASSERT(d && strstr(d, "good.com"),
               "describe_dmarc: dmarc=pass includes header.from domain");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("dmarc=pass");
        ASSERT(d && strcmp(d, "Pass") == 0,
               "describe_dmarc: dmarc=pass no header.from → exactly Pass");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc(
            "mx.google.com; dmarc=fail (p=REJECT sp=REJECT dis=NONE) header.from=evil.com");
        ASSERT(d && strstr(d, "reject"),
               "describe_dmarc: dmarc=fail p=REJECT → mentions reject");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("dmarc=fail (p=QUARANTINE)");
        ASSERT(d && strstr(d, "quarantine"),
               "describe_dmarc: dmarc=fail p=QUARANTINE → mentions quarantine");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("dmarc=fail (p=NONE)");
        ASSERT(d && strstr(d, "none"),
               "describe_dmarc: dmarc=fail p=NONE → mentions none");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("dmarc=fail");
        ASSERT(d && strncmp(d, "Fail", 4) == 0,
               "describe_dmarc: dmarc=fail no policy → starts with Fail");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("dmarc=none");
        ASSERT(d && strstr(d, "no DMARC policy"),
               "describe_dmarc: dmarc=none → no DMARC policy");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("dmarc=bestguesspass");
        ASSERT(d && strstr(d, "Best-guess"),
               "describe_dmarc: dmarc=bestguesspass → Best-guess");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("dmarc=temperror");
        ASSERT(d && strstr(d, "Temporary error"),
               "describe_dmarc: dmarc=temperror → Temporary error");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("dmarc=permerror");
        ASSERT(d && strstr(d, "Permanent error"),
               "describe_dmarc: dmarc=permerror → Permanent error");
    }
    {
        RAII_STRING char *d = mime_describe_dmarc("dmarc=unknown42");
        ASSERT(d && strstr(d, "Unknown"),
               "describe_dmarc: unknown result → Unknown");
    }
}

/* ── EMAIL-298: no terminal escape from body or attachment name ──── */
static void test_mime_email_298_terminal_escape_from_body_or(void) {
    const char *mime =
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/mixed; boundary=\"B298\"\r\n"
        "\r\n"
        "--B298\r\n"
        "Content-Type: text/plain\r\n"
        "Content-Transfer-Encoding: quoted-printable\r\n"
        "\r\n"
        "Hello =1B]52;c;ZWNobyBoaQ==3D=07 =1B[2J world =C2=9B31m\r\n"
        "--B298\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Disposition: attachment; filename=\"=?utf-8?Q?a=1B[2Jb?=\"\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "\r\n"
        "dGVzdA==\r\n"
        "--B298--\r\n";
    char *body = mime_get_text_body(mime);
    ASSERT(body != NULL, "EMAIL-298: body not NULL");
    if (body) {
        ASSERT(strchr(body, 0x1b) == NULL, "EMAIL-298: body has no ESC");
        ASSERT(strchr(body, 0x07) == NULL, "EMAIL-298: body has no BEL");
        ASSERT(strstr(body, "\xc2\x9b") == NULL, "EMAIL-298: body has no C1");
        ASSERT(strstr(body, "world") != NULL, "EMAIL-298: text kept");
    }
    free(body);
    int count = 0;
    MimeAttachment *list = mime_list_attachments(mime, &count);
    ASSERT(list != NULL && count == 1, "EMAIL-298: one attachment");
    if (list && count == 1 && list[0].filename)
        ASSERT(strchr(list[0].filename, 0x1b) == NULL, "EMAIL-298: name has no ESC");
    mime_free_attachments(list, count);
}

void test_mime_util(void) {
    RUN_TEST(test_mime_mime_get_header);
    RUN_TEST(test_mime_mime_get_text_body_plain_text);
    RUN_TEST(test_mime_mime_get_text_body_base64);
    RUN_TEST(test_mime_mime_get_text_body_quoted_printable);
    RUN_TEST(test_mime_mime_get_text_body_html_fallback);
    RUN_TEST(test_mime_mime_get_text_body_multipart);
    RUN_TEST(test_mime_email_299_deeply_nested_multipart_must_not);
    RUN_TEST(test_mime_email_380_one_part_walk_for_text_html_attachments);
    RUN_TEST(test_mime_mime_decode_words);
    RUN_TEST(test_mime_mime_extract_imap_literal);
    RUN_TEST(test_mime_mime_format_date);
    RUN_TEST(test_mime_qp_soft_break_r_n);
    RUN_TEST(test_mime_body_start_lf_only_separator);
    RUN_TEST(test_mime_body_start_separator_returns_null);
    RUN_TEST(test_mime_extract_charset_unquoted_value);
    RUN_TEST(test_mime_extract_charset_quoted_value);
    RUN_TEST(test_mime_extract_charset_rfc_2045_allows_lwsp_around);
    RUN_TEST(test_mime_mimetextinfo_charset_handling_must_be_visible);
    RUN_TEST(test_mime_extract_charset_must_not_match_different);
    RUN_TEST(test_mime_extract_charset_empty_quoted_value_null_p);
    RUN_TEST(test_mime_charset_utf8_iso_8859_1_body_iconv);
    RUN_TEST(test_mime_text_from_multipart_unquoted_boundary);
    RUN_TEST(test_mime_text_from_multipart_two_non_text_parts);
    RUN_TEST(test_mime_mime_decode_words_iso_8859_1_encoded_word);
    RUN_TEST(test_mime_mime_decode_words_unknown_charset_raw_bytes);
    RUN_TEST(test_mime_mime_extract_imap_literal_content_shorter_than);
    RUN_TEST(test_mime_mime_get_header_long_value_triggers_realloc);
    RUN_TEST(test_mime_mime_get_header_folded_long_value_triggers);
    RUN_TEST(test_mime_mime_get_html_part);
    RUN_TEST(test_mime_multipart_html_parts_null_covers_html_from);
    RUN_TEST(test_mime_mime_list_attachments_single_base64_attachment);
    RUN_TEST(test_mime_email_78_later_sub_parts_keep_their_first);
    RUN_TEST(test_mime_hello_world);
    RUN_TEST(test_mime_mime_list_attachments_null_input);
    RUN_TEST(test_mime_mime_list_attachments_plain_text_attachments);
    RUN_TEST(test_mime_mime_list_attachments_quoted_filename);
    RUN_TEST(test_mime_mime_list_attachments_multiple_attachments);
    RUN_TEST(test_mime_mime_save_attachment_write_decoded_content);
    RUN_TEST(test_mime_mime_save_attachment_null_inputs);
    RUN_TEST(test_mime_mime_list_attachments_explicit_attachment);
    RUN_TEST(test_mime_mime_list_attachments_unquoted_boundary);
    RUN_TEST(test_mime_extract_param_unquoted_value_590_595);
    RUN_TEST(test_mime_collect_parts_text_plain_name_but_attachment);
    RUN_TEST(test_mime_collect_parts_text_html_name_but_attachment);
    RUN_TEST(test_mime_collect_parts_body_separator_early_return_724);
    RUN_TEST(test_mime_mime_decode_words_realloc_when_decoded_output);
    RUN_TEST(test_mime_mime_get_dmarc_status);
    RUN_TEST(test_mime_mime_describe_dmarc);
    RUN_TEST(test_mime_email_298_terminal_escape_from_body_or);
}
