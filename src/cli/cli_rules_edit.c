/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The rules command of email-cli: add, edit, remove, copy, move. */
#include "cli_rules_internal.h"
#include "cli_opts.h"
#include "mail_rules.h"
#include "when_expr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Labels given by repeated --add-label / --remove-label. */
typedef struct {
    const char *name[MAIL_RULE_MAX_LABELS];
    int         count;
} Labels;

/* What the options of the rule subcommands give. */
typedef struct {
    const char *name, *new_name;
    const char *if_from, *if_subject, *if_to, *if_label;
    const char *move_folder, *when, *forward;
    Labels      add, rm;
    int         action;    /* --action: which rule of that name */
    int         to_pos;    /* rules move --to */
    int         match_all;
    int         state;     /* 0: unchanged, 1: --enable, 2: --disable */
} RuleArgs;

static int take_label(void *arg, const char *name, const char *value) {
    Labels *l = arg;
    (void)name;
    if (l->count < MAIL_RULE_MAX_LABELS) l->name[l->count++] = value;
    return 0;
}

static int take_number(void *arg, const char *name, const char *value) {
    (void)name;
    *(int *)arg = (int)strtol(value, NULL, 10);
    return 0;
}

static int parse_rule(const CliContext *c, const char *command, const CliOpt *opts, int from) {
    const CliArgs args = { command, opts, NULL, 0, CLI_ARGS_ACCOUNT | CLI_ARGS_BARE_UNKNOWN };
    return cli_args_parse(c, &args, from);
}

/* The usage error of subcommand @p sub. */
static int usage(const char *message, const char *sub) {
    fprintf(stderr, "%s\n", message);
    fprintf(stderr, "Run 'email-cli help rules %s' for usage.\n", sub);
    return -1;
}

static int refuse(const char *message) {
    fprintf(stderr, "%s\n", message);
    return -1;
}

static int save_rules(const char *account, const MailRules *rules) {
    if (mail_rules_save(account, rules) == 0) return 0;
    return refuse("Error: failed to save rules.");
}

/* The rule @p a names in the rules of its account; -1 (reported) without. */
static int find_rule(MailRules *rules, const RuleArgs *a) {
    int found = rules ? mail_rules_find(rules, a->name, a->action) : -1;
    if (found < 0)
        fprintf(stderr, "Error: No rule named \"%s\" with action %d found.\n",
                a->name, a->action < 1 ? 1 : a->action);
    return found;
}

static char *dup_or_null(const char *s) {
    return s ? strdup(s) : NULL;
}

/* ── add ──────────────────────────────────────────────────────────────── */

static int check_when(const char *when) {
    char why[512];
    if (when_check(when, why, sizeof(why))) return 0;
    fprintf(stderr, "Error: --when '%s': %s.\n", when, why);
    return -1;
}

/* EMAIL-314: an empty pattern, or no condition at all, would match every message */
static int check_condition(const RuleArgs *a) {
    const char *value[4] = { a->if_from, a->if_subject, a->if_to, a->if_label };
    const char *name[4] = { "--if-from", "--if-subject", "--if-to", "--if-label" };
    int have = 0;
    for (int j = 0; j < 4; j++) {
        if (!value[j]) continue;
        if (!value[j][0]) {
            fprintf(stderr, "Error: %s needs a non-empty pattern "
                    "(an empty one would match every message; use --match-all on purpose).\n",
                    name[j]);
            return -1;
        }
        have = 1;
    }
    if (a->when) {
        if (have || a->match_all)
            return refuse("Error: --when cannot be combined with --if-* or --match-all.");
        return check_when(a->when);
    }
    if (!have && !a->match_all)
        return refuse("Error: 'rules add' needs a condition (--when, --if-from, --if-subject, "
                      "--if-to or --if-label), or --match-all for a rule that matches every "
                      "message.");
    if (have && a->match_all)
        return refuse("Error: --match-all cannot be combined with a condition.");
    return 0;
}

static char *when_of(const RuleArgs *a) {
    if (a->when) return strdup(a->when);
    if (a->match_all) return strdup("all");
    return when_from_flat(a->if_from, a->if_subject, a->if_to, a->if_label,
                          NULL, NULL, NULL, NULL, 0, 0);
}

