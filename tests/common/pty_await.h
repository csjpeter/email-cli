/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-02 */
/* PTY test helper: wait for a predicate over the screen, not for a quiet time. */
#ifndef PTY_AWAIT_H
#define PTY_AWAIT_H

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "ptytest.h"
#include "test_scratch.h"

/**
 * @file pty_await.h
 * @brief PTY_AWAIT(s, condition): reads the program's output until the
 *        condition holds, at most PTY_AWAIT_MS (times the wait scale).
 *
 * It only waits: the assertions after it judge, so a condition that never
 * holds is reported by them.  With $PTY_AWAIT_TRACE set, a wait that was over
 * before it began (it proves nothing about the action before it) and one that
 * ran out are named on stdout (EMAIL-326).
 */

#define PTY_AWAIT_MS 8000

static inline long pty_await_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static inline int pty_await_seen_(PtySession *s, void *ctx) {
    (void)s;
    return (*(int *)ctx)++ > 0;
}

/** @brief Returns when new output was read, or after one poll interval. */
static inline void pty_await_output(PtySession *s) {
    int calls = 0;
    pty_wait_until(s, pty_await_seen_, &calls, 2 * TEST_POLL_MS);
}

static inline void pty_await_note_(const char *what, const char *file, int line) {
    if (getenv("PTY_AWAIT_TRACE")) printf("  [AWAIT %s] %s:%d\n", what, file, line);
}

#define PTY_AWAIT(s, ...) do {                                              \
        long _end = pty_await_now() + (long)PTY_AWAIT_MS * test_wait_scale(); \
        if (__VA_ARGS__) pty_await_note_("at-once", __FILE__, __LINE__);    \
        while (!(__VA_ARGS__)) {                                            \
            if (pty_await_now() >= _end) {                                  \
                pty_await_note_("timeout", __FILE__, __LINE__);             \
                break;                                                      \
            }                                                               \
            pty_await_output(s);                                            \
        }                                                                   \
    } while (0)

/**
 * @brief PTY_AWAIT for an action that is expected to change nothing, or only
 *        what the condition cannot tell from the state before: the event is
 *        the program's redraw (new output since the last read), and the
 *        condition is checked after it.
 */
#define PTY_AWAIT_REDRAW(s, ...) do {                                       \
        int _calls = 0;                                                     \
        if (pty_wait_until(s, pty_await_seen_, &_calls,                     \
                           PTY_AWAIT_MS * test_wait_scale()) != 0)          \
            pty_await_note_("silent", __FILE__, __LINE__);                  \
        long _stop = pty_await_now() + (long)PTY_AWAIT_MS * test_wait_scale(); \
        while (!(__VA_ARGS__) && pty_await_now() < _stop) pty_await_output(s); \
    } while (0)

#endif /* PTY_AWAIT_H */
