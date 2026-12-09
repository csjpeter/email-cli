/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-09 */
/* Edits of a crontab text. */
#include "cron_table.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Whether @p word stands within the first @p len bytes of @p line. */
static int line_holds(const char *line, size_t len, const char *word) {
    return memmem(line, len, word, strlen(word)) != NULL;
}

static int is_sync_line(const char *line, size_t len) {
    return line_holds(line, len, "email-sync") ||
           (line_holds(line, len, "email-cli") && line_holds(line, len, " sync"));
}

/* The lines of @p text that are (@p sync 1) or are not (0) sync entries. */
static char *select_lines(const char *text, int sync) {
    char *out = malloc(strlen(text) + 2);
    if (!out) return NULL;
    size_t n = 0;
    for (const char *p = text; *p; ) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (is_sync_line(p, len) == sync) {
            memcpy(out + n, p, len);
            n += len;
            out[n++] = '\n';
        }
        p += len + (nl ? 1 : 0);
    }
    out[n] = '\0';
    return out;
}

char *cron_sync_lines(const char *text) {
    return select_lines(text, 1);
}

char *cron_remove_sync_lines(const char *text) {
    return select_lines(text, 0);
}

int cron_has_sync_line(const char *text) {
    for (const char *p = text; *p; ) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (is_sync_line(p, len)) return 1;
        p += len + (nl ? 1 : 0);
    }
    return 0;
}

char *cron_add_line(const char *text, const char *line) {
    size_t n = strlen(text);
    char *out = NULL;
    if (asprintf(&out, "%s%s%s\n", text, n && text[n - 1] != '\n' ? "\n" : "", line) < 0)
        return NULL;
    return out;
}

int cron_read_means_empty(int status, const char *err) {
    return status == 1 && strstr(err, "no crontab for") != NULL;
}
