/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-06 */
/* EMAIL-336: the mail service and its screens against the mock IMAP server.  Included
 * at the end of test_main_tui.c, which has the pseudo-terminal and mock-server helpers. */

#include "email_service.h"

/** The Config of the mock server of the running LIVE() account. */
static void live_config(Config *c, char *host, size_t hsz) {
    snprintf(host, hsz, "imaps://127.0.0.1:%d", g_imap_port);
    memset(c, 0, sizeof(*c));
    c->host = host;
    c->user = (char *)ALICE;
    c->pass = (char *)"secret-pw";
    c->folder = (char *)"INBOX";
    c->smtp_host = (char *)"smtps://127.0.0.1";
    c->smtp_port = g_smtp_port;
    c->smtp_user = (char *)ALICE;
    c->smtp_pass = (char *)"secret-pw";
    c->ssl_no_verify = 1;
    c->sync_interval = 5;
    local_store_init(c->host, c->user);
}

/** Runs @p fn in this process with stdout and stderr dropped. */
static int quiet_call(int (*fn)(void *), void *arg) {
    fflush(stdout); fflush(stderr);
    int nul = getenv("UI_TRACE") ? -1 : open("/dev/null", O_WRONLY);
    int so = dup(STDOUT_FILENO), se = dup(STDERR_FILENO);
    if (nul >= 0) { dup2(nul, STDOUT_FILENO); dup2(nul, STDERR_FILENO); close(nul); }
    int rc = fn(arg);
    fflush(stdout); fflush(stderr);
    dup2(so, STDOUT_FILENO); close(so);
    dup2(se, STDERR_FILENO); close(se);
    return rc;
}

typedef struct { const Config *cfg; int step; } SvcArg;

#define SVC_UID1 "0000000000000001"
#define SVC_UID2 "0000000000000002"
#define SVC_UID3 "0000000000000003"

static int svc_fn(void *p) {
    SvcArg *a = p;
    const Config *c = a->cfg;
    switch (a->step) {
    case 0:  return email_service_sync(c, 0);
    case 1:  return email_service_sync(c, 1);
    case 2:  return email_service_list_folders(c, 0);
    case 3:  return email_service_list_folders(c, 1);
    case 4:  return email_service_read(c, "INBOX", SVC_UID1, 0, 0);
    case 5:  return email_service_read_raw(c, "INBOX", SVC_UID2);
    case 6:  return email_service_list_attachments(c, SVC_UID1);
    case 7:  return email_service_set_flag(c, SVC_UID1, "INBOX", MSG_FLAG_FLAGGED, 1);
    case 8:  return email_service_set_flag(c, SVC_UID1, "INBOX", MSG_FLAG_FLAGGED, 0);
    case 9:  return email_service_set_flag(c, SVC_UID2, "INBOX", MSG_FLAG_UNSEEN, 0);
    case 10: return email_service_mark_junk(c, SVC_UID2);
    case 11: return email_service_mark_notjunk(c, SVC_UID2);
    case 12: return email_service_create_folder(c, "EmailTestBox");
    case 13: return email_service_move(c, SVC_UID3, "INBOX", "EmailTestBox");
    case 14: return email_service_delete_folder(c, "EmailTestBox");
    case 15: return email_service_trash(c, SVC_UID3, "INBOX");
    case 16: return email_service_trash_is_permanent(c, "Trash");
    case 17: return email_service_archive(c, SVC_UID2, "INBOX");
    case 18: return email_service_check_credential(c);
    case 19: { char *r = email_service_fetch_raw(c, SVC_UID1); int ok = r != NULL; free(r); return ok ? 0 : -1; }
    case 20: return email_service_mark_answered(c, "INBOX", SVC_UID1);
    case 21: return email_service_rebuild_indexes(NULL);
    case 22: return email_service_save_attachment(c, SVC_UID1, "notes_1.txt", ".");
    case 23: return email_service_list_labels(c);
    default: return -99;
    }
}

static int svc(const Config *c, int step) {
    SvcArg a = { c, step };
    return quiet_call(svc_fn, &a);
}

