/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-10-15 */
/* The one bottom line of the full-screen views: libtuikit's tui_statusline. */
#include "status_line.h"
#include "notice_log.h"
#include "platform/terminal.h"

#include <stdio.h>
#include <string.h>

static void setup(tui_statusline *sl, const tui_statusline_hint *hints, int nhints,
                  const char *help_key, int cur, int total, const char *message) {
    tui_statusline_init(sl);
    if (nhints > STATUS_LINE_MAX_HINTS) nhints = STATUS_LINE_MAX_HINTS;
    tui_statusline_set_hints(sl, hints, nhints);
    if (help_key) tui_statusline_set_help(sl, help_key, "help");
    else          tui_statusline_set_help(sl, NULL, NULL);
    tui_statusline_set_position_index(sl, cur, total);
    /* A message never replaces the hints (policies/tui-interface-model.md,
     * EMAIL-285): it goes to the header's notice area.  A line with no hints
     * at all is a prompt or a progress line and shows the text itself. */
    if (message && *message && nhints <= 0)
        tui_statusline_set_message(sl, message, TUI_STYLE_DEFAULT);
}

int status_line_format(int tcols, const tui_statusline_hint *hints, int nhints,
                       const char *help_key, int cur, int total,
                       const char *message, char *out, size_t outsz) {
    if (message && *message && nhints <= 0) {
        /* A prompt or a progress line: libtuikit 1.x shows hints and the
         * position only, so the text is laid out here, one blank before it,
         * cut at a character boundary to the width. */
        size_t o = 0;
        int col = 0;
        if (outsz < 2) return -1;
        out[o++] = ' '; col++;
        for (const unsigned char *q = (const unsigned char *)message; *q; q++) {
            if ((*q & 0xC0) != 0x80) {
                if (col >= tcols) break;
                col++;
            }
            if (o + 1 >= outsz) break;
            out[o++] = (char)*q;
        }
        out[o] = '\0';
        return (int)o;
    }
    tui_statusline sl;
    setup(&sl, hints, nhints, help_key, cur, total, message);
    int n = tui_statusline_format(&sl, tcols, out, outsz);
    tui_statusline_free(&sl);
    return n;
}

int status_line_notice_is_error(const char *text) {
    static const char *const words[] = { "rror", "ailed", "annot", "Could not",
                                         "No connection", "refused", "Not a valid", "nvalid", "\xE2\x9C\x97" };
    if (!text) return 0;
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
        if (strstr(text, words[i])) return 1;
    return 0;
}

int status_line_notice_format(int tcols, const char *message, char *out, size_t outsz) {
    if (!out || outsz == 0) return -1;
    out[0] = '\0';
    if (!message) return 0;
    while (*message == ' ') message++;
    int max = tcols * 3 / 4;
    if (max < 1) return 0;
    size_t len = 0;
    int cols = 0;
    const unsigned char *p = (const unsigned char *)message;
    while (*p && *p != '\n' && cols < max) {
        size_t cl = 1;
        while ((p[cl] & 0xC0) == 0x80) cl++;
        if (len + cl >= outsz) break;
        memcpy(out + len, p, cl);
        len += cl; p += cl; cols++;
    }
    out[len] = '\0';
    return cols;
}

static int g_header_width;
static int g_notice_row = 2;

void status_line_set_header_width(int cols) { g_header_width = cols; }
void status_line_set_notice_row(int row) { g_notice_row = row; }

/* The last notice recorded in the log: a view redraws its notice on every
 * frame until the next key, and the log holds it once (EMAIL-325). */
static char g_last_notice[256];

void status_line_notice_forget(void) { g_last_notice[0] = '\0'; }

int status_line_notice_record(const char *message) {
    char text[sizeof(g_last_notice)];
    while (message && *message == ' ') message++;
    if (!message || !*message) { status_line_notice_forget(); return -1; }
    size_t n = 0;
    while (message[n] && message[n] != '\n' && n + 1 < sizeof(text)) n++;
    memcpy(text, message, n);
    text[n] = '\0';
    NoticeLevel level = notice_level_of(text);
    if (strcmp(text, g_last_notice) != 0) {
        notice_log_add(level, text);
        memcpy(g_last_notice, text, n + 1);
    }
    return (int)level;
}

