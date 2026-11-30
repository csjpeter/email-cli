/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-10-15 */
/* The one bottom line of the full-screen views: libtuikit's tui_statusline. */
#ifndef CORE_STATUS_LINE_H
#define CORE_STATUS_LINE_H

#include <tuikit/statusline.h>

/** @brief Most hints one view passes. */
#define STATUS_LINE_MAX_HINTS 40

/** Key priorities: a higher one is kept longer on a narrow terminal. */
enum { SL_PRIO_LOW = 10, SL_PRIO_MID = 50, SL_PRIO_HIGH = 80, SL_PRIO_KEEP = 100 };

/**
 * @file status_line.h
 * @brief One status line for every view (EMAIL-98).
 *
 * Replaces the former pair of rows (information line + reverse bar) by the
 * libtuikit widget: the last row is the bar, in reverse video.  What it shows
 * is, in this order: the message (until the view's next key), else the hints
 * that fit the width, with the position "[n/N]" right-aligned and always
 * kept, and the help hint when the view has one.
 */

/**
 * @brief Draw the line on the last row (@p trows) of a @p tcols wide terminal.
 *
 * @param trows    Terminal rows (the line is row trows).
 * @param tcols    Terminal columns.
 * @param hints    The view's hints (not copied; only read during the call).
 * @param nhints   Number of hints.
 * @param help_key Key of the help hint ("?" or "h"), NULL when the view has none.
 * @param cur      Position, 1-based; with @p total below 1 no position is shown.
 * @param total    Number of items.
 * @param message  Notice for the header (the hints stay); with no hints it is the line itself. NULL or "" for none.
 */
void status_line_draw(int trows, int tcols,
                      const tui_statusline_hint *hints, int nhints,
                      const char *help_key, int cur, int total,
                      const char *message);

/**
 * @brief The line as plain text (what status_line_draw() writes, without the
 *        reverse video and the padding); for tests and the help screen.
 * @return Bytes written, -1 when @p outsz was too small.
 */
int status_line_format(int tcols, const tui_statusline_hint *hints, int nhints,
                       const char *help_key, int cur, int total,
                       const char *message, char *out, size_t outsz);

/**
 * @brief The text the header's notice area shows for @p message: leading
 *        blanks dropped, one line, at most three quarters of the width (EMAIL-285).
 * @return Columns of the text, 0 for none, -1 when @p outsz is 0.
 */
int status_line_notice_format(int tcols, const char *message, char *out, size_t outsz);

/** @brief Tells the notice area how many columns the header's own text uses
 *         (set by the frame that drew the header), so a notice does not
 *         overwrite it; 0 when the header is unknown. */
void status_line_set_header_width(int cols);

/** @brief The row of the notice when it does not fit beside the header (1-based,
 *         default 2, the blank row under the header); valid for one status_line_draw(). */
void status_line_set_notice_row(int row);

/** @brief 1 when @p text names a failure (a severe error, shown red), else 0. */
int status_line_notice_is_error(const char *text);

/**
 * @brief Hands @p message to the header's notice area (row 1, right aligned):
 *        it is recorded in the program's log (notice_log.h) and drawn only
 *        when it is a severe error, as bold red letters on the header band's
 *        blue; an info or a warning is never drawn in the header (EMAIL-325).
 *        status_line_draw() calls it when a view with hints passes a message:
 *        the hints stay.
 */
void status_line_notice_draw(int tcols, const char *message);

/**
 * @brief Records @p message in the program's log once: the same text handed
 *        again on the next frames is not recorded again until a frame
 *        without a notice (status_line_notice_forget()).
 * @return The NoticeLevel of the message, -1 for none.
 */
int status_line_notice_record(const char *message);

/** @brief A frame without a notice: the next notice is recorded even when it
 *         repeats the last one. */
void status_line_notice_forget(void);

/**
 * @brief Appends the hint of the Log view ("L log", with the counts of the
 *        new warnings and of the errors, EMAIL-325) to @p h at index @p nh.
 * @return The new number of hints.
 */
int status_line_log_hint(tui_statusline_hint *h, int nh, int priority);

/**
 * @brief Where the counts of the L hint stand in the laid-out @p line:
 *        the 0-based column and length of the warnings count (@p wcol,
 *        @p wlen) and of the errors count (@p ecol, @p elen), -1 when not shown.
 * @return 1 when the hint with a count is on the line, else 0.
 */
int status_line_log_counts(const char *line, int warnings, int errors,
                           int *wcol, int *wlen, int *ecol, int *elen);

#endif /* CORE_STATUS_LINE_H */
