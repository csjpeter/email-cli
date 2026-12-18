/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* HTML renderer tests: balanced escapes, colours and URLs. */
#include "hr_test.h"

/* ── Semantic tags — well-formed (with closing tag) ──────────────── */
static void test_hr_balance_semantic_tags_well_formed_closing_tag(void) {
    assert_style_balanced("<b>X</b> Y",              "b closed");
    assert_style_balanced("<strong>X</strong> Y",    "strong closed");
    assert_style_balanced("<i>X</i> Y",              "i closed");
    assert_style_balanced("<em>X</em> Y",            "em closed");
    assert_style_balanced("<u>X</u> Y",              "u closed");
    assert_style_balanced("<s>X</s> Y",              "s closed");
    assert_style_balanced("<del>X</del> Y",          "del closed");
    assert_style_balanced("<strike>X</strike> Y",    "strike closed");
}

/* ── Semantic tags — missing closing tag ─────────────────────────── */
static void test_hr_balance_semantic_tags_missing_closing_tag(void) {
    assert_style_balanced("<b>X Y",                  "b unclosed");
    assert_style_balanced("<strong>X Y",             "strong unclosed");
    assert_style_balanced("<i>X Y",                  "i unclosed");
    assert_style_balanced("<em>X Y",                 "em unclosed");
    assert_style_balanced("<u>X Y",                  "u unclosed");
    assert_style_balanced("<s>X Y",                  "s unclosed");
    assert_style_balanced("<del>X Y",                "del unclosed");
}

/* ── Inline style on <span> — well-formed ────────────────────────── */
static void test_hr_balance_inline_style_span_well_formed(void) {
    assert_style_balanced(
        "<span style=\"font-weight:bold\">X</span> Y",
        "span bold closed");
    assert_style_balanced(
        "<span style=\"font-style:italic\">X</span> Y",
        "span italic closed");
    assert_style_balanced(
        "<span style=\"text-decoration:underline\">X</span> Y",
        "span underline closed");
    assert_style_balanced(
        "<span style=\"color:#FF0000\">X</span> Y",
        "span color closed");
    assert_style_balanced(
        "<span style=\"background-color:#0000FF\">X</span> Y",
        "span bgcolor closed");
}

/* ── Inline style on <span> — missing closing tag ────────────────── */
static void test_hr_balance_inline_style_span_missing_closing_tag(void) {
    assert_style_balanced(
        "<span style=\"font-weight:bold\">X Y",
        "span bold unclosed");
    assert_style_balanced(
        "<span style=\"font-style:italic\">X Y",
        "span italic unclosed");
    assert_style_balanced(
        "<span style=\"text-decoration:underline\">X Y",
        "span underline unclosed");
    assert_style_balanced(
        "<span style=\"color:#FF0000\">X Y",
        "span color unclosed");
    assert_style_balanced(
        "<span style=\"background-color:#0000FF\">X Y",
        "span bgcolor unclosed");
}

/* ── Inline style on <a> (common in newsletters) ─────────────────── */
static void test_hr_balance_inline_style_common_newsletters(void) {
    assert_style_balanced(
        "<a href=\"x\" style=\"color:#333;text-decoration:underline\">link</a> Y",
        "a color+uline closed");
    assert_style_balanced(
        "<a href=\"x\" style=\"color:#333;text-decoration:underline\">link Y",
        "a color+uline unclosed");
}

/* ── Inline style on non-inline elements (<td>, <div>) ───────────── */
static void test_hr_balance_inline_style_non_inline_elements_td_div(void) {
    assert_style_balanced(
        "<td style=\"font-weight:bold;color:#FF0000\">X</td> Y",
        "td bold+color closed");
    assert_style_balanced(
        "<div style=\"font-style:italic;background-color:#EEE\">X</div> Y",
        "div italic+bgcolor closed");
    assert_style_balanced(
        "<div style=\"font-style:italic;background-color:#EEE\">X Y",
        "div italic+bgcolor unclosed");
}

/* ── Multiple styles combined on one element ─────────────────────── */
static void test_hr_balance_multiple_styles_combined_one_element(void) {
    assert_style_balanced(
        "<span style=\"font-weight:bold;font-style:italic;"
        "text-decoration:underline;color:#FF0000;"
        "background-color:#0000FF\">X</span> Y",
        "span all-styles closed");
    assert_style_balanced(
        "<span style=\"font-weight:bold;font-style:italic;"
        "text-decoration:underline;color:#FF0000;"
        "background-color:#0000FF\">X Y",
        "span all-styles unclosed");
}

