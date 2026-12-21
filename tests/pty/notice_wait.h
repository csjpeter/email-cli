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
#include "pty_await.h"
#include "test_scratch.h"

/**
 * @file notice_wait.h
 * @brief The header of email-tui shows only a severe error; an info and a
 *        warning go to the program's log (EMAIL-325).  The tests read that
 *        log from the file EMAIL_TUI_NOTICE_LOG names: notice_begin() sets it
 *        for every program the suite starts, ASSERT_NOTICE() waits for a line
 *        and consumes the file (a later wait needs a new line).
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

/** @brief Waits for a line of the log with @p text; when it comes, the log
 *         file is emptied, so that the next wait needs a new line.  At the hang
 *         limit of the test the log and the screen are shown.  @return 0. */
static inline int notice_wait_(PtySession *s, const char *text, const char *file, int line) {
    while (!notice_has(text)) {
        if (test_hang_over()) {
            printf("    notice_wait(\"%s\"): not in %s, which holds:\n", text, notice_file());
            FILE *f = fopen(notice_file(), "r");
            if (!f) {
                printf("    notice_wait: cannot open the log\n");
            } else {
                char row[512];
                while (fgets(row, sizeof row, f)) printf("      | %s", row);
                fclose(f);
            }
            pty_hang_(s, file, line, text);
        }
        if (pty_await_output(s) != 0)      /* ended: what it logged is all there is */
            break;
    }
    int ok = notice_has(text);
    if (ok) notice_clear();
    return ok ? 0 : -1;
}

/** @brief Non-zero when the line came (ASSERT_NOTICE without the assert). */
#define notice_wait(s, text) (notice_wait_((s), (text), __FILE__, __LINE__) == 0)

#define ASSERT_NOTICE(s, text) do {                                             \
        int _nw = notice_wait_((s), (text), __FILE__, __LINE__);                \
        if (_nw != 0) pty_screen_dump((s), stdout);                             \
        ASSERT(_nw == 0, "the log has: " text);                                 \
        pty_keys_done(s);                                                       \
    } while (0)

#endif /* PTY_NOTICE_WAIT_H */
