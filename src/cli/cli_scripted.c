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

/* What a scripted command was given. */
typedef struct {
    const char *type, *email, *imap_host, *smtp_host, *user;
    int         password_stdin;
    int         json;
    char       *why;            /**< WHY_SIZE bytes: the words of a failure */
    int         from;           /**< argv index of the first word to parse */
    const char *command;        /**< named in "Unknown option" */
    int         with_account;   /**< the account of `config password` precedes */
} Scripted;

#define WHY_SIZE 900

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
    char *line = NULL;
    size_t cap = 0;
    *out = NULL;
    ssize_t got = getline(&line, &cap, stdin);
    if (got < 0) {
        snprintf(why, why_len, "no password on standard input (--password-stdin reads one line)");
        free(line);
        return -1;
    }
    size_t len = strcspn(line, "\r\n");
    if (len == 0) snprintf(why, why_len, "the first line of standard input is empty: no password");
    else if (len > 1000) snprintf(why, why_len, "the password on standard input is longer than 1000 bytes");
    else *out = strndup(line, len);
    explicit_bzero(line, cap);
    free(line);
    if (!*out && len > 0 && len <= 1000) snprintf(why, why_len, "out of memory");
    return *out ? 0 : -1;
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
    if (strstr(in, "://") == NULL) {
        if (asprintf(&out, "%s%s", scheme, in) < 0) out = NULL;
        return out;
    }
    return strncmp(in, scheme, 8) == 0 ? strdup(in) : NULL;   /* both schemes are 8 characters */
}

/* Take the port out of an smtps URL into @p port: "smtps://h:465" -> "smtps://h". */
static void split_port(char *url, int *port) {
    char *colon = strchr(url + 8, ':');
    if (!colon) return;
    long v = strtol(colon + 1, NULL, 10);
    *port = v > 0 && v < 65536 ? (int)v : 0;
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
static int parse(CliContext *c, Scripted *s) {
    if (password_argument(c, s->from) != 0) return -1;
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
    const CliArgs args = { s->command, s->with_account ? opts + 5 : opts, NULL, 0,
                           CLI_ARGS_NO_DASH | (s->with_account ? CLI_ARGS_ACCOUNT : 0u) };
    return cli_args_parse(c, &args, s->from);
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
    snprintf(s->why, WHY_SIZE, "'add-account' needs %s (see 'email-cli help add-account')", what);
    return refuse(s, "options", s->email, s->why);
}

/* Are the options complete and of the kind this form can set up? */
static int check_options(const Scripted *s) {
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
    return 0;
}

/* The settings of the options into @p cfg; CLI_REPORTED when one is wrong. */
static int fill(const Scripted *s, Config *cfg) {
    int rc = check_options(s);
    if (rc != 0) return rc;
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

static int add_account(const CliContext *c, Scripted *s) {
    Config *cfg = calloc(1, sizeof(Config));
    (void)c;
    if (!cfg) return refuse(s, "memory", s->email, "out of memory");
    int rc = fill(s, cfg);
    if (rc == 0 && account_taken(cfg->user)) {
        snprintf(s->why, WHY_SIZE, "the account '%.200s' already exists: change its password with "
                 "'email-cli %.200s config password --password-stdin'", cfg->user, cfg->user);
        rc = refuse(s, "options", cfg->user, s->why);
    }
    if (rc == 0 && read_password(&cfg->pass, s->why, WHY_SIZE) != 0) rc = refuse(s, "password", cfg->user, s->why);
    if (rc == 0 && sign_in(cfg, s->why, WHY_SIZE) != 0) rc = refuse(s, "sign-in", cfg->user, s->why);
    if (rc == 0) {
        RAII_STRING char *save_why = NULL;
        if (config_save_account_why(cfg, &save_why) != 0) {
            snprintf(s->why, WHY_SIZE, "the account could not be saved: %.500s", config_why(save_why));
            rc = refuse(s, "save", cfg->user, s->why);
        } else {
            tell_ok(s, cfg->user, "Account");
        }
    }
    config_free(cfg);
    return rc;
}

int cli_add_account_scripted(CliContext *c) {
    Scripted s = { .from = c->cmd_idx + 1, .command = "add-account", .why = calloc(1, WHY_SIZE) };
    int rc = CLI_REPORTED;
    if (s.why && parse(c, &s) == 0) rc = add_account(c, &s);
    free(s.why);
    return rc;
}

/* Overwrite and free a password. */
static void wipe(char *pw) {
    for (volatile char *p = pw; p && *p; p++) *p = '\0';
    free(pw);
}

static int change_password(Config *cfg, Scripted *s) {
    if (cfg->gmail_mode)
        return refuse(s, "options", cfg->user, "this is a Gmail account: it has no password; "
                      "'email-cli config reauth' renews its authorization");
    char *fresh = NULL;
    if (read_password(&fresh, s->why, WHY_SIZE) != 0) return refuse(s, "password", cfg->user, s->why);
    char *old = cfg->pass;
    cfg->pass = fresh;
    if (sign_in(cfg, s->why, WHY_SIZE) != 0) {
        cfg->pass = old;
        wipe(fresh);
        return refuse(s, "sign-in", cfg->user, s->why);
    }
    RAII_STRING char *save_why = NULL;
    int saved = config_save_account_why(cfg, &save_why);
    wipe(old);
    if (saved != 0) {
        snprintf(s->why, WHY_SIZE, "the password works but could not be saved: %.500s", config_why(save_why));
        return refuse(s, "save", cfg->user, s->why);
    }
    tell_ok(s, cfg->user, "Password of");
    return 0;
}

int cli_config_password_scripted(CliContext *c) {
    Scripted s = { .from = c->cmd_idx + 2, .command = "config password", .with_account = 1,
                   .why = calloc(1, WHY_SIZE) };
    int rc = CLI_REPORTED;
    if (s.why && parse(c, &s) == 0) rc = change_password(c->cfg, &s);
    free(s.why);
    return rc;
}
