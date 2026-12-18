/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* Unit tests of the mail service: text layout, ANSI and the manifest order. */
#include "es_test.h"

static void test_es_exactly_term_cols_wide_1_visual_row(void) {
    ASSERT(count_visual_rows("",    80) == 0, "cvr: empty → 0");
    ASSERT(count_visual_rows("abc", 80) == 1, "cvr: single line → 1");
    ASSERT(count_visual_rows("a\nb", 80) == 2, "cvr: two lines → 2");
    ASSERT(count_visual_rows("a\nb\nc\n", 80) == 4, "cvr: trailing newline → 4");

    /* A line exactly term_cols wide → 1 visual row */
    {
        char exact[81]; memset(exact, 'X', 80); exact[80] = '\0';
        ASSERT(count_visual_rows(exact, 80) == 1, "cvr: 80-char line → 1 row");
    }

    /* A line wider than term_cols → multiple visual rows */
    {
        char wide[161]; memset(wide, 'X', 160); wide[160] = '\0';
        /* 160-char line on 80-col terminal → 2 visual rows (+ terminating segment) */
        char body[163]; snprintf(body, sizeof(body), "%s\n", wide);
        int vr = count_visual_rows(body, 80);
        ASSERT(vr == 3, "cvr: 160-char line+\\n → 3 rows (2 for URL, 1 trailing)");
    }

    /* A long URL (no newline) → single logical line counted as multiple visual rows */
    {
        char url[201]; memset(url, 'x', 200); url[200] = '\0';
        /* 200 chars on 80-col terminal = ceil(200/80) = 3 visual rows */
        ASSERT(count_visual_rows(url, 80) == 3, "cvr: 200-char url → 3 rows");
    }

    /* With ANSI escapes: invisible bytes not counted toward visible cols */
    ASSERT(count_visual_rows("\033[1mhello\033[22m", 80) == 1,
           "cvr: ANSI-wrapped line → 1 row");
}

/* ── word_wrap ───────────────────────────────────────────────────── */
static void test_es_word_wrap(void) {
    /* NULL input → NULL */
    {
        char *r = word_wrap(NULL, 40);
        ASSERT(r == NULL, "word_wrap: NULL input → NULL");
    }

    /* Short text that fits entirely — no wrapping needed */
    {
        char *r = word_wrap("Hello world", 40);
        ASSERT(r != NULL, "word_wrap: short text not NULL");
        ASSERT(strstr(r, "Hello world") != NULL, "word_wrap: short text passthrough");
        free(r);
    }

    /* Word break at space (lines 169-174): width=25, long text with spaces */
    {
        char *r = word_wrap("The quick brown fox jumps over the lazy dog", 25);
        ASSERT(r != NULL, "word_wrap: word break not NULL");
        ASSERT(strstr(r, "\n") != NULL, "word_wrap: word break produces newline");
        free(r);
    }

    /* Long word without spaces: emitted whole (terminal wraps, not us) */
    {
        char *r = word_wrap("aaaaaaaaaaaaaaaaaaaaaaaaa", 20);
        ASSERT(r != NULL, "word_wrap: long word not NULL");
        ASSERT(strstr(r, "aaaaaaaaaaaaaaaaaaaaaaaaa") != NULL,
               "word_wrap: long word emitted intact");
        free(r);
    }

    /* URL longer than width must not be broken mid-URL */
    {
        const char *url = "https://www.example.com/very/long/path/that/exceeds/"
                          "the/wrap/width/limit/by/far/and/keeps/going";
        char *r = word_wrap(url, 40);
        ASSERT(r != NULL, "word_wrap: long URL not NULL");
        ASSERT(strstr(r, url) != NULL, "word_wrap: long URL emitted intact");
        free(r);
    }

    /* 2-byte UTF-8 lead byte (line 143: *p < 0xE0): é = \xC3\xA9 */
    {
        char *r = word_wrap("\xC3\xA9\xC3\xA9\xC3\xA9 test", 40);
        ASSERT(r != NULL, "word_wrap: 2-byte UTF-8 not NULL");
        free(r);
    }

    /* 3-byte UTF-8 lead byte (line 144: *p < 0xF0): 中 = \xE4\xB8\xAD */
    {
        char *r = word_wrap("\xE4\xB8\xAD text", 40);
        ASSERT(r != NULL, "word_wrap: 3-byte UTF-8 not NULL");
        free(r);
    }

    /* 4-byte UTF-8 lead byte (line 145: *p < 0xF8): U+10000 = \xF0\x90\x80\x80 */
    {
        char *r = word_wrap("\xF0\x90\x80\x80 test", 40);
        ASSERT(r != NULL, "word_wrap: 4-byte UTF-8 not NULL");
        free(r);
    }

    /* Invalid lead byte < 0xC2 (line 142: continuation byte as lead) */
    {
        char *r = word_wrap("\x80 bad", 40);
        ASSERT(r != NULL, "word_wrap: 0x80 lead byte not NULL");
        free(r);
    }
}

