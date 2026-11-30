/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-11-30 */
/* Unit tests of the program's log of notices and of the L hint (EMAIL-325). */
#include "test_helpers.h"
#include "notice_log.h"
#include "status_line.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void test_notice_log(void) {
    /* the level of a notice */
    ASSERT(notice_level_of("Could not delete INBOX.x") == NOTICE_ERROR, "level: a failure is an error");
    ASSERT(notice_level_of("Login failed") == NOTICE_ERROR, "level: failed is an error");
    ASSERT(notice_level_of("Warning: could not save to Sent folder.") == NOTICE_WARNING,
           "level: a Warning is a warning, even when it says could not");
    ASSERT(notice_level_of("Change queued for the next sync") == NOTICE_WARNING,
           "level: a queued change is a warning");
    ASSERT(notice_level_of("Folder x created") == NOTICE_INFO, "level: a result is an info");
    ASSERT(notice_level_of(NULL) == NOTICE_INFO, "level: none is an info");
    ASSERT(strcmp(notice_level_name(NOTICE_WARNING), "warning") == 0, "level: the name");

    /* the log and its counts */
    notice_log_reset();
    char label[48];
    notice_log_hint_label(label, sizeof label);
    ASSERT(strcmp(label, "log") == 0, "label: no count is shown at zero");
    notice_log_add(NOTICE_INFO, "  Starred");
    notice_log_add(NOTICE_WARNING, "Warning: one");
    notice_log_add(NOTICE_WARNING, "Warning: two");
    notice_log_add(NOTICE_ERROR, "Could not move");
    ASSERT(notice_log_count() == 4, "log: four entries");
    ASSERT(strcmp(notice_log_entry(0)->text, "Starred") == 0, "log: leading blanks dropped");
    ASSERT(notice_log_entry(4) == NULL, "log: out of range is NULL");
    ASSERT(notice_log_new_warnings() == 2 && notice_log_errors() == 1, "log: the counts");
    notice_log_hint_label(label, sizeof label);
    ASSERT(strcmp(label, "log 2 1") == 0, "label: warnings then errors");
    char *text = notice_log_text();
    ASSERT(text && strstr(text, "error    Could not move") && strstr(text, "info     Starred"),
           "text: one line per entry with its level");
    ASSERT(text && strstr(text, "Could not move") < strstr(text, "Starred"), "text: newest first");
    free(text);
    notice_log_acknowledge();
    ASSERT(notice_log_new_warnings() == 0 && notice_log_errors() == 1,
           "acknowledge: the warnings go to zero, the errors stay");
    notice_log_hint_label(label, sizeof label);
    ASSERT(strcmp(label, "log 1") == 0, "label: only the errors");

    /* the oldest entries are dropped, the counts kept */
    notice_log_reset();
    for (int i = 0; i < NOTICE_LOG_MAX + 5; i++) notice_log_add(NOTICE_ERROR, "Could not x");
    ASSERT(notice_log_count() == NOTICE_LOG_MAX, "log: bounded");
    ASSERT(notice_log_errors() == NOTICE_LOG_MAX + 5, "log: the count is the session's");

    /* a long text is cut at a character boundary */
    notice_log_reset();
    char big[600];
    memset(big, 'a', sizeof big);
    memcpy(big + 254, "\xC3\xA1\xC3\xA1", 4);   /* "áá" across the cut */
    big[sizeof big - 1] = '\0';
    notice_log_add(NOTICE_INFO, big);
    const char *t = notice_log_entry(0)->text;
    ASSERT(strlen(t) == 254, "log: a character is not cut in two");

    /* a notice redrawn on every frame is recorded once */
    notice_log_reset();
    status_line_notice_forget();
    ASSERT(status_line_notice_record("Archived") == NOTICE_INFO, "record: the level");
    status_line_notice_record("Archived");
    ASSERT(notice_log_count() == 1, "record: the same notice once");
    status_line_notice_forget();
    status_line_notice_record("Archived");
    ASSERT(notice_log_count() == 2, "record: after a frame without it, again");
    ASSERT(status_line_notice_record(NULL) == -1, "record: none");

    /* the L hint and the place of its counts on the line */
    notice_log_reset();
    notice_log_add(NOTICE_WARNING, "Warning: w");
    notice_log_add(NOTICE_WARNING, "Warning: w2");
    notice_log_add(NOTICE_ERROR, "Could not e");
    tui_statusline_hint h[4] = { { "Enter", "open", 90 } };
    int nh = status_line_log_hint(h, 1, 55);
    ASSERT(nh == 2 && strcmp(h[1].key, "L") == 0 && strcmp(h[1].label, "log 2 1") == 0,
           "hint: L with the counts");
    char line[256];
    status_line_format(80, h, nh, "?", 0, 0, NULL, line, sizeof line);
    ASSERT(strstr(line, "L log 2 1") != NULL, "hint: on the line");
    int wc, wl, ec, el;
    ASSERT(status_line_log_counts(line, 2, 1, &wc, &wl, &ec, &el) == 1, "counts: found");
    int at = (int)(strstr(line, "L log 2 1") - line);
    ASSERT(wc == at + 6 && wl == 1 && line[wc] == '2', "counts: the warnings' column");
    ASSERT(ec == at + 8 && el == 1 && line[ec] == '1', "counts: the errors' column");
    ASSERT(status_line_log_counts(line, 0, 0, &wc, &wl, &ec, &el) == 0, "counts: none at zero");
    ASSERT(status_line_log_counts("Enter open  L log 3", 0, 3, &wc, &wl, &ec, &el) == 1 &&
           wc == -1 && ec == 18, "counts: errors only");
    notice_log_reset();
}

