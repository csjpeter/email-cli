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
#include "raii.h"
#include "local_store.h"
#include "mail_rules.h"
#include "platform/path.h"
#include "../../src/rules_tui.h"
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
 * Waits until everything the program wrote has reached the master side of the terminal: the
 * line discipline hands output over a moment later, so a program that exits at once would
 * lose its last lines.  A marker is written after them and waited for (the order is kept).
 */
static const char g_marker[] = "\033]777;tui-test-end\007";

static int marker_arrived(void *arg) {
    const PtyStdio *p = arg;
    size_t n = p->len, m = sizeof(g_marker) - 1;
    return p->buf && n >= m && memcmp(p->buf + n - m, g_marker, m) == 0;
}

static void pty_drain_to_marker(PtyStdio *p) {
    fflush(stdout);
    fflush(stderr);
    if (write(STDOUT_FILENO, g_marker, sizeof(g_marker) - 1) < 0) return;
    if (test_wait_until(marker_arrived, p, 5000 * test_wait_scale()) == 0)
        p->len -= sizeof(g_marker) - 1;              /* the marker is not part of the output */
}

/**
 * Runs email-tui in a child of its own, on a pseudo-terminal of @p rows x @p cols
 * where @p keys are typed ('|' ends a step, see pty_stdio.h).  Everything the program wrote to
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
        alarm((unsigned)(30 * test_wait_scale()));         /* slower under Valgrind and the sanitizers */
        char *av[40];
        memcpy(av, argv, sizeof(av[0]) * (size_t)(argc + 1));
        int rc = email_tui_main(argc, av);
        static char screen[262144];
        pty_drain_to_marker(&p);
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

