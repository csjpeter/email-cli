/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-21 */
/* PTY waits without a limit of their own: the one hang limit of a test (EMAIL-371). */
#ifndef TESTS_COMMON_PTY_HANG_H
#define TESTS_COMMON_PTY_HANG_H

#include <errno.h>
#include <stdio.h>
#include "ptytest.h"
#include "pty_assert.h"
#include "test_scratch.h"

/**
 * @file pty_hang.h
 * @brief pty_wait_for(), pty_wait_until(), pty_wait_exit(), ASSERT_WAIT_FOR and
 *        ASSERT_EXIT_STATUS of the tests take no time: they wait for their
 *        event until the hang limit of the test (test_scratch.h), and a hang
 *        dumps the screen, names the event and ends the program.  They return
 *        -1 only when the event can no longer come.
 */

static inline void pty_hang_(PtySession *s, const char *file, int line, const char *what) {
    pty_screen_dump(s, stdout);
    test_hang(file, line, what);
}

static inline int pty_hang_wait_for_(PtySession *s, const char *text, const char *file, int line) {
    int rc = pty_wait_for(s, text, test_hang_left_ms());
    if (rc != 0 && errno == ETIMEDOUT) pty_hang_(s, file, line, text);
    return rc;
}

static inline int pty_hang_wait_until_(PtySession *s, PtyPredicate pred, void *ctx,
                                       const char *what, const char *file, int line) {
    int rc = pty_wait_until(s, pred, ctx, test_hang_left_ms());
    if (rc != 0 && errno == ETIMEDOUT) pty_hang_(s, file, line, what);
    return rc;
}

static inline int pty_hang_wait_exit_(PtySession *s, const char *file, int line) {
    int rc = pty_wait_exit(s, test_hang_left_ms());
    if (rc == -1 && errno == ETIMEDOUT) pty_hang_(s, file, line, "the exit of the program");
    return rc;
}

#define pty_wait_for(s, text) pty_hang_wait_for_((s), (text), __FILE__, __LINE__)
#define pty_wait_until(s, pred, ctx) \
    pty_hang_wait_until_((s), (pred), (ctx), #pred, __FILE__, __LINE__)
#define pty_wait_exit(s) pty_hang_wait_exit_((s), __FILE__, __LINE__)

#undef ASSERT_WAIT_FOR
#define ASSERT_WAIT_FOR(s, text) do { \
    g_tests_run++; \
    if (pty_wait_for(s, text) != 0) { \
        PTY_ASSERT_FAIL_S_(s, (const char *)NULL, \
                           "wait_for(\"%s\") failed: the child closed the terminal;" \
                           " screen was:", text); \
        pty_screen_dump(s, PTY_ASSERT_OUT); \
        return; \
    } \
} while (0)

#undef ASSERT_EXIT_STATUS
#define ASSERT_EXIT_STATUS(s, status) do { \
    g_tests_run++; \
    int _st = pty_wait_exit(s); \
    if (_st != (status)) { \
        PTY_ASSERT_FAIL_S_(s, (const char *)NULL, \
                           "exit status %d, expected %d (signal %d)", \
                           _st, (int)(status), pty_exit_signal(s)); \
        return; \
    } \
} while (0)

#endif /* TESTS_COMMON_PTY_HANG_H */
