/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-23 */
/* The commands of email-cli that email-cli-ro refuses by name (EMAIL-380). */
#ifndef CLI_REFUSED_H
#define CLI_REFUSED_H

/** Every command of the write, account, history and rules tables; NULL ends it.
 *  tests/unit/test_main_tools.c compares it with those tables. */
extern const char *const cli_refused_commands[];

#endif /* CLI_REFUSED_H */
