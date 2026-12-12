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
#include <time.h>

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

/* One run of a program: its pipes, its input, its limits and what it did. */
typedef struct {
    struct pollfd            fds[3];     /* its input, output and error output */
    const char              *input;
    size_t                   left, out_len, err_len;
    pid_t                    pid;
    const char              *name;
    const PlatformRunLimits *limits;
    long long                start, last; /* ms: the start, the last byte (or the exit) */
    int                      exited, status;
} RunState;

static long long mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* How long poll() may wait now: until the next limit, and at most 200 ms
 * while the program runs, so that its exit is seen with the pipes still open. */
static int run_wait_ms(const RunState *st, long long now) {
    long long idle = st->exited ? st->limits->grace_ms : st->limits->idle_ms;
    long long until = st->last + idle;
    long long ceiling = st->start + st->limits->ceiling_ms;
    if (ceiling < until) until = ceiling;
    long long wait = until - now;
    if (!st->exited && wait > 200) wait = 200;
    return wait < 0 ? 0 : (int)wait;
}

/* Moves the input and the outputs on what poll() found; -1 on a read error. */
static int run_transfer(RunState *st, PlatformRunResult *r) {
    int rc = 0;
    struct pollfd *f = st->fds;
    if (f[0].fd >= 0 && f[0].revents) {
        ssize_t n = write(f[0].fd, st->input, st->left);
        if (n > 0) { st->input += n; st->left -= (size_t)n; }
        /* a program that stopped reading says why with its status */
        if (!st->left || (n < 0 && errno != EAGAIN && errno != EINTR)) {
            close(f[0].fd);
            f[0].fd = -1;
        }
    }
    char **text[3] = { NULL, &r->out, &r->err };
    size_t *len[3] = { NULL, &st->out_len, &st->err_len };
    for (int i = 1; i < 3; i++) {
        if (f[i].fd < 0 || !f[i].revents) continue;
        int more = drain(f[i].fd, text[i], len[i]);
        if (more < 0) rc = -1;
        if (more > 0) st->last = mono_ms();
        else f[i].fd = -1;
    }
    return rc;
}

/* Notes the exit of the program while its pipes are open. */
static void run_check_exit(RunState *st) {
    int status;
    if (st->exited || waitpid(st->pid, &status, WNOHANG) != st->pid) return;
    st->exited = 1;
    st->status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    st->last = mono_ms();        /* the grace counts from the exit */
}

/* A limit was reached: the grace ends the run, an idle limit or the ceiling
 * kills the program.  Both are said on stderr.  @return 0 or -1 (ETIMEDOUT). */
static int run_limit_reached(RunState *st, long long now) {
    if (st->exited) {
        fprintf(stderr, "%s exited; a process it started keeps its output open "
                "and is not waited for\n", st->name);
        return 0;
    }
    int ceiling = now >= st->start + st->limits->ceiling_ms;
    kill(st->pid, SIGKILL);
    int status;
    while (waitpid(st->pid, &status, 0) < 0 && errno == EINTR) {}
    st->exited = 1;
    st->status = 128 + SIGKILL;
    fprintf(stderr, "%s killed: %s %d ms (it wrote %zu bytes of output and %zu of "
            "error output)\n", st->name, ceiling ? "it ran past its limit of" :
            "it was silent for its limit of", ceiling ? st->limits->ceiling_ms :
            st->limits->idle_ms, st->out_len, st->err_len);
    errno = ETIMEDOUT;
    return -1;
}

/* Feeds the input and collects both outputs without either side blocking,
 * within the limits.  @return 0, or -1 with errno. */
static int exchange(RunState *st, PlatformRunResult *r) {
    fcntl(st->fds[0].fd, F_SETFL, O_NONBLOCK);
    if (!st->left) { close(st->fds[0].fd); st->fds[0].fd = -1; }
    int rc = 0;
    while (rc == 0 && (st->fds[1].fd >= 0 || st->fds[2].fd >= 0)) {
        long long now = mono_ms();
        int wait = run_wait_ms(st, now);
        if (wait == 0) {
            rc = run_limit_reached(st, now);
            break;
        }
        int n = poll(st->fds, 3, wait);
        if (n < 0 && errno != EINTR) rc = -1;
        if (n > 0) rc = run_transfer(st, r);
        run_check_exit(st);
    }
    if (st->fds[0].fd >= 0) close(st->fds[0].fd);
    return rc;
}

/* Waits for the program, unless the exchange saw it end; its status. */
static int run_reap(RunState *st, PlatformRunResult *r) {
    if (!st->exited) {
        int status = 0;
        pid_t w;
        while ((w = waitpid(st->pid, &status, 0)) < 0 && errno == EINTR) {}
        if (w < 0) return -1;
        st->status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    }
    r->status = st->status;
    return 0;
}

static int run_program(char *const argv[], const char *input, const PlatformRunLimits *limits,
                       PlatformRunResult *r) {
    static const PlatformRunLimits defaults = PLATFORM_RUN_LIMITS_DEFAULT;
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
        RunState st = {
            .fds = { { .fd = in[1], .events = POLLOUT }, { .fd = out[0], .events = POLLIN },
                     { .fd = err[0], .events = POLLIN } },
            .input = input, .left = input ? strlen(input) : 0, .pid = pid, .name = argv[0],
            .limits = limits ? limits : &defaults,
        };
        st.start = st.last = mono_ms();
        rc = exchange(&st, r);
        failure = errno;
        if (run_reap(&st, r) != 0 && rc == 0) { rc = -1; failure = errno; }
        in[1] = -1;             /* closed by exchange() */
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
