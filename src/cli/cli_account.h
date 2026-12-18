/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The commands of email-cli on the settings and the accounts. */
#ifndef CLI_ACCOUNT_H
#define CLI_ACCOUNT_H

#include "cli_app.h"

/** config, gmail, add-account, remove-account, migrate-credentials. */
extern const CliCommand cli_account_commands[];

/** No account is configured: run the setup wizard and save its answer. */
Config *cli_first_account_wizard(void);

#endif /* CLI_ACCOUNT_H */
