/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* Unit tests of the mail service: the screens driven by keys. */
#include "es_test.h"

/* ── accounts table model (EMAIL-79) ─────────────────────────────── */
static void test_es_accounts_table_model_email_79(void) {
    Config c1 = {0}, c2 = {0}, c3 = {0};
    c1.user = "test@example.com";  c1.host = "imaps://imap.example.com";
    c2.user = "other@example.com"; c2.host = "imap.example.org";
    c2.smtp_host = (char *)"smtps://smtp.example.org"; c2.smtp_port = 465;
    c3.user = "g@example.com"; c3.gmail_mode = 1;
    AccountEntry ents[3] = { { (char *)"a", &c1 }, { (char *)"b", &c2 },
                             { (char *)"c", &c3 } };
    int unseen[3] = { 3, 0, 5 }, flagged[3] = { 1, 0, 2 };
    AccountsModel am = { ents, unseen, flagged };
    tui_table_col cols[6] = {
        { "Unread", 6, 0, TUI_ALIGN_RIGHT, 0, 0, 0 }, { "Flagged", 7, 0, TUI_ALIGN_RIGHT, 0, 0, 0 },
        { "Account", 32, 0, TUI_ALIGN_LEFT, 0, 0, 0 }, { "Type", 5, 0, TUI_ALIGN_LEFT, 0, 0, 0 },
        { "Server", 10, 1, TUI_ALIGN_LEFT, 0, 0, 0 }, { "Send via", 8, 1, TUI_ALIGN_LEFT, 0, 0, 0 },
    };
    tui_table_model tm = { NULL, accounts_cell, &am };
    tui_table t;
    tui_table_init(&t, cols, 6, &tm);
    tui_table_set_count(&t, 3);
    char row[512];
    tui_table_format_row(&t, 0, 0, row, sizeof(row));
    ASSERT(strstr(row, "test@example.com") && strstr(row, "IMAP") &&
           strstr(row, "imaps://imap.example.com:993"),
           "accounts model: account, type and server with the default port");
    ASSERT(strstr(row, "\xe2\x80\x94") != NULL,
           "accounts model: no SMTP host shows a dash");
    tui_table_format_row(&t, 0, 1, row, sizeof(row));
    ASSERT(strstr(row, "smtps://smtp.example.org:465") != NULL,
           "accounts model: SMTP host and port");
    tui_table_format_row(&t, 0, 2, row, sizeof(row));
    ASSERT(strstr(row, "Gmail API") != NULL && strstr(row, "Gmail") != NULL,
           "accounts model: a Gmail account shows Gmail API");
}

