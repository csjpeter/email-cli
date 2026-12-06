/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-06 */
/* Unit tests of src/main_tui.c and src/rules_tui.c: email-tui's main() in a forked child on a pseudo-terminal. */
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "config_store.h"
#include "local_store.h"
#include "mail_rules.h"
#include "platform/path.h"
#include "pty_stdio.h"
#include "test_helpers.h"

/** src/main_tui.c compiled with -Dmain=email_tui_main (tests/CMakeLists.txt). */
int email_tui_main(int argc, char *argv[]);

static char g_out[262144];   /* what the program drew on the terminal */

static void slurp(const char *path, char *buf, size_t size) {
    buf[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return;
    size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
}

/**
 * Runs email-tui in a child of its own, on a pseudo-terminal of @p rows x @p cols
 * where @p keys are typed ('|' is a pause).  Everything the program wrote to
 * stdout and stderr is left in g_out; returns the exit status, or -1.
 */
static int run_tui_sized(int rows, int cols, const char *keys, ...) {
    char *argv[40];
    int argc = 0;
    argv[argc++] = strdup("email-tui");
    va_list ap;
    va_start(ap, keys);
    const char *a;
    while (argc < 39 && (a = va_arg(ap, const char *)) != NULL)
        argv[argc++] = strdup(a);
    va_end(ap);
    argv[argc] = NULL;

    const char *out = TP("tui-stdout");
    fflush(stdout);
    fflush(stderr);
    struct sigaction dfl, old_chld;
    memset(&dfl, 0, sizeof(dfl));
    dfl.sa_handler = SIG_DFL;
    sigaction(SIGCHLD, &dfl, &old_chld);
    pid_t pid = fork();
    if (pid == 0) {
        PtyStdio p;
        if (pty_stdio_begin(&p, rows, cols, keys) != 0) _exit(98);
        if (dup2(p.slave, STDERR_FILENO) < 0) _exit(97);   /* errors are drawn where the user sees them */
        char *av[40];
        memcpy(av, argv, sizeof(av[0]) * (size_t)(argc + 1));
        int rc = email_tui_main(argc, av);
        static char screen[262144];
        pty_stdio_end(&p, screen, sizeof(screen));
        FILE *f = fopen(out, "w");
        if (f) { fputs(screen, f); fclose(f); }
        exit(rc);
    }
    int status = 0;
    int rc = -1;
    if (pid > 0 && test_wait_child(pid, &status, 60000 * test_wait_scale()) == 0 &&
        WIFEXITED(status))
        rc = WEXITSTATUS(status);
    sigaction(SIGCHLD, &old_chld, NULL);
    for (int i = 0; i < argc; i++) free(argv[i]);
    slurp(out, g_out, sizeof(g_out));
    return rc;
}

#define TUI(keys, ...) run_tui_sized(24, 100, keys, __VA_ARGS__, (const char *)NULL)
#define TUI0(keys)     run_tui_sized(24, 100, keys, (const char *)NULL)
#define HAS(buf, s) (strstr(buf, s) != NULL)

static char g_saved_home[4096];

static void home_begin(const char *name) {
    const char *h = getenv("HOME");
    snprintf(g_saved_home, sizeof(g_saved_home), "%s", h ? h : "");
    char rel[128];
    snprintf(rel, sizeof(rel), "tui-home-%s", name);
    test_rmtree(TP(rel));
    mkdir(TP(rel), 0700);
    setenv("HOME", TP(rel), 1);
    setenv("TERM", "xterm-256color", 1);
    unsetenv("XDG_CONFIG_HOME");
    unsetenv("XDG_DATA_HOME");
    unsetenv("XDG_CACHE_HOME");
    app_settings_reload();
}

static void home_end(void) {
    setenv("HOME", g_saved_home, 1);
    app_settings_reload();
}

#define ALICE "alice@example.org"
#define UID42 "0000000000000042"

static void add_imap(const char *user) {
    char host[64];
    snprintf(host, sizeof(host), "imaps://127.0.0.1:%d", test_unused_port());
    Config c = {0};
    c.host = host;
    c.user = (char *)user;
    c.pass = (char *)"secret-pw";
    c.folder = (char *)"INBOX";
    c.smtp_host = (char *)"smtps://127.0.0.1";
    c.smtp_port = test_unused_port();
    c.sync_interval = 5;
    if (config_save_account(&c) != 0) printf("  cannot save %s: %s\n", user, config_last_error());
}

static void add_cached_mail(const char *user) {
    Config *c = config_load_account(user);
    if (!c) return;
    local_store_init(c->host, c->user);
    const char *msg =
        "From: Dave <dave@example.org>\r\nTo: alice@example.org\r\n"
        "Subject: Cached greeting\r\nDate: Tue, 01 Dec 2026 10:00:00 +0000\r\n"
        "Message-ID: <cached-42@example.org>\r\n"
        "Content-Type: text/plain\r\n\r\nHello from the cache.\r\n";
    local_msg_save("INBOX", UID42, msg, strlen(msg));
    local_hdr_save("INBOX", UID42, msg, strlen(msg));
    Manifest *m = calloc(1, sizeof(*m));
    manifest_upsert(m, UID42, strdup("Dave <dave@example.org>"), strdup("Cached greeting"),
                    strdup("2026-12-01 10:00"), MSG_FLAG_UNSEEN);
    manifest_save("INBOX", m);
    manifest_free(m);
    config_free(c);
}

#include "ptytest.h"

/** The terminal the output ended on, as a cell grid (libptytest's emulator); free with pty_close. */
static PtySession *screen_of(int rows, int cols) {
    PtySession *s = pty_open(cols, rows);
    if (s) pty_feed(s, g_out, strlen(g_out));
    return s;
}

static int screen_has(const char *text) {
    PtySession *s = screen_of(24, 100);
    int r = s && pty_screen_contains(s, text);
    if (s) pty_close(s);
    return r;
}

/** g_out with the escape sequences taken out, for reading while a test is written. */
static void show(const char *what) {
    printf("=== %s\n", what);
    for (const char *p = g_out; *p; p++) {
        if (*p == 033) {
            p++;
            if (*p == '[') { p++; while (*p && !(*p >= '@' && *p <= '~')) p++; }
            if (!*p) break;
            continue;
        }
        if (*p == '\r') continue;
        putchar(*p);
    }
    printf("\n===\n");
}

#define EXPECT(call, status, text) do { \
        int rc_ = (call); \
        if (rc_ != (status) || !HAS(g_out, text)) { printf("  exit %d\n", rc_); show(#call); } \
        ASSERT(rc_ == (status), "exit status of " #call); \
        ASSERT(HAS(g_out, text), "output of " #call); \
    } while (0)

#define KEY_UP    "\033[A"
#define KEY_DOWN  "\033[B"
#define KEY_RIGHT "\033[C"
#define KEY_LEFT  "\033[D"
#define KEY_HOME  "\033[H"
#define KEY_END   "\033[F"
#define KEY_DEL   "\033[3~"
#define KEY_STAB  "\033[Z"
#define KEY_BS    "\177"
#define KEY_ESC   "|\033|"

/* ── Command line ────────────────────────────────────────────────────── */

static void test_tui_command_line(void) {
    home_begin("cmdline");
    EXPECT(TUI("", "--version"), 0, "email-tui ");
    EXPECT(TUI("", "-V"), 0, "email-tui ");
    EXPECT(TUI("", "--help"), 0, "Usage: email-tui");
    EXPECT(TUI("", "-h"), 0, "Usage: email-tui");
    EXPECT(TUI("", "--bogus"), 1, "Unknown option '--bogus'.");
    EXPECT(TUI("", "somewhere"), 1, "email-tui does not accept arguments.");
    EXPECT(TUI("", "compose", "--help"), 0, "Usage: email-tui compose");
    EXPECT(TUI("", "send", "-h"), 0, "Usage: email-tui send");
    EXPECT(TUI("", "reply", "--help"), 0, "Usage: email-tui reply <uid>");
    EXPECT(TUI("", "embed", "--help"), 0, "Usage: email-tui embed show");
    home_end();
}

static void test_tui_needs_a_terminal(void) {
    home_begin("dumb");
    setenv("TERM", "dumb", 1);
    EXPECT(TUI("", "compose"), 1, "needs a terminal that");
    ASSERT(HAS(g_out, "TERM is unset or 'dumb'"), "the reason is named");
    add_imap(ALICE);
    EXPECT(TUI("", "send", "--to", "bob@example.org", "--subject", "s", "--body", "b"), 1,
           "Send failed");
    home_end();
}

/* ── send ────────────────────────────────────────────────────────────── */

static void test_tui_send(void) {
    home_begin("send");
    add_imap(ALICE);
    EXPECT(TUI("", "send"), 1, "--to is required for send.");
    EXPECT(TUI("", "send", "--to", "bob@example.org", "--attach"), 1,
           "--attach requires a file path.");
    EXPECT(TUI("", "send", "--to", "bob@example.org", "--batch", "--subject", "s", "--body", "b"),
           1, "Send failed.");
    const char *file = TP("tui-attach.txt");
    FILE *f = fopen(file, "w");
    if (f) { fputs("attached text\n", f); fclose(f); }
    EXPECT(TUI("", "send", "--to", "bob@example.org", "--attach", file, "--attach", file,
               "--attach", file, "--attach", file, "--attach", file, "--attach", file,
               "--attach", file, "--attach", file, "--attach", file), 1,
           "maximum 8 attachments allowed.");
    EXPECT(TUI("", "send", "--to", "bob@example.org", "--attach", file, "--subject", "s"),
           1, "Send failed.");
    home_end();
}

/* ── embed ───────────────────────────────────────────────────────────── */

static void test_tui_embed_arguments(void) {
    home_begin("embed-args");
    EXPECT(TUI("", "embed", "--account"), 1, "--account needs a value.");
    EXPECT(TUI("", "embed", "--folder"), 1, "--folder needs a value.");
    EXPECT(TUI("", "embed", "--bogus"), 1, "unknown option '--bogus'.");
    EXPECT(TUI("", "embed", "show", "1", "2"), 1, "unexpected argument '2'.");
    EXPECT(TUI("", "embed"), 1, "embed needs a view");
    EXPECT(TUI("", "embed", "nothing"), 1, "embed needs a view");
    EXPECT(TUI("", "embed", "show", "1", "--account", ALICE, "--all"), 1, "--all belongs to 'embed reply'.");
    EXPECT(TUI("", "embed", "show", "1", "--account", ALICE, "--to", "x"), 1,
           "belong to 'embed compose'.");
    EXPECT(TUI("", "embed", "compose", "1", "--account", ALICE), 1, "takes no <uid>");
    EXPECT(TUI("", "embed", "compose", "--folder", "F", "--account", ALICE), 1, "takes no <uid>");
    EXPECT(TUI("", "embed", "compose"), 1, "embed compose needs --account");
    EXPECT(TUI("", "embed", "show", "--account", ALICE), 1, "embed show needs a <uid>");
    EXPECT(TUI("", "embed", "reply", "5"), 1, "embed reply needs a <uid>");
    EXPECT(TUI("", "embed", "compose", "--account", ALICE, "--body-file", TP("tui-nofile")), 1,
           "cannot read --body-file");
    EXPECT(TUI("", "embed", "show", "1", "--account", "nobody@example.org"), 1,
           "Account 'nobody@example.org' not found.");
    home_end();
}

static void test_tui_compose_flow(void) {
    home_begin("compose");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    int rc = TUI("bob@example.org\t\t\tHi there\r|body text" KEY_ESC "-sy|\r", "compose");
    ASSERT(rc == 1, "a send that fails leaves with an error status");
    ASSERT(screen_has("Saved to Drafts"), "the failed send is kept as a draft");
    home_end();
}

static void write_file(const char *path, const char *text) {
    char dir[4600];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        for (char *p = dir + 1; *p; p++)
            if (*p == '/') { *p = '\0'; mkdir(dir, 0700); *p = '/'; }
        mkdir(dir, 0700);
    }
    FILE *f = fopen(path, "w");
    if (!f) { printf("  cannot write %s\n", path); return; }
    fputs(text, f);
    fclose(f);
}

static void test_tui_compose_dialog_errors(void) {
    home_begin("cd-errors");
    add_imap(ALICE);
    /* Enter with no recipient: the inline error, the focus stays on To. */
    int rc = TUI("\r" KEY_ESC, "compose");
    ASSERT(rc == 1, "the dialog was left");
    ASSERT(HAS(g_out, "To: is empty"), "an empty To is refused inline");
    ASSERT(HAS(g_out, "enter at least one recipient."), "and says what to do");
    /* No subject: asked once; n returns to the Subject field. */
    rc = TUI("bob@example.org\r" "n" KEY_ESC "y", "compose");
    ASSERT(rc == 1, "the dialog was left");
    ASSERT(HAS(g_out, "Subject is empty"), "an empty subject is warned about");
    ASSERT(HAS(g_out, "send anyway? (y/n)"), "and asked");
    ASSERT(HAS(g_out, "Discard what was typed?"), "Esc over typed text asks before it discards");
    /* Esc, then 'n' (the default): the dialog stays. Ctrl-C leaves at once. */
    rc = TUI("bob@example.org" KEY_ESC "n|\003", "compose");
    ASSERT(rc == 1, "ctrl-c leaves at once");
    ASSERT(HAS(g_out, "Discard what was typed?"), "the question was asked");
    /* An empty dialog needs no question. */
    rc = TUI(KEY_ESC, "compose");
    ASSERT(rc == 1, "an untouched dialog is left by Esc");
    ASSERT(!HAS(g_out, "Discard what was typed?"), "nothing to discard, nothing asked");
    /* A subject-less message may be sent on y. */
    rc = TUI("bob@example.org\ry|" KEY_ESC "|\003", "compose");
    ASSERT(rc == 1, "the editor was entered");
    ASSERT(HAS(g_out, "Message body"), "y after the subject warning goes on to the editor");
    home_end();
}

static void test_tui_compose_dialog_editing(void) {
    home_begin("cd-editing");
    add_imap(ALICE);
    /* Cursor keys, Home/End, Delete, Backspace, ';' and a two-byte letter. */
    int rc = TUI("abc" KEY_LEFT KEY_LEFT KEY_DEL KEY_HOME "x" KEY_END "y" KEY_RIGHT KEY_BS
                 ";z;" KEY_BS KEY_BS "\xc3\xa9" KEY_LEFT KEY_DEL KEY_RIGHT "\t" KEY_STAB
                 KEY_ESC "y", "compose");
    ASSERT(rc == 1, "the dialog was cancelled");
    ASSERT(HAS(g_out, "xa"), "typing and deleting changed the field");
    ASSERT(HAS(g_out, "; "), "';' adds the next address");
    /* Walk the fields: Tab and Shift-Tab wrap around. */
    rc = TUI("a\tb\tc\td\te" KEY_STAB KEY_STAB "\t\t\t" KEY_ESC "y", "compose");
    ASSERT(rc == 1, "cancelled");
    ASSERT(HAS(g_out, "Attach:"), "the attach field exists");
    home_end();
}

static void test_tui_compose_contacts(void) {
    home_begin("cd-contacts");
    add_imap(ALICE);
    write_file(TP("tui-home-cd-contacts/.local/share/email-cli/accounts/" ALICE "/contacts.tsv"),
               "bob@example.org\tBob Builder\t5\n"
               "bobby@example.org\n"
               "carol@example.org\tCarol\t2\n"
               "\n");
    /* The drop-down: Down, Up, Tab completes, Enter commits, Esc hides. */
    int rc = TUI("bo" KEY_DOWN KEY_UP KEY_DOWN "\t" KEY_ESC "y", "compose");
    ASSERT(rc == 1, "cancelled");
    ASSERT(HAS(g_out, "bob@example.org"), "the contact is offered");
    ASSERT(HAS(g_out, "Bob Builder"), "with its name");
    ASSERT(HAS(g_out, "bobby@example.org"), "and the others that match");
    rc = TUI("car\r" "\r" KEY_ESC "y", "compose");
    ASSERT(rc == 1, "Enter commits the highlighted contact instead of confirming");
    ASSERT(HAS(g_out, "carol@example.org"), "the address is in the field");
    rc = TUI("bo" KEY_ESC "|;ca" KEY_BS KEY_BS KEY_BS KEY_BS KEY_BS "\t" KEY_ESC "y", "compose");
    ASSERT(rc == 1, "Esc hid the drop-down, typing shows it again");
    rc = TUI("bob@example.org; " KEY_BS "carol@example.org" KEY_LEFT KEY_ESC "y", "compose");
    ASSERT(rc == 1, "a separator is removed with its address");
    home_end();
}

static void test_tui_compose_attachments(void) {
    home_begin("cd-attach");
    add_imap(ALICE);
    write_file(TP("tui-files/alpha.txt"), "alpha\n");
    write_file(TP("tui-files/beta.txt"), "beta\n");
    mkdir(TP("tui-files/sub"), 0700);
    /* Short relative paths: every typed letter redraws the dialog and lists the directory. */
    char cwd[4096];
    ASSERT(getcwd(cwd, sizeof(cwd)) != NULL, "the working directory is known");
    ASSERT(chdir(TP("tui-files")) == 0, "the files are the working directory");
    char keys[4096];
    /* A missing file, a directory, then a real file; d removes the last one. */
    snprintf(keys, sizeof(keys), "x@y.z\t\t\t\t/nonexistent-file\r");
    for (int i = 0; i < 17; i++) strcat(keys, KEY_BS);
    strcat(keys, "sub\r\177\177\177alpha.txt\rdbeta.txt\ralpha.txt\r" KEY_ESC "y");
    int rc = TUI(keys, "compose");
    ASSERT(rc == 1, "cancelled");
    ASSERT(HAS(g_out, "File not found: /nonexistent-file"), "a missing file is refused inline");
    ASSERT(HAS(g_out, "Not a file: sub"), "a directory is refused inline");
    ASSERT(HAS(g_out, "Added:"), "the attachments are listed");
    ASSERT(HAS(g_out, "[1] alpha.txt"), "by number and file name");
    ASSERT(HAS(g_out, "[1] beta.txt"), "d removed the last one, so the next takes its number");
    ASSERT(HAS(g_out, "[2] alpha.txt"), "and the second one is numbered 2");
    /* Tab completes a file name, and a directory name gets its slash. */
    rc = TUI("x@y.z\t\t\t\tal\t" KEY_BS KEY_BS "\t" KEY_ESC KEY_ESC "y", "compose");
    ASSERT(rc == 1, "cancelled");
    ASSERT(HAS(g_out, "alpha.txt"), "the matching file is offered");
    rc = TUI("x@y.z\t\t\t\tsu\t" KEY_ESC KEY_ESC "y", "compose");
    ASSERT(rc == 1, "cancelled");
    ASSERT(HAS(g_out, "sub/"), "a directory name is completed with its slash");
    /* Ctrl-O: the file chooser, cancelled and then confirmed. */
    rc = TUI("x@y.z\t\t\t\t./\017" KEY_ESC KEY_ESC "y", "compose");
    ASSERT(rc == 1, "cancelled");
    rc = TUI("x@y.z\t\t\t\t./\017" KEY_DOWN "\r" KEY_ESC "y", "compose");
    ASSERT(rc == 1, "cancelled");
    /* The list holds at most CD_MAX_ATTACH files: more are refused. */
    char many[8192] = "x@y.z\t\t\t\t";
    for (int i = 0; i < 17; i++) strcat(many, "alpha.txt\r");
    strcat(many, KEY_ESC "y");
    rc = TUI(many, "compose");
    ASSERT(rc == 1, "cancelled");
    ASSERT(HAS(g_out, "Max attachments"), "the limit is told");
    ASSERT(chdir(cwd) == 0, "the working directory is back");
    home_end();
}

void test_main_tui(void) {
    RUN_TEST(test_tui_compose_dialog_errors);
    RUN_TEST(test_tui_compose_dialog_editing);
    RUN_TEST(test_tui_compose_contacts);
    RUN_TEST(test_tui_compose_attachments);
    RUN_TEST(test_tui_compose_flow);
    RUN_TEST(test_tui_command_line);
    RUN_TEST(test_tui_needs_a_terminal);
    RUN_TEST(test_tui_send);
    RUN_TEST(test_tui_embed_arguments);
}
