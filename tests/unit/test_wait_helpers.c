/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-11-28 */
/* Unit tests of the condition waits of the C tests (tests/common/test_scratch.c). */
#include "test_helpers.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <spawn.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static long long wh_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int wh_calls;
static int wh_true_on_third(void *arg) { (void)arg; return ++wh_calls >= 3; }
static int wh_never(void *arg) { (void)arg; wh_calls++; return 0; }

/* The wait ends the moment the condition holds, not at its limit. */
static void test_wait_until_ends_when_it_holds(void) {
    wh_calls = 0;
    long long t0 = wh_now_ms();
    int rc = test_wait_until(wh_true_on_third, NULL, 10000);
    long long took = wh_now_ms() - t0;
    char msg[96];
    snprintf(msg, sizeof(msg), "wait_until: ends early (took %lld ms of 10000)", took);
    ASSERT(rc == 0, "wait_until: 0 when the condition holds");
    ASSERT(wh_calls == 3, "wait_until: checks until it holds, then stops");
    ASSERT(took < 2000, msg);
}

/* A condition that never holds gives -1 after the limit, not before. */
static void test_wait_until_times_out(void) {
    wh_calls = 0;
    long long t0 = wh_now_ms();
    int rc = test_wait_until(wh_never, NULL, 200);
    long long took = wh_now_ms() - t0;
    char msg[96];
    snprintf(msg, sizeof(msg), "wait_until: the limit is kept (took %lld ms of 200)", took);
    ASSERT(rc == -1, "wait_until: -1 on timeout");
    ASSERT(took >= 200, msg);
    ASSERT(wh_calls >= 2, "wait_until: polls more than once within the limit");
}

/* A child that exits by itself is reaped, with its status. */
static void test_wait_child_exited(void) {
    pid_t pid = fork();
    if (pid == 0) _exit(7);
    int st = 0;
    ASSERT(test_wait_child(pid, &st, 5000) == 0, "wait_child: 0 for a child that exited");
    ASSERT(WIFEXITED(st) && WEXITSTATUS(st) == 7, "wait_child: the status is returned");
    ASSERT(waitpid(pid, NULL, WNOHANG) == -1 && errno == ECHILD, "wait_child: the child is reaped");
    ASSERT(test_wait_child(-1, NULL, 10) == -1, "wait_child: -1 for no pid");
}

/* A child still running at the limit is killed and reaped. */
static void test_wait_child_killed(void) {
    pid_t pid = fork();
    if (pid == 0) { for (;;) pause(); }
    int st = 0;
    ASSERT(test_wait_child(pid, &st, 100) == 1, "wait_child: 1 when the child had to be killed");
    ASSERT(WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL, "wait_child: killed by SIGKILL");
    ASSERT(waitpid(pid, NULL, WNOHANG) == -1 && errno == ECHILD, "wait_child: the killed child is reaped");
}

/* A port is waited for until something listens on it. */
static void test_wh_port(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(a);
    ASSERT(fd >= 0 && bind(fd, (struct sockaddr *)&a, sizeof(a)) == 0 &&
           getsockname(fd, (struct sockaddr *)&a, &len) == 0, "wait_port: a socket is bound");
    int port = ntohs(a.sin_port);
    ASSERT(test_wait_port(port, 100) == -1, "wait_port: -1 while nothing listens");
    ASSERT(listen(fd, 4) == 0, "wait_port: listen");
    ASSERT(test_wait_port(port, 5000) == 0, "wait_port: 0 once something listens");
    close(fd);
}

/* A file is waited for until it exists. */
static void test_wh_file(void) {
    const char *f = test_path("wait-file");
    unlink(f);
    ASSERT(test_wait_file(f, 50) == -1, "wait_file: -1 while the file is missing");
    pid_t pid = fork();
    if (pid == 0) {
        FILE *fp = fopen(f, "w");
        if (fp) fclose(fp);
        _exit(0);
    }
    ASSERT(test_wait_file(f, 5000) == 0, "wait_file: 0 once another process made it");
    test_wait_child(pid, NULL, 5000);
    unlink(f);
}