/* ── folder browser table model (EMAIL-79) ───────────────────────── */
static void test_es_folder_browser_table_model_email_79(void) {
    char *names[] = { (char *)"INBOX", (char *)"INBOX.Sent", (char *)"Trash" };
    FolderStatus st[3] = { { 5, 2, 1 }, { 3, 0, 0 }, { 0, 0, 0 } };
    int vis[3] = { 0, 1, 2 };
    tui_treerow *trows = fb_make_rows(names, 3, '.');
    tui_tree ftw;
    tui_tree_init(&ftw);
    ASSERT(trows != NULL && tui_tree_set_rows(&ftw, trows, 3) == 0,
           "folder model: tree rows");
    tui_tree_set_open(&ftw, 0, 1);
    FolderModel fm = { names, 3, '.', st, 1, vis,
                       { 0, 4, 0, 0, 0, 0, 0, 0 }, FB_PREFIX, NULL, &ftw, trows };
    tui_table_col cols[4] = {
        { "Unread", 6, 0, TUI_ALIGN_RIGHT, 0, 0, 0 }, { "Flagged", 7, 0, TUI_ALIGN_RIGHT, 0, 0, 0 },
        { "Folder", 20, 1, TUI_ALIGN_LEFT, 0, 0, 0 }, { "Total", 7, 0, TUI_ALIGN_RIGHT, 0, 0, 0 },
    };
    tui_table_model tm = { folders_row, folders_cell, &fm };
    tui_table t;
    tui_table_init(&t, cols, 4, &tm);
    tui_table_set_count(&t, FB_PREFIX + 3);
    char row[512];
    tui_table_format_row(&t, 0, FB_HDR_FLAGS, row, sizeof(row));
    ASSERT(strstr(row, "Tags / Flags") != NULL, "folder model: section heading");
    tui_table_format_row(&t, 0, FB_UNREAD, row, sizeof(row));
    ASSERT(strstr(row, "Unread") && strstr(row, "4") && strstr(row, "-"),
           "folder model: virtual row with its count and dashes");
    tui_table_format_row(&t, 0, FB_FLAGGED, row, sizeof(row));
    ASSERT(strstr(row, "Flagged") && strstr(row, "0"),
           "folder model: a virtual row shows a zero count");
    tui_table_format_row(&t, 0, FB_PREFIX + 1, row, sizeof(row));
    ASSERT(strstr(row, "Sent") != NULL && strstr(row, "\xe2\x94\x94") == NULL,
           "folder model: tree row, no box-drawing connector");
    tui_table_format_row(&t, 0, FB_PREFIX + 0, row, sizeof(row));
    ASSERT(strstr(row, "- INBOX") != NULL, "folder model: open branch marker");
    tui_tree_set_open(&ftw, 0, 0);
    tui_table_format_row(&t, 0, FB_PREFIX + 0, row, sizeof(row));
    ASSERT(strstr(row, "+ INBOX") != NULL, "folder model: closed branch marker");
    fm.tree = 0;
    tui_table_format_row(&t, 0, FB_PREFIX + 0, row, sizeof(row));
    ASSERT(strstr(row, "INBOX/") != NULL,
           "folder model: flat view marks a folder with children");
    ASSERT(strstr(row, "8") != NULL,
           "folder model: flat view sums the subtree total");
    /* inside INBOX: the folder itself, with its own counts and no slash */
    fm.prefix = "INBOX";
    tui_table_format_row(&t, 0, FB_PREFIX + 0, row, sizeof(row));
    ASSERT(strstr(row, "INBOX/") == NULL && strstr(row, "INBOX") != NULL,
           "folder model: the folder being looked into has no slash");
    ASSERT(strstr(row, "8") == NULL && strstr(row, "5") != NULL,
           "folder model: the folder being looked into shows its own total");
    tui_tree_free(&ftw);
    free(trows);
}

