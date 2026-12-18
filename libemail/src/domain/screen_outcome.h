/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* How the list and account screens end, and the keys that end them. */
#ifndef SCREEN_OUTCOME_H
#define SCREEN_OUTCOME_H

/** How email_service_list() ended. */
typedef enum {
    LIST_ERROR     = -1, /**< connection or command failed, already reported */
    LIST_QUIT      = 0,  /**< the user quit; batch mode: success */
    LIST_BACK      = 1,  /**< back to the folder or label browser */
    LIST_COMPOSE   = 2,  /**< compose a new message */
    LIST_REPLY     = 3,  /**< reply to opts->action_uid */
    LIST_REFRESH   = 4,  /**< list again after a background sync */
    LIST_FORWARD   = 5,  /**< forward opts->action_uid */
    LIST_REPLY_ALL = 6,  /**< reply to all of opts->action_uid */
    LIST_RULES     = 7,  /**< open the rules editor */
    LIST_STAY      = 8   /**< no end: the screen goes on (never returned) */
} EmailListOutcome;

/** How email_service_account_interactive() ended. */
typedef enum {
    ACCOUNTS_QUIT      = 0, /**< leave the program */
    ACCOUNTS_OPEN      = 1, /**< open the selected account */
    ACCOUNTS_EDIT_SMTP = 2, /**< edit the SMTP settings of the account */
    ACCOUNTS_ADD       = 3, /**< add an account (setup wizard) */
    ACCOUNTS_EDIT_IMAP = 4, /**< edit the IMAP settings of the account */
    ACCOUNTS_REAUTH    = 5, /**< renew the Gmail authorization */
    ACCOUNTS_STAY      = 6  /**< no end: the screen goes on (never returned) */
} AccountsOutcome;

/** The outcome the typed character @p ch asks for in the message list, or
 *  LIST_STAY when it ends nothing. */
EmailListOutcome email_list_outcome_for_key(int ch);

/** Whether @p outcome acts on the message under the cursor. */
int email_list_outcome_needs_message(EmailListOutcome outcome);

/** Whether the list shown after @p outcome keeps the cursor where it was. */
int email_list_outcome_keeps_cursor(EmailListOutcome outcome);

/** The outcome the typed character @p ch asks for on the accounts screen with
 *  an account selected (@p has_account), or ACCOUNTS_STAY. */
AccountsOutcome email_accounts_outcome_for_key(int ch, int has_account);

#endif /* SCREEN_OUTCOME_H */