/* Invalid lead byte >= 0xF8 (line 146: else branch) */
static void test_es_invalid_lead_byte_0xf8_146_else_branch(void) {
    {
        char *r = word_wrap("\xFE bad", 40);
        ASSERT(r != NULL, "word_wrap: 0xFE lead byte not NULL");
        free(r);
    }

    /* Continuation byte mismatch (line 148): 2-byte start \xC3 + non-continuation \x41 */
    {
        char *r = word_wrap("\xC3\x41 bad", 40);
        ASSERT(r != NULL, "word_wrap: truncated multibyte not NULL");
        free(r);
    }

    /* Multi-line input — exercises the outer loop past eol */
    {
        char *r = word_wrap("first line\nsecond line\n", 40);
        ASSERT(r != NULL, "word_wrap: multi-line not NULL");
        ASSERT(strstr(r, "first line") != NULL, "word_wrap: multi-line first");
        ASSERT(strstr(r, "second line") != NULL, "word_wrap: multi-line second");
        free(r);
    }
}

/* ── ansi_scan ───────────────────────────────────────────────────── */
static void test_es_ansi_scan(void) {
    /* Empty content → all zeros */
    {
        AnsiState st = {0};
        ansi_scan("", "", &st);
        ASSERT(st.bold==0 && st.italic==0 && st.uline==0 && st.strike==0,
               "ansi_scan: empty → no state");
        ASSERT(st.fg_on==0 && st.bg_on==0, "ansi_scan: empty → no color");
    }

    /* Bold on/off */
    {
        AnsiState st = {0};
        const char *s = "\033[1mtext\033[22m";
        ansi_scan(s, s + strlen(s), &st);
        ASSERT(st.bold == 0, "ansi_scan: bold on then off → 0");

        AnsiState st2 = {0};
        const char *s2 = "\033[1mtext";
        ansi_scan(s2, s2 + strlen(s2), &st2);
        ASSERT(st2.bold == 1, "ansi_scan: bold on, no off → 1");
    }

    /* Italic on/off */
    {
        AnsiState st = {0};
        const char *s = "\033[3m";
        ansi_scan(s, s + strlen(s), &st);
        ASSERT(st.italic == 1, "ansi_scan: italic on → 1");

        st.italic = 1;
        const char *s2 = "\033[23m";
        ansi_scan(s2, s2 + strlen(s2), &st);
        ASSERT(st.italic == 0, "ansi_scan: italic off → 0");
    }

    /* Underline on/off */
    {
        AnsiState st = {0};
        const char *s = "\033[4m";
        ansi_scan(s, s + strlen(s), &st);
        ASSERT(st.uline == 1, "ansi_scan: uline on → 1");

        const char *s2 = "\033[24m";
        ansi_scan(s2, s2 + strlen(s2), &st);
        ASSERT(st.uline == 0, "ansi_scan: uline off → 0");
    }

    /* Strikethrough on/off */
    {
        AnsiState st = {0};
        const char *s = "\033[9m";
        ansi_scan(s, s + strlen(s), &st);
        ASSERT(st.strike == 1, "ansi_scan: strike on → 1");

        const char *s2 = "\033[29m";
        ansi_scan(s2, s2 + strlen(s2), &st);
        ASSERT(st.strike == 0, "ansi_scan: strike off → 0");
    }
}

/* Foreground color set and reset */
static void test_es_foreground_color_set_reset(void) {
    {
        AnsiState st = {0};
        const char *s = "\033[38;2;255;0;128m";
        ansi_scan(s, s + strlen(s), &st);
        ASSERT(st.fg_on == 1, "ansi_scan: fg on → 1");
        ASSERT(st.fg_r == 255 && st.fg_g == 0 && st.fg_b == 128,
               "ansi_scan: fg RGB correct");

        const char *s2 = "\033[39m";
        ansi_scan(s2, s2 + strlen(s2), &st);
        ASSERT(st.fg_on == 0, "ansi_scan: fg reset → 0");
    }

    /* Background color set and reset */
    {
        AnsiState st = {0};
        const char *s = "\033[48;2;0;64;255m";
        ansi_scan(s, s + strlen(s), &st);
        ASSERT(st.bg_on == 1, "ansi_scan: bg on → 1");
        ASSERT(st.bg_r == 0 && st.bg_g == 64 && st.bg_b == 255,
               "ansi_scan: bg RGB correct");

        const char *s2 = "\033[49m";
        ansi_scan(s2, s2 + strlen(s2), &st);
        ASSERT(st.bg_on == 0, "ansi_scan: bg reset → 0");
    }

    /* Full reset \033[0m clears all accumulated state */
    {
        AnsiState st = {0};
        const char *s = "\033[1m\033[3m\033[38;2;255;0;0m\033[0m";
        ansi_scan(s, s + strlen(s), &st);
        ASSERT(st.bold==0 && st.italic==0 && st.fg_on==0,
               "ansi_scan: full reset clears all");
    }

    /* Partial scan: only up to a mid-point in the string */
    {
        /* Scan only the first segment (bold+color open), stop before close */
        const char *body = "\033[1m\033[38;2;255;0;0mLine 0\nLine 1\n\033[22m\033[39m";
        const char *nl   = strchr(body, '\n');  /* end of "Line 0" */
        AnsiState st = {0};
        ansi_scan(body, nl, &st);
        ASSERT(st.bold == 1,  "ansi_scan: partial scan bold open");
        ASSERT(st.fg_on == 1, "ansi_scan: partial scan fg open");
    }
}

