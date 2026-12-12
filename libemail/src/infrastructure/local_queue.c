/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-12 */
/* The queues of the local store: the changes waiting for the server (EMAIL-343). */
#include "local_store.h"
#include "local_store_io.h"
#include "fs_util.h"
#include "raii.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The pending flag, label, move, APPEND and fetch queues of the account that
 * local_store_init() selected (moved out of local_store.c).  Every write is
 * checked to its end; a queue is rewritten whole or not at all.
 */

/* ── Pending flag changes ─────────────────────────────────────────────── */

static char *pending_flag_path(const char *folder) {
    if (!local_store_base()[0]) return NULL;
    char *path = NULL;
    if (asprintf(&path, "%s/pending_flags/%s.tsv", local_store_base(), folder) == -1)
        return NULL;
    return path;
}

int local_pending_flag_add(const char *folder, const char *uid,
                            const char *flag_name, int add) {
    RAII_STRING char *path = pending_flag_path(folder);
    if (!path) return -1;

    /* Ensure parent directory exists (folder path may have slashes) */
    char *dir_end = strrchr(path, '/');
    if (dir_end) {
        char saved = *dir_end;
        *dir_end = '\0';
        fs_mkdir_p(path, 0700);
        *dir_end = saved;
    }

    RAII_FILE FILE *fp = store_append_open(path);
    if (!fp) return -1;
    fprintf(fp, "%s\t%s\t%d\n", uid, flag_name, add);
    return store_write_end(&fp, path);
}

PendingFlag *local_pending_flag_load(const char *folder, int *count_out) {
    *count_out = 0;
    RAII_STRING char *path = pending_flag_path(folder);
    if (!path) return NULL;

    RAII_FILE FILE *fp = fopen(path, "r");
    if (!fp) return NULL;

    int cap = 16, count = 0;
    PendingFlag *arr = malloc((size_t)cap * sizeof(PendingFlag));
    if (!arr) return NULL;

    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        int add_val;
        char uid_str[17], flag[64];
        if (sscanf(line, "%16[^\t]\t%63[^\t]\t%d", uid_str, flag, &add_val) != 3)
            continue;
        if (count == cap) {
            cap *= 2;
            PendingFlag *tmp = realloc(arr, (size_t)cap * sizeof(PendingFlag));
            if (!tmp) break;
            arr = tmp;
        }
        snprintf(arr[count].uid, sizeof(arr[count].uid), "%s", uid_str);
        arr[count].add = add_val;
        strncpy(arr[count].flag_name, flag, sizeof(arr[count].flag_name) - 1);
        arr[count].flag_name[sizeof(arr[count].flag_name) - 1] = '\0';
        count++;
    }
    *count_out = count;
    return arr;
}

void local_pending_flag_clear(const char *folder) {
    RAII_STRING char *path = pending_flag_path(folder);
    if (path) remove(path);
}

/* ── Pending Gmail label changes ──────────────────────────────────────── */

static char *pending_label_path(void) {
    if (!local_store_base()[0]) return NULL;
    char *path = NULL;
    if (asprintf(&path, "%s/pending_labels.tsv", local_store_base()) == -1)
        return NULL;
    return path;
}

int local_pending_label_add(const char *uid, const char *label, int add) {
    if (!uid || !label || !label[0] || strpbrk(label, "\t\n")) return -1;
    RAII_STRING char *path = pending_label_path();
    if (!path) return -1;
    fs_mkdir_p(local_store_base(), 0700);
    RAII_FILE FILE *fp = store_append_open(path);
    if (!fp) return -1;
    fprintf(fp, "%s\t%s\t%d\n", uid, label, add ? 1 : 0);
    return store_write_end(&fp, path);
}

