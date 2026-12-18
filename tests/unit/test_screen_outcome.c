/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The keys that end the list and account screens (EMAIL-357). */
#include "test_helpers.h"
#include "screen_outcome.h"

static void test_key_compose(void) {
    ASSERT(email_list_outcome_for_key('c') == LIST_COMPOSE, "c composes");
}

static void test_key_reply(void) {
    ASSERT(email_list_outcome_for_key('r') == LIST_REPLY, "r replies");
}

static void test_key_forward(void) {
    ASSERT(email_list_outcome_for_key('F') == LIST_FORWARD, "F forwards");
}

static void test_key_reply_all(void) {
    ASSERT(email_list_outcome_for_key('A') == LIST_REPLY_ALL, "A replies to all");
}

static void test_key_refresh(void) {
    ASSERT(email_list_outcome_for_key('U') == LIST_REFRESH, "U lists again");
}

static void test_key_rules(void) {
    ASSERT(email_list_outcome_for_key('l') == LIST_RULES, "l opens the rules");
}

static void test_other_keys_stay(void) {
    ASSERT(email_list_outcome_for_key('j') == LIST_STAY, "j stays");
    ASSERT(email_list_outcome_for_key('H') == LIST_STAY, "H stays");
    ASSERT(email_list_outcome_for_key(0) == LIST_STAY, "no character stays");
}

static void test_outcomes_of_a_message(void) {
    ASSERT(email_list_outcome_needs_message(LIST_REPLY), "reply needs one");
    ASSERT(email_list_outcome_needs_message(LIST_FORWARD), "forward needs one");
    ASSERT(email_list_outcome_needs_message(LIST_REPLY_ALL), "reply-all needs one");
    ASSERT(!email_list_outcome_needs_message(LIST_COMPOSE), "compose needs none");
}

static void test_outcomes_keep_the_cursor(void) {
    static const EmailListOutcome kept[] = {
        LIST_COMPOSE, LIST_REPLY, LIST_REFRESH, LIST_FORWARD, LIST_REPLY_ALL, LIST_RULES
    };
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++)
        ASSERT(email_list_outcome_keeps_cursor(kept[i]), "the cursor is kept");
    ASSERT(!email_list_outcome_keeps_cursor(LIST_BACK), "back starts anew");
    ASSERT(!email_list_outcome_keeps_cursor(LIST_QUIT), "quit keeps nothing");
    ASSERT(!email_list_outcome_keeps_cursor(LIST_ERROR), "an error keeps nothing");
}

static void test_account_add(void) {
    ASSERT(email_accounts_outcome_for_key('n', 0) == ACCOUNTS_ADD, "n adds");
}

static void test_account_edit_imap(void) {
    ASSERT(email_accounts_outcome_for_key('i', 1) == ACCOUNTS_EDIT_IMAP, "i: IMAP");
}

static void test_account_edit_smtp(void) {
    ASSERT(email_accounts_outcome_for_key('e', 1) == ACCOUNTS_EDIT_SMTP, "e: SMTP");
}

static void test_account_keys_without_account(void) {
    ASSERT(email_accounts_outcome_for_key('i', 0) == ACCOUNTS_STAY, "i: none");
    ASSERT(email_accounts_outcome_for_key('e', 0) == ACCOUNTS_STAY, "e: none");
    ASSERT(email_accounts_outcome_for_key('z', 1) == ACCOUNTS_STAY, "z: stays");
}

void test_screen_outcome(void) {
    RUN_TEST(test_key_compose);
    RUN_TEST(test_key_reply);
    RUN_TEST(test_key_forward);
    RUN_TEST(test_key_reply_all);
    RUN_TEST(test_key_refresh);
    RUN_TEST(test_key_rules);
    RUN_TEST(test_other_keys_stay);
    RUN_TEST(test_outcomes_of_a_message);
    RUN_TEST(test_outcomes_keep_the_cursor);
    RUN_TEST(test_account_add);
    RUN_TEST(test_account_edit_imap);
    RUN_TEST(test_account_edit_smtp);
    RUN_TEST(test_account_keys_without_account);
}
