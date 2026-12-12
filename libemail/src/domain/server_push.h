/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-12 */
/* Interface of the pushes of changes to the server and their refusals (EMAIL-343). */
#ifndef SERVER_PUSH_H
#define SERVER_PUSH_H

#include <email-client.h>
#include <stddef.h>

/**
 * @file server_push.h
 * @brief Sends state changes to the mail server and says what it refused
 *        (EMAIL-343): the flush of the sync queues, the result of a change
 *        sent at once, and the queueing of what did not get through.
 *
 * A refusal is never dropped: it is recorded in the notice log (the Log view
 * of email-tui) or said on stderr (the sync), with the server's own words,
 * and the change stays queued for the next sync.
 */

/**
 * @brief What stays queued after a push: the entries whose push failed
 *        (@p failed[i] != 0), in their order, moved to the front.
 * @param entries @p count entries of @p size bytes each, compacted in place.
 * @return How many entries stay.
 */
int pending_after_push(void *entries, size_t size, int count, const int *failed);

/**
 * @brief The server's words for the last failure of @p mc: ": <text>", or ""
 *        when there are none (or @p mc is NULL).
 * @return @p buf.
 */
const char *server_words(emc_client *mc, char *buf, size_t size);

/**
 * @brief Pushes the queued flag changes of @p folder; a refused change stays
 *        queued and is said on stderr with the server's words.
 * @return 0 when every change got through, -1 otherwise.
 */
int sync_flush_flags(emc_client *mc, const char *folder);

/**
 * @brief Pushes the queued moves out of @p folder (EMAIL-318); a refused move
 *        stays queued and is said on stderr with the server's words.
 * @return 0 when every move got through, -1 otherwise.
 */
int sync_flush_moves(emc_client *mc, const char *folder);

/** @brief A change sent to the server at once, and what became of it. */
typedef struct {
    const char *what;      /**< the change in the user's terms: "the star", "label INBOX" */
    const char *uid;       /**< the message */
    int         queued;    /**< 1: the change stays queued for the next sync when refused */
    char        text[480]; /**< out: the refusal, "" when the server took it */
} ServerChange;

/**
 * @brief The result @p status of the change @p c: a refusal is recorded in
 *        the notice log as an error, with the server's words (emc_last_error()
 *        of @p mc), and its text is put in @p c->text for the status line.
 * @return 0 when the server took the change, -1 when it refused it.
 */
int server_change_done(emc_status status, emc_client *mc, ServerChange *c);

/**
 * @brief Sets (@p add 1) or clears (0) the IMAP flag @p flag of @p c->uid on
 *        the server through @p mc, as server_change_done() notes it: a
 *        refusal is in @p c->text ("" when the server took it).
 * @return @p c->text.
 */
const char *server_flag_push(emc_client *mc, const char *flag, int add, ServerChange *c);

/**
 * @brief Marks @p c->uid of the IMAP folder @p folder as junk (@p junk 1) or
 *        not junk (0) through @p mc; a refusal is noted and the two flags
 *        ($Junk, $NotJunk) are queued for the sync of @p folder; the
 *        refusal is in @p c->text ("" when the server took it).
 * @return @p c->text.
 */
const char *server_junk_push(emc_client *mc, const char *folder, int junk, ServerChange *c);

/**
 * @brief Adds (@p on 1) or removes (0) the Gmail label @p label of @p uid on
 *        the server through @p mc; without a connection, or when the server
 *        refuses (noted as server_change_done() does), the change is queued
 *        for the sync instead; a queue that cannot be written is reported
 *        by the store.
 */
void gmail_label_push(emc_client *mc, const char *uid, const char *label, int on);

/**
 * @brief Queues for the Gmail sync, as label changes, a flag change
 *        (@p flag_name "\\Flagged" or "\\Seen") or, with @p flag_name NULL,
 *        the junk mark: what a background push could not send.
 * @return 0, or -1 when a queue write failed (reported by the store).
 */
int gmail_queue_change(const char *uid, const char *flag_name, int on);

#endif /* SERVER_PUSH_H */
