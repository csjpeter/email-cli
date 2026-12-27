/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-10-11 */
/* Per-process scratch directory of the C test suites, under build/. */
#include "test_scratch.h"

#include <dirent.h>
#include <fnmatch.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef TEST_BUILD_DIR
#error "TEST_BUILD_DIR must be defined by the build system"
#endif
#ifndef TEST_CATEGORY
#error "TEST_CATEGORY must be defined by the build system"
#endif

#define MAX_PATHS 1024

static char  g_root[PATH_MAX];
static pid_t g_owner;
static char *g_paths[MAX_PATHS];
static int   g_npaths;

/* ── No process outlives its test (EMAIL-339) ───────────────────────────── */

static pid_t g_guard;

/* Every child a test program forks itself (a mock in-process or exec'd, a pty
 * feeder) is killed when its parent ends, however it ends.  Not a grandchild:
 * the code under test detaches processes on purpose (the browser launcher),
 * and those must outlive the child that started them. */
static void die_with_parent(void)
{
    if (getppid() != g_guard) return;
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0) {
        perror("prctl(PR_SET_PDEATHSIG)");
        _exit(126);
    }
}

/* The parent of @p pid, or -1 when it cannot be read (it has just gone). */
static pid_t parent_of(pid_t pid)
{
    char path[64], buf[512];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    const char *p = strrchr(buf, ')');       /* the name may hold anything */
    int ppid = -1;
    if (!p || sscanf(p + 1, " %*c %d", &ppid) != 1) return -1;
    return ppid;
}

static int no_child_runs(void *arg)
{
    (void)arg;
    pid_t r;
    while ((r = waitpid(-1, NULL, WNOHANG)) > 0)
        ;                                     /* reap what has ended */
    return r < 0;                             /* ECHILD: none at all */
}

int test_children_left(void)
{
    while (!no_child_runs(NULL) && !test_hang_over()) {
        struct timespec ts = {0, TEST_POLL_MS * 1000L * 1000L};
        nanosleep(&ts, NULL);   /* the poll interval, not a guess at a duration */
    }
    if (no_child_runs(NULL)) return 0;
    DIR *d = opendir("/proc");
    if (!d) { perror("/proc"); return 1; }
    int left = 0;
    for (struct dirent *e; (e = readdir(d)) != NULL; ) {
        pid_t pid = (pid_t)atoi(e->d_name);
        if (pid <= 0 || parent_of(pid) != getpid()) continue;
        char path[64], cmd[256] = "?";
        snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)pid);
        FILE *f = fopen(path, "r");
        if (f) {
            size_t n = fread(cmd, 1, sizeof(cmd) - 1, f);
            if (n > 0) cmd[n] = '\0';         /* argv[0] */
            fclose(f);
        }
        fprintf(stderr, "  [FAIL] left running by the test: pid %d %s (killed)\n",
                (int)pid, cmd);
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        left++;
    }
    closedir(d);
    return left;
}

static void check_children_at_exit(void)
{
    if (g_guard != getpid()) return;
    test_hang_begin();
    if (test_children_left() == 0) return;
    fflush(NULL);
    _exit(EXIT_FAILURE);
}

void test_guard_children(void)
{
    g_guard = getpid();
}

/* Before main(): registered first, so it runs after every other atexit step. */
__attribute__((constructor)) static void guard_init(void)
{
    int rc = pthread_atfork(NULL, NULL, die_with_parent);
    if (rc != 0 || atexit(check_children_at_exit) != 0) {
        fprintf(stderr, "test_scratch: cannot guard the child processes\n");
        exit(EXIT_FAILURE);
    }
    test_guard_children();
}

