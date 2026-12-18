/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* Regression test of the security finding EMAIL-354: forged Gmail .hdr fields. */
/*
 * CWE-93; policies/security-testing-model.md, "The proof of concept becomes a test".
 *
 * The proof: a From with an encoded TAB (=09) added fields to the
 * tab-separated .hdr record, so the sender chose the labels, flags and date
 * the local cache kept; a label such as "../../planted" wrote an .idx file
 * outside the store.
 */
#include "test_helpers.h"
#include "test_scratch.h"
#include "gmail_sync.h"
#include "local_store.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>

static void setup_store(void) {
    setenv("HOME", TP("email-354-hdr-forging"), 1);
    unsetenv("XDG_DATA_HOME");
    if (test_rmtree(TP("email-354-hdr-forging")) != 0)
        fprintf(stderr, "hdr forging test: cannot reset the test home\n");
    local_store_init("gmail://victim@example.org", "victim@example.org");
}

static const char *FORGED_MSG =
    "From: =?UTF-8?Q?PayPal=09Urgent=092030-01-01=09INBOX,STARRED=091282?="
    " <x@evil.example>\r\n"
    "Subject: =?UTF-8?Q?a=0Ab=0Dc=1Bd=7Fe?=\r\n"
    "Date: Mon, 01 Jan 2024 01:00:00 +0000\r\n"
    "Authentication-Results: mx.example.org; dmarc=fail\r\n"
    "\r\nbody\r\n";

/* Returns the number of TABs; *other counts the other control characters. */
static int count_tabs(const char *s, int *other) {
    int tabs = 0;
    *other = 0;
    for (; *s; s++) {
        if (*s == '\t') tabs++;
        else if ((unsigned char)*s < 0x20 || *s == 0x7f) (*other)++;
    }
    return tabs;
}

static void test_record_has_five_fields(void) {
    char *labels[] = { "SPAM", "UNREAD", "bad\tlabel\n" };
    char *hdr = gmail_sync_build_hdr(FORGED_MSG, labels, 3);
    ASSERT(hdr != NULL, "forged hdr: built");
    int other = 0;
    int tabs = count_tabs(hdr, &other);
    ASSERT(tabs == 4, "forged hdr: exactly five fields");
    ASSERT(other == 0, "forged hdr: no other control character");
    ASSERT(strstr(hdr, "\tSPAM,UNREAD,bad label \t") != NULL,
           "forged hdr: the labels field holds Gmail's labels");
    ASSERT(strstr(hdr, "PayPal Urgent 2030-01-01 INBOX") != NULL,
           "forged hdr: the From text stays in the From field");
    ASSERT(strstr(hdr, "a b c d e") != NULL, "forged hdr: subject blanked");
    free(hdr);
}

static void test_rebuild_adds_only_gmail_labels(void) {
    setup_store();
    const char *uid = "18c0ffee00000001";
    char *labels[] = { "SPAM", "UNREAD" };
    char *hdr = gmail_sync_build_hdr(FORGED_MSG, labels, 2);
    ASSERT(hdr != NULL, "forged rebuild: built");
    ASSERT(local_hdr_save("", uid, hdr, strlen(hdr)) == 0, "forged rebuild: saved");
    free(hdr);
    label_idx_add("_spam", uid);

    ASSERT(gmail_sync_rebuild_indexes() == 0, "forged rebuild: rebuilt");
    ASSERT(label_idx_contains("_spam", uid) == 1, "forged rebuild: in _spam");
    ASSERT(label_idx_contains("UNREAD", uid) == 1, "forged rebuild: unread");
    ASSERT(label_idx_contains("INBOX", uid) == 0, "forged rebuild: not in INBOX");
    ASSERT(label_idx_contains("STARRED", uid) == 0, "forged rebuild: not starred");
}

static void test_label_path_refused(void) {
    setup_store();
    const char *uid = "18c0ffee00000002";
    const char *bad[] = { "../../../../../../planted", "..", ".", "", "a/../b",
                          "a/./b", "a//b", "/abs", "a/", "tab\there" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        ASSERT(label_idx_add(bad[i], uid) != 0, "bad label: add refused");
        ASSERT(label_idx_ensure(bad[i]) != 0, "bad label: ensure refused");
        ASSERT(label_idx_contains(bad[i], uid) == 0, "bad label: holds nothing");
    }
    /* six levels above labels/ of the store: the test home */
    ASSERT(access(TP("email-354-hdr-forging/planted.idx"), F_OK) != 0,
           "bad label: nothing planted outside the store");
}

static void test_plain_label_names_kept(void) {
    setup_store();
    const char *uid = "18c0ffee00000003";
    const char *good[] = { "INBOX", "Work/2026", "..x", "a.b/c..", "Számlák" };
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        ASSERT(label_idx_add(good[i], uid) == 0, "plain label: added");
        ASSERT(label_idx_contains(good[i], uid) == 1, "plain label: found");
    }
}

void test_security_gmail_hdr_forging(void) {
    RUN_TEST(test_record_has_five_fields);
    RUN_TEST(test_rebuild_adds_only_gmail_labels);
    RUN_TEST(test_label_path_refused);
    RUN_TEST(test_plain_label_names_kept);
}
