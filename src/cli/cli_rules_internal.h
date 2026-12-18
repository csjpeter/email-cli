/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* What the files of the rules command share. */
#ifndef CLI_RULES_INTERNAL_H
#define CLI_RULES_INTERNAL_H

#include "cli_app.h"

/** The account a 'rules' subcommand works on (EMAIL-312): --account, or the
 *  only one.  Returns 0, or -1 with the reason reported. */
int cli_rules_account(const char *account_arg, char *buf, size_t size);

/** rules add, edit, remove, copy, move; argv[@p from] is the word after the
 *  subcommand @p sub. */
int cli_rules_add(CliContext *c, const char *sub, int from);
int cli_rules_edit(CliContext *c, const char *sub, int from);
int cli_rules_remove(CliContext *c, const char *sub, int from);
int cli_rules_copy(CliContext *c, const char *sub, int from);
int cli_rules_move(CliContext *c, const char *sub, int from);

#endif /* CLI_RULES_INTERNAL_H */