static int mkdir_p(const char *path)
{
    char buf[PATH_MAX];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(buf)) return -1;
    memcpy(buf, path, n + 1);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        if (mkdir(buf, 0700) != 0 && errno != EEXIST) return -1;
        *p = '/';
    }
    if (mkdir(buf, 0700) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int nftw_cb(const char *path, const struct stat *sb, int type,
                   struct FTW *ftw)
{
    (void)sb; (void)ftw;
    if (type == FTW_D || type == FTW_DNR || type == FTW_DP) {
        (void)chmod(path, 0700);
        return rmdir(path) != 0 && errno != ENOENT ? 1 : 0;
    }
    return unlink(path) != 0 && errno != ENOENT ? 1 : 0;
}

int test_rmtree(const char *path)
{
    size_t rl = strlen(g_root);
    if (rl == 0 || strncmp(path, g_root, rl) != 0 ||
        (path[rl] != '/' && path[rl] != '\0') || strstr(path, "..") != NULL) {
        fprintf(stderr, "test_rmtree: refusing unsafe path '%s'\n", path);
        return -1;
    }
    struct stat st;
    if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode)) return unlink(path);
    (void)chmod(path, 0700);
    return nftw(path, nftw_cb, 32, FTW_DEPTH | FTW_PHYS);
}

static int g_filter_selected;
static int g_filter_set;
static pid_t g_filter_owner;

/* Runs in forked children too: only the process that made the directory
 * removes it, and only the process that read the filter judges it. */
static void at_exit_handler(void)
{
    if (g_owner == getpid() && g_root[0] != '\0') (void)test_rmtree(g_root);
    if (g_filter_set && g_filter_owner == getpid() && g_filter_selected == 0) {
        fprintf(stderr, "TEST_FILTER='%s' matched no test\n",
                getenv("TEST_FILTER"));
        _exit(EXIT_FAILURE);
    }
}

static void register_at_exit(void)
{
    static int done;
    if (done) return;
    done = 1;
    atexit(at_exit_handler);
}

const char *test_scratch_dir(void)
{
    if (g_root[0] == '\0') {
        snprintf(g_root, sizeof(g_root), "%s/tests/%s/work-%d",
                 TEST_BUILD_DIR, TEST_CATEGORY, (int)getpid());
        g_owner = getpid();
        if (mkdir_p(g_root) != 0) {
            fprintf(stderr, "test_scratch: cannot create '%s': %s\n",
                    g_root, strerror(errno));
            exit(EXIT_FAILURE);
        }
        register_at_exit();
    }
    return g_root;
}

const char *test_path(const char *rel)
{
    const char *root = test_scratch_dir();
    char full[PATH_MAX];
    if (rel[0] == '\0') snprintf(full, sizeof(full), "%s", root);
    else snprintf(full, sizeof(full), "%s/%s", root, rel);
    for (int i = 0; i < g_npaths; i++)
        if (strcmp(g_paths[i], full) == 0) return g_paths[i];
    if (g_npaths >= MAX_PATHS) {
        fprintf(stderr, "test_path: too many distinct paths\n");
        exit(EXIT_FAILURE);
    }
    g_paths[g_npaths] = strdup(full);
    if (!g_paths[g_npaths]) exit(EXIT_FAILURE);
    return g_paths[g_npaths++];
}

char *test_mkdtemp(char *buf, size_t n, const char *prefix)
{
    snprintf(buf, n, "%s/%s-XXXXXX", test_scratch_dir(), prefix);
    if (!mkdtemp(buf)) {
        fprintf(stderr, "test_mkdtemp: '%s': %s\n", buf, strerror(errno));
        return NULL;
    }
    return buf;
}

void test_set_home(const char *home)
{
    char p[PATH_MAX];
    setenv("HOME", home, 1);
    snprintf(p, sizeof(p), "%s/.config", home);
    setenv("XDG_CONFIG_HOME", p, 1);
    snprintf(p, sizeof(p), "%s/.local/share", home);
    setenv("XDG_DATA_HOME", p, 1);
    snprintf(p, sizeof(p), "%s/.cache", home);
    setenv("XDG_CACHE_HOME", p, 1);
}

static int read_file(const char *path, char *buf, size_t n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t r = read(fd, buf, n - 1);
    close(fd);
    if (r <= 0) return -1;
    buf[r] = '\0';
    return 0;
}

