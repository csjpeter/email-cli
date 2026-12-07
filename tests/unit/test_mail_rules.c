/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-04-23 */
/* Unit tests of the mail rules engine. */
#include "test_helpers.h"
#include "mail_rules.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* ── Helpers ─────────────────────────────────────────────────────── */

/** The time the ages of these tests are counted to: fixed, so the result never moves. */
#define TEST_NOW ((time_t)1800000000)

/* The rule calls with the facts spelled out, judged at TEST_NOW. */
#define T_FACTS(from, subject, to, labels, body, date) \
    (&(WhenFacts){ (from), (subject), (to), (labels), (body), (date), TEST_NOW })
#define t_rule_matches(r, from, subject, to, labels, body, date) \
    mail_rule_matches((r), T_FACTS(from, subject, to, labels, body, date))
#define t_rules_apply(r, from, subject, to, labels, body, date, a, ac, d, dc) \
    mail_rules_apply((r), T_FACTS(from, subject, to, labels, body, date), a, ac, d, dc)
#define t_rules_apply_ex(r, from, subject, to, labels, body, date, a, ac, d, dc, mv) \
    mail_rules_apply_ex((r), T_FACTS(from, subject, to, labels, body, date), a, ac, d, dc, mv)
#define t_rules_apply_trace(r, from, subject, to, labels, body, date, a, ac, d, dc, mv, idx, max) \
    mail_rules_apply_trace((r), T_FACTS(from, subject, to, labels, body, date), a, ac, d, dc, mv, idx, max)

static MailRules *make_rules(void) {
    return calloc(1, sizeof(MailRules));
}

static MailRule *add_rule(MailRules *r, const char *name) {
    if (r->count >= r->cap) {
        int nc = r->cap ? r->cap * 2 : 4;
        MailRule *tmp = realloc(r->rules, (size_t)nc * sizeof(MailRule));
        if (!tmp) return NULL;
        r->rules = tmp;
        r->cap   = nc;
    }
    MailRule *rule = &r->rules[r->count++];
    memset(rule, 0, sizeof(*rule));
    rule->name = strdup(name);
    return rule;
}

/* ── Tests ───────────────────────────────────────────────────────── */

/* ── EMAIL-314: rule validation ───────────────────────────────────── */

static MailRules *parse_one(const char *body) {
    char text[2048];
    snprintf(text, sizeof(text), "[rule \"R\"]\n%s\nthen-remove-label = INBOX\n", body);
    return mail_rules_parse_text(text);
}

static int never_fires(const MailRules *r) {
    char **a = NULL, **d = NULL;
    int ac = 0, dc = 0;
    int n = t_rules_apply(r, "x@y.org", "s", "me@z.org", "INBOX", "b", 0, &a, &ac, &d, &dc);
    for (int i = 0; i < ac; i++) free(a[i]);
    for (int i = 0; i < dc; i++) free(d[i]);
    free(a); free(d);
    return n == 0 && dc == 0;
}

static void test_314_bad_rules_have_errors_and_never_fire(void) {
    static const char *const bad[] = {
        "if-from =", "when =", "when = from:", "when = from:\"\"",
        "if-form = x@y", "when = from:*x* andd", "when = ((from:*x*",
        "then-add-label =", "", "bogus line",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        MailRules *r = parse_one(bad[i]);
        ASSERT(r && r->count == 1, "314.1 the rule is parsed");
        ASSERT(r->rules[0].error != NULL, bad[i]);
        ASSERT(never_fires(r), "314.2 a rule with an error touches no mail");
        mail_rules_free(r);
    }
}

static void test_314_error_names_the_line(void) {
    MailRules *r = mail_rules_parse_text("[rule \"R\"]\nwhen = from:*x*\nif-form = x@y\n");
    ASSERT(r && r->rules[0].error && r->rules[0].line == 3, "314.3 the line of the unknown key");
    ASSERT(strstr(r->rules[0].error, "if-form") != NULL, "314.4 the error names the key");
    ASSERT(mail_rules_error_count(r) == 1, "314.5 one error counted");
    char *buf = NULL; size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    ASSERT(mail_rules_report_errors(fp, "acc", r) == 1, "314.6 one error reported");
    fclose(fp);
    ASSERT(buf && strstr(buf, "line 3") && strstr(buf, "acc"), "314.7 the report names account and line");
    free(buf);
    mail_rules_free(r);
}

static void test_314_when_all_is_explicit_match_all(void) {
    MailRules *r = parse_one("when = all");
    ASSERT(r && r->rules[0].error == NULL, "314.8 'when = all' is valid");
    char **a = NULL, **d = NULL;
    int ac = 0, dc = 0;
    ASSERT(t_rules_apply(r, "x@y.org", "s", "t", "", "b", 0, &a, &ac, &d, &dc) == 1,
           "314.9 'when = all' fires");
    for (int i = 0; i < dc; i++) free(d[i]);
    free(a); free(d);
    mail_rules_free(r);
    r = parse_one("");
    ASSERT(r && r->rules[0].error && strstr(r->rules[0].error, "when = all"),
           "314.10 no condition: the error says how to match everything");
    mail_rules_free(r);
}

static void test_314_valid_rules_and_label_limit(void) {
    MailRules *r = parse_one("if-from = *@github.com");
    ASSERT(r && r->rules[0].error == NULL, "314.11 a legacy flat condition is valid");
    mail_rules_free(r);
    char body[2048] = "when = from:*x*\n";
    for (int i = 0; i < 33; i++) strcat(body, "then-add-label = L\n");
    r = parse_one(body);
    ASSERT(r && r->rules[0].error && strstr(r->rules[0].error, "more than"),
           "314.12 more than 32 labels is an error");
    mail_rules_free(r);
}

static void test_glob_match_basic(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "GitHub");
    rule->if_from = strdup("*@github.com");
    rule->then_add_label[rule->then_add_count++] = strdup("GitHub");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;
    int fired = t_rules_apply(r,
                                  "noreply@github.com", "PR review", NULL, "INBOX",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "rule should fire for *@github.com");
    ASSERT(ac == 1,    "should add 1 label");
    ASSERT(strcmp(add[0], "GitHub") == 0, "added label should be GitHub");
    ASSERT(rc2 == 0,   "should remove 0 labels");

    for (int i = 0; i < ac; i++) free(add[i]);
    free(add);
    mail_rules_free(r);
}

