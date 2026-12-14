/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-06 */
/* Unit tests of src/main.c: email-cli's main() called in a forked child. */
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
#include "test_helpers.h"

/** src/main.c compiled with -Dmain=email_cli_main (tests/CMakeLists.txt). */
int email_cli_main(int argc, char *argv[]);

/* ── Running the program ─────────────────────────────────────────────── */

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

/**
 * Runs email-cli in a child of its own, so that its globals and exit paths
 * stay its own.  @p input is its stdin; the arguments end with NULL.
 * Returns the exit status (or -1), the output is left in g_out and g_err.
 */
static int run_cli(const char *input, ...) {
    char *argv[40];
    int argc = 0;
    argv[argc++] = strdup("email-cli");
    va_list ap;
    va_start(ap, input);
    const char *a;
    while (argc < 39 && (a = va_arg(ap, const char *)) != NULL)
        argv[argc++] = strdup(a);
    va_end(ap);
    argv[argc] = NULL;

    const char *in = TP("main-stdin"), *out = TP("main-stdout"), *err = TP("main-stderr");
    FILE *f = fopen(in, "w");
    if (f) {
        if (input) fputs(input, f);
        fclose(f);
    }
    fflush(stdout);
    fflush(stderr);
    /* A handler an earlier suite left would reap the child and its status. */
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
        clearerr(stdin);
        if (fseek(stdin, 0, SEEK_SET) != 0) clearerr(stdin);
        char *av[40];
        memcpy(av, argv, sizeof(av[0]) * (size_t)(argc + 1));
        exit(email_cli_main(argc, av));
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

#define CLI(...)           run_cli(NULL, __VA_ARGS__, (const char *)NULL)
#define CLI_IN(input, ...) run_cli(input, __VA_ARGS__, (const char *)NULL)
#define HAS(buf, s)        (strstr(buf, s) != NULL)
#define EXPECT(call, status, buf, text) do { \
        int rc_ = (call); \
        if (rc_ != (status) || !HAS(buf, text)) \
            printf("  exit %d\n  stdout: %s\n  stderr: %s\n", rc_, g_out, g_err); \
        ASSERT(rc_ == (status), "exit status of " #call); \
        ASSERT(HAS(buf, text), "output of " #call); \
    } while (0)
#define OK(call, text)   EXPECT(call, 0, g_out, text)
#define FAILS(call, text) EXPECT(call, 1, g_err, text)

/* ── Fixtures ────────────────────────────────────────────────────────── */

static char g_saved_home[4096];

static void home_begin(const char *name) {
    const char *h = getenv("HOME");
    snprintf(g_saved_home, sizeof(g_saved_home), "%s", h ? h : "");
    char rel[128];
    snprintf(rel, sizeof(rel), "main-home-%s", name);
    test_rmtree(TP(rel));
    mkdir(TP(rel), 0700);
    setenv("HOME", TP(rel), 1);
    /* They override HOME; an earlier suite may have left them set. */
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

/* An IMAP account whose server is a loopback port nobody listens on. */
static void add_imap(const char *user) {
    char host[64], smtp[64];
    snprintf(host, sizeof(host), "imaps://127.0.0.1:%d", test_unused_port());
    snprintf(smtp, sizeof(smtp), "smtps://127.0.0.1");
    Config c = {0};
    c.host = host;
    c.user = (char *)user;
    c.pass = (char *)"secret-pw";
    c.folder = (char *)"INBOX";
    c.smtp_host = smtp;
    c.smtp_port = test_unused_port();
    c.sync_interval = 5;   /* cron mode: the readers use the local store */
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

#define UID42 "0000000000000042"   /* the decimal UID 42 */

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

/* ── Version and help ────────────────────────────────────────────────── */

static void test_main_version_and_general_help(void) {
    home_begin("help");
    OK(CLI("--version"), "email-cli ");
    OK(CLI("-V"), "email-cli ");
    OK(run_cli(NULL, (const char *)NULL), "Usage: email-cli [<account>] <command>");
    OK(CLI("--help"), "Batch-mode email CLI");
    OK(CLI("help"), "Batch-mode email CLI");
    OK(CLI("help", "--batch"), "Batch-mode email CLI");
    OK(CLI("help", "--help"), "email-cli help");
    OK(CLI("--batch"), "Batch-mode email CLI");
    FAILS(CLI("help", "nonsense"), "Unknown command 'nonsense'.");
    home_end();
}

static void test_main_help_pages(void) {
    static const char *const cmds[] = {
        "list", "show", "list-folders", "list-attachments", "save-attachment", "send",
        "config", "gmail", "mark-read", "mark-unread", "mark-starred", "remove-starred",
        "add-label", "remove-label", "list-labels", "create-label", "delete-label",
        "create-folder", "delete-folder", "move", "mark-junk", "trash", "archive", "reply",
        "forward", "mark-notjunk", "list-accounts", "add-account", "remove-account",
        "rules", "history", "revert", "migrate-credentials", "help",
    };
    home_begin("pages");
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        ASSERT(CLI("help", cmds[i]) == 0, "help <command> succeeds");
        ASSERT(strlen(g_out) > 40, "help <command> prints a page");
        if (strcmp(cmds[i], "gmail") != 0)
            ASSERT(HAS(g_out, "Usage: email-cli"), "the page has a usage line");
        char page[65536];
        snprintf(page, sizeof(page), "%s", g_out);
        ASSERT(CLI(cmds[i], "--help") == 0, "<command> --help succeeds");
        if (strcmp(cmds[i], "help") != 0)
            ASSERT(strcmp(page, g_out) == 0, "<command> --help is the page of help <command>");
    }
    static const char *const subs[] = {
        "apply", "add", "edit", "remove", "revert", "test", "copy", "move", "list", "check",
    };
    for (size_t i = 0; i < sizeof(subs) / sizeof(subs[0]); i++) {
        char want[64];
        snprintf(want, sizeof(want), "rules %s", subs[i]);
        OK(CLI("help", "rules", subs[i]), want);
    }
    home_end();
}

static void test_main_unknown_command_and_columns(void) {
    home_begin("unknown");
    add_imap(ALICE);
    FAILS(CLI("frobnicate"), "Unknown command 'frobnicate'.");
    ASSERT(HAS(g_err, "Run again with --debug"), "the failure names --debug");
    FAILS(CLI("frobnicate", "--debug"), "Failed. Check logs in ");
    struct stat st;
    char log[4600];
    snprintf(log, sizeof(log), "%s/.cache/email-cli/logs/session.log", getenv("HOME"));
    ASSERT(stat(log, &st) == 0, "--debug writes the session log");
    ASSERT(CLI("show", "1", "--columns", "A") == 1, "--columns is refused for show");
    ASSERT(HAS(g_err, "--columns"), "the refusal names the option");
    ASSERT(CLI("rules", "check", "--sort", "name") == 1, "--sort is refused for rules check");
    ASSERT(CLI("list", "--columns") == 1, "--columns without a value is refused");
    home_end();
}

/* ── Accounts ────────────────────────────────────────────────────────── */

static void test_main_account_resolution(void) {
    home_begin("resolve");
    FAILS(CLI_IN("", "list"), "Configuration aborted. Exiting.");
    add_imap(ALICE);
    add_imap(BOB);
    FAILS(CLI("list"), "Multiple accounts configured. Specify which to use:");
    ASSERT(HAS(g_err, "email-cli " BOB " list"), "each account is offered");
    FAILS(CLI("--account", "nobody@example.org", "list"),
          "Account 'nobody@example.org' not found.");
    FAILS(CLI("nobody@example.org", "list"), "Account 'nobody@example.org' not found.");
    OK(CLI("--batch", "--account", BOB, "config", "show"), "email-cli configuration (" BOB ")");
    OK(CLI(ALICE, "config", "show"), "email-cli configuration (" ALICE ")");
    home_end();
}

static void test_main_account_management(void) {
    home_begin("accounts");
    FAILS(CLI_IN("", "add-account"), "Account setup cancelled.");
    add_imap(ALICE);
    add_imap(BOB);
    OK(CLI("list-accounts"), BOB);
    OK(CLI("list-accounts", "--json"), "\"");
    FAILS(CLI("remove-account"), "requires an account email");
    FAILS(CLI("remove-account", "--batch", "nobody@example.org"),
          "Account 'nobody@example.org' not found.");
    ASSERT(CLI_IN("n\n", "remove-account", BOB) != 99, "declined removal ends");
    ASSERT(HAS(g_out, "Continue? [y/N]"), "the removal is asked");
    Config *c = config_load_account(BOB);
    ASSERT(c != NULL, "a declined removal keeps the account");
    config_free(c);
    ASSERT(CLI_IN("", "remove-account", BOB) != 99, "end of input declines");
    OK(CLI_IN("YES\n", "remove-account", BOB), "Account '" BOB "' removed.");
    ASSERT(HAS(g_out, "Local messages have been PRESERVED"), "the data is kept");
    c = config_load_account(BOB);
    ASSERT(c == NULL, "the account is gone");
    OK(CLI("-q", "remove-account", ALICE), "Account '" ALICE "' removed.");
    home_end();
}

static void test_main_wizard_creates_account(void) {
    home_begin("wizard");
    char input[512];
    int port = test_unused_port();
    snprintf(input, sizeof(input),
             "1\nimaps://127.0.0.1:%d\n\nnew@example.org\npw-123\nINBOX\n\n\n\n\n\n\n\n\n", port);
    int rc = CLI_IN(input, "add-account");
    if (rc != 0) printf("  stdout: %s\n  stderr: %s\n", g_out, g_err);
    ASSERT(rc == 0, "add-account succeeds");
    ASSERT(HAS(g_out, "Account 'new@example.org' added."), "the account is named");
    Config *c = config_load_account("new@example.org");
    ASSERT(c != NULL, "the account is stored");
    ASSERT(strcmp(c->pass, "pw-123") == 0, "with its password");
    config_free(c);
    home_end();

    home_begin("wizard-first");
    CLI_IN(input, "list");
    ASSERT(HAS(g_out, "Configuration saved."), "the first run saves the configuration");
    c = config_load_account("new@example.org");
    ASSERT(c != NULL, "the first run stores the account");
    config_free(c);
    home_end();
}

static void test_main_migrate_credentials(void) {
    home_begin("migrate");
    add_imap(ALICE);
    OK(CLI("migrate-credentials"), "Done. All account credentials are now obfuscated");
    ASSERT(app_settings_set_obfuscation(0) == 0, "obfuscation off");
    OK(CLI("migrate-credentials"), "stored as plaintext");
    char path[4600], text[4096];
    snprintf(path, sizeof(path), "%s/.config/email-cli/accounts/" ALICE "/config.ini",
             getenv("HOME"));
    slurp(path, text, sizeof(text));
    ASSERT(HAS(text, "secret-pw"), "the stored password is plain now");
    home_end();
}

/* ── Config ──────────────────────────────────────────────────────────── */

static void test_main_config_imap(void) {
    home_begin("config");
    add_imap(ALICE);
    OK(CLI("config", "show"), "Password: ****");
    ASSERT(HAS(g_out, "credential_obfuscation: true"), "the setting is shown");
    ASSERT(!HAS(g_out, "secret-pw"), "the password is not printed");
    OK(CLI("config"), "Usage: email-cli");
    EXPECT(CLI("config", "bogus"), 1, g_err, "Unknown config subcommand 'bogus'.");
    FAILS(CLI("config", "reauth"), "there is no authorization to renew");
    FAILS(CLI_IN("", "config", "password"), "the password was left unchanged");
    FAILS(CLI_IN("", "config", "imap"), "Cancelled");
    FAILS(CLI_IN("", "config", "smtp"), "Cancelled");
    ASSERT(CLI_IN("\n", "config", "password") != 99, "an empty password keeps the old one");
    ASSERT(CLI_IN("other-pw\n", "config", "password") == 1,
           "the check of the new password fails: no server");
    ASSERT(HAS(g_out, "Password saved."), "the new password is saved");
    Config *c = config_load_account(ALICE);
    ASSERT(c && strcmp(c->pass, "other-pw") == 0, "the new password is stored");
    config_free(c);
    OK(CLI_IN("\nsmtps://smtp.example.org\n\n\n\n\n", "config", "smtp"),
       "SMTP configuration saved.");
    OK(CLI_IN("\n\n\n\n\n\n\n\n", "config", "imap"), "IMAP configuration saved.");
    home_end();
}

static void test_main_config_gmail(void) {
    home_begin("gmail");
    add_gmail(GMAIL);
    OK(CLI("config", "show"), "Account type: Gmail (Gmail API over OAuth2)");
    ASSERT(HAS(g_out, "Authorization: stored (refresh token)"), "the token is only named");
    ASSERT(!HAS(g_out, "not-a-real-token"), "the token is not printed");
    FAILS(CLI("config", "imap"), "This is a Gmail account: it does not use IMAP");
    FAILS(CLI("config", "smtp"), "outgoing mail goes through the Gmail");
    FAILS(CLI("config", "reauth", "--bogus"), "Unknown option for 'config reauth': --bogus");
    FAILS(CLI_IN("", "config", "reauth", "--import-token"),
          "expected one refresh token on standard input");
    FAILS(CLI_IN("", "config", "reauth", "--paste"), "the account is unchanged");
    /* The program as a whole: its input is the environment (platform/endpoints.h,
     * EMAIL-347).  Taken back before the verdict: a failed ASSERT returns. */
    setenv("GMAIL_TEST_NO_CLIENT_ID", "1", 1);   /* the login ends at once, no browser */
    int pw_rc = CLI_IN("", "config", "password");
    unsetenv("GMAIL_TEST_NO_CLIENT_ID");
    ASSERT(pw_rc == 1, "password of a Gmail account re-authorizes");
    ASSERT(HAS(g_out, "it has no password here"), "and says why");
    Config *c = config_load_account(GMAIL);
    ASSERT(c && strcmp(c->gmail_refresh_token, "not-a-real-token") == 0,
           "the token is unchanged");
    config_free(c);
    home_end();
}

/* ── Reading ─────────────────────────────────────────────────────────── */

static void test_main_list_options(void) {
    home_begin("list");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    OK(CLI("list", "--all", "--batch"), "Cached greeting");
    OK(CLI("list", "--json", "--limit", "5", "--offset", "1"), "\"Cached greeting\"");
    OK(CLI("list", "--folder", "INBOX", "--from", "dave", "--since", "2026-01-01",
           "--before", "2027-01-01"), "Cached greeting");
    OK(CLI("list", "--all-accounts"), "=== " ALICE " ===");
    FAILS(CLI("list", "--folder"), "--folder requires a name.");
    FAILS(CLI("list", "--label"), "--label requires a name.");
    FAILS(CLI("list", "--limit"), "--limit requires a number.");
    FAILS(CLI("list", "--limit", "0"), "--limit must be a positive integer.");
    FAILS(CLI("list", "--offset"), "--offset requires a number.");
    FAILS(CLI("list", "--offset", "x"), "--offset must be a positive integer.");
    FAILS(CLI("list", "--from"), "--from requires a substring.");
    FAILS(CLI("list", "--since"), "--since requires a date");
    FAILS(CLI("list", "--before", "2026-1-1"), "--before must be a date in YYYY-MM-DD form");
    FAILS(CLI("list", "--since", "2026/01/01"), "--since must be a date");
    FAILS(CLI("list", "--bogus"), "Unknown option '--bogus' for 'list'.");
    FAILS(CLI("list", "--all-accounts", "--json"), "cannot be combined with --json");
    ASSERT(CLI("list", "--all-accounts", "--bogus") == 1, "a bad option stops all accounts");
    home_end();

    home_begin("list-none");
    FAILS(CLI("list", "--all-accounts"), "No accounts configured.");
    home_end();
}

static void test_main_read_commands(void) {
    home_begin("read");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    OK(CLI("show", "42", "--folder", "INBOX"), "Hello from the cache.");
    OK(CLI("show", "42", "--raw", "--folder", "INBOX"), "Message-ID: <cached-42@example.org>");
    OK(CLI("show", UID42, "--label", "INBOX", "--json", "--batch"), "Cached greeting");
    FAILS(CLI("show"), "'show' requires a UID argument.");
    FAILS(CLI("show", "x1"), "invalid UID 'x1'");
    FAILS(CLI("show", "0"), "invalid UID '0'");
    FAILS(CLI("show", "1", "2"), "Unknown option '2' for 'show'.");
    FAILS(CLI("show", "1", "--folder"), "--folder requires a name.");
    FAILS(CLI("show", "1", "--raw", "--json"), "--raw cannot be combined with --json.");
    ASSERT(CLI("list-folders", "--batch") != 99, "list-folders runs");
    ASSERT(CLI("list-folders", "--tree", "--json") != 99, "list-folders --tree runs");
    FAILS(CLI("list-folders", "--bogus"), "Unknown option '--bogus' for 'list-folders'.");
    FAILS(CLI("list-attachments"), "'list-attachments' requires a UID argument.");
    FAILS(CLI("list-attachments", "abc"), "invalid UID 'abc'");
    ASSERT(CLI("list-attachments", "--batch", "42") != 99, "list-attachments runs");
    FAILS(CLI("save-attachment", "42"), "requires a UID and a filename.");
    FAILS(CLI("save-attachment", "--batch", "zz", "a.txt"), "invalid UID 'zz'");
    ASSERT(CLI("save-attachment", "42", "a.txt", TP("main-att")) == 1,
           "a message without that attachment fails");
    ASSERT(CLI("list-labels") != 99, "list-labels ends");
    home_end();
}

/* ── Writing ─────────────────────────────────────────────────────────── */

static void test_main_uid_commands_arguments(void) {
    static const char *const cmds[] = {
        "mark-read", "mark-unread", "mark-starred", "remove-starred", "mark-junk",
        "mark-notjunk", "trash", "archive", "reply", "forward", "move",
    };
    home_begin("uidargs");
    add_imap(ALICE);
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        const char *c = cmds[i];
        ASSERT(CLI(c, "--batch") == 1, "no UID fails");
        ASSERT(HAS(g_err, "requires a UID"), "and says a UID is needed");
        if (strcmp(c, "move") == 0) {
            FAILS(CLI(c, "bad", "Archive"), "invalid UID 'bad'");
            FAILS(CLI(c, "1", "A", "extra"), "Unknown option 'extra'");
        } else if (strcmp(c, "forward") == 0) {
            FAILS(CLI(c, "bad", "--to", BOB), "invalid UID 'bad'");
            FAILS(CLI(c, "1", "extra"), "Unknown option 'extra'");
        } else {
            FAILS(CLI(c, "bad"), "invalid UID 'bad'");
            FAILS(CLI(c, "1", "extra"), "Unknown option 'extra'");
        }
    }
    FAILS(CLI("mark-read", "--folder"), "--folder requires a folder name.");
    FAILS(CLI("mark-starred", "--folder"), "--folder requires a folder name.");
    FAILS(CLI("trash", "--folder"), "--folder requires a folder name.");
    FAILS(CLI("move", "--folder"), "--folder requires a folder name.");
    FAILS(CLI("reply", "--folder"), "--folder requires a folder name.");
    FAILS(CLI("reply", "--body"), "--body requires text.");
    FAILS(CLI("forward", "--to"), "--to requires an address.");
    FAILS(CLI("forward", "--cc"), "--cc requires an address.");
    FAILS(CLI("forward", "--body"), "--body requires text.");
    FAILS(CLI("forward", "--folder"), "--folder requires a folder name.");
    FAILS(CLI("forward", "42"), "--to is required.");
    home_end();
}

static void test_main_changes_of_a_cached_mail(void) {
    home_begin("changes");
    add_imap(ALICE);
    add_cached_mail(ALICE);
    /* No server: every change ends by itself, with status 0 (queued) or 1. */
    static const char *const cmds[] = {
        "mark-read", "mark-unread", "mark-starred", "remove-starred", "mark-junk",
        "mark-notjunk", "archive", "trash",
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        int rc = CLI("-q", cmds[i], "42");
        ASSERT(rc == 0 || rc == 1, "the command ends with success or failure");
        ASSERT(rc == 0 || g_err[0], "a failure says why");
    }
    ASSERT(CLI("-q", "move", "42", "Elsewhere", "--folder", "INBOX") != 99, "move ends");
    ASSERT(CLI("-q", "reply", "42", "--all", "--body", "yes", "--folder", "INBOX") == 1,
           "a reply cannot be sent without a server");
    ASSERT(CLI("-q", "forward", "42", "--to", BOB, "--cc", BOB, "--body", "fyi") == 1,
           "a forward cannot be sent without a server");
    EXPECT(CLI_IN("n\n", "reply", "42"), 1, g_out, "Send the reply.");
    ASSERT(HAS(g_out, "Not done."), "a declined reply is not sent");
    EXPECT(CLI_IN("no\n", "forward", "42", "--to", BOB), 1, g_out, "Send the forwarded message.");
    ASSERT(HAS(g_out, "Not done."), "a declined forward is not sent");
    FAILS(CLI("add-label", "42"), "'add-label' requires a UID and a label.");
    FAILS(CLI("remove-label", "--batch"), "'remove-label' requires a UID and a label.");
    FAILS(CLI("add-label", "bad", "x"), "invalid UID 'bad'");
    ASSERT(CLI("add-label", "42", "Work") == 1, "labels need a Gmail account");
    ASSERT(CLI("remove-label", "42", "Work") == 1, "labels need a Gmail account");
    home_end();
}

static void test_main_folders_and_labels(void) {
    static const char *const cmds[] = {
        "create-label", "delete-label", "create-folder", "delete-folder",
    };
    home_begin("folders");
    add_imap(ALICE);
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        ASSERT(CLI(cmds[i], "--batch") == 1, "no name fails");
        ASSERT(HAS(g_err, "requires a"), "and says what is needed");
    }
    ASSERT(CLI("create-label", "--batch", "Work") == 1, "an IMAP account has no labels");
    ASSERT(CLI("delete-label", "Work") == 1, "an IMAP account has no labels");
    ASSERT(CLI("create-folder", "Work") == 1, "no server to create a folder on");
    ASSERT(CLI_IN("n\n", "delete-folder", "Work") != 99, "declined deletion ends");
    ASSERT(HAS(g_out, "Delete the folder 'Work' with every message in it."), "it is asked");
    ASSERT(CLI("-q", "delete-folder", "Work") == 1, "no server to delete the folder on");
    home_end();

    home_begin("labels-gmail");
    add_gmail(GMAIL);
    ASSERT(CLI_IN("n\n", "delete-label", "Label_1") != 99, "declined deletion ends");
    ASSERT(HAS(g_out, "Delete the label 'Label_1'."), "a Gmail label deletion is asked");
    home_end();
}

static void test_main_send(void) {
    home_begin("send");
    add_imap(ALICE);
    FAILS(CLI("send"), "--to, --subject, and --body are all required.");
    FAILS(CLI("send", "--to"), "--to requires an address.");
    FAILS(CLI("send", "--subject"), "--subject requires text.");
    FAILS(CLI("send", "--body"), "--body requires text.");
    FAILS(CLI("send", "--attach"), "--attach requires a file path.");
    FAILS(CLI("send", "--bogus"), "Unknown option '--bogus' for 'send'.");
    FAILS(CLI("send", "--attach", "1", "--attach", "2", "--attach", "3", "--attach", "4",
              "--attach", "5", "--attach", "6", "--attach", "7", "--attach", "8",
              "--attach", "9"), "maximum 8 attachments allowed.");
    EXPECT(CLI_IN("n\n", "send", "--batch", "--to", BOB, "--subject", "s", "--body", "b"),
           1, g_out, "Send the message to " BOB ".");
    ASSERT(!HAS(g_out, "Message sent."), "a declined message is not sent");
    FAILS(CLI("-q", "send", "--to", BOB, "--subject", "s", "--body", "b",
              "--attach", "/nonexistent/file"), "Failed to build message.");
    ASSERT(CLI("-q", "send", "--to", BOB, "--subject", "s", "--body", "b") == 1,
           "no SMTP server: the send fails");
    ASSERT(g_err[0] != '\0' && !HAS(g_out, "Message sent."), "and says so");
    home_end();
}

/* ── Rules ───────────────────────────────────────────────────────────── */

static void test_main_rules_lifecycle(void) {
    home_begin("rules");
    FAILS(CLI("rules", "add", "--name", "x", "--match-all"), "No accounts configured.");
    FAILS(CLI("rules", "remove", "--name", "x"), "No accounts configured.");
    FAILS(CLI("rules", "edit", "--name", "x", "--enable"), "No accounts configured.");
    FAILS(CLI("rules", "move", "--name", "x", "--to", "1"), "No accounts configured.");
    add_imap(ALICE);
    add_cached_mail(ALICE);

    OK(CLI("rules"), "No rules configured for " ALICE ".");
    OK(CLI("rules", "add", "--batch", "--name", "Dave", "--if-from", "*dave*",
           "--add-label", "Friends", "--remove-label", "INBOX", "--move-folder", "Pals",
           "--forward-to", BOB), "Rule added: \"Dave\"");
    OK(CLI("rules", "add", "--name", "Subj", "--if-subject", "*greet*", "--if-to", "*alice*",
           "--if-label", "*", "--add-label", "Hi"), "Rule added: \"Subj\"");
    OK(CLI("--account", ALICE, "rules", "add", "--name", "Expr", "--when", "from:*@x.org",
           "--add-label", "X"), "Rule added: \"Expr\"");
    FAILS(CLI("rules", "add", "--name", "Dave", "--match-all"),
          "A rule named \"Dave\" already exists.");

    OK(CLI("rules", "list"), "Rules for " ALICE " (3 rules):");
    ASSERT(HAS(g_out, "then-add-label    = Friends"), "the label to add");
    ASSERT(HAS(g_out, "then-remove-label = INBOX"), "the label to remove");
    ASSERT(HAS(g_out, "then-move-folder  = Pals"), "the folder");
    ASSERT(HAS(g_out, "then-forward-to   = " BOB), "the forward target");
    ASSERT(HAS(g_out, "matches      = 1 cached message(s)"), "the match count");
    OK(CLI("rules", "list", "--json"), "\"Dave\"");
    OK(CLI("rules", "list", "--columns", "name,when"), "Expr");
    OK(CLI("rules", "check"), "3 rule(s), no problem found.");
    OK(CLI("rules", "test", "42"), "Cached greeting");
    OK(CLI("--account", ALICE, "rules", "test", "<cached-42@example.org>"), "Dave");
    FAILS(CLI("rules", "test", "999"), "no cached message of " ALICE);
    FAILS(CLI("rules", "test"), "needs the message's key or Message-ID.");
    FAILS(CLI("rules", "test", "--bogus"), "Unknown option '--bogus' for 'rules test'.");

    OK(CLI("rules", "apply", "--dry-run", "--verbose", "--batch", "--account", ALICE), "Dave");
    ASSERT(CLI("rules", "apply") == 0, "apply succeeds");
    char *labels = local_hdr_load("INBOX", UID42);
    ASSERT(labels != NULL, "the message is still cached or was moved");
    free(labels);
    ASSERT(CLI("rules", "revert", "--account", ALICE) == 0, "revert of the apply succeeds");

    OK(CLI("rules", "copy", "--name", "Dave"), "Rule copied: \"Dave\" as \"");
    ASSERT(HAS(g_out, "(place 2)"), "the copy stands under the original");
    OK(CLI("rules", "copy", "--name", "Subj", "--new-name", "Subj2", "--action", "1"),
       "as \"Subj2\"");
    FAILS(CLI("rules", "copy", "--name", "Dave", "--new-name", ""), "--new-name must not be empty.");
    FAILS(CLI("rules", "copy", "--name", "Dave", "--new-name", "Subj"),
          "A rule named \"Subj\" already exists.");
    FAILS(CLI("rules", "copy", "--name", "None"), "No rule named \"None\"");
    FAILS(CLI("rules", "copy"), "--name is required for 'rules copy'.");
    FAILS(CLI("rules", "copy", "--bogus"), "Unknown option '--bogus' for 'rules copy'.");
    OK(CLI("rules", "move", "--batch", "--name", "Expr", "--to", "1"), "is now rule 1");
    OK(CLI("--account", ALICE, "rules", "move", "--name", "Expr", "--to", "3"), "is now rule 3");
    FAILS(CLI("rules", "move", "--name", "Expr", "--to", "99"), "past the last rule (there are 5).");
    FAILS(CLI("rules", "move", "--name", "Expr"), "are required for 'rules move'.");

    OK(CLI("rules", "edit", "--batch", "--name", "Dave", "--new-name", "David",
           "--if-from", "*david*", "--if-subject", "*s*", "--if-to", "*t*", "--if-label", "*l*",
           "--add-label", "A", "--remove-label", "B", "--move-folder", "C",
           "--forward-to", GMAIL, "--disable"), "Rule updated: \"David\"");
    MailRules *r = mail_rules_load(ALICE);
    int at = r ? mail_rules_find(r, "David", 1) : -1;
    ASSERT(at >= 0, "the renamed rule is stored");
    ASSERT(r->rules[at].disabled, "and off");
    ASSERT(r->rules[at].then_add_count == 1 && strcmp(r->rules[at].then_add_label[0], "A") == 0,
           "the labels are replaced");
    ASSERT(strcmp(r->rules[at].then_forward_to, GMAIL) == 0, "and the forward target");
    mail_rules_free(r);
    OK(CLI("rules", "list"), "David  [off]");
    OK(CLI("rules", "edit", "--name", "David", "--when", "from:*@y.org", "--forward-to", "",
           "--move-folder", "", "--enable"), "Rule updated: \"David\"");
    r = mail_rules_load(ALICE);
    at = r ? mail_rules_find(r, "David", 1) : -1;
    ASSERT(at >= 0 && !r->rules[at].disabled && !r->rules[at].then_forward_to &&
           !r->rules[at].then_move_folder, "empty values clear, --enable switches on");
    mail_rules_free(r);

    OK(CLI("history"), "rule");
    ASSERT(HAS(g_out, "ID    WHEN"), "the history has its header");
    OK(CLI("history", "--json", "--batch", "--account", ALICE), "\"op\"");
    OK(CLI("history", "--columns", "id,op,state", "--sort", "id"), "rule");
    OK(CLI("history", "rule Subj2", "--limit", "1"), "Subj2");
    OK(CLI("history", "no such object"), "No operations recorded.");
    OK(CLI("history", "no such object", "--columns", "id"), "No operations recorded.");
    ASSERT(CLI("history", "--columns", "bogus") == 1, "an unknown column is refused");

    OK(CLI("rules", "remove", "--batch", "--name", "David"), "Rule removed: \"David\"");
    OK(CLI("--account", ALICE, "rules", "remove", "--name", "Subj2", "--action", "1"),
       "Rule removed: \"Subj2\"");
    FAILS(CLI("rules", "remove", "--name", "David"), "No rule named \"David\" with action 1");
    r = mail_rules_load(ALICE);
    ASSERT(r && mail_rules_find(r, "David", 1) < 0, "the rule is gone from the file");
    mail_rules_free(r);
    home_end();
}

static void test_main_rules_refusals(void) {
    home_begin("refuse");
    add_imap(ALICE);
    FAILS(CLI("rules", "add"), "--name is required for 'rules add'.");
    FAILS(CLI("rules", "add", "--bogus"), "Unknown option '--bogus' for 'rules add'.");
    FAILS(CLI("rules", "add", "--name", "n"), "needs a condition");
    FAILS(CLI("rules", "add", "--name", "n", "--if-from", ""), "--if-from needs a non-empty pattern");
    FAILS(CLI("rules", "add", "--name", "n", "--when", "from:a", "--match-all"),
          "--when cannot be combined");
    FAILS(CLI("rules", "add", "--name", "n", "--when", "(("), "--when '(('");
    FAILS(CLI("rules", "add", "--name", "n", "--if-from", "a", "--match-all"),
          "--match-all cannot be combined");
    FAILS(CLI("rules", "remove"), "--name is required for 'rules remove'.");
    FAILS(CLI("rules", "remove", "--bogus"), "Unknown option '--bogus' for 'rules remove'.");
    FAILS(CLI("rules", "remove", "--name", "n"), "No rules found for " ALICE ".");
    FAILS(CLI("rules", "edit"), "--name is required for 'rules edit'.");
    FAILS(CLI("rules", "edit", "--bogus"), "Unknown option '--bogus' for 'rules edit'.");
    FAILS(CLI("rules", "edit", "--name", "n"), "nothing to change");
    FAILS(CLI("rules", "edit", "--name", "n", "--new-name", ""), "--new-name must not be empty.");
    FAILS(CLI("rules", "edit", "--name", "n", "--when", "from:a", "--if-from", "b"),
          "--when cannot be combined with --if-*.");
    FAILS(CLI("rules", "edit", "--name", "n", "--when", "(("), "--when '(('");
    FAILS(CLI("rules", "edit", "--name", "n", "--enable"), "No rules found for " ALICE ".");
    OK(CLI("rules", "add", "--name", "a", "--match-all"), "Rule added");
    OK(CLI("rules", "add", "--name", "b", "--match-all"), "Rule added");
    FAILS(CLI("rules", "edit", "--name", "n", "--enable"), "No rule named \"n\"");
    FAILS(CLI("rules", "edit", "--name", "a", "--new-name", "b"), "already exists.");
    FAILS(CLI("rules", "bogus"), "Unknown 'rules' subcommand 'bogus'.");

    OK(CLI("rules", "--help"), "rules list");
    OK(CLI("rules", "-h"), "rules list");
    OK(CLI("rules", "list", "-h"), "rules list");
    OK(CLI("rules", "apply", "-h"), "rules apply");
    OK(CLI("rules", "test", "-h"), "rules test");
    OK(CLI("rules", "revert", "-h"), "rules revert");
    OK(CLI("rules", "add", "-h"), "rules add");
    OK(CLI("rules", "edit", "-h"), "rules edit");
    OK(CLI("rules", "remove", "-h"), "rules remove");
    OK(CLI("rules", "copy", "-h"), "rules copy");
    OK(CLI("rules", "move", "-h"), "rules move");

    FAILS(CLI("--account", "no@example.org", "rules", "list"),
          "Account 'no@example.org' not found.");
    FAILS(CLI("--account", "no@example.org", "rules", "list", "--json"),
          "Account 'no@example.org' not found.");
    FAILS(CLI("--account", "no@example.org", "rules", "check"),
          "Account 'no@example.org' not found.");

    add_imap(BOB);
    FAILS(CLI("rules", "add", "--name", "n", "--match-all"), "Multiple accounts configured.");
    FAILS(CLI("rules", "remove", "--name", "a"), "Multiple accounts configured.");
    FAILS(CLI("rules", "edit", "--name", "a", "--enable"), "Multiple accounts configured.");
    FAILS(CLI("rules", "test", "1"), "Multiple accounts configured.");
    FAILS(CLI("rules", "copy", "--name", "a"), "Multiple accounts configured.");
    home_end();
}

static void test_main_rules_check_reports(void) {
    home_begin("check");
    add_imap(ALICE);
    char path[4600];
    snprintf(path, sizeof(path), "%s/.config/email-cli/accounts/" ALICE "/rules.ini",
             getenv("HOME"));
    FILE *f = fopen(path, "w");
    ASSERT(f != NULL, "rules.ini written");
    fputs("[rule \"broken\"]\nif-nonsense = x\n", f);
    fclose(f);
    EXPECT(CLI("--account", ALICE, "rules", "check"), 1, g_out, "if-nonsense");
    OK(CLI("rules", "list"), "ERROR        :");
    home_end();
}

/* ── History ─────────────────────────────────────────────────────────── */

static void test_main_history_and_revert(void) {
    home_begin("history");
    OK(CLI("history"), "No operations recorded.");
    FAILS(CLI("history", "--limit"), "--limit requires a positive number.");
    FAILS(CLI("history", "--limit", "0"), "--limit requires a positive number.");
    FAILS(CLI("history", "--bogus"), "Unknown option '--bogus' for 'history'.");
    FAILS(CLI("revert"), "'revert' requires a step number.");
    FAILS(CLI("revert", "x"), "'revert' requires a step number.");
    FAILS(CLI("revert", "--bogus"), "Unknown option '--bogus' for 'revert'.");
    FAILS(CLI("revert", "999", "--batch"), "no step 999 in the history.");

    add_imap(ALICE);
    OK(CLI("rules", "add", "--name", "keep", "--match-all"), "Rule added");
    OpHistory h = {0};
    ASSERT(op_history_load(NULL, "rule keep", &h) == 0 && h.count == 1, "one step for the rule");
    char id[32];
    snprintf(id, sizeof(id), "%lu", h.steps[0].id);
    op_history_free(&h);

    EXPECT(CLI_IN("n\n", "revert", id), 1, g_out, "Revert step ");
    MailRules *r = mail_rules_load(ALICE);
    ASSERT(r && r->count == 1, "a declined revert changes nothing");
    mail_rules_free(r);
    char want[64];
    snprintf(want, sizeof(want), "Step %s reverted.", id);
    OK(CLI_IN("y\n", "revert", "--account", ALICE, id), want);
    r = mail_rules_load(ALICE);
    ASSERT(!r || r->count == 0, "the added rule is taken back");
    mail_rules_free(r);
    OK(CLI("history"), "reverted by ");
    ASSERT(HAS(g_out, "revert of "), "the revert names its step");
    OK(CLI("history", "--columns", "state"), "reverted by ");
    ASSERT(HAS(g_out, "revert of "), "also in the table");
    FAILS(CLI("-q", "revert", id), "Refused: ");

    OpRecord rec = { ALICE, "send", "sent mail", "to", "", BOB, "", OPH_IRREVERSIBLE, 0 };
    ASSERT(op_history_record(&rec) > 0, "an irreversible step");
    OK(CLI("history"), "[not revertable]");
    OK(CLI("history", "--columns", "state"), "not revertable");
    home_end();
}

void test_main_cli(void) {
    RUN_TEST(test_main_version_and_general_help);
    RUN_TEST(test_main_help_pages);
    RUN_TEST(test_main_unknown_command_and_columns);
    RUN_TEST(test_main_account_resolution);
    RUN_TEST(test_main_account_management);
    RUN_TEST(test_main_wizard_creates_account);
    RUN_TEST(test_main_migrate_credentials);
    RUN_TEST(test_main_config_imap);
    RUN_TEST(test_main_config_gmail);
    RUN_TEST(test_main_list_options);
    RUN_TEST(test_main_read_commands);
    RUN_TEST(test_main_uid_commands_arguments);
    RUN_TEST(test_main_changes_of_a_cached_mail);
    RUN_TEST(test_main_folders_and_labels);
    RUN_TEST(test_main_send);
    RUN_TEST(test_main_rules_lifecycle);
    RUN_TEST(test_main_rules_refusals);
    RUN_TEST(test_main_rules_check_reports);
    RUN_TEST(test_main_history_and_revert);
}
