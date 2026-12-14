/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-11-30 */
/* The log of email-tui: the notices that the header does not show (EMAIL-325). */
#ifndef CORE_NOTICE_LOG_H
#define CORE_NOTICE_LOG_H

#include <stddef.h>
#include <time.h>

/**
 * @file notice_log.h
 * @brief The program's log of notices (EMAIL-325, policies/tui-interface-model.md,
 *        "The header carries no statistics").
 *
 * The header's notice area shows only a severe error, in red.  Every notice a
 * view hands to the header (an info, a warning, an error) is recorded here, in
 * memory, for the session; the Log view (key L) lists them, and its hint on
 * the status line carries two counts: the warnings not yet acknowledged
 * (orange) and the errors (red).  Opening the Log view acknowledges the
 * warnings.  The oldest entries are dropped beyond NOTICE_LOG_MAX; the counts
 * are kept for the whole session.
 *
 * When the environment variable EMAIL_TUI_NOTICE_LOG names a file (read by
 * the platform edge, platform/endpoints.h), every entry is also appended to
 * it as one line, "level<TAB>text" (for scripts and the tests); without it
 * nothing is written to disk.
 */

/** @brief Most entries kept; older ones are dropped. */
#define NOTICE_LOG_MAX 500

/** @brief The level of a notice. */
typedef enum {
    NOTICE_INFO = 0,    /**< the result of an action, a state word */
    NOTICE_WARNING,     /**< degraded, not yet an error; never in the header */
    NOTICE_ERROR        /**< a severe error: the only level the header shows */
} NoticeLevel;

/** @brief One entry of the log. */
typedef struct {
    time_t      time;
    NoticeLevel level;
    char        text[256];
} NoticeEntry;

/**
 * @brief The level of a notice text: a warning when it says so ("Warning",
 *        "queued"), an error when it names a failure
 *        (status_line_notice_is_error()), an info otherwise.
 */
NoticeLevel notice_level_of(const char *text);

/** @brief The name of @p level as the Log view shows it ("info", "warning", "error"). */
const char *notice_level_name(NoticeLevel level);

/** @brief Records @p text (one line, cut to the entry) at @p level, now. */
void notice_log_add(NoticeLevel level, const char *text);

/** @brief Entries kept. */
int notice_log_count(void);

/** @brief Entry @p i, 0 the oldest kept; NULL out of range. */
const NoticeEntry *notice_log_entry(int i);

/** @brief Warnings recorded and not yet acknowledged (the orange count). */
int notice_log_new_warnings(void);

/** @brief Errors recorded in the session (the red count). */
int notice_log_errors(void);

/** @brief Marks every warning as seen (the Log view was opened). */
void notice_log_acknowledge(void);

/** @brief Empties the log and its counts (for the tests). */
void notice_log_reset(void);

/**
 * @brief The label of the L hint: "log", then the count of new warnings and
 *        the count of errors, each only when above zero ("log 2 1", "log 3").
 * @return Bytes written to @p out.
 */
int notice_log_hint_label(char *out, size_t outsz);

/**
 * @brief The text of the Log view: one line per entry, newest first,
 *        "HH:MM:SS  level    text"; "No entries." when the log is empty.
 * @return A string the caller frees, NULL when out of memory.
 */
char *notice_log_text(void);

/**
 * @brief The Log view: the log full screen (notice_log_text()) under the
 *        header bar " Log", scrolled with the movement keys and left with
 *        Esc, q or Backspace.  Opening it acknowledges the warnings.  The
 *        terminal must be in raw mode; the caller redraws its own view.
 */
void notice_log_view_run(void);

#endif /* CORE_NOTICE_LOG_H */