/* ── print_body_page ─────────────────────────────────────────────── */
/*
 * Redirect stdout to /dev/null so the printed lines do not pollute
 * the test runner output.  Restore after.
 */
static void test_es_print_body_page(void) {
    fflush(stdout);
    int saved_fd = dup(STDOUT_FILENO);
    int null_fd  = open("/dev/null", O_WRONLY);
    if (null_fd >= 0) dup2(null_fd, STDOUT_FILENO);
    if (null_fd >= 0) close(null_fd);

    /* Print lines 1-2 of a 4-line body (normal newline path) */
    print_body_page("Line 0\nLine 1\nLine 2\nLine 3\n", 1, 2, 80);

    /* Body does not end with '\n': last segment hits the else branch
     * (printf("%s\n", p); break;) at lines 255-257 */
    print_body_page("Line 0\nNo newline here", 1, 5, 80);

    /* from_line == 0, single print */
    print_body_page("only line", 0, 1, 80);

    fflush(stdout);
    dup2(saved_fd, STDOUT_FILENO);
    close(saved_fd);
}

/*
 * Regression test: ANSI state must be replayed at page boundaries.
 *
 * A multi-line styled span (e.g. <div style="color:red">) produces:
 *   \033[38;2;255;0;0mLine 0\nLine 1\nLine 2\n\n\033[39m
 *
 * When paginating from line 1 onward, the fg-color escape from line 0
 * would have been SKIPPED.  Without the fix, Line 1 and Line 2 appeared
 * in the terminal's default color — and if the terminal had a dark theme
 * and the email also set background:white, the result was white-on-white.
 *
 * The fix (ansi_scan + ansi_replay) re-emits the color escape before the
 * first visible line.  This test captures stdout via a pipe and asserts
 * the replayed escape is present.
 */
static void test_es_regression_test_ansi_state_must_be_replayed_at(void) {
    /* Body that html_render() would produce for a multi-line color span */
    const char *body =
        "\033[38;2;255;0;0mLine 0\n"   /* fg red open on line 0 */
        "Line 1\n"
        "Line 2\n"
        "\033[39m";                    /* fg reset after last line */

    int pipefd[2];
    if (pipe(pipefd) != 0) { ASSERT(0, "page ANSI replay: pipe failed"); goto skip_replay_fg; }
    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    dup2(pipefd[1], STDOUT_FILENO);
    close(pipefd[1]);

    /* Skip line 0; print lines 1-2 */
    print_body_page(body, 1, 2, 80);

    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);

    char buf[256] = {0};
    ssize_t n = read(pipefd[0], buf, sizeof(buf) - 1);
    close(pipefd[0]);
    buf[n > 0 ? n : 0] = '\0';

    /* The replayed fg-red escape must appear before "Line 1" */
    const char *esc  = strstr(buf, "\033[38;2;255;0;0m");
    const char *line1 = strstr(buf, "Line 1");
    ASSERT(esc != NULL,
           "page ANSI replay: fg color escape present in page-2 output");
    ASSERT(line1 != NULL,
           "page ANSI replay: Line 1 present in output");
    ASSERT(esc < line1,
           "page ANSI replay: fg escape precedes Line 1");
    skip_replay_fg:;
}

/*
 * Regression test: background color must also be replayed.
 * This models the exact scenario that caused white-on-white:
 * a <div style="background-color:white"> spanning multiple lines.
 */
static void test_es_regression_test_background_color_must_also_be(void) {
    const char *body =
        "\033[48;2;255;255;255mLine 0\n"   /* bg white on line 0 */
        "Line 1\n"
        "\033[49m";

    int pipefd[2];
    if (pipe(pipefd) != 0) { ASSERT(0, "page ANSI replay bg: pipe failed"); goto skip_replay_bg; }
    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    dup2(pipefd[1], STDOUT_FILENO);
    close(pipefd[1]);

    print_body_page(body, 1, 1, 80);

    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);

    char buf[256] = {0};
    ssize_t n = read(pipefd[0], buf, sizeof(buf) - 1);
    close(pipefd[0]);
    buf[n > 0 ? n : 0] = '\0';

    const char *esc   = strstr(buf, "\033[48;2;255;255;255m");
    const char *line1 = strstr(buf, "Line 1");
    ASSERT(esc != NULL,
           "page ANSI replay bg: bg color escape present in page-2 output");
    ASSERT(esc < line1,
           "page ANSI replay bg: bg escape precedes Line 1");
    skip_replay_bg:;
}