/* ── Deeply nested, all unclosed ─────────────────────────────────── */
static void test_hr_balance_deeply_nested_all_unclosed(void) {
    assert_style_balanced(
        "<b><i><u><span style=\"color:red\">deep text",
        "deeply nested unclosed");
}

/* ── Deeply nested, properly closed ──────────────────────────────── */
static void test_hr_balance_deeply_nested_properly_closed(void) {
    assert_style_balanced(
        "<b><i><u><span style=\"color:red\">deep</span></u></i></b> Y",
        "deeply nested closed");
}

/* ── Mixed: some closed, some not ────────────────────────────────── */
static void test_hr_balance_mixed_some_closed_some_not(void) {
    assert_style_balanced(
        "<b>bold</b> <i>italic <u>both",
        "mixed partial unclosed");
    assert_style_balanced(
        "<span style=\"color:red\">A</span>"
        "<span style=\"color:blue\">B</span>"
        "<span style=\"color:green\">C</span>",
        "three color spans closed");
    assert_style_balanced(
        "<span style=\"color:red\">A"
        "<span style=\"color:blue\">B"
        "<span style=\"color:green\">C",
        "three color spans unclosed nested");
}

/* ── Named CSS colors ────────────────────────────────────────────── */
static void test_hr_balance_named_css_colors(void) {
    assert_style_balanced(
        "<span style=\"color:red\">X</span> Y",        "named color red");
    assert_style_balanced(
        "<span style=\"color:blue\">X</span> Y",       "named color blue");
    assert_style_balanced(
        "<span style=\"background-color:yellow\">X</span> Y",
        "named bgcolor yellow");
}

/* ── #RGB shorthand ──────────────────────────────────────────────── */
static void test_hr_balance_rgb_shorthand(void) {
    assert_style_balanced(
        "<span style=\"color:#F00\">X</span> Y",       "color #RGB closed");
    assert_style_balanced(
        "<span style=\"color:#F00\">X Y",              "color #RGB unclosed");
}

/* ── Realistic newsletter snippet ────────────────────────────────── */
static void test_hr_balance_realistic_newsletter_snippet(void) {
    assert_style_balanced(
        "<div style=\"background-color:#f4f4f4\">"
          "<table><tr>"
            "<td style=\"color:#333333;font-weight:bold\">Title</td>"
            "<td style=\"color:#999999\">"
              "<a style=\"color:#999;text-decoration:underline\""
              " href=\"x\">click here</a>"
            "</td>"
          "</tr></table>"
        "</div>",
        "newsletter snippet all closed");

    /* Same snippet with several closing tags omitted */
    assert_style_balanced(
        "<div style=\"background-color:#f4f4f4\">"
          "<table><tr>"
            "<td style=\"color:#333333;font-weight:bold\">Title"
            "<td style=\"color:#999999\">"
              "<a style=\"color:#999;text-decoration:underline\""
              " href=\"x\">click here",
        "newsletter snippet partial unclosed");
}

void test_html_render_style_balance(void) {
    RUN_TEST(test_hr_balance_semantic_tags_well_formed_closing_tag);
    RUN_TEST(test_hr_balance_semantic_tags_missing_closing_tag);
    RUN_TEST(test_hr_balance_inline_style_span_well_formed);
    RUN_TEST(test_hr_balance_inline_style_span_missing_closing_tag);
    RUN_TEST(test_hr_balance_inline_style_common_newsletters);
    RUN_TEST(test_hr_balance_inline_style_non_inline_elements_td_div);
    RUN_TEST(test_hr_balance_multiple_styles_combined_one_element);
    RUN_TEST(test_hr_balance_deeply_nested_all_unclosed);
    RUN_TEST(test_hr_balance_deeply_nested_properly_closed);
    RUN_TEST(test_hr_balance_mixed_some_closed_some_not);
    RUN_TEST(test_hr_balance_named_css_colors);
    RUN_TEST(test_hr_balance_rgb_shorthand);
    RUN_TEST(test_hr_balance_realistic_newsletter_snippet);
}

/* ── Parent-close forces child style reset ───────────────────────────── */