void status_line_notice_draw(int tcols, const char *message) {
    /* Only a severe error is drawn in the header; an info and a warning go
     * to the log of the program, counted on the L hint (EMAIL-325). */
    if (status_line_notice_record(message) != NOTICE_ERROR) return;
    char text[512];
    int w = status_line_notice_format(tcols, message, text, sizeof(text));
    if (w <= 0) return;
    int col = tcols - w;                        /* right aligned */
    int row = 1;
    if (g_header_width > 0 && col < g_header_width + 2) {
        /* No room beside the header text: the free row under it, so that
         * neither the notice nor the header's counts are lost. */
        row = g_notice_row;
        col = 2;
        fprintf(stderr, "\033[%d;1H\033[0m\033[K", row);
        fprintf(stderr, "\033[1;91m\033[%d;%dH%s\033[0m", row, col + 1, text);
    } else {
        /* Coloured letters on the header's own blue band, never a filled box. */
        fprintf(stderr, "\033[1;91;44m\033[%d;%dH%s\033[0m", row, col + 1, text);
    }
    fflush(stderr);
}

/* The label of the L hint; refreshed by status_line_draw() after it recorded
 * the frame's notice, so that the counts drawn are the counts of now. */
static char g_log_label[48] = "log";

int status_line_log_hint(tui_statusline_hint *h, int nh, int priority) {
    if (!h || nh < 0 || nh >= STATUS_LINE_MAX_HINTS) return nh;
    notice_log_hint_label(g_log_label, sizeof(g_log_label));
    h[nh].key = "L";
    h[nh].label = g_log_label;
    h[nh].priority = priority;
    return nh + 1;
}

int status_line_log_counts(const char *line, int warnings, int errors,
                           int *wcol, int *wlen, int *ecol, int *elen) {
    *wcol = *wlen = *ecol = *elen = -1;
    if (!line || (warnings <= 0 && errors <= 0)) return 0;
    char hint[64];
    int hn = snprintf(hint, sizeof(hint), "L log");
    if (warnings > 0) hn += snprintf(hint + hn, sizeof(hint) - (size_t)hn, " %d", warnings);
    if (errors > 0) snprintf(hint + hn, sizeof(hint) - (size_t)hn, " %d", errors);
    const char *at = NULL;
    for (const char *p = strstr(line, hint); p; p = strstr(p + 1, hint)) {
        char after = p[strlen(hint)];
        if ((p == line || p[-1] == ' ') && (after == '\0' || after == ' ')) { at = p; break; }
    }
    if (!at) return 0;
    int col = 0;
    for (const unsigned char *q = (const unsigned char *)line; q < (const unsigned char *)at; q++)
        if ((*q & 0xC0) != 0x80) col++;
    col += 5;                                   /* "L log" */
    char num[16];
    if (warnings > 0) {
        int n = snprintf(num, sizeof(num), "%d", warnings);
        *wcol = col + 1; *wlen = n;
        col += 1 + n;
    }
    if (errors > 0) {
        int n = snprintf(num, sizeof(num), "%d", errors);
        *ecol = col + 1; *elen = n;
    }
    return 1;
}

void status_line_draw(int trows, int tcols,
                      const tui_statusline_hint *hints, int nhints,
                      const char *help_key, int cur, int total,
                      const char *message) {
    if (trows < 1 || tcols < 1) return;
    if (message && *message && nhints > 0) status_line_notice_draw(tcols, message);
    /* A frame without the notice, or a prompt in its place (no hints): the
     * same text shown after it is a new notice, recorded again. */
    else status_line_notice_forget();
    notice_log_hint_label(g_log_label, sizeof(g_log_label));
    g_header_width = 0;                 /* valid for one frame only */
    g_notice_row = 2;
    char text[1024];
    if (status_line_format(tcols, hints, nhints, help_key, cur, total,
                           message, text, sizeof(text)) < 0)
        text[sizeof(text) - 1] = '\0';
    /* The text is laid out for tcols columns; pad the rest of the row. */
    int used = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++)
        if ((*p & 0xC0) != 0x80) used++;      /* one column per character */
    fprintf(stderr, "\033[%d;1H\033[0m\033[7m%s", trows, text);
    for (int i = used; i < tcols; i++) fputc(' ', stderr);
    fputs("\033[0m", stderr);
    /* The counts of the L hint: the new warnings in orange, the errors in
     * red, as bold letters on the bar (reverse video: the colour is set as
     * the background, which the bar shows as the letters, EMAIL-325). */
    int wcol, wlen, ecol, elen;
    if (status_line_log_counts(text, notice_log_new_warnings(), notice_log_errors(),
                               &wcol, &wlen, &ecol, &elen)) {
        if (wcol >= 0 && wcol + wlen <= tcols)
            fprintf(stderr, "\033[%d;%dH\033[0;1;7;48;5;208m%d\033[0m", trows, wcol + 1,
                    notice_log_new_warnings());
        if (ecol >= 0 && ecol + elen <= tcols)
            fprintf(stderr, "\033[%d;%dH\033[0;1;7;101m%d\033[0m", trows, ecol + 1,
                    notice_log_errors());
    }
    fflush(stderr);
}