static void test_glob_no_match(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "GitHub");
    rule->if_from = strdup("*@github.com");
    rule->then_add_label[rule->then_add_count++] = strdup("GitHub");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;
    int fired = t_rules_apply(r,
                                  "user@example.com", "Hello", NULL, "INBOX",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "rule should NOT fire for non-github address");
    ASSERT(ac == 0,    "should add 0 labels");

    mail_rules_free(r);
}

static void test_subject_glob(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Invoices");
    rule->if_subject = strdup("*invoice*");
    rule->then_add_label[rule->then_add_count++] = strdup("Invoices");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;
    int fired = t_rules_apply(r,
                                  "billing@acme.com", "Invoice April 2026", NULL, "",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "subject glob should match 'Invoice April 2026'");
    ASSERT(ac == 1,    "should add Invoices label");

    for (int i = 0; i < ac; i++) free(add[i]);
    free(add);
    mail_rules_free(r);
}

static void test_case_insensitive(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "CI");
    rule->if_from = strdup("*@GITHUB.COM");
    rule->then_add_label[rule->then_add_count++] = strdup("CI");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;
    int fired = t_rules_apply(r,
                                  "noreply@github.com", "PR", NULL, "",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "glob match should be case-insensitive");

    for (int i = 0; i < ac; i++) free(add[i]);
    free(add);
    mail_rules_free(r);
}

static void test_remove_label(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Archive marketing");
    rule->if_from = strdup("*@marketing.example.com");
    rule->then_add_label[rule->then_add_count++]  = strdup("_spam");
    rule->then_rm_label[rule->then_rm_count++]    = strdup("INBOX");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;
    int fired = t_rules_apply(r,
                                  "promo@marketing.example.com", "Big Sale!", NULL,
                                  "INBOX,UNREAD",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "rule should fire");
    ASSERT(ac == 1 && strcmp(add[0], "_spam") == 0, "should add _spam");
    ASSERT(rc2 == 1 && strcmp(rm[0], "INBOX") == 0, "should remove INBOX");

    for (int i = 0; i < ac; i++) free(add[i]);
    for (int i = 0; i < rc2; i++) free(rm[i]);
    free(add); free(rm);
    mail_rules_free(r);
}

static void test_multiple_rules_chained(void) {
    /* Rule 1: if from @acme.com → add Client
     * Rule 2: if-label=Client  → add Priority, remove INBOX  */
    MailRules *r = make_rules();

    MailRule *r1 = add_rule(r, "Acme");
    r1->if_from = strdup("*@acme.com");
    r1->then_add_label[r1->then_add_count++] = strdup("Client");

    MailRule *r2 = add_rule(r, "Priority");
    r2->if_label = strdup("Client");
    r2->then_add_label[r2->then_add_count++] = strdup("Priority");
    r2->then_rm_label[r2->then_rm_count++]   = strdup("INBOX");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;
    int fired = t_rules_apply(r,
                                  "ceo@acme.com", "Quarterly results", NULL, "INBOX",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 2,   "both rules should fire");
    ASSERT(ac == 2,      "should add Client and Priority");
    ASSERT(rc2 == 1,     "should remove INBOX");

    int has_client = 0, has_priority = 0;
    for (int i = 0; i < ac; i++) {
        if (strcmp(add[i], "Client")   == 0) has_client   = 1;
        if (strcmp(add[i], "Priority") == 0) has_priority = 1;
        free(add[i]);
    }
    ASSERT(has_client,   "Client label should be added");
    ASSERT(has_priority, "Priority label should be added");
    for (int i = 0; i < rc2; i++) free(rm[i]);
    free(add); free(rm);
    mail_rules_free(r);
}

static void test_no_rules(void) {
    MailRules *r = make_rules();
    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;
    int fired = t_rules_apply(r, "x@y.com", "Hi", NULL, "",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "empty rule set fires 0 rules");
    mail_rules_free(r);
}

static void test_no_condition_matches_all(void) {
    /* Rule with no conditions should match any message */
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Catchall");
    rule->then_add_label[rule->then_add_count++] = strdup("Processed");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;
    int fired = t_rules_apply(r, "any@example.com", "Whatever", NULL, "",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "rule with no conditions should always fire");
    ASSERT(ac == 1,    "should add Processed label");

    for (int i = 0; i < ac; i++) free(add[i]);
    free(add);
    mail_rules_free(r);
}