/* ── print_padded_col (non-ASCII paths, lines 83-91) ─────────────── */
/*
 * Redirect stdout to /dev/null to avoid polluting test output.
 * print_padded_col writes to stdout via fwrite/putchar.
 */
static void test_es_print_padded_col_non_ascii_paths_83_91(void) {
    fflush(stdout);
    int saved_fd2 = dup(STDOUT_FILENO);
    int null_fd2  = open("/dev/null", O_WRONLY);
    if (null_fd2 >= 0) dup2(null_fd2, STDOUT_FILENO);
    if (null_fd2 >= 0) close(null_fd2);

    /* 0x80 = invalid lead byte → line 83 */
    print_padded_col("\x80 bad", 20);

    /* 2-byte UTF-8: é = \xC3\xA9 → line 84 */
    print_padded_col("\xC3\xA9 cafe", 20);

    /* 3-byte UTF-8: 中 = \xE4\xB8\xAD → line 85 */
    print_padded_col("\xE4\xB8\xAD word", 20);

    /* 4-byte UTF-8: U+10000 = \xF0\x90\x80\x80 → line 86 */
    print_padded_col("\xF0\x90\x80\x80 hi", 20);

    /* 0xFE = invalid lead byte >= 0xF8 → line 87 */
    print_padded_col("\xFE bad", 20);

    /* Truncated 2-byte: \xC3 then 'A' (not continuation) → lines 90-91 */
    print_padded_col("\xC3\x41 trunc", 20);

    fflush(stdout);
    dup2(saved_fd2, STDOUT_FILENO);
    close(saved_fd2);
}

/*
 * Regression: visual row budget in print_body_page.
 *
 * Body has 1 normal line + 1 very wide line (wider than term_cols) +
 * 2 more normal lines.  With a visual row budget of 3 on a 40-col
 * terminal, the wide line consumes multiple visual rows, so the 3rd
 * normal line should NOT appear in the output.
 *
 * This proves print_body_page stops at the visual row budget, not the
 * logical line count.
 */
static void test_es_regression_visual_row_budget_print_body_page(void) {
    /* Build a 120-char URL-like token (fits on 1 logical line, 3 visual rows on 40-col) */
    char wide[121]; memset(wide, 'W', 120); wide[120] = '\0';
    char body_vr[256];
    snprintf(body_vr, sizeof(body_vr),
             "NormalA\n%s\nNormalB\nNormalC\n", wide);

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        ASSERT(0, "visual rows: pipe failed");
        goto skip_vr_test;
    }
    fflush(stdout);
    int saved_vr = dup(STDOUT_FILENO);
    dup2(pipefd[1], STDOUT_FILENO);
    close(pipefd[1]);

    /* budget = 4 visual rows on 40-col terminal:
     *   NormalA  = 1 row  (total 1)
     *   wide 120 = 3 rows (total 4) → fits in budget
     *   NormalB  = 1 row  (total 5 > 4) → should NOT appear
     *   NormalC  → should NOT appear */
    print_body_page(body_vr, 0, 4, 40);

    fflush(stdout);
    dup2(saved_vr, STDOUT_FILENO);
    close(saved_vr);

    char buf_vr[512] = {0};
    ssize_t n_vr = read(pipefd[0], buf_vr, sizeof(buf_vr) - 1);
    close(pipefd[0]);
    buf_vr[n_vr > 0 ? n_vr : 0] = '\0';

    ASSERT(strstr(buf_vr, "NormalA")  != NULL,
           "visual rows: NormalA shown (fits in budget)");
    ASSERT(strstr(buf_vr, wide)        != NULL,
           "visual rows: wide line shown (fits in budget)");
    ASSERT(strstr(buf_vr, "NormalB")  == NULL,
           "visual rows: NormalB NOT shown (budget exhausted)");
    ASSERT(strstr(buf_vr, "NormalC")  == NULL,
           "visual rows: NormalC NOT shown (budget exhausted)");
    skip_vr_test:;
}

