/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The commands that only read: shared by email-cli and email-cli-ro. */
#ifndef CLI_READ_H
#define CLI_READ_H

#include "cli_app.h"

/** list, show, list-folders, list-attachments, save-attachment, list-labels,
 *  list-accounts. */
extern const CliCommand cli_read_commands[];

#endif /* CLI_READ_H */
