/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-04-09 */
/* POSIX process identity helpers. */
#include "../process.h"
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>

pid_t platform_getpid(void) {
    return getpid();
}

int platform_comm_file_is_program(const char *comm_path, const char *progname) {
    FILE *f = fopen(comm_path, "r");
    if (!f)
        return 1; /* can't verify — conservatively assume it matches */
    char comm[256] = {0};
    if (fgets(comm, sizeof(comm), f)) {
        fclose(f);
        /* strip trailing newline */
        size_t len = strlen(comm);
        while (len > 0 && (comm[len - 1] == '\n' || comm[len - 1] == '\r'))
            comm[--len] = '\0';
        return strcmp(comm, progname) == 0;
    }
    fclose(f);
    return 1; /* can't verify — conservatively assume it matches */
}

int platform_pid_is_program(pid_t pid, const char *progname) {
    /* Check liveness with signal 0 (POSIX) */
    if (kill(pid, 0) != 0)
        return 0;

    /* Verify executable name via /proc/<pid>/comm */
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/comm", (int)pid);
    return platform_comm_file_is_program(path, progname);
}

/* ── Background processes ────────────────────────────────────────────── */

/* The one program whose end is reported; signals are process-wide, so is this. */
static volatile sig_atomic_t g_watched_pid = -1;
static void (*volatile g_watched_done)(void);

/* Reaps every ended child, so that none stays a zombie. */
static void reap_children(int sig) {
    (void)sig;
    int saved_errno = errno;
    int status;
    pid_t p;
    while ((p = waitpid(-1, &status, WNOHANG)) > 0) {
        if (p == (pid_t)g_watched_pid) {
            g_watched_pid = -1;
            if (g_watched_done) g_watched_done();
        }
    }
    errno = saved_errno;
}

static void silence_stdio(void) {
    int devnull = open("/dev/null", O_RDWR);
    if (devnull < 0) return;
    dup2(devnull, STDIN_FILENO);
    dup2(devnull, STDOUT_FILENO);
    dup2(devnull, STDERR_FILENO);
    if (devnull > STDERR_FILENO) close(devnull);
}

/* fork() with the reaper installed and SIGCHLD held back, so that a child
 * which ends at once is still seen; the caller restores @p old. */
static pid_t fork_reaped(sigset_t *old) {
    struct sigaction sa = {0};
    sa.sa_handler = reap_children;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* no SA_RESTART: a blocked read() must be interrupted */
    sigaction(SIGCHLD, &sa, NULL);
    sigset_t chld;
    sigemptyset(&chld);
    sigaddset(&chld, SIGCHLD);
    sigprocmask(SIG_BLOCK, &chld, old);
    return fork();
}

static int spawn_work(void (*work)(void *arg), void *arg) {
    sigset_t old;
    pid_t pid = fork_reaped(&old);
    int failure = errno;
    if (pid == 0) {
        sigprocmask(SIG_SETMASK, &old, NULL);
        silence_stdio();
        work(arg);
        _exit(0);
    }
    sigprocmask(SIG_SETMASK, &old, NULL);
    errno = failure;
    return pid < 0 ? -1 : 0;
}

static int spawn_program(char *const argv[], void (*done)(void)) {
    sigset_t old;
    pid_t pid = fork_reaped(&old);
    int failure = errno;
    if (pid == 0) {
        sigprocmask(SIG_SETMASK, &old, NULL);
        setsid();               /* detach from the terminal session */
        silence_stdio();
        execvp(argv[0], argv);
        _exit(127);
    }
    if (pid > 0) {
        g_watched_done = done;
        g_watched_pid = pid;
    }
    sigprocmask(SIG_SETMASK, &old, NULL);
    errno = failure;
    return pid < 0 ? -1 : 0;
}

/* ── Programs run to their end ───────────────────────────────────────── */

void platform_run_result_free(PlatformRunResult *result) {
    free(result->out);
    free(result->err);
    result->out = result->err = NULL;
}

/* Reads what @p fd has now into the growing text; 0 at end of file, 1 when
 * there may be more, -1 on an error. */
static int drain(int fd, char **text, size_t *len) {
    char chunk[4096];
    ssize_t n = read(fd, chunk, sizeof(chunk));
    if (n < 0) return errno == EINTR || errno == EAGAIN ? 1 : -1;
    if (n == 0) return 0;
    char *grown = realloc(*text, *len + (size_t)n + 1);
    if (!grown) return -1;
    memcpy(grown + *len, chunk, (size_t)n);
    *len += (size_t)n;
    grown[*len] = '\0';
    *text = grown;
    return 1;
}

