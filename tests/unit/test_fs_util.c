/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-24 */
/* Unit tests of the file system helpers. */
#include "test_helpers.h"
#include "fs_util.h"
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

static void test_fs_basics(void) {
    // 1. Test Home Dir with HOME set
    const char *home = fs_get_home_dir();
    ASSERT(home != NULL, "Home directory should not be NULL");

    // 2. Test fs_get_home_dir fallback via getpwuid when HOME is unset
    char *saved_home = getenv("HOME");
    unsetenv("HOME");
    home = fs_get_home_dir();
    ASSERT(home != NULL, "fs_get_home_dir should fall back to getpwuid");
    if (saved_home) setenv("HOME", saved_home, 1);

    // 3. Test Mkdir P (nested)
    char test_dir[256];
    snprintf(test_dir, sizeof(test_dir), "%s/fs-util-test/a/b/c", test_scratch_dir());
    int res = fs_mkdir_p(test_dir, 0700);
    ASSERT(res == 0, "fs_mkdir_p should return 0");

    struct stat st;
    ASSERT(stat(test_dir, &st) == 0, "Directory should exist");
    ASSERT((st.st_mode & 0777) == 0700, "Directory should have 0700 permissions");

    // 4. Test Mkdir P with trailing slash
    char test_dir_slash[256];
    snprintf(test_dir_slash, sizeof(test_dir_slash),
             "%s/fs-util-test/a/b/c/", test_scratch_dir());
    res = fs_mkdir_p(test_dir_slash, 0700);
    ASSERT(res == 0, "fs_mkdir_p should handle trailing slash");

    // 5. Test fs_mkdir_p on already-existing directory (idempotent)
    res = fs_mkdir_p(test_dir, 0700);
    ASSERT(res == 0, "fs_mkdir_p should succeed on existing directory");

    // 6. Test fs_ensure_permissions
    res = fs_ensure_permissions(test_dir, 0755);
    ASSERT(res == 0, "fs_ensure_permissions should succeed");
    ASSERT(stat(test_dir, &st) == 0, "Directory should still exist");
    ASSERT((st.st_mode & 0777) == 0755, "Directory should have 0755 permissions");

    // 7. Test fs_mkdir_p with "/" — strips trailing slash → empty tmp → return 0 (line 49)
    res = fs_mkdir_p("/", 0700);
    ASSERT(res == 0, "fs_mkdir_p(\"/\") should return 0");

}

/* The end of a write is checked (EMAIL-343): a full disk is an error. */
static void test_fs_close_written(void) {
    char path[512];
    snprintf(path, sizeof(path), "%s/fs-util-test/commit.txt", test_scratch_dir());
    FILE *fp = fopen(path, "w");
    ASSERT(fp && fputs("old\n", fp) >= 0 && fs_close_written(&fp) == 0 && fp == NULL,
           "fs_close_written: a good write ends with 0 and NULL");
    FILE *full = fopen("/dev/full", "w");
    ASSERT(full && fputs("lost\n", full) >= 0, "fs_close_written: /dev/full opens");
    errno = 0;
    ASSERT(fs_close_written(&full) == -1 && errno == ENOSPC && full == NULL,
           "fs_close_written: a full disk gives -1 with ENOSPC");
    FILE *none = NULL;
    ASSERT(fs_close_written(&none) == -1 && errno == EBADF, "fs_close_written: no stream");
}

/* fs_commit puts the new content in place, or keeps the old one (EMAIL-343). */
static void test_fs_commit(void) {
    char path[512], tmp[512];
    snprintf(path, sizeof(path), "%s/fs-util-test/commit.txt", test_scratch_dir());
    snprintf(tmp, sizeof(tmp), "%s/fs-util-test/commit.txt.tmp", test_scratch_dir());
    FILE *fp = fopen(tmp, "w");
    ASSERT(fp && fputs("new\n", fp) >= 0 && fs_commit(&fp, tmp, path) == 0,
           "fs_commit: a good write is renamed into place");
    char got[32] = "";
    FILE *rd = fopen(path, "r");
    if (rd) { if (!fgets(got, sizeof(got), rd)) got[0] = '\0'; fclose(rd); }
    ASSERT(strcmp(got, "new\n") == 0, "fs_commit: the new content is read back");
    ASSERT(access(tmp, F_OK) != 0, "fs_commit: no temporary file is left");
    ASSERT(symlink("/dev/full", tmp) == 0, "fs_commit: the temporary file points at /dev/full");
    fp = fopen(tmp, "w");
    ASSERT(fp && fputs("lost\n", fp) >= 0, "fs_commit: the full file opens");
    errno = 0;
    ASSERT(fs_commit(&fp, tmp, path) == -1 && errno == ENOSPC,
           "fs_commit: a full disk gives -1 with ENOSPC");
    rd = fopen(path, "r");
    got[0] = '\0';
    if (rd) { if (!fgets(got, sizeof(got), rd)) got[0] = '\0'; fclose(rd); }
    ASSERT(strcmp(got, "new\n") == 0, "fs_commit: the old content stays after a failure");
    struct stat lst;
    ASSERT(lstat(tmp, &lst) != 0, "fs_commit: the failed temporary file is removed");
}

void test_fs_util(void) {
    test_fs_basics();
    test_fs_close_written();
    test_fs_commit();
}