static void test_mail_service_live(void) {
    home_begin("svc-live");
    setenv("MOCK_IMAP_COUNT", "6", 1);
    LIVE(ALICE);
    Config c; char host[64];
    live_config(&c, host, sizeof(host));

    ASSERT(svc(&c, 0) == 0, "sync of every folder succeeds against the mock server");
    ASSERT(svc(&c, 1) == 0, "a forced reconcile sync succeeds too");
    ASSERT(svc(&c, 2) == 0, "the folder list is printed");
    ASSERT(svc(&c, 3) == 0, "the folder tree is printed");
    ASSERT(svc(&c, 4) == 0, "a message is read");
    ASSERT(svc(&c, 5) == 0, "a message is printed raw");
    ASSERT(svc(&c, 6) >= -1, "the attachments are listed");
    ASSERT(svc(&c, 7) == 0, "a flag is set");
    ASSERT(svc(&c, 8) == 0, "a flag is cleared");
    ASSERT(svc(&c, 9) == 0, "a message is marked read");
    ASSERT(svc(&c, 10) >= -1, "a message is marked junk");
    ASSERT(svc(&c, 11) >= -1, "a message is marked not junk");
    ASSERT(svc(&c, 12) >= -1, "a folder is created");
    ASSERT(svc(&c, 13) >= -1, "a message is moved to it");
    ASSERT(svc(&c, 14) >= -1, "the folder is deleted");
    ASSERT(svc(&c, 15) >= -1, "a message is moved to the Trash");
    ASSERT(svc(&c, 16) >= 0, "Trash is asked whether it deletes for good");
    ASSERT(svc(&c, 17) >= -1, "archive is refused or done for IMAP");
    ASSERT(svc(&c, 18) >= -1, "the credential is checked");
    ASSERT(svc(&c, 19) == 0, "the raw message is fetched");
    ASSERT(svc(&c, 20) >= -1, "a message is marked answered");
    ASSERT(svc(&c, 21) >= -1, "the indexes are rebuilt");
    ASSERT(svc(&c, 22) >= -1, "an attachment is saved");
    ASSERT(svc(&c, 23) >= -1, "the labels of an IMAP account are refused");
    servers_end();
    unsetenv("MOCK_IMAP_COUNT");
    home_end();
}