static void set_labels(char **dst, int *count, const Labels *l) {
    for (int j = 0; j < *count; j++) {
        free(dst[j]);
        dst[j] = NULL;
    }
    *count = 0;
    for (int j = 0; j < l->count; j++) dst[(*count)++] = strdup(l->name[j]);
}

static int append_rule(MailRules *rules, const RuleArgs *a) {
    for (int r = 0; r < rules->count; r++) {
        if (rules->rules[r].name && strcmp(rules->rules[r].name, a->name) == 0) {
            fprintf(stderr, "Error: A rule named \"%s\" already exists.\n", a->name);
            return -1;
        }
    }
    MailRule *nr = mail_rules_append(rules);
    if (!nr) return refuse("Error: out of memory.");
    nr->name       = strdup(a->name);
    nr->if_from    = dup_or_null(a->if_from);
    nr->if_subject = dup_or_null(a->if_subject);
    nr->if_to      = dup_or_null(a->if_to);
    nr->if_label   = dup_or_null(a->if_label);
    nr->when       = when_of(a);
    nr->then_move_folder = dup_or_null(a->move_folder);
    nr->then_forward_to = a->forward && a->forward[0] ? strdup(a->forward) : NULL;
    set_labels(nr->then_add_label, &nr->then_add_count, &a->add);
    set_labels(nr->then_rm_label, &nr->then_rm_count, &a->rm);
    return 0;
}

static int add_to_account(const char *account, const RuleArgs *a) {
    MailRules *rules = mail_rules_load(account);
    if (!rules) rules = calloc(1, sizeof(MailRules));
    if (!rules) return refuse("Error: out of memory.");
    int result = append_rule(rules, a);
    if (result == 0) result = save_rules(account, rules);
    if (result == 0) printf("Rule added: \"%s\"\n", a->name);
    mail_rules_free(rules);
    return result;
}

/* rules add --name <name> [conditions] [actions] */
int cli_rules_add(CliContext *c, const char *sub, int from) {
    RuleArgs a = {0};
    const CliOpt opts[] = {
        { .name = "--match-all", .flag = &a.match_all },
        { .name = "--name", .value = &a.name },
        { .name = "--if-from", .value = &a.if_from },
        { .name = "--if-subject", .value = &a.if_subject },
        { .name = "--if-to", .value = &a.if_to },
        { .name = "--if-label", .value = &a.if_label },
        { .name = "--move-folder", .value = &a.move_folder },
        { .name = "--when", .value = &a.when },
        { .name = "--forward-to", .value = &a.forward },
        { .name = "--add-label", .take = take_label, .take_arg = &a.add },
        { .name = "--remove-label", .take = take_label, .take_arg = &a.rm },
        { .name = NULL }
    };
    if (parse_rule(c, "rules add", opts, from) != 0) return -1;
    if (!a.name || !a.name[0]) return usage("Error: --name is required for 'rules add'.", sub);
    if (check_condition(&a) != 0) return -1;
    char account[256] = {0};
    if (cli_rules_account(c->account_arg, account, sizeof(account)) != 0) return -1;
    return add_to_account(account, &a);
}

/* The rules of @p account, or NULL (reported) when it has none. */
static MailRules *load_rules(const char *account) {
    MailRules *rules = mail_rules_load(account);
    if (rules && rules->count > 0) return rules;
    fprintf(stderr, "No rules found for %s.\n", account);
    mail_rules_free(rules);
    return NULL;
}

static int remove_rule(const char *account, MailRules *rules, const RuleArgs *a) {
    int found = find_rule(rules, a);
    if (found < 0) return -1;
    mail_rules_remove_at(rules, found);
    if (save_rules(account, rules) != 0) return -1;
    printf("Rule removed: \"%s\"\n", a->name);
    return 0;
}

/* rules remove --name <name> */
int cli_rules_remove(CliContext *c, const char *sub, int from) {
    RuleArgs a = { .action = 1 };
    const CliOpt opts[] = {
        { .name = "--action", .take = take_number, .take_arg = &a.action },
        { .name = "--name", .value = &a.name },
        { .name = NULL }
    };
    if (parse_rule(c, "rules remove", opts, from) != 0) return -1;
    if (!a.name || !a.name[0]) return usage("Error: --name is required for 'rules remove'.", sub);
    char account[256] = {0};
    if (cli_rules_account(c->account_arg, account, sizeof(account)) != 0) return -1;
    MailRules *rules = load_rules(account);
    if (!rules) return -1;
    int result = remove_rule(account, rules, &a);
    mail_rules_free(rules);
    return result;
}

