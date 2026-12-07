/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-02 */
/* Tests of RUN_TEST itself and of the wait for a quiet machine (EMAIL-326). */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "test_helpers.h"

static void rt_green(void) { ASSERT(1, "holds"); }
static void rt_red(void) { ASSERT(0, "never holds"); }
static void rt_own_alarm_then_hangs(void) {
    alarm(100);
    alarm(0);           /* neither may take the ceiling away */
    for (;;) pause();
}
static void rt_suite(void) {
    RUN_TEST(rt_green);
    RUN_TEST(rt_red);
}

/* Runs @p fn as a top-level test in a child; its output is left in @p out. */
static int run_in_child(const char *name, void (*fn)(void), const char *sub,
                        char *out, size_t size) {
    const char *path = TP("run_test.out");
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        if (!freopen(path, "w", stdout)) _exit(3);
        unsetenv("TEST_FILTER");
        if (sub) setenv("TEST_SUBFILTER", sub, 1);
        else unsetenv("TEST_SUBFILTER");
        g_test_depth = 0;
        g_sub_selected = 0;
        g_test_alarm_s = 1;
        run_test_(name, fn);
        fflush(stdout);
        _exit(0);
    }
    int status = 0;
    test_wait_child(pid, &status, 20000);
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(out, 1, size - 1, f) : 0;
    out[n] = '\0';
    if (f) fclose(f);
    return status;
}

static void test_rt_pass_fail_lines(void) {
    char out[2048];
    run_in_child("rt_green", rt_green, NULL, out, sizeof out);
    ASSERT(strstr(out, "[PASS] rt_green (1 checks)") != NULL, "a green test has a PASS line");
    run_in_child("rt_red", rt_red, NULL, out, sizeof out);
    ASSERT(strstr(out, "[FAIL] rt_red\n") != NULL, "a red test has a FAIL line");
    ASSERT(strstr(out, "[PASS]") == NULL, "and no PASS line");
}

static void test_rt_suite_test_name(void) {
    char out[2048];
    run_in_child("rt_suite", rt_suite, "rt_green", out, sizeof out);
    ASSERT(strstr(out, "[PASS] rt_green") != NULL, "SUITE:TEST runs the test");
    ASSERT(strstr(out, "rt_red") == NULL, "and no other test of the suite");
    run_in_child("rt_suite", rt_suite, "rt_none", out, sizeof out);
    ASSERT(strstr(out, "no test of rt_suite matches rt_none") != NULL,
           "a name that matches nothing fails");
}

static void test_rt_ceiling_survives_own_alarm(void) {
    char out[2048];
    int status = run_in_child("rt_hang", rt_own_alarm_then_hangs, NULL, out, sizeof out);
    ASSERT(WIFSIGNALED(status) && WTERMSIG(status) == SIGRTMIN,
           "the ceiling of RUN_TEST ends a hung test that used alarm() itself");
}

static int quiet_with_load(const char *load, char *log, size_t size) {
    const char *lf = TP("loadavg"), *err = TP("quiet.err");
    FILE *f = fopen(lf, "w");
    if (!f) return -2;
    fputs(load, f);
    fclose(f);
    fflush(stderr);
    int saved = dup(2);
    if (!freopen(err, "w", stderr)) return -2;
    setenv("EMAIL_TEST_LOADAVG", lf, 1);
    int rc = wait_for_quiet_machine("a timing test", 50);
    unsetenv("EMAIL_TEST_LOADAVG");
    fflush(stderr);
    dup2(saved, 2);
    close(saved);
    f = fopen(err, "r");
    size_t n = f ? fread(log, 1, size - 1, f) : 0;
    log[n] = '\0';
    if (f) fclose(f);
    return rc;
}

static int lines(const char *s) {
    int n = 0;
    for (; *s; s++) n += *s == '\n';
    return n;
}

static void test_rt_quiet_machine(void) {
    char log[1024];
    ASSERT(quiet_with_load("0.00 0 0 1/1 1\n", log, sizeof log) == 0, "an idle machine is quiet");
    ASSERT(lines(log) == 2 && strstr(log, "before a timing test") != NULL,
           "two log lines say why and how it went on");
    ASSERT(quiet_with_load("9999.00 0 0 1/1 1\n", log, sizeof log) == -1,
           "a busy machine is reported after the limit");
    ASSERT(lines(log) == 2 && strstr(log, "waiting") != NULL, "and the log says it waited");
    ASSERT(strstr(log, "machine overloaded: load 9999.00, wanted below ") != NULL,
           "the failure says the load and the level wanted");
    ASSERT(quiet_with_load("0.00 0 0 1/1 1\n", log, sizeof log) == 0 &&
           strstr(log, "wanted below ") != NULL && strstr(log, "quiet after 0 s: load 0.00") != NULL,
           "the log lines say the level wanted and how long it waited");
}

void test_run_test(void) {
    RUN_TEST(test_rt_pass_fail_lines);
    RUN_TEST(test_rt_suite_test_name);
    RUN_TEST(test_rt_ceiling_survives_own_alarm);
    RUN_TEST(test_rt_quiet_machine);
}
