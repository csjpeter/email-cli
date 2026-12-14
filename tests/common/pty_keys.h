/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-07 */
/* PTY test helper: wait until the program has handled every key sent, by its key log. */
#ifndef TESTS_COMMON_PTY_KEYS_H
#define TESTS_COMMON_PTY_KEYS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "ptytest.h"
#include "test_scratch.h"

/**
 * @file pty_keys.h
 * @brief pty_keys_done(s): the event wait that replaces a settle time (EMAIL-338).
 *
 * Every session of a suite that includes this header gets a key log of its own
 * ($EMAIL_TUI_KEY_LOG, see terminal_idle_mark()).  The program appends "idle
 * SEQ NS" each time it is about to wait for input with none waiting.  The
 * calls that give the program something to do (pty_run, pty_send*,
 * pty_resize, pty_signal) are wrapped here and remember when they were made;
 * pty_keys_done() reads the program's output until a record later than that
 * appears, or the program ends.  The time of a key, a resize or a signal is
 * noted after it was given (EMAIL-344): the program takes the time of a record
 * before it looks for input, so a record of a check made before the bytes
 * were in can carry a time after the start of the write, and was taken as
 * the proof that the keys were handled.  A record with a time after the end
 * of the write comes from a check that saw the bytes (or after they were
 * read).  The start of a program is noted before it: no record can come
 * before it.  Include it after ptytest.h and before any other helper that
 * sends keys.
 *
 * A prompt that reads inside a library (the masked password prompt) writes no
 * record: wait for what it draws instead.
 */

#define PTY_KEYS_MS 8000
#define PTY_KEYS_SESSIONS 32

typedef struct {
    PtySession *s;
    char log[PATH_MAX];
    long long sent;                 /**< CLOCK_MONOTONIC ns: the start of the program, the end of a later action */
} PtyKeysSlot;

static PtyKeysSlot g_pty_keys[PTY_KEYS_SESSIONS];

static inline PtyKeysSlot *pty_keys_slot(PtySession *s) {
    for (int i = 0; i < PTY_KEYS_SESSIONS; i++)
        if (g_pty_keys[i].s == s) return &g_pty_keys[i];
    return NULL;
}

static inline void pty_keys_sent(PtySession *s) {
    PtyKeysSlot *k = pty_keys_slot(s);
    if (k) k->sent = test_now_ns();
}

/** @brief Notes the end of an action given to @p s; returns its result @p rc. */
static inline int pty_keys_given(PtySession *s, int rc) {
    pty_keys_sent(s);
    return rc;
}

/**
 * @brief Whether the key log of @p s has a record later than the last action:
 *        the program has handled everything it was given.
 */
static inline int pty_keys_handled(PtySession *s) {
    PtyKeysSlot *k = pty_keys_slot(s);
    return k && test_key_log_last(k->log) > k->sent;
}

static inline PtySession *pty_keys_open(int cols, int rows) {
    static unsigned n;
    if (require_quiet_machine("the start of a PTY program") != 0) return NULL;
    PtySession *s = pty_open(cols, rows);
    PtyKeysSlot *k = s ? pty_keys_slot(NULL) : NULL;
    if (!k) {
        if (s) fprintf(stdout, "  [KEYS] more than %d open sessions\n", PTY_KEYS_SESSIONS);
        return s;
    }
    char name[64];
    snprintf(name, sizeof name, "keys-%ld-%u.log", (long)getpid(), ++n);
    snprintf(k->log, sizeof k->log, "%s", test_path(name));
    unlink(k->log);
    k->s = s;
    k->sent = test_now_ns();
    pty_setenv(s, "EMAIL_TUI_KEY_LOG", k->log);
    return s;
}

static inline void pty_keys_close(PtySession *s) {
    PtyKeysSlot *k = s ? pty_keys_slot(s) : NULL;
    pty_close(s);
    if (k) {
        unlink(k->log);
        k->s = NULL;
    }
}

static inline int pty_keys_never_(PtySession *s, void *ctx) {
    (void)s;
    return (*(int *)ctx)++ > 0;             /* true once new output was read */
}

/**
 * @brief Waits until the program of @p s has handled everything it was given
 *        and its drawing is read; also returns when the program has ended.
 * @return 0, or -1 with a line on stdout when PTY_KEYS_MS (times the wait
 *         scale) passed: the assertions after it judge.
 */
static inline int pty_keys_done_(PtySession *s, const char *file, int line) {
    PtyKeysSlot *k = pty_keys_slot(s);
    if (!s || !k) {
        fprintf(stdout, "  [KEYS] %s:%d: no key log for this session\n", file, line);
        return -1;
    }
    long long end = test_now_ns() + (long long)PTY_KEYS_MS * 1000000LL * test_wait_scale();
    while (!pty_keys_handled(s)) {
        if (pty_settle(s, 0) != 0) return 0;        /* the program closed the terminal */
        if (test_now_ns() >= end) {
            fprintf(stdout, "  [KEYS] %s:%d: the program did not wait for a key within %d ms "
                    "(log %s)\n", file, line, PTY_KEYS_MS * test_wait_scale(), k->log);
            return -1;
        }
        int calls = 0;
        pty_wait_until(s, pty_keys_never_, &calls, 2 * TEST_POLL_MS);
    }
    pty_drain(s);
    return 0;
}

#define pty_keys_done(s) pty_keys_done_((s), __FILE__, __LINE__)

#define pty_open(cols, rows)    pty_keys_open((cols), (rows))
#define pty_close(s)            pty_keys_close(s)
#define pty_run(s, argv)        (pty_keys_sent(s), pty_run((s), (argv)))
#define pty_send(s, b, n)       pty_keys_given((s), pty_send((s), (b), (n)))
#define pty_send_key(s, key)    pty_keys_given((s), pty_send_key((s), (key)))
#define pty_send_str(s, str)    pty_keys_given((s), pty_send_str((s), (str)))
#define pty_resize(s, c, r)     pty_keys_given((s), pty_resize((s), (c), (r)))
#define pty_signal(s, sig)      pty_keys_given((s), pty_signal((s), (sig)))

#endif /* TESTS_COMMON_PTY_KEYS_H */