/* ── message list table model (EMAIL-79) ─────────────────────────── */
static void test_es_message_list_table_model_email_79(void) {
    Manifest *mf = calloc(1, sizeof(*mf));
    manifest_upsert(mf, "u1", strdup("Alice <a@example.org>"),
                    strdup("Hello there"), strdup("2020-01-03 12:00"),
                    MSG_FLAG_UNSEEN);
    manifest_upsert(mf, "u2", strdup("Bob <b@example.org>"),
                    strdup("Second"), strdup("2020-01-02 12:00"), 0);
    MsgEntry me[2];
    memset(me, 0, sizeof(me));
    strcpy(me[0].uid, "u1"); me[0].flags = MSG_FLAG_UNSEEN | MSG_FLAG_FLAGGED;
    strcpy(me[1].uid, "u2"); me[1].flags = MSG_FLAG_DONE | MSG_FLAG_ATTACH;
    int pend_remove[2] = { 0, 1 };
    MsgListModel lm = { me, NULL, mf, pend_remove, NULL, NULL, 0 };
    tui_table_col cols[4] = {
        { "Date", 16, 0, TUI_ALIGN_LEFT, 0, 0, 0 }, { "Sts", 6, 0, TUI_ALIGN_LEFT, 0, 0, 0 },
        { "Subject", 10, 3, TUI_ALIGN_LEFT, 0, 0, 0 }, { "From", 10, 2, TUI_ALIGN_LEFT, 0, 0, 0 },
    };
    tui_table_model tm = { msglist_row, msglist_cell, &lm };
    tui_table t;
    tui_table_init(&t, cols, 4, &tm);
    tui_table_set_count(&t, 2);
    char row[512];
    tui_table_format_row(&t, 0, 0, row, sizeof(row));
    ASSERT(strstr(row, "2020-01-03 12:00") && strstr(row, "Hello there") &&
           strstr(row, "Alice <a@example.org>"),
           "list model: date, subject and from");
    ASSERT(strstr(row, "N\xe2\x98\x85") != NULL,
           "list model: unread letter and the flag star");
    tui_table_format_row(&t, 0, 1, row, sizeof(row));
    ASSERT(strstr(row, "-" "-DA--") != NULL,
           "list model: done and attachment letters");
    lm.fentries = NULL;
    pend_remove[0] = 1;
    tui_table_format_row(&t, 0, 0, row, sizeof(row));
    ASSERT(strstr(row, "N*") != NULL,
           "list model: a pending row shows the plain star");
    /* EMAIL-85: a From column too narrow for "Name <address>" shows the name */
    lm.from_w = 20;
    tui_table_format_row(&t, 0, 0, row, sizeof(row));
    ASSERT(strstr(row, "Alice") != NULL && strstr(row, "a@example.org") == NULL,
           "list model: a narrow From column shows the name, not a cut address");
    lm.from_w = 40;
    tui_table_format_row(&t, 0, 0, row, sizeof(row));
    ASSERT(strstr(row, "Alice <a@example.org>") != NULL,
           "list model: a wide From column shows name and address");
    manifest_free(mf);
}

/* ── attachment picker and label browser models (EMAIL-79) ───────── */
static void test_es_attachment_picker_label_browser_models_email_79(void) {
    MimeAttachment atts[2];
    memset(atts, 0, sizeof(atts));
    atts[0].filename = (char *)"a.pdf"; atts[0].content_type = (char *)"application/pdf";
    atts[0].size = 2048;
    atts[1].size = 12;
    AttachModel am = { atts };
    tui_table_col cols[3] = {
        { "Name", 20, 3, TUI_ALIGN_LEFT, 0, 0, 0 }, { "Type", 12, 2, TUI_ALIGN_LEFT, 0, 0, 0 },
        { "Size", 8, 0, TUI_ALIGN_RIGHT, 0, 0, 0 },
    };
    tui_table_model tm = { NULL, attach_cell, &am };
    tui_table t;
    tui_table_init(&t, cols, 3, &tm);
    tui_table_set_count(&t, 2);
    char row[256];
    tui_table_format_row(&t, 0, 0, row, sizeof(row));
    ASSERT(strstr(row, "a.pdf") && strstr(row, "application/pdf") && strstr(row, "2 KB"),
           "attachment model: name, type and size in KB");
    tui_table_format_row(&t, 0, 1, row, sizeof(row));
    ASSERT(strstr(row, "(no name)") && strstr(row, "12 B"),
           "attachment model: unnamed attachment and bytes");

    char *ids[] = { (char *)"HDR", (char *)"Work", (char *)"Home" };
    char *lnames[] = { (char *)"User labels", (char *)"Work", (char *)"Home" };
    int hdr[3] = { 1, 0, 0 };
    int vrow[4] = { 0, 1, -1, 2 };
    LabelModel lmod = { ids, lnames, hdr, vrow };
    tui_table_col lc[2] = {
        { "Count", 6, 0, TUI_ALIGN_RIGHT, 0, 0, 0 }, { "Label", 20, 1, TUI_ALIGN_LEFT, 0, 0, 0 },
    };
    tui_table_model lt = { labels_row, labels_cell, &lmod };
    tui_table t2;
    tui_table_init(&t2, lc, 2, &lt);
    tui_table_set_count(&t2, 4);
    tui_table_format_row(&t2, 0, 0, row, sizeof(row));
    ASSERT(strstr(row, "User labels") != NULL, "label model: group heading row");
    tui_table_format_row(&t2, 0, 1, row, sizeof(row));
    ASSERT(strstr(row, "Work") != NULL, "label model: label row");
}

