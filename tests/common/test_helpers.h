/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-24 */
/* Assertion and test-running macros of the unit test framework. */
#ifndef TEST_HELPERS_H
#define TEST_HELPERS_H

#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include "test_scratch.h"

/**
 * @file test_helpers.h
 * @brief Minimal custom unit test assertion macros.
 */

extern int g_tests_run;
extern int g_tests_failed;

#define ASSERT(condition, message) do { \
    g_tests_run++; \
    if (!(condition)) { \
        printf("  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, message); \
        g_tests_failed++; \
        return; \
    } \
} while(0)

#include "run_test.h"

#endif // TEST_HELPERS_H