static void test_body_condition(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Newsletter");
    rule->if_body = strdup("*unsubscribe*");
    rule->then_add_label[rule->then_add_count++] = strdup("Newsletter");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;

    int fired = t_rules_apply(r, "news@example.com", "Weekly", NULL, "",
                                  "Please unsubscribe here if needed", (time_t)0,
                                  &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "if-body should match");
    ASSERT(ac == 1,    "should add Newsletter label");
    for (int i = 0; i < ac; i++) free(add[i]);
    free(add); free(rm); add = NULL; rm = NULL; ac = 0; rc2 = 0;

    fired = t_rules_apply(r, "news@example.com", "Weekly", NULL, "",
                              "Hello world", (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "if-body should not match");

    fired = t_rules_apply(r, "news@example.com", "Weekly", NULL, "",
                              NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "if-body with NULL body should not fire");

    mail_rules_free(r);
}

static void test_age_condition(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Old");
    rule->if_age_gt = 30;
    rule->then_add_label[rule->then_add_count++] = strdup("Old");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;

    time_t now     = TEST_NOW;
    time_t recent  = now - (1  * 86400);
    time_t old_msg = now - (60 * 86400);

    int fired = t_rules_apply(r, "x@y.com", "Hi", NULL, "",
                                  NULL, recent, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "if-age-gt=30 should not fire for 1-day-old message");

    fired = t_rules_apply(r, "x@y.com", "Hi", NULL, "",
                              NULL, old_msg, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "if-age-gt=30 should fire for 60-day-old message");
    for (int i = 0; i < ac; i++) free(add[i]);
    free(add); free(rm); add = NULL; rm = NULL; ac = 0; rc2 = 0;

    fired = t_rules_apply(r, "x@y.com", "Hi", NULL, "",
                              NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "if-age-gt with unknown date should fire (age check skipped)");
    for (int i = 0; i < ac; i++) free(add[i]);
    free(add); free(rm);

    mail_rules_free(r);
}

static void test_age_lt_condition(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Recent");
    rule->if_age_lt = 7;
    rule->then_add_label[rule->then_add_count++] = strdup("Recent");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;

    time_t now     = TEST_NOW;
    time_t new_msg = now - (1  * 86400);
    time_t old_msg = now - (30 * 86400);

    int fired = t_rules_apply(r, "x@y.com", "Hi", NULL, "",
                                  NULL, new_msg, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "if-age-lt=7 should fire for 1-day-old message");
    for (int i = 0; i < ac; i++) free(add[i]);
    free(add); free(rm); add = NULL; rm = NULL; ac = 0; rc2 = 0;

    fired = t_rules_apply(r, "x@y.com", "Hi", NULL, "",
                              NULL, old_msg, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "if-age-lt=7 should not fire for 30-day-old message");

    mail_rules_free(r);
}

static void test_negation_if_not_from(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Not spam");
    rule->if_not_from = strdup("*@spam.example.com*");
    rule->then_add_label[rule->then_add_count++] = strdup("Legit");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;

    /* Should NOT match spam sender */
    int fired = t_rules_apply(r, "bad@spam.example.com", "Hi", NULL, "",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "if-not-from should reject matching sender");

    /* Should match non-spam sender */
    fired = t_rules_apply(r, "good@legit.example.com", "Hi", NULL, "",
                              NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "if-not-from should pass non-matching sender");
    ASSERT(ac == 1,    "should add Legit label");
    for (int i = 0; i < ac; i++) free(add[i]);
    free(add); free(rm);
    mail_rules_free(r);
}

static void test_negation_if_not_subject(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Not newsletter");
    rule->if_not_subject = strdup("*newsletter*");
    rule->then_add_label[rule->then_add_count++] = strdup("Regular");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;

    int fired = t_rules_apply(r, "x@y.com", "Weekly newsletter digest", NULL, "",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "if-not-subject should reject matching subject");

    fired = t_rules_apply(r, "x@y.com", "Hello world", NULL, "",
                              NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "if-not-subject should pass non-matching subject");
    for (int i = 0; i < ac; i++) free(add[i]);
    free(add); free(rm);
    mail_rules_free(r);
}

static void test_negation_combined_with_positive(void) {
    /* if-from = *@legit.com AND if-not-subject = *spam* */
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Legit non-spam");
    rule->if_from        = strdup("*@legit.com*");
    rule->if_not_subject = strdup("*spam*");
    rule->then_add_label[rule->then_add_count++] = strdup("OK");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;

    /* Matches: legit domain, non-spam subject */
    int fired = t_rules_apply(r, "user@legit.com", "Hello", NULL, "",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "positive+negation: should match");
    for (int i = 0; i < ac; i++) free(add[i]);
    free(add); free(rm); add = NULL; rm = NULL; ac = 0; rc2 = 0;

    /* Fails positive: wrong domain */
    fired = t_rules_apply(r, "user@other.com", "Hello", NULL, "",
                              NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "positive+negation: wrong domain should not match");

    /* Fails negation: spam subject */
    fired = t_rules_apply(r, "user@legit.com", "Big spam offer", NULL, "",
                              NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "positive+negation: spam subject should not match");
    mail_rules_free(r);
}

static void test_load_utf7_folder_name(void) {
    /* Write a temp rules.ini with a then-move-folder in IMAP modified UTF-7 */
    char tmppath[PATH_MAX];
    snprintf(tmppath, sizeof(tmppath), "%s/test-mail-rules-XXXXXX", test_scratch_dir());
    int fd = mkstemp(tmppath);
    ASSERT(fd >= 0, "utf7 load: mkstemp failed");
    const char *ini =
        "[rule \"hivataos\"]\n"
        "if-from = *@gov.hu*\n"
        /* "hivatalos és pénzügy" in IMAP modified UTF-7 */
        "then-move-folder = hivatalos &AOk-s p&AOk-nz&APw-gy\n";
    ssize_t written = write(fd, ini, strlen(ini));
    (void)written;
    close(fd);

    MailRules *r = mail_rules_load_path(tmppath);
    unlink(tmppath);
    ASSERT(r != NULL, "utf7 load: load_path returned NULL");
    ASSERT(r->count == 1, "utf7 load: expected 1 rule");
    ASSERT(r->rules[0].then_move_folder != NULL, "utf7 load: then_move_folder is NULL");
    /* é = U+00E9 = C3 A9; ü = U+00FC = C3 BC */
    ASSERT(strcmp(r->rules[0].then_move_folder,
                  "hivatalos \xC3\xA9s p\xC3\xA9nz\xC3\xBCgy") == 0,
           "utf7 load: then_move_folder not decoded to UTF-8");
    mail_rules_free(r);
}

static void test_rules_parse_file_features(void) {
    /* Rules file with unnamed rule, when=, then-add/remove-label, then-forward-to */
    char tmppath[PATH_MAX];
    snprintf(tmppath, sizeof(tmppath), "%s/test-mail-rules-features-XXXXXX", test_scratch_dir());
    int fd = mkstemp(tmppath);
    ASSERT(fd >= 0, "parse features: mkstemp failed");

    const char *ini =
        "[rule]\n"
        "when = from:*@test.com\n"
        "then-add-label    = TestLabel\n"
        "then-remove-label = INBOX\n"
        "then-forward-to   = fwd@example.com\n";
    ssize_t w = write(fd, ini, strlen(ini)); (void)w;
    close(fd);

    MailRules *r = mail_rules_load_path(tmppath);
    unlink(tmppath);

    ASSERT(r != NULL, "parse features: load returned non-NULL");
    ASSERT(r->count == 1, "parse features: 1 rule loaded");
    ASSERT(r->rules[0].name != NULL, "parse features: name not NULL");
    ASSERT(strcmp(r->rules[0].name, "(unnamed)") == 0, "parse features: unnamed rule name");
    ASSERT(r->rules[0].when != NULL, "parse features: when set");
    ASSERT(strcmp(r->rules[0].when, "from:*@test.com") == 0, "parse features: when value");
    ASSERT(r->rules[0].then_add_count == 1, "parse features: then_add_count=1");
    ASSERT(strcmp(r->rules[0].then_add_label[0], "TestLabel") == 0, "parse features: then_add_label");
    ASSERT(r->rules[0].then_rm_count == 1, "parse features: then_rm_count=1");
    ASSERT(strcmp(r->rules[0].then_rm_label[0], "INBOX") == 0, "parse features: then_rm_label");
    ASSERT(r->rules[0].then_forward_to != NULL, "parse features: then_forward_to set");
    ASSERT(strcmp(r->rules[0].then_forward_to, "fwd@example.com") == 0,
           "parse features: then_forward_to value");
    mail_rules_free(r);
}

static void test_rules_space_in_glob_fires(void) {
    /* EMAIL-45: both spellings of a subject glob with a space must fire */
    char tmppath[PATH_MAX];
    snprintf(tmppath, sizeof(tmppath), "%s/test-mail-rules-space-XXXXXX", test_scratch_dir());
    int fd = mkstemp(tmppath);
    ASSERT(fd >= 0, "space glob: mkstemp failed");
    const char *ini =
        "[rule \"flat\"]\n"
        "if-subject = *Message 1*\n"
        "then-add-label = L1\n"
        "[rule \"quoted\"]\n"
        "when = subject:\"*Message 1*\"\n"
        "then-add-label = L2\n";
    ssize_t w = write(fd, ini, strlen(ini)); (void)w;
    close(fd);
    MailRules *r = mail_rules_load_path(tmppath);
    unlink(tmppath);
    ASSERT(r != NULL && r->count == 2, "space glob: 2 rules loaded");
    if (r && r->count == 2) {
        ASSERT(t_rule_matches(&r->rules[0], "a@x", "Message 1", "", "", NULL, 0) == 1,
               "space glob: if-subject = *Message 1* fires");
        ASSERT(t_rule_matches(&r->rules[1], "a@x", "Message 1", "", "", NULL, 0) == 1,
               "space glob: when = subject:\"*Message 1*\" fires");
        ASSERT(t_rule_matches(&r->rules[0], "a@x", "Message 2", "", "", NULL, 0) == 0,
               "space glob: flat rule does not match another subject");
    }
    mail_rules_free(r);
}

static void test_rules_when_expression(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "When test");
    rule->when = strdup("from:*@corp.com");
    rule->then_add_label[rule->then_add_count++] = strdup("Corp");

    char **add = NULL, **rm = NULL;
    int ac = 0, rc2 = 0;

    int fired = t_rules_apply(r, "boss@corp.com", "Hello", NULL, "",
                                  NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 1, "when expr: fires for matching from");
    ASSERT(ac == 1, "when expr: adds 1 label");
    for (int i = 0; i < ac; i++) free(add[i]);
    free(add); free(rm); add = NULL; rm = NULL; ac = 0; rc2 = 0;

    fired = t_rules_apply(r, "other@example.com", "Hi", NULL, "",
                              NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "when expr: does not fire for non-matching from");

    /* Invalid when expression → rule skipped */
    free(rule->when);
    rule->when = strdup("!!!invalid!!!");
    fired = t_rules_apply(r, "boss@corp.com", "Hello", NULL, "",
                              NULL, (time_t)0, &add, &ac, &rm, &rc2);
    ASSERT(fired == 0, "when expr: invalid expr → rule skipped");

    mail_rules_free(r);
}