/* A child sees its parent sleep once the parent blocks in read(). */
static void test_wh_sleeping(void) {
    int to_child[2], from_child[2];
    ASSERT(pipe(to_child) == 0 && pipe(from_child) == 0, "wait_sleeping: pipes");
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid == 0) {
        close(to_child[1]);
        close(from_child[0]);
        int ok = test_wait_sleeping(parent, 5000) == 0;
        char c = ok ? 'y' : 'n';
        if (write(from_child[1], &c, 1) != 1) _exit(2);
        _exit(0);
    }
    close(to_child[0]);
    close(from_child[1]);
    char c = 0;
    ssize_t n = read(from_child[0], &c, 1);   /* blocks: the child sees us sleep */
    ASSERT(n == 1 && c == 'y', "wait_sleeping: the child saw the parent block in read()");
    ASSERT(test_wait_child(pid, NULL, 5000) == 0, "wait_sleeping: the child exited");
    close(to_child[1]);
    close(from_child[0]);
    ASSERT(test_wait_sleeping(999999999, 50) == -1, "wait_sleeping: -1 for no such process");
}

/* A reaped child counts as exited even when a SIGCHLD handler took it. */
static int wh_reaped;
static void wh_reaper(int sig) {
    (void)sig;
    int st;
    while (waitpid(-1, &st, WNOHANG) > 0) wh_reaped++;
}

static void test_wait_child_reaped_by_handler(void) {
    struct sigaction sa, old;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = wh_reaper;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGCHLD, &sa, &old);
    wh_reaped = 0;
    pid_t pid = fork();
    if (pid == 0) _exit(0);
    ASSERT(test_wait_child(pid, NULL, 5000) == 0,
           "wait_child: 0 for a child a SIGCHLD handler reaped");
    sigaction(SIGCHLD, &old, NULL);
}

/* ── No mock server outlives its test (EMAIL-339) ───────────────────────── */

extern char **environ;

/* Gone, or only waiting to be reaped by whoever inherited it. */
static int wh_gone(void *arg) {
    char path[64], buf[512];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)*(pid_t *)arg);
    FILE *f = fopen(path, "r");
    if (!f) return 1;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    const char *p = strrchr(buf, ')');
    return p && p[1] == ' ' && p[2] == 'Z';
}

/* How the killed starter of wh_orphan() starts the process under test. */
enum wh_how { WH_FORKED, WH_IMAP, WH_SMTP, WH_GMAIL };

/* A starter that is killed without stopping what it started: that process. */
static pid_t wh_orphan(enum wh_how how) {
    static const char *bin[] = { NULL, "./tests/pty/mock-imap-server",
                                 "./tests/pty/mock-smtp-server", "./tests/pty/mock-gmail-server" };
    static const char *var[] = { NULL, "MOCK_IMAP_PORT_FILE",
                                 "MOCK_SMTP_PORT_FILE", "MOCK_GMAIL_PORT_FILE" };
    const char *portfile = TP("orphan.port");
    int fd[2];
    if ((unlink(portfile) != 0 && errno != ENOENT) || pipe(fd) != 0) return -1;
    fflush(NULL);
    pid_t starter = fork();
    if (starter == 0) {
        pid_t pid = -1;
        test_guard_children();
        if (how == WH_FORKED) {
            pid = fork();
            if (pid == 0) { alarm(60); for (;;) pause(); }
        } else {
            /* posix_spawn runs no fork handler: the mock's own guard alone. */
            char *argv[] = { (char *)bin[how], NULL };
            setenv(var[how], portfile, 1);
            unsetenv("MOCK_IMAP_PORT");
            unsetenv("MOCK_SMTP_PORT");
            unsetenv("MOCK_GMAIL_PORT");
            if (posix_spawn(&pid, bin[how], NULL, NULL, argv, environ) != 0 ||
                test_wait_file(portfile, 10000) != 0) _exit(1);
        }
        if (write(fd[1], &pid, sizeof(pid)) != sizeof(pid)) _exit(1);
        raise(SIGKILL);
        _exit(1);
    }
    close(fd[1]);
    pid_t pid = -1;
    if (read(fd[0], &pid, sizeof(pid)) != sizeof(pid)) pid = -1;
    close(fd[0]);
    test_wait_child(starter, NULL, 20000);
    return pid;
}

