/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-23 */
/* The home and the rules file the two rules-key PTY suites share (EMAIL-380). */
/**
 * @file pty_rules_fixture.h
 * @brief make_home(), rules_path() and write_rules_n().  The including suite defines, before
 *        the include: g_home, g_seq, g_imap_port and g_tests_failed.
 */
#ifndef PTY_RULES_FIXTURE_H
#define PTY_RULES_FIXTURE_H

#include <sys/stat.h>

static void make_home(const char *name) {
    char dir[400], path[450];
    snprintf(g_home, sizeof(g_home), "%s", TP("h"));
    size_t n = strlen(g_home);
    snprintf(g_home + n, sizeof(g_home) - n, "-%s-%d", name, ++g_seq);
    snprintf(dir, sizeof(dir), "%s", g_home);                                  mkdir(dir, 0700);
    snprintf(dir, sizeof(dir), "%s/.config", g_home);                          mkdir(dir, 0700);
    snprintf(dir, sizeof(dir), "%s/.config/email-cli", g_home);                mkdir(dir, 0700);
    snprintf(dir, sizeof(dir), "%s/.config/email-cli/accounts", g_home);       mkdir(dir, 0700);
    snprintf(dir, sizeof(dir), "%s/.config/email-cli/accounts/testuser", g_home); mkdir(dir, 0700);
    snprintf(path, sizeof(path), "%s/config.ini", dir);
    FILE *fp = fopen(path, "w");
    if (!fp) { g_tests_failed++; return; }
    fprintf(fp,
        "EMAIL_HOST=imaps://localhost:%d\n"
        "EMAIL_USER=testuser\n"
        "EMAIL_PASS=testpass\n"
        "EMAIL_FOLDER=INBOX\n"
        "SSL_NO_VERIFY=1\n", g_imap_port);
    fclose(fp);
    chmod(path, 0600);
}

static void rules_path(char *path, size_t sz) {
    snprintf(path, sz, "%s/.config/email-cli/accounts/testuser/rules.ini", g_home);
}

/* n rules R01..Rnn; R01 has three conditions, the others one. */
static void write_rules_n(int n) {
    char path[512];
    rules_path(path, sizeof(path));
    if (n == 0) { unlink(path); return; }
    FILE *fp = fopen(path, "w");
    if (!fp) { g_tests_failed++; return; }
    for (int i = 1; i <= n; i++) {
        if (i == 1)
            fprintf(fp, "[rule \"R%02d\"]\nwhen = from:*@one.example.org or "
                        "subject:\"*two*\" or to:*@three.example.org\n"
                        "then-add-label = L%02d\n\n", i, i);
        else
            fprintf(fp, "[rule \"R%02d\"]\nwhen = from:*@r%02d.example.org\n"
                        "then-add-label = L%02d\n\n", i, i, i);
    }
    fclose(fp);
}

#endif /* PTY_RULES_FIXTURE_H */