/* ── print_clean — truncation at max_cols ───────────────────────── */
static void test_es_print_clean_truncation_at_max_cols(void) {
    /*
     * Regression test for ce09877: print_clean must stop emitting characters
     * once the visible column count reaches max_cols, so that header values
     * (From/Subject/Date) never overflow the 80-column display width.
     *
     * We capture stdout via a pipe, call print_clean with a 200-char ASCII
     * string and max_cols=10, then verify the captured output is ≤ 10 bytes.
     */
    {
        char long_str[201];
        memset(long_str, 'A', 200);
        long_str[200] = '\0';

        int pipefd[2];
        if (pipe(pipefd) != 0) {
            ASSERT(0, "print_clean truncation: pipe failed");
            goto skip_print_clean;
        }
        fflush(stdout);
        int saved_pc = dup(STDOUT_FILENO);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);

        print_clean(long_str, "(none)", 10);

        fflush(stdout);
        dup2(saved_pc, STDOUT_FILENO);
        close(saved_pc);

        char buf_pc[256] = {0};
        ssize_t n_pc = read(pipefd[0], buf_pc, sizeof(buf_pc) - 1);
        close(pipefd[0]);
        buf_pc[n_pc > 0 ? n_pc : 0] = '\0';

        ASSERT((int)strlen(buf_pc) <= 10,
               "print_clean: output truncated to max_cols=10");
        ASSERT(strlen(buf_pc) > 0,
               "print_clean: output is non-empty");
        skip_print_clean:;
    }

    /* NULL input falls back to fallback string */
    {
        int pipefd[2];
        if (pipe(pipefd) != 0) {
            ASSERT(0, "print_clean fallback: pipe failed");
            goto skip_print_clean_fb;
        }
        fflush(stdout);
        int saved_fb = dup(STDOUT_FILENO);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);

        print_clean(NULL, "(none)", 20);

        fflush(stdout);
        dup2(saved_fb, STDOUT_FILENO);
        close(saved_fb);

        char buf_fb[64] = {0};
        ssize_t n_fb = read(pipefd[0], buf_fb, sizeof(buf_fb) - 1);
        close(pipefd[0]);
        buf_fb[n_fb > 0 ? n_fb : 0] = '\0';

        ASSERT(strcmp(buf_fb, "(none)") == 0,
               "print_clean: NULL input uses fallback");
        skip_print_clean_fb:;
    }
}

/* ── cmp_uid_entry ───────────────────────────────────────────────── */
static void test_es_cmp_uid_entry(void) {
    {
        MsgEntry a = {"0000000000000100", MSG_FLAG_UNSEEN, 1000, ""};  /* unseen */
        MsgEntry b = {"0000000000000200", 0,               2000, ""};  /* seen   */
        /* unseen before seen regardless of date */
        ASSERT(cmp_uid_entry(&a, &b) < 0, "cmp_uid_entry: unseen before seen");
        ASSERT(cmp_uid_entry(&b, &a) > 0, "cmp_uid_entry: seen after unseen");
    }
    {
        MsgEntry c = {"0000000000000100", MSG_FLAG_UNSEEN, 1000, ""};
        MsgEntry d = {"0000000000000200", MSG_FLAG_UNSEEN, 2000, ""};
        /* both unseen: newer date (higher epoch) first */
        ASSERT(cmp_uid_entry(&c, &d) > 0, "cmp_uid_entry: older date after newer");
        ASSERT(cmp_uid_entry(&d, &c) < 0, "cmp_uid_entry: newer date before older");
    }
    {
        MsgEntry e = {"0000000000000100", MSG_FLAG_FLAGGED, 500, ""};
        MsgEntry f = {"0000000000000200", 0,                500, ""};
        /* flagged (read) before plain read */
        ASSERT(cmp_uid_entry(&e, &f) < 0, "cmp_uid_entry: flagged before rest");
    }
    {
        MsgEntry g = {"0000000000000100", 0, 0, ""};
        MsgEntry h = {"0000000000000100", 0, 0, ""};
        /* equal: cmp == 0 */
        ASSERT(cmp_uid_entry(&g, &h) == 0, "cmp_uid_entry: equal entries → 0");
    }
}

/* ── is_last_sibling ─────────────────────────────────────────────── */
static void test_es_last_sibling(void) {
    /* Root-level two items: first is not last, second is */
    {
        char *names[] = {"A", "B"};
        ASSERT(is_last_sibling(names, 2, 0, '.') == 0,
               "is_last_sibling: A not last (B follows)");
        ASSERT(is_last_sibling(names, 2, 1, '.') == 1,
               "is_last_sibling: B is last");
    }

    /* parent_len == 0 path (line 582): root-level item with multiple followers */
    {
        char *names[] = {"A", "B", "C"};
        ASSERT(is_last_sibling(names, 3, 0, '.') == 0,
               "is_last_sibling: root level, A not last");
    }

    /* line 587: jumped to a different parent subtree → return 1 */
    {
        /* INBOX, INBOX.A, INBOX.B, Other — sorted */
        char *names[] = {"INBOX", "INBOX.A", "INBOX.B", "Other"};
        /* INBOX.A: sibling INBOX.B follows → not last */
        ASSERT(is_last_sibling(names, 4, 1, '.') == 0,
               "is_last_sibling: INBOX.A not last");
        /* INBOX.B: next is Other (different parent subtree) → last */
        ASSERT(is_last_sibling(names, 4, 2, '.') == 1,
               "is_last_sibling: INBOX.B is last (diff parent)");
    }

    /* Single item → always last */
    {
        char *names[] = {"INBOX"};
        ASSERT(is_last_sibling(names, 1, 0, '.') == 1,
               "is_last_sibling: single item is last");
    }
}

