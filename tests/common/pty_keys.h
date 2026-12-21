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
#include "pty_hang.h"
#include "test_scratch.h"

/**
 * @file pty_keys.h
 * @brief pty_keys_done(s): the event wait that replaces a settle time (EMAIL-338).
 *
 * Every session of a suite that includes this header gets a key log of its own
 * ($EMAIL_TUI_KEY_LOG, see terminal_idle_mark()).  The program appends "idle
 * SEQ" each time it is about to wait for input with none waiting.  The calls
 * that give the program something to do (pty_run, pty_send*, pty_resize,
 * pty_signal) are wrapped here: each acts under the lock of the key log and
 * notes its size, and pty_keys_done() reads the program's output until the log
 * is longer, or the program ends (EMAIL-344, EMAIL-371).  Include it after
 * ptytest.h and before any other helper that sends keys.
 *
 * A prompt that reads inside a library (the masked password prompt) writes no
 * record: wait for what it draws instead.
 */

#define PTY_KEYS_SESSIONS 32

typedef struct {
    PtySession *s;
    char log[PATH_MAX];
    long sent;                      /**< size of the key log when the last action was given */
} PtyKeysSlot;

static PtyKeysSlot g_pty_keys[PTY_KEYS_SESSIONS];

static inline PtyKeysSlot *pty_keys_slot(PtySession *s) {
    for (int i = 0; i < PTY_KEYS_SESSIONS; i++)
        if (g_pty_keys[i].s == s) return &g_pty_keys[i];
    return NULL;
}

/** @brief Before an action given to @p s: the lock of its key log, or -1. */
static inline int pty_keys_lock(PtySession *s) {
    PtyKeysSlot *k = pty_keys_slot(s);
    return k ? test_key_log_lock(k->log) : -1;
}

/** @brief After the action: notes the size of the log, releases it; returns @p rc. */
static inline int pty_keys_given(PtySession *s, int lock, int rc) {
    PtyKeysSlot *k = pty_keys_slot(s);
    if (k) k->sent = test_key_log_unlock(lock);
    return rc;
}

/**
 * @brief Whether the key log of @p s has grown since the last action: the
 *        program has handled everything it was given.
 */
static inline int pty_keys_handled(PtySession *s) {
    PtyKeysSlot *k = pty_keys_slot(s);
    return k && test_key_log_size(k->log) > k->sent;
}

static inline PtySession *pty_keys_open(int cols, int rows) {
    static unsigned n;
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
    k->sent = 0;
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
    (void)ctx;
    return 0;       /* the slice ends by itself; a closed terminal is told apart */
}

/**
 * @brief Waits until the program of @p s has handled everything it was given
 *        and its drawing is read; also returns when the program has ended.
 *        No limit of its own, only the hang limit of the test.
 * @return 0, or -1 when there is no key log for the session.
 */
static inline int pty_keys_done_(PtySession *s, const char *file, int line) {
    PtyKeysSlot *k = pty_keys_slot(s);
    if (!s || !k) {
        fprintf(stdout, "  [KEYS] %s:%d: no key log for this session\n", file, line);
        return -1;
    }
    while (!pty_keys_handled(s)) {
        if (test_hang_over())
            pty_hang_(s, file, line, "the program to wait for a key (its key log)");
        if ((pty_wait_until)(s, pty_keys_never_, NULL, TEST_POLL_MS) != 0 && errno == EPIPE)
            return 0;                       /* the program closed the terminal */
    }
    pty_drain(s);
    return 0;
}

#define pty_keys_done(s) pty_keys_done_((s), __FILE__, __LINE__)

#define pty_open(cols, rows)    pty_keys_open((cols), (rows))
#define pty_close(s)            pty_keys_close(s)
static inline int pty_keys_run_(PtySession *s, const char **argv) {
    int lock = pty_keys_lock(s);
    return pty_keys_given(s, lock, pty_run(s, argv));
}

static inline int pty_keys_send_(PtySession *s, const void *b, size_t n) {
    int lock = pty_keys_lock(s);
    return pty_keys_given(s, lock, pty_send(s, b, n));
}

static inline int pty_keys_send_key_(PtySession *s, PtyKey key) {
    int lock = pty_keys_lock(s);
    return pty_keys_given(s, lock, pty_send_key(s, key));
}

static inline int pty_keys_send_str_(PtySession *s, const char *str) {
    int lock = pty_keys_lock(s);
    return pty_keys_given(s, lock, pty_send_str(s, str));
}

static inline int pty_keys_resize_(PtySession *s, int c, int r) {
    int lock = pty_keys_lock(s);
    return pty_keys_given(s, lock, pty_resize(s, c, r));
}

static inline int pty_keys_signal_(PtySession *s, int sig) {
    int lock = pty_keys_lock(s);
    return pty_keys_given(s, lock, pty_signal(s, sig));
}

#define pty_run(s, argv)        pty_keys_run_((s), (argv))
#define pty_send(s, b, n)       pty_keys_send_((s), (b), (n))
#define pty_send_key(s, key)    pty_keys_send_key_((s), (key))
#define pty_send_str(s, str)    pty_keys_send_str_((s), (str))
#define pty_resize(s, c, r)     pty_keys_resize_((s), (c), (r))
#define pty_signal(s, sig)      pty_keys_signal_((s), (sig))

#endif /* TESTS_COMMON_PTY_KEYS_H */
