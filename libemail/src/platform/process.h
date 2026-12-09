/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-04-09 */
/* Interface of the platform's process identity helpers. */
#ifndef PLATFORM_PROCESS_H
#define PLATFORM_PROCESS_H

#include <sys/types.h>

/**
 * @file process.h
 * @brief Platform abstraction for process identity helpers.
 */

/**
 * @brief Returns the calling process's PID.
 */
pid_t platform_getpid(void);

/**
 * @brief Checks whether a process with the given PID is currently running
 *        AND its executable name matches @p progname.
 *
 * Uses kill(pid, 0) to test liveness, then reads the process name from the
 * OS (e.g. /proc/<pid>/comm on Linux).  If the name cannot be determined,
 * the function conservatively returns 1 (assume it matches).
 *
 * @param pid      PID to check.
 * @param progname Expected program name (basename, not full path).
 * @return 1 if the process is alive and matches @p progname, 0 otherwise.
 */
int platform_pid_is_program(pid_t pid, const char *progname);

/**
 * @brief The name check of platform_pid_is_program(), on a given file.
 *
 * @p comm_path holds the process name (one line).  A file that cannot be
 * opened or read gives 1 ("cannot verify, assume it matches"), as for a pid.
 *
 * @return 1 when the first line (without CR/LF) equals @p progname or the
 *         file cannot be read, 0 otherwise.
 */
int platform_comm_file_is_program(const char *comm_path, const char *progname);

/** @brief What a program run by PlatformProcessPort.run did. */
typedef struct {
    int   status;   /**< exit status; 127 not started, 128+N killed by signal N */
    char *out;      /**< its whole standard output, never NULL after run() == 0 */
    char *err;      /**< its whole standard error, never NULL after run() == 0 */
} PlatformRunResult;

/** @brief Frees the texts of @p result. */
void platform_run_result_free(PlatformRunResult *result);

/**
 * @brief The calls that start processes (policies/code-design-model.md: the
 *        logic gets the port; a test gives a fake).
 */
typedef struct {
    /**
     * Runs argv[0] (found on PATH) and waits for it.  @p input (may be NULL)
     * is its standard input.
     * @return 0 with @p result filled in (whatever the exit status), -1 with
     *         errno when no process could be made.
     */
    int (*run)(char *const argv[], const char *input, PlatformRunResult *result);
    /**
     * Runs work(arg) in a background process with its stdio on /dev/null.
     * @return 0, or -1 with errno when no process could be made.
     */
    int (*spawn_work)(void (*work)(void *arg), void *arg);
    /**
     * Starts argv[0] in a session of its own with its stdio on /dev/null.
     * @p done is called from a signal handler when it exits, so it may only
     * set flags; the signal interrupts a blocked read().
     * @return 0, or -1 with errno when no process could be made.
     */
    int (*spawn_program)(char *const argv[], void (*done)(void));
} PlatformProcessPort;

/** @brief The real processes of this system. */
const PlatformProcessPort *platform_process_port(void);

#endif /* PLATFORM_PROCESS_H */
