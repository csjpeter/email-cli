/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-26 */
/* add-account and config password for a program: no wizard, the password on standard input. */
#ifndef CLI_SCRIPTED_H
#define CLI_SCRIPTED_H

#include "cli_app.h"

/** Does `add-account` carry words after its name (the scripted form)? */
int cli_add_account_scripted_wanted(const CliContext *c);

/** Does `config password` carry --password-stdin? */
int cli_config_password_scripted_wanted(const CliContext *c);

/**
 * `add-account --type imap --email ADDR --imap-host H[:P] --smtp-host H[:P]
 * [--user NAME] --password-stdin [--json]` (EMAIL-382).  Signs in to IMAP and
 * SMTP and saves only when both accept.
 * @return 0, or -1 / CLI_REPORTED (the failure is reported).
 */
int cli_add_account_scripted(CliContext *c);

/**
 * `<account> config password --password-stdin [--json]`: the same checks,
 * the stored password replaced only when both servers accept the new one.
 */
int cli_config_password_scripted(CliContext *c);

#endif /* CLI_SCRIPTED_H */
