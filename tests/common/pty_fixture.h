/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-23 */
/* The fixture the PTY suites share: the mock IMAP server and email-tui in a pty (EMAIL-380). */
/**
 * @file pty_fixture.h
 * @brief restart_mock() and tui_open(), written once.  The including suite defines, before
 *        the include: g_mock_pid, g_imap_port, g_mock_bin, g_tui_bin, g_home, ROWS and COLS.
 */
#ifndef PTY_FIXTURE_H
#define PTY_FIXTURE_H

#include <signal.h>
#include <sys/wait.h>

static void restart_mock(void) {
    if (g_mock_pid > 0) {
        kill(g_mock_pid, SIGKILL);
        waitpid(g_mock_pid, NULL, 0);
        g_mock_pid = -1;
    }
    int port = 0;
    g_mock_pid = test_spawn_mock(g_mock_bin, "MOCK_IMAP", g_imap_port, &port);
    if (g_mock_pid > 0) g_imap_port = port;
}

#ifndef PTY_FIXTURE_OWN_TUI_OPEN   /* a suite whose email-tui needs other settings opens its own */
static PtySession *tui_open(void) {
    const char *args[] = { g_tui_bin, NULL };
    PtySession *s = pty_open(COLS, ROWS);
    if (!s) return NULL;
    pty_setenv(s, "TZ", "UTC");
    pty_setenv(s, "HOME", g_home);
    pty_setenv(s, "XDG_CONFIG_HOME", NULL);
    pty_setenv(s, "XDG_DATA_HOME", NULL);
    pty_setenv(s, "XDG_CACHE_HOME", NULL);
    if (pty_run(s, args) != 0) { pty_close(s); return NULL; }
    return s;
}
#endif /* PTY_FIXTURE_OWN_TUI_OPEN */

#endif /* PTY_FIXTURE_H */