/* ── pager_prompt via stdin injection ───────────────────────────── */
static void test_es_pager_prompt_stdin_injection(void) {
    {
        int saved_stdin;
        /* ESC → returns 0 */
        INJECT_STDIN("\033x", 2, saved_stdin);
        int sout, serr;
        SUPPRESS_OUT(sout, serr);
        int pr = pager_prompt(1, 3, 20, 24, 80);
        RESTORE_OUT(sout, serr);
        RESTORE_STDIN(saved_stdin);
        ASSERT(pr == 0, "pager_prompt: ESC returns 0");
    }
    {
        int saved_stdin;
        /* Ctrl-C / 'q' → returns 0 */
        INJECT_STDIN("\x03", 1, saved_stdin);
        int sout, serr;
        SUPPRESS_OUT(sout, serr);
        int pr = pager_prompt(2, 5, 10, 24, 80);
        RESTORE_OUT(sout, serr);
        RESTORE_STDIN(saved_stdin);
        ASSERT(pr == 0, "pager_prompt: Ctrl-C returns 0");
    }
    {
        int saved_stdin;
        /* PgDn → returns page_size */
        INJECT_STDIN("\033[6~", 4, saved_stdin);
        int sout, serr;
        SUPPRESS_OUT(sout, serr);
        int pr = pager_prompt(1, 3, 20, 24, 80);
        RESTORE_OUT(sout, serr);
        RESTORE_STDIN(saved_stdin);
        ASSERT(pr == 20, "pager_prompt: PgDn returns page_size");
    }
    {
        int saved_stdin;
        /* PgUp → returns -page_size */
        INJECT_STDIN("\033[5~", 4, saved_stdin);
        int sout, serr;
        SUPPRESS_OUT(sout, serr);
        int pr = pager_prompt(2, 3, 20, 24, 80);
        RESTORE_OUT(sout, serr);
        RESTORE_STDIN(saved_stdin);
        ASSERT(pr == -20, "pager_prompt: PgUp returns -page_size");
    }
}

/* ── show_help_popup via stdin injection ────────────────────────── */
static void test_es_show_help_popup_stdin_injection(void) {
    const char *rows[][2] = {
        { "Enter", "Open message" },
        { "ESC",   "Quit"         },
    };
    int saved_stdin;
    INJECT_STDIN("\rq", 2, saved_stdin);   /* Enter changes nothing, q closes */
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    show_help_popup(NULL, "Help", rows, 2);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(1, "show_help_popup: no crash");
}

/* ── show_attachment_picker via stdin injection ──────────────────── */
static void test_es_show_attachment_picker_stdin_injection(void) {
    {
        MimeAttachment atts[2] = {
            { .filename = (char*)"doc.pdf",  .content_type = (char*)"application/pdf",
              .data = NULL, .size = 102400 },
            { .filename = (char*)"img.png",  .content_type = (char*)"image/png",
              .data = NULL, .size = 1500000 },
        };
        int saved_stdin;
        /* ESC → returns -2 */
        INJECT_STDIN("\033x", 2, saved_stdin);
        int sout, serr;
        SUPPRESS_OUT(sout, serr);
        int picked = show_attachment_picker(atts, 2, 80, 24);
        RESTORE_OUT(sout, serr);
        RESTORE_STDIN(saved_stdin);
        ASSERT(picked == -2, "show_attachment_picker: ESC returns -2");
    }
    {
        MimeAttachment atts[1] = {
            { .filename = (char*)"f.txt", .content_type = (char*)"text/plain",
              .data = NULL, .size = 512 },
        };
        int saved_stdin;
        /* Enter → returns 0 (cursor=0) */
        INJECT_STDIN("\r", 1, saved_stdin);
        int sout, serr;
        SUPPRESS_OUT(sout, serr);
        int picked = show_attachment_picker(atts, 1, 80, 24);
        RESTORE_OUT(sout, serr);
        RESTORE_STDIN(saved_stdin);
        ASSERT(picked == 0, "show_attachment_picker: Enter returns cursor 0");
    }
    {
        MimeAttachment atts[1] = {
            { .filename = NULL, .content_type = NULL, .data = NULL, .size = 0 },
        };
        int saved_stdin;
        /* Backspace → returns -1 */
        INJECT_STDIN("\x7f", 1, saved_stdin);
        int sout, serr;
        SUPPRESS_OUT(sout, serr);
        int picked = show_attachment_picker(atts, 1, 80, 24);
        RESTORE_OUT(sout, serr);
        RESTORE_STDIN(saved_stdin);
        ASSERT(picked == -1, "show_attachment_picker: Backspace returns -1");
    }
}