#define MAX_MOCK_LOGS 16
static struct { pid_t pid; char path[PATH_MAX]; } g_mock_logs[MAX_MOCK_LOGS];
static int g_nmock_logs;

/* The mock has written its port, or it has exited before that. */
struct mock_up { const char *portfile; pid_t pid; int port; int exited; };

static int mock_published(void *arg)
{
    struct mock_up *m = arg;
    char buf[32];
    if (read_file(m->portfile, buf, sizeof(buf)) == 0 && (m->port = atoi(buf)) > 0)
        return 1;
    int st;
    if (waitpid(m->pid, &st, WNOHANG) == m->pid) { m->exited = 1; return 1; }
    return 0;
}

pid_t test_spawn_mock(const char *bin, const char *prefix, int want_port,
                      int *port_out)
{
    static int seq;
    char portfile[PATH_MAX], logfile[PATH_MAX], var[128], num[16];
    int n = ++seq;
    snprintf(portfile, sizeof(portfile), "%s/mock-%s-%d.port",
             test_scratch_dir(), prefix, n);
    snprintf(logfile, sizeof(logfile), "%s/mock-%s-%d.log",
             test_scratch_dir(), prefix, n);
    if (unlink(portfile) != 0 && errno != ENOENT) {
        fprintf(stderr, "test_spawn_mock: %s: %s\n", portfile, strerror(errno));
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return -1; }
    if (pid == 0) {
        snprintf(var, sizeof(var), "%s_PORT_FILE", prefix);
        setenv(var, portfile, 1);
        snprintf(var, sizeof(var), "%s_PORT", prefix);
        if (want_port > 0) {
            snprintf(num, sizeof(num), "%d", want_port);
            setenv(var, num, 1);
        } else {
            unsetenv(var);
        }
        int lfd = open(logfile, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (lfd < 0) _exit(126);
        dup2(lfd, 1);
        dup2(lfd, 2);
        close(lfd);
        execl(bin, bin, (char *)NULL);
        _exit(127);
    }

    struct mock_up m = { portfile, pid, 0, 0 };
    test_wait_until(mock_published, &m);
    if (m.exited) {
        char log[2048] = "";
        (void)read_file(logfile, log, sizeof(log));
        fprintf(stderr, "test_spawn_mock: %s exited before it listened:\n%s\n",
                bin, log);
        return -1;
    }
    if (port_out) *port_out = m.port;
    int slot = g_nmock_logs % MAX_MOCK_LOGS;
    g_mock_logs[slot].pid = pid;
    snprintf(g_mock_logs[slot].path, PATH_MAX, "%s", logfile);
    g_nmock_logs++;
    return pid;
}

const char *test_mock_log(pid_t pid)
{
    for (int i = 0; i < MAX_MOCK_LOGS && i < g_nmock_logs; i++)
        if (g_mock_logs[i].pid == pid) return g_mock_logs[i].path;
    return NULL;
}

int test_log_count(const char *path, const char *needle)
{
    FILE *fp = fopen(path, "r");
    if (!fp) return 0;
    char line[4096];
    int n = 0;
    while (fgets(line, sizeof(line), fp))
        if (strstr(line, needle)) n++;
    fclose(fp);
    return n;
}

struct log_want { const char *path, *needle; int want; };

static int log_reached(void *arg)
{
    const struct log_want *w = arg;
    return test_log_count(w->path, w->needle) >= w->want;
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The one hang limit: the end of the running test, in now_ms() time. */
static long long g_hang_at;

void test_hang_begin(void)
{
    g_hang_at = now_ms() + (long long)g_test_alarm_s * 1000;
}

int test_hang_left_ms(void)
{
    if (!g_hang_at) test_hang_begin();     /* a wait outside RUN_TEST */
    long long left = g_hang_at - now_ms();
    if (left < 1) return 1;
    return left > INT_MAX ? INT_MAX : (int)left;
}

int test_hang_over(void)
{
    if (!g_hang_at) test_hang_begin();
    return now_ms() >= g_hang_at;
}

void test_hang(const char *file, int line, const char *what)
{
    fflush(stdout);
    fprintf(stderr, "HANG %s:%d: waited up to the hang limit of a test (%d s) for: %s\n",
            file, line, g_test_alarm_s, what);
    exit(EXIT_FAILURE);                    /* atexit: what was started is stopped */
}

static void poll_step(void)
{
    struct timespec ts = {0, TEST_POLL_MS * 1000L * 1000L};
    nanosleep(&ts, NULL);   /* the poll interval, not a guess at a duration */
}

int test_wait_until_(int (*cond)(void *arg), void *arg, const char *what, TestAt at)
{
    while (!cond(arg)) {
        if (test_hang_over()) test_hang(at.file, at.line, what);
        poll_step();
    }
    return 0;
}

int test_log_wait_(const char *path, const char *needle, int want, TestAt at)
{
    struct log_want w = { path, needle, want };
    char what[PATH_MAX + 256];
    snprintf(what, sizeof(what), "%d line(s) with \"%s\" in %s", want, needle, path);
    return test_wait_until_(log_reached, &w, what, at);
}

struct child_want { pid_t pid; int *status; };

static int child_exited(void *arg)
{
    struct child_want *c = arg;
    int st = 0;
    pid_t r = waitpid(c->pid, &st, WNOHANG);
    if (r == 0) return 0;
    if (r == c->pid && c->status) *c->status = st;
    return 1;
}

int test_wait_child_(pid_t pid, int *status, const char *file, int line)
{
    if (pid <= 0) return -1;
    struct child_want c = { pid, status };
    /* ECHILD: a SIGCHLD handler of the code under test (bg_sync_sigchld)
     * reaped it already, so it has exited; its status is unknown then. */
    while (!child_exited(&c)) {
        if (test_hang_over()) {
            char what[64];
            kill(pid, SIGKILL);
            waitpid(pid, NULL, 0);
            snprintf(what, sizeof(what), "the exit of child %d (killed)", (int)pid);
            test_hang(file, line, what);
        }
        poll_step();
    }
    return 0;
}

static int port_accepts(void *arg)
{
    int port = *(const int *)arg;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 0;
    struct sockaddr_in a = {0};
    a.sin_family      = AF_INET;
    a.sin_port        = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int ok = connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0;
    close(fd);
    return ok;
}

int test_wait_port_(int port, const char *file, int line)
{
    char what[64];
    snprintf(what, sizeof(what), "a listener on 127.0.0.1:%d", port);
    return test_wait_until_(port_accepts, &port, what, (TestAt){ file, line });
}

static int file_exists(void *arg)
{
    return access((const char *)arg, F_OK) == 0;
}

int test_wait_file_(const char *path, const char *file, int line)
{
    return test_wait_until_(file_exists, (void *)path, path, (TestAt){ file, line });
}

static int proc_sleeps(void *arg)
{
    char path[64], buf[512];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)*(const pid_t *)arg);
    if (read_file(path, buf, sizeof(buf)) != 0) return 0;
    const char *rp = strrchr(buf, ')');          /* the name may hold spaces */
    return rp && rp[1] == ' ' && rp[2] == 'S';
}

