/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-12 */
/* Interface of the flags of a folder as the sync asks the server for them (EMAIL-343). */
#ifndef SYNC_FLAGS_H
#define SYNC_FLAGS_H

#include "local_store.h"
#include <email-client.h>
#include <stdint.h>

/**
 * @file sync_flags.h
 * @brief The flags of the selected folder as the IMAP sync reads them: the
 *        changes since a mod-sequence (CONDSTORE) or three searches.
 *
 * A refused query leaves the flags unknown (EMAIL-343): it is said on stderr
 * with the server's words, the stored flags stay, and the caller does not
 * move the saved mod-sequence on, so the next sync asks again.  An unknown
 * flag is never read as "not set".
 */

/** @brief The flags the server gave for one folder. */
typedef struct {
    int              incremental;   /**< in: 1 asks for the changes since @c since */
    uint64_t         since;         /**< in: the saved mod-sequence */
    emc_flag_update *changes;       /**< the changes (incremental) */
    int              change_count;
    char           (*unseen)[17];   /**< the three searches (full) */
    int              unseen_count;
    char           (*flagged)[17];
    int              flagged_count;
    char           (*done)[17];
    int              done_count;
    int              screen;        /**< in: 1 when a screen is drawn: a refusal goes
                                         to the notice log only, not to stderr */
    int              unknown;       /**< out: the MSG_FLAG_* bits a refused query left unknown */
} SyncFlags;

/**
 * @brief Asks the server for the flags of @p folder (selected on @p mc).
 * @return 0, or -1 when a query was refused (said in the notice log and,
 *         unless @c screen, on stderr; its bits are in @c unknown).
 */
int sync_flags_fetch(emc_client *mc, const char *folder, SyncFlags *f);

/** @brief Writes the changes (incremental) onto the entries of @p m that have them. */
void sync_flags_apply(const SyncFlags *f, Manifest *m);

/**
 * @brief The MSG_FLAG_* bits of @p uid by the answers.  A bit a refused query
 *        left unknown comes from @p cached (the stored flags, -1 when there
 *        are none); a new message the answers do not cover is unseen.
 */
int sync_flags_of(const SyncFlags *f, const char *uid, int cached);

/** @brief Frees the answers of @p f. */
void sync_flags_free(SyncFlags *f);

#endif /* SYNC_FLAGS_H */