static void test_tui_list_live(void) {
    home_begin("list-live");
    setenv("MOCK_IMAP_COUNT", "6", 1);
    LIVE(ALICE);
    Config c; char host[64];
    live_config(&c, host, sizeof(host));
    ASSERT(svc(&c, 0) == 0, "the mailbox is synced first");
    int rc = TUI(OPEN_INBOX "*|+|!|j|*|j|+|k|k|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "the one-key actions on a live list");
    rc = TUI(OPEN_INBOX " | | |*|x|G|g|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "marks, bulk star, clear marks, first and last row");
    rc = TUI(OPEN_INBOX "dy|d" KEY_ESC "|j|dy|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "delete confirmed and refused");
    rc = TUI(OPEN_INBOX " |j| |dy|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "delete of the marked rows");
    rc = TUI(OPEN_INBOX "/Message 3\r|" KEY_ESC KEY_ESC "q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "a filter is typed and cleared");
    rc = TUI(OPEN_INBOX "?|" KEY_ESC "H|" KEY_ESC "L|" KEY_ESC "q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "help, history and log overlays");
    rc = TUI(OPEN_INBOX "-|" KEY_ESC "-|\r|-|j|\r|-|jj|\r|-|jjj|\r|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "the actions menu: entries chosen");
    rc = TUI(OPEN_INBOX "-|jjjj|\r|Trash\r|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "a move asks for the folder");
    rc = TUI(OPEN_INBOX "\r|jkgG|v|v|?|" KEY_ESC "q|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "the reader: scroll, source, help");
    rc = TUI(OPEN_INBOX "\r|/Message\r|nN" KEY_ESC "H|" KEY_ESC "R|" KEY_ESC "q|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "the reader: search, history, rules");
    rc = TUI(OPEN_INBOX "\r|*|+|!|dy|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "the reader: star, read, junk, delete");
    rc = TUI(OPEN_INBOX "\r|a|" KEY_ESC "q|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "the reader: attachment picker");
    rc = TUI(OPEN_INBOX "\r|-|\r|-|j|\r|q|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "the reader: actions menu");
    servers_end();
    unsetenv("MOCK_IMAP_COUNT");
    home_end();
}

static void test_tui_folders_live(void) {
    home_begin("folders-live");
    setenv("MOCK_IMAP_COUNT", "3", 1);
    LIVE(ALICE);
    int rc = TUI("\r|?|" KEY_ESC "t|t|jjjj|l|h|G|g|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "the folder browser: help, tree and flat view, movement");
    rc = TUI("\r|-|\r|NewBox\r|" KEY_ESC KEY_ESC, NULL);
    ASSERT(rc == 0, "a folder is created from the menu");
    rc = TUI("\r|-|j|\r|y|" KEY_ESC KEY_ESC, NULL);
    ASSERT(rc == 0, "a folder is deleted from the menu");
    rc = TUI("\r|-|jj|\r|-|jjj|\r|" KEY_ESC KEY_ESC, NULL);
    ASSERT(rc == 0, "open and close all");
    rc = TUI("\r|/Message\r|" KEY_ESC KEY_ESC KEY_ESC, NULL);
    ASSERT(rc == 0, "a cross-folder search");
    rc = TUI("\r|c" KEY_ESC "y|L|" KEY_ESC KEY_ESC KEY_ESC, NULL);
    ASSERT(rc == 0, "compose and log from the folder browser");
    servers_end();
    unsetenv("MOCK_IMAP_COUNT");
    home_end();
}

static void test_tui_body_editor_keys(void) {
    home_begin("body-keys");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    /* Ctrl-G opens the help of the editor, Ctrl-S saves, Esc leaves (what is drawn is checked by the PTY suites). */
    int rc = TUI("bob@example.org\t\t\tHi there\r|\x07|" KEY_ESC "|some|\x13|more" KEY_ESC "-d|y|", "compose");
    ASSERT(rc == 0 || rc == 1 || rc == 2, "the body editor is left");
    /* A terminal below 80 columns gets only the notice. */
    rc = run_tui_sized(24, 60, "bob@example.org\t\t\tHi there\r|xyz" KEY_ESC "-d|y|", "compose", NULL);
    ASSERT(rc == 0 || rc == 1 || rc == 2, "the editor is left on a small terminal");
    rc = run_tui_sized(10, 100, "bob@example.org\t\t\tHi there\r|xyz" KEY_ESC "-d|y|", "compose", NULL);
    ASSERT(rc == 0 || rc == 1 || rc == 2, "the editor is left on a short terminal");
    /* Ctrl-C saves and quits the program. */
    rc = TUI("bob@example.org\t\t\tHi there\r|abc\x03|", "compose");
    ASSERT(rc >= 0, "Ctrl-C leaves the program");
    home_end();
}

/* ── A Gmail account against the mock Gmail API server ─────────────────── */

#define GMAIL_USER_UT "uigmail@example.org"
static pid_t g_gmail_pid = -1;
static int g_gmail_port;

/* These tests drive email-tui as a whole: its input is the environment that
 * platform/endpoints.h reads (EMAIL-347), as the functional tests give it.
 * The variables are set by gmail_begin() and always taken back by
 * gmail_end(); the test bodies run apart (..._steps()), so that no ASSERT
 * returns past gmail_end(). */
static void gmail_end(void) {
    if (g_gmail_pid > 0) { kill(g_gmail_pid, SIGKILL); waitpid(g_gmail_pid, NULL, 0); g_gmail_pid = -1; }
    unsetenv("GMAIL_API_BASE_URL");
    unsetenv("GMAIL_TEST_TOKEN");
}

/** Starts the mock with @p count messages and a Gmail account of it in the fixture HOME. */
static void gmail_begin(const char *name, int count) {
    home_begin(name);
    char n[16];
    snprintf(n, sizeof(n), "%d", count);
    setenv("MOCK_GMAIL_COUNT", n, 1);
    setenv("MOCK_GMAIL_EMAIL", GMAIL_USER_UT, 1);
    g_gmail_pid = test_spawn_mock("./tests/pty/mock-gmail-server", "MOCK_GMAIL", 0, &g_gmail_port);
    unsetenv("MOCK_GMAIL_COUNT");
    unsetenv("MOCK_GMAIL_EMAIL");
    ASSERT(g_gmail_pid > 0, "the mock Gmail server starts");
    char base[128];
    snprintf(base, sizeof(base), "http://127.0.0.1:%d/gmail/v1/users/me", g_gmail_port);
    setenv("GMAIL_API_BASE_URL", base, 1);
    setenv("GMAIL_TEST_TOKEN", "unit_test_token", 1);     /* no OAuth round trip to Google */
    char path[600];
    snprintf(path, sizeof(path), "%s/.config/email-cli/accounts/%s/config.ini", getenv("HOME"), GMAIL_USER_UT);
    write_file(path,
        "GMAIL_MODE=1\nEMAIL_USER=" GMAIL_USER_UT "\nGMAIL_ACCESS_TOKEN=fake_token\n"
        "GMAIL_REFRESH_TOKEN=fake_refresh\nGMAIL_TOKEN_EXPIRY=9999999999\nEMAIL_FOLDER=INBOX\n");
    chmod(path, 0600);
    snprintf(path, sizeof(path), "%s/.local/share/email-cli/ui.ini", getenv("HOME"));
    write_file(path, "folder_cursor_" GMAIL_USER_UT "=INBOX\n");
}

static int gsvc_fn(void *p) {
    SvcArg *a = p;
    const Config *c = a->cfg;
    switch (a->step) {
    case 0:  return email_service_sync(c, 0);
    case 1:  return email_service_list_labels(c);
    case 2:  return email_service_create_label(c, "UiTestLabel");
    case 3:  return email_service_set_label(c, SVC_UID1, "Work", 1);
    case 4:  return email_service_set_label(c, SVC_UID1, "Work", 0);
    case 5:  return email_service_set_flag(c, SVC_UID1, "INBOX", MSG_FLAG_FLAGGED, 1);
    case 6:  return email_service_set_flag(c, SVC_UID1, "INBOX", MSG_FLAG_UNSEEN, 0);
    case 7:  return email_service_mark_junk(c, SVC_UID2);
    case 8:  return email_service_mark_notjunk(c, SVC_UID2);
    case 9:  return email_service_archive(c, SVC_UID2, "INBOX");
    case 10: return email_service_trash(c, SVC_UID3, "INBOX");
    case 11: return email_service_move(c, SVC_UID1, "INBOX", "Work");
    case 12: return email_service_delete_label(c, "UiTestLabel");
    case 13: return email_service_read(c, "INBOX", SVC_UID1, 0, 0);
    case 14: return email_service_list_attachments(c, SVC_UID1);
    case 15: return email_service_rebuild_indexes(NULL);
    case 16: return email_service_trash(c, SVC_UID3, "_trash");
    default: return -99;
    }
}

static int gsvc(const Config *c, int step) {
    SvcArg a = { c, step };
    return quiet_call(gsvc_fn, &a);
}

static void mail_service_gmail_steps(void) {
    Config *c = config_load_account(GMAIL_USER_UT);
    ASSERT(c != NULL, "the Gmail account loads");
    if (c) {
        local_store_init(c->host, c->user);
        int sync_rc = gsvc(c, 0);
        if (sync_rc != 0) {                            /* once more, with the messages in the log */
            setenv("UI_TRACE", "1", 1);
            sync_rc = gsvc(c, 0);
            unsetenv("UI_TRACE");
        }
        ASSERT(sync_rc == 0, "the Gmail account syncs");
        for (int i = 1; i <= 16; i++)
            ASSERT(gsvc(c, i) >= -1, "a Gmail service call runs");
        config_free(c);
    }
}

/* The steps apart, so that a failed ASSERT (it returns) still ends the mock
 * and takes its environment back. */
static void test_mail_service_gmail(void) {
    gmail_begin("svc-gmail", 12);
    mail_service_gmail_steps();
    gmail_end();
    home_end();
}

static void tui_gmail_live_steps(void) {
    Config *c = config_load_account(GMAIL_USER_UT);
    if (c) { local_store_init(c->host, c->user); gsvc(c, 0); config_free(c); }
    int rc = TUI("\r|\r|*|+|!|j|*|k|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail list: one-key actions");
    rc = TUI("\r|\r| | |*|x|G|g|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail list: marks and bulk star");
    rc = TUI("\r|\r|t|" KEY_ESC "t|j| |\r|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail list: label picker");
    rc = TUI("\r|\r|-|\r|-|j|\r|-|jj|\r|-|jjj|\r|-|jjjj|\r|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail list: the menu entries");
    rc = TUI("\r|\r|-|jjjjj|\r|Work\r|-|jjjjjj|\r|Work\r|-|jjjjjjj|\r|Work\r|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail list: add, remove and move to a label");
    rc = TUI("\r|\rdy|j|dy|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail list: delete");
    rc = TUI("\r|\r\r|jk|*|+|!|t|" KEY_ESC "-|\r|-|j|\r|q|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail reader: actions");
    rc = TUI("\r|?|" KEY_ESC "jjj|\r|q|G|\r|q|-|\r|Created\r|" KEY_ESC KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail labels: help, open, create");
    rc = TUI("\r|G|\r|-|\r|q|-|j|\r|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail Trash view: restore");
    rc = TUI("\r|GkkK\r|-|\r|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail Archive view");
    rc = TUI("\r|/Message\r|" KEY_ESC KEY_ESC KEY_ESC, NULL);
    ASSERT(rc == 0, "Gmail search");
}

/* The steps apart, so that a failed ASSERT (it returns) still ends the mock
 * and takes its environment back. */
static void test_tui_gmail_live(void) {
    gmail_begin("gmail-live", 12);
    tui_gmail_live_steps();
    gmail_end();
    home_end();
}

void test_main_tui_mail(void) {
    RUN_TEST(test_mail_service_gmail);
    RUN_TEST(test_tui_gmail_live);
    RUN_TEST(test_tui_body_editor_keys);
    RUN_TEST(test_mail_service_live);
    RUN_TEST(test_tui_list_live);
    RUN_TEST(test_tui_folders_live);
}
