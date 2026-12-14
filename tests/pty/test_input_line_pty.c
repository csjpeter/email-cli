/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-04-12 */
/* PTY tests of the input line and path completion. */
/**
 * @file test_input_line_pty.c
 * @brief PTY-based functional tests for InputLine and PathComplete.
 *
 * Usage: test-pty-input-line <path-to-input-line-harness>
 *
 * Each test launches the harness binary inside a PTY, sends keystrokes,
 * and inspects the virtual screen to verify correct behaviour.
 */

#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 600

#include "ptytest.h"
#include "pty_keys.h"
#include "pty_await.h"
#include "pty_assert.h"
#include "wait_scale.h"
#include "test_scratch.h"

/* Minimal RUN_TEST compatible with g_tests_run / g_tests_failed globals */
#ifndef RUN_TEST
#include "run_test.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* ── Globals ─────────────────────────────────────────────────────────── */

int g_tests_run    = 0;
int g_tests_failed = 0;

static char g_harness_bin[512]; /* path to input-line-harness */
static char g_root[256];        /* per-run temp dir for filesystem tests */

#define WAIT_MS (3000 * wait_scale())
/* A positive screen assertion waits for the text (EMAIL-224): under ASan or
 * Valgrind the program redraws slowly, and a read in between sees half a screen. */
#undef ASSERT_SCREEN_CONTAINS
#define ASSERT_SCREEN_CONTAINS(s, text) ASSERT_WAIT_FOR(s, text, WAIT_MS)
#define SETTLE_MS 150
#define ROWS 24
/* The fixture paths are long (they sit under build/), so the terminal is wide
 * enough that a path and the RESULT: prefix do not wrap. */
#define COLS 200

/* ── Temp filesystem helpers ─────────────────────────────────────────── */

static void fs_setup(void)
{
    snprintf(g_root, sizeof(g_root), "%s", TP("il_pty"));
    if (mkdir(g_root, 0755) != 0) {  /* a fixture that cannot be made fails the run */
        perror("mkdir il_pty");
        exit(EXIT_FAILURE);
    }
}

static void fs_teardown(void)
{
    if (test_rmtree(g_root) != 0) {
        fprintf(stderr, "il_pty: cannot remove %s\n", g_root);
        g_tests_failed++;
    }
}

static void make_file(const char *dir, const char *name)
{
    char path[512];
    if (snprintf(path, sizeof(path), "%s/%s", dir, name) >= (int)sizeof(path)) {
        fprintf(stderr, "il_pty: fixture path too long: %s/%s\n", dir, name);
        exit(EXIT_FAILURE);
    }
    FILE *f = fopen(path, "w");
    if (f) fclose(f);
}

static void make_subdir(const char *dir, const char *name)
{
    char path[512];
    if (snprintf(path, sizeof(path), "%s/%s", dir, name) >= (int)sizeof(path)) {
        fprintf(stderr, "il_pty: fixture path too long: %s/%s\n", dir, name);
        exit(EXIT_FAILURE);
    }
    mkdir(path, 0755);
}

/* ── Session helpers ─────────────────────────────────────────────────── */

/** Open a PTY session running the harness with an optional initial path. */
static PtySession *open_harness(const char *initial)
{
    PtySession *s = pty_open(COLS, ROWS);
    if (!s) return NULL;

    const char *argv[3];
    argv[0] = g_harness_bin;
    argv[1] = initial;  /* may be NULL */
    argv[2] = NULL;

    if (pty_run(s, argv) != 0) {
        pty_close(s);
        return NULL;
    }
    return s;
}

/* ── Tests: basic editing ────────────────────────────────────────────── */

/** Prompt appears on row 0 immediately after launch. */

/* ── Resize (EMAIL-109) ──────────────────────────────────────────────── */

/* The line is drawn again at the new width when the terminal is resized:
 * narrower it scrolls so that the cursor and the end of the text stay
 * visible, wider it shows the whole text again, and the result is untouched. */