/* ── email_service_cron_status / cron_remove ─────────────────────── */
static void test_es_email_service_cron_status_cron_remove(void) {
    {
        int sout, serr;
        fk_begin();
        SUPPRESS_OUT(sout, serr);
        int cs = email_service_cron_status(&fk_port);
        RESTORE_OUT(sout, serr);
        ASSERT(cs == 0, "email_service_cron_status: returns 0");
    }
    {
        int sout, serr;
        SUPPRESS_OUT(sout, serr);
        int cr = email_service_cron_remove(&fk_port);
        RESTORE_OUT(sout, serr);
        ASSERT(cr == 0, "email_service_cron_remove: no entry → returns 0");
        fk_end();
    }
}

/* ── email_service_list_folders (batch, no server) ──────────────── */
static void test_es_email_service_list_folders_batch_server(void) {
    Config fcfg = {0};
    fcfg.host   = "imaps://no.such.host.invalid";
    fcfg.user   = "nobody";
    fcfg.folder = "INBOX";

    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int fr = email_service_list_folders(&fcfg, 0);  /* flat */
    int tr = email_service_list_folders(&fcfg, 1);  /* tree */
    RESTORE_OUT(sout, serr);
    /* no local cache + no server → -1 or 0 */
    ASSERT(fr == 0 || fr == -1, "email_service_list_folders flat: returns 0 or -1");
    ASSERT(tr == 0 || tr == -1, "email_service_list_folders tree: returns 0 or -1");
}