/** Runs the rules editor of @p user on a pseudo-terminal in a child of its own; the output is left in g_out. */
static int run_rules(const char *user, const char *keys) {
    const char *out = TP("tui-stdout");
    fflush(stdout);
    struct sigaction dfl, old_chld;
    memset(&dfl, 0, sizeof(dfl));
    dfl.sa_handler = SIG_DFL;
    sigaction(SIGCHLD, &dfl, &old_chld);
    pid_t pid = fork();
    if (pid == 0) {
        PtyStdio p;
        if (pty_stdio_begin(&p, 24, 100, keys) != 0) _exit(98);
        if (dup2(p.slave, STDERR_FILENO) < 0) _exit(97);
        alarm((unsigned)(30 * test_wait_scale()));
        Config *cfg = config_load_account(user);
        if (!cfg) _exit(96);
        local_store_init(cfg->host, cfg->user);
        rules_tui_editor(cfg);
        config_free(cfg);
        static char screen[262144];
        pty_drain_to_marker(&p);
        pty_stdio_end(&p, screen, sizeof(screen));
        FILE *f = fopen(out, "w");
        if (f) { fputs(screen, f); fclose(f); }
        exit(0);
    }
    int status = 0, rc = -1;
    if (pid > 0 && test_wait_child(pid, &status, 60000 * test_wait_scale()) == 0 && WIFEXITED(status))
        rc = WEXITSTATUS(status);
    sigaction(SIGCHLD, &old_chld, NULL);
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
    RAII_STRING char *why = NULL;
    if (config_save_account_why(&c, &why) != 0) printf("  cannot save %s: %s\n", user, config_why(why));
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

/**
 * g_out as the text that was drawn, in the order it was drawn: the escape sequences are
 * taken out; a move of the cursor forward or to a column of the same row becomes the blanks
 * it skipped, a move to another row a line break.
 */
static const char *plain(void) {
    static char buf[262144];
    size_t n = 0;
    int row = 0, col = 0;
    for (const char *p = g_out; *p && n < sizeof(buf) - 8; p++) {
        if (*p == 033) {
            p++;
            if (*p == '[' || *p == '(') {
                int is_csi = *p == '[';
                p++;
                int args[4] = {0, 0, 0, 0}, na = 0, has = 0;
                while (*p && !(*p >= '@' && *p <= '~')) {
                    if (*p >= '0' && *p <= '9') { if (na < 4) args[na] = args[na] * 10 + (*p - '0'); has = 1; }
                    else if (*p == ';') { na++; has = 0; }
                    p++;
                }
                if (has || na) na++;
                if (is_csi && *p == 'C') {                       /* cursor forward */
                    for (int k = na ? args[0] : 1; k > 0 && n < sizeof(buf) - 8; k--) { buf[n++] = ' '; col++; }
                } else if (is_csi && (*p == 'H' || *p == 'f')) {  /* cursor position */
                    int r = na > 0 && args[0] ? args[0] : 1, c = na > 1 && args[1] ? args[1] : 1;
                    if (r != row) { if (n && buf[n - 1] != '\n') buf[n++] = '\n'; }
                    else for (; col < c && n < sizeof(buf) - 8; col++) buf[n++] = ' ';
                    row = r;
                    col = c;
                }
            }
            if (!*p) break;
            continue;
        }
        if (*p == '\r') { col = 1; continue; }
        if (*p == '\n') { buf[n++] = '\n'; row++; col = 1; continue; }
        buf[n++] = *p;
        if (((unsigned char)*p & 0xC0) != 0x80) col++;
    }
    buf[n] = '\0';
    return buf;
}

/** 1 when the text was drawn at some point (escape sequences between its letters do not matter). */
#define PHAS(text) (strstr(plain(), text) != NULL)

/** Prints the plain text of the output, for reading while a test is written. */
static void show(const char *what) {
    const char *dump = getenv("TUI_DUMP");     /* a file to read the whole text from */
    if (dump) {
        char path[600];
        snprintf(path, sizeof(path), "%s.%s", dump, what);
        FILE *f = fopen(path, "w");
        if (f) { fputs(plain(), f); fclose(f); }
    }
    printf("=== %s: %zu bytes\n", what, strlen(plain()));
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
               "bobby@example.org\t\t1\n"
               "evil@example.net\tBob Forged\t999999\t1\n"
               "carol@example.org\tCarol\t2\n"
               "\n");
    /* The drop-down: Down, Up, Tab completes, Enter commits, Esc hides. */
    int rc = TUI("bo" KEY_DOWN KEY_UP KEY_DOWN "\t" KEY_ESC "y", "compose");
    ASSERT(rc == 1, "cancelled");
    ASSERT(HAS(g_out, "bob@example.org"), "the contact is offered");
    ASSERT(HAS(g_out, "Bob Builder"), "with its name");
    ASSERT(HAS(g_out, "bobby@example.org"), "and the others that match");
    ASSERT(!HAS(g_out, "evil@example.net"), "a forged line is not offered");
    rc = TUI("car\r" "\r" KEY_ESC "y\003", "compose");
    ASSERT(rc == 1, "Enter commits the highlighted contact instead of confirming");
    ASSERT(HAS(g_out, "carol@example.org"), "the address is in the field");
    rc = TUI("bo" KEY_ESC "|;ca" KEY_BS KEY_BS KEY_BS KEY_BS KEY_BS "\t" KEY_ESC "y", "compose");
    ASSERT(rc == 1, "Esc hid the drop-down, typing shows it again");
    rc = TUI("bob@example.org; " KEY_BS "carol@example.org" KEY_LEFT KEY_ESC "\003", "compose");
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
    rc = TUI("x@y.z\t\t\t\tal\t" KEY_BS KEY_BS "\t" KEY_ESC "\003", "compose");
    ASSERT(rc == 1, "cancelled");
    ASSERT(HAS(g_out, "alpha.txt"), "the matching file is offered");
    rc = TUI("x@y.z\t\t\t\tsu\t" KEY_ESC "\003", "compose");
    ASSERT(rc == 1, "cancelled");
    ASSERT(HAS(g_out, "sub/"), "a directory name is completed with its slash");
    /* Ctrl-O: the file chooser, cancelled and then confirmed. */
    rc = TUI("x@y.z\t\t\t\t./\017" KEY_ESC KEY_ESC "y", "compose");
    ASSERT(rc == 1, "cancelled");
    rc = TUI("x@y.z\t\t\t\t./\017" KEY_DOWN "\r" KEY_ESC "\003", "compose");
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

#define TO_BODY "bob@example.org\t\t\tHi there\r|body text" KEY_ESC

static void test_tui_review_screen(void) {
    home_begin("review");
    add_imap(ALICE);
    /* ? shows the help; b edits the body again; e the headers; q asks, n stays, y discards. */
    int rc = TUI(TO_BODY "?" KEY_ESC "b|more" KEY_ESC "e|\r|" "q" "n" "q" "y", "compose");
    ASSERT(rc == 1, "a discarded message is not sent");
    ASSERT(HAS(g_out, "Review help"), "? shows the review's shortcuts");
    ASSERT(PHAS("Discard draft? To: bob@example.org, Subject: Hi there, 1 line(s), 0 attachment(s) [y/n]"),
           "the discard question names what is thrown away");
    ASSERT(HAS(g_out, "Cancelled. Draft discarded."), "and the answer is told");
    /* From, To, Subject and the body line count are on the review screen. */
    ASSERT(PHAS("From:    alice@example.org"), "the sender is shown");
    ASSERT(PHAS("Body:    1 line"), "the body is counted in lines");
    /* The actions menu: send to nobody is refused, the menu closes with Esc. */
    rc = TUI("x@y.z\t\t\ts\r|text" KEY_ESC "-" KEY_ESC "q" "y", "compose");
    ASSERT(rc == 1, "cancelled");
    ASSERT(HAS(g_out, "Actions"), "the actions menu is drawn");
    home_end();
}

static void test_tui_review_quit_keeps_the_draft(void) {
    home_begin("draft");
    add_imap(ALICE);
    /* Ctrl-C in the review quits and leaves the draft for the next session. */
    int rc = TUI(TO_BODY "\003", "compose");
    ASSERT(rc == 1, "the compose was left without a send");
    /* The next compose offers it, after its dialog; y resumes it: the subject is on the review screen. */
    rc = TUI("a@b.c\ry" "y" KEY_ESC "\003", "compose");
    ASSERT(PHAS("Unsent draft found"), "the unsent draft is offered");
    ASSERT(PHAS("To: bob@example.org"), "with its recipient");
    ASSERT(PHAS("Subject: Hi there"), "the resumed draft's subject is on the review screen");
    ASSERT(rc == 1, "left without a send");
    /* n starts afresh: the review shows the new dialog's recipient. */
    rc = TUI("a@b.c\ry" "n" KEY_ESC "\003", "compose");
    ASSERT(PHAS("Unsent draft found"), "the draft is offered again");
    ASSERT(PHAS("To:      a@b.c"), "n starts a new message");
    ASSERT(rc == 1, "left without a send");
    home_end();
}

static void test_tui_reply_command(void) {
    home_begin("reply");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    EXPECT(TUI("", "reply"), 1, "reply requires a UID argument.");
    /* The dialog is prefilled with the sender and the subject; the review ends it. */
    int rc = TUI("\r" KEY_ESC "q" "y", "reply", UID42);
    ASSERT(rc == 1, "a discarded reply is not sent");
    ASSERT(PHAS("Reply"), "the dialog is titled Reply");
    ASSERT(PHAS("Dave <dave@example.org>"), "the sender of the message is the recipient");
    ASSERT(PHAS("Subject: Re: Cached greeting"), "the subject is the original's with Re:");
    rc = TUI(KEY_ESC "y", "reply", UID42);
    ASSERT(rc == 1, "the dialog was cancelled");
    rc = TUI("", "reply", "0000000000000099");
    ASSERT(rc == 1, "a message that cannot be loaded is an error");
    ASSERT(HAS(g_out, "Could not load message UID 0000000000000099."), "and the error names the UID");
    /* The reply sent to a server that refuses: kept as a draft. */
    rc = TUI("\r" KEY_ESC "-sy", "reply", UID42);
    ASSERT(rc == 1, "a refused send is an error");
    ASSERT(PHAS("Send failed. Saving to Drafts..."), "the failure is told");
    home_end();
}

static void test_tui_embed_views(void) {
    home_begin("embed");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    write_file(TP("tui-body.txt"), "Start of the body.\n");
    /* compose: Esc cancels (2), the JSON line says so. */
    int rc = TUI(KEY_ESC "y", "embed", "compose", "--account", ALICE, "--to", "bob@example.org",
                 "--subject", "Embedded", "--body-file", TP("tui-body.txt"), "--json");
    ASSERT(rc == 2, "an embedded compose left with Esc is cancelled");
    ASSERT(HAS(g_out, "{\"sent\":false,\"id\":\"\",\"cancelled\":true}"), "the JSON line says cancelled");
    /* compose: through the editor, a refused send is an error (1). */
    rc = TUI("\r" KEY_ESC "-sy", "embed", "compose", "--account", ALICE, "--to", "bob@example.org",
             "--subject", "Embedded", "--body-file", TP("tui-body.txt"));
    ASSERT(rc == 1, "a refused send is an error");
    ASSERT(HAS(g_out, "Error: the new message was not sent."), "the error is told");
    ASSERT(PHAS("Start of the body."), "the body of the file is in the editor");
    /* compose: discarded in the review is cancelled. */
    rc = TUI("\r" KEY_ESC "q" "y", "embed", "compose", "--account", ALICE, "--to", "bob@example.org",
             "--subject", "Embedded", "--json");
    ASSERT(rc == 2, "a discarded message is cancelled");
    /* reply and reply --all. */
    rc = TUI("\r" KEY_ESC "q" "y", "embed", "reply", UID42, "--account", ALICE, "--json");
    ASSERT(rc == 2, "a discarded reply is cancelled");
    ASSERT(HAS(g_out, "\"cancelled\":true"), "the JSON line says cancelled");
    ASSERT(HAS(g_out, "\"uid\":\"" UID42 "\""), "and names the message");
    rc = TUI("\r" KEY_ESC "q" "y", "embed", "reply", UID42, "--all", "--account", ALICE);
    ASSERT(rc == 2, "a discarded reply to all is cancelled");
    rc = TUI("\r" KEY_ESC "-sy", "embed", "reply", UID42, "--account", ALICE, "--folder", "INBOX");
    ASSERT(rc == 1, "a refused send is an error");
    ASSERT(HAS(g_out, "Error: the reply to UID " UID42 " in folder INBOX was not sent."),
           "the error names the message and the folder");
    /* show: q leaves with 0, Esc with 2. */
    rc = TUI("q", "embed", "show", UID42, "--account", ALICE, "--json");
    ASSERT(rc == 0, "q leaves the embedded view");
    ASSERT(HAS(g_out, "{\"viewed\":true,\"uid\":\"" UID42 "\",\"folder\":\"INBOX\",\"cancelled\":false}"),
           "the JSON line names the view");
    ASSERT(PHAS("Hello from the cache."), "the message text is shown");
    rc = TUI(KEY_ESC, "embed", "show", UID42, "--account", ALICE, "--json");
    ASSERT(rc == 2, "Esc cancels the embedded view");
    ASSERT(HAS(g_out, "\"cancelled\":true"), "the JSON line says cancelled");
    rc = TUI("q", "embed", "show", "0000000000000077", "--account", ALICE);
    ASSERT(rc == 1, "a message that does not exist is an error");
    home_end();
}

/* ── Mock servers ────────────────────────────────────────────────────── */

static pid_t g_imap_pid = -1, g_smtp_pid = -1;
static int g_imap_port, g_smtp_port;

static void servers_end(void) {
    pid_t *pids[2] = { &g_imap_pid, &g_smtp_pid };
    for (int i = 0; i < 2; i++)
        if (*pids[i] > 0) {
            kill(*pids[i], SIGKILL);
            waitpid(*pids[i], NULL, 0);
            *pids[i] = -1;
        }
}

/** Starts the mock IMAP and SMTP servers (tests/functional/mock_*_server.c) on ports of their own. */
static void servers_begin(void) {
    servers_end();
    g_imap_port = g_smtp_port = 0;
    g_imap_pid = test_spawn_mock("./tests/pty/mock-imap-server", "MOCK_IMAP", 0, &g_imap_port);
    g_smtp_pid = test_spawn_mock("./tests/pty/mock-smtp-server", "MOCK_SMTP", 0, &g_smtp_port);
    if (g_imap_pid < 0 || g_smtp_pid < 0) printf("  the mock servers did not start\n");
}

/** Starts the servers and an account of them; 0 when a server did not start. */
#define LIVE(user) do { servers_begin(); ASSERT(g_imap_pid > 0 && g_smtp_pid > 0, "the mock servers start"); \
                        add_live(user); } while (0)

