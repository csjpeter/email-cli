/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-22 */
/* Regression test of the security finding EMAIL-375: save-attachment followed a symlink. */
/*
 * CWE-59; policies/security-testing-model.md, "The proof of concept becomes a test".
 *
 * The proof: the attachment's file name comes from the e-mail, so a symlink of
 * that name planted in the destination directory made mime_save_attachment()
 * write the attacker's bytes into the file the link points at.
 */
#include "test_helpers.h"
#include "test_scratch.h"
#include "mime_util.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>

#define VICTIM_TEXT "ORIGINAL-VICTIM-BASHRC\n"

static void read_all(const char *path, char *out, size_t cap) {
    out[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return;
    out[fread(out, 1, cap - 1, f)] = '\0';
    fclose(f);
}

static void test_symlink_destination_refused(void) {
    char tmpl[PATH_MAX];
    char *dir = test_mkdtemp(tmpl, sizeof tmpl, "save_symlink");
    ASSERT(dir != NULL, "symlink: scratch directory");
    if (!dir) return;
    char victim[PATH_MAX], link[PATH_MAX], plain[PATH_MAX];
    snprintf(victim, sizeof victim, "%s/bashrc", dir);
    snprintf(link, sizeof link, "%s/pwn", dir);
    snprintf(plain, sizeof plain, "%s/plain", dir);
    FILE *f = fopen(victim, "w");
    ASSERT(f != NULL, "symlink: victim file");
    if (!f) return;
    fputs(VICTIM_TEXT, f);
    fclose(f);
    ASSERT(symlink(victim, link) == 0, "symlink: planted");

    unsigned char data[] = "PWNED-BY-ATTACKER";
    MimeAttachment att = { .filename = "pwn", .content_type = "text/plain",
                           .data = data, .size = sizeof data - 1 };
    ASSERT(mime_save_attachment(&att, link) != 0, "symlink: the save is refused");
    char got[256];
    read_all(victim, got, sizeof got);
    ASSERT(strcmp(got, VICTIM_TEXT) == 0, "symlink: the link target is untouched");

    /* a dangling link must not be created through either */
    unlink(link);
    char missing[PATH_MAX];
    snprintf(missing, sizeof missing, "%s/missing", dir);
    ASSERT(symlink(missing, link) == 0, "symlink: dangling link planted");
    ASSERT(mime_save_attachment(&att, link) != 0, "symlink: dangling link refused");
    ASSERT(access(missing, F_OK) != 0, "symlink: nothing created through the link");

    /* a regular destination is still written, and replaced on a second save */
    ASSERT(mime_save_attachment(&att, plain) == 0, "regular: saved");
    ASSERT(mime_save_attachment(&att, plain) == 0, "regular: saved again");
    read_all(plain, got, sizeof got);
    ASSERT(strcmp(got, "PWNED-BY-ATTACKER") == 0, "regular: content written");

    unlink(link); unlink(victim); unlink(plain); rmdir(dir);
}

/* Run from test_security_contacts_forging(): the runner main is at its length limit. */
void test_security_save_attachment_symlink(void) {
    RUN_TEST(test_symlink_destination_refused);
}
