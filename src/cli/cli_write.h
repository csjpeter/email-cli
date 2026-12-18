/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The commands of email-cli that send or change messages, labels and folders. */
#ifndef CLI_WRITE_H
#define CLI_WRITE_H

#include "cli_app.h"

/** send, mark-*, *-label, *-folder, move, trash, archive, reply, forward. */
extern const CliCommand cli_write_commands[];

#endif /* CLI_WRITE_H */
