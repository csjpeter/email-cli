/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-02 */
/* Tests of RUN_TEST itself and of the hang limit of a test (EMAIL-326, EMAIL-371). */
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
    test_wait_child(pid, &status);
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

static int rt_never(void *arg) { (void)arg; return 0; }
static void rt_waits_for_nothing(void) {
    if (!freopen(TP("hang.err"), "w", stderr)) _exit(3);
    test_wait_until(rt_never, NULL);
}

/* A wait has no limit of its own: the hang limit of the test ends it and the
 * message names what was waited for. */
static void test_rt_hang_names_the_event(void) {
    char out[2048], err[2048] = "";
    int status = run_in_child("rt_waits", rt_waits_for_nothing, NULL, out, sizeof out);
    FILE *f = fopen(TP("hang.err"), "r");
    if (f) { size_t n = fread(err, 1, sizeof err - 1, f); err[n] = '\0'; fclose(f); }
    ASSERT(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_FAILURE, "a hang fails the program");
    ASSERT(strstr(err, "HANG ") != NULL && strstr(err, "test_run_test.c") != NULL &&
           strstr(err, "rt_never(NULL)") != NULL, "and names the place and the event");
}

static void test_rt_alarm_scaled_under_valgrind(void) {
    ASSERT(test_alarm_scaled(300, NULL) == 300, "no preload: the limit stands");
    ASSERT(test_alarm_scaled(300, "/usr/libexec/valgrind/vgpreload_core-amd64-linux.so") == 3000,
           "under Valgrind the limit is ten times longer (EMAIL-384)");
}

void test_run_test(void) {
    RUN_TEST(test_rt_alarm_scaled_under_valgrind);
    RUN_TEST(test_rt_pass_fail_lines);
    RUN_TEST(test_rt_suite_test_name);
    RUN_TEST(test_rt_ceiling_survives_own_alarm);
    RUN_TEST(test_rt_hang_names_the_event);
}