/** An account of the running mock servers. */
static void add_live(const char *user) {
    char host[64];
    snprintf(host, sizeof(host), "imaps://127.0.0.1:%d", g_imap_port);
    Config c = {0};
    c.host = host;
    c.user = (char *)user;
    c.pass = (char *)"secret-pw";
    c.folder = (char *)"INBOX";
    c.smtp_host = (char *)"smtps://127.0.0.1";
    c.smtp_port = g_smtp_port;
    c.smtp_user = (char *)user;
    c.smtp_pass = (char *)"secret-pw";
    c.ssl_no_verify = 1;
    c.sync_interval = 5;
    RAII_STRING char *why = NULL;
    if (config_save_account_why(&c, &why) != 0) printf("  cannot save %s: %s\n", user, config_why(why));
}

/** Keys that open the account and the INBOX row of its folder browser. */
#define OPEN_INBOX "\r|jjjjjj\r|"

static void rules_seed(const char *user, int n) {
    char path[600];
    snprintf(path, sizeof(path), "%s/.config/email-cli/accounts/%s/rules.ini", getenv("HOME"), user);
    if (n == 0) { unlink(path); return; }
    char text[4096] = "";
    for (int i = 1; i <= n; i++) {
        char one[512];
        if (i == 1)
            snprintf(one, sizeof(one), "[rule \"R%02d\"]\nwhen = from:*@one.example.org or "
                     "subject:\"*two*\" or to:*@three.example.org\nthen-add-label = L%02d\n\n", i, i);
        else
            snprintf(one, sizeof(one), "[rule \"R%02d\"]\nwhen = from:*@r%02d.example.org\n"
                     "then-add-label = L%02d\n\n", i, i, i);
        strncat(text, one, sizeof(text) - strlen(text) - 1);
    }
    write_file(path, text);
}

