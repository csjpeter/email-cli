/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-23 */
/* The help pages of the commands both programs have (EMAIL-380). */
#ifndef CLI_HELP_READ_H
#define CLI_HELP_READ_H

#include "cli_app.h"

/** Help pages of the commands of cli_read.c; @p prog is the program name shown. */
void cli_help_list(const char *prog);
void cli_help_show(const char *prog);
void cli_help_folders(const char *prog);
void cli_help_attachments(const char *prog);
void cli_help_save_attachment(const char *prog);
void cli_help_list_labels(const char *prog);
void cli_help_list_accounts(const char *prog);

/** The topics of those pages; looked up after the program's own table. */
extern const CliSharedTopic cli_read_help_topics[];

#endif /* CLI_HELP_READ_H */
