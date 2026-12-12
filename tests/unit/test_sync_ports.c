/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-09 */
/* Unit tests of the sync lock verdict, the crontab edits, the clock and the process port. */
#include "test_helpers.h"
#include "sync_lock.h"
#include "cron_table.h"
#include "platform/clock.h"
#include "platform/process.h"
#include "test_scratch.h"
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

/* ── the sync lock ────────────────────────────────────────────────────── */

static const char *g_holder_name;   /* what the only live process (pid 42) runs */

static int fake_is_program(pid_t pid, const char *name) {
    return pid == 42 && strcmp(name, g_holder_name) == 0;
}

static void test_lock_verdict(void) {
    static const struct { int pid, self; const char *runs; int holder; const char *what; } t[] = {
        { 42,  7, "email-cli",  42, "lock: email-cli holds it" },
        { 42,  7, "email-sync", 42, "lock: email-sync holds it" },
        { 42,  7, "email-tui",  42, "lock: email-tui holds it" },
        { 42,  7, "bash",        0, "lock: a reused pid of another program does not" },
        { 43,  7, "email-sync",  0, "lock: a dead pid does not" },
        { 42, 42, "email-sync",  0, "lock: the asking process is not blocked by itself" },
        {  0,  7, "email-sync",  0, "lock: no pid, no holder" },
        { -1,  7, "email-sync",  0, "lock: a negative pid is no holder" },
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        g_holder_name = t[i].runs;
        ASSERT(sync_lock_verdict(t[i].pid, t[i].self, fake_is_program) == t[i].holder, t[i].what);
    }
}

/* ── the crontab text ─────────────────────────────────────────────────── */

static void expect_text(char *got, const char *want, const char *what) {
    ASSERT(got && strcmp(got, want) == 0, what);
    free(got);
}

static void test_cron_texts(void) {
    static const struct { const char *text; int has; const char *without, *what; } t[] = {
        { "",                                   0, "",             "cron: an empty table" },
        { "0 1 * * * backup\n",                 0, "0 1 * * * backup\n", "cron: another job stays" },
        { "*/5 * * * * /usr/bin/email-sync\n",  1, "",             "cron: an email-sync entry" },
        { "1 * * * * email-cli sync\n2 * * * * x", 1, "2 * * * * x\n", "cron: the legacy entry" },
        { "1 * * * * email-cli list\n2 * * * * rsync a sync\n", 0,
          "1 * * * * email-cli list\n2 * * * * rsync a sync\n",
          "cron: two lines do not make one sync entry" },
        { "a\n\nemail-sync\nb\n",               1, "a\n\nb\n",     "cron: empty lines are kept" },
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        ASSERT(cron_has_sync_line(t[i].text) == t[i].has, t[i].what);
        expect_text(cron_remove_sync_lines(t[i].text), t[i].without, t[i].what);
    }
    expect_text(cron_sync_lines("a\nx email-sync\nb"), "x email-sync\n", "cron: the sync entries");
    expect_text(cron_add_line("", "new"), "new\n", "cron: add to an empty table");
    expect_text(cron_add_line("a", "new"), "a\nnew\n", "cron: add after an unended line");
    expect_text(cron_add_line("a\n", "new"), "a\nnew\n", "cron: add after an ended line");

    ASSERT(cron_read_means_empty(1, "no crontab for peter\n"), "cron: no crontab is an empty one");
    ASSERT(!cron_read_means_empty(1, "Permission denied\n"), "cron: a refusal is a failure");
    ASSERT(!cron_read_means_empty(1, ""), "cron: a silent failure is a failure");
    ASSERT(!cron_read_means_empty(127, "no crontab for x"), "cron: another status is a failure");
}

/* ── the clock ────────────────────────────────────────────────────────── */

static long long fake_wall(void *ctx) { (void)ctx; return 1234567890123LL; }
static long long fake_mono(void *ctx) { (void)ctx; return 5000; }

static void test_clock_source(void) {
    const ClockSource fake = { fake_wall, fake_mono, NULL };
    clock_set_source(&fake);
    ASSERT(clock_now() == 1234567890 && clock_now_ms() == 1234567890123LL
           && clock_mono_ms() == 5000, "clock: a fake source is read");
    clock_set_source(NULL);
    ASSERT(clock_now() > 1700000000 && clock_now_ms() / 1000 >= clock_now() - 1,
           "clock: the system clock is back");
}

/* ── the process port ─────────────────────────────────────────────────── */

static void port_noop(void *arg) { (void)arg; }

