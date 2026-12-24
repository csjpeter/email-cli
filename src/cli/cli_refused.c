/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-23 */
/* The commands of email-cli that email-cli-ro refuses by name (EMAIL-380). */
#include "cli_refused.h"
#include <stddef.h>

const char *const cli_refused_commands[] = {
    "send", "mark-read", "mark-unread", "mark-starred", "remove-starred",
    "add-label", "remove-label", "create-label", "delete-label",
    "create-folder", "delete-folder",
    "mark-junk", "mark-notjunk", "trash", "archive", "move", "reply", "forward",
    "config", "gmail", "add-account", "remove-account", "migrate-credentials",
    "history", "revert", "rules", NULL
};