static void test_rules_then_move_folder(void) {
    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Move Rule");
    rule->if_from = strdup("*@move.test");
    rule->then_move_folder = strdup("Processed");

    char **add = NULL, **rm = NULL;
    char *move_folder = NULL;
    int ac = 0, rc2 = 0;

    int fired = t_rules_apply_ex(r, "x@move.test", "Msg", NULL, "",
                                     NULL, (time_t)0, &add, &ac, &rm, &rc2,
                                     &move_folder);
    ASSERT(fired == 1, "move_folder rule: fired");
    ASSERT(move_folder != NULL, "move_folder rule: move_folder set");
    if (move_folder)
        ASSERT(strcmp(move_folder, "Processed") == 0, "move_folder rule: value");
    free(move_folder);
    mail_rules_free(r);
}

static void test_rules_save_load_account(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    setenv("HOME", TP("email-cli-rules-acct-test"), 1);
    unsetenv("XDG_CONFIG_HOME");

    MailRules *r = make_rules();
    MailRule  *rule = add_rule(r, "Save Rule");
    rule->if_from = strdup("*@save.test");
    rule->when    = strdup("from:*@save.test");
    rule->then_add_label[rule->then_add_count++] = strdup("Saved");
    rule->then_rm_label[rule->then_rm_count++]   = strdup("INBOX");
    rule->then_move_folder = strdup("Archive");

    int rc = mail_rules_save("save-test@save.test", r);
    ASSERT(rc == 0, "rules_save: returns 0");
    mail_rules_free(r);

    MailRules *loaded = mail_rules_load("save-test@save.test");
    ASSERT(loaded != NULL, "rules_load: not NULL");
    if (loaded) {
        ASSERT(loaded->count == 1, "rules_load: count=1");
        ASSERT(loaded->rules[0].when != NULL, "rules_load: when set");
        if (loaded->rules[0].when)
            ASSERT(strcmp(loaded->rules[0].when, "from:*@save.test") == 0,
                   "rules_load: when value");
        ASSERT(loaded->rules[0].then_add_count == 1, "rules_load: then_add_count");
        ASSERT(loaded->rules[0].then_rm_count  == 1, "rules_load: then_rm_count");
        ASSERT(loaded->rules[0].then_move_folder != NULL, "rules_load: move_folder");
        mail_rules_free(loaded);
    }

    /* Load non-existent account → NULL */
    MailRules *miss = mail_rules_load("nobody@nowhere.invalid");
    ASSERT(miss == NULL, "rules_load: missing account returns NULL");

    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
}

