/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The keys that end the list and account screens, in one place. */
#include "screen_outcome.h"

EmailListOutcome email_list_outcome_for_key(int ch) {
    switch (ch) {
    case 'c': return LIST_COMPOSE;
    case 'r': return LIST_REPLY;
    case 'F': return LIST_FORWARD;
    case 'A': return LIST_REPLY_ALL;
    case 'U': return LIST_REFRESH;
    case 'l': return LIST_RULES;
    default:  return LIST_STAY;
    }
}

int email_list_outcome_needs_message(EmailListOutcome outcome) {
    return outcome == LIST_REPLY || outcome == LIST_FORWARD ||
           outcome == LIST_REPLY_ALL;
}

int email_list_outcome_keeps_cursor(EmailListOutcome outcome) {
    return outcome == LIST_COMPOSE || outcome == LIST_REFRESH ||
           outcome == LIST_RULES || email_list_outcome_needs_message(outcome);
}

AccountsOutcome email_accounts_outcome_for_key(int ch, int has_account) {
    if (ch == 'n') return ACCOUNTS_ADD;
    if (!has_account) return ACCOUNTS_STAY;
    if (ch == 'i') return ACCOUNTS_EDIT_IMAP;
    if (ch == 'e') return ACCOUNTS_EDIT_SMTP;
    return ACCOUNTS_STAY;
}
