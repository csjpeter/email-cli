/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-26 */
/* add-account and config password for a program: no wizard, the password on standard input. */
#include "cli_scripted.h"
#include "cli_opts.h"
#include "config_store.h"
#include "mail_account.h"
#include "raii.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void config_free_ptr(Config **c) { config_free(*c); }
#define RAII_CONFIG __attribute__((cleanup(config_free_ptr)))

/* What a scripted command was given. */
typedef struct {
    const char *type, *email, *imap_host, *smtp_host, *user;
    int         password_stdin;
    int         json;
} Scripted;

/* A JSON string, escaped. */
static void json_text(const char *s) {
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        if (*p == '"' || *p == '\\') printf("\\%c", *p);
        else if (*p < 0x20) printf("\\u%04x", *p);
        else putchar(*p);
    }
    putchar('"');
}

/* The failure: the words on stderr, and for a program the JSON on stdout. */
static int refuse(const Scripted *s, const char *step, const char *account, const char *why) {
    fprintf(stderr, "Error: %s\n", why);
    if (s->json) {
        printf("{\"status\":\"error\",\"step\":");
        json_text(step);
        printf(",\"account\":");
        json_text(account);
        printf(",\"error\":");
        json_text(why);
        printf("}\n");
    }
    return CLI_REPORTED;
}

/* The first line of standard input, never an argument or the environment. */
static int read_password(char **out, char *why, size_t why_len) {
    char buf[1024];
    *out = NULL;
    if (!fgets(buf, sizeof(buf), stdin)) {
        snprintf(why, why_len, "no password on standard input (--password-stdin reads one line)");
        return -1;
    }
    size_t len = strcspn(buf, "\r\n");
    if (buf[len] == '\0' && len == sizeof(buf) - 1) {
        snprintf(why, why_len, "the password on standard input is longer than %zu bytes", len);
        explicit_bzero(buf, sizeof(buf));
        return -1;
    }
    if (len == 0) {
        snprintf(why, why_len, "the first line of standard input is empty: no password");
        return -1;
    }
    *out = strndup(buf, len);
    explicit_bzero(buf, sizeof(buf));
    if (!*out) { snprintf(why, why_len, "out of memory"); return -1; }
    return 0;
}

/* Sign in to IMAP, then to SMTP; the first refusal is the reason. */
static int sign_in(const Config *cfg, char *why, size_t why_len) {
    emc_client *mc = mail_open(cfg);
    if (!mc) {
        snprintf(why, why_len, "the account settings cannot be used to open a connection");
        return -1;
    }
    if (emc_connect(mc) != EMC_OK) {
        snprintf(why, why_len, "IMAP sign-in to %.200s as %.100s failed: %.300s",
                 cfg->host, cfg->user, emc_last_error(mc));
        emc_close(mc);
        return -1;
    }
    if (emc_check_smtp(mc) != EMC_OK) {
        snprintf(why, why_len, "%.500s", emc_last_error(mc));
        emc_close(mc);
        return -1;
    }
    emc_close(mc);
    return 0;
}

static int is_gmail_host(const char *s) {
    return strstr(s, "gmail.com") || strstr(s, "googlemail.com") || strstr(s, "google.com");
}

/* "H[:P]" or "scheme://H[:P]" into the URL of the scheme; NULL when the
 * scheme is another one.  Heap string. */
static char *with_scheme(const char *in, const char *scheme) {
    char *out = NULL;
    size_t sl = strlen(scheme);
    if (strstr(in, "://") == NULL) {
        if (asprintf(&out, "%s%s", scheme, in) < 0) out = NULL;
        return out;
    }
    return strncmp(in, scheme, sl) == 0 ? strdup(in) : NULL;
}

/* Take the port out of an smtps URL into @p port: "smtps://h:465" -> "smtps://h". */
static void split_port(char *url, int *port) {
    char *colon = strchr(url + strlen("smtps://"), ':');
    if (!colon) return;
    *port = atoi(colon + 1);
    *colon = '\0';
}

/* A password in an argument is refused without repeating the word. */
static int password_argument(const CliContext *c, int from) {
    for (int i = from; i < c->argc; i++)
        if (strncmp(c->argv[i], "--password", 10) == 0 && strcmp(c->argv[i], "--password-stdin") != 0) {
            fprintf(stderr, "Error: the password is never an argument: give --password-stdin and "
                            "the password on standard input.\n");
            return -1;
        }
    return 0;
}

/* The options of add-account and of config password. */
static int parse(CliContext *c, int from, const char *command, int with_account, Scripted *s) {
    if (password_argument(c, from) != 0) return -1;
    const CliOpt opts[] = {
        { "--type",           NULL, 0, &s->type,      "imap or gmail", NULL, NULL },
        { "--email",          NULL, 0, &s->email,     "an address", NULL, NULL },
        { "--imap-host",      NULL, 0, &s->imap_host, "HOST[:PORT]", NULL, NULL },
        { "--smtp-host",      NULL, 0, &s->smtp_host, "HOST[:PORT]", NULL, NULL },
        { "--user",           NULL, 0, &s->user,      "a login name", NULL, NULL },
        { "--password-stdin", &s->password_stdin, 0, NULL, NULL, NULL, NULL },
        { "--json",           &s->json, 0, NULL, NULL, NULL, NULL },
        { NULL, NULL, 0, NULL, NULL, NULL, NULL }
    };
    const CliArgs args = { command, with_account ? opts + 5 : opts, NULL, 0,
                           CLI_ARGS_NO_DASH | (with_account ? CLI_ARGS_ACCOUNT : 0u) };
    return cli_args_parse(c, &args, from);
}

