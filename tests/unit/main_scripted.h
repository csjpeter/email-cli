/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-26 */
/* The tests of add-account and config password with --password-stdin (EMAIL-382). */
/**
 * @file main_scripted.h
 * @brief Included by test_main_cli.c after run_cli(): mock IMAP and SMTP servers over TLS
 *        that accept one password and refuse every other, and the tests that run
 *        email-cli against them.  The mock certificate is trusted through SSL_CERT_FILE.
 */
#ifndef MAIN_SCRIPTED_H
#define MAIN_SCRIPTED_H

#include <arpa/inet.h>
#include <netinet/in.h>
#include <openssl/ssl.h>
#include <sys/socket.h>
#include <sys/time.h>

#define SC_GOOD "good-pw"
#define SC_BAD  "bad-pw"
/* AUTH PLAIN data of "\0alice@example.org\0good-pw" */
#define SC_AUTH_GOOD "AGFsaWNlQGV4YW1wbGUub3JnAGdvb2QtcHc="

static int sc_listener(int *port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    struct sockaddr_in a = {0};
    if (fd < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(fd, 4) < 0) { close(fd); return -1; }
    socklen_t len = sizeof(a);
    getsockname(fd, (struct sockaddr *)&a, &len);
    *port = ntohs(a.sin_port);
    return fd;
}

static int sc_line(SSL *ssl, char *buf, int len) {
    int n = 0;
    char ch;
    while (n < len - 1) {
        if (SSL_read(ssl, &ch, 1) <= 0) return -1;
        if (ch == '\r') continue;
        if (ch == '\n') break;
        buf[n++] = ch;
    }
    buf[n] = '\0';
    return n;
}

static void sc_say(SSL *ssl, const char *s) { SSL_write(ssl, s, (int)strlen(s)); }

/* One IMAP session: LOGIN is accepted only with SC_GOOD. */
static void sc_imap_session(SSL *ssl) {
    char buf[1024], resp[512], tag[32];
    sc_say(ssl, "* OK mock ready\r\n");
    while (sc_line(ssl, buf, sizeof(buf)) >= 0) {
        snprintf(tag, sizeof(tag), "*");
        sscanf(buf, "%31s", tag);
        if (strstr(buf, "LOGIN"))
            snprintf(resp, sizeof(resp), strstr(buf, SC_GOOD)
                     ? "%s OK [CAPABILITY IMAP4rev1] ok\r\n"
                     : "%s NO [AUTHENTICATIONFAILED] mock: invalid credentials\r\n", tag);
        else if (strstr(buf, "LOGOUT")) {
            snprintf(resp, sizeof(resp), "* BYE\r\n%s OK done\r\n", tag);
            sc_say(ssl, resp);
            return;
        } else
            snprintf(resp, sizeof(resp), "%s OK\r\n", tag);
        sc_say(ssl, resp);
    }
}

/* One SMTP session: AUTH PLAIN is accepted only with SC_AUTH_GOOD. */
static void sc_smtp_session(SSL *ssl) {
    char buf[1024];
    sc_say(ssl, "220 mock ready\r\n");
    while (sc_line(ssl, buf, sizeof(buf)) >= 0) {
        if (!strncasecmp(buf, "EHLO", 4)) sc_say(ssl, "250-mock\r\n250 AUTH PLAIN\r\n");
        else if (!strncasecmp(buf, "AUTH PLAIN", 10))
            sc_say(ssl, strstr(buf, SC_AUTH_GOOD) ? "235 ok\r\n"
                                                   : "535 5.7.8 mock: authentication credentials invalid\r\n");
        else if (!strncasecmp(buf, "QUIT", 4)) { sc_say(ssl, "221 bye\r\n"); return; }
        else sc_say(ssl, "250 ok\r\n");
    }
}

