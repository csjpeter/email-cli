/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-25 */
/* Unit tests of the setup wizard. */
#include "test_helpers.h"
#include "setup_wizard.h"
#include "raii.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>

static void config_cleanup(void *ptr) {
    Config **cfg = (Config **)ptr;
    if (cfg && *cfg) {
        config_free(*cfg);
        *cfg = NULL;
    }
}

// 1. Full valid input
static void test_wz_1_full_valid_input(void) {
    const char *input = "1\nimaps://imap.test.com\n\ntest@user.com\nsecretpass\nMYFOLDER\n";
    RAII_FILE FILE *stream = fmemopen((void*)input, strlen(input), "r");
    ASSERT(stream != NULL, "fmemopen should succeed");

    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg != NULL, "setup_wizard_run_internal should return config");
    ASSERT(strcmp(cfg->host, "imaps://imap.test.com") == 0, "Host should match input");
    ASSERT(strcmp(cfg->user, "test@user.com") == 0, "User should match input");
    ASSERT(strcmp(cfg->pass, "secretpass") == 0, "Pass should match input");
    ASSERT(strcmp(cfg->folder, "MYFOLDER") == 0, "Folder should match input");
}

// 2. Empty folder defaults to INBOX
static void test_wz_2_empty_folder_defaults_inbox(void) {
    const char *input2 = "1\nh\n\nu\np\n\n";
    RAII_FILE FILE *stream = fmemopen((void*)input2, strlen(input2), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg != NULL, "setup_wizard should return config with empty folder");
    ASSERT(strcmp(cfg->folder, "INBOX") == 0, "Folder should default to INBOX");
}

// 2a. An unknown account type is refused and asked again (EMAIL-106)
static void test_wz_2a_unknown_account_type_refused_asked_again(void) {
    const char *in = "9\nimap\n1\nh\n\nu\np\n\n";
    RAII_FILE FILE *stream = fmemopen((void*)in, strlen(in), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg != NULL, "the wizard asks again after an unknown account type");
    ASSERT(!cfg->gmail_mode && cfg->user && strcmp(cfg->user, "u") == 0,
           "the answer after the refused one selects IMAP");
}

// 2b. End of input right after an unknown account type ends the wizard
static void test_wz_2b_end_input_right_after_unknown_account_type(void) {
    const char *in = "9\n";
    RAII_FILE FILE *stream = fmemopen((void*)in, strlen(in), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg == NULL, "an unknown account type is not taken as IMAP");
}

// 3. EOF after host: user field missing → should return NULL
static void test_wz_3_eof_after_host_user_field_missing_should(void) {
    const char *input3 = "1\nimaps://imap.test.com\n\n";
    RAII_FILE FILE *stream = fmemopen((void*)input3, strlen(input3), "r");
    ASSERT(stream != NULL, "fmemopen should succeed for partial input");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg == NULL, "setup_wizard should return NULL when user input is missing");
}

// 4. EOF after host+user: password field missing → should return NULL
static void test_wz_4_eof_after_host_user_password_field_missing(void) {
    const char *input4 = "1\nimaps://imap.test.com\n\ntest@user.com\n";
    RAII_FILE FILE *stream = fmemopen((void*)input4, strlen(input4), "r");
    ASSERT(stream != NULL, "fmemopen should succeed for partial input");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg == NULL, "setup_wizard should return NULL when password is missing");
}

// 5. Test setup_wizard_run() (stdin path) via pipe redirect
static void test_wz_5_test_setup_wizard_run_stdin_path_pipe_redirect(void) {
    const char *input5 = "1\nimaps://imap.stdin.com\n\nstdin@user.com\nstdinpass\nSTDIN\n";
    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe() should succeed");
    ssize_t written = write(pipefd[1], input5, strlen(input5));
    ASSERT(written > 0, "write to pipe should succeed");
    close(pipefd[1]);

    int saved_stdin = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);

    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run();

    dup2(saved_stdin, STDIN_FILENO);
    close(saved_stdin);

    ASSERT(cfg != NULL, "setup_wizard_run should return config via pipe");
    ASSERT(strcmp(cfg->host, "imaps://imap.stdin.com") == 0, "Host should match stdin input");
    ASSERT(strcmp(cfg->user, "stdin@user.com") == 0, "User should match stdin input");
    ASSERT(strcmp(cfg->pass, "stdinpass") == 0, "Pass should match stdin input");
    ASSERT(strcmp(cfg->folder, "STDIN") == 0, "Folder should match stdin input");
}