/* ── The headless UI test: the header and the status line as a grid ───── */

#include "tui_frame.h"
#include "test_scratch.h"
#include "ptytest.h"
#include <fcntl.h>
#include <unistd.h>

#define HL_COLS 80
#define HL_ROWS 24

/* Draws one frame of a view (the header bar and the status line, with @p msg
 * as the notice) with stdout and stderr in a file, and feeds what was
 * written to libptytest's emulator: the grid a terminal would show. */
static PtySession *frame_draw(const char *msg, int with_hints) {
    const char *path = test_path("notice-frame.out");
    fflush(stdout);
    fflush(stderr);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return NULL;
    int so = dup(STDOUT_FILENO), se = dup(STDERR_FILENO);
    dup2(fd, STDOUT_FILENO);
    dup2(fd, STDERR_FILENO);
    close(fd);
    tui_frame_print_bar(1, "  Inbox (3)", HL_COLS);
    fflush(stdout);
    tui_statusline_hint h[4] = { { "Enter", "open", 90 }, { "c", "compose", 50 } };
    int nh = status_line_log_hint(h, 2, 55);
    if (with_hints) status_line_draw(HL_ROWS, HL_COLS, h, nh, "?", 1, 3, msg);
    else status_line_draw(HL_ROWS, HL_COLS, NULL, 0, NULL, 0, 0, msg);   /* a prompt */
    fflush(stdout);
    fflush(stderr);
    dup2(so, STDOUT_FILENO);
    dup2(se, STDERR_FILENO);
    close(so);
    close(se);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char buf[16384];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    PtySession *s = pty_open(HL_COLS, HL_ROWS);
    if (s) pty_feed(s, buf, n);
    return s;
}

static PtySession *frame_of(const char *msg) { return frame_draw(msg, 1); }

/* Every cell of the header row keeps the band: blue, and the text white
 * except the columns [from, to) of a notice. */
static int header_band_kept(PtySession *s, int from, int to) {
    for (int c = 0; c < HL_COLS; c++) {
        if (pty_cell_bg(s, 0, c) != 44) return 0;
        if ((c < from || c >= to) && pty_cell_fg(s, 0, c) != 37) return 0;
    }
    return 1;
}

static int col_of(PtySession *s, int row, const char *text) {
    char line[512];
    pty_row_text(s, row, line, sizeof line);
    const char *p = strstr(line, text);
    return p ? (int)(p - line) : -1;      /* ASCII rows: a byte is a column */
}