/* ── edit ─────────────────────────────────────────────────────────────── */

static int has_patterns(const RuleArgs *a) {
    return a->if_from || a->if_subject || a->if_to || a->if_label;
}

static int changes_something(const RuleArgs *a) {
    return a->new_name || has_patterns(a) || a->when || a->add.count || a->rm.count ||
           a->move_folder || a->forward || a->state;
}

static int check_edit(const RuleArgs *a, const char *sub) {
    if (!a->name || !a->name[0])
        return usage("Error: --name is required for 'rules edit'.", sub);
    if (a->when) {
        if (has_patterns(a))
            return refuse("Error: --when cannot be combined with --if-*.");
        if (check_when(a->when) != 0) return -1;
    }
    if (!changes_something(a))
        return usage("Error: nothing to change for 'rules edit'.", sub);
    if (a->new_name && !a->new_name[0])
        return refuse("Error: --new-name must not be empty.");
    return 0;
}

/* The given conditions replace the whole condition. */
static void replace_condition(MailRule *r, const RuleArgs *a) {
    free(r->when);
    free(r->if_from);        free(r->if_subject);
    free(r->if_to);          free(r->if_label);
    free(r->if_not_from);    free(r->if_not_subject);
    free(r->if_not_to);      free(r->if_body);
    r->if_not_from = r->if_not_subject = r->if_not_to = r->if_body = NULL;
    r->if_age_gt = r->if_age_lt = 0;
    r->if_from    = dup_or_null(a->if_from);
    r->if_subject = dup_or_null(a->if_subject);
    r->if_to      = dup_or_null(a->if_to);
    r->if_label   = dup_or_null(a->if_label);
    r->when       = when_of(a);
}

static void change_rule(MailRule *r, const RuleArgs *a) {
    if (a->new_name) { free(r->name); r->name = strdup(a->new_name); }
    if (has_patterns(a) || a->when) replace_condition(r, a);
    if (a->forward) {
        free(r->then_forward_to);
        r->then_forward_to = a->forward[0] ? strdup(a->forward) : NULL;
    }
    if (a->state) r->disabled = a->state == 2;
    if (a->add.count) set_labels(r->then_add_label, &r->then_add_count, &a->add);
    if (a->rm.count) set_labels(r->then_rm_label, &r->then_rm_count, &a->rm);
    if (a->move_folder) {
        free(r->then_move_folder);
        r->then_move_folder = a->move_folder[0] ? strdup(a->move_folder) : NULL;
    }
}

static int edit_rule(const char *account, MailRules *rules, const RuleArgs *a) {
    int found = find_rule(rules, a);
    if (found < 0) return -1;
    if (a->new_name && strcmp(a->new_name, a->name) != 0 &&
        mail_rules_find(rules, a->new_name, a->action) >= 0) {
        fprintf(stderr, "Error: A rule named \"%s\" already exists.\n", a->new_name);
        return -1;
    }
    change_rule(&rules->rules[found], a);
    if (save_rules(account, rules) != 0) return -1;
    printf("Rule updated: \"%s\"\n", a->new_name ? a->new_name : a->name);
    return 0;
}

/* rules edit --name <name> [--new-name N] [conditions] [actions] */
int cli_rules_edit(CliContext *c, const char *sub, int from) {
    RuleArgs a = { .action = 1 };
    const CliOpt opts[] = {
        { .name = "--action", .take = take_number, .take_arg = &a.action },
        { .name = "--name", .value = &a.name },
        { .name = "--new-name", .value = &a.new_name },
        { .name = "--if-from", .value = &a.if_from },
        { .name = "--if-subject", .value = &a.if_subject },
        { .name = "--if-to", .value = &a.if_to },
        { .name = "--if-label", .value = &a.if_label },
        { .name = "--move-folder", .value = &a.move_folder },
        { .name = "--when", .value = &a.when },
        { .name = "--forward-to", .value = &a.forward },
        { .name = "--enable", .flag = &a.state, .set = 1 },
        { .name = "--disable", .flag = &a.state, .set = 2 },
        { .name = "--add-label", .take = take_label, .take_arg = &a.add },
        { .name = "--remove-label", .take = take_label, .take_arg = &a.rm },
        { .name = NULL }
    };
    if (parse_rule(c, "rules edit", opts, from) != 0 || check_edit(&a, sub) != 0) return -1;
    char account[256] = {0};
    if (cli_rules_account(c->account_arg, account, sizeof(account)) != 0) return -1;
    MailRules *rules = load_rules(account);
    if (!rules) return -1;
    int result = edit_rule(account, rules, &a);
    mail_rules_free(rules);
    return result;
}