/* EMAIL-316: rules.ini keeps long lines, refuses injection, round-trips folders, saves atomically */
static void test_316_save_load_roundtrip(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    setenv("HOME", TP("email-cli-rules-316-test"), 1);
    unsetenv("XDG_CONFIG_HOME");

    /* a 2000-byte when expression */
    char when[2048] = "subject:";
    size_t n = strlen(when);
    memset(when + n, 'a', 1992);
    when[n + 1992] = '\0';

    MailRules *r = make_rules();
    MailRule *rule = add_rule(r, "Long");
    rule->when = strdup(when);
    rule->then_move_folder = strdup("R&D Team");
    ASSERT(mail_rules_save("rt@316.test", r) == 0, "316: save");
    ASSERT(mail_rules_save("rt@316.test", r) == 0, "316: second save");
    mail_rules_free(r);

    MailRules *l = mail_rules_load("rt@316.test");
    ASSERT(l && l->count == 1, "316: one rule loaded");
    if (l && l->count == 1) {
        ASSERT(l->rules[0].when && strcmp(l->rules[0].when, when) == 0, "316: long when intact");
        ASSERT(!l->rules[0].error, "316: no error on long line");
        ASSERT(l->rules[0].then_move_folder &&
               strcmp(l->rules[0].then_move_folder, "R&D Team") == 0, "316: folder round trip");
        ASSERT(mail_rules_save("rt@316.test", l) == 0, "316: resave loaded");
    }
    mail_rules_free(l);
    l = mail_rules_load("rt@316.test");
    ASSERT(l && l->count == 1 && l->rules[0].then_move_folder &&
           strcmp(l->rules[0].then_move_folder, "R&D Team") == 0, "316: folder unchanged after resave");
    mail_rules_free(l);

    char path[512];
    snprintf(path, sizeof(path), "%s/.config/email-cli/accounts/rt@316.test/rules.ini.tmp", getenv("HOME"));
    ASSERT(access(path, F_OK) != 0, "316: no temp file left");

    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
}

static void test_316_injection_refused(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    setenv("HOME", TP("email-cli-rules-316b-test"), 1);
    unsetenv("XDG_CONFIG_HOME");

    MailRules *r = make_rules();
    MailRule *rule = add_rule(r, "a\"b");
    rule->when = strdup("from:x");
    ASSERT(mail_rules_save("inj@316.test", r) != 0, "316: quote in name refused");
    mail_rules_free(r);

    r = make_rules();
    rule = add_rule(r, "Ok");
    rule->when = strdup("from:x");
    rule->then_add_label[rule->then_add_count++] = strdup("Foo\nthen-move-folder = Trash");
    ASSERT(mail_rules_save("inj@316.test", r) != 0, "316: newline in label refused");
    ASSERT(mail_rules_load("inj@316.test") == NULL, "316: nothing written on refusal");
    mail_rules_free(r);

    MailRules *p = mail_rules_parse_text("[rule \"x\"]\nwhen = from:a\r\n");
    ASSERT(p && p->count == 1 && !p->rules[0].error, "316: trailing CR is a line end");
    mail_rules_free(p);
    p = mail_rules_parse_text("[rule \"x\"]\nwhen = from:a\rthen-move-folder = Trash\n");
    ASSERT(p && p->count == 1 && p->rules[0].error, "316: inner CR is an error");
    mail_rules_free(p);

    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
}

static void test_rules_find_by_name_and_action(void) {
    MailRules *r = make_rules();
    add_rule(r, "x")->action_index = 0;
    add_rule(r, "x")->action_index = 2;
    add_rule(r, "y");
    ASSERT(mail_rules_find(r, "x", 0) == 0, "find: action 0 is the default group");
    ASSERT(mail_rules_find(r, "x", 1) == 0, "find: action 1 is the default group");
    ASSERT(mail_rules_find(r, "x", 2) == 1, "find: action 2 hits the second rule");
    ASSERT(mail_rules_find(r, "x", 3) == -1, "find: unknown action");
    ASSERT(mail_rules_find(r, "nope", 1) == -1, "find: unknown name");
    mail_rules_free(r);
}

static void test_rules_save_refuses_duplicates(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    setenv("HOME", TP("email-cli-rules-dup-test"), 1);
    unsetenv("XDG_CONFIG_HOME");

    MailRules *r = make_rules();
    add_rule(r, "dup");
    add_rule(r, "dup");
    ASSERT(mail_rules_save("dup@save.test", r) != 0, "save: duplicate (name, action) refused");
    ASSERT(mail_rules_load("dup@save.test") == NULL, "save: nothing written on refusal");
    r->rules[1].action_index = 2;
    ASSERT(mail_rules_save("dup@save.test", r) == 0, "save: same name, other action is fine");
    mail_rules_free(r);

    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
}

static void test_rules_history_pairs_action_group(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    char *old_data = getenv("XDG_DATA_HOME");
    setenv("HOME", TP("email-cli-rules-hist-test"), 1);
    unsetenv("XDG_CONFIG_HOME");
    unsetenv("XDG_DATA_HOME");

    MailRules *r = make_rules();
    add_rule(r, "x")->when = strdup("from:one@h.test");
    MailRule *b = add_rule(r, "x");
    b->action_index = 2;
    b->when = strdup("from:two@h.test");
    ASSERT(mail_rules_save("hist@save.test", r) == 0, "history: save");
    free(r->rules[1].when);
    r->rules[1].when = strdup("from:three@h.test");
    ASSERT(mail_rules_save("hist@save.test", r) == 0, "history: edit of group 2 saved");
    mail_rules_free(r);

    MailRules *l = mail_rules_load("hist@save.test");
    ASSERT(l && l->count == 2, "history: both rules kept");
    if (l) {
        ASSERT(strcmp(l->rules[0].when, "from:one@h.test") == 0, "history: rule 1 untouched");
        ASSERT(l->rules[1].action_index == 2, "history: action index kept");
        mail_rules_free(l);
    }

    char path[1024];
    snprintf(path, sizeof(path), "%s/.local/share/email-cli/history.tsv", getenv("HOME"));
    FILE *fp = fopen(path, "r");
    ASSERT(fp != NULL, "history: file exists");
    if (fp) {
        char line[4096];
        int edit2 = 0, edit1 = 0;
        while (fgets(line, sizeof(line), fp)) {
            if (strstr(line, "rule x action 2") && strstr(line, "edit")
                && strstr(line, "two@h.test") && strstr(line, "three@h.test")) edit2 = 1;
            if (strstr(line, "rule x\t") && strstr(line, "edit")
                && strstr(line, "three@h.test")) edit1 = 1;
        }
        fclose(fp);
        ASSERT(edit2, "history: the edit of group 2 is recorded as group 2 text to group 2 text");
        ASSERT(!edit1, "history: the edit is not paired with rule 1");
    }

    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
    if (old_data) setenv("XDG_DATA_HOME", old_data, 1);
}

