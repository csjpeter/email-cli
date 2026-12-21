/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-09 */
/* The one clock of the project (EMAIL-340) and its one time check (EMAIL-371). */
#ifndef PLATFORM_CLOCK_H
#define PLATFORM_CLOCK_H

#include <time.h>

/**
 * @file clock.h
 * @brief The clock interface: every read of the time goes through it
 *        (policies/code-design-model.md, "No hidden time").
 */

/** @brief The time of day in seconds since the epoch, as time(NULL). */
time_t clock_now(void);

/** @brief The time of day in milliseconds since the epoch. */
long long clock_now_ms(void);

/** @brief Milliseconds for measuring a duration; the zero point is arbitrary. */
long long clock_mono_ms(void);

/** @brief Where the clock stands towards a limit. */
typedef enum { CLOCK_BEFORE, CLOCK_AT, CLOCK_AFTER } ClockVerdict;

/**
 * @brief The one check of a duration (policies/test-strategies-model.md,
 *        pattern 5): whether @p limit_ms have passed since @p since_ms (a
 *        value of clock_mono_ms()).  A limit of 0 is met at once.
 */
ClockVerdict clock_check(long long since_ms, long long limit_ms);

#endif /* PLATFORM_CLOCK_H */