/**
 * Renders html with ansi=1, finds 'marker' in the output, then checks that
 * the output prefix (everything BEFORE marker) has balanced on/off ANSI
 * escape counts.  This proves that closing the parent tag closed all child
 * styles before the next sibling (marker) was written.
 *
 * HTML must be structured so that 'marker' appears as plain text AFTER the
 * parent's closing tag, e.g.:  <parent><child>...</parent>MARKER
 */
static void assert_style_closed_before(const char *html, const char *marker,
                                       const char *label)
{
    char *r = html_render(html, 0, 1);
    if (!r) { ASSERT(0, label); return; }

    const char *m = strstr(r, marker);
    if (!m) {
        /* marker not present in output — fail with context */
        ASSERT(0, label);
        free(r);
        return;
    }

    size_t prefix_len = (size_t)(m - r);
    char *prefix = malloc(prefix_len + 1);
    if (!prefix) { ASSERT(0, label); free(r); return; }
    memcpy(prefix, r, prefix_len);
    prefix[prefix_len] = '\0';

    int bold_on  = count_str(prefix, "\033[1m");
    int bold_off = count_str(prefix, "\033[22m");
    ASSERT(bold_on == bold_off, label);

    int ital_on  = count_str(prefix, "\033[3m");
    int ital_off = count_str(prefix, "\033[23m");
    ASSERT(ital_on == ital_off, label);

    int uline_on  = count_str(prefix, "\033[4m");
    int uline_off = count_str(prefix, "\033[24m");
    ASSERT(uline_on == uline_off, label);

    int strike_on  = count_str(prefix, "\033[9m");
    int strike_off = count_str(prefix, "\033[29m");
    ASSERT(strike_on == strike_off, label);

    int fg_on  = count_str(prefix, "\033[38;2;") + count_str(prefix, "\033[34m");
    int fg_off = count_str(prefix, "\033[39m");
    ASSERT(fg_on == fg_off, label);

    int bg_on  = count_str(prefix, "\033[48;2;");
    int bg_off = count_str(prefix, "\033[49m");
    ASSERT(bg_on == bg_off, label);

    free(prefix);
    free(r);
}

