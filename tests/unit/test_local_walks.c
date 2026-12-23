/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-23 */
/* Unit tests of the .hdr record and of the manifest walks of the local store (EMAIL-380). */
#include "test_helpers.h"
#include "local_store.h"
#include <stdlib.h>
#include <string.h>

static void setup_test_env(const char *home) {
    setenv("HOME", home, 1);
    unsetenv("XDG_DATA_HOME");
    local_store_init("imaps://test.example.com", "testuser");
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

    HdrRecord five = { "f", "s", "d", "L1,L2", 5, 5 };
    char *f = hdr_record_format(&five);
    ASSERT(f && strcmp(f, "f\ts\td\tL1,L2\t5") == 0, "format: the five fields");
    free(f);
    HdrRecord none = { NULL, NULL, NULL, NULL, 0, 0 };
    f = hdr_record_format(&none);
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
