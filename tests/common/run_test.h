/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-02 */
/* The one RUN_TEST of the C suites: a line per test, exact names, an alarm. */
/**
 * @file run_test.h
 * @brief Runs one test function and says how it ended (EMAIL-326).
 *
 * A test at the top level is selected by $TEST_FILTER (test_selected(): an
 * exact name or a shell pattern), gets a ceiling of g_test_alarm_s seconds
 * (times EMAIL_TEST_WAIT_SCALE; test_ceiling_start(), so a test's own alarm()
 * does not replace it), so that a hung test ends its suite, and prints
 * "[PASS] name" or "[FAIL] name".  A test one level down is selected by
 * $TEST_SUBFILTER (SUITE:TEST); a suite in which it matches nothing fails.
 * The program that includes this defines g_tests_run and g_tests_failed.
 */
#ifndef RUN_TEST_H
#define RUN_TEST_H

#include <stdio.h>
#include <stdlib.h>
#include "test_scratch.h"

extern int g_tests_run;
extern int g_tests_failed;

static inline void run_test_(const char *name, void (*fn)(void)) {
    if (g_test_depth == 0) {
        if (!test_selected(name)) return;
        test_ceiling_start(g_test_alarm_s * test_wait_scale());
    } else if (g_test_depth == 1 && !test_sub_selected(name)) {
        return;
    }
    int run0 = g_tests_run, failed0 = g_tests_failed;
    printf("  [RUN ] %s\n", name);
    fflush(stdout);
    g_test_depth++;
    fn();
    g_test_depth--;
    const char *want = getenv("TEST_SUBFILTER");
    if (g_test_depth == 0 && want && want[0] && g_sub_selected == 0) {
        printf("  [FAIL] no test of %s matches %s\n", name, want);
        g_tests_failed++;
    }
    if (g_tests_failed == failed0)
        printf("  [PASS] %s (%d checks)\n", name, g_tests_run - run0);
    else
        printf("  [FAIL] %s\n", name);
    fflush(stdout);
    if (g_test_depth == 0) test_ceiling_stop();
}

#define RUN_TEST(test_func) run_test_(#test_func, test_func)

#endif /* RUN_TEST_H */
