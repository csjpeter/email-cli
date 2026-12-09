/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-09 */
/* POSIX clock behind the clock interface. */
#include "../clock.h"

static const ClockSource *g_source;   /* NULL: the system clock */

static long long system_ms(clockid_t id) {
    struct timespec ts;
    clock_gettime(id, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000L;
}

void clock_set_source(const ClockSource *source) {
    g_source = source;
}

long long clock_now_ms(void) {
    return g_source ? g_source->wall_ms(g_source->ctx) : system_ms(CLOCK_REALTIME);
}

long long clock_mono_ms(void) {
    return g_source ? g_source->mono_ms(g_source->ctx) : system_ms(CLOCK_MONOTONIC);
}

time_t clock_now(void) {
    /* time() rounds down from a coarser clock than CLOCK_REALTIME: keep it */
    return g_source ? (time_t)(g_source->wall_ms(g_source->ctx) / 1000) : time(NULL);
}