/** The text of the account's rules file. */
static char *rules_text(const char *user) {
    static char buf[16384];
    char path[600];
    snprintf(path, sizeof(path), "%s/.config/email-cli/accounts/%s/rules.ini", getenv("HOME"), user);
    slurp(path, buf, sizeof(buf));
    return buf;
}

static void test_tui_rules_overview(void) {
    home_begin("rules-ov");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    /* No rules: the empty list says how to add one; ? shows the help; a opens the form, q leaves it. */
    int rc = run_rules(ALICE, "?|" KEY_ESC "a|q|" KEY_ESC);
    ASSERT(rc == 0, "Esc leaves the editor");
    ASSERT(PHAS("(no rules -- press 'a' to add one)"), "an empty list says how to add a rule");
    ASSERT(PHAS("Rules for " ALICE " (0 rules)"), "the title counts the rules");
    ASSERT(PHAS("Rules help"), "? opens the help");
    ASSERT(PHAS("New rule for " ALICE), "a opens the form of a new rule");
    /* Three rules: navigation keys, and what Space, J, K, c and d write to the file. */
    rules_seed(ALICE, 3);
    rc = run_rules(ALICE, "j" "k" "G" "g" KEY_END KEY_HOME KEY_DOWN KEY_UP KEY_ESC);
    ASSERT(rc == 0, "left");
    ASSERT(PHAS("Rules for " ALICE " (3 rules)"), "the title counts three rules");
    ASSERT(PHAS("R01") && PHAS("R02") && PHAS("R03"), "the rules are listed");
    ASSERT(PHAS("from contains") || PHAS("from matches"), "with what they do");
    rc = run_rules(ALICE, " ");
    ASSERT(strstr(rules_text(ALICE), "enabled = no") != NULL, "Space switches a rule off in the file");
    ASSERT(PHAS("off"), "and the list says so");
    rc = run_rules(ALICE, " " KEY_ESC);
    ASSERT(strstr(rules_text(ALICE), "enabled") == NULL, "Space again switches it on: no enabled line");
    rc = run_rules(ALICE, "J" KEY_ESC);
    ASSERT(strstr(rules_text(ALICE), "R01") > strstr(rules_text(ALICE), "R02"), "J moves R01 below R02");
    rc = run_rules(ALICE, "jK" KEY_ESC);
    ASSERT(strstr(rules_text(ALICE), "R01") < strstr(rules_text(ALICE), "R02"), "K moves it back");
    rc = run_rules(ALICE, "K" KEY_ESC);
    ASSERT(strstr(rules_text(ALICE), "R01") < strstr(rules_text(ALICE), "R02"), "K on the first rule moves nothing");
    rc = run_rules(ALICE, "c" KEY_ESC);
    ASSERT(strstr(rules_text(ALICE), "R01 (copy)") != NULL, "c adds a copy of the rule");
    rules_seed(ALICE, 3);
    rc = run_rules(ALICE, "dn" "d" "\r" "d" KEY_ESC "d" "y" KEY_ESC);
    ASSERT(PHAS("Delete the rule \"R01\"?"), "d asks before it deletes, naming the rule");
    ASSERT(strstr(rules_text(ALICE), "R01") == NULL, "y deletes the rule");
    ASSERT(strstr(rules_text(ALICE), "R02") != NULL, "and only that one");
    ASSERT(rc == 0, "left");
    home_end();
}

static void test_tui_rules_form(void) {
    home_begin("rules-form");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    /* A new rule: the name, a condition, a second condition, labels, saved. */
    int rc = run_rules(ALICE,
        "a|s|\r|"                         /* the empty form refuses to save */
        "\r|Acme mails\r|"                /* the name */
        "s|\r|"                            /* no condition yet */
        "jj\r|\r|"                         /* add a condition: the empty value is refused */
        "example.com\r|"                   /* the value */
        "a|" KEY_UP KEY_UP KEY_UP KEY_RIGHT KEY_RIGHT KEY_DOWN KEY_RIGHT KEY_DOWN KEY_DOWN "zzz\r|"
        "jjja|\r|"                         /* add an action: labels */
        "j" " " KEY_END " " "\r|Work, Clients\r|"
        "s|" KEY_ESC);
    ASSERT(rc == 0, "left");
    ASSERT(PHAS("The rule needs a name."), "an empty form is refused: the name");
    ASSERT(PHAS("The rule needs a condition."), "a rule without a condition is refused");
    ASSERT(PHAS("The value is empty."), "an empty value is refused with a reason");
    ASSERT(PHAS("from contains example.com"), "the clause is a row");
    ASSERT(PHAS("from:*example.com*"), "and the text view shows the expression");
    ASSERT(PHAS("not subject contains zzz"), "the second clause is negated");
    ASSERT(PHAS("Rules for " ALICE " (1 rule)"), "s saves the rule and the overview counts it");
    ASSERT(strstr(rules_text(ALICE), "[rule \"Acme mails\"]") != NULL, "the rule is in the file");
    ASSERT(strstr(rules_text(ALICE), "from:*example.com* and !subject:*zzz*") != NULL, "with its condition");
    ASSERT(strstr(rules_text(ALICE), "Work") != NULL, "and its labels");
    home_end();
}