static void test_wh_nothing_outlives_a_killed_test(void) {
    for (int how = WH_FORKED; how <= WH_GMAIL; how++) {
        pid_t pid = wh_orphan((enum wh_how)how);
        ASSERT(pid > 0, "orphan: the process was started");
        int gone = test_wait_until(wh_gone, &pid, 5000) == 0;
        if (!gone) kill(pid, SIGKILL);
        ASSERT(gone, "orphan: it dies with the test that started it");
    }
}

/* A test program that exits with a mock still running fails, and the mock is
 * killed; one that stopped its mock passes. */
static void test_wh_left_mock_fails_the_test(void) {
    for (int stop = 0; stop <= 1; stop++) {
        int fd[2];
        ASSERT(pipe(fd) == 0, "left: pipe");
        fflush(NULL);
        pid_t test = fork();
        if (test == 0) {
            int port = 0;
            if (!freopen(TP("left.log"), "w", stderr)) _exit(4);   /* the verdict is read, not shown */
            test_guard_children();
            pid_t mock = test_spawn_mock("./tests/pty/mock-imap-server", "MOCK_IMAP", 0, &port);
            if (mock <= 0 || write(fd[1], &mock, sizeof(mock)) != sizeof(mock)) _exit(3);
            if (stop) { kill(mock, SIGKILL); waitpid(mock, NULL, 0); }
            exit(0);
        }
        close(fd[1]);
        pid_t mock = -1;
        ssize_t got = read(fd[0], &mock, sizeof(mock));
        close(fd[0]);
        int st = -1;
        test_wait_child(test, &st, 20000);
        ASSERT(got == sizeof(mock), "left: the mock was started");
        int gone = test_wait_until(wh_gone, &mock, 5000) == 0;
        if (!gone) kill(mock, SIGKILL);     /* a failing run leaves none either */
        ASSERT(gone, "left: no mock stays");
        if (stop) {
            ASSERT(WIFEXITED(st) && WEXITSTATUS(st) == 0, "left: a stopped mock passes");
        } else {
            ASSERT(WIFEXITED(st) && WEXITSTATUS(st) == EXIT_FAILURE, "left: a running mock fails the test");
            ASSERT(test_log_count(TP("left.log"), "mock-imap-server (killed)") == 1,
                   "left: the message names what was left");
        }
    }
}

void test_wait_helpers(void) {
    /* Earlier suites leave a reaping SIGCHLD handler behind (email_service):
     * the status tests need the default, the handler case is tested below. */
    struct sigaction dfl, old;
    memset(&dfl, 0, sizeof(dfl));
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    sigaction(SIGCHLD, &dfl, &old);
    RUN_TEST(test_wait_until_ends_when_it_holds);
    RUN_TEST(test_wait_until_times_out);
    RUN_TEST(test_wait_child_exited);
    RUN_TEST(test_wait_child_killed);
    RUN_TEST(test_wh_port);
    RUN_TEST(test_wh_file);
    RUN_TEST(test_wh_sleeping);
    RUN_TEST(test_wh_nothing_outlives_a_killed_test);
    RUN_TEST(test_wh_left_mock_fails_the_test);
    RUN_TEST(test_wait_child_reaped_by_handler);
    sigaction(SIGCHLD, &old, NULL);
}