/* Fork a TLS server of @p smtp kind serving up to three connections; the port. */
static pid_t sc_start(int smtp, int *port) {
    int lfd = sc_listener(port);
    if (lfd < 0) return -1;
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx || SSL_CTX_use_certificate_file(ctx, TEST_CERT_PATH, SSL_FILETYPE_PEM) <= 0 ||
        SSL_CTX_use_PrivateKey_file(ctx, TEST_KEY_PATH, SSL_FILETYPE_PEM) <= 0) {
        close(lfd);
        return -1;
    }
    pid_t pid = fork();
    if (pid == 0) {
        for (int i = 0; i < 3; i++) {
            int cfd = accept(lfd, NULL, NULL);
            if (cfd < 0) break;
            struct timeval tv = {.tv_sec = g_test_alarm_s, .tv_usec = 0};
            setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            SSL *ssl = SSL_new(ctx);
            SSL_set_fd(ssl, cfd);
            if (SSL_accept(ssl) > 0) {
                if (smtp) sc_smtp_session(ssl);
                else sc_imap_session(ssl);
            }
            SSL_free(ssl);
            close(cfd);
        }
        _exit(0);
    }
    close(lfd);
    SSL_CTX_free(ctx);
    return pid;
}

static void sc_stop(pid_t pid) {
    int st;
    if (pid > 0) { kill(pid, SIGKILL); waitpid(pid, &st, 0); }
}

typedef struct { pid_t imap, smtp; int imap_port, smtp_port; } ScServers;

static int sc_servers(ScServers *s) {
    s->imap = sc_start(0, &s->imap_port);
    s->smtp = sc_start(1, &s->smtp_port);
    setenv("SSL_CERT_FILE", TEST_CERT_PATH, 1);   /* the mock certificate is the trusted one */
    return s->imap > 0 && s->smtp > 0 ? 0 : -1;
}

static void sc_stop_all(const ScServers *s) {
    sc_stop(s->imap);
    sc_stop(s->smtp);
    unsetenv("SSL_CERT_FILE");
}

/* add-account with the options for the servers @p s, the password @p pw on stdin. */
static int sc_add(const ScServers *s, const char *pw, const char *extra) {
    char host[64], smtp[64], input[128];
    snprintf(host, sizeof(host), "localhost:%d", s->imap_port);
    snprintf(smtp, sizeof(smtp), "localhost:%d", s->smtp_port);
    snprintf(input, sizeof(input), "%s", pw);
    return run_cli(input, "add-account", "--type", "imap", "--email", ALICE, "--imap-host", host,
                   "--smtp-host", smtp, "--password-stdin", extra, (const char *)NULL);
}

static void sc_save(const ScServers *s, const char *pw) {
    char host[64], smtp[64];
    snprintf(host, sizeof(host), "imaps://localhost:%d", s->imap_port);
    snprintf(smtp, sizeof(smtp), "smtps://localhost");
    Config c = {0};
    c.host = host; c.user = (char *)ALICE; c.pass = (char *)pw; c.folder = (char *)"INBOX";
    c.smtp_host = smtp; c.smtp_port = s->smtp_port;
    RAII_STRING char *why = NULL;
    if (config_save_account_why(&c, &why) != 0) printf("  cannot save: %s\n", config_why(why));
}

static void test_main_scripted_add_ok(void) {
    ScServers s;
    home_begin("sc-add");
    ASSERT(sc_servers(&s) == 0, "the mock servers start");
    int rc = sc_add(&s, SC_GOOD "\n", "--debug");
    if (rc != 0) printf("  stdout: %s\n  stderr: %s\n", g_out, g_err);
    ASSERT(rc == 0, "add-account --password-stdin succeeds with no terminal");
    ASSERT(HAS(g_out, "Account '" ALICE "' saved; IMAP and SMTP sign-in accepted"), "the result is told");
    ASSERT(!HAS(g_out, SC_GOOD) && !HAS(g_err, SC_GOOD), "the password is in no output");
    Config *c = config_load_account(ALICE);
    ASSERT(c && c->pass && strcmp(c->pass, SC_GOOD) == 0, "the account is stored with its password");
    ASSERT(c && c->smtp_port == s.smtp_port && strncmp(c->host, "imaps://localhost:", 18) == 0,
           "with its hosts and ports");
    config_free(c);
    char path[4600], text[65536];
    snprintf(path, sizeof(path), "%s/.config/email-cli/accounts/" ALICE "/config.ini", getenv("HOME"));
    slurp(path, text, sizeof(text));
    ASSERT(HAS(text, "enc:") && !HAS(text, SC_GOOD), "stored as every account's is: obfuscated");
    snprintf(path, sizeof(path), "%s/.cache/email-cli/logs/session.log", getenv("HOME"));
    slurp(path, text, sizeof(text));
    ASSERT(text[0] && !HAS(text, SC_GOOD) && !HAS(text, SC_AUTH_GOOD), "the --debug trace has no password");
    sc_stop_all(&s);
    home_end();
}