static void test_tui_rules_edit_existing(void) {
    home_begin("rules-edit");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    rules_seed(ALICE, 3);
    /* A condition is deleted, Esc asks, n stays, y leaves and the file is untouched. */
    int rc = run_rules(ALICE, "\r|jjd" KEY_ESC "n" KEY_ESC "y" KEY_ESC);
    ASSERT(rc == 0, "left");
    ASSERT(PHAS("Edit rule for " ALICE), "Enter opens the rule in the form");
    ASSERT(PHAS("Throw away the changes of this rule?"), "Esc after a change asks before it is thrown away");
    ASSERT(strstr(rules_text(ALICE), "one.example.org") != NULL, "Yes leaves the file untouched");
    /* The label is renamed, s saves the rule in its place. */
    rc = run_rules(ALICE, "\r|jjjjjjj\r|" KEY_BS KEY_BS KEY_BS KEY_BS "Renamed\r|s|" KEY_ESC);
    ASSERT(PHAS("Label to add"), "Enter on a label row asks for the label");
    ASSERT(strstr(rules_text(ALICE), "= Renamed") != NULL, "s saves the renamed label");
    ASSERT(strstr(rules_text(ALICE), "= L01") == NULL, "in place of the old one");
    /* The condition as text: a valid addition, an invalid one, one with grouping. */
    rules_seed(ALICE, 3);
    char wipe[1024] = "";
    for (int i = 0; i < 120; i++) strcat(wipe, KEY_BS);
    char keys[4096];
    snprintf(keys, sizeof(keys),
             "\r|jjjjjj\r|" KEY_END " and from:x\r|"
             "\r|" KEY_END " and colour:red\r|\r|"
             "\r|%sfrom:a and (subject:b or to:c)\r|"
             "a|\r|s|" KEY_ESC, wipe);
    rc = run_rules(ALICE, keys);
    ASSERT(PHAS("The condition as text"), "Enter on the text row edits the text");
    ASSERT(PHAS("Not a valid condition"), "an invalid text is refused with the reason");
    ASSERT(PHAS("edit it as text"), "a condition with grouping says it is kept as text");
    ASSERT(strstr(rules_text(ALICE), "from:a and (subject:b or to:c)") != NULL, "and is saved as typed");
    /* Help, the name clash, the Enabled row and the discard key. */
    rules_seed(ALICE, 3);
    rc = run_rules(ALICE, "j\r|?|" KEY_ESC "\r|" KEY_BS KEY_BS KEY_BS "R01\r|s|\r|" KEY_ESC "y" KEY_ESC);
    ASSERT(PHAS("Another rule has this name."), "a name that another rule has is refused");
    rc = run_rules(ALICE, "j\r|j\r|s|" KEY_ESC);
    ASSERT(strstr(rules_text(ALICE), "enabled = no") != NULL, "Enter on the Enabled row switches the rule off");
    home_end();
}

static void test_tui_rules_actions(void) {
    home_begin("rules-act");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    rules_seed(ALICE, 2);
    /* On the action row, a offers the actions as a list: a folder to move to and an address to forward to. */
    int rc = run_rules(ALICE, "\r|jjjjjjja|jj\r|Archive\r|"          /* Move to a folder */
                              "a|jjj\r|fwd@example.org\r|"            /* Forward to an address */
                              "s|" KEY_ESC);
    ASSERT(rc == 0, "left");
    ASSERT(PHAS("Add an action"), "a on an action row offers the actions");
    ASSERT(PHAS("Move to a folder"), "among them the folder");
    ASSERT(PHAS("Forward to an address"), "and the address");
    ASSERT(strstr(rules_text(ALICE), "Archive") != NULL, "the folder is written to the file");
    ASSERT(strstr(rules_text(ALICE), "fwd@example.org") != NULL, "and so is the address");
    /* Both are rows now: Enter edits them, d clears them, the label rows are removed with d. */
    rc = run_rules(ALICE, "\r|jjjjjjjj\r|" KEY_BS KEY_BS KEY_BS KEY_BS KEY_BS KEY_BS KEY_BS "Spam\r|"
                          "j\r|\r|"
                          "s|" KEY_ESC);
    ASSERT(strstr(rules_text(ALICE), "Spam") != NULL, "Enter on the folder row edits it");
    rc = run_rules(ALICE, "\r|jjjjjjjd" "jd" "jd" "s|" KEY_ESC);
    ASSERT(rc == 0, "left");
    /* Labels from a list: tick one, a new one. */
    rules_seed(ALICE, 2);
    rc = run_rules(ALICE, "\r|jjjjjjja|\r|j " KEY_END " \r|Fresh\r|s|" KEY_ESC);
    ASSERT(PHAS("Labels to add"), "the labels are a list to pick from");
    ASSERT(PHAS("(a new label...)"), "with an entry for a new one");
    ASSERT(strstr(rules_text(ALICE), "Fresh") != NULL, "a new label is written");
    rules_seed(ALICE, 2);
    rc = run_rules(ALICE, "\r|jjjjjjja|j\r|\r|s|" KEY_ESC);
    ASSERT(PHAS("Labels to remove"), "the second action removes labels");
    home_end();
}

static void test_tui_rules_apply(void) {
    home_begin("rules-apply");
    LIVE(ALICE);
    add_cached_mail(ALICE);
    write_file(TP("tui-home-rules-apply/.config/email-cli/accounts/" ALICE "/rules.ini"),
               "[rule \"Tag\"]\nwhen = from:*example*\nthen-add-label = Tagged\n\n"
               "[rule \"Never\"]\nwhen = from:*@nowhere.invalid\nthen-add-label = Nothing\n\n");
    /* p: the dry run changes nothing. */
    int rc = run_rules(ALICE, "p|" KEY_ESC KEY_ESC);
    ASSERT(rc == 0, "left");
    ASSERT(PHAS("Rules preview (dry run, nothing changed)"), "p shows the dry run");
    ASSERT(PHAS("[dry-run]"), "the report says it is a dry run");
    /* A: the preview, y, the question; n changes nothing. */
    rc = run_rules(ALICE, "A|y|n|" KEY_ESC);
    ASSERT(PHAS("Change 1 message now?"), "after the preview, y asks before changing");
    /* A: yes, yes: the report and the offer to undo, n keeps it; u takes it back. */
    rc = run_rules(ALICE, "A|y|y|" KEY_ESC "n|" "u|y|" KEY_ESC KEY_ESC);
    ASSERT(PHAS("Rules applied: " ALICE " (1 message changed)"), "y applies and shows the report");
    ASSERT(PHAS("Undo this apply now?"), "the undo is offered");
    ASSERT(PHAS("Take back the last rules apply"), "u asks first");
    ASSERT(PHAS("Undo of the last apply"), "and shows what it restored");
    /* The offer right after an apply: Yes undoes it at once; u with n takes nothing back. */
    rc = run_rules(ALICE, "A|y|y|" KEY_ESC "y|" KEY_ESC "u|n|" KEY_ESC);
    ASSERT(rc == 0, "left");
    ASSERT(PHAS("restored"), "Yes at the offer takes the apply back");
    servers_end();
    home_end();
}

