/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The commands that only read: shared by email-cli and email-cli-ro. */
#include "cli_read.h"
#include "cli_opts.h"
#include "email_service.h"
#include "local_store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Accept only YYYY-MM-DD for --since/--before: the manifest stores dates in
 * that form, so anything else would silently match nothing. */
static int valid_date_arg(const char *s) {
    if (!s) return 0;
    for (int i = 0; i < 10; i++) {
        if (i == 4 || i == 7) { if (s[i] != '-') return 0; }
        else if (s[i] < '0' || s[i] > '9') return 0;
    }
    return s[10] == '\0';
}

/* A positive integer value of --limit or --offset. */
static int take_count(void *arg, const char *name, const char *value) {
    char *end;
    long v = strtol(value, &end, 10);
    if (*end != '\0' || v <= 0) {
        fprintf(stderr, "Error: %s must be a positive integer.\n", name);
        return -1;
    }
    *(int *)arg = (int)v;
    return 0;
}

static int take_date(void *arg, const char *name, const char *value) {
    if (!valid_date_arg(value)) {
        fprintf(stderr, "Error: %s must be a date in YYYY-MM-DD form (got '%s').\n",
                name, value);
        return -1;
    }
    *(const char **)arg = value;
    return 0;
}

static int parse_list(const CliContext *c, EmailListOpts *o) {
    int accounts = 0;    /* --all-accounts: read before the account was loaded */
    const CliOpt opts[] = {
        { .name = "--all", .flag = &o->all },
        { .name = "--folder", .value = &o->folder, .what = "a name" },
        { .name = "--label", .value = &o->folder, .what = "a name" },
        { .name = "--limit", .what = "a number", .take = take_count, .take_arg = &o->limit },
        { .name = "--all-accounts", .flag = &accounts },
        { .name = "--json", .flag = &o->json },
        { .name = "--from", .value = &o->filter_from, .what = "a substring" },
        { .name = "--since", .what = "a date (YYYY-MM-DD)", .take = take_date,
          .take_arg = &o->filter_since },
        { .name = "--before", .what = "a date (YYYY-MM-DD)", .take = take_date,
          .take_arg = &o->filter_before },
        { .name = "--offset", .what = "a number", .take = take_count, .take_arg = &o->offset },
        { .name = NULL }
    };
    const CliArgs args = { "list", opts, NULL, 0, 0 };
    return cli_args_parse(c, &args, c->cmd_idx + 1);
}

/* The listing of one account of --all-accounts; -1 when it failed. */
static int list_one_account(const AccountEntry *account, const EmailListOpts *opts) {
    const char *name = account->name ? account->name : "?";
    printf("=== %s ===\n", name);
    if (local_store_init(account->cfg->host, account->cfg->user) != 0) {
        fprintf(stderr, "Warning: local store unavailable for %s: %s\n",
                name, local_store_last_error());
        return 0;
    }
    EmailListOpts aopts = *opts;
    int rc = email_service_list(account->cfg, &aopts) < 0 ? -1 : 0;
    printf("\n");
    return rc;
}

/* The same listing for every configured account.  JSON mode is refused rather
 * than emitting several documents: stdout must stay one parseable value. */
static int list_all_accounts(const CliContext *c, const EmailListOpts *opts) {
    if (opts->json) {
        fprintf(stderr,
                "Error: --all-accounts cannot be combined with --json yet.\n"
                "Run one account at a time, e.g.:\n"
                "  for a in $(%s list-accounts --batch); do %s \"$a\" list --json; done\n",
                c->program->name, c->program->name);
        return -1;
    }
    int count = 0;
    int result = 0;
    AccountEntry *accs = config_list_accounts(&count);
    if (!accs || count == 0) {
        fprintf(stderr, "Error: No accounts configured.\n");
        result = -1;
    }
    for (int i = 0; accs && i < count; i++)
        if (accs[i].cfg && list_one_account(&accs[i], opts) != 0) result = -1;
    config_free_account_list(accs, count);
    return result;
}

