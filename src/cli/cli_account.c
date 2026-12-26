/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The commands of email-cli on the settings and the accounts. */
#include "cli_account.h"
#include "cli_opts.h"
#include "cli_scripted.h"
#include "config_store.h"
#include "email_service.h"
#include "logger.h"
#include "mail_account.h"
#include "platform/path.h"
#include "raii.h"
#include "setup_wizard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Config *cli_first_account_wizard(void) {
    Config *cfg = setup_wizard_run();
    if (!cfg) {
        logger_error("Configuration aborted by user.");
        fprintf(stderr, "Configuration aborted. Exiting.\n");
        return NULL;
    }
    RAII_STRING char *why = NULL;
    if (config_save_account_why(cfg, &why) != 0) {
        logger_error("Failed to save configuration: %s", config_why(why));
        fprintf(stderr, "Error: Failed to save configuration to disk: %s\n", config_why(why));
        return cfg;
    }
    printf("Configuration saved. Run 'email-cli sync' to download your mail.\n");
    /* The wizard used to promise a connection check and never make one.  Make
     * it, so a mistyped password is found now and not at the first sync. */
    email_service_check_credential(cfg);
    return cfg;
}

/* config reauth --import-token: the token on standard input replaces the
 * stored one only when the server accepts it. */
static int import_token(Config *cfg) {
    char *old = cfg->gmail_refresh_token;
    cfg->gmail_refresh_token = NULL;
    if (gmail_login_import_token(cfg, stdin) != 0) {
        fprintf(stderr, "Error: expected one refresh token on standard input.\n");
        free(cfg->gmail_refresh_token);
        cfg->gmail_refresh_token = old;
        return CLI_REPORTED;
    }
    if (email_service_check_credential(cfg) != 0) {
        free(cfg->gmail_refresh_token);
        cfg->gmail_refresh_token = old;
        fprintf(stderr, "The token was not accepted — the account is unchanged.\n");
        return CLI_REPORTED;
    }
    free(old);
    if (config_save_to_store(cfg) != 0) {
        fprintf(stderr, "Error: the token works but could not be saved.\n");
        return CLI_REPORTED;
    }
    printf("Gmail authorization taken over.\n");
    return 0;
}

static int config_reauth_gmail(Config *cfg, GmailLoginMode mode, int import) {
    if (import) return import_token(cfg);
    if (gmail_login(cfg, mode, stdin) != 0) {
        fprintf(stderr, "Authorization was not completed — the account is unchanged.\n");
        return CLI_REPORTED;
    }
    if (config_save_to_store(cfg) != 0) {
        fprintf(stderr,
                "Error: the authorization succeeded but the new token could not"
                " be saved.\n");
        return CLI_REPORTED;
    }
    printf("Gmail authorization renewed.\n");
    return email_service_check_credential(cfg) == 0 ? 0 : CLI_REPORTED;
}

/* A Gmail account uses none of the IMAP or SMTP fields.  Printing them anyway
 * is what told the reporter their account was password-authenticated and sent
 * them into the IMAP wizard, where nothing they did could help. */
static void show_gmail(const Config *cfg) {
    printf("  Account type: Gmail (Gmail API over OAuth2)\n");
    printf("    Email:         %s\n", cfg->user ? cfg->user : "(not set)");
    printf("    Password:      none — Gmail accounts do not use one\n");
    printf("    Authorization: %s\n",
           (cfg->gmail_refresh_token && cfg->gmail_refresh_token[0])
               ? "stored (refresh token)"
               : "missing — run 'email-cli config reauth'");
    printf("    OAuth2 client: %s\n",
           (cfg->gmail_client_id && cfg->gmail_client_id[0])
               ? "from this account's config"
               : "built into this build");
    printf("    Default label: %s\n", cfg->folder ? cfg->folder : "INBOX");
    printf("\n"
           "  A changed Google account password revokes the authorization.\n"
           "  'email-cli config reauth' renews it.\n");
}

static void show_imap(const Config *cfg) {
    printf("  IMAP:\n");
    printf("    Host:     %s\n", cfg->host   ? cfg->host   : "(not set)");
    printf("    User:     %s\n", cfg->user   ? cfg->user   : "(not set)");
    printf("    Password: %s\n", cfg->pass   ? "****"      : "(not set)");
    printf("    Folder:   %s\n", cfg->folder ? cfg->folder : "INBOX");
    printf("\n  SMTP:\n");
    if (cfg->smtp_host) {
        printf("    Host:     %s\n", cfg->smtp_host);
        printf("    Port:     %d\n", cfg->smtp_port ? cfg->smtp_port : 587);
        printf("    User:     %s\n", cfg->smtp_user ? cfg->smtp_user : "(same as IMAP)");
        printf("    Password: %s\n", cfg->smtp_pass ? "****"         : "(same as IMAP)");
    } else {
        printf("    (not configured — will be derived from IMAP host)\n");
    }
}

