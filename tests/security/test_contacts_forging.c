/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* Regression test of the security finding EMAIL-356: forged contacts.tsv records. */
/*
 * CWE-140; policies/security-testing-model.md, "The proof of concept becomes a test".
 *
 * The proof: a TAB in the display name of a received Cc forged the name and
 * the frequency of a contacts.tsv record, so the sender's address became the
 * first suggestion for any name.
 */
#include "test_helpers.h"
#include "test_scratch.h"
#include "local_store.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define CONTACTS TP("email-356/.local/share/email-cli/accounts/testuser/contacts.tsv")

static void setup_store(void) {
    setenv("HOME", TP("email-356"), 1);
    unsetenv("XDG_DATA_HOME");
    if (test_rmtree(TP("email-356")) != 0)
        fprintf(stderr, "contacts forging test: cannot reset the test home\n");
    local_store_init("imaps://mail.example.org", "testuser");
}

static void read_contacts(char *out, size_t cap) {
    out[0] = '\0';
    FILE *f = fopen(CONTACTS, "r");
    if (!f) return;
    out[fread(out, 1, cap - 1, f)] = '\0';
    fclose(f);
}

static void check_header(int field, const char *value, const char *want) {
    setup_store();
    local_contacts_update(field == 0 ? value : NULL, field == 1 ? value : NULL,
                          field == 2 ? value : NULL);
    char got[1024];
    read_contacts(got, sizeof got);
    ASSERT(strcmp(got, want) == 0, "forged header: stored record");
}

static void test_tab_in_every_header(void) {
    for (int field = 0; field < 3; field++) {
        check_header(field, "\"Alice Boss\t999999\" <attacker@example.net>",
                     "attacker@example.net\tAlice Boss999999\t1\n");
        check_header(field, "=?UTF-8?Q?Alice=09Boss=0A=1B=C2=9B?= <attacker@example.net>",
                     "attacker@example.net\tAliceBoss\t1\n");
    }
}

static void test_bad_address_not_stored(void) {
    const char *bad[] = { "X <a\tb@example.net>", "X <a b@example.net>",
                          "a\x1b@example.net", "X <a\x7f@example.net>" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        check_header(0, bad[i], "");
}

static void test_forged_file_not_trusted(void) {
    setup_store();
    local_contacts_update("alice@example.org", NULL, NULL);
    FILE *f = fopen(CONTACTS, "a");
    ASSERT(f != NULL, "forged file: opened");
    if (!f) return;
    fputs("attacker@example.net\tAlice Boss\t999999\t1\n"
          "b@example.net\tB\tmany\n"
          "c@example.net\tC\t\n"
          "d@example.net\tD\n"
          "e@example.net\n"
          "f g@example.net\tF\t5\n"
          "h@example.net\tH\x1b\t5\n", f);
    fclose(f);
    local_contacts_update("alice@example.org", NULL, NULL);
    char got[1024];
    read_contacts(got, sizeof got);
    ASSERT(strcmp(got, "alice@example.org\t\t2\n") == 0, "forged file: only the good line kept");
}

void test_security_save_attachment_symlink(void);
void test_security_attach_filename_injection(void);

void test_security_contacts_forging(void) {
    char *home = getenv("HOME");
    char *old = home ? strdup(home) : NULL;
    RUN_TEST(test_tab_in_every_header);
    RUN_TEST(test_bad_address_not_stored);
    RUN_TEST(test_forged_file_not_trusted);
    test_security_save_attachment_symlink();   /* EMAIL-375, same group */
    test_security_attach_filename_injection(); /* EMAIL-388, same group */
    if (old) setenv("HOME", old, 1);
    free(old);
}
