/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-09 */
/* Interface of the crontab text edits (pure functions, EMAIL-340). */
#ifndef DOMAIN_CRON_TABLE_H
#define DOMAIN_CRON_TABLE_H

/**
 * @file cron_table.h
 * @brief Edits of a crontab text.  A sync line names email-sync, or the older
 *        "email-cli ... sync".  Results are malloc'd; NULL: out of memory.
 */

/** @brief 1 when a line of @p text is a sync entry. */
int cron_has_sync_line(const char *text);

/** @brief @p text with @p line added as its last line. */
char *cron_add_line(const char *text, const char *line);

/** @brief The lines of @p text that are not sync entries, each ended by LF. */
char *cron_remove_sync_lines(const char *text);

/** @brief The sync entries of @p text, each ended by LF. */
char *cron_sync_lines(const char *text);

/**
 * @brief 1 when "crontab -l" failed only because the user has no crontab
 *        (exit 1, "no crontab for ..."): the table is empty, not unreadable.
 */
int cron_read_means_empty(int status, const char *err);

#endif /* DOMAIN_CRON_TABLE_H */
