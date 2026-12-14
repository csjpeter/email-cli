/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-11-30 */
/* The log of email-tui: the notices that the header does not show (EMAIL-325). */
#include "platform/clock.h"
#include "platform/endpoints.h"
#include "notice_log.h"
#include "status_line.h"
#include "tui_frame.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NoticeEntry g_entries[NOTICE_LOG_MAX];
static int g_first;          /* index of the oldest entry */
static int g_count;
static int g_new_warnings;
static int g_errors;

NoticeLevel notice_level_of(const char *text) {
    if (!text || !*text) return NOTICE_INFO;
    if (strstr(text, "Warning") || strstr(text, "warning") || strstr(text, "queued"))
        return NOTICE_WARNING;
    if (status_line_notice_is_error(text)) return NOTICE_ERROR;
    return NOTICE_INFO;
}

const char *notice_level_name(NoticeLevel level) {
    switch (level) {
    case NOTICE_WARNING: return "warning";
    case NOTICE_ERROR:   return "error";
    default:             return "info";
    }
}

void notice_log_add(NoticeLevel level, const char *text) {
    if (!text) return;
    while (*text == ' ') text++;
    if (!*text) return;
    int slot;
    if (g_count < NOTICE_LOG_MAX) {
        slot = (g_first + g_count) % NOTICE_LOG_MAX;
        g_count++;
    } else {
        slot = g_first;                          /* drop the oldest */
        g_first = (g_first + 1) % NOTICE_LOG_MAX;
    }
    NoticeEntry *e = &g_entries[slot];
    e->time = clock_now();
    e->level = level;
    size_t n = 0;
    while (text[n] && text[n] != '\n' && n + 1 < sizeof(e->text)) n++;
    /* never cut a character in two */
    while (n > 0 && n < strlen(text) && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
    memcpy(e->text, text, n);
    e->text[n] = '\0';
    if (level == NOTICE_WARNING) g_new_warnings++;
    if (level == NOTICE_ERROR) g_errors++;
    /* The log on a file, when asked for (for scripts and the tests). */
    PlatformEndpoints env;
    platform_endpoints(&env);
    if (env.notice_log) {
        FILE *f = fopen(env.notice_log, "a");
        if (f) {
            fprintf(f, "%s\t%s\n", notice_level_name(level), e->text);
            fclose(f);
        }
    }
}

int notice_log_count(void) { return g_count; }

const NoticeEntry *notice_log_entry(int i) {
    if (i < 0 || i >= g_count) return NULL;
    return &g_entries[(g_first + i) % NOTICE_LOG_MAX];
}

int notice_log_new_warnings(void) { return g_new_warnings; }
int notice_log_errors(void) { return g_errors; }
void notice_log_acknowledge(void) { g_new_warnings = 0; }

void notice_log_reset(void) {
    g_first = g_count = g_new_warnings = g_errors = 0;
}

int notice_log_hint_label(char *out, size_t outsz) {
    if (!out || outsz == 0) return 0;
    int n = snprintf(out, outsz, "log");
    if (g_new_warnings > 0 && n >= 0 && (size_t)n < outsz)
        n += snprintf(out + n, outsz - (size_t)n, " %d", g_new_warnings);
    if (g_errors > 0 && n >= 0 && (size_t)n < outsz)
        n += snprintf(out + n, outsz - (size_t)n, " %d", g_errors);
    if (n < 0) { out[0] = '\0'; return 0; }
    return (size_t)n < outsz ? n : (int)outsz - 1;
}

char *notice_log_text(void) {
    if (g_count == 0) return strdup("No entries.\n");
    size_t cap = (size_t)g_count * (sizeof(g_entries[0].text) + 32) + 1;
    char *out = malloc(cap);
    if (!out) return NULL;
    size_t o = 0;
    for (int i = g_count - 1; i >= 0; i--) {
        const NoticeEntry *e = notice_log_entry(i);
        struct tm tm;
        localtime_r(&e->time, &tm);
        int w = snprintf(out + o, cap - o, "%02d:%02d:%02d  %-7s  %s\n",
                         tm.tm_hour, tm.tm_min, tm.tm_sec,
                         notice_level_name(e->level), e->text);
        if (w < 0 || (size_t)w >= cap - o) break;
        o += (size_t)w;
    }
    out[o] = '\0';
    return out;
}

void notice_log_view_run(void) {
    notice_log_acknowledge();
    char *text = notice_log_text();
    tui_frame_run_textview(" Log", text ? text : "Out of memory.\n", NULL, NULL);
    free(text);
}