/* EMAIL-318: add and remove of one label resolve in rule order. */
static void test_318_add_remove_resolved_in_rule_order(void) {
    MailRules *r = mail_rules_parse_text(
        "[rule \"A\"]\nif-from = *@y.org\nthen-add-label = X\nthen-add-label = KEEP\n"
        "[rule \"B\"]\nif-from = *@y.org\nthen-remove-label = X\n"
        "[rule \"C\"]\nif-from = *@y.org\nthen-remove-label = G\n"
        "[rule \"D\"]\nif-from = *@y.org\nthen-add-label = G\n");
    ASSERT(r != NULL, "318: rules parse");
    char **a = NULL, **d = NULL;
    int ac = 0, dc = 0;
    int n = t_rules_apply(r, "x@y.org", "s", "t", "", "b", 0, &a, &ac, &d, &dc);
    ASSERT(n == 4, "318: all four rules fired");
    int add_x = 0, rm_x = 0, add_g = 0, rm_g = 0, keep = 0;
    for (int i = 0; i < ac; i++) {
        if (!strcmp(a[i], "X")) add_x = 1;
        if (!strcmp(a[i], "G")) add_g = 1;
        if (!strcmp(a[i], "KEEP")) keep = 1;
    }
    for (int i = 0; i < dc; i++) {
        if (!strcmp(d[i], "X")) rm_x = 1;
        if (!strcmp(d[i], "G")) rm_g = 1;
    }
    ASSERT(!add_x && rm_x, "318: add then remove: only the remove stays");
    ASSERT(add_g && !rm_g, "318: remove then add: only the add stays");
    ASSERT(keep, "318: other labels untouched");
    for (int i = 0; i < ac; i++) free(a[i]);
    for (int i = 0; i < dc; i++) free(d[i]);
    free(a); free(d);
    mail_rules_free(r);
}

/* ── EMAIL-313: display names, body, age, chained labels, context ─── */

static int fire_ctx(MailRules *r, const MailMsgCtx *c, const char *labels,
                    char ***a, int *ac, char ***d, int *dc) {
    return mail_rules_apply_ctx(r, c, labels, a, ac, d, dc, NULL);
}

static void free_lists(char **a, int ac, char **d, int dc) {
    for (int i = 0; i < ac; i++) free(a[i]);
    for (int i = 0; i < dc; i++) free(d[i]);
    free(a); free(d);
}

static void test_313_display_name_from_and_to(void) {
    MailRules *r = mail_rules_parse_text(
        "[rule \"G\"]\nif-from = *@github.com\nif-to = *@me.org\nthen-add-label = GH\n"
        "[rule \"W\"]\nwhen = from:*@github.com and !to:*@other.org\nthen-add-label = W\n");
    ASSERT(r && r->count == 2, "313: rules parsed");
    char **a = NULL, **d = NULL; int ac = 0, dc = 0;
    int n = t_rules_apply(r, "GitHub <noreply@github.com>", "s",
                             "Me <x@me.org>, Bob <b@z.org>", "", NULL, 0, &a, &ac, &d, &dc);
    ASSERT(n == 2 && ac == 2, "313: a display-name From/To matches the address pattern (flat and when)");
    free_lists(a, ac, d, dc);
    n = t_rules_apply(r, "Mallory <m@evil.org>", "s", "x@me.org", "", NULL, 0, &a, &ac, &d, &dc);
    ASSERT(n == 0, "313: another sender does not match");
    free_lists(a, ac, d, dc);
    n = t_rules_apply(r, "noreply@github.com", "s", "b@z.org", "", NULL, 0, &a, &ac, &d, &dc);
    ASSERT(n == 1 && ac == 1, "313: a bare address still matches; to is checked on its own");
    free_lists(a, ac, d, dc);
    mail_rules_free(r);
}

static void test_313_body_and_age_from_raw_message(void) {
    MailRules *r = mail_rules_parse_text(
        "[rule \"B\"]\nwhen = body:*invoice*\nthen-add-label = INV\n"
        "[rule \"O\"]\nwhen = age-gt:30\nthen-add-label = OLD\n"
        "[rule \"N\"]\nwhen = age-lt:30\nthen-add-label = NEW\n");
    ASSERT(r && r->count == 3, "313: rules parsed");
    const char *old_msg =
        "From: Shop <s@shop.org>\r\nTo: me@x.org\r\nSubject: Hi\r\n"
        "Date: Tue, 10 Mar 2020 15:07:40 +0000\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n\r\nYour invoice is attached.\r\n";
    MailMsgCtx c;
    mail_msg_ctx_from_raw(&c, old_msg, TEST_NOW);
    ASSERT(c.date > 0 && c.body && strstr(c.body, "invoice"), "313: the context has the body and the date");
    ASSERT(c.from && strstr(c.from, "Shop"), "313: the context has the From header");
    char **a = NULL, **d = NULL; int ac = 0, dc = 0;
    int n = fire_ctx(r, &c, "", &a, &ac, &d, &dc);
    ASSERT(n == 2 && ac == 2, "313: body and age-gt fire on an old invoice, age-lt does not");
    int inv = 0, old = 0;
    for (int i = 0; i < ac; i++) { inv |= !strcmp(a[i], "INV"); old |= !strcmp(a[i], "OLD"); }
    ASSERT(inv && old, "313: the labels are INV and OLD");
    free_lists(a, ac, d, dc);
    mail_msg_ctx_free(&c);
    mail_rules_free(r);
}

