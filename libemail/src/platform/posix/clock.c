/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-09 */
/* POSIX clock behind the clock interface. */
#include "../clock.h"

static long long system_ms(clockid_t id) {
    struct timespec ts;
    clock_gettime(id, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000L;
}

long long clock_now_ms(void) {
    return system_ms(CLOCK_REALTIME);
}

long long clock_mono_ms(void) {
    return system_ms(CLOCK_MONOTONIC);
}

time_t clock_now(void) {
    /* time() rounds down from a coarser clock than CLOCK_REALTIME: keep it */
    return time(NULL);
}

ClockVerdict clock_check(long long since_ms, long long limit_ms) {
    long long passed = clock_mono_ms() - since_ms;
    if (passed < limit_ms) return CLOCK_BEFORE;
    return passed == limit_ms ? CLOCK_AT : CLOCK_AFTER;
}