static void test_resize_redraws_the_line(void)
{
    PtySession *s = open_harness(NULL);
    ASSERT(s != NULL, "resize: harness launched");
    ASSERT_WAIT_FOR(s, "Path:", WAIT_MS);

    pty_send_str(s, "abcdefghij0123456789ABCDEFGHIJ0123456789klmnopqrstuvwxyz-END");
    PTY_AWAIT(s, (pty_screen_contains(s, "abcdefghij0123456789ABCDEFGHIJ")));
    ASSERT_SCREEN_CONTAINS(s, "abcdefghij0123456789ABCDEFGHIJ");   /* whole, at 200 columns */

    ASSERT(pty_resize(s, 40, ROWS) == 0, "resize: narrower");
    ASSERT_WAIT_FOR(s, "-END", WAIT_MS);
    char row[256];
    pty_row_text(s, 0, row, sizeof(row));
    ASSERT(strstr(row, "Path:") != NULL, "resize: the prompt is still drawn");
    ASSERT(strstr(row, "abcdefghij") == NULL, "resize: the text scrolled, its start is out of the field");
    ASSERT(strlen(row) <= 40, "resize: the row fits the narrow terminal");

    ASSERT(pty_resize(s, COLS, ROWS) == 0, "resize: wide again");
    ASSERT_WAIT_FOR(s, "abcdefghij0123456789ABCDEFGHIJ", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "-END");

    pty_send_str(s, "!");                      /* editing goes on after the resizes */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "RESULT:", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "-END!");
    pty_close(s);
}

/* ── UTF-8 input (accented characters) ──────────────────────────────── */

/* Typing non-ASCII must insert the whole code point, not a placeholder byte.
 *
 * terminal_last_printable() reports multi-byte input as the value 1; inserting
 * that produced a literal 0x01 in the buffer, so "hőcserélő" came out as
 * "h\x01cser\x01l\x01" — and because a control byte occupies no column, the
 * rendered cursor drifted away from the real insertion point, making editing
 * unreliable. */
static void test_utf8_accented_input(void)
{
    PtySession *s = open_harness(NULL);
    ASSERT(s != NULL, "utf8: harness launched");
    ASSERT_WAIT_FOR(s, "Path:", WAIT_MS);

    /* A real-world filename: Hungarian accents, including two-byte ő and é. */
    pty_send_str(s, "hőcserélő-számla.pdf");
    ASSERT_SCREEN_CONTAINS(s, "hőcserélő-számla.pdf");

    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "RESULT:", WAIT_MS);
    /* The value handed back must be the text that was typed, byte for byte. */
    ASSERT_SCREEN_CONTAINS(s, "RESULT: hőcserélő-számla.pdf");
    pty_close(s);
}

/* Backspace after an accented character must delete the whole code point,
 * leaving valid UTF-8 rather than a dangling continuation byte. */
static void test_utf8_backspace_deletes_code_point(void)
{
    PtySession *s = open_harness(NULL);
    ASSERT(s != NULL, "utf8 bs: harness launched");
    ASSERT_WAIT_FOR(s, "Path:", WAIT_MS);

    pty_send_str(s, "árvíz");
    pty_keys_done(s);
    pty_send_key(s, PTY_KEY_BACK);   /* remove 'z' */
    pty_send_key(s, PTY_KEY_BACK);   /* remove 'í' (two bytes) */
    pty_keys_done(s);

    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "RESULT:", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "RESULT: árv");
    pty_close(s);
}

/* Editing in the middle of accented text: the cursor position the terminal
 * shows must match where the bytes actually go. */
static void test_utf8_insert_in_middle(void)
{
    PtySession *s = open_harness(NULL);
    ASSERT(s != NULL, "utf8 mid: harness launched");
    ASSERT_WAIT_FOR(s, "Path:", WAIT_MS);

    pty_send_str(s, "őz");
    pty_keys_done(s);
    pty_send_key(s, PTY_KEY_LEFT);        /* between ő and z */
    pty_send_str(s, "é");
    pty_keys_done(s);

    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "RESULT:", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "RESULT: őéz");
    pty_close(s);
}

