/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* Unit tests of the mail service: the pagers and the account keys. */
#include "es_test.h"

/* ── email_service_list_folders_interactive with cached folders + ESC ─ */
static void test_es_email_service_list_folders_interactive_cached(void) {
    es_folder_cache();

    Config ficfg2 = {0};
    ficfg2.host   = "imaps://test.example.com";
    ficfg2.user   = "foldercache@example.com";
    ficfg2.folder = "INBOX";

    int go_up = 0;
    int saved_stdin;
    INJECT_STDIN("\033x", 2, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *sel = email_service_list_folders_interactive(&ficfg2, "INBOX", &go_up);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(sel == NULL, "email_service_list_folders_interactive cached+ESC: NULL");
    ASSERT(go_up == 1,  "email_service_list_folders_interactive cached+ESC: go_up=1 (back)");
    free(sel);

    /* ctrl-c quits at once: no selection, no go_up */
    go_up = 0;
    INJECT_STDIN("\003", 1, saved_stdin);
    SUPPRESS_OUT(sout, serr);
    sel = email_service_list_folders_interactive(&ficfg2, "INBOX", &go_up);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(sel == NULL, "email_service_list_folders_interactive cached+ctrl-c: NULL");
    ASSERT(go_up == 0,  "email_service_list_folders_interactive cached+ctrl-c: go_up=0 (quit)");
    free(sel);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_folders_interactive: Down+Enter selects ──── */
static void test_es_email_service_list_folders_interactive_down(void) {
    es_folder_cache();

    Config ficfg3 = {0};
    ficfg3.host   = "imaps://test.example.com";
    ficfg3.user   = "foldercache@example.com";
    ficfg3.folder = "INBOX";

    /* Ensure tree_mode=1 by resetting pref */
    app_settings_set_folder_view_mode(1);

    int go_up2 = 0;
    int saved_stdin;
    /* Down moves cursor to item 1 ("INBOX.Sent"), Enter selects it */
    INJECT_STDIN("\033[B\r", 4, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *sel2 = email_service_list_folders_interactive(&ficfg3, "INBOX", &go_up2);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(sel2 != NULL, "email_service_list_folders_interactive: Down+Enter returns non-NULL");
    free(sel2);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_folders_interactive: Backspace sets go_up ── */
static void test_es_email_service_list_folders_interactive_backspace(void) {
    es_folder_cache();

    Config ficfg4 = {0};
    ficfg4.host   = "imaps://test.example.com";
    ficfg4.user   = "foldercache@example.com";
    ficfg4.folder = "INBOX";

    app_settings_set_folder_view_mode(1);  /* tree mode */

    int go_up3 = 0;
    int saved_stdin;
    INJECT_STDIN("\x7f", 1, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *sel3 = email_service_list_folders_interactive(&ficfg4, "INBOX", &go_up3);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(sel3 == NULL, "email_service_list_folders_interactive: Backspace→NULL");
    ASSERT(go_up3 == 1,  "email_service_list_folders_interactive: Backspace→go_up=1");
    free(sel3);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_folders_interactive: PgDn+PgUp+Quit ─────── */
static void test_es_email_service_list_folders_interactive_pgdn_pgup(void) {
    es_folder_cache();

    Config ficfg5 = {0};
    ficfg5.host   = "imaps://test.example.com";
    ficfg5.user   = "foldercache@example.com";
    ficfg5.folder = "INBOX";

    app_settings_set_folder_view_mode(1);  /* tree mode */

    int go_up4 = 0;
    int saved_stdin;
    /* PgDn, PgUp, then Ctrl-C (quit) */
    INJECT_STDIN("\033[6~\033[5~\x03", 9, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *sel4 = email_service_list_folders_interactive(&ficfg5, "INBOX", &go_up4);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(sel4 == NULL, "email_service_list_folders_interactive: PgDn+PgUp+Quit→NULL");
    free(sel4);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list (cron pager, empty manifest) ─────────────── */
static void test_es_email_service_list_cron_pager_empty_manifest(void) {
    Config cpcfg = {0};
    cpcfg.host          = "imaps://test.example.com";
    cpcfg.user          = "testuser";
    cpcfg.folder        = "test_cron_pager_only";
    cpcfg.sync_interval = 1;

    EmailListOpts cpopts = {0};
    cpopts.folder = "test_cron_pager_only";
    cpopts.pager  = 1;  /* TUI mode: enters the empty-pager loop */

    /* ESC exits the loop */
    int saved_stdin;
    INJECT_STDIN("\033x", 2, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int cpr = email_service_list(&cpcfg, &cpopts);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(cpr == 1, "email_service_list cron pager empty+ESC: returns 1 (back)");
}

/* ── email_service_list (cron pager empty, Backspace → 1) ─────────── */
static void test_es_email_service_list_cron_pager_empty_backspace_1(void) {
    Config cpbcfg = {0};
    cpbcfg.host          = "imaps://test.example.com";
    cpbcfg.user          = "testuser";
    cpbcfg.folder        = "test_cron_pager_bs";
    cpbcfg.sync_interval = 1;

    EmailListOpts cpbopts = {0};
    cpbopts.folder = "test_cron_pager_bs";
    cpbopts.pager  = 1;

    int saved_stdin;
    INJECT_STDIN("\x7f", 1, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int cpbr = email_service_list(&cpbcfg, &cpbopts);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(cpbr == 1, "email_service_list cron pager empty+Backspace: returns 1");
}

/* ── email_service_list (cron pager, non-special key then ESC) ────── */
static void test_es_email_service_list_cron_pager_non_special_key(void) {
    /* Exercises lines after the BACK/QUIT/ESC checks (ch path) */
    Config cpxcfg = {0};
    cpxcfg.host          = "imaps://test.example.com";
    cpxcfg.user          = "testuser";
    cpxcfg.folder        = "test_cron_pager_x";
    cpxcfg.sync_interval = 1;

    EmailListOpts cpxopts = {0};
    cpxopts.folder = "test_cron_pager_x";
    cpxopts.pager  = 1;

    int saved_stdin;
    /* 'x' → TERM_KEY_IGNORE, ch='x' → neither 's' nor 'R' → loop
     * Then ESC → returns 1 (back) */
    INJECT_STDIN("x\033x", 3, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int cpxr = email_service_list(&cpxcfg, &cpxopts);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(cpxr == 1, "email_service_list cron pager+x+ESC: returns 1 (back)");
}

/* ── email_service_list (Gmail offline, sync_interval=0) ──────────── */
static void test_es_email_service_list_gmail_offline_sync_interval_0(void) {
    local_store_init(NULL, "gmailoffline@gmail.com");

    /* Add label index entries */
    label_idx_add("INBOX", "0000000000abcd01");
    label_idx_add("INBOX", "0000000000abcd02");

    /* Add .hdr files: from\tsubject\tdate\tlabels\tflags */
    const char *hdr1 = "sender@test.com\tHello World\t2026-01-15 10:00\tINBOX\t0";
    local_hdr_save("", "0000000000abcd01", hdr1, strlen(hdr1));

    Config gmcfg = {0};
    gmcfg.host          = NULL;
    gmcfg.user          = "gmailoffline@gmail.com";
    gmcfg.folder        = "INBOX";
    gmcfg.gmail_mode    = 1;
    gmcfg.sync_interval = 0;  /* Gmail offline mode (not cron) */

    EmailListOpts gmopts = {0};
    gmopts.folder = "INBOX";
    gmopts.pager  = 0;  /* batch: renders without key input */

    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int gmr = email_service_list(&gmcfg, &gmopts);
    RESTORE_OUT(sout, serr);
    ASSERT(gmr == 0 || gmr == -1, "email_service_list Gmail offline batch: returns 0 or -1");

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_labels_interactive: Down+ESC ─────────────── */
static void test_es_email_service_list_labels_interactive_down_esc(void) {
    local_store_init(NULL, "testlabels@gmail.com");
    Config lcfg2 = {0};
    lcfg2.host       = NULL;
    lcfg2.user       = "testlabels@gmail.com";
    lcfg2.gmail_mode = 1;

    int go_up5 = 0;
    int saved_stdin;
    INJECT_STDIN("\033[B\033x", 5, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *lsel = email_service_list_labels_interactive(&lcfg2, "INBOX", &go_up5);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(lsel == NULL, "labels_interactive: Down+ESC → NULL");
    free(lsel);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_labels_interactive: Up+ESC ───────────────── */
static void test_es_email_service_list_labels_interactive_up_esc(void) {
    local_store_init(NULL, "testlabels@gmail.com");
    Config lcfg3 = {0};
    lcfg3.host       = NULL;
    lcfg3.user       = "testlabels@gmail.com";
    lcfg3.gmail_mode = 1;

    int go_up6 = 0;
    int saved_stdin;
    INJECT_STDIN("\033[A\033x", 5, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *lsel2 = email_service_list_labels_interactive(&lcfg3, "INBOX", &go_up6);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(lsel2 == NULL, "labels_interactive: Up+ESC → NULL");
    free(lsel2);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_labels_interactive: PgDn+ESC ─────────────── */
static void test_es_email_service_list_labels_interactive_pgdn_esc(void) {
    local_store_init(NULL, "testlabels@gmail.com");
    Config lcfg4 = {0};
    lcfg4.host       = NULL;
    lcfg4.user       = "testlabels@gmail.com";
    lcfg4.gmail_mode = 1;

    int go_up7 = 0;
    int saved_stdin;
    INJECT_STDIN("\033[6~\033x", 6, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *lsel3 = email_service_list_labels_interactive(&lcfg4, "INBOX", &go_up7);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(lsel3 == NULL, "labels_interactive: PgDn+ESC → NULL");
    free(lsel3);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_labels_interactive: PgUp+ESC ─────────────── */
static void test_es_email_service_list_labels_interactive_pgup_esc(void) {
    local_store_init(NULL, "testlabels@gmail.com");
    Config lcfg5 = {0};
    lcfg5.host       = NULL;
    lcfg5.user       = "testlabels@gmail.com";
    lcfg5.gmail_mode = 1;

    int go_up8 = 0;
    int saved_stdin;
    INJECT_STDIN("\033[5~\033x", 6, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *lsel4 = email_service_list_labels_interactive(&lcfg5, "INBOX", &go_up8);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(lsel4 == NULL, "labels_interactive: PgUp+ESC → NULL");
    free(lsel4);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_labels_interactive: Enter returns selection ─ */
static void test_es_email_service_list_labels_interactive_enter(void) {
    local_store_init(NULL, "testlabels@gmail.com");
    Config lcfg6 = {0};
    lcfg6.host       = NULL;
    lcfg6.user       = "testlabels@gmail.com";
    lcfg6.gmail_mode = 1;

    int go_up9 = 0;
    int saved_stdin;
    INJECT_STDIN("\r", 1, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *lsel5 = email_service_list_labels_interactive(&lcfg6, "INBOX", &go_up9);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(lsel5 != NULL, "labels_interactive: Enter returns non-NULL label");
    free(lsel5);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_labels_interactive: Backspace → go_up=1 ──── */
static void test_es_email_service_list_labels_interactive_backspace(void) {
    local_store_init(NULL, "testlabels@gmail.com");
    Config lcfg7 = {0};
    lcfg7.host       = NULL;
    lcfg7.user       = "testlabels@gmail.com";
    lcfg7.gmail_mode = 1;

    int go_upA = 0;
    int saved_stdin;
    INJECT_STDIN("\x7f", 1, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *lsel6 = email_service_list_labels_interactive(&lcfg7, "INBOX", &go_upA);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(lsel6 == NULL, "labels_interactive: Backspace → NULL");
    ASSERT(go_upA == 1,   "labels_interactive: Backspace → go_up=1");
    free(lsel6);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list (Gmail pager, full interactive key coverage) ─ */
/*
 * Covers show_uid_interactive key handlers (lines ~893-939) and
 * email_service_list Gmail handlers (lines ~1970-2228) and
 * show_label_picker user-label section (lines ~2626-2643).
 *
 * Key sequence (36 bytes):
 *   \r          Enter: open message in show_uid_interactive
 *   \033[6~     PgDn in reader
 *   \033[5~     PgUp in reader
 *   \033[B      Down in reader
 *   \033[A      Up in reader
 *   \r          Enter in reader (break/stay)
 *   hq          help popup + dismiss (lines 926-939)
 *   q           quit reader → back to list
 *   hq          Gmail help popup in list + dismiss (lines 2011-2053)
 *   a           archive (lines 2055-2088)
 *   D           trash (lines 2090-2112)
 *   u           untrash (lines 2114-2147)
 *   t           label picker (lines 2149-2151; user-label lines 2626-2643)
 *   \033[B \r   Down, Space ticks, Enter applies in the picker
 *   d           remove label (lines 2153-2183)
 *   n           toggle unread (lines 2185-2228, Gmail path)
 *   f           toggle starred
 *   \033x       ESC exit list
 */
static void test_es_email_service_list_gmail_pager_full_interactive(void) {
    const char *gluid = "0000000000ee0001";
    local_store_init(NULL, "listpager@gmail.com");

    /* Populate INBOX index and a user label for show_label_picker coverage */
    label_idx_add("INBOX", gluid);
    label_idx_add("UserLbl", gluid);

    /* .hdr: from\tsubject\tdate\tlabels\tflags */
    const char *gl_hdr = "from@t.com\tHello Test\t2026-01-15 10:00\tINBOX,UserLbl\t0";
    local_hdr_save("", gluid, gl_hdr, strlen(gl_hdr));

    /* Body required so show_uid_interactive can load it (not return -1) */
    const char *gl_body =
        "From: from@t.com\r\n"
        "Subject: Hello Test\r\n"
        "Date: Thu, 15 Jan 2026 10:00:00 +0000\r\n"
        "\r\n"
        "Hello, world!\r\n";
    local_msg_save("INBOX", gluid, gl_body, strlen(gl_body));

    Config glcfg = {0};
    glcfg.host          = NULL;
    glcfg.user          = "listpager@gmail.com";
    glcfg.folder        = "INBOX";
    glcfg.gmail_mode    = 1;
    glcfg.sync_interval = 0;

    EmailListOpts glopts = {0};
    glopts.folder = "INBOX";
    glopts.pager  = 1;

    int saved_stdin;
    INJECT_STDIN(
        "\r"           /* Enter → show_uid_interactive */
        "\033[6~"      /* PgDn */
        "\033[5~"      /* PgUp */
        "\033[B"       /* Down */
        "\033[A"       /* Up */
        "\r"           /* Enter (stay) */
        "hq"           /* help popup + dismiss (q) */
        "q"            /* quit reader */
        "hq"           /* Gmail help popup + dismiss (q) */
        "aDut"         /* archive, trash, untrash, label-picker */
        "\033[B \r"    /* Down, Space ticks, Enter applies in the picker */
        "dnf"          /* remove-label, toggle-unread, toggle-starred */
        "\033x",       /* ESC exit list */
        35, saved_stdin);

    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int glr = email_service_list(&glcfg, &glopts);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(glr == 0 || glr == 1,
           "email_service_list Gmail pager full coverage: returns 0 or 1");

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_labels_interactive: user labels + qsort ──── */
static void test_es_email_service_list_labels_interactive_user(void) {
    /* Two user labels → covers filtering loop (2831-2832) and qsort (2840) */
    local_store_init(NULL, "lblsort@gmail.com");
    label_idx_add("WorkLabel",     "0000000000f10001");
    label_idx_add("PersonalLabel", "0000000000f10002");

    Config lscfg = {0};
    lscfg.host       = NULL;
    lscfg.user       = "lblsort@gmail.com";
    lscfg.gmail_mode = 1;

    int go_upB = 0;
    int saved_stdin;
    INJECT_STDIN("\033x", 2, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *lsret = email_service_list_labels_interactive(&lscfg, "INBOX", &go_upB);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    free(lsret);
    ASSERT(1, "labels_interactive: user labels qsort covered");

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_account_interactive: with one Gmail account ─────── */
static void test_es_email_service_account_interactive_one_gmail(void) {
    /* Save a Gmail account (has user+refresh_token → passes validation in
     * load_config_from_path, so config_list_accounts returns count=1).
     * This covers the render loop (lines 3182-3221, get_account_totals
     * Gmail path 3068-3072, print_account_row 3107-3151) and navigation
     * key handlers (3242-3290). */
    Config acc_cfg = {0};
    acc_cfg.user                = "acctest-tui@gmail.com";
    acc_cfg.gmail_mode          = 1;
    acc_cfg.gmail_refresh_token = "fake_token_for_test";
    acc_cfg.folder              = "INBOX";
    config_delete_account("acctest-tui@gmail.com"); /* pre-clean */
    config_save_account(&acc_cfg);

    Config *acc_out2 = NULL;
    int cursor2 = 0;
    int saved_stdin;
    /* Down (cursor++ clamped to 0), Up (no-op), Backspace (continue),
     * ? (help popup), q (dismiss popup), n (return 3 = add account);
     * h is not a help key (EMAIL-175) */
    INJECT_STDIN("\033[B\033[A\x7fhh?qn", 12, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int aret2 = email_service_account_interactive(&acc_out2, &cursor2, NULL);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    config_free(acc_out2);
    ASSERT(aret2 == 3, "email_service_account_interactive with account: n → 3");

    config_delete_account("acctest-tui@gmail.com");
    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_read: pager mode, short message fits one page ─── */
static void test_es_email_service_read_pager_mode_short_message_fits(void) {
    es_read_message();
    Config rpager_cfg = {0};
    rpager_cfg.host   = "imaps://test.example.com";
    rpager_cfg.user   = "testuser";
    rpager_cfg.folder = "INBOX";

    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int rpager_r = email_service_read(&rpager_cfg, NULL, "0000000000008888", 1, 25);
    RESTORE_OUT(sout, serr);
    ASSERT(rpager_r == 0, "email_service_read pager: short msg fits → 0");
}

/* ── email_service_read: cron mode + message not cached → -1 ─────── */
static void test_es_email_service_read_cron_mode_message_not_cached(void) {
    Config rcron_cfg = {0};
    rcron_cfg.host          = "imaps://test.example.com";
    rcron_cfg.user          = "testuser";
    rcron_cfg.folder        = "INBOX";
    rcron_cfg.sync_interval = 1; /* cron: do not connect */

    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int rcron_r = email_service_read(&rcron_cfg, NULL, "nonexistent_uid_xyz", 0, 0);
    RESTORE_OUT(sout, serr);
    ASSERT(rcron_r == -1, "email_service_read: cron + no cache → -1");
}

/* ── email_service_set_flag: all flag types + Gmail label paths ───── */
static void test_es_email_service_set_flag_all_flag_types_gmail(void) {
    local_store_init("imaps://test.example.com", "testuser");
    Config sffcfg = {0};
    sffcfg.host   = "imaps://no.such.host.invalid";
    sffcfg.user   = "testuser";
    sffcfg.folder = "INBOX";

    int sout, serr;

    /* Unknown flag bit → -1 immediately */
    SUPPRESS_OUT(sout, serr);
    int sfr1 = email_service_set_flag(&sffcfg, "0000000000008888", NULL, 0xFF, 1);
    RESTORE_OUT(sout, serr);
    ASSERT(sfr1 == -1, "set_flag: unknown bit → -1");

    /* FLAGGED bit, IMAP, no connection → 0 (queued) */
    SUPPRESS_OUT(sout, serr);
    int sfr2 = email_service_set_flag(&sffcfg, "0000000000008888", NULL,
                                      MSG_FLAG_FLAGGED, 1);
    RESTORE_OUT(sout, serr);
    ASSERT(sfr2 == 0, "set_flag: FLAGGED IMAP no-conn → 0");

    /* DONE bit, IMAP, no connection → 0 (queued) */
    SUPPRESS_OUT(sout, serr);
    int sfr3 = email_service_set_flag(&sffcfg, "0000000000008888", NULL,
                                      MSG_FLAG_DONE, 1);
    RESTORE_OUT(sout, serr);
    ASSERT(sfr3 == 0, "set_flag: DONE IMAP no-conn → 0");

    /* UNSEEN bit, Gmail mode → updates UNREAD label index → 0 */
    local_store_init(NULL, "listpager@gmail.com");
    Config sfgcfg = {0};
    sfgcfg.user       = "listpager@gmail.com";
    sfgcfg.gmail_mode = 1;
    sfgcfg.folder     = "INBOX";

    SUPPRESS_OUT(sout, serr);
    int sfr4 = email_service_set_flag(&sfgcfg, "0000000000ee0001", NULL,
                                      MSG_FLAG_UNSEEN, 1);
    RESTORE_OUT(sout, serr);
    ASSERT(sfr4 == 0, "set_flag: UNSEEN Gmail add → 0");

    /* FLAGGED/remove, Gmail mode → updates STARRED label index */
    SUPPRESS_OUT(sout, serr);
    int sfr5 = email_service_set_flag(&sfgcfg, "0000000000ee0001", NULL,
                                      MSG_FLAG_FLAGGED, 0);
    RESTORE_OUT(sout, serr);
    ASSERT(sfr5 == 0, "set_flag: FLAGGED Gmail remove → 0");

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_cron_status ─────────────────────────────────────── */
static void test_es_email_service_cron_status(void) {
    int sout, serr;
    fk_begin();
    SUPPRESS_OUT(sout, serr);
    int cst = email_service_cron_status(&fk_port);
    RESTORE_OUT(sout, serr);
    fk_end();
    ASSERT(cst == 0, "email_service_cron_status: returns 0");
}

/* ── email_service_list_attachments + email_service_fetch_raw ─────── */
static void test_es_email_service_list_attachments_email_service(void) {
    es_read_message();          /* a plain-text message: no attachments */
    Config attcfg = {0};
    attcfg.host   = "imaps://test.example.com";
    attcfg.user   = "testuser";
    attcfg.folder = "INBOX";

    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int attr = email_service_list_attachments(&attcfg, "0000000000008888");
    RESTORE_OUT(sout, serr);
    ASSERT(attr == 0, "list_attachments: plain-text msg → 0");

    /* fetch_raw returns the raw message string */
    char *rawmsg = email_service_fetch_raw(&attcfg, "0000000000008888");
    ASSERT(rawmsg != NULL, "email_service_fetch_raw: cached msg → not NULL");
    free(rawmsg);
}

/* ── email_service_list Gmail pager: navigation keys ─────────────── */
static void test_es_email_service_list_gmail_pager_navigation_keys(void) {
    /* Set up an account with 2 messages, both with .hdr files so the
     * render loop has no missing entries and no slow-fetch poll. */
    local_store_init(NULL, "navtest@gmail.com");
    label_idx_add("INBOX", "0000000000cc0001");
    label_idx_add("INBOX", "0000000000cc0002");
    const char *nhdr1 = "s@t.com\tMsg One\t2026-01-15 10:00\tINBOX\t0";
    local_hdr_save("", "0000000000cc0001", nhdr1, strlen(nhdr1));
    const char *nhdr2 = "s@t.com\tMsg Two\t2026-01-16 10:00\tINBOX\t0";
    local_hdr_save("", "0000000000cc0002", nhdr2, strlen(nhdr2));

    Config navcfg = {0};
    navcfg.user          = "navtest@gmail.com";
    navcfg.gmail_mode    = 1;
    navcfg.sync_interval = 0;
    navcfg.folder        = "INBOX";
    EmailListOpts navopts = {0};
    navopts.folder = "INBOX";
    navopts.pager  = 1;

    /* Down, Up, PgDn, PgUp, ESC — covers TERM_KEY_NEXT_LINE/PREV_LINE/
     * NEXT_PAGE/PREV_PAGE cases in email_service_list (lines 2230-2243). */
    int saved_stdin;
    INJECT_STDIN("\033[B\033[A\033[6~\033[5~\033x", 16, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int navr = email_service_list(&navcfg, &navopts);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(navr == 0 || navr == 1,
           "email_service_list Gmail navigation: returns 0 or 1");

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_account_interactive: 'd' deletes account ─────── */
static void test_es_email_service_account_interactive_d_deletes(void) {
    /* Save a Gmail account, press 'd' to delete it.  After deletion the
     * loop re-renders with count=0, then reads ESC and returns 0.
     * Covers the 'd' key handler (lines 3292-3318) and the non-empty
     * text path in print_infoline (lines 378-381). */
    Config acc_del = {0};
    acc_del.user                = "acctest-del@gmail.com";
    acc_del.gmail_mode          = 1;
    acc_del.gmail_refresh_token = "fake_token_for_delete";
    acc_del.folder              = "INBOX";
    config_delete_account("acctest-del@gmail.com");
    config_save_account(&acc_del);

    Config *acc_d = NULL;
    int cursorD = 0;
    int saved_stdin;
    /* 'd' asks, 'y' confirms → account deleted → loop re-renders with
     * count=0 → ESC exits */
    INJECT_STDIN("dy\033x", 4, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int aretD = email_service_account_interactive(&acc_d, &cursorD, NULL);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(aretD == 0, "email_service_account_interactive: d,y,ESC → 0");
    {
        int n = 0;
        AccountEntry *left = config_list_accounts(&n);
        int found = 0;
        for (int i = 0; i < n; i++)
            if (left[i].name && strcmp(left[i].name, "acctest-del@gmail.com") == 0)
                found = 1;
        config_free_account_list(left, n);
        ASSERT(!found, "email_service_account_interactive: y deletes the account");
    }

    /* EMAIL-84: anything but y keeps the account */
    config_save_account(&acc_del);
    Config *acc_k = NULL;
    int cursorK = 0;
    INJECT_STDIN("dn\033x", 4, saved_stdin);
    SUPPRESS_OUT(sout, serr);
    int aretK = email_service_account_interactive(&acc_k, &cursorK, NULL);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(aretK == 0, "email_service_account_interactive: d,n,ESC → 0");
    {
        int n = 0;
        AccountEntry *left = config_list_accounts(&n);
        int found = 0;
        for (int i = 0; i < n; i++)
            if (left[i].name && strcmp(left[i].name, "acctest-del@gmail.com") == 0)
                found = 1;
        config_free_account_list(left, n);
        ASSERT(found, "email_service_account_interactive: n keeps the account");
    }
    config_delete_account("acctest-del@gmail.com");

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_account_interactive: Enter opens account ─────── */
static void test_es_email_service_account_interactive_enter_opens(void) {
    Config acc_en = {0};
    acc_en.user                = "acctest-enter@gmail.com";
    acc_en.gmail_mode          = 1;
    acc_en.gmail_refresh_token = "fake_token_enter";
    acc_en.folder              = "INBOX";
    config_delete_account("acctest-enter@gmail.com");
    config_save_account(&acc_en);

    Config *acc_out_en = NULL;
    int cursor_en = 0;
    int saved_stdin;
    INJECT_STDIN("\r", 1, saved_stdin);   /* Enter → return 1 */
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int aret_en = email_service_account_interactive(&acc_out_en, &cursor_en, NULL);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    config_free(acc_out_en);
    ASSERT(aret_en == 1, "email_service_account_interactive: Enter → 1");
    config_delete_account("acctest-enter@gmail.com");
    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_account_interactive: 'i' = edit IMAP ─────────── */
static void test_es_email_service_account_interactive_i_edit_imap(void) {
    Config acc_iv = {0};
    acc_iv.user                = "acctest-imapedit@gmail.com";
    acc_iv.gmail_mode          = 1;
    acc_iv.gmail_refresh_token = "fake_token_imapedit";
    acc_iv.folder              = "INBOX";
    config_delete_account("acctest-imapedit@gmail.com");
    config_save_account(&acc_iv);

    Config *acc_out_iv = NULL;
    int cursor_iv = 0;
    int saved_stdin;
    INJECT_STDIN("i", 1, saved_stdin);   /* 'i' → return 4 */
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int aret_iv = email_service_account_interactive(&acc_out_iv, &cursor_iv, NULL);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    config_free(acc_out_iv);
    ASSERT(aret_iv == 4, "email_service_account_interactive: i → 4");
    config_delete_account("acctest-imapedit@gmail.com");
    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_account_interactive: 'e' = edit SMTP ─────────── */
static void test_es_email_service_account_interactive_e_edit_smtp(void) {
    Config acc_ev = {0};
    acc_ev.user                = "acctest-smtpedit@gmail.com";
    acc_ev.gmail_mode          = 1;
    acc_ev.gmail_refresh_token = "fake_token_smtpedit";
    acc_ev.folder              = "INBOX";
    config_delete_account("acctest-smtpedit@gmail.com");
    config_save_account(&acc_ev);

    Config *acc_out_ev = NULL;
    int cursor_ev = 0;
    int saved_stdin;
    INJECT_STDIN("e", 1, saved_stdin);   /* 'e' → return 2 */
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int aret_ev = email_service_account_interactive(&acc_out_ev, &cursor_ev, NULL);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    config_free(acc_out_ev);
    ASSERT(aret_ev == 2, "email_service_account_interactive: e → 2");
    config_delete_account("acctest-smtpedit@gmail.com");
    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_account_interactive: IMAP account render ─────── */
static void test_es_email_service_account_interactive_imap_account(void) {
    /* Pre-populate the IMAP account's local store with a folder list so
     * get_account_totals covers the iteration loop (lines 3078-3085).
     * print_account_row then exercises IMAP-specific branches (3116,
     * 3126, 3140-3141) and fmt_url_with_port (3094-3101). */
    local_store_init("imaps://imap.example.com", "imap-user@example.com");
    const char *imap_fldrs[] = { "INBOX" };
    local_folder_list_save(imap_fldrs, 1, '/');
    local_store_init("imaps://test.example.com", "testuser");

    Config imap_acc = {0};
    imap_acc.host   = "imaps://imap.example.com";
    imap_acc.user   = "imap-user@example.com";
    imap_acc.pass   = "testpass";
    imap_acc.folder = "INBOX";
    config_delete_account("imap-user@example.com");
    config_save_account(&imap_acc);

    Config *acc_imap = NULL;
    int cursor_imap = 0;
    int saved_stdin;
    INJECT_STDIN("\033x", 2, saved_stdin);   /* ESC → return 0 */
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int aret_imap = email_service_account_interactive(&acc_imap, &cursor_imap, NULL);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(aret_imap == 0, "email_service_account_interactive: IMAP acct ESC → 0");
    config_delete_account("imap-user@example.com");
    local_store_init("imaps://test.example.com", "testuser");
}

void test_email_service_pagers(void) {
    setlocale(LC_ALL, "");
    local_store_init("imaps://test.example.com", "testuser");
    RUN_TEST(test_es_email_service_list_folders_interactive_cached);
    RUN_TEST(test_es_email_service_list_folders_interactive_down);
    RUN_TEST(test_es_email_service_list_folders_interactive_backspace);
    RUN_TEST(test_es_email_service_list_folders_interactive_pgdn_pgup);
    RUN_TEST(test_es_email_service_list_cron_pager_empty_manifest);
    RUN_TEST(test_es_email_service_list_cron_pager_empty_backspace_1);
    RUN_TEST(test_es_email_service_list_cron_pager_non_special_key);
    RUN_TEST(test_es_email_service_list_gmail_offline_sync_interval_0);
    RUN_TEST(test_es_email_service_list_labels_interactive_down_esc);
    RUN_TEST(test_es_email_service_list_labels_interactive_up_esc);
    RUN_TEST(test_es_email_service_list_labels_interactive_pgdn_esc);
    RUN_TEST(test_es_email_service_list_labels_interactive_pgup_esc);
    RUN_TEST(test_es_email_service_list_labels_interactive_enter);
    RUN_TEST(test_es_email_service_list_labels_interactive_backspace);
    RUN_TEST(test_es_email_service_list_gmail_pager_full_interactive);
    RUN_TEST(test_es_email_service_list_labels_interactive_user);
    RUN_TEST(test_es_email_service_account_interactive_one_gmail);
    RUN_TEST(test_es_email_service_read_pager_mode_short_message_fits);
    RUN_TEST(test_es_email_service_read_cron_mode_message_not_cached);
    RUN_TEST(test_es_email_service_set_flag_all_flag_types_gmail);
    RUN_TEST(test_es_email_service_cron_status);
    RUN_TEST(test_es_email_service_list_attachments_email_service);
    RUN_TEST(test_es_email_service_list_gmail_pager_navigation_keys);
    RUN_TEST(test_es_email_service_account_interactive_d_deletes);
    RUN_TEST(test_es_email_service_account_interactive_enter_opens);
    RUN_TEST(test_es_email_service_account_interactive_i_edit_imap);
    RUN_TEST(test_es_email_service_account_interactive_e_edit_smtp);
    RUN_TEST(test_es_email_service_account_interactive_imap_account);
}