int cli_add_account_scripted_wanted(const CliContext *c) {
    for (int i = c->cmd_idx + 1; i < c->argc; i++)
        if (strcmp(c->argv[i], "--batch") != 0) return 1;
    return 0;
}

int cli_config_password_scripted_wanted(const CliContext *c) {
    for (int i = c->cmd_idx + 2; i < c->argc; i++)
        if (strcmp(c->argv[i], "--password-stdin") == 0) return 1;
    return 0;
}

static int missing(const Scripted *s, const char *what) {
    char why[200];
    snprintf(why, sizeof(why), "'add-account' needs %s (see 'email-cli help add-account')", what);
    return refuse(s, "options", s->email, why);
}

/* The settings of the options into @p cfg; CLI_REPORTED when one is wrong. */
static int fill(const Scripted *s, Config *cfg) {
    if (!s->type) return missing(s, "--type imap");
    if (strcmp(s->type, "gmail") == 0)
        return refuse(s, "options", s->email, "--type gmail is not available with --password-stdin: "
                      "a Gmail account is set up with the wizard and 'config reauth'");
    if (strcmp(s->type, "imap") != 0)
        return refuse(s, "options", s->email, "--type must be imap");
    if (!s->email || !s->email[0]) return missing(s, "--email");
    if (!s->imap_host || !s->imap_host[0]) return missing(s, "--imap-host");
    if (!s->smtp_host || !s->smtp_host[0]) return missing(s, "--smtp-host");
    if (!s->password_stdin) return missing(s, "--password-stdin (the password is never an argument)");
    if (is_gmail_host(s->imap_host))
        return refuse(s, "options", s->email, "Gmail is not supported via IMAP: use the wizard "
                      "and choose the Gmail account type");
    cfg->host = with_scheme(s->imap_host, "imaps://");
    cfg->smtp_host = with_scheme(s->smtp_host, "smtps://");
    if (!cfg->host) return refuse(s, "options", s->email, "--imap-host: only imaps:// is supported");
    if (!cfg->smtp_host) return refuse(s, "options", s->email, "--smtp-host: only smtps:// is supported");
    split_port(cfg->smtp_host, &cfg->smtp_port);
    cfg->user = strdup(s->user && s->user[0] ? s->user : s->email);
    cfg->folder = strdup("INBOX");
    return cfg->user && cfg->folder ? 0 : CLI_REPORTED;
}

static int account_taken(const char *name) {
    Config *old = config_load_account_quiet(name, &(int){0});
    int taken = old != NULL;
    config_free(old);
    return taken;
}

static void tell_ok(const Scripted *s, const char *account, const char *what) {
    if (s->json) {
        printf("{\"status\":\"ok\",\"account\":");
        json_text(account);
        printf(",\"imap\":\"ok\",\"smtp\":\"ok\",\"saved\":true}\n");
    } else {
        printf("%s '%s' %s.\n", what, account, "saved; IMAP and SMTP sign-in accepted");
    }
}

int cli_add_account_scripted(CliContext *c) {
    Scripted s = {0};
    if (parse(c, c->cmd_idx + 1, "add-account", 0, &s) != 0) return CLI_REPORTED;
    RAII_CONFIG Config *cfg = calloc(1, sizeof(Config));
    char why[900] = "";
    if (!cfg) return refuse(&s, "memory", s.email, "out of memory");
    int rc = fill(&s, cfg);
    if (rc != 0) return rc;
    if (account_taken(cfg->user)) {
        snprintf(why, sizeof(why), "the account '%.200s' already exists: change its password with "
                 "'email-cli %.200s config password --password-stdin'", cfg->user, cfg->user);
        return refuse(&s, "options", cfg->user, why);
    }
    if (read_password(&cfg->pass, why, sizeof(why)) != 0) return refuse(&s, "password", cfg->user, why);
    if (sign_in(cfg, why, sizeof(why)) != 0) return refuse(&s, "sign-in", cfg->user, why);
    RAII_STRING char *save_why = NULL;
    if (config_save_account_why(cfg, &save_why) != 0) {
        snprintf(why, sizeof(why), "the account could not be saved: %.500s", config_why(save_why));
        return refuse(&s, "save", cfg->user, why);
    }
    tell_ok(&s, cfg->user, "Account");
    return 0;
}

int cli_config_password_scripted(CliContext *c) {
    Scripted s = {0};
    if (parse(c, c->cmd_idx + 2, "config password", 1, &s) != 0) return CLI_REPORTED;
    Config *cfg = c->cfg;
    char why[900] = "";
    if (cfg->gmail_mode)
        return refuse(&s, "options", cfg->user, "this is a Gmail account: it has no password; "
                      "'email-cli config reauth' renews its authorization");
    char *fresh = NULL;
    if (read_password(&fresh, why, sizeof(why)) != 0) return refuse(&s, "password", cfg->user, why);
    char *old = cfg->pass;
    cfg->pass = fresh;
    if (sign_in(cfg, why, sizeof(why)) != 0) {
        cfg->pass = old;
        explicit_bzero(fresh, strlen(fresh));
        free(fresh);
        return refuse(&s, "sign-in", cfg->user, why);
    }
    if (old) { explicit_bzero(old, strlen(old)); free(old); }
    RAII_STRING char *save_why = NULL;
    if (config_save_account_why(cfg, &save_why) != 0) {
        snprintf(why, sizeof(why), "the password works but could not be saved: %.500s",
                 config_why(save_why));
        return refuse(&s, "save", cfg->user, why);
    }
    tell_ok(&s, cfg->user, "Password of");
    return 0;
}