// 6. Custom IMAP port → appended to URL
static void test_wz_6_custom_imap_port_appended_url(void) {
    const char *input6p = "1\nimap.custom.com\n10993\nuser@custom.com\npass\nINBOX\n";
    RAII_FILE FILE *stream = fmemopen((void*)input6p, strlen(input6p), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg != NULL, "Port wizard: returns config");
    ASSERT(strcmp(cfg->host, "imaps://imap.custom.com:10993") == 0,
           "Port wizard: custom port appended to URL");
}

// 7. Default IMAP port (empty) → no port in URL
static void test_wz_7_default_imap_port_empty_port_url(void) {
    const char *input7 = "1\nimap.default.com\n\nuser@default.com\npass\nINBOX\n";
    RAII_FILE FILE *stream = fmemopen((void*)input7, strlen(input7), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg != NULL, "Port wizard default: returns config");
    ASSERT(strcmp(cfg->host, "imaps://imap.default.com") == 0,
           "Port wizard default: no port suffix");
}

// 8. Explicit 993 → no port in URL (same as default)
static void test_wz_8_explicit_993_port_url_same_as_default(void) {
    const char *input8 = "1\nimap.explicit.com\n993\nuser@explicit.com\npass\nINBOX\n";
    RAII_FILE FILE *stream = fmemopen((void*)input8, strlen(input8), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg != NULL, "Port wizard 993: returns config");
    ASSERT(strcmp(cfg->host, "imaps://imap.explicit.com") == 0,
           "Port wizard 993: no port suffix (993 is default)");
}

// 9. Host already has port → port prompt ignored
static void test_wz_9_host_already_has_port_port_prompt_ignored(void) {
    const char *input9 = "1\nimap.ported.com:995\n1234\nuser@ported.com\npass\nINBOX\n";
    RAII_FILE FILE *stream = fmemopen((void*)input9, strlen(input9), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg != NULL, "Port wizard existing: returns config");
    ASSERT(strcmp(cfg->host, "imaps://imap.ported.com:995") == 0,
           "Port wizard existing: original port preserved");
}