static void test_prompt_displayed(void)
{
    PtySession *s = open_harness(NULL);
    ASSERT(s != NULL, "harness launched");

    ASSERT_WAIT_FOR(s, "Path:", WAIT_MS);
    ASSERT_ROW_CONTAINS(s, 0, "Path:");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/** Typing characters echoes them in the input row. */
static void test_typing_appears_on_screen(void)
{
    PtySession *s = open_harness(NULL);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, "Path:", WAIT_MS);

    pty_send_str(s, "hello");
    PTY_AWAIT(s, pty_row_contains(s, 0, "hello"));
    ASSERT_ROW_CONTAINS(s, 0, "hello");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/** Backspace removes the last character. */
static void test_backspace_deletes_char(void)
{
    PtySession *s = open_harness(NULL);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, "Path:", WAIT_MS);

    pty_send_str(s, "abc");
    pty_keys_done(s);
    pty_send_key(s, PTY_KEY_BACK);
    PTY_AWAIT(s, (pty_row_contains(s, 0, "ab")) && (pty_row_contains(s, 0, "abc") == 0));

    /* 'c' should be gone; 'ab' remains */
    ASSERT_ROW_CONTAINS(s, 0, "ab");
    ASSERT(pty_row_contains(s, 0, "abc") == 0, "'abc' gone after backspace");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/** Initial text is shown and confirmed verbatim on Enter. */
static void test_initial_text_confirmed(void)
{
    PtySession *s = open_harness("/some/path.txt");
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, "/some/path.txt", WAIT_MS);

    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "RESULT: /some/path.txt", WAIT_MS);
    pty_close(s);
}

/** ESC returns CANCELLED without result. */
static void test_esc_cancels(void)
{
    PtySession *s = open_harness("/cancel/me");
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, "Path:", WAIT_MS);

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    ASSERT(pty_screen_contains(s, "RESULT:") == 0, "no RESULT on ESC");
    pty_close(s);
}

/** Typed text is returned as the result on Enter. */
static void test_typed_text_in_result(void)
{
    PtySession *s = open_harness(NULL);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, "Path:", WAIT_MS);

    pty_send_str(s, "/typed/myfile.txt");
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "RESULT: /typed/myfile.txt", WAIT_MS);
    pty_close(s);
}

/** Left/right arrow keys move the cursor (no crash). */
static void test_arrow_keys_move_cursor(void)
{
    PtySession *s = open_harness("abc");
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, "abc", WAIT_MS);

    pty_send_key(s, PTY_KEY_LEFT);
    pty_send_key(s, PTY_KEY_LEFT);
    pty_keys_done(s);

    /* Insert 'X' before last char: should produce 'aXbc' */
    pty_send_str(s, "X");
    PTY_AWAIT(s, pty_row_contains(s, 0, "aXbc"));
    ASSERT_ROW_CONTAINS(s, 0, "aXbc");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/** Home/End jump to start and end of line. */
static void test_home_end_keys(void)
{
    PtySession *s = open_harness("foo");
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, "foo", WAIT_MS);

    /* Home → insert at start */
    pty_send_key(s, PTY_KEY_HOME);
    pty_send_str(s, "Z");
    PTY_AWAIT(s, pty_row_contains(s, 0, "Zfoo"));
    ASSERT_ROW_CONTAINS(s, 0, "Zfoo");

    /* End → append at end */
    pty_send_key(s, PTY_KEY_END);
    pty_send_str(s, "Y");
    PTY_AWAIT(s, pty_row_contains(s, 0, "ZfooY"));
    ASSERT_ROW_CONTAINS(s, 0, "ZfooY");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/* ── Tests: Tab completion ───────────────────────────────────────────── */

/** Tab with a single matching file completes it fully. */
static void test_tab_single_match(void)
{
    make_file(g_root, "report.pdf");

    char prefix[512];
    snprintf(prefix, sizeof(prefix), "%s/rep", g_root);

    PtySession *s = open_harness(prefix);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, prefix, WAIT_MS);

    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, pty_row_contains(s, 0, "report.pdf"));

    /* Completion row (row 0) should contain the full filename */
    ASSERT_ROW_CONTAINS(s, 0, "report.pdf");

    pty_send_key(s, PTY_KEY_ENTER);
    char expected[512];
    snprintf(expected, sizeof(expected), "RESULT: %s/report.pdf", g_root);
    ASSERT_WAIT_FOR(s, expected, WAIT_MS);
    pty_close(s);
}

/** Completion bar appears at row 1 when there are multiple matches. */
static void test_tab_shows_completion_bar(void)
{
    make_file(g_root, "aaa.txt");
    make_file(g_root, "aab.txt");
    make_file(g_root, "aac.txt");

    char prefix[512];
    snprintf(prefix, sizeof(prefix), "%s/aa", g_root);

    PtySession *s = open_harness(prefix);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, prefix, WAIT_MS);

    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, (pty_row_contains(s, 1, "aaa.txt")) &&
                 (pty_row_contains(s, 1, "aab.txt")) &&
                 (pty_row_contains(s, 1, "aac.txt")));

    /* Completion bar on row 1 must list all three names */
    ASSERT_ROW_CONTAINS(s, 1, "aaa.txt");
    ASSERT_ROW_CONTAINS(s, 1, "aab.txt");
    ASSERT_ROW_CONTAINS(s, 1, "aac.txt");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/** Repeated Tab presses cycle forward through alphabetically sorted matches. */
