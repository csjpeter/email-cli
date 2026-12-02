/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-05-08 */
/* PTY tests of file attachments in compose. */
/**
 * @file test_pty_attachment.c
 * @brief PTY tests for file attachment support in compose (US-84)
 *        and the post-compose review screen (US-85).
 *
 * These are SPECIFICATION tests written before the feature exists (TDD).
 * They will fail until US-84 and US-85 are implemented.
 *
 * Usage: test-pty-attachment <email-tui> <mock-imap-server> <mock-smtp-server>
 *
 * Test groups:
 *   TC-AT-01 … TC-AT-11   Attach field in pre-compose dialog  (US-84)
 *   TC-PCR-01 … TC-PCR-16 Post-compose review screen          (US-85)
 */

#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 600

#include "ptytest.h"
#include "pty_await.h"
#include "pty_assert.h"
#include "wait_scale.h"
#include "test_scratch.h"
#include "pty_editor.h"

#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* EMAIL-175: sending is in the review screen's '-' menu (row 0) and asks
 * first, naming the recipients; removing the last attachment is row 2. */
#define REVIEW_SEND(s) do { pty_send_str((s), "-"); \
    pty_wait_for((s), "Actions", 8000); pty_settle((s), 200); \
    pty_send_key((s), PTY_KEY_ENTER); \
    pty_wait_for((s), "Yes", 8000); pty_send_str((s), "y"); } while (0)
#define REVIEW_UNATTACH(s) do { pty_send_str((s), "-"); \
    pty_wait_for((s), "Actions", 8000); pty_settle((s), 200); \
    pty_send_key((s), PTY_KEY_DOWN); pty_send_key((s), PTY_KEY_DOWN); \
    pty_send_key((s), PTY_KEY_ENTER); } while (0)

/* ── Test globals ───────────────────────────────────────────────────── */

int g_tests_run    = 0;
int g_tests_failed = 0;

static char g_tui_bin[512];
static char g_imap_bin[512];
static char g_smtp_bin[512];

static char g_test_home[512];
static char g_old_home[512];

static char g_attach_file1[600];  /* report.pdf (stub) */
static char g_attach_file2[600];  /* notes.txt */

static pid_t g_imap_pid = -1;
static pid_t g_smtp_pid = -1;
static int   g_imap_port = 0;   /* both ports are picked by the kernel */
static int   g_smtp_port = 0;

#define WAIT_MS (6000 * wait_scale())
/* A positive screen assertion waits for the text (EMAIL-224): under ASan or
 * Valgrind the program redraws slowly, and a read in between sees half a screen. */
#undef ASSERT_SCREEN_CONTAINS
#define ASSERT_SCREEN_CONTAINS(s, text) ASSERT_WAIT_FOR(s, text, WAIT_MS)
#define SETTLE_MS  400
#define ROWS 24
#define COLS 120

#define SHIFT_TAB "\x1b[Z"   /* Shift-Tab escape sequence */

#include "run_test.h"


/* ── Config / directory helpers ─────────────────────────────────────── */

static void mkdirs(void)
{
    char d[600];
#define MK(path) snprintf(d, sizeof(d), "%s/" path, g_test_home); mkdir(d, 0700)
    MK(".config");
    MK(".config/email-cli");
    MK(".config/email-cli/accounts");
    MK(".config/email-cli/accounts/testuser");
    MK(".local");
    MK(".local/share");
    MK(".local/share/email-cli");
    MK(".local/share/email-cli/accounts");
    MK(".local/share/email-cli/accounts/testuser");
    MK(".local/share/email-cli/accounts/testuser/manifests");
    MK("attachments");
#undef MK
}

static void write_config(void)
{
    mkdirs();
    char path[700];
    snprintf(path, sizeof(path),
             "%s/.config/email-cli/accounts/testuser/config.ini", g_test_home);
    FILE *fp = fopen(path, "w");
    if (!fp) {                       /* a fixture that cannot be made fails the run */
        fprintf(stderr, "attachment: cannot write %s\n", path);
        g_tests_failed++;
        return;
    }
    fprintf(fp,
        "EMAIL_HOST=imaps://localhost:%d\n"
        "EMAIL_USER=testuser@example.com\n"
        "EMAIL_PASS=testpass\n"
        "EMAIL_FOLDER=INBOX\n"
        "SMTP_HOST=smtps://localhost:%d\n"
        "SMTP_PORT=%d\n"
        "SMTP_USER=testuser@example.com\n"
        "SMTP_PASS=testpass\n"
        "SSL_NO_VERIFY=1\n", g_imap_port, g_smtp_port, g_smtp_port);
    fclose(fp);
    chmod(path, 0600);
}

static void write_attach_files(void)
{
    snprintf(g_attach_file1, sizeof(g_attach_file1),
             "%s/attachments/report.pdf", g_test_home);
    snprintf(g_attach_file2, sizeof(g_attach_file2),
             "%s/attachments/notes.txt", g_test_home);

    FILE *f;
    f = fopen(g_attach_file1, "w");
    if (f) { fprintf(f, "%%PDF-1.4 stub\n"); fclose(f); }

    f = fopen(g_attach_file2, "w");
    if (f) { fprintf(f, "Meeting notes:\n- Item 1\n"); fclose(f); }
}

static void write_contacts_tsv(void)
{
    char path[700];
    snprintf(path, sizeof(path),
             "%s/.local/share/email-cli/accounts/testuser/contacts.tsv",
             g_test_home);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "alice@example.com\tAlice Example\t10\n");
    fprintf(f, "bob.smith@acme.com\tBob Smith\t8\n");
    fclose(f);
}

/* ── Mock server management ─────────────────────────────────────────── */

/* *port is 0 the first time (the kernel picks) and the previous instance's
 * port on a restart, because the config names it.  Returns once the mock has
 * bound the port and published it. */
static void start_server(const char *bin, const char *prefix, pid_t *pid,
                         int *port)
{
    int bound = 0;
    *pid = test_spawn_mock(bin, prefix, *port, &bound);
    if (*pid < 0) {
        fprintf(stderr, "attachment: %s did not start\n", bin);
        g_tests_failed++;
        return;
    }
    *port = bound;
}