void test_notice_header_grid(void) {
    char row0[512], last[512];
    notice_log_reset();
    status_line_notice_forget();

    /* none: the header band and the plain L hint */
    PtySession *s = frame_of(NULL);
    ASSERT(s != NULL, "grid none: drawn");
    if (!s) return;
    pty_row_text(s, 0, row0, sizeof row0);
    pty_row_text(s, HL_ROWS - 1, last, sizeof last);
    ASSERT(strncmp(row0, "  Inbox (3)", 11) == 0 && strspn(row0 + 11, " ") == strlen(row0 + 11),
           "grid none: the header holds only its own text");
    ASSERT(header_band_kept(s, 0, 0), "grid none: the header is white on blue across the row");
    ASSERT(strstr(last, "Enter open") && strstr(last, "L log"), "grid none: the hints and the L hint");
    int lc = col_of(s, HL_ROWS - 1, "L log");
    ASSERT(lc >= 0 && last[lc + 5] == ' ' && last[lc + 6] == ' ', "grid none: no count at zero");
    ASSERT(pty_cell_attr(s, HL_ROWS - 1, lc) & PTY_ATTR_REVERSE, "grid none: the bar is reverse video");
    pty_close(s);

    /* info: not in the header, in the log, not counted */
    s = frame_of("Starred");
    pty_row_text(s, 0, row0, sizeof row0);
    pty_row_text(s, 1, last, sizeof last);
    ASSERT(!strstr(row0, "Starred") && !strstr(last, "Starred"), "grid info: never in the header");
    ASSERT(header_band_kept(s, 0, 0), "grid info: the band is untouched");
    pty_row_text(s, HL_ROWS - 1, last, sizeof last);
    lc = col_of(s, HL_ROWS - 1, "L log");
    ASSERT(lc >= 0 && last[lc + 6] == ' ', "grid info: no count for an info");
    ASSERT(notice_log_count() == 1 && notice_log_entry(0)->level == NOTICE_INFO,
           "grid info: written to the log");
    pty_close(s);

    /* warning: not in the header; an orange count on the L hint */
    s = frame_of("Moved to Trash (queued, no connection)");
    pty_row_text(s, 0, row0, sizeof row0);
    ASSERT(!strstr(row0, "Trash"), "grid warning: never in the header");
    ASSERT(header_band_kept(s, 0, 0), "grid warning: the band is untouched");
    pty_row_text(s, HL_ROWS - 1, last, sizeof last);
    lc = col_of(s, HL_ROWS - 1, "L log 1");
    ASSERT(lc >= 0, "grid warning: L log 1 on the status line");
    if (lc >= 0) {
        ASSERT(pty_cell_bg(s, HL_ROWS - 1, lc + 6) == PTY_COLOR_IDX(208),
               "grid warning: the count is orange (208, the letters of the reverse bar)");
        ASSERT((pty_cell_attr(s, HL_ROWS - 1, lc + 6) & (PTY_ATTR_BOLD | PTY_ATTR_REVERSE)) ==
               (PTY_ATTR_BOLD | PTY_ATTR_REVERSE), "grid warning: bold on the bar");
        ASSERT(pty_cell_bg(s, HL_ROWS - 1, lc + 2) == 0, "grid warning: the label keeps the bar");
    }
    pty_close(s);

    /* severe error: red in the header, right-aligned on the band; red count */
    const char *err = "Could not move to Trash";
    s = frame_of(err);
    pty_row_text(s, 0, row0, sizeof row0);
    int ec = col_of(s, 0, err);
    ASSERT(ec == HL_COLS - (int)strlen(err), "grid error: in the header, right-aligned");
    ASSERT(header_band_kept(s, ec, HL_COLS), "grid error: the band is kept around it");
    ASSERT(pty_cell_fg(s, 0, ec) == 91 && (pty_cell_attr(s, 0, ec) & PTY_ATTR_BOLD),
           "grid error: bold bright red letters");
    pty_row_text(s, HL_ROWS - 1, last, sizeof last);
    lc = col_of(s, HL_ROWS - 1, "L log 1 1");
    ASSERT(lc >= 0, "grid error: L log 1 1 (warnings, errors)");
    if (lc >= 0) {
        ASSERT(pty_cell_bg(s, HL_ROWS - 1, lc + 6) == PTY_COLOR_IDX(208), "grid error: the warning count orange");
        ASSERT(pty_cell_bg(s, HL_ROWS - 1, lc + 8) == 101, "grid error: the error count red");
    }
    pty_close(s);

    /* the cause is gone: the next frame has no notice, the header is clear */
    s = frame_of(NULL);
    pty_row_text(s, 0, row0, sizeof row0);
    ASSERT(!strstr(row0, "Could not"), "grid cleared: the error is gone with its cause");
    ASSERT(header_band_kept(s, 0, 0), "grid cleared: the band is whole again");
    pty_close(s);

    /* the Log view was opened: the orange count goes to zero */
    notice_log_acknowledge();
    s = frame_of(NULL);
    pty_row_text(s, HL_ROWS - 1, last, sizeof last);
    lc = col_of(s, HL_ROWS - 1, "L log 1");
    ASSERT(lc >= 0 && last[lc + 7] == ' ' && pty_cell_bg(s, HL_ROWS - 1, lc + 6) == 101,
           "grid acknowledged: only the red count is left");
    pty_close(s);

    /* the same notice of a new action, after a prompt, is a new entry */
    notice_log_reset();
    pty_close(frame_of("Account a kept."));
    pty_close(frame_of("Account a kept."));          /* the same frame again */
    ASSERT(notice_log_count() == 1, "grid repeat: a redrawn notice once");
    pty_close(frame_draw("Delete account a? (y/N)", 0));
    ASSERT(notice_log_count() == 1, "grid repeat: a prompt is not a notice");
    pty_close(frame_of("Account a kept."));
    ASSERT(notice_log_count() == 2, "grid repeat: after a prompt, recorded again");
    notice_log_reset();
}