static int run_list(CliContext *c) {
    EmailListOpts opts = {0};
    opts.limit = CLI_BATCH_DEFAULT_LIMIT;
    /* with --all-accounts a bad option is reported and the run fails */
    if (parse_list(c, &opts) != 0) return -1;
    if (c->all_accounts) return list_all_accounts(c, &opts);
    return email_service_list(c->cfg, &opts);
}

static int run_show(CliContext *c) {
    const char *uid_str = NULL, *folder = NULL;
    int raw = 0, json = 0;
    const CliOpt opts[] = {
        { .name = "--json", .flag = &json },
        { .name = "--raw", .flag = &raw },
        { .name = "--folder", .value = &folder, .what = "a name" },
        { .name = "--label", .value = &folder, .what = "a name" },
        { .name = NULL }
    };
    const CliArgs args = { "show", opts, &uid_str, 1, 0 };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    if (raw && c->json) {
        fprintf(stderr, "Error: --raw cannot be combined with --json.\n");
        return -1;
    }
    if (!uid_str) {
        fprintf(stderr, "Error: 'show' requires a UID argument.\n");
        cli_help(c, "show");
        return -1;
    }
    CliUid uid;
    if (cli_uid(c, uid_str, &uid) != 0) return -1;
    return raw ? email_service_read_raw(c->cfg, folder, uid.text)
               : email_service_read(c->cfg, folder, uid.text, 0, CLI_BATCH_DEFAULT_LIMIT);
}

static int run_list_folders(CliContext *c) {
    int tree = 0, json = 0;
    const CliOpt opts[] = {
        { .name = "--json", .flag = &json },
        { .name = "--tree", .flag = &tree },
        { .name = NULL }
    };
    const CliArgs args = { "list-folders", opts, NULL, 0, 0 };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    return email_service_list_folders(c->cfg, tree);
}

static int run_list_attachments(CliContext *c) {
    const char *uid_str = NULL;
    int json = 0;
    const CliOpt opts[] = { { .name = "--json", .flag = &json }, { .name = NULL } };
    const CliArgs args = { "list-attachments", opts, &uid_str, 1, CLI_ARGS_EXTRA_IGNORED };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    if (!uid_str) {
        fprintf(stderr, "Error: 'list-attachments' requires a UID argument.\n");
        cli_help(c, "list-attachments");
        return -1;
    }
    CliUid uid;
    if (cli_uid(c, uid_str, &uid) != 0) return -1;
    return email_service_list_attachments(c->cfg, uid.text);
}

static int run_save_attachment(CliContext *c) {
    const char *pos[3] = { NULL, NULL, NULL };   /* UID, file name, directory */
    const CliArgs args = { "save-attachment", NULL, pos, 3, CLI_ARGS_EXTRA_IGNORED };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    if (!pos[0] || !pos[1]) {
        fprintf(stderr, "Error: 'save-attachment' requires a UID and a filename.\n");
        cli_help(c, "save-attachment");
        return -1;
    }
    CliUid uid;
    if (cli_uid(c, pos[0], &uid) != 0) return -1;
    return email_service_save_attachment(c->cfg, uid.text, pos[1], pos[2]);
}

static int run_list_labels(CliContext *c) {
    return email_service_list_labels(c->cfg);
}

static int run_list_accounts(CliContext *c) {
    return email_service_list_accounts(c->json) == 0 ? 0 : CLI_REPORTED;
}

const CliCommand cli_read_commands[] = {
    { "list",             run_list,             CLI_TABLE },
    { "show",             run_show,             CLI_SERVICE_JSON },
    { "list-folders",     run_list_folders,     CLI_TABLE | CLI_SERVICE_JSON },
    { "list-attachments", run_list_attachments, CLI_TABLE | CLI_SERVICE_JSON },
    { "save-attachment",  run_save_attachment,  0 },
    { "list-labels",      run_list_labels,      CLI_TABLE | CLI_SERVICE_JSON },
    { "list-accounts",    run_list_accounts,    CLI_TABLE | CLI_NO_ACCOUNT },
    { NULL, NULL, 0 }
};