/* ── copy, move (EMAIL-312) ───────────────────────────────────────────── */

static int copy_rule(const char *account, MailRules *rules, int found, const RuleArgs *a) {
    if (a->new_name && !a->new_name[0])
        return refuse("Error: --new-name must not be empty.");
    if (a->new_name && mail_rules_find(rules, a->new_name, a->action) >= 0) {
        fprintf(stderr, "Error: A rule named \"%s\" already exists.\n", a->new_name);
        return -1;
    }
    MailRule *cp = mail_rules_append(rules);
    if (!cp) return -1;
    mail_rule_clone(&rules->rules[found], cp);
    free(cp->name);
    cp->name = NULL;
    cp->name = a->new_name ? strdup(a->new_name) : mail_rules_copy_name(rules, a->name);
    for (int at = rules->count - 1; at > found + 1; at--) mail_rules_move(rules, at, -1);
    if (save_rules(account, rules) != 0) return -1;
    printf("Rule copied: \"%s\" as \"%s\" (place %d)\n", a->name,
           rules->rules[found + 1].name, found + 2);
    return 0;
}

static int move_rule(const char *account, MailRules *rules, int found, const RuleArgs *a) {
    if (a->to_pos > rules->count) {
        fprintf(stderr, "Error: --to %d is past the last rule (there are %d).\n",
                a->to_pos, rules->count);
        return -1;
    }
    int at = found;
    while (at < a->to_pos - 1) { mail_rules_move(rules, at, 1); at++; }
    while (at > a->to_pos - 1) { mail_rules_move(rules, at, -1); at--; }
    if (save_rules(account, rules) != 0) return -1;
    printf("Rule moved: \"%s\" is now rule %d\n", a->name, a->to_pos);
    return 0;
}

/* Find the rule of a copy or a move and do it. */
static int place_rule(CliContext *c, const RuleArgs *a,
                      int (*apply)(const char *, MailRules *, int, const RuleArgs *)) {
    char account[256] = {0};
    if (cli_rules_account(c->account_arg, account, sizeof(account)) != 0) return -1;
    MailRules *rules = mail_rules_load(account);
    int found = find_rule(rules, a);
    int result = found < 0 ? -1 : apply(account, rules, found, a);
    mail_rules_free(rules);
    return result;
}

/* rules copy --name N [--new-name X] */
int cli_rules_copy(CliContext *c, const char *sub, int from) {
    (void)sub;
    RuleArgs a = { .action = 1 };
    const CliOpt opts[] = {
        { .name = "--action", .take = take_number, .take_arg = &a.action },
        { .name = "--name", .value = &a.name },
        { .name = "--new-name", .value = &a.new_name },
        { .name = NULL }
    };
    if (parse_rule(c, "rules copy", opts, from) != 0) return -1;
    if (!a.name || !a.name[0]) return refuse("Error: --name is required for 'rules copy'.");
    return place_rule(c, &a, copy_rule);
}

/* rules move --name N --to POS */
int cli_rules_move(CliContext *c, const char *sub, int from) {
    (void)sub;
    RuleArgs a = { .action = 1 };
    const CliOpt opts[] = {
        { .name = "--action", .take = take_number, .take_arg = &a.action },
        { .name = "--name", .value = &a.name },
        { .name = "--to", .take = take_number, .take_arg = &a.to_pos },
        { .name = NULL }
    };
    if (parse_rule(c, "rules move", opts, from) != 0) return -1;
    if (!a.name || !a.name[0] || a.to_pos < 1)
        return refuse("Error: --name and --to (a place from 1) are required for 'rules move'.");
    return place_rule(c, &a, move_rule);
}