static void test_tab_cycles_forward(void)
{
    make_file(g_root, "zz_alpha.txt");
    make_file(g_root, "zz_beta.txt");
    make_file(g_root, "zz_gamma.txt");

    char prefix[512];
    snprintf(prefix, sizeof(prefix), "%s/zz_", g_root);

    PtySession *s = open_harness(prefix);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, prefix, WAIT_MS);

    /* 1st Tab → zz_alpha */
    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, pty_row_contains(s, 0, "zz_alpha.txt"));
    ASSERT_ROW_CONTAINS(s, 0, "zz_alpha.txt");

    /* 2nd Tab → zz_beta */
    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, pty_row_contains(s, 0, "zz_beta.txt"));
    ASSERT_ROW_CONTAINS(s, 0, "zz_beta.txt");

    /* 3rd Tab → zz_gamma */
    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, pty_row_contains(s, 0, "zz_gamma.txt"));
    ASSERT_ROW_CONTAINS(s, 0, "zz_gamma.txt");

    /* 4th Tab wraps back to alpha */
    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, pty_row_contains(s, 0, "zz_alpha.txt"));
    ASSERT_ROW_CONTAINS(s, 0, "zz_alpha.txt");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/** Shift+Tab cycles backward through completions. */
static void test_shift_tab_cycles_backward(void)
{
    make_file(g_root, "xx_one.txt");
    make_file(g_root, "xx_three.txt");
    make_file(g_root, "xx_two.txt");

    char prefix[512];
    snprintf(prefix, sizeof(prefix), "%s/xx_", g_root);

    PtySession *s = open_harness(prefix);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, prefix, WAIT_MS);

    /* First Tab → xx_one (idx 0) */
    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, pty_row_contains(s, 0, "xx_one.txt"));
    ASSERT_ROW_CONTAINS(s, 0, "xx_one.txt");

    /* Shift+Tab backward-wraps to xx_two (last, idx 2) */
    pty_send(s, "\033[Z", 3);
    PTY_AWAIT(s, pty_row_contains(s, 0, "xx_two.txt"));
    ASSERT_ROW_CONTAINS(s, 0, "xx_two.txt");

    /* Another Shift+Tab → xx_three */
    pty_send(s, "\033[Z", 3);
    PTY_AWAIT(s, pty_row_contains(s, 0, "xx_three.txt"));
    ASSERT_ROW_CONTAINS(s, 0, "xx_three.txt");

    /* Another Shift+Tab → xx_one */
    pty_send(s, "\033[Z", 3);
    PTY_AWAIT(s, pty_row_contains(s, 0, "xx_one.txt"));
    ASSERT_ROW_CONTAINS(s, 0, "xx_one.txt");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/** Typing '/' after a directory completion triggers a fresh scan inside it. */
static void test_slash_enters_subdirectory(void)
{
    make_subdir(g_root, "docs");
    make_file(g_root, "docs/guide.pdf");

    char prefix[512];
    snprintf(prefix, sizeof(prefix), "%s/doc", g_root);

    PtySession *s = open_harness(prefix);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, prefix, WAIT_MS);

    /* Tab completes to "docs" */
    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, pty_row_contains(s, 0, "docs"));
    ASSERT_ROW_CONTAINS(s, 0, "docs");

    /* Append '/' */
    pty_send_str(s, "/");
    pty_keys_done(s);

    /* Next Tab scans inside docs/ → guide.pdf */
    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, pty_row_contains(s, 0, "guide.pdf"));
    ASSERT_ROW_CONTAINS(s, 0, "guide.pdf");

    char expected[512];
    snprintf(expected, sizeof(expected), "%s/docs/guide.pdf", g_root);
    pty_send_key(s, PTY_KEY_ENTER);
    char want[600];
    snprintf(want, sizeof(want), "RESULT: %s", expected);
    ASSERT_WAIT_FOR(s, want, WAIT_MS);
    pty_close(s);
}