static void test_port_run(void) {
    const PlatformProcessPort *port = platform_process_port();
    PlatformRunResult r;

    /* with the reaper of the background processes installed */
    ASSERT(port->spawn_work(port_noop, NULL) == 0, "run: a background process first");

    char *sh[] = { "sh", "-c", "echo out; echo why >&2; exit 3", NULL };
    ASSERT(port->run(sh, NULL, NULL, &r) == 0 && r.status == 3, "run: the exit status");
    ASSERT(strcmp(r.out, "out\n") == 0 && strcmp(r.err, "why\n") == 0, "run: both outputs");
    platform_run_result_free(&r);

    /* more than a pipe holds, both ways at once */
    size_t n = 300000;
    char *big = malloc(n + 1);
    memset(big, 'x', n);
    big[n] = '\0';
    char *cat[] = { "cat", NULL };
    ASSERT(port->run(cat, big, NULL, &r) == 0 && r.status == 0 && strlen(r.out) == n,
           "run: a long input comes back whole");
    platform_run_result_free(&r);

    char *deaf[] = { "sh", "-c", "exit 5", NULL };
    ASSERT(port->run(deaf, big, NULL, &r) == 0 && r.status == 5,
           "run: a program that reads nothing gives its status");
    platform_run_result_free(&r);
    free(big);

    char *none[] = { "no-such-program-340", NULL };
    ASSERT(port->run(none, NULL, NULL, &r) == 0 && r.status == 127
           && strstr(r.err, "no-such-program-340"), "run: a missing program is named");
    platform_run_result_free(&r);
}

void test_local_queue(void);
void test_server_push(void);

/* run() with @p limits, its stderr kept in @p said (EMAIL-343). */
static int run_said(char *const argv[], const PlatformRunLimits *limits,
                    PlatformRunResult *r, char *said, size_t size) {
    const char *path = TP("run-limit-stderr");
    fflush(stderr);
    int saved = dup(STDERR_FILENO);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    dup2(fd, STDERR_FILENO);
    close(fd);
    int rc = platform_process_port()->run(argv, NULL, limits, r);
    int failure = errno;
    fflush(stderr);
    dup2(saved, STDERR_FILENO);
    close(saved);
    said[0] = '\0';
    FILE *f = fopen(path, "r");
    if (f) { size_t n = fread(said, 1, size - 1, f); said[n] = '\0'; fclose(f); }
    errno = failure;
    return rc;
}

/* The limits of run(): silence, the ceiling and a finished program. */
static void test_port_run_limits(void) {
    PlatformRunResult r;
    char said[1024];

    char *hang[] = { "sleep", "30", NULL };
    const PlatformRunLimits idle = { 1000, 20000, 500 };
    errno = 0;
    ASSERT(run_said(hang, &idle, &r, said, sizeof(said)) == -1 && errno == ETIMEDOUT,
           "run: a silent program is killed after its idle limit, with ETIMEDOUT");
    ASSERT(strstr(said, "sleep killed") && strstr(said, "silent") && strstr(said, "1000 ms"),
           "run: the kill names the program and the idle limit on stderr");

    char *chatty[] = { "sh", "-c", "while :; do echo x; sleep 0.2; done", NULL };
    const PlatformRunLimits ceiling = { 1000, 1500, 500 };
    errno = 0;
    ASSERT(run_said(chatty, &ceiling, &r, said, sizeof(said)) == -1 && errno == ETIMEDOUT,
           "run: a program that prints for ever is killed at its ceiling");
    ASSERT(strstr(said, "sh killed") && strstr(said, "ran past") && strstr(said, "1500 ms"),
           "run: the kill names the program and the ceiling on stderr");

    char *daemon[] = { "sh", "-c", "sleep 3 & echo started", NULL };
    const PlatformRunLimits grace = { 20000, 20000, 300 };
    ASSERT(run_said(daemon, &grace, &r, said, sizeof(said)) == 0 && r.status == 0
           && strcmp(r.out, "started\n") == 0,
           "run: a program that exited is not waited for past its grace");
    ASSERT(strstr(said, "sh exited") && strstr(said, "not waited for"),
           "run: one line on stderr says what was not waited for");
    platform_run_result_free(&r);
}

void test_sync_ports(void) {
    RUN_TEST(test_lock_verdict);
    RUN_TEST(test_cron_texts);
    RUN_TEST(test_clock_source);
    RUN_TEST(test_port_run);
    RUN_TEST(test_port_run_limits);
    /* the queues and pushes of the sync (EMAIL-343) */
    test_local_queue();
    test_server_push();
}
