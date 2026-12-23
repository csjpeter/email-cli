/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-30 */
/* Unit tests of the local store. */
#include "test_helpers.h"
#include "local_store.h"
#include "fs_util.h"
#include "raii.h"
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
#include <sys/stat.h>

/* ── Helper to set up a clean test environment ────────────────────────── */

static void setup_test_env(const char *home) {
    setenv("HOME", home, 1);
    unsetenv("XDG_DATA_HOME");
    local_store_init("imaps://test.example.com", "testuser");
}

/* ── Message store tests ─────────────────────────────────────────────── */

void test_local_msg_store(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-store-test"));

    const char *folder = "INBOX";
    const char *uid    = "0000000000000137";

    /* Pre-clean */
    unlink(TP("email-cli-store-test/.local/share/email-cli/accounts/"
           "testuser/store/INBOX/7/3/0000000000000137.eml"));

    /* 1. Not stored initially */
    ASSERT(local_msg_exists(folder, uid) == 0,
           "local_msg_exists: should be 0 before save");

    /* 2. Save and verify */
    const char *content = "From: test@example.com\r\nDate: Mon, 30 Mar 2026 12:00:00 +0000\r\n"
                          "Subject: Test\r\n\r\nHello!";
    int rc = local_msg_save(folder, uid, content, strlen(content));
    ASSERT(rc == 0, "local_msg_save: should return 0");
    ASSERT(local_msg_exists(folder, uid) == 1,
           "local_msg_exists: should be 1 after save");

    /* 3. Load and verify content */
    {
        RAII_STRING char *loaded = local_msg_load(folder, uid);
        ASSERT(loaded != NULL, "local_msg_load: should not be NULL");
        ASSERT(strcmp(loaded, content) == 0, "local_msg_load: content mismatch");
    }

    /* 4. Different UIDs are independent */
    ASSERT(local_msg_exists(folder, "0000000000000099") == 0,
           "local_msg_exists: UID 99 should not exist");

    /* 5. Reverse digit bucketing: UID 42 → 2/4/ */
    const char *c2 = "Subject: UID 42\r\n\r\nBody";
    local_msg_save(folder, "0000000000000042", c2, strlen(c2));
    ASSERT(local_msg_exists(folder, "0000000000000042") == 1,
           "local_msg_exists: UID 42 after save (bucket 2/4)");

    /* 6. UID 5 → 5/0/ (single digit pads to 0) */
    const char *c3 = "Subject: UID 5\r\n\r\nBody";
    local_msg_save(folder, "0000000000000005", c3, strlen(c3));
    ASSERT(local_msg_exists(folder, "0000000000000005") == 1,
           "local_msg_exists: UID 5 after save (bucket 5/0)");

    /* Cleanup */
    unlink(TP("email-cli-store-test/.local/share/email-cli/accounts/"
           "testuser/store/INBOX/7/3/0000000000000137.eml"));
    unlink(TP("email-cli-store-test/.local/share/email-cli/accounts/"
           "testuser/store/INBOX/2/4/0000000000000042.eml"));
    unlink(TP("email-cli-store-test/.local/share/email-cli/accounts/"
           "testuser/store/INBOX/5/0/0000000000000005.eml"));

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── Header eviction tests ───────────────────────────────────────────── */

void test_local_hdr_evict(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-hdr-evict-test"));

    const char *folder = "INBOX";

    local_hdr_save(folder, "0000000000000010", "header-10", 9);
    local_hdr_save(folder, "0000000000000020", "header-20", 9);

    ASSERT(local_hdr_exists(folder, "0000000000000010") == 1, "hdr_evict: UID 10 before");
    ASSERT(local_hdr_exists(folder, "0000000000000020") == 1, "hdr_evict: UID 20 before");

    char keep[][17] = {"0000000000000020"};
    local_hdr_evict_stale(folder, (const char (*)[17])keep, 1);

    ASSERT(local_hdr_exists(folder, "0000000000000010") == 0, "hdr_evict: UID 10 evicted");
    ASSERT(local_hdr_exists(folder, "0000000000000020") == 1, "hdr_evict: UID 20 kept");

    /* Cleanup */
    local_hdr_evict_stale(folder, NULL, 0);

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── Index tests ─────────────────────────────────────────────────────── */

void test_local_index(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-index-test"));

    const char *msg =
        "From: noreply@github.com\r\n"
        "Date: Tue, 15 Mar 2026 10:30:00 +0100\r\n"
        "Subject: Test\r\n\r\nBody";

    int rc = local_index_update("INBOX", "0000000000000042", msg);
    ASSERT(rc == 0, "local_index_update: should return 0");

    /* Verify from index exists */
    const char *from_path =
        TP("email-cli-index-test/.local/share/email-cli/accounts/"
        "testuser/index/from/github.com/noreply");
    {
        RAII_FILE FILE *fp = fopen(from_path, "r");
        ASSERT(fp != NULL, "from index file should exist");
        if (fp) {
            char line[256];
            ASSERT(fgets(line, sizeof(line), fp) != NULL,
                   "from index should have a line");
            ASSERT(strstr(line, "INBOX/0000000000000042") != NULL,
                   "from index should contain INBOX/0000000000000042");
        }
    }

    /* Verify date index exists */
    const char *date_path =
        TP("email-cli-index-test/.local/share/email-cli/accounts/"
        "testuser/index/date/2026/03/15");
    {
        RAII_FILE FILE *fp = fopen(date_path, "r");
        ASSERT(fp != NULL, "date index file should exist");
        if (fp) {
            char line[256];
            ASSERT(fgets(line, sizeof(line), fp) != NULL,
                   "date index should have a line");
            ASSERT(strstr(line, "INBOX/0000000000000042") != NULL,
                   "date index should contain INBOX/0000000000000042");
        }
    }

    /* Duplicate should not be added */
    local_index_update("INBOX", "0000000000000042", msg);
    {
        RAII_FILE FILE *fp = fopen(from_path, "r");
        int count = 0;
        char line[256];
        while (fp && fgets(line, sizeof(line), fp)) count++;
        ASSERT(count == 1, "from index should have exactly 1 entry (no dupes)");
    }

    /* Cleanup */
    if (from_path) unlink(from_path);
    if (date_path) unlink(date_path);

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/** EMAIL-295: a hostile From address never writes outside the index. */
void test_local_index_from_traversal(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-index-traversal-home"));

    const char *hostile[] = {
        "Evil <victim-file@../../../../../../../planted>",
        "Evil <../../../../../../../planted2@example.org>",
        "Evil <a/b@example.org>",
        "Evil <x@exa/mple.org>",
        "Evil <.hidden@example.org>",
        "Evil <x@.hidden.org>",
        "Evil <x@a..b.org>",
    };
    for (size_t i = 0; i < sizeof(hostile) / sizeof(hostile[0]); i++) {
        char msg[512];
        snprintf(msg, sizeof(msg), "From: %s\r\nSubject: t\r\n\r\nBody",
                 hostile[i]);
        local_index_update("INBOX", "0000000000000301", msg);
    }

    struct stat st;
    ASSERT(stat(TP("email-cli-index-traversal-home/planted"), &st) != 0,
           "traversal: nothing created at <home>/planted");
    ASSERT(stat(TP("email-cli-index-traversal-home/planted2"), &st) != 0,
           "traversal: nothing created at <home>/planted2");
    ASSERT(stat(TP("email-cli-index-traversal-home/.local/share/email-cli/"
                   "accounts/testuser/index/from/.hidden.org"), &st) != 0,
           "traversal: no dot-directory in the from index");

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── Manifest tests ──────────────────────────────────────────────────── */

/** EMAIL-296: CR/LF in a field cannot forge a row; a non-token UID is dropped. */
void test_manifest_forged_row(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-manifest-forge-test"));
    Manifest *m = calloc(1, sizeof(Manifest));
    ASSERT(m != NULL, "forge: calloc");
    manifest_upsert(m, "0000000000000007", strdup("Bob\n1:*"),
                    strdup("Hello"), strdup("2026-03-10 15:07"), 0);
    ASSERT(manifest_save("INBOX", m) == 0, "forge: save");
    manifest_free(m);
    m = manifest_load("INBOX");
    ASSERT(m != NULL && m->count == 1, "forge: exactly one row");
    ASSERT(manifest_find(m, "0000000000000007") != NULL, "forge: real uid kept");
    ASSERT(manifest_find(m, "1:*") == NULL, "forge: no 1:* row");
    manifest_free(m);

    /* a hand-written file with a forged uid is ignored on load */
    char path[512];
    snprintf(path, sizeof(path), "%s",
             TP("email-cli-manifest-forge-test/.local/share/email-cli/"
                "accounts/testuser/manifests/INBOX.tsv"));
    FILE *fp = fopen(path, "w");
    ASSERT(fp != NULL, "forge: open file");
    fputs("1:*\tA\tS\tD\t0\n0000000000000009\tA\tS\tD\t0\n", fp);
    fclose(fp);
    m = manifest_load("INBOX");
    ASSERT(m != NULL && m->count == 1, "forge: forged uid dropped on load");
    ASSERT(manifest_find(m, "0000000000000009") != NULL, "forge: valid row kept");
    manifest_free(m);
    if (old_home) setenv("HOME", old_home, 1);
}

void test_manifest(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-manifest-test"));

    /* Pre-clean */
    unlink(TP("email-cli-manifest-test/.local/share/email-cli/"
           "accounts/testuser/manifests/INBOX.tsv"));

    /* 1. Load non-existent manifest returns NULL */
    Manifest *m = manifest_load("INBOX");
    ASSERT(m == NULL, "manifest_load: NULL for missing file");

    /* 2. Create manifest, add entries, save */
    m = calloc(1, sizeof(Manifest));
    ASSERT(m != NULL, "manifest: calloc");
    manifest_upsert(m, "0000000000000042", strdup("Alice <alice@example.com>"),
                              strdup("Hello World"),
                              strdup("2024-03-15 10:00"), MSG_FLAG_UNSEEN);
    manifest_upsert(m, "0000000000000137", strdup("Bob <bob@test.org>"),
                              strdup("Re: Meeting"),
                              strdup("2024-03-16 14:30"), 0);
    ASSERT(m->count == 2, "manifest: 2 entries after upsert");

    int rc = manifest_save("INBOX", m);
    ASSERT(rc == 0, "manifest_save: returns 0");

    /* 3. Load back and verify */
    manifest_free(m);
    m = manifest_load("INBOX");
    ASSERT(m != NULL, "manifest_load: not NULL after save");
    ASSERT(m->count == 2, "manifest_load: 2 entries");

    ManifestEntry *e42 = manifest_find(m, "0000000000000042");
    ASSERT(e42 != NULL, "manifest_find: UID 42 found");
    ASSERT(strcmp(e42->from, "Alice <alice@example.com>") == 0,
           "manifest: UID 42 from correct");
    ASSERT(strcmp(e42->subject, "Hello World") == 0,
           "manifest: UID 42 subject correct");
    ASSERT(strcmp(e42->date, "2024-03-15 10:00") == 0,
           "manifest: UID 42 date correct");

    ManifestEntry *e137 = manifest_find(m, "0000000000000137");
    ASSERT(e137 != NULL, "manifest_find: UID 137 found");
    ASSERT(strcmp(e137->subject, "Re: Meeting") == 0,
           "manifest: UID 137 subject correct");

    /* 4. Upsert updates existing entry */
    manifest_upsert(m, "0000000000000042", strdup("Alice Updated"),
                           strdup("Updated Subject"),
                           strdup("2024-03-15 11:00"), 0 /* no flags */);
    ASSERT(m->count == 2, "manifest: still 2 after upsert-update");
    e42 = manifest_find(m, "0000000000000042");
    ASSERT(strcmp(e42->subject, "Updated Subject") == 0,
           "manifest: upsert updated subject");

    /* 5. manifest_find returns NULL for missing UID */
    ASSERT(manifest_find(m, "0000000000000999") == NULL,
           "manifest_find: NULL for missing UID");

    /* 6. manifest_retain keeps only specified UIDs */
    char keep[][17] = {"0000000000000137"};
    manifest_retain(m, (const char (*)[17])keep, 1);
    ASSERT(m->count == 1, "manifest_retain: 1 entry after retain");
    ASSERT(manifest_find(m, "0000000000000137") != NULL, "manifest_retain: UID 137 kept");
    ASSERT(manifest_find(m, "0000000000000042") == NULL, "manifest_retain: UID 42 removed");

    /* 7. Nested folder manifest */
    Manifest *m2 = calloc(1, sizeof(Manifest));
    manifest_upsert(m2, "0000000000000001", strdup("Test"), strdup("Nested"), strdup("2024-01-01 00:00"), 0 /* no flags */);
    ASSERT(manifest_save("munka/ai", m2) == 0, "manifest_save: nested folder");
    manifest_free(m2);
    m2 = manifest_load("munka/ai");
    ASSERT(m2 != NULL, "manifest_load: nested folder");
    ASSERT(m2->count == 1, "manifest: nested has 1 entry");
    manifest_free(m2);

    /* Cleanup */
    manifest_free(m);
    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── UI preferences tests ────────────────────────────────────────────── */

void test_ui_prefs(void) {
    char *old_home = getenv("HOME");
    setenv("HOME", TP("email-cli-ui-pref-test-home"), 1);
    unsetenv("XDG_DATA_HOME");
    unlink(TP("email-cli-ui-pref-test-home/.local/share/email-cli/ui.ini"));

    ASSERT(ui_pref_get_int("folder_view_mode", 1) == 1,
           "ui_pref_get_int: missing key should return default 1");
    ASSERT(ui_pref_get_int("folder_view_mode", 0) == 0,
           "ui_pref_get_int: missing key should return default 0");

    ASSERT(ui_pref_set_int("folder_view_mode", 0) == 0,
           "ui_pref_set_int: should return 0");
    ASSERT(ui_pref_get_int("folder_view_mode", 1) == 0,
           "ui_pref_get_int: should return stored value 0");

    ASSERT(ui_pref_set_int("folder_view_mode", 1) == 0,
           "ui_pref_set_int: overwrite should return 0");
    ASSERT(ui_pref_get_int("folder_view_mode", 0) == 1,
           "ui_pref_get_int: should return updated value 1");

    ASSERT(ui_pref_set_int("other_pref", 42) == 0,
           "ui_pref_set_int: second key should return 0");
    ASSERT(ui_pref_get_int("folder_view_mode", 0) == 1,
           "ui_pref_get_int: first key intact");
    ASSERT(ui_pref_get_int("other_pref", 0) == 42,
           "ui_pref_get_int: second key should return 42");

    ASSERT(ui_pref_get_int("no_such_key", 7) == 7,
           "ui_pref_get_int: unknown key should return default");

    unlink(TP("email-cli-ui-pref-test-home/.local/share/email-cli/ui.ini"));

    /* ui_pref_get_str / ui_pref_set_str */
    ASSERT(ui_pref_get_str("str_key") == NULL,
           "ui_pref_get_str: missing file returns NULL");

    ASSERT(ui_pref_set_str("str_key", "hello") == 0,
           "ui_pref_set_str: returns 0 on first write");
    {
        char *v = ui_pref_get_str("str_key");
        ASSERT(v != NULL, "ui_pref_get_str: returns non-NULL after set");
        ASSERT(strcmp(v, "hello") == 0, "ui_pref_get_str: value matches");
        free(v);
    }

    ASSERT(ui_pref_set_str("str_key", "world") == 0,
           "ui_pref_set_str: overwrite returns 0");
    {
        char *v = ui_pref_get_str("str_key");
        ASSERT(v != NULL, "ui_pref_get_str: overwrite non-NULL");
        ASSERT(strcmp(v, "world") == 0, "ui_pref_get_str: overwrite value matches");
        free(v);
    }

    ASSERT(ui_pref_set_str("another_key", "value2") == 0,
           "ui_pref_set_str: second key returns 0");
    {
        char *v1 = ui_pref_get_str("str_key");
        char *v2 = ui_pref_get_str("another_key");
        ASSERT(v1 && strcmp(v1, "world") == 0,  "ui_pref_get_str: first key intact");
        ASSERT(v2 && strcmp(v2, "value2") == 0, "ui_pref_get_str: second key correct");
        free(v1); free(v2);
    }

    ASSERT(ui_pref_get_str("no_such_str_key") == NULL,
           "ui_pref_get_str: unknown key returns NULL");

    unlink(TP("email-cli-ui-pref-test-home/.local/share/email-cli/ui.ini"));

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── msg delete tests ────────────────────────────────────────────────── */

void test_local_msg_delete(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-delete-test"));

    const char *folder = "INBOX";
    const char *uid    = "0000000000001000";

    /* Save then delete */
    int rc = local_msg_save(folder, uid, "test body", 9);
    ASSERT(rc == 0, "delete: save succeeded");
    ASSERT(local_msg_exists(folder, uid) == 1, "delete: exists before delete");

    int del = local_msg_delete(folder, uid);
    ASSERT(del == 0, "delete: returns 0");
    ASSERT(local_msg_exists(folder, uid) == 0, "delete: does not exist after delete");

    /* Deleting a non-existent message should not crash */
    int del2 = local_msg_delete(folder, "0000000000001001");
    ASSERT(del2 == 0, "delete: non-existent msg returns 0");

    /* Delete also removes .hdr if it exists */
    const char *uid2 = "0000000000001002";
    local_hdr_save(folder, uid2, "from\tsubject\tdate\t\t0", 20);
    ASSERT(local_hdr_exists(folder, uid2) == 1, "delete: hdr exists before delete");
    local_msg_delete(folder, uid2);
    ASSERT(local_hdr_exists(folder, uid2) == 0, "delete: hdr removed by delete");

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── index email extraction tests ────────────────────────────────────── */

void test_local_index_email_extraction(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-email-extract-test"));

    /* "Name <user@domain>" format */
    {
        const char *msg =
            "From: Alice <alice@example.com>\r\n"
            "Date: Mon, 01 Jan 2024 10:00:00 +0000\r\n"
            "Subject: Test\r\n\r\nBody";
        int rc = local_index_update("INBOX", "0000000000000201", msg);
        ASSERT(rc == 0, "email_extraction: Name<email> index_update returns 0");

        const char *from_path =
            TP("email-cli-email-extract-test/.local/share/email-cli/accounts/"
            "testuser/index/from/example.com/alice");
        RAII_FILE FILE *fp = fopen(from_path, "r");
        ASSERT(fp != NULL, "email_extraction: Name<email> from index created");
        if (fp) {
            char line[256];
            ASSERT(fgets(line, sizeof(line), fp) != NULL,
                   "email_extraction: from index has a line");
            ASSERT(strstr(line, "INBOX/0000000000000201") != NULL,
                   "email_extraction: from index contains correct ref");
        }
    }

    /* "<user@domain>" format without display name */
    {
        const char *msg2 =
            "From: <bob@test.org>\r\n"
            "Date: Tue, 02 Jan 2024 11:00:00 +0000\r\n"
            "Subject: Test2\r\n\r\nBody";
        int rc = local_index_update("INBOX", "0000000000000202", msg2);
        ASSERT(rc == 0, "email_extraction: <email> index_update returns 0");

        const char *from_path2 =
            TP("email-cli-email-extract-test/.local/share/email-cli/accounts/"
            "testuser/index/from/test.org/bob");
        RAII_FILE FILE *fp2 = fopen(from_path2, "r");
        ASSERT(fp2 != NULL, "email_extraction: <email> from index created");
    }

    /* Plain "user@domain" format */
    {
        const char *msg3 =
            "From: carol@sample.net\r\n"
            "Date: Wed, 03 Jan 2024 12:00:00 +0000\r\n"
            "Subject: Test3\r\n\r\nBody";
        int rc = local_index_update("INBOX", "0000000000000203", msg3);
        ASSERT(rc == 0, "email_extraction: plain email index_update returns 0");

        const char *from_path3 =
            TP("email-cli-email-extract-test/.local/share/email-cli/accounts/"
            "testuser/index/from/sample.net/carol");
        RAII_FILE FILE *fp3 = fopen(from_path3, "r");
        ASSERT(fp3 != NULL, "email_extraction: plain email from index created");
    }

    /* From header with no @ sign: no from index entry created (graceful skip) */
    {
        const char *msg4 =
            "From: noemail\r\n"
            "Date: Thu, 04 Jan 2024 13:00:00 +0000\r\n"
            "Subject: Test4\r\n\r\nBody";
        int rc = local_index_update("INBOX", "0000000000000204", msg4);
        ASSERT(rc == 0, "email_extraction: no-@ returns 0 (graceful)");
    }

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── trash labels tests ──────────────────────────────────────────────── */

void test_local_trash_labels(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-trash-labels-test"));

    const char *uid = "0000000000002000";
    const char *labels = "INBOX,Work,Important";

    /* Save and load */
    int rc = local_trash_labels_save(uid, labels);
    ASSERT(rc == 0, "trash_labels: save returns 0");

    RAII_STRING char *loaded = local_trash_labels_load(uid);
    ASSERT(loaded != NULL, "trash_labels: load returns non-NULL");
    ASSERT(strcmp(loaded, labels) == 0, "trash_labels: loaded value matches saved");

    /* Remove */
    local_trash_labels_remove(uid);
    RAII_STRING char *after_remove = local_trash_labels_load(uid);
    ASSERT(after_remove == NULL, "trash_labels: NULL after remove");

    /* Load non-existent returns NULL */
    RAII_STRING char *missing = local_trash_labels_load("0000000000009999");
    ASSERT(missing == NULL, "trash_labels: missing uid returns NULL");

    /* Remove non-existent should not crash */
    local_trash_labels_remove("0000000000009998");

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── gmail history id tests ──────────────────────────────────────────── */

void test_local_gmail_history(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-gmail-history-test"));

    /* Pre-clean any leftover history file from previous runs */
    unlink(TP("email-cli-gmail-history-test/.local/share/email-cli/accounts/"
           "testuser/gmail_history_id"));

    /* Load when missing returns NULL */
    RAII_STRING char *none = local_gmail_history_load();
    ASSERT(none == NULL, "gmail_history: missing returns NULL");

    /* Save and load */
    int rc = local_gmail_history_save("12345678");
    ASSERT(rc == 0, "gmail_history: save returns 0");

    RAII_STRING char *loaded = local_gmail_history_load();
    ASSERT(loaded != NULL, "gmail_history: load returns non-NULL");
    ASSERT(strcmp(loaded, "12345678") == 0, "gmail_history: loaded value matches");

    /* Overwrite with new value */
    int rc2 = local_gmail_history_save("99999999");
    ASSERT(rc2 == 0, "gmail_history: overwrite returns 0");

    RAII_STRING char *loaded2 = local_gmail_history_load();
    ASSERT(loaded2 != NULL, "gmail_history: overwrite load returns non-NULL");
    ASSERT(strcmp(loaded2, "99999999") == 0, "gmail_history: overwrite value correct");

    /* Null history id returns -1 */
    int rc3 = local_gmail_history_save(NULL);
    ASSERT(rc3 == -1, "gmail_history: NULL id returns -1");

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── local_hdr_get_labels tests ──────────────────────────────────────── */

void test_local_hdr_get_labels(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-hdr-labels-test"));

    const char *folder = "";  /* Gmail flat store uses empty folder */
    const char *uid    = "0000000000003000";

    /* Gmail .hdr format: from\tsubject\tdate\tlabels\tflags */
    const char *hdr_content = "Alice <alice@example.com>\tHello\t2024-01-01 10:00\tINBOX,Work\t1";
    int rc = local_hdr_save(folder, uid, hdr_content, strlen(hdr_content));
    ASSERT(rc == 0, "hdr_labels: save returns 0");

    RAII_STRING char *labels = local_hdr_get_labels(folder, uid);
    ASSERT(labels != NULL, "hdr_labels: get_labels returns non-NULL");
    ASSERT(strcmp(labels, "INBOX,Work") == 0, "hdr_labels: labels value correct");

    /* Non-Gmail .hdr (no labels field) → NULL */
    const char *uid2 = "0000000000003001";
    const char *hdr2 = "Bob\tSubject\tDate";  /* only 3 fields, no 4th tab */
    local_hdr_save(folder, uid2, hdr2, strlen(hdr2));
    RAII_STRING char *labels2 = local_hdr_get_labels(folder, uid2);
    ASSERT(labels2 == NULL, "hdr_labels: non-Gmail hdr returns NULL");

    /* Non-existent uid → NULL */
    RAII_STRING char *labels3 = local_hdr_get_labels(folder, "0000000000009997");
    ASSERT(labels3 == NULL, "hdr_labels: missing uid returns NULL");

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── local_flag_search tests ────────────────────────────────────────────── */

void test_local_flag_search(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-flag-search-test"));

    /* Pre-clean */
    unlink(TP("email-cli-flag-search-test/.local/share/email-cli/"
           "accounts/testuser/manifests/INBOX.tsv"));
    unlink(TP("email-cli-flag-search-test/.local/share/email-cli/"
           "accounts/testuser/manifests/Sent.tsv"));

    /* Build two manifests across two folders */
    Manifest *inbox = calloc(1, sizeof(Manifest));
    manifest_upsert(inbox, "0000000000000001", strdup("Alice"), strdup("Unread in INBOX"),
                    strdup("2024-03-01 10:00"), MSG_FLAG_UNSEEN);
    manifest_upsert(inbox, "0000000000000002", strdup("Bob"),   strdup("Read in INBOX"),
                    strdup("2024-03-02 11:00"), 0);
    manifest_save("INBOX", inbox);
    manifest_free(inbox);

    Manifest *sent = calloc(1, sizeof(Manifest));
    manifest_upsert(sent, "0000000000000003", strdup("Carol"), strdup("Flagged in Sent"),
                    strdup("2024-03-03 12:00"), MSG_FLAG_FLAGGED);
    manifest_upsert(sent, "0000000000000004", strdup("Dave"),  strdup("Unread in Sent"),
                    strdup("2024-03-04 13:00"), MSG_FLAG_UNSEEN);
    manifest_save("Sent", sent);
    manifest_free(sent);

    /* Test 1: flag_search for UNSEEN finds UID 1 (INBOX) and UID 4 (Sent) */
    SearchResult *res = NULL;
    int cnt = 0;
    int rc = local_flag_search(MSG_FLAG_UNSEEN, &res, &cnt);
    ASSERT(rc == 0,   "flag_search: returns 0");
    ASSERT(cnt == 2,  "flag_search UNSEEN: 2 results");
    int found1 = 0, found4 = 0;
    for (int i = 0; i < cnt; i++) {
        if (strcmp(res[i].uid, "0000000000000001") == 0) {
            found1 = 1;
            ASSERT(strcmp(res[i].folder, "INBOX") == 0, "flag_search: UID1 folder is INBOX");
            ASSERT(res[i].flags & MSG_FLAG_UNSEEN,       "flag_search: UID1 has UNSEEN");
        }
        if (strcmp(res[i].uid, "0000000000000004") == 0) {
            found4 = 1;
            ASSERT(strcmp(res[i].folder, "Sent") == 0,   "flag_search: UID4 folder is Sent");
        }
    }
    ASSERT(found1, "flag_search UNSEEN: UID1 found");
    ASSERT(found4, "flag_search UNSEEN: UID4 found");
    local_search_free(res, cnt);

    /* Test 2: flag_search for FLAGGED finds only UID 3 (Sent) */
    res = NULL; cnt = 0;
    local_flag_search(MSG_FLAG_FLAGGED, &res, &cnt);
    ASSERT(cnt == 1,  "flag_search FLAGGED: 1 result");
    ASSERT(strcmp(res[0].uid, "0000000000000003") == 0, "flag_search FLAGGED: UID3");
    ASSERT(strcmp(res[0].folder, "Sent") == 0,           "flag_search FLAGGED: Sent folder");
    local_search_free(res, cnt);

    /* Test 3: flag_search for both bits returns union (UID1, UID3, UID4) */
    res = NULL; cnt = 0;
    local_flag_search(MSG_FLAG_UNSEEN | MSG_FLAG_FLAGGED, &res, &cnt);
    ASSERT(cnt == 3,  "flag_search UNSEEN|FLAGGED: 3 results");
    local_search_free(res, cnt);

    /* Test 4: UID2 (read, no flags) is never returned */
    res = NULL; cnt = 0;
    local_flag_search(MSG_FLAG_UNSEEN, &res, &cnt);
    int found2 = 0;
    for (int i = 0; i < cnt; i++)
        if (strcmp(res[i].uid, "0000000000000002") == 0) found2 = 1;
    ASSERT(!found2, "flag_search: read UID2 not in UNSEEN results");
    local_search_free(res, cnt);

    /* Test 5: mask 0 means "no flag requirement", i.e. every cached message
     * across every folder — this is what the __all__ view is built on.  A
     * literal reading of `flags & 0` would return nothing, so the special
     * case has to be explicit. */
    res = NULL; cnt = 0;
    int rc0 = local_flag_search(0, &res, &cnt);
    ASSERT(rc0 == 0, "flag_search mask 0: returns 0");
    ASSERT(cnt == 4, "flag_search mask 0: all four messages");
    int seen_read = 0, seen_folders = 0;
    for (int i = 0; i < cnt; i++) {
        if (strcmp(res[i].uid, "0000000000000002") == 0) seen_read = 1;
        if (strcmp(res[i].folder, "Sent") == 0)          seen_folders = 1;
    }
    ASSERT(seen_read,    "flag_search mask 0: includes the flagless message");
    ASSERT(seen_folders, "flag_search mask 0: spans folders");
    local_search_free(res, cnt);

    /* Test 6: the aggregate manifest honours the same convention. */
    Manifest *all = manifest_load_all_with_flag(0);
    ASSERT(all != NULL,     "manifest_load_all_with_flag(0): returns a manifest");
    ASSERT(all && all->count == 4,
           "manifest_load_all_with_flag(0): every message, not none");
    manifest_free(all);

    Manifest *only_unread = manifest_load_all_with_flag(MSG_FLAG_UNSEEN);
    ASSERT(only_unread && only_unread->count == 2,
           "manifest_load_all_with_flag(UNSEEN): still filters");
    manifest_free(only_unread);

    res = NULL; cnt = 0;
    local_flag_search(MSG_FLAG_UNSEEN, &res, &cnt);
    local_search_free(res, cnt);

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

void test_manifest_count_after_flag_update(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-count-update-test"));

    /* Pre-clean */
    unlink(TP("email-cli-count-update-test/.local/share/email-cli/"
           "accounts/testuser/manifests/INBOX.tsv"));

    /* Build a manifest with 3 unread messages */
    Manifest *m = calloc(1, sizeof(Manifest));
    manifest_upsert(m, "0000000000000010", strdup("A"), strdup("Msg1"),
                    strdup("2024-01-01 08:00"), MSG_FLAG_UNSEEN);
    manifest_upsert(m, "0000000000000020", strdup("B"), strdup("Msg2"),
                    strdup("2024-01-02 09:00"), MSG_FLAG_UNSEEN);
    manifest_upsert(m, "0000000000000030", strdup("C"), strdup("Msg3"),
                    strdup("2024-01-03 10:00"), 0 /* read */);
    manifest_save("INBOX", m);

    /* Initial count: 2 unread, 0 flagged */
    int unread = -1, flagged = -1;
    manifest_count_all_flags(&unread, &flagged, NULL, NULL, NULL, NULL);
    ASSERT(unread  == 2, "count_after_update: initial unread is 2");
    ASSERT(flagged == 0, "count_after_update: initial flagged is 0");

    /* Simulate user pressing 'n' on UID 10 — mark as read */
    ManifestEntry *e = manifest_find(m, "0000000000000010");
    ASSERT(e != NULL, "count_after_update: UID10 found");
    e->flags &= ~MSG_FLAG_UNSEEN;
    manifest_save("INBOX", m);

    /* Count should now be 1 */
    manifest_count_all_flags(&unread, &flagged, NULL, NULL, NULL, NULL);
    ASSERT(unread == 1, "count_after_update: unread drops to 1 after save");

    /* Mark UID 20 as read too */
    e = manifest_find(m, "0000000000000020");
    e->flags &= ~MSG_FLAG_UNSEEN;
    manifest_save("INBOX", m);

    manifest_count_all_flags(&unread, &flagged, NULL, NULL, NULL, NULL);
    ASSERT(unread == 0, "count_after_update: unread drops to 0");

    /* Flag UID 30 */
    e = manifest_find(m, "0000000000000030");
    e->flags |= MSG_FLAG_FLAGGED;
    manifest_save("INBOX", m);

    manifest_count_all_flags(&unread, &flagged, NULL, NULL, NULL, NULL);
    ASSERT(flagged == 1, "count_after_update: flagged becomes 1");

    manifest_free(m);
    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

void test_flag_search_folder_isolation(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-flag-iso-test"));

    /* The scratch directory is new for this process, so no TSV file from an
     * earlier run can inflate cnt. */

    /* Same UID in two different folders: verify that dedup returns it only once */
    Manifest *inbox = calloc(1, sizeof(Manifest));
    manifest_upsert(inbox, "0000000000000099", strdup("X"), strdup("INBOX copy"),
                    strdup("2024-06-01 00:00"), MSG_FLAG_UNSEEN);
    manifest_save("INBOX", inbox);
    manifest_free(inbox);

    Manifest *spam = calloc(1, sizeof(Manifest));
    manifest_upsert(spam, "0000000000000099", strdup("X"), strdup("Spam copy"),
                    strdup("2024-06-01 00:00"), MSG_FLAG_UNSEEN);
    manifest_save("Spam", spam);
    manifest_free(spam);

    SearchResult *res = NULL; int cnt = 0;
    local_flag_search(MSG_FLAG_UNSEEN, &res, &cnt);
    /* Dedup: same UID across two non-empty folders → only one entry kept */
    int found99 = 0;
    const char *folder99 = NULL;
    for (int i = 0; i < cnt; i++) {
        if (strcmp(res[i].uid, "0000000000000099") == 0) {
            found99++;
            folder99 = res[i].folder;
        }
    }
    ASSERT(found99 == 1, "flag_search dedup: UID 99 appears exactly once");
    ASSERT(folder99 && (strcmp(folder99, "INBOX") == 0 || strcmp(folder99, "Spam") == 0),
           "flag_search dedup: UID 99 folder is INBOX or Spam");
    local_search_free(res, cnt);

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── local_contacts_update tests ─────────────────────────────────────── */

#define CONTACTS_PATH \
    TP("email-cli-contacts-test/.local/share/email-cli/accounts/testuser/contacts.tsv")

static void contacts_cleanup(void) { unlink(CONTACTS_PATH); }

static int contacts_count_lines(void) {
    FILE *f = fopen(CONTACTS_PATH, "r");
    if (!f) return 0;
    int n = 0; char line[512];
    while (fgets(line, sizeof(line), f)) n++;
    fclose(f);
    return n;
}

static int contacts_has_addr(const char *addr) {
    FILE *f = fopen(CONTACTS_PATH, "r");
    if (!f) return 0;
    char line[512]; int found = 0;
    while (fgets(line, sizeof(line), f)) {
        char *tab = strchr(line, '\t');
        if (tab) *tab = '\0';
        char *nl = strchr(line, '\n'); if (nl) *nl = '\0';
        if (strcasecmp(line, addr) == 0) { found = 1; break; }
    }
    fclose(f);
    return found;
}

static int contacts_get_freq(const char *addr) {
    FILE *f = fopen(CONTACTS_PATH, "r");
    if (!f) return -1;
    char line[512]; int freq = -1;
    while (fgets(line, sizeof(line), f)) {
        char copy[512]; snprintf(copy, sizeof(copy), "%s", line);
        char *t1 = strchr(copy, '\t');
        if (!t1) continue;
        *t1 = '\0';
        if (strcasecmp(copy, addr) != 0) continue;
        char *t2 = strchr(t1 + 1, '\t');
        if (t2) freq = atoi(t2 + 1);
        break;
    }
    fclose(f);
    return freq;
}

static char *contacts_get_name(const char *addr) {
    FILE *f = fopen(CONTACTS_PATH, "r");
    if (!f) return NULL;
    char line[512]; static char cname[256]; cname[0] = '\0';
    while (fgets(line, sizeof(line), f)) {
        char *t1 = strchr(line, '\t');
        if (!t1) continue;
        *t1 = '\0';
        if (strcasecmp(line, addr) != 0) continue;
        char *t2 = strchr(t1 + 1, '\t');
        if (t2) { *t2 = '\0'; snprintf(cname, sizeof(cname), "%s", t1 + 1); }
        break;
    }
    fclose(f);
    return cname[0] ? cname : NULL;
}

void test_local_contacts_update(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-contacts-test"));
    contacts_cleanup();

    /* 1. Bare address in From creates entry with freq=1 */
    local_contacts_update("alice@example.com", NULL, NULL);
    ASSERT(contacts_has_addr("alice@example.com"),
           "contacts: bare From address added");
    ASSERT(contacts_get_freq("alice@example.com") == 1,
           "contacts: initial frequency is 1");

    /* 2. Display-name form: addr extracted, name stored */
    contacts_cleanup();
    local_contacts_update("Alice Smith <alice@example.com>", NULL, NULL);
    ASSERT(contacts_has_addr("alice@example.com"),
           "contacts: addr extracted from display-name form");
    char *cn = contacts_get_name("alice@example.com");
    ASSERT(cn && strcmp(cn, "Alice Smith") == 0,
           "contacts: display name stored correctly");

    /* 3. Multiple comma-separated addresses in To */
    contacts_cleanup();
    local_contacts_update(NULL, "alice@example.com, bob@example.com", NULL);
    ASSERT(contacts_has_addr("alice@example.com"), "contacts: To addr1 added");
    ASSERT(contacts_has_addr("bob@example.com"),   "contacts: To addr2 added");
    ASSERT(contacts_count_lines() == 2,            "contacts: 2 entries total");

    /* 4. Cc addresses are also collected */
    contacts_cleanup();
    local_contacts_update(NULL, NULL, "carol@example.com");
    ASSERT(contacts_has_addr("carol@example.com"), "contacts: Cc addr added");

    /* 5. Frequency increments on repeated calls */
    contacts_cleanup();
    local_contacts_update("alice@example.com", NULL, NULL);
    local_contacts_update("alice@example.com", NULL, NULL);
    local_contacts_update("alice@example.com", NULL, NULL);
    ASSERT(contacts_get_freq("alice@example.com") == 3,
           "contacts: frequency increments to 3 on 3 calls");

    /* 6. Case-insensitive deduplication */
    contacts_cleanup();
    local_contacts_update("ALICE@EXAMPLE.COM", NULL, NULL);
    local_contacts_update("alice@example.com", NULL, NULL);
    ASSERT(contacts_count_lines() == 1,
           "contacts: case-insensitive dedup — only 1 entry");
    ASSERT(contacts_get_freq("alice@example.com") == 2,
           "contacts: case-insensitive freq increment");

    /* 7. Name updated when initially absent */
    contacts_cleanup();
    local_contacts_update("alice@example.com", NULL, NULL);
    local_contacts_update("Alice Smith <alice@example.com>", NULL, NULL);
    char *cn2 = contacts_get_name("alice@example.com");
    ASSERT(cn2 && strcmp(cn2, "Alice Smith") == 0,
           "contacts: name updated when initially missing");

    /* 8. Most frequent addr appears first in file */
    contacts_cleanup();
    local_contacts_update("bob@example.com", NULL, NULL);
    local_contacts_update("alice@example.com", NULL, NULL);
    local_contacts_update("alice@example.com", NULL, NULL);
    {
        FILE *cf = fopen(CONTACTS_PATH, "r");
        ASSERT(cf != NULL, "contacts: file exists after updates");
        if (cf) {
            char fline[256]; fline[0] = '\0';
            if (fgets(fline, sizeof(fline), cf) == NULL) fline[0] = '\0';
            fclose(cf);
            char *tab = strchr(fline, '\t'); if (tab) *tab = '\0';
            ASSERT(strcasecmp(fline, "alice@example.com") == 0,
                   "contacts: most frequent addr is first");
        }
    }

    /* 9. NULL headers are safe (no crash) */
    contacts_cleanup();
    local_contacts_update(NULL, NULL, NULL);
    ASSERT(1, "contacts: all-NULL headers do not crash");

    /* 10. Semicolon-separated addresses parsed */
    contacts_cleanup();
    local_contacts_update(NULL, "dave@example.com; eve@example.com", NULL);
    ASSERT(contacts_has_addr("dave@example.com"), "contacts: semicolon sep addr1");
    ASSERT(contacts_has_addr("eve@example.com"),  "contacts: semicolon sep addr2");

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── EMAIL-380: the Gmail .hdr record, parsed and formatted in one place ── */

void test_hdr_record_parse_and_format(void) {
    HdrRecord r;

    char full[] = "Al <a@example.org>\tHello\t2024-01-02 03:04\tINBOX,UNREAD\t9\n";
    hdr_record_parse(full, &r);
    ASSERT(r.fields == 5, "full record: five fields");
    ASSERT(strcmp(r.from, "Al <a@example.org>") == 0, "full record: from");
    ASSERT(strcmp(r.subject, "Hello") == 0, "full record: subject");
    ASSERT(strcmp(r.date, "2024-01-02 03:04") == 0, "full record: date");
    ASSERT(strcmp(r.labels, "INBOX,UNREAD") == 0, "full record: labels");
    ASSERT(r.flags == 9, "full record: flags, the line end dropped");

    char empty_lbl[] = "f\ts\td\t\t3";
    hdr_record_parse(empty_lbl, &r);
    ASSERT(r.fields == 5 && r.labels[0] == '\0' && r.flags == 3, "empty labels field");

    char no_flags[] = "f\ts\td\tINBOX\n";
    hdr_record_parse(no_flags, &r);
    ASSERT(r.fields == 4, "no flags field: four fields");
    ASSERT(strcmp(r.labels, "INBOX") == 0, "no flags field: labels without the newline");
    ASSERT(r.flags == 0, "no flags field: flags 0");

    char tab_free[] = "just a subject";
    hdr_record_parse(tab_free, &r);
    ASSERT(r.fields == 1 && strcmp(r.from, "just a subject") == 0, "tab-free text: one field");
    ASSERT(r.subject[0] == '\0' && r.date[0] == '\0' && r.labels[0] == '\0',
           "tab-free text: the other fields are empty");

    char *f = hdr_record_format("f", "s", "d", "L1,L2", 5);
    ASSERT(f && strcmp(f, "f\ts\td\tL1,L2\t5") == 0, "format: the five fields");
    free(f);
    f = hdr_record_format(NULL, NULL, NULL, NULL, 0);
    ASSERT(f && strcmp(f, "\t\t\t\t0") == 0, "format: NULL fields are empty");
    free(f);
}

/* ── EMAIL-380: every manifest walk skips the virtual __*__ manifests ───── */

void test_manifest_walks_skip_virtual_manifests(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-walk-virtual-test"));

    Manifest *real = calloc(1, sizeof(Manifest));
    manifest_upsert(real, "0000000000000001", strdup("a@example.org"),
                    strdup("walkneedle real"), strdup("2024-01-01 10:00"), MSG_FLAG_UNSEEN);
    manifest_save("INBOX", real);
    manifest_free(real);
    /* the legacy copy of the same message in a virtual manifest */
    Manifest *virt = calloc(1, sizeof(Manifest));
    manifest_upsert(virt, "0000000000000001", strdup("a@example.org"),
                    strdup("walkneedle real"), strdup("2024-01-01 10:00"), MSG_FLAG_UNSEEN);
    manifest_upsert(virt, "0000000000000002", strdup("b@example.org"),
                    strdup("walkneedle ghost"), strdup("2024-01-02 10:00"), MSG_FLAG_UNSEEN);
    manifest_save("__unread__", virt);
    manifest_free(virt);

    SearchResult *res = NULL;
    int cnt = 0;
    ASSERT(local_search("walkneedle", 0, 0, &res, &cnt) == 0, "text search: ok");
    ASSERT(cnt == 1, "text search: the virtual manifest is not walked");
    ASSERT(cnt == 1 && strcmp(res[0].folder, "INBOX") == 0, "text search: the real folder");
    local_search_free(res, cnt);

    res = NULL; cnt = 0;
    ASSERT(local_flag_search(MSG_FLAG_UNSEEN, &res, &cnt) == 0, "flag search: ok");
    ASSERT(cnt == 1, "flag search: the virtual manifest is not walked");
    local_search_free(res, cnt);

    Manifest *all = manifest_load_all_with_flag(0);
    ASSERT(all && all->count == 1, "aggregate: the virtual manifest is not walked");
    manifest_free(all);

    char **folders = NULL;
    int n = local_msg_find_folders("0000000000000002", &folders, &cnt);
    ASSERT(n == 0, "find folders: a message only in a virtual manifest is in no folder");
    local_folder_list_free(folders, cnt);

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── local_search (text/subject/from search) ──────────────────────────── */

void test_local_search(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-search-test"));

    /* Build a manifest with two messages */
    Manifest *m = calloc(1, sizeof(Manifest));
    manifest_upsert(m, "0000000000000001", strdup("alice@example.com"),
                    strdup("Hello World subject"), strdup("2024-01-01 10:00"), 0);
    manifest_upsert(m, "0000000000000002", strdup("bob@other.org"),
                    strdup("Different topic"), strdup("2024-01-02 11:00"), MSG_FLAG_UNSEEN);
    manifest_save("INBOX", m);
    manifest_free(m);

    SearchResult *res = NULL;
    int cnt = 0;

    /* scope=0: subject search — "Hello" matches UID1 */
    int rc = local_search("Hello", 0, 0, &res, &cnt);
    ASSERT(rc == 0,  "local_search subject: returns 0");
    ASSERT(cnt == 1, "local_search subject: 1 result");
    if (cnt == 1) {
        ASSERT(strcmp(res[0].uid, "0000000000000001") == 0, "local_search subject: UID1");
        ASSERT(strcmp(res[0].folder, "INBOX") == 0, "local_search subject: INBOX");
    }
    local_search_free(res, cnt);

    /* scope=0: case-insensitive */
    res = NULL; cnt = 0;
    local_search("hello", 0, 0, &res, &cnt);
    ASSERT(cnt == 1, "local_search case-insensitive: 1 result");
    local_search_free(res, cnt);

    /* scope=1: from search — "alice" matches UID1 */
    res = NULL; cnt = 0;
    local_search("alice", 1, 0, &res, &cnt);
    ASSERT(cnt == 1, "local_search from: 1 result");
    if (cnt == 1)
        ASSERT(strcmp(res[0].uid, "0000000000000001") == 0, "local_search from: UID1");
    local_search_free(res, cnt);

    /* scope=0: no match → 0 results */
    res = NULL; cnt = 0;
    local_search("ZZZNOMATCH99", 0, 0, &res, &cnt);
    ASSERT(cnt == 0, "local_search no match: 0 results");
    local_search_free(res, cnt);

    /* NULL / empty query → 0 results, no crash */
    res = NULL; cnt = 0;
    local_search(NULL, 0, 0, &res, &cnt);
    ASSERT(cnt == 0, "local_search NULL query: safe");
    res = NULL; cnt = 0;
    local_search("", 0, 0, &res, &cnt);
    ASSERT(cnt == 0, "local_search empty query: safe");

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── local_contacts_rebuild ───────────────────────────────────────────── */

void test_local_contacts_rebuild(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-rebuild-test"));

    /* Save a message header with From/To so rebuild can extract contacts */
    const char *hdr = "From: Carol <carol@rebuild.test>\r\nTo: dave@rebuild.test\r\n"
                      "Subject: Test\r\nDate: Mon, 1 Jan 2024 10:00:00 +0000\r\n";
    local_hdr_save("INBOX", "0000000000000001", hdr, strlen(hdr));

    /* Save folder list so local_contacts_rebuild can find INBOX */
    const char *flist[] = { "INBOX", NULL };
    local_folder_list_save(flist, 1, '/');

    /* Run rebuild — should not crash, creates contacts file */
    local_contacts_rebuild();

    /* Check the contacts file at the correct path for this test (not CONTACTS_PATH
     * which is hardcoded to the contacts-update test directory). */
    const char *ctacts_file =
        TP("email-cli-rebuild-test/.local/share/email-cli/accounts/testuser/contacts.tsv");
    FILE *cf = fopen(ctacts_file, "r");
    ASSERT(cf != NULL, "contacts_rebuild: contacts file created");
    int found = 0;
    char cline[256];
    while (fgets(cline, sizeof(cline), cf)) {
        if (strstr(cline, "carol@rebuild.test")) { found = 1; break; }
    }
    fclose(cf);
    ASSERT(found, "contacts_rebuild: From addr present");

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── local_pending_append_* ───────────────────────────────────────────── */

void test_local_pending_append(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-pending-append-test"));
    /* Remove leftover from previous test runs */
    unlink(TP("email-cli-pending-append-test/.local/share/email-cli/accounts/testuser/pending_appends.tsv"));

    int rc1 = local_pending_append_add("Sent",   "0000000000000042");
    int rc2 = local_pending_append_add("Drafts", "0000000000000043");
    ASSERT(rc1 == 0, "pending_append_add: first entry ok");
    ASSERT(rc2 == 0, "pending_append_add: second entry ok");

    int cnt = 0;
    PendingAppend *pa = local_pending_append_load(&cnt);
    ASSERT(cnt == 2, "pending_append_load: 2 entries");
    if (cnt >= 2) {
        ASSERT(strcmp(pa[0].folder, "Sent")   == 0, "pending_append: first folder");
        ASSERT(strcmp(pa[0].uid, "0000000000000042") == 0, "pending_append: first uid");
        ASSERT(strcmp(pa[1].folder, "Drafts") == 0, "pending_append: second folder");
    }
    free(pa);

    local_pending_append_remove("Sent", "0000000000000042");
    cnt = 0;
    pa = local_pending_append_load(&cnt);
    ASSERT(cnt == 1, "pending_append_remove: 1 entry left");
    if (cnt == 1)
        ASSERT(strcmp(pa[0].folder, "Drafts") == 0, "pending_append_remove: Drafts left");
    free(pa);

    /* no crash on removing non-existent entry */
    local_pending_append_remove("INBOX", "0000000000000099");

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── local_pending_fetch_* ────────────────────────────────────────────── */

void test_local_pending_fetch(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-pending-fetch-test"));

    ASSERT(local_pending_fetch_count() == 0, "pending_fetch: initially 0");

    local_pending_fetch_add("0000000000000010");
    local_pending_fetch_add("0000000000000011");
    ASSERT(local_pending_fetch_count() == 2, "pending_fetch_add: count 2");

    int cnt = 0;
    char (*uids)[17] = local_pending_fetch_load(&cnt);
    ASSERT(cnt == 2, "pending_fetch_load: 2 entries");
    free(uids);

    local_pending_fetch_remove("0000000000000010");
    ASSERT(local_pending_fetch_count() == 1, "pending_fetch_remove: count 1");

    local_pending_fetch_clear();
    ASSERT(local_pending_fetch_count() == 0, "pending_fetch_clear: count 0");

    local_pending_fetch_add(NULL);
    ASSERT(local_pending_fetch_count() == 0, "pending_fetch_add NULL: safe");

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── local_save_outgoing ──────────────────────────────────────────────── */

void test_local_save_outgoing(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-outgoing-test"));
    /* Remove leftover from previous test runs */
    unlink(TP("email-cli-outgoing-test/.local/share/email-cli/accounts/testuser/pending_appends.tsv"));

    const char *msg = "From: me@test.local\r\nTo: you@test.local\r\n"
                      "Subject: test outgoing\r\n\r\nHello!\r\n";
    size_t mlen = strlen(msg);

    int rc = local_save_outgoing("Sent", msg, mlen);
    ASSERT(rc == 0, "local_save_outgoing: returns 0");

    int cnt = 0;
    PendingAppend *pa = local_pending_append_load(&cnt);
    ASSERT(cnt == 1, "local_save_outgoing: pending append queued");
    if (cnt == 1)
        ASSERT(strcmp(pa[0].folder, "Sent") == 0, "local_save_outgoing: Sent folder");
    free(pa);

    /* NULL folder should not crash */
    local_save_outgoing(NULL, msg, mlen);

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

void test_manifest_dmarc_flags(void) {
    char *old_home = getenv("HOME");
    setup_test_env(TP("email-cli-dmarc-manifest-test"));

    unlink(TP("email-cli-dmarc-manifest-test/.local/share/email-cli/"
           "accounts/testuser/manifests/INBOX.tsv"));

    Manifest *m = calloc(1, sizeof(Manifest));
    ASSERT(m != NULL, "dmarc manifest: calloc");

    /* 1. DMARC pass + checked */
    manifest_upsert(m, "0000000000000001", strdup("Alice"), strdup("Pass msg"),
                    strdup("2025-01-01 10:00"),
                    MSG_FLAG_DMARC_PASS | MSG_FLAG_DMARC_CHECKED);
    /* 2. DMARC fail + checked */
    manifest_upsert(m, "0000000000000002", strdup("Bob"), strdup("Fail msg"),
                    strdup("2025-01-02 10:00"),
                    MSG_FLAG_DMARC_FAIL | MSG_FLAG_DMARC_CHECKED);
    /* 3. Checked but no pass/fail (no Authentication-Results in header) */
    manifest_upsert(m, "0000000000000003", strdup("Carol"), strdup("No AR msg"),
                    strdup("2025-01-03 10:00"),
                    MSG_FLAG_DMARC_CHECKED);
    /* 4. Combined: UNSEEN + DMARC_PASS + DMARC_CHECKED */
    manifest_upsert(m, "0000000000000004", strdup("Dave"), strdup("Unread pass"),
                    strdup("2025-01-04 10:00"),
                    MSG_FLAG_UNSEEN | MSG_FLAG_DMARC_PASS | MSG_FLAG_DMARC_CHECKED);
    /* 5. PASS and FAIL not set simultaneously: only PASS wins */
    manifest_upsert(m, "0000000000000005", strdup("Eve"), strdup("Pass checked"),
                    strdup("2025-01-05 10:00"),
                    MSG_FLAG_DMARC_PASS | MSG_FLAG_DMARC_CHECKED | MSG_FLAG_FLAGGED);

    ASSERT(manifest_save("INBOX", m) == 0, "dmarc manifest: save succeeds");
    manifest_free(m);

    m = manifest_load("INBOX");
    ASSERT(m != NULL, "dmarc manifest: load not NULL");
    ASSERT(m->count == 5, "dmarc manifest: 5 entries");

    ManifestEntry *e1 = manifest_find(m, "0000000000000001");
    ASSERT(e1 != NULL, "dmarc manifest: UID1 found");
    ASSERT( (e1->flags & MSG_FLAG_DMARC_PASS),    "dmarc manifest: UID1 DMARC_PASS set");
    ASSERT( (e1->flags & MSG_FLAG_DMARC_CHECKED), "dmarc manifest: UID1 DMARC_CHECKED set");
    ASSERT(!(e1->flags & MSG_FLAG_DMARC_FAIL),    "dmarc manifest: UID1 DMARC_FAIL clear");

    ManifestEntry *e2 = manifest_find(m, "0000000000000002");
    ASSERT(e2 != NULL, "dmarc manifest: UID2 found");
    ASSERT( (e2->flags & MSG_FLAG_DMARC_FAIL),    "dmarc manifest: UID2 DMARC_FAIL set");
    ASSERT( (e2->flags & MSG_FLAG_DMARC_CHECKED), "dmarc manifest: UID2 DMARC_CHECKED set");
    ASSERT(!(e2->flags & MSG_FLAG_DMARC_PASS),    "dmarc manifest: UID2 DMARC_PASS clear");

    ManifestEntry *e3 = manifest_find(m, "0000000000000003");
    ASSERT(e3 != NULL, "dmarc manifest: UID3 found");
    ASSERT( (e3->flags & MSG_FLAG_DMARC_CHECKED), "dmarc manifest: UID3 DMARC_CHECKED set");
    ASSERT(!(e3->flags & MSG_FLAG_DMARC_PASS),    "dmarc manifest: UID3 DMARC_PASS clear");
    ASSERT(!(e3->flags & MSG_FLAG_DMARC_FAIL),    "dmarc manifest: UID3 DMARC_FAIL clear");

    ManifestEntry *e4 = manifest_find(m, "0000000000000004");
    ASSERT(e4 != NULL, "dmarc manifest: UID4 found");
    ASSERT( (e4->flags & MSG_FLAG_UNSEEN),        "dmarc manifest: UID4 UNSEEN set");
    ASSERT( (e4->flags & MSG_FLAG_DMARC_PASS),    "dmarc manifest: UID4 DMARC_PASS set");
    ASSERT( (e4->flags & MSG_FLAG_DMARC_CHECKED), "dmarc manifest: UID4 DMARC_CHECKED set");

    ManifestEntry *e5 = manifest_find(m, "0000000000000005");
    ASSERT(e5 != NULL, "dmarc manifest: UID5 found");
    ASSERT( (e5->flags & MSG_FLAG_FLAGGED),       "dmarc manifest: UID5 FLAGGED set");
    ASSERT( (e5->flags & MSG_FLAG_DMARC_PASS),    "dmarc manifest: UID5 DMARC_PASS set");
    ASSERT( (e5->flags & MSG_FLAG_DMARC_CHECKED), "dmarc manifest: UID5 DMARC_CHECKED set");

    manifest_free(m);

    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
}

/* ── Cross-folder UID lookup ─────────────────────────────────────────── */

/* The lookup enumerates manifests, so a folder only counts once it has one —
 * mirror what a real sync produces. */
static void ff_add(const char *folder, const char *uid, const char *body) {
    local_msg_save(folder, uid, body, strlen(body));
    const char *base = TP("email-cli-find-folders-test/.local/share/"
                       "email-cli/accounts/testuser/manifests");
    fs_mkdir_p(base, 0700);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.tsv", base, folder);
    FILE *f = fopen(path, "w");
    ASSERT(f != NULL, "find_folders fixture: manifest must be writable");
    if (f) {
        fprintf(f, "%s\ta@x\tS\t2024-01-01 10:00\t0\n", uid);
        fclose(f);
    }
}

void test_local_msg_find_folders(void) {
    /* The scratch directory is new for this process: the tree starts empty. */
    setup_test_env(TP("email-cli-find-folders-test"));

    const char *uid  = "0000000000000837";
    const char *body = "From: a@x\r\nSubject: S\r\n\r\nb";

    /* Not stored anywhere yet. */
    char **f = NULL; int n = -1;
    local_msg_find_folders(uid, &f, &n);
    ASSERT(n == 0, "find_folders: 0 when the UID is nowhere");
    ASSERT(f == NULL, "find_folders: no list when the UID is nowhere");

    /* One folder — the caller needs no --folder. */
    ff_add("vasarlas", uid, body);
    local_msg_find_folders(uid, &f, &n);
    ASSERT(n == 1, "find_folders: 1 for a single-folder UID");
    ASSERT(n == 1 && strcmp(f[0], "vasarlas") == 0, "find_folders: names that folder");
    local_folder_list_free(f, n); f = NULL;

    /* Several folders — every candidate is reported, sorted, so the message
     * and the caller's choice do not depend on readdir order. */
    ff_add("Trash", uid, body);
    ff_add("Archive", uid, body);
    local_msg_find_folders(uid, &f, &n);
    ASSERT(n == 3, "find_folders: 3 when three folders hold the UID");
    ASSERT(n == 3 && strcmp(f[0], "Archive") == 0, "find_folders: sorted, Archive first");
    ASSERT(n == 3 && strcmp(f[1], "Trash") == 0,   "find_folders: sorted, Trash second");
    ASSERT(n == 3 && strcmp(f[2], "vasarlas") == 0, "find_folders: sorted, vasarlas last");
    local_folder_list_free(f, n); f = NULL;

    /* RFC 3501: INBOX is case-insensitive, so "Inbox" and "INBOX" are one
     * mailbox and must not look like two conflicting locations. */
    ff_add("INBOX", uid, body);
    ff_add("Inbox", uid, body);
    local_msg_find_folders(uid, &f, &n);
    ASSERT(n == 4, "find_folders: Inbox/INBOX counted once, not twice");
    int inbox_seen = 0;
    for (int i = 0; i < n; i++)
        if (strcasecmp(f[i], "INBOX") == 0) inbox_seen++;
    ASSERT(inbox_seen == 1, "find_folders: exactly one INBOX entry");
    local_folder_list_free(f, n); f = NULL;

    /* A NULL/empty UID must not report matches. */
    local_msg_find_folders("", &f, &n);
    ASSERT(n == 0, "find_folders: empty UID yields nothing");
    local_msg_find_folders(NULL, &f, &n);
    ASSERT(n == 0, "find_folders: NULL UID yields nothing");

    /* Freeing an empty list is a no-op, not a crash. */
    local_folder_list_free(NULL, 0);
}

/* ── local_search: the Gmail cache has no manifests to walk ───────────── */

void test_local_search_gmail(void) {
    setup_test_env(TP("email-cli-gsearch-test"));

    /* What gmail_sync leaves on disk: one .eml per message in the flat store
     * (empty folder name) and a TSV .hdr record beside it —
     * from \t subject \t date \t labels \t flags.  No manifest anywhere. */
    const char *eml1 =
        "From: alice@example.com\r\nTo: team@corp.example\r\n"
        "Subject: Invoice 2024\r\n\r\nThe boiler pump is on its way.\r\n";
    const char *eml2 =
        "From: bob@other.org\r\nTo: nobody@corp.example\r\n"
        "Subject: Weekly report\r\n\r\nNothing of note this week.\r\n";
    local_msg_save("", "0000000000000001", eml1, strlen(eml1));
    local_msg_save("", "0000000000000002", eml2, strlen(eml2));
    const char *hdr1 = "alice@example.com\tInvoice 2024\t2024-01-01 10:00\tINBOX,UNREAD\t1";
    const char *hdr2 = "bob@other.org\tWeekly report\t2024-01-02 11:00\tINBOX\t0";
    local_hdr_save("", "0000000000000001", hdr1, strlen(hdr1));
    local_hdr_save("", "0000000000000002", hdr2, strlen(hdr2));

    SearchResult *res = NULL;
    int cnt = 0;

    /* The regression guard: in IMAP mode this store is invisible, because
     * the manifest directory it walks does not exist. */
    ASSERT(local_search("Invoice", 0, 0, &res, &cnt) == 0,
           "gmail search: IMAP mode returns cleanly");
    ASSERT(cnt == 0, "gmail search: IMAP mode finds nothing without manifests");
    local_search_free(res, cnt); res = NULL; cnt = 0;

    /* Subject comes from the .hdr record. */
    ASSERT(local_search("Invoice", 0, 1, &res, &cnt) == 0, "gmail subject: returns 0");
    ASSERT(cnt == 1, "gmail subject: exactly one match");
    if (cnt == 1) {
        ASSERT(strcmp(res[0].uid, "0000000000000001") == 0, "gmail subject: right UID");
        ASSERT(strcmp(res[0].subject, "Invoice 2024") == 0, "gmail subject: subject filled");
        ASSERT(strcmp(res[0].from, "alice@example.com") == 0, "gmail subject: from filled");
        ASSERT(strcmp(res[0].date, "2024-01-01 10:00") == 0, "gmail subject: date filled");
        ASSERT(res[0].flags == 1, "gmail subject: flags decoded from the record");
        /* Only the first label, so a listing can name one place per row. */
        ASSERT(strcmp(res[0].folder, "INBOX") == 0, "gmail subject: first label only");
    }
    local_search_free(res, cnt); res = NULL; cnt = 0;

    /* From scope, same source. */
    ASSERT(local_search("other.org", 1, 1, &res, &cnt) == 0, "gmail from: returns 0");
    ASSERT(cnt == 1, "gmail from: one match");
    if (cnt == 1)
        ASSERT(strcmp(res[0].uid, "0000000000000002") == 0, "gmail from: right UID");
    local_search_free(res, cnt); res = NULL; cnt = 0;

    /* To and body need the .eml — the .hdr has neither. */
    ASSERT(local_search("team@corp", 2, 1, &res, &cnt) == 0, "gmail to: returns 0");
    ASSERT(cnt == 1, "gmail to: matches the To header from the .eml");
    local_search_free(res, cnt); res = NULL; cnt = 0;

    ASSERT(local_search("boiler pump", 3, 1, &res, &cnt) == 0, "gmail body: returns 0");
    ASSERT(cnt == 1, "gmail body: matches decoded body text");
    if (cnt == 1)
        ASSERT(strcmp(res[0].uid, "0000000000000001") == 0, "gmail body: right UID");
    local_search_free(res, cnt); res = NULL; cnt = 0;

    /* Case-insensitive, like the IMAP path. */
    ASSERT(local_search("INVOICE", 0, 1, &res, &cnt) == 0, "gmail case: returns 0");
    ASSERT(cnt == 1, "gmail case: match is case-insensitive");
    local_search_free(res, cnt); res = NULL; cnt = 0;

    /* No match, and empty queries, must stay quiet. */
    ASSERT(local_search("ZZZNOSUCHTEXT", 0, 1, &res, &cnt) == 0, "gmail miss: returns 0");
    ASSERT(cnt == 0, "gmail miss: no results");
    local_search_free(res, cnt); res = NULL; cnt = 0;
    ASSERT(local_search("", 0, 1, &res, &cnt) == 0, "gmail empty query: returns 0");
    ASSERT(cnt == 0, "gmail empty query: no results");
    ASSERT(local_search(NULL, 0, 1, &res, &cnt) == 0, "gmail NULL query: returns 0");
    ASSERT(cnt == 0, "gmail NULL query: no results");
}

/* EMAIL-239: a store failure carries the operation, the path and the errno text. */
void test_local_store_error_text(void) {
    const char *home = TP("email-cli-store-err-home");
    setenv("HOME", home, 1);
    unsetenv("XDG_DATA_HOME");
    fs_mkdir_p(TP("email-cli-store-err-home/.local/share/email-cli"), 0700);
    chmod(TP("email-cli-store-err-home/.local/share/email-cli"), 0500);

    int rc = local_store_init("imaps://test.example.com", "erruser");
    ASSERT(rc == -1, "local_store_init: unwritable data dir returns -1");
    const char *e = local_store_last_error();
    ASSERT(strstr(e, "cannot create directory") != NULL &&
           strstr(e, "erruser") != NULL && strstr(e, "Permission denied") != NULL,
           "local_store_init: error names the directory and the errno text");
    chmod(TP("email-cli-store-err-home/.local/share/email-cli"), 0700);

    ASSERT(local_store_init("imaps://test.example.com", "erruser") == 0,
           "local_store_init: succeeds once the directory is writable");
    ASSERT(local_store_last_error()[0] == '\0', "a successful init clears the error text");

    /* A file where the bucket directory should be. */
    fs_mkdir_p(TP("email-cli-store-err-home/.local/share/email-cli/accounts/erruser"), 0700);
    FILE *fp = fopen(TP("email-cli-store-err-home/.local/share/email-cli/accounts/erruser/store"), "w");
    if (fp) fclose(fp);
    rc = local_msg_save("INBOX", "42", "x", 1);
    ASSERT(rc == -1, "local_msg_save: blocked bucket returns -1");
    ASSERT(strstr(local_store_last_error(), "cannot create directory") != NULL &&
           strstr(local_store_last_error(), "store/INBOX") != NULL,
           "local_msg_save: error names the bucket directory");
    unlink(TP("email-cli-store-err-home/.local/share/email-cli/accounts/erruser/store"));
}