PendingLabel *local_pending_label_load(int *count_out) {
    *count_out = 0;
    RAII_STRING char *path = pending_label_path();
    if (!path) return NULL;
    RAII_FILE FILE *fp = fopen(path, "r");
    if (!fp) return NULL;

    int cap = 16, count = 0;
    PendingLabel *arr = malloc((size_t)cap * sizeof(PendingLabel));
    if (!arr) return NULL;

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        int add_val;
        char uid_str[17], label[256];
        if (sscanf(line, "%16[^\t]\t%255[^\t]\t%d", uid_str, label, &add_val) != 3)
            continue;
        if (count == cap) {
            cap *= 2;
            PendingLabel *tmp = realloc(arr, (size_t)cap * sizeof(PendingLabel));
            if (!tmp) break;
            arr = tmp;
        }
        snprintf(arr[count].uid, sizeof(arr[count].uid), "%s", uid_str);
        snprintf(arr[count].label, sizeof(arr[count].label), "%s", label);
        arr[count].add = add_val;
        count++;
    }
    *count_out = count;
    return arr;
}

void local_pending_label_clear(void) {
    RAII_STRING char *path = pending_label_path();
    if (path) remove(path);
}

/* ── Pending folder moves ─────────────────────────────────────────────── */

static char *pending_move_path(const char *folder) {
    if (!local_store_base()[0]) return NULL;
    char *path = NULL;
    if (asprintf(&path, "%s/pending_moves/%s.tsv", local_store_base(), folder) == -1)
        return NULL;
    return path;
}

int local_pending_move_add(const char *folder, const char *uid,
                            const char *target_folder) {
    RAII_STRING char *path = pending_move_path(folder);
    if (!path) return -1;
    char *dir_end = strrchr(path, '/');
    if (dir_end) {
        char saved = *dir_end; *dir_end = '\0';
        fs_mkdir_p(path, 0700);
        *dir_end = saved;
    }
    RAII_FILE FILE *fp = store_append_open(path);
    if (!fp) return -1;
    fprintf(fp, "%s\t%s\n", uid, target_folder);
    return store_write_end(&fp, path);
}

PendingMove *local_pending_move_load(const char *folder, int *count_out) {
    *count_out = 0;
    RAII_STRING char *path = pending_move_path(folder);
    if (!path) return NULL;
    RAII_FILE FILE *fp = fopen(path, "r");
    if (!fp) return NULL;
    int cap = 16, count = 0;
    PendingMove *arr = malloc((size_t)cap * sizeof(PendingMove));
    if (!arr) return NULL;
    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        char uid_str[17], tgt[256];
        if (sscanf(line, "%16[^\t]\t%255[^\n]", uid_str, tgt) != 2)
            continue;
        if (count == cap) {
            cap *= 2;
            PendingMove *tmp = realloc(arr, (size_t)cap * sizeof(PendingMove));
            if (!tmp) break;
            arr = tmp;
        }
        snprintf(arr[count].uid, sizeof(arr[count].uid), "%s", uid_str);
        snprintf(arr[count].target_folder, sizeof(arr[count].target_folder), "%s", tgt);
        count++;
    }
    *count_out = count;
    return arr;
}

void local_pending_move_clear(const char *folder) {
    RAII_STRING char *path = pending_move_path(folder);
    if (path) remove(path);
}

int local_pending_move_save(const char *folder, const PendingMove *entries, int count) {
    RAII_STRING char *path = pending_move_path(folder);
    if (!path) return -1;
    if (count <= 0) return store_remove(path);
    RAII_STRING char *tmp = NULL;
    RAII_FILE FILE *fp = store_replace_open(path, &tmp);
    if (!fp) return -1;
    for (int i = 0; i < count; i++)
        fprintf(fp, "%s\t%s\n", entries[i].uid, entries[i].target_folder);
    return store_replace_commit(&fp, tmp, path);
}

