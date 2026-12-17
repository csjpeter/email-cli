/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-06 */
/* Unit tests of src/main_ro.c, src/main_sync.c and src/main_import_rules.c: their main() in a forked child. */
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
#include "fs_util.h"
#include <time.h>
#include "platform/path.h"
#include "test_helpers.h"

/** The three main() functions, renamed by tests/CMakeLists.txt. */
int email_ro_main(int argc, char *argv[]);
int email_sync_main(int argc, char *argv[]);
int email_import_rules_main(int argc, char *argv[]);

typedef int (*MainFn)(int, char **);

static char g_out[65536];
static char g_err[65536];

static void slurp(const char *path, char *buf, size_t size) {
    buf[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return;
    size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
}

/** Runs @p fn as program @p name in a child of its own; the output stays in g_out and g_err. */
static int run_prog(MainFn fn, const char *name, const char *input, ...) {
    char *argv[40];
    int argc = 0;
    argv[argc++] = strdup(name);
    va_list ap;
    va_start(ap, input);
    const char *a;
    while (argc < 39 && (a = va_arg(ap, const char *)) != NULL)
        argv[argc++] = strdup(a);
    va_end(ap);
    argv[argc] = NULL;

    const char *in = TP("tools-stdin"), *out = TP("tools-stdout"), *err = TP("tools-stderr");
    FILE *f = fopen(in, "w");
    if (f) {
        if (input) fputs(input, f);
        fclose(f);
    }
    fflush(stdout);
    fflush(stderr);
    struct sigaction dfl, old_chld;
    memset(&dfl, 0, sizeof(dfl));
    dfl.sa_handler = SIG_DFL;
    sigaction(SIGCHLD, &dfl, &old_chld);
    pid_t pid = fork();
    if (pid == 0) {
        int fi = open(in, O_RDONLY);
        int fo = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int fe = open(err, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fi < 0 || fo < 0 || fe < 0 || dup2(fi, 0) < 0 || dup2(fo, 1) < 0 || dup2(fe, 2) < 0)
            _exit(99);
        char *av[40];
        memcpy(av, argv, sizeof(av[0]) * (size_t)(argc + 1));
        exit(fn(argc, av));
    }
    int status = 0;
    int rc = -1;
    if (pid > 0 && test_wait_child(pid, &status, 30000 * test_wait_scale()) == 0 &&
        WIFEXITED(status))
        rc = WEXITSTATUS(status);
    sigaction(SIGCHLD, &old_chld, NULL);
    for (int i = 0; i < argc; i++) free(argv[i]);
    slurp(out, g_out, sizeof(g_out));
    slurp(err, g_err, sizeof(g_err));
    return rc;
}

#define RO(...)    run_prog(email_ro_main, "email-cli-ro", NULL, __VA_ARGS__, (const char *)NULL)
#define SYNC(...)  run_prog(email_sync_main, "email-sync", NULL, __VA_ARGS__, (const char *)NULL)
#define SYNC0()    run_prog(email_sync_main, "email-sync", NULL, (const char *)NULL)
#define IMP(...)   run_prog(email_import_rules_main, "email-import-rules", NULL, __VA_ARGS__, (const char *)NULL)
#define IMP0()     run_prog(email_import_rules_main, "email-import-rules", NULL, (const char *)NULL)
#define HAS(buf, s) (strstr(buf, s) != NULL)
#define EXPECT(call, status, buf, text) do { \
        int rc_ = (call); \
        if (rc_ != (status) || !HAS(buf, text)) \
            printf("  exit %d\n  stdout: %s\n  stderr: %s\n", rc_, g_out, g_err); \
        ASSERT(rc_ == (status), "exit status of " #call); \
        ASSERT(HAS(buf, text), "output of " #call); \
    } while (0)
#define OK(call, text)    EXPECT(call, 0, g_out, text)
#define FAILS(call, text) EXPECT(call, 1, g_err, text)

/* ── Fixtures ────────────────────────────────────────────────────────── */

static char g_saved_home[4096];
static char g_saved_path[8192];

static void home_begin(const char *name) {
    const char *h = getenv("HOME");
    snprintf(g_saved_home, sizeof(g_saved_home), "%s", h ? h : "");
    char rel[128];
    snprintf(rel, sizeof(rel), "tools-home-%s", name);
    test_rmtree(TP(rel));
    mkdir(TP(rel), 0700);
    setenv("HOME", TP(rel), 1);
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
#define BOB   "bob@example.org"
#define GMAIL "carol@example.org"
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

static void add_gmail(const char *user) {
    Config c = {0};
    c.user = (char *)user;
    c.gmail_mode = 1;
    c.gmail_refresh_token = (char *)"not-a-real-token";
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

/* ── email-cli-ro ────────────────────────────────────────────────────── */

static void test_ro_version_and_help(void) {
    home_begin("ro-help");
    OK(RO("--version"), "email-cli-ro ");
    OK(RO("-V"), "email-cli-ro ");
    OK(run_prog(email_ro_main, "email-cli-ro", NULL, (const char *)NULL), "email-cli-ro");
    OK(RO("--help"), "email-cli-ro");
    OK(RO("help"), "email-cli-ro");
    static const char *const pages[] = {
        "list", "show", "list-folders", "list-attachments", "save-attachment",
        "list-labels", "list-accounts", "help",
    };
    for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
        ASSERT(RO("help", pages[i]) == 0, "help <command> succeeds");
        ASSERT(strlen(g_out) > 40, "the page is printed");
        char page[65536];
        snprintf(page, sizeof(page), "%s", g_out);
        ASSERT(RO(pages[i], "--help") == 0, "<command> --help succeeds");
        ASSERT(strcmp(page, g_out) == 0, "<command> --help is the page of help <command>");
    }
    FAILS(RO("help", "nonsense"), "Unknown command 'nonsense'.");
    FAILS(RO("--columns"), "--columns");
    home_end();
}

static void test_ro_accounts(void) {
    home_begin("ro-acc");
    FAILS(RO("list"), "No configuration found.");
    FAILS(RO("list-folders"), "No configuration found.");
    OK(RO("list-accounts"), "");
    add_imap(ALICE);
    add_imap(BOB);
    FAILS(RO("list"), "Multiple accounts configured. Specify which to use:");
    ASSERT(HAS(g_err, "email-cli-ro " BOB " list"), "each account is offered");
    FAILS(RO("--account", "nobody@example.org", "list"), "Account 'nobody@example.org' not found.");
    OK(RO("list-accounts"), BOB);
    OK(RO("list-accounts", "--json"), "\"");
    OK(RO(ALICE, "list", "--batch"), "");
    ASSERT(RO("--account", ALICE, "--batch", "list") == 0, "--account selects the account");
    FAILS(RO(ALICE, "frobnicate"), "Unknown command 'frobnicate'.");
    FAILS(RO(ALICE, "frobnicate", "--debug"), "Failed");
    static const char *const blocked[] = {
        "mark-read", "mark-unread", "mark-starred", "remove-starred", "add-label",
        "remove-label", "create-label", "delete-label", "create-folder", "delete-folder",
        "mark-junk", "mark-notjunk", "trash", "archive", "move", "reply", "forward",
        "add-account", "remove-account",
    };
    for (size_t i = 0; i < sizeof(blocked) / sizeof(blocked[0]); i++) {
        ASSERT(RO(ALICE, blocked[i]) == 1, "a change is refused in read-only mode");
        ASSERT(HAS(g_err, "is not available in read-only mode"), "and says why");
        ASSERT(HAS(g_err, "Use 'email-cli' for write operations."), "and where to go");
    }
    FAILS(RO(ALICE, "show", "1", "--columns", "A"), "--columns");
    ASSERT(RO(ALICE, "list", "--columns") == 1, "--columns without a value is refused");
    home_end();
}

static void test_ro_list_options(void) {
    home_begin("ro-list");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    OK(RO("list", "--all", "--batch"), "Cached greeting");
    OK(RO("list", "--json", "--limit", "5", "--offset", "1"), "\"Cached greeting\"");
    OK(RO("list", "--folder", "INBOX", "--from", "dave", "--since", "2026-01-01",
          "--before", "2027-01-01"), "Cached greeting");
    OK(RO("list", "--label", "INBOX"), "Cached greeting");
    OK(RO("list", "--all-accounts"), "=== " ALICE " ===");
    FAILS(RO("list", "--folder"), "--folder requires a name.");
    FAILS(RO("list", "--label"), "--label requires a name.");
    FAILS(RO("list", "--limit"), "--limit requires a number.");
    FAILS(RO("list", "--limit", "0"), "--limit must be a positive integer.");
    FAILS(RO("list", "--offset"), "--offset requires a number.");
    FAILS(RO("list", "--offset", "x"), "--offset must be a positive integer.");
    FAILS(RO("list", "--from"), "--from requires a substring.");
    FAILS(RO("list", "--since"), "--since requires a date");
    FAILS(RO("list", "--before"), "--before requires a date");
    FAILS(RO("list", "--before", "2026-1-1"), "--before must be a date in YYYY-MM-DD form");
    FAILS(RO("list", "--since", "2026/01/01"), "--since must be a date");
    FAILS(RO("list", "--bogus"), "Unknown option '--bogus' for 'list'.");
    FAILS(RO("list", "--all-accounts", "--json"), "cannot be combined with --json");
    ASSERT(RO("list", "--all-accounts", "--bogus") == 1, "a bad option stops all accounts");
    home_end();

    home_begin("ro-list-none");
    FAILS(RO("list", "--all-accounts"), "No accounts configured.");
    home_end();
}

static void test_ro_read_commands(void) {
    home_begin("ro-read");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    OK(RO("show", "42", "--folder", "INBOX"), "Hello from the cache.");
    OK(RO("show", "42", "--raw", "--folder", "INBOX"), "Message-ID: <cached-42@example.org>");
    OK(RO("show", UID42, "--label", "INBOX", "--json", "--batch"), "Cached greeting");
    FAILS(RO("show"), "'show' requires a UID argument.");
    FAILS(RO("show", "x1"), "UID must be a positive integer (got 'x1')");
    FAILS(RO("show", "0"), "UID must be a positive integer (got '0')");
    FAILS(RO("show", "99999999999"), "UID must be a positive integer");
    FAILS(RO("show", "1", "2"), "Unknown option '2' for 'show'.");
    FAILS(RO("show", "1", "--folder"), "--folder requires a name.");
    FAILS(RO("show", "1", "--raw", "--json"), "--raw cannot be combined with --json.");
    ASSERT(RO("list-folders", "--batch") != 99, "list-folders runs");
    ASSERT(RO("list-folders", "--tree", "--json") != 99, "list-folders --tree runs");
    FAILS(RO("list-folders", "--bogus"), "Unknown option '--bogus' for 'list-folders'.");
    FAILS(RO("list-attachments"), "'list-attachments' requires a UID argument.");
    FAILS(RO("list-attachments", "abc"), "UID must be a positive integer (got 'abc')");
    ASSERT(RO("list-attachments", "--batch", "42") != 99, "list-attachments runs");
    ASSERT(RO("list-attachments", "--json", UID42) != 99, "list-attachments with a 16-digit UID");
    FAILS(RO("save-attachment", "42"), "requires a UID and a filename.");
    FAILS(RO("save-attachment", "--batch", "zz", "a.txt"), "UID must be a positive integer");
    ASSERT(RO("save-attachment", "42", "a.txt", TP("tools-att")) == 1,
           "a message without that attachment fails");
    ASSERT(RO("list-labels") != 99, "list-labels ends");
    ASSERT(RO("--debug", "list-labels") != 99, "--debug writes the trace");
    home_end();

    home_begin("ro-gmail");
    add_gmail(GMAIL);
    ASSERT(RO("list-labels", "--json") != 99, "list-labels of a Gmail account ends");
    home_end();
}

/* ── email-sync ──────────────────────────────────────────────────────── */

/** A crontab of its own in front of the PATH, so that no test touches the user's crontab. */
static void fake_crontab_begin(void) {
    const char *p = getenv("PATH");
    snprintf(g_saved_path, sizeof(g_saved_path), "%s", p ? p : "");
    test_rmtree(TP("tools-bin"));
    mkdir(TP("tools-bin"), 0700);
    char script[8192];
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "store='%s'\n"
             "if [ \"$1\" = \"-l\" ]; then [ -f \"$store\" ] && exec cat \"$store\"; "\
             "echo 'no crontab for tester' >&2; exit 1; fi\n"
             "if [ \"$1\" = \"-\" ]; then cat > \"$store\"; exit 0; fi\n"
             "exit 2\n", TP("tools-crontab"));
    write_file(TP("tools-bin/crontab"), script);
    chmod(TP("tools-bin/crontab"), 0700);
    unlink(TP("tools-crontab"));
    char path[9000];
    snprintf(path, sizeof(path), "%s:%s", TP("tools-bin"), g_saved_path);
    setenv("PATH", path, 1);
}

static void fake_crontab_end(void) {
    setenv("PATH", g_saved_path, 1);
}

static void test_sync_help_and_options(void) {
    home_begin("sync-help");
    OK(SYNC("--version"), "email-sync ");
    OK(SYNC("-V"), "email-sync ");
    OK(SYNC("--help"), "Usage: email-sync");
    OK(SYNC("-h"), "Usage: email-sync");
    OK(SYNC("cron", "--help"), "Usage: email-sync cron");
    OK(SYNC("cron", "-h"), "Usage: email-sync cron");
    FAILS(SYNC("cron"), "Usage: email-sync cron <setup|remove|status>");
    FAILS(SYNC("cron", "bogus"), "Usage: email-sync cron <setup|remove|status>");
    FAILS(SYNC("--account"), "--account requires an email address.");
    FAILS(SYNC("--bogus"), "Unknown option '--bogus'.");
    FAILS(SYNC("cron", "setup"), "No configuration found");
    home_end();
}

/** The cron beat decides from the configuration whether the interval has passed (EMAIL-351). */
static void test_sync_scheduled(void) {
    home_begin("sync-scheduled");
    add_imap(ALICE);   /* SYNC_INTERVAL=5 */
    const char *home = getenv("HOME");
    char stamp[4200], text[256];
    snprintf(stamp, sizeof(stamp), "%s/.local/share/email-cli/sync-last", home);

    /* a run 1 minute ago: the 5-minute interval has not passed, nothing is synced */
    char dir[4200];
    snprintf(dir, sizeof(dir), "%s/.local/share/email-cli", home);
    fs_mkdir_p(dir, 0700);
    snprintf(text, sizeof(text), "%lld\n", (long long)time(NULL) - 60);
    write_file(stamp, text);
    OK(SYNC("--scheduled"), "");
    ASSERT(!HAS(g_out, "Sync") && g_err[0] == '\0', "scheduled: before the interval nothing runs");

    /* the configuration changed to 1 minute: the next beat runs, with no crontab edit */
    {
        Config c = {0};
        char host[64];
        snprintf(host, sizeof(host), "imaps://127.0.0.1:%d", test_unused_port());
        c.host = host; c.user = (char *)ALICE; c.pass = (char *)"secret-pw";
        c.folder = (char *)"INBOX"; c.sync_interval = 1;
        ASSERT(config_save_account(&c) == 0, "scheduled: interval changed in the config");
    }
    snprintf(text, sizeof(text), "%lld\n", (long long)time(NULL) - 120);
    write_file(stamp, text);
    int rc = SYNC("--scheduled");
    ASSERT(rc == 1, "scheduled: a due beat runs the sync (the server is unreachable here)");
    slurp(stamp, text, sizeof(text));
    ASSERT(atoll(text) >= (long long)time(NULL) - 10, "scheduled: the time of the run is recorded");

    /* a plain run is never skipped */
    snprintf(text, sizeof(text), "%lld\n", (long long)time(NULL));
    write_file(stamp, text);
    ASSERT(SYNC0() == 1, "scheduled: without --scheduled the sync always runs");
    home_end();
}

static void test_sync_cron(void) {
    home_begin("sync-cron");
    fake_crontab_begin();
    OK(SYNC("cron", "status"), "No email-sync cron entry found.");
    OK(SYNC("cron", "remove"), "No email-sync cron entry found.");
    add_imap(ALICE);
    OK(SYNC("cron", "setup"), "Cron job installed: * * * * *");
    char text[4096];
    slurp(TP("tools-crontab"), text, sizeof(text));
    ASSERT(HAS(text, "email-sync --scheduled >> ~/.cache/email-cli/sync.log"), "the crontab holds the entry");
    ASSERT(!HAS(text, "*/"), "the interval is not baked into the crontab line (EMAIL-351)");
    OK(SYNC("cron", "setup"), "Cron job already installed");
    /* a line of an older version (a baked-in interval) is replaced, never doubled */
    write_file(TP("tools-crontab"), "*/5 * * * * /usr/bin/email-sync >> ~/.cache/email-cli/sync.log 2>&1\n");
    OK(SYNC("cron", "setup"), "Cron job updated: * * * * *");
    slurp(TP("tools-crontab"), text, sizeof(text));
    ASSERT(HAS(text, "--scheduled") && !HAS(text, "*/5"), "the old line is replaced");
    OK(SYNC("cron", "status"), "Cron entry found:");
    OK(SYNC("cron", "remove"), "Cron job removed.");
    slurp(TP("tools-crontab"), text, sizeof(text));
    ASSERT(!HAS(text, "email-sync"), "the entry is gone");
    fake_crontab_end();
    home_end();

    /* No interval configured: the default is used and saved. */
    home_begin("sync-cron-default");
    fake_crontab_begin();
    Config c = {0};
    char host[64];
    snprintf(host, sizeof(host), "imaps://127.0.0.1:%d", test_unused_port());
    c.host = host;
    c.user = (char *)ALICE;
    c.pass = (char *)"secret-pw";
    c.folder = (char *)"INBOX";
    ASSERT(config_save_account(&c) == 0, "an account without an interval");
    OK(SYNC("cron", "setup"), "sync_interval not configured; using default of 5 minutes.");
    fake_crontab_end();
    home_end();

    /* A crontab that cannot be read is left as it is, and crontab is quoted. */
    home_begin("sync-cron-unreadable");
    fake_crontab_begin();
    write_file(TP("tools-bin/crontab"),
               "#!/bin/sh\n[ \"$1\" = -l ] && { echo 'cannot open your crontab' >&2; exit 1; }\n"
               "echo written > \"$0.written\"\n");
    add_imap(ALICE);
    FAILS(SYNC("cron", "setup"), "cannot open your crontab");
    FAILS(SYNC("cron", "remove"), "nothing was changed");
    FAILS(SYNC("cron", "status"), "Cannot read the crontab");
    ASSERT(access(TP("tools-bin/crontab.written"), F_OK) != 0, "the crontab was not written");
    fake_crontab_end();
    home_end();
}

static void test_sync_runs(void) {
    home_begin("sync-run");
    ASSERT(SYNC0() != 99, "a sync without an account ends");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    FAILS(SYNC0(), "Sync failed. Run again with --debug to write a trace to ");
    FAILS(SYNC("--debug"), "Sync failed. Check logs in ");
    struct stat st;
    char log[4600];
    snprintf(log, sizeof(log), "%s/.cache/email-cli/logs/sync-session.log", getenv("HOME"));
    ASSERT(stat(log, &st) == 0, "--debug writes the session log");
    ASSERT(SYNC("--account", ALICE, "--verbose", "--reconcile") == 1, "a sync without a server fails");
    ASSERT(SYNC("-v") == 1, "-v is --verbose");
    OK(SYNC("--rebuild-index"), "");
    OK(SYNC("--rebuild-index", "--account", ALICE), "");
    OK(SYNC("--rebuild-contacts"), "Contacts rebuilt for " ALICE);
    ASSERT(SYNC("--rebuild-contacts", "--account", "nobody@example.org") == 1,
           "an unknown account fails");
    ASSERT(HAS(g_err, "not found"), "and is named");
    ASSERT(SYNC("--apply-rules") != 99, "apply-rules ends");
    ASSERT(SYNC("--apply-rules", "--verbose", "--account", ALICE) != 99, "verbose apply-rules ends");
    home_end();
}

/* ── email-import-rules ──────────────────────────────────────────────── */

static const char *const TB_FILTERS =
    "version=\"9\"\n"
    "name=\"Github mail\"\n"
    "enabled=\"yes\"\n"
    "condition=\"AND (from,contains,@github.com) (subject,doesn't contain,spam)\"\n"
    "action=\"Move to folder\"\n"
    "actionValue=\"imap://alice@127.0.0.1/GitHub\"\n"
    "\n"
    "name=\"Either\"\n"
    "condition=\"OR (to,begins with,list@) (subject,ends with,[x]) (body,is,hello)\"\n"
    "action=\"Mark as read\"\n"
    "action=\"Mark as unread\"\n"
    "action=\"Mark as starred\"\n"
    "action=\"Mark as junk\"\n"
    "action=\"Delete\"\n"
    "\n"
    "name=\"Old\"\n"
    "condition=\"AND (age,greater than,30) (age,less than,5)\"\n"
    "action=\"Forward\"\n"
    "actionValue=\"someone@example.org\"\n"
    "\n"
    "name=\"Labels\"\n"
    "condition=\"AND (from,isn't,boss)\"\n"
    "action=\"Label\"\n"
    "actionValue=\"$label2\"\n"
    "action=\"Label\"\n"
    "actionValue=\"$label9\"\n"
    "action=\"Label\"\n"
    "actionValue=\"Plain\"\n"
    "action=\"Mark read\"\n"
    "action=\"Mark unread\"\n"
    "action=\"Mark as flagged\"\n"
    "action=\"JunkScore\"\n"
    "\n"
    "name=\"Unsupported\"\n"
    "condition=\"AND (priority,is,high) (from,matches,x)\"\n"
    "action=\"Stop execution\"\n"
    "junk line without an equals sign\n"
    "actionValue=\"ignored\"\n"
    "\n"
    "name=\"Last without a blank line\"\n"
    "condition=\"AND (subject,contains,news)\"\n"
    "action=\"Move to folder\"\n"
    "actionValue=\"imap://alice@127.0.0.1/Bulk\"\n";

/** A Thunderbird profile at @p dir for the host 127.0.0.1 and the account ALICE. */
static void make_profile(const char *dir) {
    char path[4700];
    snprintf(path, sizeof(path), "%s/prefs.js", dir);
    write_file(path,
        "// comment\n"
        "user_pref(\"mail.server.server1.hostname\", \"127.0.0.1\");\n"
        "user_pref(\"mail.server.server1.userName\", \"alice@example.org\");\n"
        "user_pref(\"mail.server.server1.directory-rel\", \"[ProfD]ImapMail/127.0.0.1\");\n"
        "user_pref(\"mail.server.server2.hostname\", \"Local Folders\");\n"
        "user_pref(\"mail.server.server2.directory-rel\", \"[ProfD]Mail/Local Folders\");\n"
        "user_pref(\"mail.server.server0.hostname\", \"ignored\");\n"
        "user_pref(\"mail.server.serverx.hostname\", \"ignored\");\n"
        "user_pref(\"mail.server.server3.hostname\"\n"
        "user_pref(\"mail.server.server4.hostname\", broken);\n"
        "user_pref(\"other.pref\", 1);\n");
    snprintf(path, sizeof(path), "%s/ImapMail/127.0.0.1/msgFilterRules.dat", dir);
    write_file(path, TB_FILTERS);
}

static void test_import_options(void) {
    home_begin("imp-opts");
    OK(IMP("--help"), "Usage: email-import-rules");
    OK(IMP("-h"), "Usage: email-import-rules");
    OK(IMP("--version"), "email-import-rules ");
    OK(IMP("-V"), "email-import-rules ");
    FAILS(IMP("--thunderbird-path"), "--thunderbird-path requires a path.");
    FAILS(IMP("--account"), "--account requires an email address.");
    FAILS(IMP("--output"), "--output requires a path.");
    FAILS(IMP("--bogus"), "Unknown option '--bogus'.");
    FAILS(IMP("--output", TP("tools-out.ini")), "--output requires --account");
    FAILS(IMP0(), "No Thunderbird profile found at ~/.thunderbird.");
    home_end();
}

static void test_import_profile_detection(void) {
    home_begin("imp-detect");
    char tb[4600];
    snprintf(tb, sizeof(tb), "%s/.thunderbird", getenv("HOME"));
    mkdir(tb, 0700);
    FAILS(IMP0(), "No Thunderbird profile found");
    write_file(TP("tools-home-imp-detect/.thunderbird/stray-file"), "x\n");
    mkdir(TP("tools-home-imp-detect/.thunderbird/empty.default"), 0700);
    FAILS(IMP0(), "No Thunderbird profile found");
    mkdir(TP("tools-home-imp-detect/.thunderbird/a.default"), 0700);
    mkdir(TP("tools-home-imp-detect/.thunderbird/a.default/Mail"), 0700);
    FAILS(IMP0(), "No account configured");
    ASSERT(HAS(g_out, "Thunderbird profile: "), "the profile is named");
    mkdir(TP("tools-home-imp-detect/.thunderbird/b.default"), 0700);
    mkdir(TP("tools-home-imp-detect/.thunderbird/b.default/ImapMail"), 0700);
    FAILS(IMP0(), "No account configured");
    home_end();
}

static void test_import_all_accounts(void) {
    home_begin("imp-all");
    add_imap(ALICE);
    add_imap(BOB);
    char profile[4600];
    snprintf(profile, sizeof(profile), "%s/.thunderbird/p.default", getenv("HOME"));
    make_profile(profile);
    OK(IMP("--dry-run"), "Found 6 rule(s):");
    ASSERT(HAS(g_out, "--- Account: " ALICE " ---"), "the account is named");
    ASSERT(HAS(g_out, "then-move-folder  = GitHub"), "the folder of a move");
    ASSERT(HAS(g_out, "then-forward-to   = someone@example.org"), "the forward");
    ASSERT(HAS(g_out, "then-add-label    = Work"), "a numbered label");
    ASSERT(HAS(g_out, "then-add-label    = Label9"), "an unknown numbered label");
    ASSERT(HAS(g_out, "then-add-label    = Plain"), "a plain label");
    ASSERT(HAS(g_out, "then-remove-label = UNREAD"), "mark as read");
    ASSERT(HAS(g_out, "[dry-run] Rules NOT saved."), "a dry run saves nothing");
    ASSERT(HAS(g_err, "condition field \"priority\" is not supported"), "a field warning");
    ASSERT(HAS(g_err, "match type \"matches\" is not supported"), "a match warning");
    ASSERT(HAS(g_err, "action \"Stop execution\" is not supported"), "an action warning");
    ASSERT(HAS(g_out, "No matching Thunderbird account found"), "the other account is skipped");
    MailRules *r = mail_rules_load(ALICE);
    ASSERT(!r || r->count == 0, "nothing is stored by a dry run");
    mail_rules_free(r);
    OK(IMP("--thunderbird-path", profile), "Rules saved to ~/.config/email-cli/accounts/" ALICE "/rules.ini");
    r = mail_rules_load(ALICE);
    ASSERT(r && r->count == 6, "the rules are stored");
    mail_rules_free(r);
    home_end();
}

static void test_import_one_account(void) {
    home_begin("imp-one");
    add_imap(ALICE);
    add_imap(BOB);
    char profile[4600];
    snprintf(profile, sizeof(profile), "%s/p", getenv("HOME"));
    make_profile(profile);
    OK(IMP("--thunderbird-path", profile, "--account", ALICE, "--dry-run"),
       "Account: " ALICE " → Thunderbird dir: 127.0.0.1");
    ASSERT(HAS(g_out, "Found 6 rule(s):"), "the rules are found");
    char outfile[4700];
    snprintf(outfile, sizeof(outfile), "%s/out/rules-copy.ini", getenv("HOME"));
    OK(IMP("--thunderbird-path", profile, "--account", ALICE, "--output", outfile),
       "Rules saved to: ");
    char text[16384];
    slurp(outfile, text, sizeof(text));
    ASSERT(HAS(text, "[rule \"Github mail\"]"), "the file holds the rules");
    ASSERT(HAS(text, "then-move-folder  = GitHub"), "with their actions");
    ASSERT(HAS(text, "then-forward-to   = someone@example.org"), "and the forward");
    FAILS(IMP("--thunderbird-path", profile, "--account", ALICE, "--output", "/proc/nope/x.ini"),
          "Cannot write to /proc/nope/x.ini");
    FAILS(IMP("--thunderbird-path", profile, "--account", BOB),
          "No Thunderbird account found for '" BOB "'");
    OK(IMP("--thunderbird-path", profile, "--account", "nobody@example.org", "--dry-run"), "No rules found.");
    home_end();

    /* An account with no filter file: no rules. */
    home_begin("imp-none");
    add_imap(ALICE);
    snprintf(profile, sizeof(profile), "%s/p", getenv("HOME"));
    make_profile(profile);
    snprintf(outfile, sizeof(outfile), "%s/ImapMail/127.0.0.1/msgFilterRules.dat", profile);
    unlink(outfile);
    OK(IMP("--thunderbird-path", profile, "--account", ALICE), "No rules found.");
    write_file(outfile, "name=\"Empty\"\ncondition=\"AND (priority,is,high)\"\naction=\"Nothing\"\n");
    OK(IMP("--thunderbird-path", profile, "--account", ALICE, "--dry-run"), "Found 1 rule(s):");
    ASSERT(HAS(g_err, "no conditions or actions could be converted"), "an empty rule is warned about");
    ASSERT(HAS(g_out, "[rule \"Empty\"]"), "and printed");
    home_end();
}

void test_main_tools(void) {
    RUN_TEST(test_ro_version_and_help);
    RUN_TEST(test_ro_accounts);
    RUN_TEST(test_ro_list_options);
    RUN_TEST(test_ro_read_commands);
    RUN_TEST(test_sync_help_and_options);
    RUN_TEST(test_sync_scheduled);
    RUN_TEST(test_sync_cron);
    RUN_TEST(test_sync_runs);
    RUN_TEST(test_import_options);
    RUN_TEST(test_import_profile_detection);
    RUN_TEST(test_import_all_accounts);
    RUN_TEST(test_import_one_account);
}
