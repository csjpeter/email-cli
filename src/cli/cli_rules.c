/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The rules command of email-cli: list, apply, check, test, revert. */
#include "cli_rules.h"
#include "cli_rules_internal.h"
#include "cli_table.h"
#include "email_service.h"
#include "mail_rules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int cli_rules_account(const char *account_arg, char *buf, size_t size) {
    if (account_arg && account_arg[0]) {
        snprintf(buf, size, "%s", account_arg);
        return 0;
    }
    int n = 0;
    AccountEntry *accs = config_list_accounts(&n);
    int rc = -1;
    if (n == 1) { snprintf(buf, size, "%s", accs[0].name); rc = 0; }
    else if (n > 1) fprintf(stderr, "Multiple accounts configured. Use --account.\n");
    else fprintf(stderr, "No accounts configured.\n");
    config_free_account_list(accs, n);
    return rc;
}

static void print_rule(const MailRule *rule, const RuleStat *stat, int place) {
    printf("  %d. %s%s\n", place,
           rule->name && rule->name[0] ? rule->name : "(unnamed)",
           rule->disabled ? "  [off]" : "");
    if (stat)
        printf("       matches      = %d cached message(s)%s%s\n", stat->matches,
               stat->last[0] ? ", last changed something " : "", stat->last);
    /* mail_rules_load() builds `when` from the flat if-* fields, so a rule
     * with any condition has one. */
    if (rule->when && rule->when[0])
        printf("       when         = %s\n", rule->when);
    if (rule->error)
        printf("       ERROR        : %s (the rule is ignored)\n", rule->error);
    for (int j = 0; j < rule->then_add_count; j++)
        printf("       then-add-label    = %s\n", rule->then_add_label[j]);
    for (int j = 0; j < rule->then_rm_count; j++)
        printf("       then-remove-label = %s\n", rule->then_rm_label[j]);
    if (rule->then_move_folder)
        printf("       then-move-folder  = %s\n", rule->then_move_folder);
    if (rule->then_forward_to)
        printf("       then-forward-to   = %s\n", rule->then_forward_to);
    printf("\n");
}

static void print_rules_of(const char *account) {
    MailRules *rules = mail_rules_load(account);
    if (!rules || rules->count == 0) {
        printf("No rules configured for %s.\n", account);
        printf("  (Create ~/.config/email-cli/accounts/%s/rules.ini"
               " or use 'email-import-rules'.)\n", account);
        mail_rules_free(rules);
        return;
    }
    printf("Rules for %s (%d rule%s):\n\n", account, rules->count,
           rules->count == 1 ? "" : "s");
    RuleStat *stats = calloc((size_t)rules->count, sizeof *stats);
    if (stats && email_service_rules_stats(account, rules, stats) != 0) {
        free(stats);
        stats = NULL;
    }
    for (int r = 0; r < rules->count; r++)
        print_rule(&rules->rules[r], stats ? &stats[r] : NULL, r + 1);
    free(stats);
    mail_rules_free(rules);
}

/* The accounts @p only names, or all of them. */
static int account_selected(const AccountEntry *a, const char *only) {
    return !only || !only[0] || strcmp(a->name, only) == 0;
}

static int account_not_found(const char *account) {
    fprintf(stderr, "Error: Account '%s' not found.\n", account ? account : "");
    return -1;
}

static int list_text(const char *only) {
    int count = 0, printed = 0;
    AccountEntry *accounts = config_list_accounts(&count);
    for (int i = 0; i < count; i++) {
        if (!account_selected(&accounts[i], only)) continue;
        print_rules_of(accounts[i].name);
        printed++;
    }
    config_free_account_list(accounts, count);
    return printed ? 0 : account_not_found(only);
}

static int rules_list(CliContext *c, const char *sub, int from) {
    (void)sub;
    (void)from;
    if (cli_out_requested())
        return email_service_rules_table(c->account_arg, c->json) == 0 ? 0 : CLI_REPORTED;
    if (!c->json) return list_text(c->account_arg);
    if (email_service_rules_json(c->account_arg) == 0)
        return account_not_found(c->account_arg);
    return 0;
}

/* rules apply [--dry-run] [--verbose] */
static int rules_apply(CliContext *c, const char *sub, int from) {
    (void)sub;
    int dry_run = 0, verbose = 0;
    for (int i = from; i < c->argc; i++) {
        const char *word = c->argv[i];
        if (strcmp(word, "--account") == 0) i++;   /* already parsed */
        else if (strcmp(word, "--dry-run") == 0) dry_run = 1;
        else if (strcmp(word, "--verbose") == 0 || strcmp(word, "-v") == 0) verbose = 1;
    }
    return email_service_apply_rules(c->account_arg, dry_run, verbose) >= 0 ? 0 : -1;
}

