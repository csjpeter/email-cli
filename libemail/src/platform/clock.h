/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-09 */
/* The one clock of the project (EMAIL-340): time is an input, replaceable in tests. */
#ifndef PLATFORM_CLOCK_H
#define PLATFORM_CLOCK_H

#include <time.h>

/**
 * @file clock.h
 * @brief The clock interface: every read of the time goes through it
 *        (policies/code-design-model.md, "No hidden time").
 */

/** @brief A source of time; a test gives its own (a fake clock). */
typedef struct {
    long long (*wall_ms)(void *ctx);  /**< milliseconds since the epoch */
    long long (*mono_ms)(void *ctx);  /**< milliseconds of a clock that never goes back */
    void *ctx;
} ClockSource;

/** @brief Replaces the source of time; NULL gives the system clock back. */
void clock_set_source(const ClockSource *source);

/** @brief The time of day in seconds since the epoch, as time(NULL). */
time_t clock_now(void);

/** @brief The time of day in milliseconds since the epoch. */
long long clock_now_ms(void);

/** @brief Milliseconds for measuring a duration; the zero point is arbitrary. */
long long clock_mono_ms(void);

#endif /* PLATFORM_CLOCK_H */