static int config_show(CliContext *c) {
    const Config *cfg = c->cfg;
    printf("\nemail-cli configuration");
    if (cfg->user) printf(" (%s)", cfg->user);
    printf(":\n\n");
    if (cfg->gmail_mode) show_gmail(cfg);
    else show_imap(cfg);
    printf("\n  Settings:\n");
    printf("    credential_obfuscation: %s  [%s]\n",
           app_settings_get_obfuscation() ? "true" : "false",
           app_settings_obfuscation_source());
    printf("\n");
    return 0;
}

static int check_credential(const Config *cfg) {
    return email_service_check_credential(cfg) == 0 ? 0 : CLI_REPORTED;
}

static int config_password(CliContext *c) {
    if (cli_config_password_scripted_wanted(c)) return cli_config_password_scripted(c);
    Config *cfg = c->cfg;
    if (cfg->gmail_mode) {
        /* A Gmail account has no password here.  Saying so and then doing
         * nothing is what sent the reporter down the IMAP wizard, so explain
         * and carry out the repair they meant. */
        printf("This is a Gmail account: it has no password here.\n"
               "Access is granted by an OAuth2 authorization you give\n"
               "Google, and changing the Google account password revokes\n"
               "it. Renewing that authorization now — 'config reauth'\n"
               "does exactly this.\n");
        return config_reauth_gmail(cfg, GMAIL_LOGIN_BROWSER, 0);
    }
    int rc = setup_wizard_password(cfg);
    if (rc < 0) {
        fprintf(stderr, "Cancelled — the password was left unchanged.\n");
        return CLI_REPORTED;
    }
    /* Nothing to save; still worth telling the user whether the stored
     * password works, since that is why they came. */
    if (rc == 0) return check_credential(cfg);
    if (config_save_to_store(cfg) != 0) {
        fprintf(stderr, "Error: Could not save configuration.\n");
        return CLI_REPORTED;
    }
    printf("Password saved.\n");
    return check_credential(cfg);
}

static int config_reauth(CliContext *c) {
    if (!c->cfg->gmail_mode) {
        fprintf(stderr,
                "This is an IMAP account: there is no authorization to renew.\n"
                "Run 'email-cli config password' to change its password.\n");
        return CLI_REPORTED;
    }
    GmailLoginMode mode = GMAIL_LOGIN_BROWSER;
    int import = 0, bad_opt = 0;
    for (int i = c->cmd_idx + 2; i < c->argc; i++) {
        if (strcmp(c->argv[i], "--paste") == 0) mode = GMAIL_LOGIN_PASTE;
        else if (strcmp(c->argv[i], "--no-browser") == 0) mode = GMAIL_LOGIN_LOOPBACK;
        else if (strcmp(c->argv[i], "--import-token") == 0) import = 1;
        else {
            fprintf(stderr, "Unknown option for 'config reauth': %s\n"
                            "Run 'email-cli help config'.\n", c->argv[i]);
            bad_opt = 1;
        }
    }
    return bad_opt ? CLI_REPORTED : config_reauth_gmail(c->cfg, mode, import);
}

/* The wizard's answer is saved, or the refusal is told.  A cancelled wizard is
 * not a malfunction: say what happened instead of pointing at the log. */
static int save_wizard(const Config *cfg, int wizard_rc, const char *what) {
    if (wizard_rc != 0) {
        fprintf(stderr, "Cancelled — the configuration was left unchanged.\n");
        return CLI_REPORTED;
    }
    if (config_save_to_store(cfg) != 0) {
        fprintf(stderr, "Error: Could not save configuration.\n");
        return -1;
    }
    printf("%s configuration saved.\n", what);
    return 0;
}

static int config_imap(CliContext *c) {
    if (c->cfg->gmail_mode) {
        /* It used to run, accept a new password, write EMAIL_HOST and
         * EMAIL_PASS into the config and report "IMAP configuration saved" —
         * while GMAIL_MODE=1 stayed and sync kept using the API.  A subcommand
         * that reports success and changes nothing that matters is worse than
         * one that refuses. */
        fprintf(stderr,
                "This is a Gmail account: it does not use IMAP, so there are no\n"
                "IMAP settings to change. Mail is fetched through the Gmail API\n"
                "with an OAuth2 authorization.\n"
                "  'email-cli config reauth' renews that authorization.\n"
                "  'email-cli config show' lists what this account actually uses.\n");
        return CLI_REPORTED;
    }
    return save_wizard(c->cfg, setup_wizard_imap(c->cfg), "IMAP");
}