/* rules check: every problem of the rules files, with its line number (EMAIL-314) */
static int rules_check(CliContext *c, const char *sub, int from) {
    (void)sub;
    (void)from;
    int count = 0, bad = 0, seen = 0;
    AccountEntry *accounts = config_list_accounts(&count);
    for (int i = 0; i < count; i++) {
        if (!account_selected(&accounts[i], c->account_arg)) continue;
        seen++;
        MailRules *rules = mail_rules_load(accounts[i].name);
        int n = mail_rules_report_errors(stdout, accounts[i].name, rules);
        if (n == 0)
            printf("%s: %d rule(s), no problem found.\n", accounts[i].name,
                   rules ? rules->count : 0);
        bad += n;
        mail_rules_free(rules);
    }
    config_free_account_list(accounts, count);
    if (!seen) return account_not_found(c->account_arg);
    return bad ? -1 : 0;
}

/* rules test KEY|MESSAGE-ID: which rules match one cached message (EMAIL-312) */
static int rules_test(CliContext *c, const char *sub, int from) {
    (void)sub;
    const char *key = NULL;
    for (int i = from; i < c->argc; i++) {
        const char *word = c->argv[i];
        if (strcmp(word, "--batch") == 0) continue;
        if (strcmp(word, "--account") == 0) { i++; continue; }
        if (word[0] == '-') {
            cli_unknown_option(c, "rules test", word);
            return -1;
        }
        key = word;
    }
    if (!key) {
        fprintf(stderr, "Error: 'rules test' needs the message's key or Message-ID.\n");
        fprintf(stderr, "Run 'email-cli help rules test' for usage.\n");
        return -1;
    }
    char account[256] = {0};
    if (cli_rules_account(c->account_arg, account, sizeof(account)) != 0) return -1;
    if (email_service_rules_test(stdout, account, key) != 0) {
        fprintf(stderr, "Error: no cached message of %s has the key or Message-ID '%s'.\n",
                account, key);
        return -1;
    }
    return 0;
}

static int rules_revert(CliContext *c, const char *sub, int from) {
    (void)sub;
    (void)from;
    return email_service_rules_revert(stdout, c->account_arg) == 0 ? 0 : -1;
}

typedef struct {
    const char *name;
    int       (*run)(CliContext *c, const char *sub, int from);
    int         help;    /* -h prints its help page */
} RulesCommand;

static const RulesCommand rules_commands[] = {
    { "list",   rules_list,       1 },
    { "apply",  rules_apply,      1 },
    { "check",  rules_check,      0 },
    { "test",   rules_test,       1 },
    { "revert", rules_revert,     1 },
    { "add",    cli_rules_add,    1 },
    { "remove", cli_rules_remove, 1 },
    { "edit",   cli_rules_edit,   1 },
    { "copy",   cli_rules_copy,   1 },
    { "move",   cli_rules_move,   1 },
    { NULL, NULL, 0 }
};

static int wants_help(const char *word) {
    return strcmp(word, "--help") == 0 || strcmp(word, "-h") == 0;
}

/* The subcommand is the first non-flag argument after "rules"; its index, or
 * argc when there is none, or -1 when the help was asked for before it. */
static int find_subcommand(const CliContext *c) {
    for (int i = c->cmd_idx + 1; i < c->argc; i++) {
        if (strcmp(c->argv[i], "--batch") == 0) continue;
        if (wants_help(c->argv[i])) return -1;
        if (c->argv[i][0] != '-') return i;
    }
    return c->argc;
}

static int run_subcommand(CliContext *c, const RulesCommand *r, int from) {
    for (int i = from; i < c->argc && r->help; i++) {
        if (!wants_help(c->argv[i])) continue;
        cli_rules_help(c, r->name);
        return CLI_HELPED;
    }
    return r->run(c, r->name, from);
}

static int run_rules(CliContext *c) {
    int at = find_subcommand(c);
    if (at < 0) {
        cli_rules_help(c, "list");
        return CLI_HELPED;
    }
    const char *sub = at < c->argc ? c->argv[at] : "list";
    if (strcmp(sub, "list") != 0 && cli_out_reject("rules") != 0) return CLI_REPORTED;
    /* without a subcommand the list starts at the beginning */
    int from = at < c->argc ? at + 1 : c->cmd_idx + 1;
    for (const RulesCommand *r = rules_commands; r->name; r++)
        if (strcmp(sub, r->name) == 0) return run_subcommand(c, r, from);
    fprintf(stderr, "Unknown 'rules' subcommand '%s'.\n", sub);
    fprintf(stderr, "Available: rules list, rules apply, rules test, rules add, rules edit, "
                    "rules copy, rules move, rules remove\n");
    return -1;
}

const CliCommand cli_rules_commands[] = {
    { "rules", run_rules, CLI_TABLE | CLI_NO_ACCOUNT },
    { NULL, NULL, 0 }
};