int test_wait_sleeping_(pid_t pid, const char *file, int line)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    if (access(path, R_OK) != 0) return -1;
    return test_wait_until_(proc_sleeps, &pid, "the process to sleep in a wait for input", (TestAt){ file, line });
}

/* Sleeping in a call, or exited and not yet reaped. */
static int proc_idle(void *arg)
{
    pid_t pid = *(const pid_t *)arg;
    if (proc_sleeps(arg)) return 1;
    siginfo_t si;
    memset(&si, 0, sizeof(si));
    if (waitid(P_PID, (id_t)pid, &si, WEXITED | WNOHANG | WNOWAIT) != 0)
        return errno == ECHILD;                    /* already reaped */
    return si.si_pid == pid;
}

void test_stop_mock_(pid_t pid, const char *file, int line)
{
    if (pid <= 0) return;
    (void)test_wait_until_(proc_idle, &pid, "the mock to wait for a further client", (TestAt){ file, line });
    if (kill(pid, SIGTERM) != 0 && errno != ESRCH)
        fprintf(stderr, "%s:%d: kill of mock %d: %s\n", file, line, (int)pid, strerror(errno));
    (void)test_wait_child_(pid, NULL, file, line);
}

int test_unused_port(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a = {0};
    a.sin_family      = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(a);
    int port = -1;
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) == 0 &&
        getsockname(fd, (struct sockaddr *)&a, &len) == 0)
        port = ntohs(a.sin_port);
    close(fd);
    return port;
}

