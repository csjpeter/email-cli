/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-09 */
/* Interface of the sync lock: one pid file, one verdict (EMAIL-340). */
#ifndef DOMAIN_SYNC_LOCK_H
#define DOMAIN_SYNC_LOCK_H

#include <sys/types.h>

/**
 * @brief Decides who holds the sync lock.
 *
 * @param pid_in_file The pid the lock file names; <= 0 when there is none.
 * @param self_pid    The asking process: its own pid never blocks it.
 * @param is_program  Whether a pid is alive and runs the named program.
 * @return The pid of another running sync, or 0 when the lock is free.
 */
int sync_lock_verdict(int pid_in_file, int self_pid,
                      int (*is_program)(pid_t pid, const char *progname));

/** @brief The pid of another running sync, or 0. */
int sync_lock_holder(void);

/**
 * @brief Takes the lock for this process.
 *
 * A lock file that cannot be written is reported on stderr and the sync goes
 * on: the lock only guards against a second run.
 *
 * @return 0 when taken, else the pid of the sync that holds it.
 */
int sync_lock_take(void);

/** @brief Removes the lock file. */
void sync_lock_release(void);

#endif /* DOMAIN_SYNC_LOCK_H */
