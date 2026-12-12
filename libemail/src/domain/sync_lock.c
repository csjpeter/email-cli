/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-09 */
/* The sync lock: <cache dir>/email-cli/sync.pid. */
#include "sync_lock.h"
#include "fs_util.h"
#include "raii.h"
#include "platform/path.h"
#include "platform/process.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* The programs that run a sync. */
static const char *const SYNC_PROGRAMS[] = { "email-cli", "email-sync", "email-tui" };

int sync_lock_verdict(int pid_in_file, int self_pid,
                      int (*is_program)(pid_t pid, const char *progname)) {
    if (pid_in_file <= 0 || pid_in_file == self_pid) return 0;
    for (size_t i = 0; i < sizeof(SYNC_PROGRAMS) / sizeof(SYNC_PROGRAMS[0]); i++)
        if (is_program((pid_t)pid_in_file, SYNC_PROGRAMS[i])) return pid_in_file;
    return 0;
}

/* The directory (@p leaf NULL) or a file in it; 0 when there is no cache dir. */
static int lock_path(char *buf, size_t size, const char *leaf) {
    const char *cache = platform_cache_dir();
    if (!cache) return 0;
    snprintf(buf, size, "%s/email-cli%s%s", cache, leaf ? "/" : "", leaf ? leaf : "");
    return 1;
}

int sync_lock_holder(void) {
    char path[2048];
    if (!lock_path(path, sizeof(path), "sync.pid")) return 0;
    RAII_FILE FILE *f = fopen(path, "r");
    if (!f) return 0;
    int pid = 0;
    if (fscanf(f, "%d", &pid) != 1) pid = 0;
    return sync_lock_verdict(pid, (int)platform_getpid(), platform_pid_is_program);
}

int sync_lock_take(void) {
    int holder = sync_lock_holder();
    if (holder) return holder;
    char dir[2048], path[2048];
    if (!lock_path(dir, sizeof(dir), NULL) || !lock_path(path, sizeof(path), "sync.pid"))
        return 0;
    RAII_FILE FILE *f = fs_mkdir_p(dir, 0700) == 0 ? fopen(path, "w") : NULL;
    if (f) fprintf(f, "%d\n", (int)platform_getpid());
    if (!f || fs_close_written(&f) != 0)   /* errno of the open or of the write */
        fprintf(stderr, "Warning: cannot write the sync lock %s: %s\n", path, strerror(errno));
    return 0;
}

void sync_lock_release(void) {
    char path[2048];
    if (lock_path(path, sizeof(path), "sync.pid") && unlink(path) != 0 && errno != ENOENT)
        fprintf(stderr, "Warning: cannot remove the sync lock %s: %s\n", path, strerror(errno));
}