void test_html_render_parent_close(void)
{
    /* Marker text appended as sibling after the parent's closing tag.
     * traverse() visits parent (with snapshot/restore), then visits MARKER.
     * All child styles must be closed BEFORE MARKER is emitted. */

#define MK "XMARKERX"

    /* ── <div> parent — single unclosed child style ───────────────────── */
    assert_style_closed_before(
        "<div><b>bold text</div>" MK,
        MK, "div > b unclosed");
    assert_style_closed_before(
        "<div><i>italic text</div>" MK,
        MK, "div > i unclosed");
    assert_style_closed_before(
        "<div><u>underline text</div>" MK,
        MK, "div > u unclosed");
    assert_style_closed_before(
        "<div><s>strike text</div>" MK,
        MK, "div > s unclosed");
    assert_style_closed_before(
        "<div><strong>strong text</div>" MK,
        MK, "div > strong unclosed");
    assert_style_closed_before(
        "<div><em>em text</div>" MK,
        MK, "div > em unclosed");

    /* ── <div> parent — inline-style child (non-semantic) ────────────── */
    assert_style_closed_before(
        "<div><span style=\"color:#FF0000\">red</div>" MK,
        MK, "div > span color unclosed");
    assert_style_closed_before(
        "<div><span style=\"background-color:#0000FF\">bg</div>" MK,
        MK, "div > span bgcolor unclosed");
    assert_style_closed_before(
        "<div><span style=\"font-weight:bold\">bold</div>" MK,
        MK, "div > span bold unclosed");
    assert_style_closed_before(
        "<div><span style=\"font-style:italic\">ital</div>" MK,
        MK, "div > span italic unclosed");
    assert_style_closed_before(
        "<div><span style=\"text-decoration:underline\">uline</div>" MK,
        MK, "div > span uline unclosed");

    /* ── <p> parent ───────────────────────────────────────────────────── */
    assert_style_closed_before(
        "<p><b>bold</p>" MK,
        MK, "p > b unclosed");
    assert_style_closed_before(
        "<p><span style=\"color:red\">red</p>" MK,
        MK, "p > span color unclosed");

    /* ── <ul>/<li> parent ─────────────────────────────────────────────── */
    assert_style_closed_before(
        "<ul><li><b>bold item</li></ul>" MK,
        MK, "ul > li > b closed");
    assert_style_closed_before(
        "<ul><li><i>italic item</ul>" MK,
        MK, "ul > li > i unclosed");
    assert_style_closed_before(
        "<ul><li><span style=\"color:#F00\">colored</ul>" MK,
        MK, "ul > li > span color unclosed");

    /* ── <ol> parent ──────────────────────────────────────────────────── */
    assert_style_closed_before(
        "<ol><li><u>underline item</li></ol>" MK,
        MK, "ol > li > u closed");

    /* ── <blockquote> parent ──────────────────────────────────────────── */
    assert_style_closed_before(
        "<blockquote><b>bold quote</blockquote>" MK,
        MK, "blockquote > b unclosed");
    assert_style_closed_before(
        "<blockquote><span style=\"color:blue\">blue</blockquote>" MK,
        MK, "blockquote > span color unclosed");

    /* ── <table>/<tr>/<td> chain ──────────────────────────────────────── */
    assert_style_closed_before(
        "<table><tr><td><b>bold cell</td></tr></table>" MK,
        MK, "table > tr > td > b closed");
    assert_style_closed_before(
        "<table><tr><td style=\"color:#333\"><b>styled</td></tr></table>" MK,
        MK, "table > tr > td style+b closed");
    assert_style_closed_before(
        "<table><tr><td style=\"font-weight:bold\">bold cell</table>" MK,
        MK, "table > td style bold unclosed");
    assert_style_closed_before(
        "<table><tr>"
          "<td style=\"color:#333333\"><b>A</td>"
          "<td style=\"color:#999999\"><i>B</td>"
        "</tr></table>" MK,
        MK, "table multi-td style unclosed");

    /* ── <div> parent — well-formed child (with closing tag) ─────────── */
    assert_style_closed_before(
        "<div><b>bold</b></div>" MK,
        MK, "div > b closed");
    assert_style_closed_before(
        "<div><span style=\"color:#FF0000\">red</span></div>" MK,
        MK, "div > span color closed");

    /* ── Multiple nested unclosed children ───────────────────────────── */
    assert_style_closed_before(
        "<div><b><i><u>triple nested</div>" MK,
        MK, "div > b>i>u all unclosed");
    assert_style_closed_before(
        "<div><b><i><u>"
          "<span style=\"color:red;background-color:#00F\">deep</div>" MK,
        MK, "div > deep nested all styles unclosed");

    /* ── <a> with inline style ────────────────────────────────────────── */
    assert_style_closed_before(
        "<div>"
          "<a style=\"color:#333;text-decoration:underline\" href=\"x\">link"
        "</div>" MK,
        MK, "div > a color+uline unclosed");

    /* ── All styles combined on single child ─────────────────────────── */
    assert_style_closed_before(
        "<div>"
          "<span style=\"font-weight:bold;font-style:italic;"
                        "text-decoration:underline;"
                        "color:#FF0000;background-color:#0000FF\">all"
        "</div>" MK,
        MK, "div > span all-styles unclosed");

    /* ── Nested divs: outer close should reset everything ────────────── */
    assert_style_closed_before(
        "<div>"
          "<div>"
            "<b><i><span style=\"color:red\">deep</span></i></b>"
          "</div>"
        "</div>" MK,
        MK, "nested divs properly closed");
    assert_style_closed_before(
        "<div>"
          "<div>"
            "<b><i><span style=\"color:red\">deep"
          "</div>"       /* no closing for inner div, b, i, span */
        "</div>" MK,
        MK, "nested divs outer close resets all");

    /* ── Realistic newsletter: div wrapper > table > td with styles ───── */
    assert_style_closed_before(
        "<div style=\"background-color:#f4f4f4\">"
          "<table><tr>"
            "<td style=\"color:#333333;font-weight:bold\">Title"
            "<td style=\"color:#999999\">"
              "<a style=\"color:#999;text-decoration:underline\""
              " href=\"x\">click here"
          "</tr></table>"
        "</div>" MK,
        MK, "newsletter all styles reset before marker");

#undef MK
}