/** Suffix after cursor is preserved throughout Tab cycling. */
static void test_suffix_preserved(void)
{
    make_file(g_root, "report.pdf");
    make_file(g_root, "readme.txt");

    /* Initial path: "<root>/filename.pdf", cursor just after '<root>/' */
    char initial[512];
    snprintf(initial, sizeof(initial), "%s/filename.pdf", g_root);

    PtySession *s = open_harness(initial);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, initial, WAIT_MS);

    /* Move cursor to just after the '/' (Home, then right to skip "<root>/") */
    pty_send_key(s, PTY_KEY_HOME);
    /* advance past every character in g_root + '/' */
    size_t steps = strlen(g_root) + 1;
    for (size_t i = 0; i < steps; i++)
        pty_send_key(s, PTY_KEY_RIGHT);
    pty_keys_done(s);

    /* Tab with empty prefix → first alphabetical match; suffix stays */
    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT_REDRAW(s, pty_row_contains(s, 0, "filename.pdf"));

    /* Suffix "filename.pdf" must still be visible on the input row */
    ASSERT_ROW_CONTAINS(s, 0, "filename.pdf");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/** Hidden files (dot-files) are excluded when prefix is empty. */
static void test_hidden_files_excluded(void)
{
    char td[512];
    snprintf(td, sizeof(td), "%s/hidden_test", g_root);
    mkdir(td, 0755);
    make_file(td, ".hidden_secret");
    make_file(td, "visible.cfg");

    char prefix[768];
    snprintf(prefix, sizeof(prefix), "%s/", td);

    PtySession *s = open_harness(prefix);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, prefix, WAIT_MS);

    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, (pty_row_contains(s, 0, "visible.cfg")) &&
                 (pty_screen_contains(s, ".hidden_secret") == 0));

    /* Input row must show the visible file (first Tab selection) */
    ASSERT_ROW_CONTAINS(s, 0, "visible.cfg");
    /* Hidden file must not appear anywhere on screen */
    ASSERT(pty_screen_contains(s, ".hidden_secret") == 0,
           "hidden file not on screen");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/** Dot prefix reveals hidden files. */
static void test_dot_prefix_shows_hidden(void)
{
    make_file(g_root, ".bashrc");
    make_file(g_root, ".profile");

    char prefix[512];
    snprintf(prefix, sizeof(prefix), "%s/.", g_root);

    PtySession *s = open_harness(prefix);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, prefix, WAIT_MS);

    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT(s, pty_row_contains(s, 0, ".bashrc"));

    /* First alphabetical dot-file (.bashrc) should appear */
    ASSERT_ROW_CONTAINS(s, 0, ".bashrc");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/** No match: buffer is unchanged after Tab. */
static void test_no_match_leaves_buf_unchanged(void)
{
    /* Use empty dir (g_root has only previously created files from other
     * tests — use a fresh subdir to guarantee it is empty). */
    char emptydir[512];
    snprintf(emptydir, sizeof(emptydir), "%s/empty_notest", g_root);
    mkdir(emptydir, 0755);

    char prefix[768];
    snprintf(prefix, sizeof(prefix), "%s/zzz", emptydir);

    PtySession *s = open_harness(prefix);
    ASSERT(s != NULL, "harness launched");
    ASSERT_WAIT_FOR(s, prefix, WAIT_MS);

    pty_send_key(s, PTY_KEY_TAB);
    PTY_AWAIT_REDRAW(s, (pty_row_contains(s, 0, prefix)) && (pty_row_contains(s, 1, "zzz") == 0));

    /* Input row must still show the unchanged prefix */
    ASSERT_ROW_CONTAINS(s, 0, prefix);
    /* Completion bar (row 1) must not appear / must be empty */
    ASSERT(pty_row_contains(s, 1, "zzz") == 0, "no completion bar on no match");

    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "CANCELLED", WAIT_MS);
    pty_close(s);
}

/* ── Entry point ─────────────────────────────────────────────────────── */

/* EMAIL-344: the key log record of a check made while the keys were still
 * being written is no proof that they were handled.  The program takes the
 * time of a record before it looks for input; when that look comes before the
 * bytes are in, the record carries a time after the start of the write, and
 * pty_keys_done() took it for the end of the work: a screen with one of three
 * typed letters was compared.  Here the reader takes nothing until a record is
 * written in the middle of a write that waits for room (one MiB is more than
 * the terminal holds). */