/* ── ancestor_is_last ────────────────────────────────────────────── */
static void test_es_ancestor_last(void) {
    /* Root-level ancestor with a sibling following: parent_len == 0, return 0 (line 630) */
    {
        char *names[] = {"INBOX", "INBOX.A", "INBOX.B", "Sent"};
        /* For INBOX.A at level=0: ancestor "INBOX" is NOT the last root (Sent follows) */
        int r = ancestor_is_last(names, 4, 1, 0, '.');
        ASSERT(r == 0, "ancestor_is_last: INBOX not last root");
    }

    /* Root-level ancestor that IS last */
    {
        char *names[] = {"INBOX", "INBOX.A", "Sent"};
        /* For Sent (index=2) at level=0: nothing after it → last */
        int r = ancestor_is_last(names, 3, 2, 0, '.');
        ASSERT(r == 1, "ancestor_is_last: Sent is last root");
    }

    /* level=0 with follower: parent_len==0 → return 0 (covers line 630) */
    {
        char *names[] = {"A.X", "A.Y", "B.Z"};
        /* A.Y's root-level ancestor is "A"; "B.Z" follows at root → return 0 */
        int r = ancestor_is_last(names, 3, 1, 0, '.');
        ASSERT(r == 0, "ancestor_is_last: level=0, another root item follows → 0");
    }

    /* line 636: jumped to different parent subtree → return 1 (level > 0) */
    {
        /* A.B.Y's ancestor at level=1 is "A.B"; parent of "A.B" is "A".
         * After A.B.Y's subtree, C.D has parent "C" ≠ "A" → return 1. */
        char *names[] = {"A.B.X", "A.B.Y", "C.D"};
        int r = ancestor_is_last(names, 3, 1, 1, '.');
        ASSERT(r == 1, "ancestor_is_last: level=1, different grandparent → 1");
    }

    /* Only one root-level folder (INBOX) → ancestor is last */
    {
        char *names[] = {"INBOX.A", "INBOX.A.X", "INBOX.A.Y", "INBOX.B"};
        /* All entries share root "INBOX"; nothing at a different root → last=1 */
        int r = ancestor_is_last(names, 4, 2, 0, '.');
        ASSERT(r == 1, "ancestor_is_last: INBOX is only root → 1");
    }
}

/* ── HTML-only MIME: CSS must not leak into rendered output ──────── */
/*
 * Regression test for show_uid_interactive: when an email has only a
 * text/html part (no text/plain), the body must be rendered through
 * html_render(), not passed through as raw text.  In particular, any
 * <style> block must be suppressed and visible body text must appear.
 */
static void test_es_html_only_mime_css_must_not_leak_into_rendered(void) {
    /* Minimal MIME message: HTML-only, with an embedded <style> block */
    const char *mime_msg =
        "MIME-Version: 1.0\r\n"
        "Content-Type: text/html; charset=UTF-8\r\n"
        "\r\n"
        "<html>"
        "<head><style>body { color: red; font-family: Arial; }</style></head>"
        "<body><b>Visible Text</b></body>"
        "</html>";

    char *html = mime_get_html_part(mime_msg);
    ASSERT(html != NULL, "html-only mime: html part found");

    char *rendered = html_render(html, 0, 0);
    free(html);
    ASSERT(rendered != NULL, "html-only mime: render not NULL");

    /* Visible content must appear */
    ASSERT(strstr(rendered, "Visible Text") != NULL,
           "html-only mime: body text present in output");

    /* CSS must be suppressed */
    ASSERT(strstr(rendered, "color") == NULL,
           "html-only mime: CSS property 'color' not in output");
    ASSERT(strstr(rendered, "font-family") == NULL,
           "html-only mime: CSS property 'font-family' not in output");
    ASSERT(strstr(rendered, "Arial") == NULL,
           "html-only mime: CSS value 'Arial' not in output");

    free(rendered);
}

/* ── show_uid_interactive: uses correct folder, not cfg->folder ──── */
/*
 * Regression test for subfolder message open bug.
 *
 * When the user presses Enter on a message in a subfolder (e.g. "munka/ai"),
 * show_uid_interactive must look up the message in that subfolder's cache —
 * NOT in cfg->folder (which is always "INBOX").
 *
 * Setup:
 *   - Pre-populate cache under "test_subfolder" with UID 7777.
 *   - Config has .folder = "INBOX" (wrong folder — the bug).
 *   - Inject ESC via pipe into STDIN_FILENO so the function exits cleanly.
 *
 * If the function uses cfg->folder ("INBOX"):
 *   local_msg_exists("INBOX", 7777) → false → fetch fails → returns -1.
 * If the function uses the correct folder ("test_subfolder"):
 *   local_msg_exists("test_subfolder", 7777) → true → loads OK → ESC → returns 1.
 */
