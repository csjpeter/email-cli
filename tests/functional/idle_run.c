/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-07 */
/* Runs one program of the functional tests under an idle limit and a hard ceiling. */
/**
 * @file idle_run.c
 * @brief idle_run PROGRAM [ARG...]  (policies/testing-model.md, "A child
 *        process is waited for by silence").
 *
 * The program's stdout and stderr are passed on (through one pipe when they
 * are the same file, so their order is kept).  It is killed after
 * $IDLE_RUN_IDLE_S (default 30) seconds without output, or after
 * $IDLE_RUN_CEILING_S (default 600) seconds in all, both times
 * $EMAIL_TEST_WAIT_SCALE; the exit status is then 124 and stderr says which
 * limit.  A child that has exited is not waited for beyond a short grace when
 * something it started keeps the pipes open.  With $IDLE_RUN_TAIL naming a
 * file, the last bytes of the output are also written there.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define TAIL_MAX 2048
#define GRACE_MS 1000
#define SLICE_MS 20

static volatile sig_atomic_t g_child;
static char g_tail[TAIL_MAX];
static size_t g_tail_len;

static void forward(int sig) {
    if (g_child > 0) kill((pid_t)g_child, sig);
}

static long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static long setting(const char *name, long dflt) {
    const char *v = getenv(name);
    long n = v ? atol(v) : 0;
    return n > 0 ? n : dflt;
}

static void keep_tail(const char *buf, size_t n) {
    if (n >= TAIL_MAX) {
        memcpy(g_tail, buf + n - TAIL_MAX, TAIL_MAX);
        g_tail_len = TAIL_MAX;
        return;
    }
    if (g_tail_len + n > TAIL_MAX) {
        size_t drop = g_tail_len + n - TAIL_MAX;
        memmove(g_tail, g_tail + drop, g_tail_len - drop);
        g_tail_len -= drop;
    }
    memcpy(g_tail + g_tail_len, buf, n);
    g_tail_len += n;
}

static void pass_on(int fd, const char *buf, size_t n) {
    while (n > 0) {
        ssize_t w = write(fd, buf, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;          /* the reader left (head, grep -q): drain on */
        buf += w;
        n -= (size_t)w;
    }
}

static int same_file(int a, int b) {
    struct stat x, y;
    return fstat(a, &x) == 0 && fstat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        fprintf(stderr, "usage: idle_run PROGRAM [ARG...]\n");
        return 2;
    }
    long scale = setting("EMAIL_TEST_WAIT_SCALE", 1);
    long idle_ms = setting("IDLE_RUN_IDLE_S", 30) * 1000L * scale;
    long ceiling_ms = setting("IDLE_RUN_CEILING_S", 600) * 1000L * scale;

    int out[2], err[2] = { -1, -1 };
    int merged = same_file(STDOUT_FILENO, STDERR_FILENO);
    if (pipe2(out, O_CLOEXEC) != 0 || (!merged && pipe2(err, O_CLOEXEC) != 0)) {
        perror("idle_run: pipe");
        return 125;
    }
    pid_t pid = fork();
    if (pid < 0) {
        perror("idle_run: fork");
        return 125;
    }
    if (pid == 0) {
        if (dup2(out[1], STDOUT_FILENO) < 0 || dup2(merged ? out[1] : err[1], STDERR_FILENO) < 0)
            _exit(125);
        execvp(argv[1], argv + 1);
        fprintf(stderr, "idle_run: %s: %s\n", argv[1], strerror(errno));
        _exit(127);
    }
    g_child = pid;
    signal(SIGPIPE, SIG_IGN);           /* after the fork: the child keeps the caller's */
    signal(SIGTERM, forward);
    signal(SIGINT, forward);
    signal(SIGHUP, forward);
    close(out[1]);
    if (!merged) close(err[1]);

    struct pollfd pf[2] = { { out[0], POLLIN, 0 }, { merged ? -1 : err[0], POLLIN, 0 } };
    long start = now_ms(), last = start, exited = 0;
    int status = 0, reaped = 0;
    const char *limit = NULL;
    while (pf[0].fd >= 0 || pf[1].fd >= 0 || !reaped) {
        int pr = poll(pf, 2, SLICE_MS);
        if (pr < 0 && errno != EINTR) break;
        for (int i = 0; pr > 0 && i < 2; i++) {
            if (pf[i].fd < 0 || !pf[i].revents) continue;
            char buf[8192];
            ssize_t n = read(pf[i].fd, buf, sizeof buf);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                close(pf[i].fd);
                pf[i].fd = -1;
                continue;
            }
            pass_on(i == 0 ? STDOUT_FILENO : STDERR_FILENO, buf, (size_t)n);
            keep_tail(buf, (size_t)n);
            last = now_ms();
        }
        if (!reaped && waitpid(pid, &status, WNOHANG) == pid) {
            reaped = 1;
            g_child = 0;
            exited = now_ms();
        }
        long t = now_ms();
        if (reaped && (pf[0].fd >= 0 || pf[1].fd >= 0) &&
            t - (last > exited ? last : exited) >= GRACE_MS) {
            fprintf(stderr, "idle_run: %s exited; what it left running is not waited for\n", argv[1]);
            break;
        }
        if (!reaped && t - last >= idle_ms) limit = "idle";
        if (!reaped && t - start >= ceiling_ms) limit = "ceiling";
        if (limit) {
            fprintf(stderr, "idle_run: killed %s: %s limit of %ld s\n", argv[1], limit,
                    (strcmp(limit, "idle") == 0 ? idle_ms : ceiling_ms) / 1000);
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            break;
        }
    }

    const char *tail = getenv("IDLE_RUN_TAIL");
    if (tail && *tail) {
        FILE *f = fopen(tail, "w");
        if (f) {
            fwrite(g_tail, 1, g_tail_len, f);
            fclose(f);
        } else {
            fprintf(stderr, "idle_run: %s: %s\n", tail, strerror(errno));
        }
    }
    if (limit) return 124;
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return WEXITSTATUS(status);
}