int local_pending_flag_save(const char *folder, const PendingFlag *entries, int count) {
    RAII_STRING char *path = pending_flag_path(folder);
    if (!path) return -1;
    if (count <= 0) return store_remove(path);
    RAII_STRING char *tmp = NULL;
    RAII_FILE FILE *fp = store_replace_open(path, &tmp);
    if (!fp) return -1;
    for (int i = 0; i < count; i++)
        fprintf(fp, "%s\t%s\t%d\n", entries[i].uid, entries[i].flag_name, entries[i].add);
    return store_replace_commit(&fp, tmp, path);
}

int local_pending_label_save(const PendingLabel *entries, int count) {
    RAII_STRING char *path = pending_label_path();
    if (!path) return -1;
    if (count <= 0) return store_remove(path);
    RAII_STRING char *tmp = NULL;
    RAII_FILE FILE *fp = store_replace_open(path, &tmp);
    if (!fp) return -1;
    for (int i = 0; i < count; i++)
        fprintf(fp, "%s\t%s\t%d\n", entries[i].uid, entries[i].label, entries[i].add ? 1 : 0);
    return store_replace_commit(&fp, tmp, path);
}


/* ── Pending APPEND queue ────────────────────────────────────────────── */

static char *pending_append_path(void) {
    if (!local_store_base()[0]) return NULL;
    char *path = NULL;
    if (asprintf(&path, "%s/pending_appends.tsv", local_store_base()) == -1)
        return NULL;
    return path;
}

int local_pending_append_add(const char *folder, const char *uid) {
    RAII_STRING char *path = pending_append_path();
    if (!path) return -1;
    RAII_FILE FILE *fp = store_append_open(path);
    if (!fp) return -1;
    fprintf(fp, "%s\t%s\n", folder, uid);
    return store_write_end(&fp, path);
}

PendingAppend *local_pending_append_load(int *count_out) {
    *count_out = 0;
    RAII_STRING char *path = pending_append_path();
    if (!path) return NULL;
    RAII_FILE FILE *fp = fopen(path, "r");
    if (!fp) return NULL;

    int cap = 8, count = 0;
    PendingAppend *arr = malloc((size_t)cap * sizeof(PendingAppend));
    if (!arr) return NULL;

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        char *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = '\0';
        char *nl = strchr(tab + 1, '\n'); if (nl) *nl = '\0';
        if (count == cap) {
            cap *= 2;
            PendingAppend *tmp = realloc(arr, (size_t)cap * sizeof(PendingAppend));
            if (!tmp) break;
            arr = tmp;
        }
        strncpy(arr[count].folder, line,    sizeof(arr[count].folder) - 1);
        arr[count].folder[sizeof(arr[count].folder) - 1] = '\0';
        strncpy(arr[count].uid,    tab + 1, sizeof(arr[count].uid) - 1);
        arr[count].uid[sizeof(arr[count].uid) - 1] = '\0';
        count++;
    }
    *count_out = count;
    return arr;
}

int local_pending_append_remove(const char *folder, const char *uid) {
    RAII_STRING char *path = pending_append_path();
    if (!path) return -1;

    /* Copy every line except the matching one to a sibling temp file, then
     * rename it over the original.  Streaming keeps the queue length
     * unbounded and the rename makes the update atomic — an earlier version
     * buffered the whole file in a 2 MB stack array and silently dropped
     * everything past 4096 entries. */
    RAII_FILE FILE *rfp = fopen(path, "r");
    if (!rfp) return 0;     /* no queue: nothing to remove */

    RAII_STRING char *tmp_path = NULL;
    RAII_FILE FILE *wfp = store_replace_open(path, &tmp_path);
    if (!wfp) return -1;

    char line[512];
    while (fgets(line, sizeof(line), rfp)) {
        char tmp[512];
        snprintf(tmp, sizeof(tmp), "%s", line);
        char *tab = strchr(tmp, '\t');
        if (tab) {
            *tab = '\0';
            char *nl = strchr(tab + 1, '\n');
            if (nl) *nl = '\0';
            if (strcmp(tmp, folder) == 0 && strcmp(tab + 1, uid) == 0)
                continue;   /* this is the entry being removed */
        }
        fputs(line, wfp);
    }

    /* The old queue stays whole unless the new one is written whole: on a
     * full disk a short file must not replace it (EMAIL-343). */
    return store_replace_commit(&wfp, tmp_path, path);
}