/* ── Color filtering tests ────────────────────────────────────────────
 *
 * Policy:
 *   - Background colors  → suppressed entirely (no \033[48;2; emitted)
 *   - Dark fg colors     → suppressed (max(r,g,b) < 160)
 *   - Bright fg colors   → allowed  (max(r,g,b) >= 160)
 *
 * Written BEFORE the fix so they define the expected behaviour.
 * ─────────────────────────────────────────────────────────────────── */

void test_html_render_color_filter(void)
{
    /* ── Background colors: never emitted ─────────────────────────── */

    /* Named bg color */
    {
        char *r = html_render(
            "<span style=\"background-color:blue\">X</span>", 0, 1);
        ASSERT(r != NULL, "bg suppress named: not NULL");
        ASSERT(strstr(r, "\033[48;2;") == NULL,
               "bg suppress named: no bg escape emitted");
        free(r);
    }

    /* Hex #RRGGBB bg color */
    {
        char *r = html_render(
            "<span style=\"background-color:#FF0000\">X</span>", 0, 1);
        ASSERT(r != NULL, "bg suppress hex6: not NULL");
        ASSERT(strstr(r, "\033[48;2;") == NULL,
               "bg suppress hex6: no bg escape emitted");
        free(r);
    }

    /* Hex #RGB shorthand bg color */
    {
        char *r = html_render(
            "<span style=\"background-color:#0F0\">X</span>", 0, 1);
        ASSERT(r != NULL, "bg suppress hex3: not NULL");
        ASSERT(strstr(r, "\033[48;2;") == NULL,
               "bg suppress hex3: no bg escape emitted");
        free(r);
    }

    /* bg-color suppressed → no bg-reset \033[49m either */
    {
        char *r = html_render(
            "<span style=\"background-color:white\">X</span> Y", 0, 1);
        ASSERT(r != NULL, "bg suppress reset: not NULL");
        ASSERT(strstr(r, "\033[48;2;") == NULL,
               "bg suppress reset: no bg-open escape");
        ASSERT(strstr(r, "\033[49m") == NULL,
               "bg suppress reset: no bg-reset escape");
        free(r);
    }

    /* ansi=0: bg color must also be absent (already was, stays so) */
    {
        char *r = html_render(
            "<span style=\"background-color:red\">X</span>", 0, 0);
        ASSERT(r != NULL && strcmp(r, "X") == 0,
               "bg ansi0: plain text only");
        free(r);
    }

    /* ── Dark foreground colors: suppressed (max(r,g,b) < 160) ────── */

    /* #333333 dark gray (max=51) */
    {
        char *r = html_render(
            "<span style=\"color:#333333\">text</span>", 0, 1);
        ASSERT(r != NULL, "dark fg #333: not NULL");
        ASSERT(strstr(r, "\033[38;2;") == NULL,
               "dark fg #333: no fg escape emitted");
        free(r);
    }

    /* #666666 medium dark gray (max=102) */
    {
        char *r = html_render(
            "<span style=\"color:#666666\">text</span>", 0, 1);
        ASSERT(r != NULL, "dark fg #666: not NULL");
        ASSERT(strstr(r, "\033[38;2;") == NULL,
               "dark fg #666: no fg escape emitted");
        free(r);
    }

    /* #808080 gray (max=128) — user said this is too dark */
    {
        char *r = html_render(
            "<span style=\"color:#808080\">text</span>", 0, 1);
        ASSERT(r != NULL, "dark fg gray: not NULL");
        ASSERT(strstr(r, "\033[38;2;") == NULL,
               "dark fg gray: no fg escape emitted");
        free(r);
    }

    /* CSS named 'gray' (#808080) */
    {
        char *r = html_render(
            "<span style=\"color:gray\">text</span>", 0, 1);
        ASSERT(r != NULL, "dark fg named gray: not NULL");
        ASSERT(strstr(r, "\033[38;2;") == NULL,
               "dark fg named gray: no fg escape emitted");
        free(r);
    }

    /* Dark navy #000080 (max=128) */
    {
        char *r = html_render(
            "<span style=\"color:#000080\">text</span>", 0, 1);
        ASSERT(r != NULL, "dark fg navy: not NULL");
        ASSERT(strstr(r, "\033[38;2;") == NULL,
               "dark fg navy: no fg escape emitted");
        free(r);
    }

    /* Dark suppressed → no fg-reset \033[39m either */
    {
        char *r = html_render(
            "<span style=\"color:#333\">X</span> Y", 0, 1);
        ASSERT(r != NULL, "dark fg reset: not NULL");
        ASSERT(strstr(r, "\033[38;2;") == NULL,
               "dark fg reset: no fg-open escape");
        ASSERT(strstr(r, "\033[39m") == NULL,
               "dark fg reset: no fg-reset escape");
        free(r);
    }

    /* Dark color text must still appear */
    {
        char *r = html_render(
            "<span style=\"color:#333333\">hello</span>", 0, 1);
        ASSERT(r && strstr(r, "hello") != NULL,
               "dark fg text: text still present");
        free(r);
    }

    /* ── Bright foreground colors: allowed (max(r,g,b) >= 160) ─────── */

    /* White #FFFFFF (max=255) */
    {
        char *r = html_render(
            "<span style=\"color:white\">X</span>", 0, 1);
        ASSERT(r != NULL, "bright fg white: not NULL");
        ASSERT(strstr(r, "\033[38;2;") != NULL,
               "bright fg white: fg escape emitted");
        free(r);
    }

    /* Bright red #FF0000 (max=255) */
    {
        char *r = html_render(
            "<span style=\"color:#FF0000\">X</span>", 0, 1);
        ASSERT(r != NULL, "bright fg red: not NULL");
        ASSERT(strstr(r, "\033[38;2;255;0;0m") != NULL,
               "bright fg red: correct escape emitted");
        free(r);
    }

    /* CSS 'red' (#FF0000, max=255) */
    {
        char *r = html_render(
            "<span style=\"color:red\">X</span>", 0, 1);
        ASSERT(r != NULL, "bright fg named red: not NULL");
        ASSERT(strstr(r, "\033[38;2;") != NULL,
               "bright fg named red: fg escape emitted");
        free(r);
    }

    /* #0000CC dark-ish blue (max=204 >= 160) */
    {
        char *r = html_render(
            "<span style=\"color:#0000CC\">X</span>", 0, 1);
        ASSERT(r != NULL, "bright fg blue CC: not NULL");
        ASSERT(strstr(r, "\033[38;2;") != NULL,
               "bright fg blue CC: fg escape emitted");
        free(r);
    }

    /* Bright fg → fg-reset must also be present (to close the span) */
    {
        char *r = html_render(
            "<span style=\"color:#FF0000\">X</span> Y", 0, 1);
        ASSERT(r != NULL, "bright fg reset: not NULL");
        ASSERT(strstr(r, "\033[38;2;") != NULL,
               "bright fg reset: fg-open present");
        ASSERT(strstr(r, "\033[39m") != NULL,
               "bright fg reset: fg-reset present");
        free(r);
    }

    /* ── Style-balance still holds after filtering ──────────────────── */
    /* (bg suppressed → both bg_on=0 and bg_off=0, trivially balanced)  */
    assert_style_balanced(
        "<span style=\"background-color:#FF0000\">X</span> Y",
        "bg filtered: still balanced");
    assert_style_balanced(
        "<div style=\"background-color:#f4f4f4\">"
          "<span style=\"color:#333\">dark text</span>"
        "</div>",
        "bg+dark fg filtered: still balanced");
    assert_style_balanced(
        "<span style=\"color:#FF0000\">bright</span>"
        "<span style=\"color:#808080\">dark</span>",
        "bright+dark fg mix: still balanced");
}