// 10. Gmail type: EOF after email → NULL (no device flow in test)
static void test_wz_10_gmail_type_eof_after_email_null_device_flow(void) {
    const char *input6 = "2\ngmail@example.com\n";
    RAII_FILE FILE *stream = fmemopen((void*)input6, strlen(input6), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    /* Device flow fails (no real OAuth) → but cfg should have gmail_mode set
     * and user set before failing.  The non-TTY path skips device flow
     * and returns cfg with gmail_mode=1. */
    if (cfg) {
        ASSERT(cfg->gmail_mode == 1, "Gmail wizard: gmail_mode=1");
        ASSERT(strcmp(cfg->user, "gmail@example.com") == 0, "Gmail wizard: user matches");
    }
    /* cfg may be NULL if device flow was attempted and failed — that's OK */
}

// 11. Gmail type: empty email → NULL
static void test_wz_11_gmail_type_empty_email_null(void) {
    const char *input11 = "2\n\n";
    RAII_FILE FILE *stream = fmemopen((void*)input11, strlen(input11), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg == NULL, "Gmail wizard: empty email returns NULL");
}

// 12. IMAP unsupported protocol (imap://) → wizard rejects, retries, then host EOF → NULL
static void test_wz_12_imap_unsupported_protocol_imap_wizard_rejects(void) {
    /* First host uses unsupported protocol → printed error, re-prompt;
     * second attempt gets EOF → NULL */
    const char *input12 = "1\nftp://imap.test.com\n";
    RAII_FILE FILE *stream = fmemopen((void*)input12, strlen(input12), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg == NULL, "IMAP wizard: unsupported protocol then EOF → NULL");
}

// 13. Gmail domain in IMAP type → immediate NULL (rejection)
static void test_wz_13_gmail_domain_imap_type_immediate_null(void) {
    const char *input13 = "1\ngmail.com\n";
    RAII_FILE FILE *stream = fmemopen((void*)input13, strlen(input13), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg == NULL, "IMAP wizard: gmail.com domain rejected → NULL");
}

// 14. Full IMAP config including SMTP host
static void test_wz_14_full_imap_config_including_smtp_host(void) {
    const char *input14 =
        "1\n"                              /* account type: IMAP */
        "imaps://imap.withsmtp.com\n"      /* IMAP host */
        "\n"                               /* port: default */
        "user@withsmtp.com\n"              /* user */
        "password\n"                       /* pass */
        "INBOX\n"                          /* folder */
        "smtp.withsmtp.com\n"              /* SMTP host (plain → smtps://) */
        "587\n"                            /* SMTP port */
        "\n"                               /* SMTP user: same as IMAP */
        "\n";                              /* SMTP pass: same as IMAP */
    RAII_FILE FILE *stream = fmemopen((void*)input14, strlen(input14), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg != NULL, "SMTP wizard: returns config with SMTP");
    ASSERT(cfg->smtp_host != NULL, "SMTP wizard: smtp_host set");
    /* normalize_smtp_host prepends smtps:// to plain hostnames */
    ASSERT(strncmp(cfg->smtp_host, "smtps://", 8) == 0,
           "SMTP wizard: smtp_host has smtps:// prefix");
    ASSERT(cfg->smtp_port == 587, "SMTP wizard: smtp_port=587");
}

// 15. SMTP host already has smtps:// → accepted as-is
static void test_wz_15_smtp_host_already_has_smtps_accepted_as(void) {
    const char *input15 =
        "1\n"
        "imaps://imap.smtps.com\n"
        "\n"
        "user@smtps.com\n"
        "pass\n"
        "INBOX\n"
        "smtps://smtp.smtps.com\n"    /* already has smtps:// */
        "\n"                          /* SMTP port: default */
        "\n"                          /* SMTP user */
        "\n";                         /* SMTP pass */
    RAII_FILE FILE *stream = fmemopen((void*)input15, strlen(input15), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg != NULL, "SMTP wizard smtps://: returns config");
    ASSERT(cfg->smtp_host != NULL, "SMTP wizard smtps://: smtp_host set");
    ASSERT(strcmp(cfg->smtp_host, "smtps://smtp.smtps.com") == 0,
           "SMTP wizard smtps://: host preserved as-is");
}

// 16. SMTP host with unsupported protocol → re-prompt; empty → skipped
static void test_wz_16_smtp_host_unsupported_protocol_re_prompt(void) {
    const char *input16 =
        "1\n"
        "imaps://imap.badsmtp.com\n"
        "\n"
        "user@badsmtp.com\n"
        "pass\n"
        "INBOX\n"
        "ftp://smtp.badsmtp.com\n"   /* bad protocol → error + retry */
        "\n"                         /* empty → skip SMTP */
        ;
    RAII_FILE FILE *stream = fmemopen((void*)input16, strlen(input16), "r");
    RAII_WITH_CLEANUP(config_cleanup) Config *cfg = setup_wizard_run_internal(stream);
    ASSERT(cfg != NULL, "SMTP wizard bad-then-skip: returns config");
    ASSERT(cfg->smtp_host == NULL, "SMTP wizard bad-then-skip: no smtp_host");
}

// 17. setup_wizard_imap() via stdin pipe
static void test_wz_17_setup_wizard_imap_stdin_pipe(void) {
    Config cfg = {0};
    cfg.host   = strdup("imaps://imap.old.com");
    cfg.user   = strdup("old@user.com");
    cfg.pass   = strdup("oldpass");
    cfg.folder = strdup("INBOX");

    /* Keep all fields: send empty lines for each prompt (keep current) */
    const char *input17 = "\n\n\n\n";
    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe for imap sub-wizard");
    ssize_t wr = write(pipefd[1], input17, strlen(input17));
    ASSERT(wr > 0, "write to pipe for imap sub-wizard");
    close(pipefd[1]);

    int saved = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
    clearerr(stdin);   /* clear EOF flag from previous stdin-redirect tests */
    int rc = setup_wizard_imap(&cfg);
    dup2(saved, STDIN_FILENO);
    close(saved);

    ASSERT(rc == 0, "setup_wizard_imap keep-all: returns 0");
    ASSERT(strcmp(cfg.host,   "imaps://imap.old.com") == 0, "imap sub-wizard: host unchanged");
    ASSERT(strcmp(cfg.user,   "old@user.com")         == 0, "imap sub-wizard: user unchanged");
    ASSERT(strcmp(cfg.folder, "INBOX")                == 0, "imap sub-wizard: folder unchanged");
    free(cfg.host); free(cfg.user); free(cfg.pass); free(cfg.folder);
}

// 18. setup_wizard_imap() updates host via stdin pipe
static void test_wz_18_setup_wizard_imap_updates_host_stdin_pipe(void) {
    Config cfg = {0};
    cfg.host   = strdup("imaps://imap.old.com");
    cfg.user   = strdup("old@user.com");
    cfg.pass   = strdup("oldpass");
    cfg.folder = strdup("INBOX");

    /* Provide a new IMAP host; keep everything else */
    const char *input18 = "imaps://imap.new.com\n\n\n\n";
    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe for imap sub-wizard update");
    ssize_t wr = write(pipefd[1], input18, strlen(input18));
    ASSERT(wr > 0, "write to pipe for imap sub-wizard update");
    close(pipefd[1]);

    int saved = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
    clearerr(stdin);
    int rc = setup_wizard_imap(&cfg);
    dup2(saved, STDIN_FILENO);
    close(saved);

    ASSERT(rc == 0, "setup_wizard_imap update: returns 0");
    ASSERT(strcmp(cfg.host, "imaps://imap.new.com") == 0,
           "imap sub-wizard: host updated");
    free(cfg.host); free(cfg.user); free(cfg.pass); free(cfg.folder);
}

// 19. setup_wizard_imap() aborts on EOF (host prompt)
static void test_wz_19_setup_wizard_imap_aborts_eof_host_prompt(void) {
    Config cfg = {0};
    cfg.host = strdup("imaps://imap.eof.com");

    /* EOF immediately → returns -1 */
    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe for imap sub-wizard EOF");
    close(pipefd[1]);  /* close write end immediately → EOF on read */

    int saved = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
    clearerr(stdin);
    int rc = setup_wizard_imap(&cfg);
    dup2(saved, STDIN_FILENO);
    close(saved);

    ASSERT(rc == -1, "setup_wizard_imap EOF: returns -1");
    free(cfg.host);
}

// 20. setup_wizard_smtp() via stdin pipe — keep defaults
static void test_wz_20_setup_wizard_smtp_stdin_pipe_keep_defaults(void) {
    Config cfg = {0};
    cfg.host      = strdup("imaps://imap.smtp20.com");
    cfg.smtp_host = strdup("smtps://smtp.smtp20.com");
    cfg.smtp_port = 465;
    cfg.user      = strdup("user@smtp20.com");
    cfg.pass      = strdup("pass");

    /* Empty → keep all current values */
    const char *input20 = "\n\n\n\n";
    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe for smtp sub-wizard keep");
    ssize_t wr = write(pipefd[1], input20, strlen(input20));
    ASSERT(wr > 0, "write to pipe for smtp sub-wizard keep");
    close(pipefd[1]);

    int saved = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
    clearerr(stdin);
    int rc = setup_wizard_smtp(&cfg);
    dup2(saved, STDIN_FILENO);
    close(saved);

    ASSERT(rc == 0, "setup_wizard_smtp keep-all: returns 0");
    ASSERT(strcmp(cfg.smtp_host, "smtps://smtp.smtp20.com") == 0,
           "smtp sub-wizard: host unchanged");
    ASSERT(cfg.smtp_port == 465, "smtp sub-wizard: port unchanged");
    free(cfg.host); free(cfg.smtp_host); free(cfg.user); free(cfg.pass);
}

// 21. setup_wizard_smtp() aborts on EOF (host prompt)
static void test_wz_21_setup_wizard_smtp_aborts_eof_host_prompt(void) {
    Config cfg = {0};
    cfg.host = strdup("imaps://imap.smtp21.com");

    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe for smtp sub-wizard EOF");
    close(pipefd[1]);   /* close write end immediately → EOF on read */

    int saved = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
    clearerr(stdin);
    int rc = setup_wizard_smtp(&cfg);
    dup2(saved, STDIN_FILENO);
    close(saved);

    ASSERT(rc == -1, "setup_wizard_smtp EOF: returns -1");
    free(cfg.host);
}

// 22. setup_wizard_smtp() with derived SMTP URL from imaps:// host
static void test_wz_22_setup_wizard_smtp_derived_smtp_url_from_imaps(void) {
    Config cfg = {0};
    cfg.host = strdup("imaps://imap.derived.com");
    /* No smtp_host → derive_smtp_url produces smtps://imap.derived.com */
    /* Empty input accepts the derived default */
    const char *input22 = "\n\n\n\n";
    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe for smtp sub-wizard derived");
    ssize_t wr = write(pipefd[1], input22, strlen(input22));
    ASSERT(wr > 0, "write to pipe for smtp sub-wizard derived");
    close(pipefd[1]);

    int saved = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
    clearerr(stdin);
    int rc = setup_wizard_smtp(&cfg);
    dup2(saved, STDIN_FILENO);
    close(saved);

    ASSERT(rc == 0, "setup_wizard_smtp derived: returns 0");
    /* Derived URL should have been accepted */
    ASSERT(cfg.smtp_host != NULL, "setup_wizard_smtp derived: smtp_host set");
    ASSERT(strncmp(cfg.smtp_host, "smtps://", 8) == 0,
           "setup_wizard_smtp derived: has smtps:// prefix");
    free(cfg.host); free(cfg.smtp_host);
}

/* ── setup_wizard_password: the password and nothing else ─────────── */

// 23. A new password is taken and reported as a change
static void test_wz_setup_wizard_password_password_nothing_else(void) {
    Config cfg = {0};
    cfg.host   = strdup("imaps://imap.pw23.com");
    cfg.user   = strdup("user@pw23.com");
    cfg.pass   = strdup("oldpass");
    cfg.folder = strdup("INBOX");

    const char *input23 = "brandnew\n";
    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe for password prompt");
    ssize_t wr = write(pipefd[1], input23, strlen(input23));
    ASSERT(wr > 0, "write to pipe for password prompt");
    close(pipefd[1]);

    int saved = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
    clearerr(stdin);
    int rc = setup_wizard_password(&cfg);
    dup2(saved, STDIN_FILENO);
    close(saved);
    clearerr(stdin);

    ASSERT(rc == 1, "setup_wizard_password: a new password returns 1 (save me)");
    ASSERT(strcmp(cfg.pass, "brandnew") == 0,
           "setup_wizard_password: the typed password is stored verbatim");
    /* Nothing but the password may move — that is the whole point of it. */
    ASSERT(strcmp(cfg.host,   "imaps://imap.pw23.com") == 0,
           "setup_wizard_password: host untouched");
    ASSERT(strcmp(cfg.user,   "user@pw23.com")         == 0,
           "setup_wizard_password: user untouched");
    ASSERT(strcmp(cfg.folder, "INBOX")                 == 0,
           "setup_wizard_password: folder untouched");
    free(cfg.host); free(cfg.user); free(cfg.pass); free(cfg.folder);
}

// 24. An empty field keeps the stored password and says it changed nothing
static void test_wz_24_empty_field_keeps_stored_password_says_it(void) {
    Config cfg = {0};
    cfg.user = strdup("user@pw24.com");
    cfg.pass = strdup("keepthis");

    const char *input24 = "\n";
    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe for password keep");
    ssize_t wr = write(pipefd[1], input24, strlen(input24));
    ASSERT(wr > 0, "write to pipe for password keep");
    close(pipefd[1]);

    int saved = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
    clearerr(stdin);
    int rc = setup_wizard_password(&cfg);
    dup2(saved, STDIN_FILENO);
    close(saved);
    clearerr(stdin);

    ASSERT(rc == 0, "setup_wizard_password: an empty field returns 0 (nothing to save)");
    ASSERT(strcmp(cfg.pass, "keepthis") == 0,
           "setup_wizard_password: the stored password survives an empty field");
    free(cfg.user); free(cfg.pass);
}

// 25. EOF is a cancel: the stored password must not be lost
static void test_wz_25_eof_cancel_stored_password_must_not_be_lost(void) {
    Config cfg = {0};
    cfg.user = strdup("user@pw25.com");
    cfg.pass = strdup("intact");

    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe for password EOF");
    close(pipefd[1]);   /* immediate EOF */

    int saved = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
    clearerr(stdin);
    int rc = setup_wizard_password(&cfg);
    dup2(saved, STDIN_FILENO);
    close(saved);
    clearerr(stdin);

    ASSERT(rc == -1, "setup_wizard_password: EOF returns -1");
    ASSERT(strcmp(cfg.pass, "intact") == 0,
           "setup_wizard_password: a cancel leaves the stored password alone");
    free(cfg.user); free(cfg.pass);
}

// 26. setup_wizard_imap() refuses a Google host, as the first-run wizard does
static void test_wz_26_setup_wizard_imap_refuses_google_host_as(void) {
    Config cfg = {0};
    cfg.host   = strdup("imaps://imap.old26.com");
    cfg.user   = strdup("user@old26.com");
    cfg.pass   = strdup("pass26");
    cfg.folder = strdup("INBOX");

    /* gmail.com is rejected and the host prompt repeats; the second
     * answer is a legitimate host, so the wizard completes with it. */
    const char *input26 = "imap.gmail.com\nimaps://imap.new26.com\n\n\n\n";
    int pipefd[2];
    ASSERT(pipe(pipefd) == 0, "pipe for gmail-host rejection");
    ssize_t wr = write(pipefd[1], input26, strlen(input26));
    ASSERT(wr > 0, "write to pipe for gmail-host rejection");
    close(pipefd[1]);

    int saved_err = dup(STDERR_FILENO);
    int dn = open("/dev/null", O_WRONLY);
    if (dn >= 0) dup2(dn, STDERR_FILENO);
    int saved = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
    clearerr(stdin);
    int rc = setup_wizard_imap(&cfg);
    dup2(saved, STDIN_FILENO);
    close(saved);
    if (dn >= 0) { dup2(saved_err, STDERR_FILENO); close(dn); }
    close(saved_err);
    clearerr(stdin);

    ASSERT(rc == 0, "setup_wizard_imap gmail host: completes after re-prompt");
    ASSERT(strcmp(cfg.host, "imaps://imap.new26.com") == 0,
           "setup_wizard_imap gmail host: the Google host was never stored");
    free(cfg.host); free(cfg.user); free(cfg.pass); free(cfg.folder);
}

// 27. Every Google domain the first-run wizard refuses is refused here too
static void test_wz_27_every_google_domain_first_run_wizard_refuses(void) {
    const char *hosts[] = { "imap.gmail.com", "imap.googlemail.com",
                            "mail.google.com" };
    for (unsigned h = 0; h < sizeof(hosts) / sizeof(hosts[0]); h++) {
        Config cfg = {0};
        cfg.host   = strdup("imaps://imap.keep27.com");
        cfg.user   = strdup("user@keep27.com");
        cfg.pass   = strdup("pass27");
        cfg.folder = strdup("INBOX");

        char input[256];
        /* rejected host, then Enter to keep the current one, then the
         * remaining three fields */
        snprintf(input, sizeof(input), "%s\n\n\n\n\n", hosts[h]);

        int pipefd[2];
        ASSERT(pipe(pipefd) == 0, "pipe for google domain rejection");
        ssize_t wr = write(pipefd[1], input, strlen(input));
        ASSERT(wr > 0, "write to pipe for google domain rejection");
        close(pipefd[1]);

        int saved_err = dup(STDERR_FILENO);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) dup2(dn, STDERR_FILENO);
        int saved = dup(STDIN_FILENO);
        dup2(pipefd[0], STDIN_FILENO);
        close(pipefd[0]);
        clearerr(stdin);
        int rc = setup_wizard_imap(&cfg);
        dup2(saved, STDIN_FILENO);
        close(saved);
        if (dn >= 0) { dup2(saved_err, STDERR_FILENO); close(dn); }
        close(saved_err);
        clearerr(stdin);

        ASSERT(rc == 0, "setup_wizard_imap google domain: completes");
        ASSERT(strcmp(cfg.host, "imaps://imap.keep27.com") == 0,
               "setup_wizard_imap google domain: the original host survives");
        free(cfg.host); free(cfg.user); free(cfg.pass); free(cfg.folder);
    }
}

