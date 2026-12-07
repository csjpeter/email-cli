/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-11-30 */
/* PTY test helper: the result of an action is read from the program's log (EMAIL-325). */
#ifndef PTY_NOTICE_WAIT_H
#define PTY_NOTICE_WAIT_H

#include <stdio.h>
#include <stdlib.h>
#include "ptytest.h"
#include "pty_keys.h"
#include "test_scratch.h"

/**
 * @file notice_wait.h
 * @brief The header of email-tui shows only a severe error; an info and a
 *        warning go to the program's log (EMAIL-325).  The tests read that
 *        log from the file EMAIL_TUI_NOTICE_LOG names: notice_begin() sets it
 *        for every program the suite starts, notice_wait() waits for a line
 *        and consumes the file (a later wait needs a new line), and
 *        ASSERT_NOTICE() also lets the screen settle after the frame that
 *        wrote it.
 */

static inline const char *notice_file(void) { return TP("notices.log"); }

static inline void notice_clear(void) {
    FILE *f = fopen(notice_file(), "w");
    if (f) fclose(f);
}

static inline void notice_begin(void) {
    setenv("EMAIL_TUI_NOTICE_LOG", notice_file(), 1);
    notice_clear();
}

/** @brief Whether the log holds a line with @p text now. */
static inline int notice_has(const char *text) { return test_log_count(notice_file(), text) > 0; }

/** @brief Waits up to @p ms for a line of the log with @p text; when it
 *         comes, the log file is emptied, so that the next wait needs a new line. */
static inline int notice_wait(const char *text, int ms) {
    int ok = test_log_wait(notice_file(), text, 1, ms) == 0;
    if (ok) {
        notice_clear();
    } else {
        /* say what the log holds instead, so that a failure explains itself */
        fprintf(stdout, "    notice_wait(\"%s\"): not in %s, which holds:\n", text, notice_file());
        FILE *f = fopen(notice_file(), "r");
        if (!f) {
            printf("    notice_wait: cannot open the log\n");
        } else {
            char line[512];
            while (fgets(line, sizeof line, f)) printf("      | %s", line);
            fclose(f);
        }
    }
    return ok;
}

#define ASSERT_NOTICE(s, text, ms) do {                                         \
        int _nw = notice_wait((text), (ms));                                    \
        if (!_nw) pty_screen_dump((s), stdout);                                 \
        ASSERT(_nw, "the log has: " text);                                     \
        pty_keys_done(s);                                                   \
    } while (0)

#endif /* PTY_NOTICE_WAIT_H */