/* ── URL isolation ─────────────────────────────────────────────────────── */

void test_html_render_url_isolation(void)
{
#define URL "https://example.com/path"
#define URL2 "http://other.org/x"

    /* 1. URL mid-text: must start on its own line */
    {
        char *r = html_render("before " URL " after", 80, 0);
        ASSERT(r != NULL, "url mid: not NULL");
        const char *u = strstr(r, URL);
        ASSERT(u != NULL, "url mid: URL present");
        ASSERT(u == r || *(u - 1) == '\n', "url mid: URL starts after newline");
        const char *a = u + strlen(URL);
        ASSERT(*a == '\n' || *a == '\0', "url mid: URL ends with newline");
        free(r);
    }

    /* 2. URL at start of text: no spurious leading blank line */
    {
        char *r = html_render(URL " after", 80, 0);
        ASSERT(r != NULL, "url start: not NULL");
        const char *u = strstr(r, URL);
        ASSERT(u != NULL, "url start: URL present");
        /* URL is at start → either r itself or after '\n' */
        ASSERT(u == r || *(u - 1) == '\n', "url start: URL at start or after newline");
        const char *a = u + strlen(URL);
        ASSERT(*a == '\n' || *a == '\0', "url start: URL followed by newline");
        /* following text appears after the URL */
        ASSERT(strstr(a, "after") != NULL || strstr(r, "after") > u,
               "url start: text after URL is present");
        free(r);
    }

    /* 3. URL at end of text: just the URL, nothing after */
    {
        char *r = html_render("before " URL, 80, 0);
        ASSERT(r != NULL, "url end: not NULL");
        const char *u = strstr(r, URL);
        ASSERT(u != NULL, "url end: URL present");
        ASSERT(u == r || *(u - 1) == '\n', "url end: URL on own line");
        free(r);
    }

    /* 4. http:// scheme also isolated */
    {
        char *r = html_render("visit " URL2 " now", 80, 0);
        ASSERT(r != NULL, "http url: not NULL");
        const char *u = strstr(r, URL2);
        ASSERT(u != NULL, "http url: URL present");
        ASSERT(u == r || *(u - 1) == '\n', "http url: starts on own line");
        free(r);
    }

    /* 5. Two adjacent URLs each on their own line */
    {
        char *r = html_render(URL " " URL2, 80, 0);
        ASSERT(r != NULL, "two urls: not NULL");
        const char *u1 = strstr(r, URL);
        const char *u2 = strstr(r, URL2);
        ASSERT(u1 != NULL && u2 != NULL, "two urls: both present");
        ASSERT(u1 < u2, "two urls: first before second");
        /* There must be a newline between them */
        char between[64] = {0};
        size_t gap = (size_t)(u2 - (u1 + strlen(URL)));
        if (gap < sizeof(between)) {
            memcpy(between, u1 + strlen(URL), gap);
            between[gap] = '\0';
        }
        ASSERT(strchr(between, '\n') != NULL, "two urls: newline between them");
        free(r);
    }

    /* 6. URL inside <p> tag: same isolation rules apply */
    {
        char *r = html_render("<p>see " URL " for details</p>", 80, 0);
        ASSERT(r != NULL, "url in p: not NULL");
        const char *u = strstr(r, URL);
        ASSERT(u != NULL, "url in p: URL present");
        ASSERT(u == r || *(u - 1) == '\n', "url in p: URL on own line");
        const char *a = u + strlen(URL);
        ASSERT(*a == '\n' || *a == '\0', "url in p: followed by newline");
        free(r);
    }

    /* 7. Style-balance is preserved when URL isolation adds newlines */
    assert_style_balanced("<b>bold " URL " text</b>", "url isolation: style balanced");

/* Helper: check condition without early return (safe even if ASSERT would abort). */
#define CHECK(cond, msg) do { \
    g_tests_run++; \
    if (!(cond)) { \
        printf("  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, msg); \
        g_tests_failed++; \
    } \
} while (0)

    /* 8. <a href="...">text</a>: href URL must appear in output */
    {
        char *r = html_render("<a href=\"" URL "\">Click here</a>", 80, 0);
        ASSERT(r != NULL, "anchor href: not NULL");
        CHECK(strstr(r, "Click here") != NULL, "anchor href: link text present");
        CHECK(strstr(r, URL) != NULL,           "anchor href: URL present in output");
        const char *u = strstr(r, URL);
        if (u) CHECK(u == r || *(u-1) == '\n',  "anchor href: URL on own line");
        free(r);
    }

    /* 9. <a href="#section">skip</a>: fragment-only href not emitted */
    {
        char *r = html_render("<a href=\"#section\">skip</a>", 80, 0);
        ASSERT(r != NULL, "anchor fragment: not NULL");
        CHECK(strstr(r, "#section") == NULL, "anchor fragment: not emitted");
        free(r);
    }

    /* 10. <a href="javascript:void(0)">skip</a>: js href not emitted */
    {
        char *r = html_render("<a href=\"javascript:void(0)\">skip</a>", 80, 0);
        ASSERT(r != NULL, "anchor js: not NULL");
        CHECK(strstr(r, "javascript:") == NULL, "anchor js: not emitted");
        free(r);
    }

#undef CHECK

#undef URL
#undef URL2
}

static void check_attr_entities(void) {
    /* Entities in attribute values: the shown URL and alt (EMAIL-348) */
    {
        char *r = html_render("<a href=\"https://example.org/news/?op=edit&amp;auth=abc123\">"
                              "edit</a><img alt=\"Q&amp;A\">", 0, 0);
        ASSERT(r != NULL, "a href entity: not NULL");
        ASSERT(strstr(r, "https://example.org/news/?op=edit&auth=abc123") != NULL,
               "a href entity: URL decoded");
        ASSERT(strstr(r, "&amp;") == NULL, "a href entity: no '&amp;' left");
        ASSERT(strstr(r, "[Q&A]") != NULL, "img alt entity: decoded");
        free(r);
    }
}

void test_html_render_url_color(void) {
    check_attr_entities();
    /* Plain-text URL in ANSI mode must be wrapped in blue (ESC[34m / ESC[39m) */
    {
        char *r = html_render("https://example.com/path", 80, 1);
        ASSERT(r != NULL, "url color: not NULL");
        ASSERT(strstr(r, "\033[34m") != NULL, "url color: opens blue");
        ASSERT(strstr(r, "\033[39m") != NULL, "url color: closes fg");
        ASSERT(strstr(r, "https://example.com/path") != NULL, "url color: URL present");
        free(r);
    }

    /* No ANSI in non-ANSI mode */
    {
        char *r = html_render("https://example.com/path", 80, 0);
        ASSERT(r != NULL, "url nocolor: not NULL");
        ASSERT(strstr(r, "\033[34m") == NULL, "url nocolor: no blue escape");
        free(r);
    }

    /* <a href> URL rendered blue */
    {
        char *r = html_render("<a href=\"https://click.example.com\">Click</a>", 80, 1);
        ASSERT(r != NULL, "url href color: not NULL");
        ASSERT(strstr(r, "\033[34m") != NULL, "url href color: opens blue");
        ASSERT(strstr(r, "https://click.example.com") != NULL, "url href color: URL present");
        free(r);
    }

    /* EMAIL-298: message text never brings its own escape sequences */
    {
        char *r = html_render("a &#27;]0;title&#7; b <img alt=\"\x1b[31mX\"> "
                              "<a href=\"http://x/\x1b[2J\">l</a> \xc2\x9b""31m", 80, 0);
        ASSERT(r != NULL, "sanitise: not NULL");
        ASSERT(strchr(r, 0x1b) == NULL, "sanitise: no ESC in output");
        ASSERT(strchr(r, 0x07) == NULL, "sanitise: no BEL in output");
        ASSERT(strstr(r, "\xc2\x9b") == NULL, "sanitise: no C1 CSI in output");
        free(r);
        r = html_render("<b>bold</b> &#27;[2J", 80, 1);
        ASSERT(r != NULL && strstr(r, "\033[1m") != NULL, "sanitise: own SGR stays");
        ASSERT(strstr(r, "\033[2J") == NULL, "sanitise: message CSI gone");
        free(r);
        char buf[] = "x\x1b]52;c;ZQ==\x07\ty\x7f\r\nz\xc2\x9f";
        html_sanitize_display(buf);
        ASSERT(strcmp(buf, "x?]52;c;ZQ==?\ty?\nz?") == 0, "sanitise: markers, \\t and \\n kept");
    }
}

void test_html_render_flat_siblings_linear(void) {
    /* EMAIL-300: 100k flat siblings must not take quadratic time. */
    enum { N = 100000 };
    char *html = malloc((size_t)N * 4 + 1);
    ASSERT(html != NULL, "flat: alloc");
    for (int i = 0; i < N; i++) memcpy(html + (size_t)i * 4, "<br>", 4);
    html[(size_t)N * 4] = '\0';
    struct timespec t0, t1;
    ASSERT(require_quiet_machine("the 100k siblings render") == 0, "flat: machine overloaded");
    clock_gettime(CLOCK_MONOTONIC, &t0);
    char *r = html_render(html, 80, 0);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double secs = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
    ASSERT(r != NULL, "flat: rendered");
    char took[96];
    snprintf(took, sizeof took, "flat: 100k siblings render in linear time (%.2f s, wanted below 3)", secs);
    ASSERT(secs < 3.0, took);
    free(r);
    free(html);
}