static void test_313_chained_labels_in_rule_order(void) {
    MailRules *r = mail_rules_parse_text(
        "[rule \"A\"]\nwhen = from:*\nthen-add-label = Work\nthen-remove-label = Inbox\n"
        "[rule \"B\"]\nwhen = label:work\nthen-add-label = Seen\n"
        "[rule \"C\"]\nwhen = label:inbox\nthen-add-label = StillInbox\n"
        "[rule \"D\"]\nwhen = from:*\nthen-remove-label = Work\n");
    ASSERT(r && r->count == 4, "313: rules parsed");
    char **a = NULL, **d = NULL; int ac = 0, dc = 0;
    int n = t_rules_apply(r, "x@y.org", "s", "me@z.org", "INBOX", NULL, 0, &a, &ac, &d, &dc);
    ASSERT(n == 3, "313: B sees A's add (case-insensitive), C no longer sees the removed Inbox");
    int has_work = 0, has_seen = 0;
    for (int i = 0; i < ac; i++) { has_work |= !strcmp(a[i], "Work"); has_seen |= !strcmp(a[i], "Seen"); }
    ASSERT(!has_work && has_seen, "313: a label a later rule removes is no longer in the net add list");
    int rm_work = 0, rm_inbox = 0;
    for (int i = 0; i < dc; i++) { rm_work |= !strcmp(d[i], "Work"); rm_inbox |= !strcasecmp(d[i], "inbox"); }
    ASSERT(rm_work && rm_inbox, "313: the removals are listed");
    free_lists(a, ac, d, dc);
    mail_rules_free(r);
}

/* ── EMAIL-312: on/off, trace, summary, editing helpers ───────────────── */

static void test_312_disabled_rule_never_fires_and_roundtrips(void) {
    MailRules *r = mail_rules_parse_text(
        "[rule \"Off\"]\nenabled = no\nwhen = from:*@x.org\nthen-add-label = X\n"
        "[rule \"On\"]\nenabled = yes\nwhen = from:*@x.org\nthen-add-label = Y\n");
    ASSERT(r && r->count == 2, "enabled: two rules");
    ASSERT(r->rules[0].disabled == 1 && !r->rules[0].error, "enabled: 'enabled = no' switches the rule off");
    ASSERT(r->rules[1].disabled == 0, "enabled: 'enabled = yes' keeps it on");
    ASSERT(!t_rule_matches(&r->rules[0], "a@x.org", "s", NULL, NULL, NULL, 0), "enabled: an off rule matches nothing");
    ASSERT(t_rule_matches(&r->rules[1], "a@x.org", "s", NULL, NULL, NULL, 0), "enabled: an on rule matches");
    char *t0 = mail_rule_text(&r->rules[0]), *t1 = mail_rule_text(&r->rules[1]);
    ASSERT(t0 && strstr(t0, "enabled = no\n"), "enabled: an off rule is written with 'enabled = no'");
    ASSERT(t1 && !strstr(t1, "enabled"), "enabled: an on rule writes no line for it");
    free(t0); free(t1);
    mail_rules_free(r);
    r = mail_rules_parse_text("[rule \"Bad\"]\nenabled = maybe\nwhen = all\n");
    ASSERT(r && r->rules[0].error && strstr(r->rules[0].error, "enabled"), "enabled: another value is an error");
    mail_rules_free(r);
}

static void test_312_apply_trace_names_the_rules(void) {
    MailRules *r = mail_rules_parse_text(
        "[rule \"A\"]\nwhen = from:*@x.org\nthen-add-label = X\n"
        "[rule \"B\"]\nwhen = from:*@y.org\nthen-add-label = Y\n"
        "[rule \"C\"]\nwhen = label:X\nthen-add-label = Z\n");
    char **add = NULL, **rm = NULL;
    int na = 0, nr = 0, idx[8];
    int fired = t_rules_apply_trace(r, "a@x.org", "s", NULL, NULL, NULL, 0, &add, &na, &rm, &nr,
                                       NULL, idx, 8);
    ASSERT(fired == 2, "trace: two rules fire (the second sees the label the first added)");
    ASSERT(idx[0] == 0 && idx[1] == 2, "trace: the indexes of the rules that fired, in order");
    for (int i = 0; i < na; i++) free(add[i]);
    free(add); free(rm);
    mail_rules_free(r);
}

static void test_312_summary_and_helpers(void) {
    MailRules *r = mail_rules_parse_text(
        "[rule \"Git\"]\nwhen = from:*github*\nthen-add-label = GitHub\nthen-remove-label = INBOX\n"
        "then-move-folder = Dev\nthen-forward-to = a@example.org\n"
        "[rule \"Other\"]\nwhen = all\nthen-add-label = O\n");
    char *sum = mail_rule_summary(&r->rules[0]);
    ASSERT(sum && strstr(sum, "from contains github") && strstr(sum, "+GitHub") && strstr(sum, "-INBOX") &&
           strstr(sum, "move to Dev") && strstr(sum, "forward to a@example.org"),
           "summary: the condition in words and every action");
    free(sum);
    MailRule copy;
    ASSERT(mail_rule_clone(&r->rules[0], &copy) == 0 && copy.name != r->rules[0].name &&
           strcmp(copy.name, "Git") == 0 && copy.then_add_count == 1 &&
           copy.then_add_label[0] != r->rules[0].then_add_label[0], "clone: a deep copy");
    mail_rule_release(&copy);
    ASSERT(mail_rules_move(r, 0, -1) == -1, "move: the first cannot go up");
    ASSERT(mail_rules_move(r, 0, 1) == 1 && strcmp(r->rules[1].name, "Git") == 0, "move: down swaps");
    ASSERT(mail_rules_move(r, 1, 1) == -1, "move: the last cannot go down");
    char *cn = mail_rules_copy_name(r, "Git");
    ASSERT(cn && strcmp(cn, "Git (copy)") == 0, "copy name: first free");
    free(cn);
    MailRule *extra = mail_rules_append(r);
    extra->name = strdup("Git (copy)");
    cn = mail_rules_copy_name(r, "Git");
    ASSERT(cn && strcmp(cn, "Git (copy 2)") == 0, "copy name: the next when one exists");
    free(cn);
    mail_rules_remove_at(r, 2);
    mail_rules_remove_at(r, 0);
    ASSERT(r->count == 1 && strcmp(r->rules[0].name, "Git") == 0, "remove: the rule at the index goes");
    mail_rules_free(r);
}

