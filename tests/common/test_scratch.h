/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-10-11 */
/* Per-process scratch directory of the C test suites, under build/. */
#ifndef TEST_SCRATCH_H
#define TEST_SCRATCH_H

#include <limits.h>
#include <stddef.h>
#include <sys/types.h>

/**
 * @file test_scratch.h
 * @brief Every path a C test uses lives under build/tests/<category>/work-<pid>.
 *
 * A test never uses the shared system temp directory: a fixed path is read back from the previous run and
 * collides between users.  The directory is removed when the process ends
 * (atexit, so the failure path too); a killed run leaves it under build/,
 * where `./manage.sh clean` takes it.
 *
 * Implemented in test_scratch.c, which every test target compiles with
 * TEST_BUILD_DIR and TEST_CATEGORY defined by CMake.
 */

/** @brief The process's scratch directory; created on first use. */
const char *test_scratch_dir(void);

/**
 * @brief Absolute path of @p rel inside the scratch directory ("" is the
 *        directory itself).
 *
 * The same @p rel always yields the same pointer, which stays valid for the
 * life of the process, so it can be kept in a `const char *`.
 */
const char *test_path(const char *rel);

/** @brief Shorthand for test_path(); adjacent string literals concatenate. */
#define TP(...) test_path(__VA_ARGS__)

/**
 * @brief Remove a tree below the scratch directory.
 *
 * Refuses (returns -1) any path that is not inside this process's scratch
 * directory.  A missing path is success.
 */
int test_rmtree(const char *path);

/**
 * @brief mkdtemp() inside the scratch directory.
 * @return buf, or NULL (and a message on stderr) on failure.
 */
char *test_mkdtemp(char *buf, size_t n, const char *prefix);

/** @brief Set HOME and the three XDG_* variables from one fixture home. */
void test_set_home(const char *home);

/**
 * @brief Start a mock server and wait until it has bound its port.
 *
 * The mock is started with `<prefix>_PORT` set to @p want_port (or unset when
 * 0, so the kernel picks one) and `<prefix>_PORT_FILE` naming a file in the
 * scratch directory; the call returns when the mock has written the port it
 * really got there.  The mock's stdout and stderr go to a log in the scratch
 * directory.  The environment the caller set (MOCK_*_SUBJECT and the like) is
 * inherited, and the working directory is kept.
 *
 * @param bin       Path of the mock binary.
 * @param prefix    Variable prefix, e.g. "MOCK_IMAP".
 * @param want_port 0, or the port to bind (a restart on the same port).
 * @param port_out  Receives the bound port.
 * @return the pid, or -1 with a message (and the mock's log) on stderr.
 */
pid_t test_spawn_mock(const char *bin, const char *prefix, int want_port,
                      int *port_out);

/**
 * @brief The check that a test left nothing running (EMAIL-339).
 *
 * Waits for every child of this process to end; one that still runs at the
 * hang limit is named on stderr, killed and counted.  It runs by itself when a test
 * program exits (a leftover makes the program fail), and every child the test
 * program forks is also killed when the program dies (a crashed or killed run).
 *
 * @return the number of processes that were left.
 */
int test_children_left(void);

/** @brief Make the calling process, a forked one, a test program of its own: both guards. */
void test_guard_children(void);

/** @brief The log file of a mock started by test_spawn_mock(), by its pid (NULL if unknown). */
const char *test_mock_log(pid_t pid);

/** @brief How many lines of the file @p path contain @p needle (0 if unreadable). */
int test_log_count(const char *path, const char *needle);

/**
 * @brief The poll interval of every wait of the C tests, in milliseconds.
 */
#define TEST_POLL_MS 10

/**
 * @brief The one hang limit of a test (policies/test-strategies-model.md,
 *        pattern 3): no wait has a limit of its own.
 *
 * Every wait below ends when its event comes.  When the hang limit of the
 * running test is reached first, the wait names what it waited for and ends
 * the program; a passing test never reaches it.
 */
extern int g_test_alarm_s;

/** @brief The hang limit @p base made ten times longer when @p ld_preload shows Valgrind (EMAIL-384). */
int test_alarm_scaled(int base, const char *ld_preload);

/** @brief Starts the hang limit of a test (g_test_alarm_s seconds from now). */
void test_hang_begin(void);

/** @brief Milliseconds left until the hang limit (at least 1). */
int test_hang_left_ms(void);

/** @brief Whether the hang limit is reached. */
int test_hang_over(void);

/** @brief The hang: names the event waited for and ends the program. */
void test_hang(const char *file, int line, const char *what) __attribute__((noreturn));

/** @brief The place of a wait, for the message of a hang. */
typedef struct { const char *file; int line; } TestAt;
#define TEST_AT ((TestAt){ __FILE__, __LINE__ })