/* ── email_service_list_folders_interactive (no connection → NULL) ── */
static void test_es_email_service_list_folders_interactive(void) {
    Config ficfg = {0};
    ficfg.host   = "imaps://no.such.host.invalid";
    ficfg.user   = "nobody_folders";
    ficfg.folder = "INBOX";
    local_store_init(ficfg.host, ficfg.user);

    int go_up = 0;
    char *sel = email_service_list_folders_interactive(&ficfg, "INBOX", &go_up);
    /* No cached folders, no connection → returns NULL immediately */
    ASSERT(sel == NULL, "email_service_list_folders_interactive: no folders → NULL");
    free(sel);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list_labels_interactive (ESC exits) ──────────── */
static void test_es_email_service_list_labels_interactive_esc_exits(void) {
    local_store_init(NULL, "testlabels@gmail.com");
    Config lcfg = {0};
    lcfg.host       = NULL;
    lcfg.user       = "testlabels@gmail.com";
    lcfg.gmail_mode = 1;

    int go_up = 0;
    int saved_stdin;
    INJECT_STDIN("\033x", 2, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    char *sel = email_service_list_labels_interactive(&lcfg, "INBOX", &go_up);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(sel == NULL, "email_service_list_labels_interactive: ESC → NULL");
    free(sel);

    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_account_interactive (no accounts, ESC exits) ───── */
static void test_es_email_service_account_interactive_accounts_esc(void) {
    Config *acc_out = NULL;
    int cursor = 0;
    int saved_stdin;
    INJECT_STDIN("\033x", 2, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int aret = email_service_account_interactive(&acc_out, &cursor, NULL);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(aret == 0 || aret == -1 || aret == 1,
           "email_service_account_interactive: exits cleanly");
    (void)acc_out;
}

/* ── email_service_cron_setup (a user without a crontab) ─────────── */
static void test_es_email_service_cron_setup_user_without_crontab(void) {
    Config cscfg = {0};
    cscfg.sync_interval = 30;
    fk_begin();
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int csr = email_service_cron_setup(&cscfg, &fk_port);
    RESTORE_OUT(sout, serr);
    ASSERT(csr == 0 && fk.written && strncmp(fk.written, "* * * * * ", 10) == 0,
           "email_service_cron_setup: a fixed beat, no interval baked in");
    fk_end();
}

/* ── email_service_set_label (IMAP mode: no-op / Gmail fails) ────── */
static void test_es_email_service_set_label_imap_mode_op_gmail_fails(void) {
    Config slcfg = {0};
    slcfg.host   = "imaps://no.such.host.invalid";
    slcfg.user   = "nobody";
    slcfg.folder = "INBOX";
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int slr = email_service_set_label(&slcfg, "uid123", "Work", 1);
    RESTORE_OUT(sout, serr);
    /* IMAP: mail_client_connect will fail → returns -1 */
    ASSERT(slr == 0 || slr == -1, "email_service_set_label IMAP: returns -1 or 0");
}

/* ── email_service_create_label / delete_label (fail paths) ─────── */
static void test_es_email_service_create_label_delete_label_fail(void) {
    Config clcfg = {0};
    clcfg.host   = "imaps://no.such.host.invalid";
    clcfg.user   = "nobody";
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int clr = email_service_create_label(&clcfg, "NewLabel");
    int dlr = email_service_delete_label(&clcfg, "NewLabel");
    RESTORE_OUT(sout, serr);
    ASSERT(clr == -1, "email_service_create_label: no connection → -1");
    ASSERT(dlr == -1, "email_service_delete_label: no connection → -1");
}

/* ── email_service_sync_all (no accounts) ───────────────────────── */
static void test_es_email_service_sync_all_accounts(void) {
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int sar = email_service_sync_all(NULL, 0);
    RESTORE_OUT(sout, serr);
    ASSERT(sar == 0 || sar == -1, "email_service_sync_all NULL: returns 0 or -1");
}

/* ── email_service_save_sent (local save, no IMAP connection needed) ── */
static void test_es_email_service_save_sent_local_save_imap(void) {
    Config sscfg = {0};
    sscfg.host   = "imaps://no.such.host.invalid";
    sscfg.user   = "nobody";
    sscfg.folder = "INBOX";
    const char *msg = "From: a@b.com\r\nTo: b@c.com\r\nSubject: Test\r\n\r\nHello";
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int ssr = email_service_save_sent(&sscfg, msg, strlen(msg));
    RESTORE_OUT(sout, serr);
    ASSERT(ssr == 0, "email_service_save_sent: saves locally without IMAP → 0");
}

/* ── email_service_save_sent (fail path: NULL msg) ─────────────────── */
static void test_es_email_service_save_sent_fail_path_null_msg(void) {
    Config sscfg = {0};
    sscfg.host   = "imaps://no.such.host.invalid";
    sscfg.user   = "nobody";
    sscfg.folder = "INBOX";
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int ssr = email_service_save_sent(&sscfg, NULL, 0);
    RESTORE_OUT(sout, serr);
    ASSERT(ssr == -1, "email_service_save_sent: NULL msg → -1");
}

/* ── show_label_picker via stdin injection ───────────────────────── */
static void test_es_show_label_picker_stdin_injection(void) {
    local_store_init(NULL, "picker@gmail.com");
    int saved_stdin;
    INJECT_STDIN("\003", 1, saved_stdin);     /* Ctrl-C cancels the dialog */
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    /* mc=NULL is safe: the picker checks if(mc) before calling it */
    show_label_picker(NULL, NULL, "0000000000001234", NULL, 0);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    terminal_clear_quit_request();            /* ctrl-c in a modal asks to quit (EMAIL-219) */
    ASSERT(1, "show_label_picker: ESC exits cleanly");

    /* EMAIL-110: Space ticks, Enter applies, Ctrl-C leaves everything */
    label_idx_add("INBOX", "0000000000001234");
    INJECT_STDIN("\033[B \003", 5, saved_stdin);   /* Down, untick INBOX, cancel */
    SUPPRESS_OUT(sout, serr);
    show_label_picker(NULL, NULL, "0000000000001234", NULL, 0);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    terminal_clear_quit_request();
    ASSERT(label_idx_contains("INBOX", "0000000000001234"),
           "show_label_picker: cancelled, the label stays");
    char fb[128] = "";
    INJECT_STDIN("\033[B \r", 5, saved_stdin);     /* Down, untick INBOX, apply */
    SUPPRESS_OUT(sout, serr);
    show_label_picker(NULL, NULL, "0000000000001234", fb, (int)sizeof(fb));
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(!label_idx_contains("INBOX", "0000000000001234"),
           "show_label_picker: Enter applies the unticked label");
    ASSERT(strcmp(fb, "Label removed: INBOX") == 0,
           "show_label_picker: the feedback names the change");
    local_store_init("imaps://test.example.com", "testuser");
}

/* ── the background processes and crontab, through the port ──────── */
static void test_es_background_processes_crontab_through_port(void) {
    test_process_port_use();
}

/* ── sync_start_background (the real port) ───────────────────────── */
static void test_es_sync_start_background_real_port(void) {
    bg_sync_running = 0;
    bg_sync_done = 0;
    ASSERT(sync_start_background(NULL, NULL, 0) == 1, "sync_start_background: started");
    /* The program ends (or is not found); the port reaps it and says so. */
    ASSERT(test_wait_until(bg_sync_ended, NULL, 5000) == 0,
           "sync_start_background: the child has exited");
    ASSERT(bg_sync_done && !bg_sync_running, "sync_start_background: the end is reported");
    bg_sync_done = 0;
}

/* ── push_background (the real port: a child that fails to connect) ── */
static void test_es_push_background_real_port_child_that_fails(void) {
    Config fpbcfg = {0};
    fpbcfg.host   = "imaps://127.0.0.1"; /* will fail connection */
    fpbcfg.user   = "nobody";
    fpbcfg.folder = "INBOX";
    char err[256] = "";
    /* fork child that will try to connect and exit immediately */
    ASSERT(push_background(NULL, &(PushRequest){ &fpbcfg, "0000000000001111", "\\Seen", 1 },
                           err, sizeof(err)) == 0, "push_background: started");
    /* The child fails to connect and exits; wait until it is reaped. */
    ASSERT(test_wait_until(no_child_left, NULL, 10000) == 0,
           "push_background: the child has exited");
}

/* ── pager_prompt: Down arrow → returns 1 ────────────────────────── */
static void test_es_pager_prompt_down_arrow_returns_1(void) {
    int saved_stdin;
    INJECT_STDIN("\033[B", 3, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int pr = pager_prompt(1, 3, 20, 24, 80);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(pr == 1, "pager_prompt: Down returns 1");
}

/* ── pager_prompt: Up arrow → returns -1 ─────────────────────────── */
static void test_es_pager_prompt_up_arrow_returns_1(void) {
    int saved_stdin;
    INJECT_STDIN("\033[A", 3, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int pr = pager_prompt(2, 3, 20, 24, 80);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(pr == -1, "pager_prompt: Up returns -1");
}

/* ── pager_prompt: Enter continues loop, then ESC exits → 0 ──────── */
static void test_es_pager_prompt_enter_continues_loop_then_esc_exits(void) {
    int saved_stdin;
    /* Enter: continues loop (TERM_KEY_ENTER → continue)
     * Then ESC: returns 0 */
    INJECT_STDIN("\r\033x", 3, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int pr = pager_prompt(1, 3, 20, 24, 80);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(pr == 0, "pager_prompt: Enter+ESC returns 0");
}

/* ── show_attachment_picker: Down navigates, then ESC ─────────────── */
static void test_es_show_attachment_picker_down_navigates_then_esc(void) {
    MimeAttachment atts[2] = {
        { .filename = (char*)"a.pdf", .content_type = (char*)"application/pdf",
          .data = NULL, .size = 1024 },
        { .filename = (char*)"b.png", .content_type = (char*)"image/png",
          .data = NULL, .size = 2048 },
    };
    int saved_stdin;
    /* Down (cursor 0→1) then Up (1→0) then ESC */
    INJECT_STDIN("\033[B\033[A\033x", 8, saved_stdin);
    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int picked = show_attachment_picker(atts, 2, 80, 24);
    RESTORE_OUT(sout, serr);
    RESTORE_STDIN(saved_stdin);
    ASSERT(picked == -2, "show_attachment_picker: Down+Up+ESC returns -2");
}

/* ── email_service_list_folders with cached folders ─────────────── */
static void test_es_email_service_list_folders_cached_folders(void) {
    es_folder_cache();

    Config fcfg2 = {0};
    fcfg2.host   = "imaps://test.example.com";
    fcfg2.user   = "foldercache@example.com";
    fcfg2.folder = "INBOX";

    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    int fr2 = email_service_list_folders(&fcfg2, 0);  /* flat */
    int tr2 = email_service_list_folders(&fcfg2, 1);  /* tree */
    RESTORE_OUT(sout, serr);
    ASSERT(fr2 == 0, "email_service_list_folders flat with cache: returns 0");
    ASSERT(tr2 == 0, "email_service_list_folders tree with cache: returns 0");

    /* Restore */
    local_store_init("imaps://test.example.com", "testuser");
}

void test_email_service_screens(void) {
    setlocale(LC_ALL, "");
    local_store_init("imaps://test.example.com", "testuser");
    RUN_TEST(test_es_accounts_table_model_email_79);
    RUN_TEST(test_es_folder_browser_table_model_email_79);
    RUN_TEST(test_es_message_list_table_model_email_79);
    RUN_TEST(test_es_attachment_picker_label_browser_models_email_79);
    RUN_TEST(test_es_pager_prompt_stdin_injection);
    RUN_TEST(test_es_show_help_popup_stdin_injection);
    RUN_TEST(test_es_show_attachment_picker_stdin_injection);
    RUN_TEST(test_es_email_service_cron_status_cron_remove);
    RUN_TEST(test_es_email_service_list_folders_batch_server);
    RUN_TEST(test_es_email_service_list_folders_interactive);
    RUN_TEST(test_es_email_service_list_labels_interactive_esc_exits);
    RUN_TEST(test_es_email_service_account_interactive_accounts_esc);
    RUN_TEST(test_es_email_service_cron_setup_user_without_crontab);
    RUN_TEST(test_es_email_service_set_label_imap_mode_op_gmail_fails);
    RUN_TEST(test_es_email_service_create_label_delete_label_fail);
    RUN_TEST(test_es_email_service_sync_all_accounts);
    RUN_TEST(test_es_email_service_save_sent_local_save_imap);
    RUN_TEST(test_es_email_service_save_sent_fail_path_null_msg);
    RUN_TEST(test_es_show_label_picker_stdin_injection);
    RUN_TEST(test_es_background_processes_crontab_through_port);
    RUN_TEST(test_es_sync_start_background_real_port);
    RUN_TEST(test_es_push_background_real_port_child_that_fails);
    RUN_TEST(test_es_pager_prompt_down_arrow_returns_1);
    RUN_TEST(test_es_pager_prompt_up_arrow_returns_1);
    RUN_TEST(test_es_pager_prompt_enter_continues_loop_then_esc_exits);
    RUN_TEST(test_es_show_attachment_picker_down_navigates_then_esc);
    RUN_TEST(test_es_email_service_list_folders_cached_folders);
}