static int config_smtp(CliContext *c) {
    if (c->cfg->gmail_mode) {
        fprintf(stderr,
                "This is a Gmail account: outgoing mail goes through the Gmail\n"
                "API, not SMTP, so there are no SMTP settings to change.\n"
                "  'email-cli config show' lists what this account actually uses.\n");
        return CLI_REPORTED;
    }
    return save_wizard(c->cfg, setup_wizard_smtp(c->cfg), "SMTP");
}

static int run_config(CliContext *c) {
    static const CliCommand subcommands[] = {
        { "show",     config_show,     0 },
        { "password", config_password, 0 },
        { "reauth",   config_reauth,   0 },
        { "imap",     config_imap,     0 },
        { "smtp",     config_smtp,     0 },
        { NULL, NULL, 0 }
    };
    const char *sub = (c->argc > c->cmd_idx + 1) ? c->argv[c->cmd_idx + 1] : "";
    for (const CliCommand *s = subcommands; s->name; s++)
        if (strcmp(sub, s->name) == 0) return s->run(c);
    if (sub[0])
        fprintf(stderr, "Unknown config subcommand '%s'.\n", sub);
    cli_help(c, "config");
    return sub[0] ? -1 : 0;
}

/* `gmail` has a help page and nothing to run. */
static int run_gmail(CliContext *c) {
    fprintf(stderr, "Unknown command '%s'.\n", c->cmd);
    fprintf(stderr, "Run '%s help' for available commands.\n", c->program->name);
    return -1;
}

static int run_add_account(CliContext *c) {
    if (cli_add_account_scripted_wanted(c)) return cli_add_account_scripted(c);
    Config *new_cfg = setup_wizard_run();
    if (!new_cfg) {
        fprintf(stderr, "Account setup cancelled.\n");
        return -1;
    }
    int result = -1;
    if (config_save_account(new_cfg) == 0) {
        printf("Account '%s' added.\n", new_cfg->user ? new_cfg->user : "?");
        result = 0;
        email_service_check_credential(new_cfg);
    } else {
        fprintf(stderr, "Error: Failed to save account.\n");
    }
    config_free(new_cfg);
    return result;
}

static int account_exists(const char *name) {
    int count = 0, found = 0;
    AccountEntry *accs = config_list_accounts(&count);
    for (int i = 0; i < count && !found; i++)
        found = accs[i].name && strcmp(accs[i].name, name) == 0;
    config_free_account_list(accs, count);
    return found;
}

static void tell_removed(const char *name) {
    const char *data_base = platform_data_dir();
    printf("Account '%s' removed.\n", name);
    printf("\n");
    printf("Local messages have been PRESERVED and are NOT deleted.\n");
    if (data_base) {
        printf("Local data directory: %s/email-cli/accounts/%s/\n", data_base, name);
        printf("To delete local messages manually:\n");
        printf("  rm -rf %s/email-cli/accounts/%s/\n", data_base, name);
    }
}

static int run_remove_account(CliContext *c) {
    const char *pos[1] = { NULL };
    const CliArgs args = { c->cmd, NULL, pos, 1, CLI_ARGS_EXTRA_IGNORED };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    const char *name = pos[0];
    if (!name) {
        fprintf(stderr, "Error: 'remove-account' requires an account email.\n");
        cli_help(c, "remove-account");
        return -1;
    }
    if (!account_exists(name)) {
        fprintf(stderr, "Error: Account '%s' not found.\n", name);
        return -1;
    }
    char q[512];
    snprintf(q, sizeof(q), "Remove the account '%s' (its settings and credentials).", name);
    if (!cli_confirm(c, q)) return cli_declined();
    RAII_STRING char *why = NULL;
    if (config_delete_account_why(name, &why) != 0) {
        fprintf(stderr, "Error: could not remove the account '%s': %s\n",
                name, config_why(why));
        return CLI_REPORTED;
    }
    tell_removed(name);
    return 0;
}

static int run_migrate_credentials(CliContext *c) {
    (void)c;
    int obfus = app_settings_get_obfuscation();
    printf("Migrating credentials (%s)...\n",
           obfus ? "encrypting stored passwords" : "removing encryption");
    if (config_migrate_credentials() != 0) {
        fprintf(stderr, "Error: one or more accounts could not be migrated.\n");
        return -1;
    }
    printf("Done. All account credentials are now %s.\n",
           obfus ? "obfuscated (enc: prefix)" : "stored as plaintext");
    return 0;
}

const CliCommand cli_account_commands[] = {
    { "config",              run_config,              0 },
    { "gmail",               run_gmail,               0 },
    { "add-account",         run_add_account,         CLI_NO_ACCOUNT },
    { "remove-account",      run_remove_account,      CLI_NO_ACCOUNT },
    { "migrate-credentials", run_migrate_credentials, CLI_NO_ACCOUNT },
    { NULL, NULL, 0 }
};