/* ── Pending Gmail fetch queue ───────────────────────────────────────── */

static char *pending_fetch_path(void) {
    if (!local_store_base()[0]) return NULL;
    char *path = NULL;
    if (asprintf(&path, "%s/pending_fetch.tsv", local_store_base()) == -1)
        return NULL;
    return path;
}

int local_pending_fetch_add(const char *uid) {
    RAII_STRING char *path = pending_fetch_path();
    if (!path || !uid) return -1;
    RAII_FILE FILE *fp = store_append_open(path);
    if (!fp) return -1;
    fprintf(fp, "%s\n", uid);
    return store_write_end(&fp, path);
}

char (*local_pending_fetch_load(int *count_out))[17] {
    *count_out = 0;
    RAII_STRING char *path = pending_fetch_path();
    if (!path) return NULL;
    RAII_FILE FILE *fp = fopen(path, "r");
    if (!fp) return NULL;

    int cap = 64, count = 0;
    char (*arr)[17] = malloc((size_t)cap * sizeof(char[17]));
    if (!arr) return NULL;

    char line[32];
    while (fgets(line, sizeof(line), fp)) {
        char *nl = strchr(line, '\n'); if (nl) *nl = '\0';
        char *cr = strchr(line, '\r'); if (cr) *cr = '\0';
        if (line[0] == '\0') continue;
        if (count == cap) {
            cap *= 2;
            char (*tmp)[17] = realloc(arr, (size_t)cap * sizeof(char[17]));
            if (!tmp) break;
            arr = tmp;
        }
        memcpy(arr[count], line, 16);
        arr[count][16] = '\0';
        count++;
    }
    *count_out = count;
    return arr;
}

void local_pending_fetch_remove(const char *uid) {
    RAII_STRING char *path = pending_fetch_path();
    if (!path || !uid) return;

    FILE *rfp = fopen(path, "r");
    if (!rfp) return;

    /* Read all lines, skip the matching UID */
    int cap = 64, count = 0;
    char (*lines)[32] = malloc((size_t)cap * sizeof(char[32]));
    if (!lines) { fclose(rfp); return; }

    char line[32];
    while (fgets(line, sizeof(line), rfp)) {
        char tmp[32];
        strncpy(tmp, line, 31); tmp[31] = '\0';
        char *nl = strchr(tmp, '\n'); if (nl) *nl = '\0';
        char *cr = strchr(tmp, '\r'); if (cr) *cr = '\0';
        if (strcmp(tmp, uid) == 0) continue;
        if (count == cap) {
            cap *= 2;
            char (*newlines)[32] = realloc(lines, (size_t)cap * sizeof(char[32]));
            if (!newlines) break;
            lines = newlines;
        }
        memcpy(lines[count++], line, 31);
        lines[count - 1][31] = '\0';
    }
    fclose(rfp);

    RAII_STRING char *tmp = NULL;
    RAII_FILE FILE *wfp = store_replace_open(path, &tmp);
    if (wfp) {
        for (int i = 0; i < count; i++)
            fputs(lines[i], wfp);
        (void)store_replace_commit(&wfp, tmp, path);   /* reported by the helper */
    }
    free(lines);
}

int local_pending_fetch_count(void) {
    RAII_STRING char *path = pending_fetch_path();
    if (!path) return 0;
    RAII_FILE FILE *fp = fopen(path, "r");
    if (!fp) return 0;
    int count = 0;
    char line[32];
    while (fgets(line, sizeof(line), fp)) {
        if (line[0] != '\n' && line[0] != '\r' && line[0] != '\0')
            count++;
    }
    return count;
}

void local_pending_fetch_clear(void) {
    RAII_STRING char *path = pending_fetch_path();
    if (path) remove(path);
}