static void test_main_scripted_add_json(void) {
    ScServers s;
    home_begin("sc-json");
    ASSERT(sc_servers(&s) == 0, "the mock servers start");
    ASSERT(sc_add(&s, SC_GOOD "\n", "--json") == 0, "succeeds");
    ASSERT(strncmp(g_out, "{\"status\":\"ok\",\"account\":\"" ALICE "\"", 36) == 0, "the result is JSON");
    ASSERT(!HAS(g_out, SC_GOOD), "without the password");
    sc_stop_all(&s);
    home_end();
}

static void test_main_scripted_add_refused_sign_in(void) {
    ScServers s;
    home_begin("sc-bad");
    ASSERT(sc_servers(&s) == 0, "the mock servers start");
    ASSERT(sc_add(&s, SC_BAD "\n", "--json") == 1, "a wrong password: exit 1");
    ASSERT(HAS(g_err, "IMAP sign-in to imaps://localhost:") && HAS(g_err, "as " ALICE),
           "names where and as whom");
    ASSERT(HAS(g_err, "invalid credentials"), "and holds the server's words");
    ASSERT(HAS(g_out, "{\"status\":\"error\",\"step\":\"sign-in\""), "the JSON says so");
    ASSERT(!HAS(g_out, SC_BAD) && !HAS(g_err, SC_BAD), "the password is in no output");
    ASSERT(config_load_account(ALICE) == NULL, "nothing is saved");
    sc_stop_all(&s);
    home_end();
}

static void test_main_scripted_add_refused_smtp(void) {
    ScServers s;
    home_begin("sc-smtp");
    ASSERT(sc_servers(&s) == 0, "the mock servers start");
    /* The IMAP mock accepts only SC_GOOD too: use a login the SMTP mock refuses. */
    char host[64], smtp[64];
    snprintf(host, sizeof(host), "localhost:%d", s.imap_port);
    snprintf(smtp, sizeof(smtp), "localhost:%d", s.smtp_port);
    ASSERT(run_cli(SC_GOOD "\n", "add-account", "--type", "imap", "--email", ALICE, "--user",
                   "other@example.org", "--imap-host", host, "--smtp-host", smtp,
                   "--password-stdin", (const char *)NULL) == 1, "an SMTP refusal: exit 1");
    ASSERT(HAS(g_err, "SMTP AUTH at localhost:") && HAS(g_err, "server replied 535"),
           "names the step and holds the server's status line");
    ASSERT(config_load_account("other@example.org") == NULL && config_load_account(ALICE) == NULL,
           "nothing is saved");
    sc_stop_all(&s);
    home_end();
}

static void test_main_scripted_add_unreachable(void) {
    home_begin("sc-down");
    setenv("SSL_CERT_FILE", TEST_CERT_PATH, 1);
    ScServers s = { 0, 0, test_unused_port(), test_unused_port() };
    ASSERT(sc_add(&s, SC_GOOD "\n", "--json") == 1, "an unreachable host: exit 1");
    ASSERT(HAS(g_err, "IMAP sign-in to imaps://localhost:"), "names the host and port");
    ASSERT(config_load_account(ALICE) == NULL, "nothing is saved");
    unsetenv("SSL_CERT_FILE");
    home_end();
}

static void test_main_scripted_no_password(void) {
    ScServers s = { 0, 0, test_unused_port(), test_unused_port() };
    home_begin("sc-nopw");
    ASSERT(sc_add(&s, "", "--json") == 1, "an empty standard input: exit 1");
    ASSERT(HAS(g_err, "no password on standard input"), "is named");
    ASSERT(sc_add(&s, "\n", "--json") == 1, "an empty line: exit 1");
    ASSERT(HAS(g_err, "is empty: no password"), "is named");
    ASSERT(config_load_account(ALICE) == NULL, "nothing is saved");
    home_end();
}

