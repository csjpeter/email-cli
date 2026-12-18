/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* What the HTML renderer tests share: the balance check of the escapes. */
#ifndef HR_TEST_H
#define HR_TEST_H

#include "test_helpers.h"
#include "html_render.h"
#include <string.h>
#include <stdlib.h>
#include <time.h>

/** Count non-overlapping occurrences of needle in s. */
static inline int count_str(const char *s, const char *needle) {
    int n = 0;
    size_t nl = strlen(needle);
    for (const char *p = s; (p = strstr(p, needle)) != NULL; p += nl) n++;
    return n;
}

/**
 * Render html with ansi=1 and assert that every ANSI "style-on" escape is
 * paired with its "style-off" counterpart (equal occurrence counts).
 *
 * Checks: bold \033[1m/\033[22m, italic \033[3m/\033[23m,
 *         underline \033[4m/\033[24m, strikethrough \033[9m/\033[29m,
 *         fg color \033[38;2;/\033[39m, bg color \033[48;2;/\033[49m.
 */
static inline void assert_style_balanced(const char *html, const char *label) {
    char *r = html_render(html, 0, 1);
    if (!r) { ASSERT(0, label); return; }

    /* bold */
    int bold_on  = count_str(r, "\033[1m");
    int bold_off = count_str(r, "\033[22m");
    ASSERT(bold_on == bold_off,   label);

    /* italic */
    int ital_on  = count_str(r, "\033[3m");
    int ital_off = count_str(r, "\033[23m");
    ASSERT(ital_on == ital_off,   label);

    /* underline */
    int uline_on  = count_str(r, "\033[4m");
    int uline_off = count_str(r, "\033[24m");
    ASSERT(uline_on == uline_off, label);

    /* strikethrough */
    int strike_on  = count_str(r, "\033[9m");
    int strike_off = count_str(r, "\033[29m");
    ASSERT(strike_on == strike_off, label);

    /* fg color — both 24-bit (CSS) and named palette (URL blue) */
    int fg_on  = count_str(r, "\033[38;2;") + count_str(r, "\033[34m");
    int fg_off = count_str(r, "\033[39m");
    ASSERT(fg_on == fg_off,       label);

    /* bg color */
    int bg_on  = count_str(r, "\033[48;2;");
    int bg_off = count_str(r, "\033[49m");
    ASSERT(bg_on == bg_off,       label);

    free(r);
}

#endif /* HR_TEST_H */