static void stop_server(pid_t *pid)
{
    if (*pid > 0) { kill(*pid, SIGTERM); waitpid(*pid, NULL, 0); *pid = -1; }
}

static void restart_servers(void)
{
    pty_editor_forget_draft(g_test_home);
    stop_server(&g_imap_pid);
    stop_server(&g_smtp_pid);
    start_server(g_imap_bin, "MOCK_IMAP", &g_imap_pid, &g_imap_port);
    start_server(g_smtp_bin, "MOCK_SMTP", &g_smtp_pid, &g_smtp_port);
}

/* ── TUI session helpers ─────────────────────────────────────────────── */

static PtySession *tui_run(void)
{
    const char *args[] = { g_tui_bin, NULL };
    PtySession *s = pty_open(COLS, ROWS);
    if (!s) return NULL;
    if (pty_run(s, args) != 0) { pty_close(s); return NULL; }
    return s;
}

static PtySession *tui_open_to_inbox(void)
{
    PtySession *s = tui_run();
    if (!s) return NULL;
    if (pty_wait_for(s, "testuser", WAIT_MS) != 0) { pty_close(s); return NULL; }
    pty_send_key(s, PTY_KEY_ENTER);
    if (pty_wait_for(s, "INBOX", WAIT_MS) != 0) { pty_close(s); return NULL; }
    pty_send_key(s, PTY_KEY_HOME);
    for (int i = 0; i < 6; i++) { pty_send_key(s, PTY_KEY_DOWN); pty_settle(s, 50); }
    pty_send_key(s, PTY_KEY_ENTER);
    if (pty_wait_for(s, "message(s)", WAIT_MS) != 0) { pty_close(s); return NULL; }
    return s;
}

/* Navigate compose dialog to Attach field: Tab×4 from To */
static void nav_to_attach_field(PtySession *s)
{
    pty_send_key(s, PTY_KEY_TAB);   /* To → Cc      */
    pty_send_key(s, PTY_KEY_TAB);   /* Cc → Bcc     */
    pty_send_key(s, PTY_KEY_TAB);   /* Bcc → Subject */
    pty_send_key(s, PTY_KEY_TAB);   /* Subject → Attach */
    pty_settle(s, 100);
}

/* ══════════════════════════════════════════════════════════════════════
 * TC-AT — Attach field in pre-compose dialog (US-84)
 * ══════════════════════════════════════════════════════════════════════ */