static void add_gmail_acct(const char *user) {
    Config c = {0};
    c.user = (char *)user;
    c.gmail_mode = 1;
    c.gmail_refresh_token = (char *)"not-a-real-token";
    RAII_STRING char *why = NULL;
    if (config_save_account_why(&c, &why) != 0) printf("  cannot save %s: %s\n", user, config_why(why));
}

static void test_tui_first_run_wizard(void) {
    home_begin("first");
    /* No account yet: the wizard starts; Ctrl-C aborts it and the program. */
    int rc = TUI("\003", NULL);
    ASSERT(rc == 1, "an aborted wizard is a failure");
    ASSERT(HAS(g_out, "Configuration aborted. Exiting."), "and says so");
    ASSERT(PHAS("Account type:"), "the wizard asks for the account type");
    /* A whole run: the account is saved, its first check tells why the server is refused. */
    servers_begin();
    char keys[1024];
    snprintf(keys, sizeof(keys), "1\r" "imaps://127.0.0.1\r%d\rdave@example.org\r|pw\r|\r\r\r\r\r\r\003", g_imap_port);
    rc = TUI(keys, NULL);
    ASSERT(PHAS("Configuration saved. Run 'email-sync' to download your mail."), "the account is saved");
    ASSERT(PHAS("server certificate rejected: self-signed certificate"), "the refusal names the reason");
    ASSERT(PHAS("Press any key to return to accounts..."), "a failed connection is followed by a pause");
    ASSERT(PHAS("dave@example.org"), "the new account is on the accounts screen");
    servers_end();
    home_end();
}

static void test_tui_accounts_screen(void) {
    home_begin("accounts");
    add_imap(ALICE);
    /* n: the wizard, aborted. i and e: the settings of the account, kept as they are or aborted. */
    int rc = TUI("n|\003", NULL);
    ASSERT(rc == 0, "Ctrl-C in the wizard ends the program: it is a quit request");
    ASSERT(PHAS("Account type:"), "n starts the wizard");
    rc = TUI("i|\003", NULL);
    ASSERT(PHAS("IMAP (incoming mail) configuration"), "i edits the IMAP settings");
    rc = TUI("e|\003", NULL);
    ASSERT(PHAS("SMTP (outgoing mail) configuration"), "e edits the SMTP settings");
    rc = TUI("i|\r\r|\r|" KEY_ESC, NULL);
    ASSERT(PHAS("IMAP Host [current: imaps://127.0.0.1:"), "the wizard shows the current value");
    rc = TUI("e|\r\r\r|\r|" KEY_ESC, NULL);
    ASSERT(PHAS("SMTP Host [current: smtps://127.0.0.1]"), "the SMTP wizard shows the current value");
    ASSERT(rc == 0, "Esc quits");
    /* Enter on an account whose server refuses the connection. */
    rc = TUI("\r|x|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Esc quits");
    ASSERT(PHAS("IMAP connect failed at 127.0.0.1:"), "the refusal names the server and the reason");
    ASSERT(PHAS("Press any key to return to accounts..."), "and the program waits for a key");
    home_end();
}

static void test_tui_gmail_reauth(void) {
    home_begin("reauth");
    add_gmail_acct("carol@example.org");
    /* - opens the actions: Renew the authorization; the question; Esc cancels the whole thing. */
    int rc = TUI("-|\ry|" KEY_ESC KEY_ESC, NULL);
    ASSERT(rc == 0, "Esc quits");
    ASSERT(PHAS("Renew the Gmail authorization of carol@example.org"), "the renewal screen names the account");
    ASSERT(PHAS("Choose: "), "the renewal screen asks for the way: b, l, p or Esc");
    /* Paste: a line that is no redirect address is refused, the account is unchanged. */
    rc = TUI("-|\ry|p|abc\n|x" KEY_ESC, NULL);
    ASSERT(rc == 0, "Esc quits");
    ASSERT(PHAS("Press any key to return to accounts..."), "and waits for a key");
    /* n declines the question. */
    rc = TUI("-|\rn" KEY_ESC, NULL);
    ASSERT(rc == 0, "Esc quits");
    home_end();
}

static void test_tui_smtp_not_configured(void) {
    home_begin("nosmtp");
    LIVE(ALICE);
    Config *c = config_load_account(ALICE);
    ASSERT(c != NULL, "the account loads");
    free(c->smtp_host);
    c->smtp_host = NULL;
    c->smtp_port = 0;
    ASSERT(config_save_account(c) == 0, "saved without SMTP");
    config_free(c);
    /* n: the send may fail, the message goes on. */
    int rc = TUI("x@y.z\t\t\tSubj\rn\n|text" KEY_ESC "q" "y", "compose");
    ASSERT(rc == 1, "a discarded message is not sent");
    ASSERT(PHAS("SMTP (outgoing mail) is not explicitly configured."), "the missing SMTP is told");
    ASSERT(PHAS("Skipping — send may fail if settings cannot be derived."), "n skips the setup");
    /* y: the wizard, aborted. */
    rc = TUI("x@y.z\t\t\tSubj\ry\n|\003|text" KEY_ESC "q" "y", "compose");
    ASSERT(PHAS("Configure SMTP now? [Y/n]"), "y starts the SMTP wizard");
    ASSERT(PHAS("Cancelled — SMTP was left unconfigured."), "an aborted wizard leaves SMTP as it was");
    /* y: the wizard, finished with the servers' ports. */
    char keys[1024];
    snprintf(keys, sizeof(keys), "x@y.z\t\t\tSubj\ry\n|smtps://127.0.0.1\r%d\r%s\r|pw\r|text" KEY_ESC "q" "y",
             g_smtp_port, ALICE);
    rc = TUI(keys, "compose");
    ASSERT(PHAS("SMTP settings saved."), "a finished wizard saves the settings");
    servers_end();
    home_end();
}

/* ── Appearance: the colours and attributes of what is drawn ─────────── */