static void test_main_scripted_add_options(void) {
    home_begin("sc-opts");
    ScServers s = { 0, 0, test_unused_port(), test_unused_port() };
    FAILS(CLI_IN("x\n", "add-account", "--type", "gmail", "--email", GMAIL, "--password-stdin"),
          "--type gmail is not available with --password-stdin");
    FAILS(CLI_IN("x\n", "add-account", "--email", ALICE, "--password-stdin"), "needs --type imap");
    FAILS(CLI_IN("x\n", "add-account", "--type", "imap", "--password-stdin"), "needs --email");
    FAILS(CLI_IN("x\n", "add-account", "--type", "imap", "--email", ALICE, "--smtp-host", "s.example.org",
                 "--password-stdin"), "needs --imap-host");
    FAILS(CLI_IN("x\n", "add-account", "--type", "imap", "--email", ALICE, "--imap-host", "i.example.org",
                 "--password-stdin"), "needs --smtp-host");
    FAILS(CLI_IN("x\n", "add-account", "--type", "imap", "--email", ALICE, "--imap-host", "i.example.org",
                 "--smtp-host", "s.example.org"), "needs --password-stdin");
    FAILS(CLI_IN("x\n", "add-account", "--type", "imap", "--email", ALICE, "--imap-host", "imap.gmail.com",
                 "--smtp-host", "s.example.org", "--password-stdin"), "Gmail is not supported via IMAP");
    FAILS(CLI_IN("x\n", "add-account", "--type", "imap", "--email", ALICE, "--imap-host", "imap://i.example.org",
                 "--smtp-host", "s.example.org", "--password-stdin"), "only imaps:// is supported");
    FAILS(CLI_IN("x\n", "add-account", "--bogus"), "Unknown option '--bogus'");
    int rc = CLI_IN("x\n", "add-account", "--type", "imap", "--email", ALICE, "--password", "topsecret-pw");
    ASSERT(rc == 1 && HAS(g_err, "standard input") && !HAS(g_err, "topsecret-pw") && !HAS(g_out, "topsecret-pw"),
           "a password given as an argument is refused and never echoed");
    add_imap(ALICE);
    FAILS(sc_add(&s, "x\n", NULL), "the account '" ALICE "' already exists");
    home_end();
}

static void test_main_scripted_config_password(void) {
    ScServers s;
    home_begin("sc-cfg");
    ASSERT(sc_servers(&s) == 0, "the mock servers start");
    sc_save(&s, "old-pw");
    ASSERT(run_cli(SC_BAD "\n", ALICE, "config", "password", "--password-stdin", (const char *)NULL) == 1,
           "a refused password: exit 1");
    ASSERT(HAS(g_err, "IMAP sign-in to") && HAS(g_err, "invalid credentials") && !HAS(g_err, SC_BAD),
           "names the step and the server's words, not the password");
    Config *c = config_load_account(ALICE);
    ASSERT(c && strcmp(c->pass, "old-pw") == 0, "the stored password is kept");
    config_free(c);
    ASSERT(run_cli(SC_GOOD "\n", ALICE, "config", "password", "--password-stdin", "--json",
                   (const char *)NULL) == 0, "an accepted password: exit 0");
    ASSERT(HAS(g_out, "{\"status\":\"ok\",\"account\":\"" ALICE "\""), "the result is JSON");
    c = config_load_account(ALICE);
    ASSERT(c && strcmp(c->pass, SC_GOOD) == 0, "the new password is stored");
    config_free(c);
    ASSERT(run_cli("", ALICE, "config", "password", "--password-stdin", (const char *)NULL) == 1 &&
           HAS(g_err, "no password on standard input"), "no password on standard input: refused");
    sc_stop_all(&s);
    add_gmail(GMAIL);
    FAILS(CLI_IN("x\n", GMAIL, "config", "password", "--password-stdin"), "this is a Gmail account");
    home_end();
}

static void test_main_scripted_help(void) {
    home_begin("sc-help");
    OK(CLI("help", "add-account"), "--password-stdin");
    ASSERT(HAS(g_out, "--imap-host") && HAS(g_out, "--smtp-host") && HAS(g_out, "--type imap"),
           "the page shows the options");
    OK(CLI("help", "config"), "--password-stdin");
    OK(CLI("--help"), "--password-stdin");
    home_end();
}

#endif /* MAIN_SCRIPTED_H */
