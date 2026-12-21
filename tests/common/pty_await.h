/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-02 */
/* PTY test helper: wait for a predicate over the screen, not for a quiet time. */
#ifndef PTY_AWAIT_H
#define PTY_AWAIT_H

#include <stdio.h>
#include <stdlib.h>
#include "ptytest.h"
#include "pty_hang.h"
#include "pty_keys.h"
#include "test_scratch.h"

/**
 * @file pty_await.h
 * @brief PTY_AWAIT(s, condition): reads the program's output until the
 *        condition holds; no limit of its own, only the hang limit of the test.
 *
 * It only waits: the assertions after it judge.  It also ends when the program
 * closed the terminal, as the screen cannot change any more.  With
 * $PTY_AWAIT_TRACE set, a wait that was over before it began (it proves nothing
 * about the action before it) is named on stdout (EMAIL-326).
 */

/**
 * @brief Reads the output of one poll interval.
 * @return 0, or -1 when the program closed the terminal.
 */
static inline int pty_await_output(PtySession *s) {
    /* the library's own wait: the poll slice, not a limit of a test's wait */
    int rc = (pty_wait_until)(s, pty_keys_never_, NULL, TEST_POLL_MS);
    return rc != 0 && errno == EPIPE ? -1 : 0;
}

static inline void pty_await_note_(const char *what, const char *file, int line) {
    if (getenv("PTY_AWAIT_TRACE")) printf("  [AWAIT %s] %s:%d\n", what, file, line);
}

#define PTY_AWAIT(s, ...) do {                                              \
        if (__VA_ARGS__) pty_await_note_("at-once", __FILE__, __LINE__);    \
        while (!(__VA_ARGS__)) {                                            \
            if (test_hang_over())                                           \
                pty_hang_(s, __FILE__, __LINE__, #__VA_ARGS__);             \
            if (pty_await_output(s) != 0) break;                            \
        }                                                                   \
    } while (0)

/**
 * @brief PTY_AWAIT for an action that is expected to change nothing, or only
 *        what the condition cannot tell from the state before: the later, sure
 *        signal is that the program has handled every key sent (its key log),
 *        and the condition is checked after it.
 */
#define PTY_AWAIT_REDRAW(s, ...) do {                                       \
        pty_keys_done(s);                                                   \
        PTY_AWAIT(s, __VA_ARGS__);                                          \
    } while (0)

#endif /* PTY_AWAIT_H */