static void test_312_save_records_no_edit_for_a_reorder(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    char *old_data = getenv("XDG_DATA_HOME");
    setenv("HOME", TP("email-cli-rules-312-reorder"), 1);
    unsetenv("XDG_CONFIG_HOME");
    unsetenv("XDG_DATA_HOME");
    MailRules *r = mail_rules_parse_text("[rule \"A\"]\nwhen = from:a\nthen-add-label = A\n"
                                         "[rule \"B\"]\nwhen = from:b\nthen-add-label = B\n");
    ASSERT(mail_rules_save("reorder@save.test", r) == 0, "reorder: saved");
    OpHistory h0 = {0};
    op_history_load("reorder@save.test", NULL, &h0);
    int before = h0.count;
    op_history_free(&h0);
    mail_rules_move(r, 0, 1);
    ASSERT(mail_rules_save("reorder@save.test", r) == 0, "reorder: saved again");
    OpHistory h1 = {0};
    op_history_load("reorder@save.test", NULL, &h1);
    ASSERT(h1.count == before, "reorder: a pure reorder records no edit step");
    op_history_free(&h1);
    MailRules *back = mail_rules_load("reorder@save.test");
    ASSERT(back && back->count == 2 && strcmp(back->rules[0].name, "B") == 0,
           "reorder: the order is the file's order");
    mail_rules_free(back);
    mail_rules_free(r);
    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1);
    if (old_data) setenv("XDG_DATA_HOME", old_data, 1);
}


static void test_312_copy_a_rule_and_save(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    char *old_data = getenv("XDG_DATA_HOME");
    setenv("HOME", TP("email-cli-rules-312-copy"), 1);
    unsetenv("XDG_CONFIG_HOME");
    unsetenv("XDG_DATA_HOME");
    MailRules *r = mail_rules_parse_text("[rule \"A\"]\nwhen = from:a\nthen-add-label = A\n"
                                         "[rule \"B\"]\nwhen = from:b\nthen-add-label = B\n"
                                         "[rule \"C\"]\nwhen = from:c\nthen-add-label = C\n");
    ASSERT(mail_rules_save("copy@save.test", r) == 0, "copy: saved");
    MailRule *cp = mail_rules_append(r);
    ASSERT(cp != NULL, "copy: appended");
    mail_rule_clone(&r->rules[0], cp);
    free(cp->name);
    cp->name = NULL;
    cp->name = mail_rules_copy_name(r, "A");
    ASSERT(cp->name && strcmp(cp->name, "A (copy)") == 0, "copy: the name");
    int at = r->count - 1;
    while (at > 1) { mail_rules_move(r, at, -1); at--; }
    ASSERT(strcmp(r->rules[1].name, "A (copy)") == 0, "copy: placed under the original");
    ASSERT(mail_rules_save("copy@save.test", r) == 0, "copy: saved with the copy");
    MailRules *back = mail_rules_load("copy@save.test");
    ASSERT(back && back->count == 4 && strcmp(back->rules[1].name, "A (copy)") == 0 &&
           back->rules[1].then_add_count == 1 && strcmp(back->rules[1].then_add_label[0], "A") == 0,
           "copy: the file has the copy in place with its action");
    mail_rules_free(back);
    mail_rules_free(r);
    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1);
    if (old_data) setenv("XDG_DATA_HOME", old_data, 1);
}

/* ── Registration ────────────────────────────────────────────────── */

void test_mail_rules(void) {
    RUN_TEST(test_glob_match_basic);
    RUN_TEST(test_glob_no_match);
    RUN_TEST(test_subject_glob);
    RUN_TEST(test_case_insensitive);
    RUN_TEST(test_remove_label);
    RUN_TEST(test_multiple_rules_chained);
    RUN_TEST(test_no_rules);
    RUN_TEST(test_no_condition_matches_all);
    RUN_TEST(test_314_bad_rules_have_errors_and_never_fire);
    RUN_TEST(test_314_error_names_the_line);
    RUN_TEST(test_314_when_all_is_explicit_match_all);
    RUN_TEST(test_314_valid_rules_and_label_limit);
    RUN_TEST(test_body_condition);
    RUN_TEST(test_age_condition);
    RUN_TEST(test_age_lt_condition);
    RUN_TEST(test_negation_if_not_from);
    RUN_TEST(test_negation_if_not_subject);
    RUN_TEST(test_negation_combined_with_positive);
    RUN_TEST(test_load_utf7_folder_name);
    RUN_TEST(test_rules_parse_file_features);
    RUN_TEST(test_rules_when_expression);
    RUN_TEST(test_rules_space_in_glob_fires);
    RUN_TEST(test_rules_then_move_folder);
    RUN_TEST(test_rules_save_load_account);
    RUN_TEST(test_316_save_load_roundtrip);
    RUN_TEST(test_316_injection_refused);
    RUN_TEST(test_rules_find_by_name_and_action);
    RUN_TEST(test_rules_save_refuses_duplicates);
    RUN_TEST(test_rules_history_pairs_action_group);
    RUN_TEST(test_318_add_remove_resolved_in_rule_order);
    RUN_TEST(test_313_display_name_from_and_to);
    RUN_TEST(test_313_body_and_age_from_raw_message);
    RUN_TEST(test_313_chained_labels_in_rule_order);
    RUN_TEST(test_312_disabled_rule_never_fires_and_roundtrips);
    RUN_TEST(test_312_apply_trace_names_the_rules);
    RUN_TEST(test_312_summary_and_helpers);
    RUN_TEST(test_312_save_records_no_edit_for_a_reorder);
    RUN_TEST(test_312_copy_a_rule_and_save);
}