int test_key_log_lock(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) { fprintf(stderr, "key log %s: %s\n", path, strerror(errno)); return -1; }
    while (flock(fd, LOCK_EX) != 0 && errno == EINTR) { }
    return fd;
}

long test_key_log_size(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (long)st.st_size : 0;
}

long test_key_log_unlock(int fd)
{
    struct stat st;
    long size = fd >= 0 && fstat(fd, &st) == 0 ? (long)st.st_size : 0;
    if (fd >= 0) {
        flock(fd, LOCK_UN);                 /* also for a copy a fork made */
        close(fd);
    }
    return size;
}

typedef struct { const char *path; long size; } KeyLogWait;

static int key_log_passed(void *arg)
{
    const KeyLogWait *w = arg;
    return test_key_log_size(w->path) > w->size;
}

int test_key_log_wait_(const char *path, long size, const char *file, int line)
{
    KeyLogWait w = { path, size };
    return test_wait_until_(key_log_passed, &w, "a later idle record of the program's key log",
                            (TestAt){ file, line });
}

int g_test_depth;
int g_test_alarm_s = 300;

int test_alarm_scaled(int base, const char *ld_preload)
{
    /* Valgrind preloads vgpreload_*.so into the client; its code runs
     * twenty to fifty times slower, so a suite that is far inside the limit
     * natively must not be ended by the ceiling (EMAIL-384). */
    if (ld_preload && strstr(ld_preload, "vgpreload")) return base * 10;
    return base;
}

__attribute__((constructor)) static void test_alarm_init(void)
{
    g_test_alarm_s = test_alarm_scaled(g_test_alarm_s, getenv("LD_PRELOAD"));
}
int g_sub_selected;

static timer_t g_ceiling;
static pid_t g_ceiling_owner;

void test_ceiling_stop(void)
{
    if (g_ceiling_owner == getpid()) timer_delete(g_ceiling);
    g_ceiling_owner = 0;
}

void test_ceiling_start(int seconds)
{
    struct sigevent ev;
    struct itimerspec its;
    test_ceiling_stop();
    test_hang_begin();
    memset(&ev, 0, sizeof ev);
    memset(&its, 0, sizeof its);
    ev.sigev_notify = SIGEV_SIGNAL;
    ev.sigev_signo = SIGRTMIN;     /* default action: ends the process */
    its.it_value.tv_sec = seconds + seconds / 10 + 1;  /* a wait names its event first */
    if (timer_create(CLOCK_MONOTONIC, &ev, &g_ceiling) != 0 ||
        timer_settime(g_ceiling, 0, &its, NULL) != 0) {
        perror("test ceiling");
        exit(1);
    }
    g_ceiling_owner = getpid();
}

int test_sub_selected(const char *name)
{
    const char *f = getenv("TEST_SUBFILTER");
    if (!f || !f[0]) return 1;
    if (fnmatch(f, name, 0) != 0) return 0;
    g_sub_selected++;
    return 1;
}

int test_selected(const char *name)
{
    const char *f = getenv("TEST_FILTER");
    if (!f || !f[0]) return 1;
    if (!g_filter_set) {
        g_filter_set = 1;
        g_filter_owner = getpid();
        register_at_exit();
    }
    if (fnmatch(f, name, 0) != 0) return 0;
    g_filter_selected++;
    return 1;
}