/** @brief Waits for @p want lines of @p path to contain @p needle; returns 0. */
int test_log_wait_(const char *path, const char *needle, int want, TestAt at);
#define test_log_wait(path, needle, want) test_log_wait_((path), (needle), (want), TEST_AT)

/**
 * @brief Waits until @p cond(@p arg) returns non-zero.
 *
 * The one poll loop of the C tests: the condition is checked at once and then
 * every TEST_POLL_MS milliseconds.
 * @return 0.
 */
int test_wait_until_(int (*cond)(void *arg), void *arg, const char *what, TestAt at);
#define test_wait_until(cond, arg) test_wait_until_((cond), (arg), #cond "(" #arg ")", TEST_AT)

/**
 * @brief Waits for the child @p pid to exit and reaps it.
 *
 * A child still alive at the hang limit is killed and named.  A child that a
 * SIGCHLD handler of the code under test reaped already (waitpid() says
 * ECHILD) counts as exited; @p status is then left as it was.
 * @param status receives the wait status (may be NULL).
 * @return 0 when the child exited, -1 when @p pid <= 0.
 */
int test_wait_child_(pid_t pid, int *status, const char *file, int line);
#define test_wait_child(pid, status) test_wait_child_((pid), (status), __FILE__, __LINE__)

/** @brief Waits until something accepts a TCP connection on 127.0.0.1:@p port; returns 0. */
int test_wait_port_(int port, const char *file, int line);
#define test_wait_port(port) test_wait_port_((port), __FILE__, __LINE__)

/** @brief Waits until the file @p path exists; returns 0. */
int test_wait_file_(const char *path, const char *file, int line);
#define test_wait_file(path) test_wait_file_((path), __FILE__, __LINE__)

/**
 * @brief Waits until the main thread of @p pid sleeps (state S in /proc).
 *
 * A child that must act only once its parent waits for input (types keys,
 * sends SIGWINCH) uses it instead of guessing how long the parent takes to
 * get there: a process blocked in read() or poll() sleeps.
 * @return 0 when it sleeps, -1 when there is no such process to read.
 */
int test_wait_sleeping_(pid_t pid, const char *file, int line);
#define test_wait_sleeping(pid) test_wait_sleeping_((pid), __FILE__, __LINE__)

/**
 * @brief Takes the lock of the key log @p path (terminal_idle_mark()): while it
 *        is held the program records no "idle".  Give the program its input,
 *        then test_key_log_unlock().  @return the descriptor, or -1.
 */
int test_key_log_lock(const char *path);

/** @brief Releases the lock; returns the size of the log as it was under it. */
long test_key_log_unlock(int fd);

/** @brief The size of the key log @p path, 0 when there is none. */
long test_key_log_size(const char *path);

/**
 * @brief Waits for the key log @p path to grow beyond @p size: the program has
 *        handled what it was given under the lock that returned @p size.
 */
int test_key_log_wait_(const char *path, long size, const char *file, int line);
#define test_key_log_wait(path, size) test_key_log_wait_((path), (size), __FILE__, __LINE__)

/**
 * @brief Ends a forked mock whose client is done: once it waits for a further
 *        connection (or has exited), it is terminated and reaped.
 */
void test_stop_mock_(pid_t pid, const char *file, int line);
#define test_stop_mock(pid) test_stop_mock_((pid), __FILE__, __LINE__)

/** @brief A loopback port nobody listens on at this moment. */
int test_unused_port(void);

/** @brief How deep in RUN_TEST calls the process is (run_test.h). */
extern int g_test_depth;

/**
 * @brief Arms the hang limit of a test: after @p seconds a wait names what it
 *        waited for; a test that hangs outside a wait is ended by SIGRTMIN a
 *        tenth later.
 *
 * A POSIX timer of its own, not alarm(): a test that uses alarm() for itself
 * cannot replace or cancel the ceiling.  A forked child does not inherit it.
 */
void test_ceiling_start(int seconds);

/** @brief Disarms the ceiling armed by test_ceiling_start(). */
void test_ceiling_stop(void);

/** @brief Whether the inner test @p name is selected by $TEST_SUBFILTER (SUITE:TEST). */
int test_sub_selected(const char *name);

/** @brief How many inner tests $TEST_SUBFILTER has selected so far. */
extern int g_sub_selected;

/**
 * @brief Whether the test named @p name is selected by $TEST_FILTER.
 *
 * Unset or empty selects everything; otherwise the name must equal the
 * variable's value, or match it as a shell pattern (fnmatch).  When a filter is set and nothing was selected by the end
 * of the process, the process exits non-zero: a filter that matches no test
 * must not look like a pass.
 */
int test_selected(const char *name);

#endif /* TEST_SCRATCH_H */