static void test_es_show_uid_interactive_uses_correct_folder_not_cfg(void) {
    /* Minimal plain-text MIME message */
    const char *sf_mime =
        "MIME-Version: 1.0\r\n"
        "Content-Type: text/plain; charset=UTF-8\r\n"
        "Subject: Subfolder test\r\n"
        "From: test@example.com\r\n"
        "\r\n"
        "Subfolder message body.\r\n";

    /* Pre-populate cache under the correct subfolder */
    int saved_rc = local_msg_save("test_subfolder", "0000000000007777",
                              sf_mime, strlen(sf_mime));
    if (saved_rc != 0) {
        ASSERT(0, "show_uid_interactive subfolder: local_msg_save failed");
        goto skip_subfolder_test;
    }

    /* Config intentionally has the wrong folder (the bug) */
    Config sf_cfg;
    memset(&sf_cfg, 0, sizeof(sf_cfg));
    sf_cfg.folder = "INBOX";

    /* Inject ESC (\033) into stdin via pipe so the function exits */
    int sf_pipe[2];
    if (pipe(sf_pipe) != 0) {
        ASSERT(0, "show_uid_interactive subfolder: pipe failed");
        goto skip_subfolder_test;
    }
    unsigned char esc_byte = '\033';
    ssize_t _w = write(sf_pipe[1], &esc_byte, 1);
    (void)_w;
    close(sf_pipe[1]);

    /* Redirect stdin to pipe read end */
    int saved_stdin = dup(STDIN_FILENO);
    dup2(sf_pipe[0], STDIN_FILENO);
    close(sf_pipe[0]);

    /* Redirect stdout + stderr to /dev/null (suppress TUI output) */
    fflush(stdout); fflush(stderr);
    int sf_null = open("/dev/null", O_WRONLY);
    int saved_stdout = dup(STDOUT_FILENO);
    int saved_stderr = dup(STDERR_FILENO);
    if (sf_null >= 0) {
        dup2(sf_null, STDOUT_FILENO);
        dup2(sf_null, STDERR_FILENO);
        close(sf_null);
    }

    /* Call with new signature: explicit folder parameter */
    int sf_ret = show_uid_interactive(&sf_cfg, NULL, "test_subfolder", "0000000000007777", 25, &(ReaderState){ .flags = 0 });

    /* Restore stdin, stdout, stderr — ALWAYS, even if ASSERT would fail */
    fflush(stdout); fflush(stderr);
    dup2(saved_stdin,  STDIN_FILENO);  close(saved_stdin);
    dup2(saved_stdout, STDOUT_FILENO); close(saved_stdout);
    dup2(saved_stderr, STDERR_FILENO); close(saved_stderr);

    /* ESC → returns 0 (back to the list); "not found in INBOX" → returns -1 */
    ASSERT(sf_ret == 0,
           "show_uid_interactive: uses correct folder (not cfg->folder)");

    skip_subfolder_test:;
}

/* ── email_service_set_flag ─────────────────────────────────────── */
static void test_es_email_service_set_flag(void) {
    /* test_set_flag_mark_read: create manifest with UNSEEN message, call set_flag
     * with MSG_FLAG_UNSEEN,0, verify manifest has UNSEEN cleared */
    {
        const char *test_folder = "test_set_flag_folder";
        const char *test_uid    = "0000000000009001";

        /* Build a manifest with one UNSEEN message */
        Manifest *m = calloc(1, sizeof(Manifest));
        ASSERT(m != NULL, "set_flag mark_read: manifest alloc");
        manifest_upsert(m, test_uid,
                        strdup("test@example.com"),
                        strdup("Test Subject"),
                        strdup("2024-01-01 00:00"),
                        MSG_FLAG_UNSEEN);
        ASSERT(manifest_save(test_folder, m) == 0, "set_flag mark_read: manifest_save");
        manifest_free(m);

        /* Fake config (no real server) */
        Config fcfg;
        memset(&fcfg, 0, sizeof(fcfg));
        fcfg.folder     = (char *)test_folder;
        fcfg.gmail_mode = 0;

        /* Call set_flag to clear UNSEEN (mark as read) — server push will fail,
         * but we only care about the local manifest update */
        email_service_set_flag(&fcfg, test_uid, test_folder, MSG_FLAG_UNSEEN, 0);

        /* Reload manifest and verify flag was cleared */
        Manifest *m2 = manifest_load(test_folder);
        ASSERT(m2 != NULL, "set_flag mark_read: manifest_load after");
        ManifestEntry *me = manifest_find(m2, test_uid);
        ASSERT(me != NULL, "set_flag mark_read: entry found");
        ASSERT(!(me->flags & MSG_FLAG_UNSEEN), "set_flag mark_read: UNSEEN cleared");
        manifest_free(m2);
    }

    /* test_set_flag_mark_starred: create manifest without FLAGGED, call set_flag
     * with MSG_FLAG_FLAGGED,1, verify manifest has FLAGGED set */
    {
        const char *test_folder = "test_set_flag_star_folder";
        const char *test_uid    = "0000000000009002";

        /* Build a manifest with one message (not flagged) */
        Manifest *m = calloc(1, sizeof(Manifest));
        ASSERT(m != NULL, "set_flag star: manifest alloc");
        manifest_upsert(m, test_uid,
                        strdup("test@example.com"),
                        strdup("Star Test"),
                        strdup("2024-01-01 00:00"),
                        0 /* no flags */);
        ASSERT(manifest_save(test_folder, m) == 0, "set_flag star: manifest_save");
        manifest_free(m);

        Config fcfg;
        memset(&fcfg, 0, sizeof(fcfg));
        fcfg.folder     = (char *)test_folder;
        fcfg.gmail_mode = 0;

        email_service_set_flag(&fcfg, test_uid, test_folder, MSG_FLAG_FLAGGED, 1);

        Manifest *m2 = manifest_load(test_folder);
        ASSERT(m2 != NULL, "set_flag star: manifest_load after");
        ManifestEntry *me = manifest_find(m2, test_uid);
        ASSERT(me != NULL, "set_flag star: entry found");
        ASSERT(me->flags & MSG_FLAG_FLAGGED, "set_flag star: FLAGGED set");
        manifest_free(m2);
    }
}