static void close_pipe(int p[2]) {
    for (int i = 0; i < 2; i++)
        if (p[i] >= 0) { close(p[i]); p[i] = -1; }
}

/* Feeds @p input and collects both outputs without either side blocking. */
static int exchange(int in_fd, int out_fd, int err_fd, const char *input,
                    PlatformRunResult *r) {
    size_t left = input ? strlen(input) : 0, out_len = 0, err_len = 0;
    struct pollfd fds[3] = {
        { .fd = in_fd,  .events = POLLOUT },
        { .fd = out_fd, .events = POLLIN },
        { .fd = err_fd, .events = POLLIN },
    };
    fcntl(in_fd, F_SETFL, O_NONBLOCK);
    if (!left) { close(in_fd); fds[0].fd = -1; }
    int rc = 0;
    while (fds[1].fd >= 0 || fds[2].fd >= 0) {
        if (poll(fds, 3, -1) < 0) {
            if (errno == EINTR) continue;
            rc = -1;
            break;
        }
        if (fds[0].fd >= 0 && fds[0].revents) {
            ssize_t n = write(in_fd, input, left);
            if (n > 0) { input += n; left -= (size_t)n; }
            /* a program that stopped reading says why with its status */
            if (!left || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                close(in_fd);
                fds[0].fd = -1;
            }
        }
        if (fds[1].fd >= 0 && fds[1].revents) {
            int more = drain(out_fd, &r->out, &out_len);
            if (more < 0) rc = -1;
            if (more <= 0) fds[1].fd = -1;
        }
        if (fds[2].fd >= 0 && fds[2].revents) {
            int more = drain(err_fd, &r->err, &err_len);
            if (more < 0) rc = -1;
            if (more <= 0) fds[2].fd = -1;
        }
    }
    if (fds[0].fd >= 0) close(in_fd);
    return rc;
}

static int run_program(char *const argv[], const char *input, PlatformRunResult *r) {
    int in[2] = { -1, -1 }, out[2] = { -1, -1 }, err[2] = { -1, -1 };
    memset(r, 0, sizeof(*r));
    r->out = strdup("");
    r->err = strdup("");
    if (!r->out || !r->err || pipe(in) < 0 || pipe(out) < 0 || pipe(err) < 0) {
        int failure = errno;
        close_pipe(in); close_pipe(out); close_pipe(err);
        platform_run_result_free(r);
        errno = failure;
        return -1;
    }
    struct sigaction ignore = {0}, old_pipe;
    ignore.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &ignore, &old_pipe);
    /* the reaper of the background processes must not take this child */
    sigset_t chld, old_mask;
    sigemptyset(&chld);
    sigaddset(&chld, SIGCHLD);
    sigprocmask(SIG_BLOCK, &chld, &old_mask);
    fflush(NULL);
    pid_t pid = fork();
    if (pid == 0) {
        sigaction(SIGPIPE, &old_pipe, NULL);
        sigprocmask(SIG_SETMASK, &old_mask, NULL);
        dup2(in[0], STDIN_FILENO);
        dup2(out[1], STDOUT_FILENO);
        dup2(err[1], STDERR_FILENO);
        close_pipe(in); close_pipe(out); close_pipe(err);
        execvp(argv[0], argv);
        dprintf(STDERR_FILENO, "cannot run %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    int rc = pid < 0 ? -1 : 0;
    int failure = errno;
    if (pid > 0) {
        close(in[0]);  in[0] = -1;
        close(out[1]); out[1] = -1;
        close(err[1]); err[1] = -1;
        rc = exchange(in[1], out[0], err[0], input, r);
        failure = errno;
        in[1] = -1;             /* closed by exchange() */
        int status = 0;
        pid_t w;
        while ((w = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {}
        if (w < 0) { rc = -1; failure = errno; }
        else r->status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    }
    close_pipe(in); close_pipe(out); close_pipe(err);
    sigaction(SIGPIPE, &old_pipe, NULL);
    sigprocmask(SIG_SETMASK, &old_mask, NULL);
    if (rc != 0) platform_run_result_free(r);
    errno = failure;
    return rc;
}

const PlatformProcessPort *platform_process_port(void) {
    static const PlatformProcessPort port = { run_program, spawn_work, spawn_program };
    return &port;
}
