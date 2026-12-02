/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-02 */
/* The one RUN_TEST of the C suites: a line per test, exact names, an alarm. */
/**
 * @file run_test.h
 * @brief Runs one test function and says how it ended (EMAIL-326).
 *
 * A test at the top level is selected by $TEST_FILTER (test_selected(): an
 * exact name or a shell pattern), gets an alarm of TEST_ALARM_S seconds
 * (times EMAIL_TEST_WAIT_SCALE), so that a hung test ends its suite, and
 * prints "[PASS] name" or "[FAIL] name".  A nested RUN_TEST is not filtered.
 * The program that includes this defines g_tests_run and g_tests_failed.
 */
#ifndef RUN_TEST_H
#define RUN_TEST_H

#include <stdio.h>
#include <unistd.h>
#include "test_scratch.h"

#define TEST_ALARM_S 900

extern int g_tests_run;
extern int g_tests_failed;

static inline void run_test_(const char *name, void (*fn)(void)) {
    if (g_test_depth == 0) {
        if (!test_selected(name)) return;
        alarm((unsigned)(TEST_ALARM_S * test_wait_scale()));
    }
    int run0 = g_tests_run, failed0 = g_tests_failed;
    printf("  [RUN ] %s\n", name);
    fflush(stdout);
    g_test_depth++;
    fn();
    g_test_depth--;
    if (g_tests_failed == failed0)
        printf("  [PASS] %s (%d checks)\n", name, g_tests_run - run0);
    else
        printf("  [FAIL] %s\n", name);
    fflush(stdout);
    if (g_test_depth == 0) alarm(0);
}

#define RUN_TEST(test_func) run_test_(#test_func, test_func)

#endif /* RUN_TEST_H */