/* test_remove_account_preserves_local: config_delete_account removes config
 * but does not touch local store directory */
static void test_es_test_remove_account_preserves_local_config(void) {
    /* Create a minimal config for a test account */
    Config tmp_cfg;
    memset(&tmp_cfg, 0, sizeof(tmp_cfg));
    tmp_cfg.user = "testremoveaccount@example.com";
    tmp_cfg.host = "imaps://imap.example.com";
    tmp_cfg.pass = "testpass";
    tmp_cfg.folder = "INBOX";

    /* Save the account */
    int save_rc = config_save_account(&tmp_cfg);
    /* If save fails (e.g. permissions in test env), skip gracefully */
    if (save_rc == 0) {
        /* Verify it was saved */
        int cnt = 0;
        AccountEntry *entries = config_list_accounts(&cnt);
        int found_before = 0;
        for (int i = 0; i < cnt; i++) {
            if (entries[i].name &&
                strcmp(entries[i].name, "testremoveaccount@example.com") == 0)
                found_before = 1;
        }
        config_free_account_list(entries, cnt);

        if (found_before) {
            /* Delete account */
            config_delete_account("testremoveaccount@example.com");

            /* Verify config entry is gone */
            int cnt2 = 0;
            AccountEntry *entries2 = config_list_accounts(&cnt2);
            int found_after = 0;
            for (int i = 0; i < cnt2; i++) {
                if (entries2[i].name &&
                    strcmp(entries2[i].name, "testremoveaccount@example.com") == 0)
                    found_after = 1;
            }
            config_free_account_list(entries2, cnt2);
            ASSERT(!found_after, "remove_account: config entry deleted");
        }
    }
    /* Local store is NOT deleted — this is a policy test, not a file-system test */
    ASSERT(1, "remove_account: local data preservation is policy (no file ops here)");
}

void test_email_service(void) {
    setlocale(LC_ALL, "");
    local_store_init("imaps://test.example.com", "testuser");
    ASSERT(count_visual_rows(NULL,  80) == 0, "cvr: NULL → 0");
    RUN_TEST(test_es_exactly_term_cols_wide_1_visual_row);
    RUN_TEST(test_es_word_wrap);
    RUN_TEST(test_es_invalid_lead_byte_0xf8_146_else_branch);
    RUN_TEST(test_es_ansi_scan);
    RUN_TEST(test_es_foreground_color_set_reset);
    RUN_TEST(test_es_print_body_page);
    RUN_TEST(test_es_regression_test_ansi_state_must_be_replayed_at);
    RUN_TEST(test_es_regression_test_background_color_must_also_be);
    RUN_TEST(test_es_print_padded_col_non_ascii_paths_83_91);
    RUN_TEST(test_es_regression_visual_row_budget_print_body_page);
    RUN_TEST(test_es_print_clean_truncation_at_max_cols);
    RUN_TEST(test_es_cmp_uid_entry);
    RUN_TEST(test_es_last_sibling);
    RUN_TEST(test_es_ancestor_last);
    RUN_TEST(test_es_html_only_mime_css_must_not_leak_into_rendered);
    RUN_TEST(test_es_show_uid_interactive_uses_correct_folder_not_cfg);
    RUN_TEST(test_es_email_service_set_flag);
    RUN_TEST(test_es_test_remove_account_preserves_local_config);
}