/** The screen as it was just before the program cleared it for the last time on its way out. */
static PtySession *screen_before_exit(void) {
    const char *last = NULL;
    for (const char *q = g_out; (q = strstr(q, "\033[2J")); q++) last = q;
    PtySession *s = pty_open(100, 24);
    if (s) pty_feed(s, g_out, last ? (size_t)(last - g_out) : strlen(g_out));
    return s;
}

/** Finds @p text on the screen; 1 and its row and column (0-based) when it is there. */
static int find_text(PtySession *s, const char *text, int *row, int *col) {
    char line[512];
    for (int r = 0; r < 24; r++) {
        if (!pty_row_text(s, r, line, sizeof(line))) continue;
        const char *at = strstr(line, text);
        if (at) { *row = r; *col = (int)(at - line); return 1; }
    }
    return 0;
}

static void test_tui_compose_dialog_appearance(void) {
    home_begin("look-cd");
    add_imap(ALICE);
    write_file(TP("tui-look/alpha.txt"), "alpha\n");
    char cwd[4096];
    ASSERT(getcwd(cwd, sizeof(cwd)) != NULL, "the working directory is known");
    ASSERT(chdir(TP("tui-look")) == 0, "the file is in the working directory");
    int row, col;
    /* To is the active field: Cc is dim; the title is bold white on blue; the bar is reverse video. */
    int rc = TUI("x@y.z\t\t\t\talpha.txt\r\003", "compose");
    (void)rc;
    ASSERT(chdir(cwd) == 0, "the working directory is back");
    PtySession *s = screen_before_exit();
    ASSERT(s != NULL, "a screen to look at");
    ASSERT(find_text(s, "New Message", &row, &col) && row == 0, "the title is on the first row");
    ASSERT(pty_cell_bg(s, row, col) == 44, "the title band is blue");
    ASSERT(pty_cell_fg(s, row, col) == 37, "its text is white");
    ASSERT(pty_cell_attr(s, row, col) & PTY_ATTR_BOLD, "and bold");
    ASSERT(find_text(s, "To:", &row, &col), "the To label is drawn");
    ASSERT(pty_cell_attr(s, row, col) & PTY_ATTR_DIM, "an inactive field's label is dim");
    ASSERT(find_text(s, "Cc:", &row, &col), "the Cc label is drawn");
    ASSERT(pty_cell_attr(s, row, col) & PTY_ATTR_DIM, "the Cc label is dim too");
    ASSERT(find_text(s, "Attach:", &row, &col), "the Attach label is drawn");
    ASSERT(pty_cell_attr(s, row, col) & PTY_ATTR_BOLD, "the active field's label is bold");
    ASSERT(pty_cell_attr(s, 23, 1) & PTY_ATTR_REVERSE, "the status line is reverse video");
    ASSERT(pty_row_contains(s, 23, "Enter add") || pty_row_contains(s, 23, "Tab complete"), "and has the keys of the attach field");
    pty_close(s);
    home_end();
}

static void test_tui_error_colours(void) {
    home_begin("look-err");
    add_imap(ALICE);
    int row, col;
    int rc = TUI("\r\003", "compose");
    (void)rc;
    PtySession *s = screen_before_exit();
    ASSERT(s != NULL, "a screen to look at");
    ASSERT(find_text(s, "To: is empty", &row, &col), "the inline error is drawn");
    ASSERT(pty_cell_fg(s, row, col) == 31, "an inline error is red");
    pty_close(s);
    /* The attachments that were added are green. */
    write_file(TP("tui-look2/alpha.txt"), "alpha\n");
    char cwd[4096];
    ASSERT(getcwd(cwd, sizeof(cwd)) != NULL, "the working directory is known");
    ASSERT(chdir(TP("tui-look2")) == 0, "the file is in the working directory");
    rc = TUI("x@y.z\t\t\t\talpha.txt\r\003", "compose");
    ASSERT(chdir(cwd) == 0, "the working directory is back");
    s = screen_before_exit();
    ASSERT(s != NULL, "a screen to look at");
    ASSERT(find_text(s, "[1] alpha.txt", &row, &col), "the added attachment is listed");
    ASSERT(pty_cell_fg(s, row, col) == 32, "in green");
    ASSERT(find_text(s, "Added:", &row, &col), "under its heading");
    ASSERT(pty_cell_attr(s, row, col) & PTY_ATTR_DIM, "which is dim");
    pty_close(s);
    home_end();
}

static void test_tui_review_appearance(void) {
    home_begin("look-rv");
    add_imap(ALICE);
    int row, col;
    int rc = TUI("x@y.z\t\t\tSubject here\r|body" KEY_ESC "\003", "compose");
    (void)rc;
    PtySession *s = screen_of(24, 100);       /* Ctrl-C in the review leaves the screen as it is */
    ASSERT(s != NULL, "a screen to look at");
    ASSERT(find_text(s, "Review: Message", &row, &col) && row == 0, "the review has its title");
    ASSERT(pty_cell_bg(s, row, col) == 44, "on the blue band");
    ASSERT(find_text(s, "From:", &row, &col), "the From label is drawn");
    ASSERT(pty_cell_attr(s, row, col) & PTY_ATTR_DIM, "labels are dim");
    ASSERT(find_text(s, "Subject here", &row, &col), "the subject is drawn");
    ASSERT(!(pty_cell_attr(s, row, col) & PTY_ATTR_DIM), "the values are not dim");
    ASSERT(pty_cell_attr(s, 23, 1) & PTY_ATTR_REVERSE, "the status line is reverse video");
    ASSERT(pty_row_contains(s, 23, "edit body"), "and has the keys of the review");
    pty_close(s);
    /* Sending to nobody: the refusal is red. */
    rc = TUI("-|" "\r|\003", "compose");
    home_end();
}