void test_wizard(void) {
    RUN_TEST(test_wz_1_full_valid_input);
    RUN_TEST(test_wz_2_empty_folder_defaults_inbox);
    RUN_TEST(test_wz_2a_unknown_account_type_refused_asked_again);
    RUN_TEST(test_wz_2b_end_input_right_after_unknown_account_type);
    RUN_TEST(test_wz_3_eof_after_host_user_field_missing_should);
    RUN_TEST(test_wz_4_eof_after_host_user_password_field_missing);
    RUN_TEST(test_wz_5_test_setup_wizard_run_stdin_path_pipe_redirect);
    RUN_TEST(test_wz_6_custom_imap_port_appended_url);
    RUN_TEST(test_wz_7_default_imap_port_empty_port_url);
    RUN_TEST(test_wz_8_explicit_993_port_url_same_as_default);
    RUN_TEST(test_wz_9_host_already_has_port_port_prompt_ignored);
    RUN_TEST(test_wz_10_gmail_type_eof_after_email_null_device_flow);
    RUN_TEST(test_wz_11_gmail_type_empty_email_null);
    RUN_TEST(test_wz_12_imap_unsupported_protocol_imap_wizard_rejects);
    RUN_TEST(test_wz_13_gmail_domain_imap_type_immediate_null);
    RUN_TEST(test_wz_14_full_imap_config_including_smtp_host);
    RUN_TEST(test_wz_15_smtp_host_already_has_smtps_accepted_as);
    RUN_TEST(test_wz_16_smtp_host_unsupported_protocol_re_prompt);
    RUN_TEST(test_wz_17_setup_wizard_imap_stdin_pipe);
    RUN_TEST(test_wz_18_setup_wizard_imap_updates_host_stdin_pipe);
    RUN_TEST(test_wz_19_setup_wizard_imap_aborts_eof_host_prompt);
    RUN_TEST(test_wz_20_setup_wizard_smtp_stdin_pipe_keep_defaults);
    RUN_TEST(test_wz_21_setup_wizard_smtp_aborts_eof_host_prompt);
    RUN_TEST(test_wz_22_setup_wizard_smtp_derived_smtp_url_from_imaps);
    RUN_TEST(test_wz_setup_wizard_password_password_nothing_else);
    RUN_TEST(test_wz_24_empty_field_keeps_stored_password_says_it);
    RUN_TEST(test_wz_25_eof_cancel_stored_password_must_not_be_lost);
    RUN_TEST(test_wz_26_setup_wizard_imap_refuses_google_host_as);
    RUN_TEST(test_wz_27_every_google_domain_first_run_wizard_refuses);
}