static void test_keys_record_during_write_is_no_proof(void)
{
    char fifo[400], script[600];
    snprintf(fifo, sizeof(fifo), "%s/keys.fifo", g_root);
    ASSERT(mkfifo(fifo, 0600) == 0, "keys: the release fifo is made");
    snprintf(script, sizeof(script),
             "stty raw -echo && echo ready && read go < '%s' && exec cat > /dev/null", fifo);
    PtySession *s = pty_open(COLS, ROWS);
    ASSERT(s != NULL, "keys: a session");
    const char *argv[] = { "/bin/sh", "-c", script, NULL };
    ASSERT(pty_run(s, argv) == 0, "keys: the reader starts");
    ASSERT_WAIT_FOR(s, "ready", WAIT_MS);
    PtyKeysSlot *k = pty_keys_slot(s);
    ASSERT(k != NULL, "keys: the session has a key log");
    static char burst[1 << 20];
    memset(burst, 'k', sizeof(burst));
    pid_t me = getpid();
    pid_t kid = fork();
    ASSERT(kid >= 0, "keys: fork");
    if (kid == 0) {
        /* The test sleeps only in the write that waits for room. */
        if (test_wait_sleeping(me, WAIT_MS) != 0) _exit(2);
        FILE *f = fopen(k->log, "a");
        if (!f) _exit(3);
        fprintf(f, "idle 1 %lld\n", test_now_ns());
        if (fclose(f) != 0) _exit(4);
        int w = open(fifo, O_WRONLY);
        if (w < 0 || write(w, "\n", 1) != 1) _exit(5);
        close(w);
        _exit(0);
    }
    long long start = test_now_ns();
    int rc = pty_send(s, burst, sizeof(burst));
    long long end = test_now_ns();
    int st = 0;
    ASSERT(waitpid(kid, &st, 0) == kid, "keys: the helper ends");
    int handled = pty_keys_handled(s);
    long long rec = test_key_log_last(k->log);
    pty_close(s);                               /* the reader ends on every path */
    ASSERT(unlink(fifo) == 0, "keys: the fifo is removed");
    ASSERT(rc == 0, "keys: the whole burst is written");
    char why[160];
    snprintf(why, sizeof(why), "keys: the helper wrote the record during the write (status %d)",
             WIFEXITED(st) ? WEXITSTATUS(st) : -1);
    ASSERT(WIFEXITED(st) && WEXITSTATUS(st) == 0, why);
    snprintf(why, sizeof(why), "keys: the record (%lld) lies inside the write (%lld..%lld)",
             rec, start, end);
    ASSERT(rec > start && rec < end, why);
    ASSERT(!handled, "keys: a record made during the write does not count as handled");
}

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <input-line-harness>\n", argv[0]);
        return 1;
    }
    snprintf(g_harness_bin, sizeof(g_harness_bin), "%s", argv[1]);

    printf("--- InputLine / PathComplete PTY Test Suite ---\n\n");

    fs_setup();

    /* Basic editing */
    printf("[Basic editing]\n");
    RUN_TEST(test_prompt_displayed);
    RUN_TEST(test_typing_appears_on_screen);
    RUN_TEST(test_backspace_deletes_char);
    RUN_TEST(test_initial_text_confirmed);
    RUN_TEST(test_esc_cancels);
    RUN_TEST(test_typed_text_in_result);
    RUN_TEST(test_arrow_keys_move_cursor);
    RUN_TEST(test_home_end_keys);
    RUN_TEST(test_resize_redraws_the_line);

    /* Tab completion */
    printf("\n[Tab completion]\n");
    RUN_TEST(test_tab_single_match);
    RUN_TEST(test_tab_shows_completion_bar);
    RUN_TEST(test_tab_cycles_forward);
    RUN_TEST(test_shift_tab_cycles_backward);
    RUN_TEST(test_slash_enters_subdirectory);
    RUN_TEST(test_suffix_preserved);
    RUN_TEST(test_hidden_files_excluded);
    RUN_TEST(test_dot_prefix_shows_hidden);
    RUN_TEST(test_no_match_leaves_buf_unchanged);
    RUN_TEST(test_utf8_accented_input);
    RUN_TEST(test_utf8_backspace_deletes_code_point);
    RUN_TEST(test_utf8_insert_in_middle);

    printf("\n[Key log]\n");
    RUN_TEST(test_keys_record_during_write_is_no_proof);

    fs_teardown();

    printf("\n--- Test Results ---\n");
    printf("Tests Run:    %d\n", g_tests_run);
    printf("Tests Passed: %d\n", g_tests_run - g_tests_failed);
    printf("Tests Failed: %d\n", g_tests_failed);

    return (g_tests_failed > 0) ? 1 : 0;
}