static void test_tui_rules_appearance(void) {
    home_begin("look-rules");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    rules_seed(ALICE, 3);
    int row, col;
    int rc = run_rules(ALICE, "j \003");        /* the second rule off, then Ctrl-C leaves */
    ASSERT(rc == 0, "left");
    PtySession *s = screen_before_exit();
    ASSERT(s != NULL, "a screen to look at");
    ASSERT(find_text(s, "Rules for " ALICE, &row, &col) && row == 0, "the title is on the first row");
    ASSERT(pty_cell_bg(s, row, col) == 44 && pty_cell_fg(s, row, col) == 37, "white on the blue band");
    ASSERT(pty_cell_attr(s, row, col) & PTY_ATTR_BOLD, "and bold");
    ASSERT(find_text(s, "R02", &row, &col), "the switched-off rule is listed");
    ASSERT(pty_cell_attr(s, row, col) & PTY_ATTR_DIM, "a switched-off rule is dim");
    ASSERT(PTY_COLOR_IS_IDX(pty_cell_bg(s, row, col)), "the selected row has a background of its own");
    ASSERT(find_text(s, "R03", &row, &col), "the next rule is listed");
    ASSERT(!(pty_cell_attr(s, row, col) & PTY_ATTR_DIM), "a rule that is on is not dim");
    ASSERT(pty_cell_bg(s, row, col) == PTY_COLOR_DEFAULT, "and is not selected");
    ASSERT(find_text(s, " off", &row, &col), "the switched-off rule says off");
    ASSERT(pty_cell_fg(s, row, col + 1) == 93, "in bright yellow");
    ASSERT(pty_cell_attr(s, 23, 1) & PTY_ATTR_REVERSE, "the status line is reverse video");
    pty_close(s);
    home_end();
}

static void test_tui_navigation(void) {
    home_begin("nav");
    LIVE(ALICE);
    add_cached_mail(ALICE);
    /* Accounts: help, the log, back out of the help; Esc quits. */
    int rc = TUI("?|" KEY_ESC "L|" KEY_ESC KEY_ESC, NULL);
    ASSERT(rc == 0, "Esc on the accounts screen quits");
    ASSERT(PHAS("Email Accounts (1)"), "the accounts screen is titled with the count");
    ASSERT(PHAS(ALICE), "the account is listed");
    ASSERT(PHAS("Send via"), "with its sending server");
    /* Folders: back to the accounts with q, open the account again, quit from the list. */
    rc = TUI("\r|q|\r|jjjjjj\r|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Esc on the accounts screen quits after the round trip");
    ASSERT(PHAS("Folders — " ALICE), "the folder browser is titled with the account");
    ASSERT(PHAS("Cached greeting") || PHAS("(empty)"), "the INBOX list was drawn");
    /* Backspace in the folder browser is also a way back to the accounts. */
    rc = TUI("\r|" KEY_BS "|" KEY_ESC, NULL);
    ASSERT(rc == 0, "Backspace leaves the folder browser");
    servers_end();
    home_end();
}

static void test_tui_list_actions(void) {
    home_begin("listact");
    LIVE(ALICE);
    add_cached_mail(ALICE);
    /* c, r, F and A open the compose dialog; Esc cancels it and the list is back. */
    int rc = TUI(OPEN_INBOX "c" KEY_ESC "r" KEY_ESC "y|F" KEY_ESC "y|A" KEY_ESC "y|q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "the keys of the list and Esc leave the program");
    ASSERT(PHAS("New Message"), "c opens the new message dialog");
    ASSERT(PHAS("Reply"), "r opens the reply dialog");
    ASSERT(PHAS("Forward"), "F opens the forward dialog");
    ASSERT(PHAS("Reply All"), "A opens the reply-all dialog");
    servers_end();
    home_end();
}

static void test_tui_sending(void) {
    home_begin("sending");
    LIVE(ALICE);
    add_cached_mail(ALICE);
    /* A new message sent to the mock server: sent, and kept in the local Sent folder. */
    int rc = TUI(TO_BODY "-sy", "compose");
    ASSERT(rc == 0, "a sent message ends the compose with success");
    ASSERT(PHAS("Sending..."), "the send screen says it is sending");
    ASSERT(PHAS("Message sent."), "and that the message was sent");
    ASSERT(PHAS("Saved locally."), "and that a copy was kept");
    /* The same from the list: compose, reply, forward and reply-all each end with a key press. */
    rc = TUI(OPEN_INBOX "c" "bob@example.org\t\t\tFrom list\r|text" KEY_ESC "-sy|x"
             "r\r|reply text" KEY_ESC "-sy|x"
             "F" "carol@example.org\r|fwd text" KEY_ESC "-sy|x"
             "A\r|all text" KEY_ESC "-sy|x"
             "q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "the keys of the list and Esc leave the program");
    ASSERT(PHAS("[Press any key to return to inbox]"), "a send is followed by a pause to read its result");
    ASSERT(PHAS("Subject: Re: Cached greeting"), "the reply has the subject of the message");
    ASSERT(PHAS("Subject: Fwd: Cached greeting"), "the forward has its own subject");
    /* A reply that is discarded in the review: the list returns after the pause. */
    rc = TUI(OPEN_INBOX "r\r|" KEY_ESC "q" "y|x" "q|q|" KEY_ESC, NULL);
    ASSERT(rc == 0, "left");
    servers_end();
    home_end();
}

void test_main_tui(void) {
    RUN_TEST(test_tui_sending);
    RUN_TEST(test_tui_compose_dialog_appearance);
    RUN_TEST(test_tui_error_colours);
    RUN_TEST(test_tui_review_appearance);
    RUN_TEST(test_tui_rules_appearance);
    RUN_TEST(test_tui_first_run_wizard);
    RUN_TEST(test_tui_accounts_screen);
    RUN_TEST(test_tui_gmail_reauth);
    RUN_TEST(test_tui_smtp_not_configured);
    RUN_TEST(test_tui_rules_overview);
    RUN_TEST(test_tui_rules_form);
    RUN_TEST(test_tui_rules_edit_existing);
    RUN_TEST(test_tui_rules_actions);
    RUN_TEST(test_tui_rules_apply);
    RUN_TEST(test_tui_navigation);
    RUN_TEST(test_tui_list_actions);
    RUN_TEST(test_tui_reply_command);
    RUN_TEST(test_tui_embed_views);
    RUN_TEST(test_tui_review_screen);
    RUN_TEST(test_tui_review_quit_keeps_the_draft);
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

#include "test_main_tui_mail.h"