/* TC-AT-01: Compose dialog shows an "Attach:" field */
static void test_attach_field_visible(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-01: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "Attach:");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-02: Tab from Subject moves focus to Attach field */
static void test_attach_field_tab_from_subject(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-02: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    char dir[700];
    snprintf(dir, sizeof(dir), "%s/attachments", g_test_home);
    pty_send_str(s, dir);
    ASSERT_SCREEN_CONTAINS(s, "attachments");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-03: Typing partial path shows file-browser dropdown */
static void test_attach_dropdown_on_partial_path(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-03: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    char prefix[600];
    snprintf(prefix, sizeof(prefix), "%s/attachments/", g_test_home);
    pty_send_str(s, prefix);
    ASSERT_SCREEN_CONTAINS(s, "report.pdf");
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-04: Tab in Attach field completes the first match */
static void test_attach_tab_completion_cycles(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-04: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    char prefix[600];
    snprintf(prefix, sizeof(prefix), "%s/attachments/rep", g_test_home);
    pty_send_str(s, prefix);
    pty_settle(s, 200);
    pty_send_key(s, PTY_KEY_TAB);
    ASSERT_SCREEN_CONTAINS(s, "report.pdf");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-05: Enter with complete file path adds file to attachment list */
static void test_attach_enter_adds_file(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-05: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    pty_send_str(s, g_attach_file1);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_SCREEN_CONTAINS(s, "report.pdf");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-06: Non-existent path shows inline error "File not found" */
static void test_attach_nonexistent_shows_error(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-06: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    char missing[700];
    snprintf(missing, sizeof(missing), "%s/does-not-exist-xyz-404.pdf", g_test_home);
    pty_send_str(s, missing);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_SCREEN_CONTAINS(s, "File not found");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-07: Attaching a directory path shows inline error "Not a file" */
static void test_attach_directory_shows_error(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-07: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    char dir[600];
    snprintf(dir, sizeof(dir), "%s/attachments/", g_test_home);
    pty_send_str(s, dir);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_SCREEN_CONTAINS(s, "Not a file");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-08: [d] while Attach field focused removes last attachment */
static void test_attach_d_removes_last(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-08: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    pty_send_str(s, g_attach_file1);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_SCREEN_CONTAINS(s, "report.pdf");
    pty_send_str(s, "d");
    PTY_AWAIT(s, !pty_screen_contains(s, "report.pdf"));
    ASSERT_SCREEN_NOT_CONTAINS(s, "report.pdf");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-09: Multiple attachments can be added sequentially */
static void test_attach_multiple_files(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-09: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    pty_send_str(s, g_attach_file1);
    pty_send_key(s, PTY_KEY_ENTER);
    pty_settle(s, 200);
    pty_send_str(s, g_attach_file2);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_SCREEN_CONTAINS(s, "report.pdf");
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-10: Shift-Tab from Attach field moves back to Subject */
static void test_attach_shift_tab_back_to_subject(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-10: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    pty_send_str(s, SHIFT_TAB);
    pty_settle(s, 100);
    pty_send_str(s, "ShiftTabTest");
    ASSERT_SCREEN_CONTAINS(s, "ShiftTabTest");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-11: Confirming dialog with attachment shows it in the review screen */
static void test_attach_shown_in_review(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-11: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    pty_send_str(s, "alice@example.com");
    pty_send_key(s, PTY_KEY_TAB);
    pty_send_key(s, PTY_KEY_TAB);
    pty_send_key(s, PTY_KEY_TAB);
    pty_send_str(s, "Test with attachment");
    nav_to_attach_field(s);
    pty_send_str(s, g_attach_file1);
    pty_send_key(s, PTY_KEY_ENTER);
    pty_settle(s, 200);
    /* Confirm: opens the body editor, then the review screen */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT(pty_editor_type_and_leave(s, "Test body") == 0, "body editor opens");
    ASSERT_WAIT_FOR(s, "Review", WAIT_MS);
    ASSERT_WAIT_FOR(s, "report.pdf", WAIT_MS);
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-AT-12 (EMAIL-291): Ctrl-O opens the file chooser; the file is picked by
 * browsing (the directory typed so far is where it opens) and added. */
static void test_attach_file_chooser_browse(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-12: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    char dir[700];
    snprintf(dir, sizeof(dir), "%s/attachments/", g_test_home);
    pty_send_str(s, dir);
    pty_send_str(s, "\x0f");                          /* Ctrl-O */
    ASSERT_SCREEN_CONTAINS(s, "Attach file");
    ASSERT_SCREEN_CONTAINS(s, "report.pdf");           /* the directory list */
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");
    pty_send_str(s, "report");                         /* typed after the directory */
    pty_send_key(s, PTY_KEY_TAB);                      /* completes to report.pdf */
    pty_send_key(s, PTY_KEY_ENTER);                    /* the file is chosen */
    PTY_AWAIT(s, !pty_screen_contains(s, "Attach file"));
    ASSERT_SCREEN_NOT_CONTAINS(s, "Attach file");
    pty_send_key(s, PTY_KEY_ENTER);                    /* adds the path now in the field */
    ASSERT_SCREEN_CONTAINS(s, "report.pdf");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-13 (EMAIL-291): the chooser's typing field takes a full path. */
static void test_attach_file_chooser_typing(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-13: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    char dir[700];
    snprintf(dir, sizeof(dir), "%s/attachments/", g_test_home);
    pty_send_str(s, dir);
    pty_send_str(s, "\x0f");
    ASSERT_SCREEN_CONTAINS(s, "Attach file");
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");
    pty_send_str(s, "notes.txt");                      /* the whole name typed */
    pty_send_key(s, PTY_KEY_ENTER);
    PTY_AWAIT(s, !pty_screen_contains(s, "Attach file"));
    ASSERT_SCREEN_NOT_CONTAINS(s, "Attach file");
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-AT-14 (EMAIL-291): Esc in the chooser leaves the field as it was. */
static void test_attach_file_chooser_cancel(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-AT-14: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    pty_send_str(s, "\x0f");
    ASSERT_SCREEN_CONTAINS(s, "Attach file");
    pty_send_key(s, PTY_KEY_ESC);
    PTY_AWAIT(s, (!pty_screen_contains(s, "Attach file")) &&
                 (pty_screen_contains(s, "New Message")));
    ASSERT_SCREEN_NOT_CONTAINS(s, "Attach file");
    ASSERT_SCREEN_CONTAINS(s, "New Message");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* ══════════════════════════════════════════════════════════════════════
 * TC-PCR — Post-compose review screen (US-85)
 * ══════════════════════════════════════════════════════════════════════ */

/*
 * Helper: compose, fill To+Subject, confirm dialog → editor (fake) → review.
 * Returns open session on review screen, or NULL on failure.
 */
static PtySession *compose_to_review(const char *to, const char *subject)
{
    PtySession *s = tui_open_to_inbox();
    if (!s) return NULL;
    pty_send_str(s, "c");
    if (pty_wait_for(s, "New Message", WAIT_MS) != 0) { pty_close(s); return NULL; }
    pty_send_str(s, to);
    pty_send_key(s, PTY_KEY_TAB);   /* To → Cc      */
    pty_send_key(s, PTY_KEY_TAB);   /* Cc → Bcc     */
    pty_send_key(s, PTY_KEY_TAB);   /* Bcc → Subject */
    pty_send_str(s, subject);
    pty_send_key(s, PTY_KEY_ENTER); /* confirm → editor → review */
    if (pty_editor_type_and_leave(s, "Test body") != 0) { pty_close(s); return NULL; }
    /* Wait for the footer, which pcr_render() prints last — waiting for the
     * title alone can return while the body/attachment lines are still being
     * written. */
    if (pty_wait_for(s, "actions (send)", WAIT_MS) != 0) { pty_close(s); return NULL; }
    return s;
}

/* TC-PCR-01: Review screen appears after editor exits (no plain "Send? [y/n]") */
static void test_review_screen_appears(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Review screen test");
    ASSERT(s != NULL, "TC-PCR-01: review screen reached");
    ASSERT_SCREEN_CONTAINS(s, "Review");
    ASSERT_SCREEN_NOT_CONTAINS(s, "Send? [y/n]");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-02: Review screen shows From address */
static void test_review_shows_from(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "From header test");
    ASSERT(s != NULL, "TC-PCR-02: review screen reached");
    ASSERT_SCREEN_CONTAINS(s, "testuser@example.com");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-03: Review screen shows To address */
static void test_review_shows_to(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "To header test");
    ASSERT(s != NULL, "TC-PCR-03: review screen reached");
    ASSERT_SCREEN_CONTAINS(s, "alice@example.com");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-04: Review screen shows Subject */
static void test_review_shows_subject(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "My unique subject");
    ASSERT(s != NULL, "TC-PCR-04: review screen reached");
    ASSERT_SCREEN_CONTAINS(s, "My unique subject");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-05: Review screen shows body line count */
static void test_review_shows_body_lines(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Body count test");
    ASSERT(s != NULL, "TC-PCR-05: review screen reached");
    /* The test typed one line → "1 line" */
    ASSERT_SCREEN_CONTAINS(s, "line");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-06: Review screen shows "(none)" when no attachments */
static void test_review_no_attachments_shown(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "No attach test");
    ASSERT(s != NULL, "TC-PCR-06: review screen reached");
    ASSERT_SCREEN_CONTAINS(s, "(none)");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-07: [s] sends the message and shows confirmation */
static void test_review_s_sends_message(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Send via review");
    ASSERT(s != NULL, "TC-PCR-07: review screen reached");
    REVIEW_SEND(s);
    ASSERT_WAIT_FOR(s, "sent", WAIT_MS);
    pty_close(s);
}

/* EMAIL-175: 's' no longer sends; the '-' menu does, after asking with the
 * recipient named, and No is the default. */
static void test_review_send_asks_default_no(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Ask before send");
    ASSERT(s != NULL, "send asks: review screen reached");
    pty_send_str(s, "s");
    PTY_AWAIT_REDRAW(s, (!pty_screen_contains(s, "Sending")) && (!pty_screen_contains(s, "sent")));
    ASSERT_SCREEN_NOT_CONTAINS(s, "Sending");
    ASSERT_SCREEN_NOT_CONTAINS(s, "sent");
    pty_send_str(s, "-");
    ASSERT_WAIT_FOR(s, "Actions", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "Send");
    ASSERT_SCREEN_CONTAINS(s, "Edit headers");
    ASSERT_SCREEN_CONTAINS(s, "Remove an attachment");
    pty_send_key(s, PTY_KEY_ENTER);                 /* Send */
    ASSERT_WAIT_FOR(s, "alice@example.com?", WAIT_MS);   /* names the recipient */
    pty_send_key(s, PTY_KEY_ENTER);                 /* Enter on the default: No */
    PTY_AWAIT(s, (!pty_screen_contains(s, "alice@example.com?")) &&
                 (!pty_screen_contains(s, "sent")) &&
                 (pty_screen_contains(s, "Review: Message")));
    ASSERT_SCREEN_NOT_CONTAINS(s, "alice@example.com?");
    ASSERT_SCREEN_NOT_CONTAINS(s, "sent");
    ASSERT_SCREEN_CONTAINS(s, "Review: Message");
    REVIEW_SEND(s);                                 /* Yes sends */
    ASSERT_WAIT_FOR(s, "sent", WAIT_MS);
    pty_close(s);
}

/* TC-PCR-08: [e] reopens header dialog pre-filled with current values */
static void test_review_e_reopens_header_dialog(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Edit headers test");
    ASSERT(s != NULL, "TC-PCR-08: review screen reached");
    pty_send_str(s, "e");
    ASSERT_WAIT_FOR(s, "Message", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "alice@example.com");
    ASSERT_SCREEN_CONTAINS(s, "Edit headers test");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}


/* The chooser's field starts with the directory it shows (the current one for
 * the first attachment, EMAIL-309): type the path relative to it. */
static void type_first_attach(PtySession *s, const char *abs)
{
    char cwd[700];
    if (getcwd(cwd, sizeof(cwd))) {
        size_t n = strlen(cwd);
        if (strncmp(abs, cwd, n) == 0 && abs[n] == '/') {
            pty_send_str(s, abs + n + 1);
            return;
        }
    }
    pty_send_str(s, abs);
}

/* EMAIL-115: editing the headers from the review keeps the attachments, shows
 * them in the dialog, and takes the changed values back to the review. */
static void test_review_e_applies_changes(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Before edit");
    ASSERT(s != NULL, "edit applies: review reached");
    pty_send_str(s, "a");
    ASSERT_WAIT_FOR(s, "Add Attachment", WAIT_MS);
    pty_settle(s, 400);
    type_first_attach(s, g_attach_file2);
    pty_settle(s, 400);                         /* the listing is asynchronous */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "Attach:  notes.txt", WAIT_MS);

    pty_send_str(s, "e");
    ASSERT_WAIT_FOR(s, "Edit Message", WAIT_MS);
    PTY_AWAIT(s, pty_screen_contains(s, "notes.txt"));
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");     /* the dialog lists what is attached */
    pty_send_key(s, PTY_KEY_TAB);               /* starts on Cc: Cc -> Bcc */
    pty_send_str(s, "carol@example.com");
    pty_send_key(s, PTY_KEY_TAB);               /* Bcc -> Subject */
    pty_send_str(s, " changed");
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);      /* the footer is drawn last */
    ASSERT_SCREEN_CONTAINS(s, "Before edit changed");
    ASSERT_SCREEN_CONTAINS(s, "carol@example.com");
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-09: [b] reopens editor; review reappears with updated line count */
static void test_review_b_reopens_editor(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Edit body test");
    ASSERT(s != NULL, "TC-PCR-09: review screen reached");
    pty_send_str(s, "b");
    /* The editor holds "Test body"; a new first line makes 2 lines total.
     * (Typed Enter is a newline in the editor.)
     * Wait for the new count, not for "Review" — that string is still on
     * screen from the previous render and would match immediately. */
    ASSERT(pty_editor_type_and_leave(s, "first\r") == 0, "body editor reopens");
    ASSERT_WAIT_FOR(s, "2 lines", WAIT_MS);
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-10: [a] opens attachment picker; picked file appears in review */
static void test_review_a_opens_attach_picker(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Attach from review");
    ASSERT(s != NULL, "TC-PCR-10: review screen reached");
    pty_send_str(s, "a");
    PTY_AWAIT_REDRAW(s, pty_screen_contains(s, "Attach"));
    /* Picker overlay visible */
    ASSERT_SCREEN_CONTAINS(s, "Attach");
    type_first_attach(s, g_attach_file2);
    pty_settle(s, 400);                         /* the listing is asynchronous */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "Attach:  notes.txt", WAIT_MS);
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}


/* EMAIL-309: [a] opens the file chooser at once (no Path prompt); a directory
 * is entered, not attached; Esc gives up. */
static void test_review_picker_errors(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Picker errors");
    ASSERT(s != NULL, "picker errors: review reached");

    pty_send_str(s, "a");
    ASSERT_WAIT_FOR(s, "Add Attachment", WAIT_MS);
    ASSERT_SCREEN_NOT_CONTAINS(s, "Path:");
    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);      /* back on the review screen */
    ASSERT_SCREEN_CONTAINS(s, "(none)");

    pty_send_str(s, "a");                       /* Enter on the empty choice finishes */
    ASSERT_WAIT_FOR(s, "Add Attachment", WAIT_MS);
    pty_send_key(s, PTY_KEY_ENTER);
    pty_settle(s, 300);
    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "(none)");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* EMAIL-309: a path with ~ is expanded by the chooser's field; Tab completes. */
static void test_review_picker_tab_and_backspace(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Picker tab");
    ASSERT(s != NULL, "picker tab: review reached");

    pty_send_str(s, "a");
    ASSERT_WAIT_FOR(s, "Add Attachment", WAIT_MS);
    type_first_attach(s, g_attach_file1);
    pty_settle(s, 400);                         /* the listing is asynchronous */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "Attach:  report.pdf", WAIT_MS);
    pty_send_str(s, "a");                       /* opens where the last one was */
    ASSERT_WAIT_FOR(s, "Add Attachment", WAIT_MS);
    pty_send_str(s, "not");
    pty_settle(s, 400);                         /* the listing is asynchronous */
    pty_send_key(s, PTY_KEY_TAB);               /* completes to notes.txt */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* EMAIL-309: several attachments in turn; the chooser starts where the last
 * one was, so the bare file name is enough the second time. */
static void test_review_picker_several(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Picker several");
    ASSERT(s != NULL, "picker several: review reached");
    pty_send_str(s, "a");
    ASSERT_WAIT_FOR(s, "Add Attachment", WAIT_MS);
    type_first_attach(s, g_attach_file1);
    pty_settle(s, 400);                         /* the listing is asynchronous */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "Attach:  report.pdf", WAIT_MS);
    pty_send_str(s, "a");
    ASSERT_WAIT_FOR(s, "Add Attachment", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");     /* opened in the last attachment's directory */
    pty_send_str(s, "notes.txt");
    pty_settle(s, 400);                         /* the listing is asynchronous */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "report.pdf");
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* EMAIL-309: the ninth attachment is refused with a message on the review. */
static void test_review_picker_max_attachments(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Picker max");
    ASSERT(s != NULL, "picker max: review reached");
    for (int i = 0; i < 8; i++) {
        pty_send_str(s, "a");
        ASSERT_WAIT_FOR(s, "Add Attachment", WAIT_MS);
        if (i == 0) type_first_attach(s, g_attach_file2);
        else pty_send_str(s, "notes.txt");
        pty_settle(s, 400);                     /* the listing is asynchronous */
        pty_send_key(s, PTY_KEY_ENTER);
        ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);
        pty_settle(s, 100);
    }
    pty_send_str(s, "a");
    ASSERT_WAIT_FOR(s, "Add Attachment", WAIT_MS);
    pty_send_str(s, "notes.txt");
    pty_settle(s, 400);                         /* the listing is asynchronous */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "Max attachments (8) reached", WAIT_MS);
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* The same limit in the Attach field of the compose dialog. */
static void test_attach_field_max_attachments(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "field max: inbox reached");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    nav_to_attach_field(s);
    for (int i = 0; i < 8; i++) {
        pty_send_str(s, g_attach_file2);
        pty_send_key(s, PTY_KEY_ENTER);
        pty_settle(s, 150);
    }
    pty_send_str(s, g_attach_file2);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "Max attachments (8) reached", WAIT_MS);
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-PCR-11: [d] removes last attachment; "(none)" shown when list empty */
static void test_review_d_removes_attachment(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Remove attach test");
    ASSERT(s != NULL, "TC-PCR-11: review reached");
    /* Add via [a] */
    pty_send_str(s, "a");
    pty_settle(s, 200);
    type_first_attach(s, g_attach_file1);
    pty_settle(s, 400);                         /* the listing is asynchronous */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "report.pdf", WAIT_MS);
    /* Remove via the '-' menu */
    REVIEW_UNATTACH(s);
    PTY_AWAIT(s, (!pty_screen_contains(s, "report.pdf")) && (pty_screen_contains(s, "(none)")));
    ASSERT_SCREEN_NOT_CONTAINS(s, "report.pdf");
    ASSERT_SCREEN_CONTAINS(s, "(none)");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* EMAIL-168: '?' opens the review screen's help; with several attachments
 * the menu asks which one to remove; 'd' and 's' do nothing by themselves. */
static void test_review_help_and_pick_attachment(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Pick attach test");
    ASSERT(s != NULL, "EMAIL-168: review reached");
    pty_send_str(s, "?");
    ASSERT_WAIT_FOR(s, "Review help", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "Edit headers");
    ASSERT_SCREEN_CONTAINS(s, "Discard");
    pty_send_key(s, PTY_KEY_ESC);
    PTY_AWAIT_REDRAW(s, pty_screen_contains(s, "Review") && !pty_screen_contains(s, "Review help"));
    ASSERT_SCREEN_CONTAINS(s, "Review");
    pty_send_str(s, "a");
    pty_settle(s, 200);
    type_first_attach(s, g_attach_file1);
    pty_settle(s, 400);                         /* the listing is asynchronous */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "Attach:  report.pdf", WAIT_MS);
    pty_send_str(s, "a");
    ASSERT_WAIT_FOR(s, "Add Attachment", WAIT_MS);
    pty_send_str(s, "notes.txt");
    pty_settle(s, 400);                         /* the listing is asynchronous */
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);
    pty_send_str(s, "d");                       /* d does nothing */
    PTY_AWAIT(s, (pty_screen_contains(s, "report.pdf")) && (pty_screen_contains(s, "notes.txt")));
    ASSERT_SCREEN_CONTAINS(s, "report.pdf");
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");
    REVIEW_UNATTACH(s);
    ASSERT_WAIT_FOR(s, "Remove which attachment", WAIT_MS);
    pty_send_str(s, "1");                       /* the first, not the last */
    PTY_AWAIT(s, (!pty_screen_contains(s, "report.pdf")) && (pty_screen_contains(s, "notes.txt")));
    ASSERT_SCREEN_NOT_CONTAINS(s, "report.pdf");
    ASSERT_SCREEN_CONTAINS(s, "notes.txt");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-12: [q] asks discard confirmation; [n] returns to review */
static void test_review_q_asks_discard_confirm(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Cancel test");
    ASSERT(s != NULL, "TC-PCR-12: review reached");
    pty_send_str(s, "q");
    ASSERT_SCREEN_CONTAINS(s, "Discard");
    pty_send_str(s, "n");
    ASSERT_SCREEN_CONTAINS(s, "Review");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-13: [q]+[y] discards and returns to inbox */
static void test_review_q_y_cancels(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Discard confirm");
    ASSERT(s != NULL, "TC-PCR-13: review reached");
    pty_send_str(s, "q");
    ASSERT_WAIT_FOR(s, "Discard", WAIT_MS);
    pty_send_str(s, "y");
    ASSERT_WAIT_FOR(s, "[Press any key to return to inbox]", WAIT_MS);
    pty_send_str(s, " ");
    ASSERT_WAIT_FOR(s, "message(s)", WAIT_MS);
    pty_close(s);
}

/* TC-PCR-14: Esc triggers discard confirmation like [q] */
static void test_review_esc_asks_discard_confirm(void)
{
    restart_servers();
    PtySession *s = compose_to_review("alice@example.com", "Esc cancel test");
    ASSERT(s != NULL, "TC-PCR-14: review reached");
    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_SCREEN_CONTAINS(s, "Discard");
    pty_send_str(s, "y");
    pty_close(s);
}

/* TC-PCR-15: an empty To never reaches the review: the dialog refuses it
 * (the editor holds the body only, so no header can be blanked there). */
static void test_review_empty_to_disables_send(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-PCR-15: inbox opens");
    pty_send_str(s, "c");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, "To: is empty", WAIT_MS);
    ASSERT_SCREEN_NOT_CONTAINS(s, "Review: Message");
    pty_send_key(s, PTY_KEY_ESC);
    pty_close(s);
}

/* TC-PCR-16: Reply flow also uses the review screen (not plain y/n) */
static void test_review_reply_uses_review_screen(void)
{
    restart_servers();
    PtySession *s = tui_open_to_inbox();
    ASSERT(s != NULL, "TC-PCR-16: inbox opens");
    pty_send_key(s, PTY_KEY_HOME);
    pty_send_key(s, PTY_KEY_DOWN);
    pty_settle(s, 100);
    pty_send_str(s, "r");
    ASSERT_WAIT_FOR(s, "Reply", WAIT_MS);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT(pty_editor_type_and_leave(s, NULL) == 0, "TC-PCR-16: body editor opens");
    ASSERT_WAIT_FOR(s, "Review", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "Review");
    ASSERT_SCREEN_NOT_CONTAINS(s, "Send? [y/n]");
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    pty_close(s);
}

/* ── EMAIL-307: email-tui embed reply ────────────────────────────────── */

static PtySession *embed_reply_open(const char **extra)
{
    const char *args[16];
    int n = 0;
    args[n++] = g_tui_bin;
    args[n++] = "embed";
    for (int i = 0; extra[i] && n < 15; i++) args[n++] = extra[i];
    args[n] = NULL;
    PtySession *s = pty_open(COLS, ROWS);
    if (!s) return NULL;
    if (pty_run(s, args) != 0) { pty_close(s); return NULL; }
    return s;
}

static void test_embed_reply_send(void)
{
    restart_servers();
    const char *a[] = {"reply", "1", "--account", "testuser", "--json", NULL};
    PtySession *s = embed_reply_open(a);
    ASSERT(s != NULL, "embed reply: opens");
    ASSERT_WAIT_FOR(s, "Reply", WAIT_MS);
    ASSERT_SCREEN_NOT_CONTAINS(s, "Email Account");
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT(pty_editor_type_and_leave(s, "Embedded body") == 0, "embed reply: editor opens");
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);
    REVIEW_SEND(s);
    ASSERT(pty_wait_exit(s, 8000) == 0, "embed reply: the send ends the program with 0");
    ASSERT_WAIT_FOR(s, "{\"sent\":true,\"uid\":\"1\",\"folder\":\"INBOX\",\"id\":\"<", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "\"cancelled\":false}");
    pty_close(s);
}

static void test_embed_reply_all_opens(void)
{
    restart_servers();
    const char *a[] = {"reply", "1", "--all", "--account", "testuser", NULL};
    PtySession *s = embed_reply_open(a);
    ASSERT(s != NULL, "embed reply --all: opens");
    ASSERT_WAIT_FOR(s, "Reply All", WAIT_MS);
    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "Discard what was typed?", WAIT_MS);
    pty_send_str(s, "y");
    ASSERT(pty_wait_exit(s, 5000) == 2, "embed reply --all: Esc exits with 2");
    pty_close(s);
}

static void test_embed_reply_esc_cancels(void)
{
    restart_servers();
    const char *a[] = {"reply", "1", "--account", "testuser", "--json", NULL};
    PtySession *s = embed_reply_open(a);
    ASSERT(s != NULL, "embed reply esc: opens");
    ASSERT_WAIT_FOR(s, "Reply", WAIT_MS);
    pty_send_key(s, PTY_KEY_ESC);
    ASSERT_WAIT_FOR(s, "Discard what was typed?", WAIT_MS);
    pty_send_str(s, "y");
    ASSERT(pty_wait_exit(s, 5000) == 2, "embed reply: Esc exits with 2");
    ASSERT_WAIT_FOR(s, "{\"sent\":false,\"uid\":\"1\",\"folder\":\"INBOX\",\"id\":\"\",\"cancelled\":true}", WAIT_MS);
    pty_close(s);
}

static void test_embed_reply_review_discard_cancels(void)
{
    restart_servers();
    const char *a[] = {"reply", "1", "--account", "testuser", NULL};
    PtySession *s = embed_reply_open(a);
    ASSERT(s != NULL, "embed reply discard: opens");
    ASSERT_WAIT_FOR(s, "Reply", WAIT_MS);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT(pty_editor_type_and_leave(s, "x") == 0, "embed reply discard: editor opens");
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);
    pty_send_str(s, "q");
    pty_send_str(s, "y");
    ASSERT(pty_wait_exit(s, 5000) == 2, "embed reply: discarding in the review exits with 2");
    pty_close(s);
}

static void test_embed_reply_send_error(void)
{
    restart_servers();
    const char *a[] = {"reply", "1", "--account", "testuser", "--json", NULL};
    PtySession *s = embed_reply_open(a);
    ASSERT(s != NULL, "embed reply send error: opens");
    ASSERT_WAIT_FOR(s, "Reply", WAIT_MS);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT(pty_editor_type_and_leave(s, "x") == 0, "embed reply send error: editor opens");
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);
    stop_server(&g_smtp_pid);                 /* the send cannot succeed */
    REVIEW_SEND(s);
    ASSERT(pty_wait_exit(s, 15000) == 1, "embed reply: a send error exits with 1");
    ASSERT_SCREEN_NOT_CONTAINS(s, "\"sent\":true");
    pty_close(s);
}

static void test_embed_reply_bad_arguments(void)
{
    restart_servers();
    const char *a[] = {"reply", "1", "--account", "nobody", NULL};
    PtySession *s = embed_reply_open(a);
    ASSERT(s != NULL, "embed reply bad account: opens");
    ASSERT_WAIT_FOR(s, "Account 'nobody' not found", WAIT_MS);
    ASSERT(pty_wait_exit(s, 5000) == 1, "embed reply: an unknown account exits with 1");
    pty_close(s);
    const char *b[] = {"reply", "1", NULL};
    s = embed_reply_open(b);
    ASSERT(s != NULL, "embed reply no account: opens");
    ASSERT(pty_wait_exit(s, 5000) == 1, "embed reply: no --account exits with 1");
    pty_close(s);
    const char *c[] = {"show", "1", "--all", "--account", "testuser", NULL};
    s = embed_reply_open(c);
    ASSERT(s != NULL, "embed show --all: opens");
    ASSERT(pty_wait_exit(s, 5000) == 1, "embed show: --all exits with 1");
    pty_close(s);
}

/* ── EMAIL-308: email-tui embed compose ──────────────────────────────── */

static void embed_compose_body_file(char *path, size_t n)
{
    snprintf(path, n, "%s/embed-body.txt", g_test_home);
    FILE *f = fopen(path, "w");
    if (f) { fputs("Body from a file\n", f); fclose(f); }
}

static void test_embed_compose_send(void)
{
    restart_servers();
    char bf[700];
    embed_compose_body_file(bf, sizeof(bf));
    const char *a[] = {"compose", "--account", "testuser", "--to", "bob@example.org",
                       "--subject", "Embedded subject", "--body-file", bf, "--json", NULL};
    PtySession *s = embed_reply_open(a);
    ASSERT(s != NULL, "embed compose: opens");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    ASSERT_SCREEN_NOT_CONTAINS(s, "Email Account");
    ASSERT_SCREEN_CONTAINS(s, "bob@example.org");
    ASSERT_SCREEN_CONTAINS(s, "Embedded subject");
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT_WAIT_FOR(s, PTY_EDITOR_MARK, WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "Body from a file");
    ASSERT(pty_editor_type_and_leave(s, NULL) == 0, "embed compose: editor opens");
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);
    REVIEW_SEND(s);
    ASSERT(pty_wait_exit(s, 8000) == 0, "embed compose: the send ends the program with 0");
    ASSERT_WAIT_FOR(s, "{\"sent\":true,\"id\":\"<", WAIT_MS);
    ASSERT_SCREEN_CONTAINS(s, "\"cancelled\":false}");
    pty_close(s);
}

static void test_embed_compose_esc_cancels(void)
{
    restart_servers();
    const char *a[] = {"compose", "--account", "testuser", "--json", NULL};
    PtySession *s = embed_reply_open(a);
    ASSERT(s != NULL, "embed compose esc: opens");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    pty_send_key(s, PTY_KEY_ESC);
    ASSERT(pty_wait_exit(s, 5000) == 2, "embed compose: Esc exits with 2");
    ASSERT_WAIT_FOR(s, "{\"sent\":false,\"id\":\"\",\"cancelled\":true}", WAIT_MS);
    pty_close(s);
}

static void test_embed_compose_send_error(void)
{
    restart_servers();
    const char *a[] = {"compose", "--account", "testuser", "--to", "bob@example.org",
                       "--subject", "S", "--json", NULL};
    PtySession *s = embed_reply_open(a);
    ASSERT(s != NULL, "embed compose send error: opens");
    ASSERT_WAIT_FOR(s, "New Message", WAIT_MS);
    pty_send_key(s, PTY_KEY_ENTER);
    ASSERT(pty_editor_type_and_leave(s, "x") == 0, "embed compose send error: editor opens");
    ASSERT_WAIT_FOR(s, "actions (send)", WAIT_MS);
    stop_server(&g_smtp_pid);
    REVIEW_SEND(s);
    ASSERT(pty_wait_exit(s, 15000) == 1, "embed compose: a send error exits with 1");
    ASSERT_SCREEN_NOT_CONTAINS(s, "\"sent\":true");
    pty_close(s);
}

static void test_embed_compose_bad_arguments(void)
{
    restart_servers();
    const char *a[] = {"compose", "--account", "nobody", NULL};
    PtySession *s = embed_reply_open(a);
    ASSERT(s != NULL, "embed compose bad account: opens");
    ASSERT_WAIT_FOR(s, "Account 'nobody' not found", WAIT_MS);
    ASSERT(pty_wait_exit(s, 5000) == 1, "embed compose: an unknown account exits with 1");
    pty_close(s);
    const char *b[] = {"compose", NULL};
    s = embed_reply_open(b);
    ASSERT(s != NULL, "embed compose no account: opens");
    ASSERT(pty_wait_exit(s, 5000) == 1, "embed compose: no --account exits with 1");
    pty_close(s);
    const char *c[] = {"compose", "--account", "testuser", "--body-file", "/nonexistent/none", NULL};
    s = embed_reply_open(c);
    ASSERT(s != NULL, "embed compose bad body file: opens");
    ASSERT_WAIT_FOR(s, "cannot read --body-file", WAIT_MS);
    ASSERT(pty_wait_exit(s, 5000) == 1, "embed compose: an unreadable body file exits with 1");
    pty_close(s);
    const char *d[] = {"show", "1", "--to", "x@example.org", "--account", "testuser", NULL};
    s = embed_reply_open(d);
    ASSERT(s != NULL, "embed show --to: opens");
    ASSERT(pty_wait_exit(s, 5000) == 1, "embed show: --to exits with 1");
    pty_close(s);
}

/* ══════════════════════════════════════════════════════════════════════
 * main
 * ══════════════════════════════════════════════════════════════════════ */

int main(int argc, char *argv[])
{
    if (argc < 4) {
        fprintf(stderr,
            "Usage: %s <email-tui> <mock-imap-server> <mock-smtp-server>\n",
            argv[0]);
        return EXIT_FAILURE;
    }
    snprintf(g_tui_bin,  sizeof(g_tui_bin),  "%s", argv[1]);
    snprintf(g_imap_bin, sizeof(g_imap_bin), "%s", argv[2]);
    snprintf(g_smtp_bin, sizeof(g_smtp_bin), "%s", argv[3]);

    snprintf(g_test_home, sizeof(g_test_home), "%s", TP("home"));
    if (mkdir(g_test_home, 0700) != 0) { perror("mkdir home"); return EXIT_FAILURE; }

    if (getenv("HOME"))
        snprintf(g_old_home, sizeof(g_old_home), "%s", getenv("HOME"));
    setenv("HOME", g_test_home, 1);
    unsetenv("XDG_DATA_HOME");
    unsetenv("XDG_CONFIG_HOME");
    unsetenv("XDG_CACHE_HOME");

    /* The mocks first: the config written next names their ports. */
    restart_servers();
    if (g_imap_pid < 0 || g_smtp_pid < 0) return EXIT_FAILURE;

    write_config();
    write_attach_files();
    write_contacts_tsv();

    /* ── TC-AT: Attach field ─────────────────────────────────────────── */
    printf("\n--- TC-AT: Attachment field in compose dialog (US-84) ---\n");
    RUN_TEST(test_attach_field_visible);
    RUN_TEST(test_attach_field_tab_from_subject);
    RUN_TEST(test_attach_dropdown_on_partial_path);
    RUN_TEST(test_attach_tab_completion_cycles);
    RUN_TEST(test_attach_enter_adds_file);
    RUN_TEST(test_attach_nonexistent_shows_error);
    RUN_TEST(test_attach_directory_shows_error);
    RUN_TEST(test_attach_d_removes_last);
    RUN_TEST(test_attach_multiple_files);
    RUN_TEST(test_attach_shift_tab_back_to_subject);
    RUN_TEST(test_attach_shown_in_review);
    RUN_TEST(test_attach_file_chooser_browse);
    RUN_TEST(test_attach_file_chooser_typing);
    RUN_TEST(test_attach_file_chooser_cancel);

    /* ── TC-PCR: Post-compose review screen ─────────────────────────── */
    printf("\n--- TC-PCR: Post-compose review screen (US-85) ---\n");
    RUN_TEST(test_review_screen_appears);
    RUN_TEST(test_review_shows_from);
    RUN_TEST(test_review_shows_to);
    RUN_TEST(test_review_shows_subject);
    RUN_TEST(test_review_shows_body_lines);
    RUN_TEST(test_review_no_attachments_shown);
    RUN_TEST(test_review_s_sends_message);
    RUN_TEST(test_review_send_asks_default_no);
    RUN_TEST(test_review_e_reopens_header_dialog);
    RUN_TEST(test_review_e_applies_changes);
    RUN_TEST(test_review_b_reopens_editor);
    RUN_TEST(test_review_a_opens_attach_picker);
    RUN_TEST(test_review_picker_errors);
    RUN_TEST(test_review_picker_tab_and_backspace);
    RUN_TEST(test_review_picker_several);
    RUN_TEST(test_review_picker_max_attachments);
    RUN_TEST(test_attach_field_max_attachments);
    RUN_TEST(test_review_d_removes_attachment);
    RUN_TEST(test_review_help_and_pick_attachment);
    RUN_TEST(test_review_q_asks_discard_confirm);
    RUN_TEST(test_review_q_y_cancels);
    RUN_TEST(test_review_esc_asks_discard_confirm);
    RUN_TEST(test_review_empty_to_disables_send);
    RUN_TEST(test_review_reply_uses_review_screen);
    RUN_TEST(test_embed_reply_send);
    RUN_TEST(test_embed_reply_all_opens);
    RUN_TEST(test_embed_reply_esc_cancels);
    RUN_TEST(test_embed_reply_review_discard_cancels);
    RUN_TEST(test_embed_reply_send_error);
    RUN_TEST(test_embed_reply_bad_arguments);
    RUN_TEST(test_embed_compose_send);
    RUN_TEST(test_embed_compose_esc_cancels);
    RUN_TEST(test_embed_compose_send_error);
    RUN_TEST(test_embed_compose_bad_arguments);

    /* ── Cleanup ─────────────────────────────────────────────────────── */
    stop_server(&g_imap_pid);
    stop_server(&g_smtp_pid);
    if (g_old_home[0]) setenv("HOME", g_old_home, 1);

    printf("\n--- PTY Attachment Test Results ---\n");
    printf("Tests Run:    %d\n", g_tests_run);
    printf("Tests Passed: %d\n", g_tests_run - g_tests_failed);
    printf("Tests Failed: %d\n", g_tests_failed);
    return g_tests_failed > 0 ? EXIT_FAILURE : EXIT_SUCCESS;
}
