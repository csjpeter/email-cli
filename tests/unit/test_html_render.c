/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-29 */
/* Unit tests of the HTML renderer. */
#include "test_helpers.h"
#include "html_render.h"
#include <string.h>
#include <stdlib.h>
#include <time.h>

/* All tests use html_medium_stub (every printable codepoint = 1 column). */

/* ── Style-balance helpers ────────────────────────────────────────────── */

/** Count non-overlapping occurrences of needle in s. */
static int count_str(const char *s, const char *needle) {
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
static void assert_style_balanced(const char *html, const char *label) {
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

/* 1. NULL input → NULL */
static void test_hr_1_null_input_null(void) {
    char *r = html_render(NULL, 0, 0);
    ASSERT(r == NULL, "render NULL: returns NULL");
}

/* 2. Empty input → empty string */
static void test_hr_2_empty_input_empty_string(void) {
    char *r = html_render("", 0, 0);
    ASSERT(r != NULL, "render empty: not NULL");
    ASSERT(*r == '\0', "render empty: empty string");
    free(r);
}

/* 3. Plain text passthrough */
static void test_hr_3_plain_text_passthrough(void) {
    char *r = html_render("Hello World", 0, 0);
    ASSERT(r && strcmp(r, "Hello World") == 0, "plain text passthrough");
    free(r);
}

/* 4. <b>X</b> → ansi=1: bold escapes */
static void test_hr_4_b_x_b_ansi_1_bold_escapes(void) {
    char *r = html_render("<b>X</b>", 0, 1);
    ASSERT(r != NULL, "bold ansi: not NULL");
    ASSERT(strstr(r, "\033[1m") != NULL, "bold ansi: bold on");
    ASSERT(strstr(r, "X") != NULL, "bold ansi: content");
    ASSERT(strstr(r, "\033[22m") != NULL, "bold ansi: bold off");
    free(r);
}

/* 5. <b>X</b> → ansi=0: no escapes, just X */
static void test_hr_5_b_x_b_ansi_0_escapes_just_x(void) {
    char *r = html_render("<b>X</b>", 0, 0);
    ASSERT(r && strcmp(r, "X") == 0, "bold plain: just X");
    free(r);
}

/* 6. <i>X</i> → ansi=1: italic escapes */
static void test_hr_6_i_x_i_ansi_1_italic_escapes(void) {
    char *r = html_render("<i>X</i>", 0, 1);
    ASSERT(r && strstr(r, "\033[3m") && strstr(r, "\033[23m"),
           "italic ansi: escapes present");
    free(r);
}

/* 7. <u>X</u> → ansi=1: underline escapes */
static void test_hr_7_u_x_u_ansi_1_underline_escapes(void) {
    char *r = html_render("<u>X</u>", 0, 1);
    ASSERT(r && strstr(r, "\033[4m") && strstr(r, "\033[24m"),
           "underline ansi: escapes present");
    free(r);
}

/* 8. <br> → \n */
static void test_hr_8_br_n(void) {
    char *r = html_render("<br>", 0, 0);
    ASSERT(r != NULL, "br: not NULL");
    ASSERT(strchr(r, '\n') != NULL, "br: contains newline");
    free(r);
}

/* 9. <p>A</p><p>B</p> → A\n\nB\n\n */
static void test_hr_9_p_p_p_b_p_n_nb_n_n(void) {
    char *r = html_render("<p>A</p><p>B</p>", 0, 0);
    ASSERT(r != NULL, "p p: not NULL");
    ASSERT(strcmp(r, "A\n\nB\n\n") == 0, "p p: paragraph separation");
    free(r);
}

/* 10. <h1> bold + blank line (ansi=1) */
static void test_hr_10_h1_bold_blank_ansi_1(void) {
    char *r = html_render("<h1>Title</h1>", 0, 1);
    ASSERT(r != NULL, "h1: not NULL");
    ASSERT(strstr(r, "\033[1m") != NULL, "h1: bold on");
    ASSERT(strstr(r, "Title") != NULL, "h1: title present");
    /* ends with \n\n */
    size_t len = strlen(r);
    ASSERT(len >= 2 && r[len-1] == '\n' && r[len-2] == '\n',
           "h1: ends with blank line");
    free(r);
}

/* 11. <ul><li>a</li><li>b</li></ul> → bullets */
static void test_hr_11_ul_li_li_li_b_li_ul_bullets(void) {
    char *r = html_render("<ul><li>a</li><li>b</li></ul>", 0, 0);
    ASSERT(r != NULL, "ul: not NULL");
    /* Should contain "a" and "b" on separate lines */
    ASSERT(strstr(r, "a") != NULL, "ul: contains a");
    ASSERT(strstr(r, "b") != NULL, "ul: contains b");
    /* Should contain bullet (U+2022 UTF-8: E2 80 A2) */
    ASSERT(strstr(r, "\xe2\x80\xa2") != NULL, "ul: contains bullet");
    free(r);
}

/* 12. <ol><li>a</li><li>b</li></ol> → numbered */
static void test_hr_12_ol_li_li_li_b_li_ol_numbered(void) {
    char *r = html_render("<ol><li>a</li><li>b</li></ol>", 0, 0);
    ASSERT(r != NULL, "ol: not NULL");
    ASSERT(strstr(r, "1.") != NULL, "ol: first item numbered");
    ASSERT(strstr(r, "2.") != NULL, "ol: second item numbered");
    ASSERT(strstr(r, "a") != NULL, "ol: item a");
    ASSERT(strstr(r, "b") != NULL, "ol: item b");
    free(r);
}

/* 13. <script> → empty output */
static void test_hr_13_script_empty_output(void) {
    char *r = html_render("<script>js()</script>", 0, 0);
    ASSERT(r != NULL, "script: not NULL");
    ASSERT(*r == '\0', "script: empty output");
    free(r);
}

/* 14. <style> → empty output */
static void test_hr_14_style_empty_output(void) {
    char *r = html_render("<style>body{color:red}</style>", 0, 0);
    ASSERT(r != NULL, "style: not NULL");
    ASSERT(*r == '\0', "style: empty output");
    free(r);
}

/* 15. Entities decoded in output */
static void test_hr_15_entities_decoded_output(void) {
    char *r = html_render("a &amp; b", 0, 0);
    ASSERT(r && strcmp(r, "a & b") == 0, "entity in render: decoded");
    free(r);
}

/* 16. Word-wrap: width=10 → lines <= 10 chars */
static void test_hr_16_word_wrap_width_10_10_chars(void) {
    char *r = html_render("Hello World Foo Bar Baz", 10, 0);
    ASSERT(r != NULL, "wrap: not NULL");
    /* Each line should be ≤ 10 chars */
    int ok = 1;
    const char *p = r;
    while (*p) {
        int linelen = 0;
        while (*p && *p != '\n') { linelen++; p++; }
        if (linelen > 10) { ok = 0; break; }
        if (*p == '\n') p++;
    }
    ASSERT(ok, "wrap width=10: all lines <= 10");
    free(r);
}

/* 17. width=0 → no line breaks from wrapping */
static void test_hr_17_width_0_breaks_from_wrapping(void) {
    char *r = html_render("Hello World Foo Bar Baz", 0, 0);
    ASSERT(r != NULL, "no wrap: not NULL");
    ASSERT(strchr(r, '\n') == NULL, "no wrap: no newlines");
    free(r);
}

/* 18. <img alt="kep"> → [kep] */
static void test_hr_18_img_alt_kep_kep(void) {
    char *r = html_render("<img alt=\"kep\">", 0, 0);
    ASSERT(r != NULL, "img alt: not NULL");
    ASSERT(strstr(r, "[kep]") != NULL, "img alt: [kep] in output");
    free(r);
}

/* 19. <a href="url">text</a> → link text + href URL emitted after */
static void test_hr_19_href_url_text_link_text_href_url_emitted(void) {
    char *r = html_render("<a href=\"http://example.com\">link text</a>", 0, 0);
    ASSERT(r != NULL, "a href: not NULL");
    ASSERT(strstr(r, "link text") != NULL, "a href: text present");
    ASSERT(strstr(r, "http://example.com") != NULL, "a href: URL present");
    free(r);
}

/* 20. <blockquote> → > prefix */
static void test_hr_20_blockquote_prefix(void) {
    char *r = html_render("<blockquote>text</blockquote>", 0, 0);
    ASSERT(r != NULL, "blockquote: not NULL");
    ASSERT(strstr(r, "> text") != NULL || strstr(r, ">text") != NULL,
           "blockquote: > prefix present");
    free(r);
}

/* 21. <strong> same as <b> */
static void test_hr_21_strong_same_as_b(void) {
    char *r = html_render("<strong>X</strong>", 0, 1);
    ASSERT(r && strstr(r, "\033[1m"), "strong: bold escape present");
    free(r);
}

/* 22. <em> same as <i> */
static void test_hr_22_em_same_as_i(void) {
    char *r = html_render("<em>X</em>", 0, 1);
    ASSERT(r && strstr(r, "\033[3m"), "em: italic escape present");
    free(r);
}

/* 23. Nested bold — only one pair of escapes */
static void test_hr_23_nested_bold_only_one_pair_escapes(void) {
    char *r = html_render("<b><b>X</b></b>", 0, 1);
    ASSERT(r != NULL, "nested bold: not NULL");
    /* Count \033[1m occurrences: should be exactly 1 */
    int cnt = 0;
    const char *p = r;
    while ((p = strstr(p, "\033[1m")) != NULL) { cnt++; p += 4; }
    ASSERT(cnt == 1, "nested bold: only one bold-on escape");
    free(r);
}

/* 24. <s>X</s> → ansi=1: strikethrough escapes */
static void test_hr_24_s_x_s_ansi_1_strikethrough_escapes(void) {
    char *r = html_render("<s>X</s>", 0, 1);
    ASSERT(r != NULL, "strike: not NULL");
    ASSERT(strstr(r, "\033[9m") != NULL, "strike: strike-on escape");
    ASSERT(strstr(r, "\033[29m") != NULL, "strike: strike-off escape");
    free(r);
}

/* 25. <del>X</del> → same as <s> */
static void test_hr_25_del_x_del_same_as_s(void) {
    char *r = html_render("<del>X</del>", 0, 1);
    ASSERT(r != NULL, "del: not NULL");
    ASSERT(strstr(r, "\033[9m") != NULL, "del: strike-on escape");
    free(r);
}

/* 26. <h2>Title</h2> → bold + blank line */
static void test_hr_26_h2_title_h2_bold_blank(void) {
    char *r = html_render("<h2>Title</h2>", 0, 1);
    ASSERT(r != NULL, "h2: not NULL");
    ASSERT(strstr(r, "\033[1m") != NULL, "h2: bold on");
    size_t len = strlen(r);
    ASSERT(len >= 2 && r[len-1] == '\n' && r[len-2] == '\n',
           "h2: ends with blank line");
    free(r);
}

/* 27. <hr> → line of dashes */
static void test_hr_27_hr_dashes(void) {
    char *r = html_render("<hr>", 0, 0);
    ASSERT(r != NULL, "hr: not NULL");
    ASSERT(strstr(r, "---") != NULL, "hr: contains dashes");
    free(r);
}

/* 28. <table><tr><td>A</td><td>B</td></tr></table> → A and B present */
static void test_hr_28_table_tr_td_td_td_b_td_tr_table_b_present(void) {
    char *r = html_render("<table><tr><td>A</td><td>B</td></tr></table>", 0, 0);
    ASSERT(r != NULL, "td: not NULL");
    ASSERT(strstr(r, "A") != NULL, "td: A present");
    ASSERT(strstr(r, "B") != NULL, "td: B present");
    free(r);
}

/* 29. <th>Head</th> → heading content present */
static void test_hr_29_th_head_th_heading_content_present(void) {
    char *r = html_render("<table><tr><th>Head</th></tr></table>", 0, 0);
    ASSERT(r != NULL, "th: not NULL");
    ASSERT(strstr(r, "Head") != NULL, "th: heading present");
    free(r);
}

/* 30. <input value="val"> → value in output */
static void test_hr_30_input_value_val_value_output(void) {
    char *r = html_render("<input value=\"val\">", 0, 0);
    ASSERT(r != NULL, "input val: not NULL");
    ASSERT(strstr(r, "val") != NULL, "input val: value present");
    free(r);
}

/* 31. <pre> mode — no word-wrap, newlines preserved */
static void test_hr_31_pre_mode_word_wrap_newlines_preserved(void) {
    char *r = html_render("<pre>line1\nline2</pre>", 5, 0);
    ASSERT(r != NULL, "pre: not NULL");
    ASSERT(strstr(r, "line1") != NULL, "pre: line1 present");
    ASSERT(strstr(r, "line2") != NULL, "pre: line2 present");
    /* pre should not word-wrap even with width=5 */
    ASSERT(strstr(r, "line1\nline2") != NULL, "pre: newline preserved");
    free(r);
}

/* 32. Multi-byte UTF-8 word-wrap */
static void test_hr_32_multi_byte_utf_8_word_wrap(void) {
    /* "árvíztűrő" is 9 chars, each 2-byte UTF-8 → 9 visible cols */
    char *r = html_render("\xc3\xa1rv\xc3\xadzt\xc5\xb1r\xc5\x91 world", 8, 0);
    ASSERT(r != NULL, "utf8 wrap: not NULL");
    /* must not crash and must contain both words */
    ASSERT(strstr(r, "world") != NULL, "utf8 wrap: world present");
    free(r);
}

/* 33. ANSI skip in visible width — ANSI escapes not counted as columns */
static void test_hr_33_ansi_skip_visible_width_ansi_escapes_not(void) {
    char *r = html_render("<b>Hello World Foo Bar</b>", 12, 1);
    ASSERT(r != NULL, "ansi vis_width: not NULL");
    /* Lines should still wrap at 12 visible columns despite ANSI escapes */
    int ok = 1;
    const char *p = r;
    while (*p) {
        int vis = 0;
        while (*p && *p != '\n') {
            if (*p == '\033') {
                while (*p && *p != 'm') p++;
                if (*p) p++;
            } else { vis++; p++; }
        }
        if (vis > 12) { ok = 0; break; }
        if (*p == '\n') p++;
    }
    ASSERT(ok, "ansi vis_width: wrap respects visible cols");
    free(r);
}

/* 34. style="font-weight:bold" → bold escape (parse_style) */
static void test_hr_34_style_font_weight_bold_bold_escape_parse(void) {
    char *r = html_render("<span style=\"font-weight:bold\">X</span>", 0, 1);
    ASSERT(r != NULL, "style bold: not NULL");
    ASSERT(strstr(r, "\033[1m") != NULL, "style bold: bold escape present");
    free(r);
}

/* 35. style="font-style:italic" → italic escape */
static void test_hr_35_style_font_style_italic_italic_escape(void) {
    char *r = html_render("<span style=\"font-style:italic\">X</span>", 0, 1);
    ASSERT(r != NULL, "style italic: not NULL");
    ASSERT(strstr(r, "\033[3m") != NULL, "style italic: italic escape present");
    free(r);
}

/* 36. style="text-decoration:underline" → underline escape */
static void test_hr_36_style_text_decoration_underline_underline(void) {
    char *r = html_render("<span style=\"text-decoration:underline\">X</span>", 0, 1);
    ASSERT(r != NULL, "style uline: not NULL");
    ASSERT(strstr(r, "\033[4m") != NULL, "style uline: underline escape present");
    free(r);
}

/* 37. style="color:#FF0000" → 24-bit ANSI color escape */
static void test_hr_37_style_color_ff0000_24_bit_ansi_color_escape(void) {
    char *r = html_render("<span style=\"color:#FF0000\">X</span>", 0, 1);
    ASSERT(r != NULL, "style color hex6: not NULL");
    /* Should contain \033[38;2;255;0;0m */
    ASSERT(strstr(r, "\033[38;2;255;0;0m") != NULL, "style color #RRGGBB: escape present");
    free(r);
}

/* 38. style="color:#F00" → 24-bit ANSI (shorthand #RGB) */
static void test_hr_38_style_color_f00_24_bit_ansi_shorthand_rgb(void) {
    char *r = html_render("<span style=\"color:#F00\">X</span>", 0, 1);
    ASSERT(r != NULL, "style color hex3: not NULL");
    ASSERT(strstr(r, "\033[38;2;") != NULL, "style color #RGB: escape present");
    free(r);
}

/* 39. style="color:red" → named CSS color → ANSI escape */
static void test_hr_39_style_color_red_named_css_color_ansi_escape(void) {
    char *r = html_render("<span style=\"color:red\">X</span>", 0, 1);
    ASSERT(r != NULL, "style color named: not NULL");
    ASSERT(strstr(r, "\033[38;2;") != NULL, "style color name: escape present");
    free(r);
}

/* 40. style="background-color:blue" → bg colors suppressed */
static void test_hr_40_style_background_color_blue_bg_colors(void) {
    char *r = html_render("<span style=\"background-color:blue\">X</span>", 0, 1);
    ASSERT(r != NULL, "style bgcolor: not NULL");
    ASSERT(strstr(r, "\033[48;2;") == NULL, "style bgcolor: bg escape suppressed");
    ASSERT(strstr(r, "X") != NULL, "style bgcolor: text still present");
    free(r);
}

/* 41. style="background-color:#0000FF" → bg colors suppressed */
static void test_hr_41_style_background_color_0000ff_bg_colors(void) {
    char *r = html_render("<span style=\"background-color:#0000FF\">X</span>", 0, 1);
    ASSERT(r != NULL, "style bgcolor hex: not NULL");
    ASSERT(strstr(r, "\033[48;2;") == NULL, "style bgcolor hex: bg escape suppressed");
    ASSERT(strstr(r, "X") != NULL, "style bgcolor hex: text still present");
    free(r);
}

/* 42. 3-byte UTF-8 text in html_render (triggers utf8_adv 3-byte path) */
static void test_hr_42_3_byte_utf_8_text_html_render_triggers_utf8(void) {
    /* U+4E2D = \xe4\xb8\xad (3-byte), U+6587 = \xe6\x96\x87 (3-byte) */
    char *r = html_render("\xe4\xb8\xad\xe6\x96\x87 hello", 0, 0);
    ASSERT(r != NULL, "utf8 3byte: not NULL");
    ASSERT(strstr(r, "hello") != NULL, "utf8 3byte: ASCII present");
    free(r);
}

/* 43. 4-byte UTF-8 text (triggers utf8_adv 4-byte path) */
static void test_hr_43_4_byte_utf_8_text_triggers_utf8_adv_4_byte(void) {
    /* U+1F600 = \xf0\x9f\x98\x80 (4-byte emoji) */
    char *r = html_render("\xf0\x9f\x98\x80 hello", 0, 0);
    ASSERT(r != NULL, "utf8 4byte: not NULL");
    ASSERT(strstr(r, "hello") != NULL, "utf8 4byte: ASCII present");
    free(r);
}

/* 44. Invalid hex digit in CSS color (hex_val returns 0 for unknown char)
 *     #GGGGGG parses to black (0,0,0); max=0 < 160 → dark fg suppressed */
static void test_hr_44_invalid_hex_digit_css_color_hex_val_returns_0(void) {
    char *r = html_render("<span style=\"color:#GGGGGG\">X</span>", 0, 1);
    ASSERT(r != NULL, "hex_val invalid: not NULL");
    /* Black (0,0,0) is too dark — suppressed under color-filter policy */
    ASSERT(strstr(r, "\033[38;2;") == NULL, "hex_val invalid: dark color suppressed");
    ASSERT(strstr(r, "X") != NULL, "hex_val invalid: text still present");
    free(r);
}

/* 45. ANSI escape in img alt → str_vis_width ANSI skip path (lines 73-74) */
static void test_hr_45_ansi_escape_img_alt_str_vis_width_ansi_skip(void) {
    /* alt attribute contains an ANSI escape → str_vis_width must skip it */
    char *r = html_render("<img alt=\"\033[1mBold\033[0m\">", 0, 0);
    ASSERT(r != NULL, "ansi in img alt: not NULL");
    /* The alt text is rendered as [<alt>] — content is visible part */
    ASSERT(strstr(r, "Bold") != NULL, "ansi in img alt: text visible");
    free(r);
}

/* 46. <img alt=" "> (space only) → no [ ] rendered (is_blank_str) */
static void test_hr_46_img_alt_space_only_rendered_blank_str(void) {
    char *r = html_render("<img alt=\" \">", 0, 0);
    ASSERT(r != NULL, "img blank alt space: not NULL");
    ASSERT(strstr(r, "[") == NULL, "img blank alt space: no [ ] output");
    free(r);
}

/* 47. <img alt> with nbsp-only (U+00A0) → no [ ] rendered */
static void test_hr_47_img_alt_nbsp_only_u_00a0_rendered(void) {
    /* \xC2\xA0 = UTF-8 encoding of U+00A0 NON-BREAKING SPACE */
    char *r = html_render("<img alt=\"\xC2\xA0\">", 0, 0);
    ASSERT(r != NULL, "img nbsp alt: not NULL");
    ASSERT(strstr(r, "[") == NULL, "img nbsp alt: no [ ] output");
    free(r);
}

/* 48. <img alt> with zwnj-only (U+200C) → no [ ] rendered */
static void test_hr_48_img_alt_zwnj_only_u_200c_rendered(void) {
    /* \xE2\x80\x8C = UTF-8 encoding of U+200C ZERO WIDTH NON-JOINER */
    char *r = html_render("<img alt=\"\xE2\x80\x8C\">", 0, 0);
    ASSERT(r != NULL, "img zwnj alt: not NULL");
    ASSERT(strstr(r, "[") == NULL, "img zwnj alt: no [ ] output");
    free(r);
}

/* 49. &zwnj; entity → invisible (zero-width), does not appear as text */
static void test_hr_49_zwnj_entity_invisible_zero_width_does_not(void) {
    char *r = html_render("A&zwnj;B", 0, 0);
    ASSERT(r != NULL, "zwnj entity: not NULL");
    /* zwnj is U+200C, zero-width: text must contain A and B */
    ASSERT(strstr(r, "A") != NULL, "zwnj entity: A present");
    ASSERT(strstr(r, "B") != NULL, "zwnj entity: B present");
    /* must NOT contain literal "&zwnj;" */
    ASSERT(strstr(r, "&zwnj;") == NULL, "zwnj entity: not literal");
    free(r);
}

/* 50. compact_lines: many consecutive blank lines collapsed to one */
static void test_hr_50_compact_many_consecutive_blank_collapsed_one(void) {
    /* Many <div> / <tr> blocks in a row produce multiple blank lines */
    char *r = html_render(
        "<div>A</div><div></div><div></div><div></div>"
        "<div></div><div></div><div>B</div>", 0, 0);
    ASSERT(r != NULL, "compact: not NULL");
    ASSERT(strstr(r, "A") != NULL, "compact: A present");
    ASSERT(strstr(r, "B") != NULL, "compact: B present");
    /* Must not have more than one consecutive blank line between A and B */
    const char *a = strstr(r, "A");
    const char *b = strstr(r, "B");
    ASSERT(a && b && b > a, "compact: A before B");
    /* Count blank lines (consecutive \n\n) between A and B */
    int max_blanks = 0, cur_blanks = 0;
    for (const char *p = a; p < b; p++) {
        if (*p == '\n') { cur_blanks++; if (cur_blanks > max_blanks) max_blanks = cur_blanks; }
        else            { cur_blanks = 0; }
    }
    ASSERT(max_blanks <= 2, "compact: at most one blank line between blocks");
    free(r);
}

/* 51. compact_lines: paragraph spacing preserved (≤1 blank line kept) */
static void test_hr_51_compact_paragraph_spacing_preserved_1_blank(void) {
    char *r = html_render("<p>A</p><p>B</p>", 0, 0);
    ASSERT(r != NULL, "compact para: not NULL");
    /* compact_lines must not strip intentional paragraph blank line */
    ASSERT(strstr(r, "A\n\nB") != NULL, "compact para: blank line preserved");
    free(r);
}

/* 52. <a style="text-decoration:underline"> must not bleed underline to
 *     subsequent text — parse_style depth counters must be balanced by
 *     traverse() even when tag_close has no handler for <a>. */
static void test_hr_52_style_text_decoration_underline_must_not(void) {
    char *r = html_render(
        "<a style=\"text-decoration:underline\">link</a> normal", 0, 1);
    ASSERT(r != NULL, "style bleed: not NULL");
    /* The underline-off escape must appear after the link */
    ASSERT(strstr(r, "\033[24m") != NULL, "style bleed: underline closed");
    /* After the underline close, 'normal' must follow without underline-on */
    const char *off = strstr(r, "\033[24m");
    ASSERT(off != NULL && strstr(off, "normal") != NULL,
           "style bleed: 'normal' comes after underline-off");
    /* Must not re-open underline before 'normal' */
    const char *after_off = off + 5;  /* skip \033[24m */
    const char *uline_on = strstr(after_off, "\033[4m");
    const char *normal_pos = strstr(after_off, "normal");
    ASSERT(normal_pos != NULL, "style bleed: 'normal' found after off");
    ASSERT(uline_on == NULL || uline_on > normal_pos,
           "style bleed: no underline-on before 'normal'");
    free(r);
}

/* 53. <span style="font-weight:bold"> on non-<b> element — bold must
 *     be closed when </span> is processed. */
static void test_hr_53_span_style_font_weight_bold_non_b_element(void) {
    char *r = html_render(
        "<span style=\"font-weight:bold\">bold</span> plain", 0, 1);
    ASSERT(r != NULL, "span bold: not NULL");
    ASSERT(strstr(r, "\033[22m") != NULL, "span bold: bold closed");
    const char *off = strstr(r, "\033[22m");
    ASSERT(off && strstr(off, "plain") != NULL,
           "span bold: 'plain' after bold-off");
    free(r);
}

/* 55. compact_lines: trailing whitespace trimmed from lines */
static void test_hr_55_compact_trailing_whitespace_trimmed_from(void) {
    /* <pre> preserves whitespace; inject spaces at end of a line */
    char *r = html_render("<pre>hello   \nworld</pre>", 0, 0);
    ASSERT(r != NULL, "compact trim: not NULL");
    /* trailing spaces on "hello   " line must be trimmed */
    ASSERT(strstr(r, "hello   ") == NULL, "compact trim: trailing spaces removed");
    ASSERT(strstr(r, "hello") != NULL,    "compact trim: hello still present");
    free(r);
}

/* 56. <a style="color:#FF0000"> must not bleed foreground color to
 *     subsequent text — apply_color depth counter balanced by traverse(). */
static void test_hr_56_style_color_ff0000_must_not_bleed_foreground(void) {
    char *r = html_render(
        "<a style=\"color:#FF0000\">red link</a> normal", 0, 1);
    ASSERT(r != NULL, "color bleed fg: not NULL");
    /* Default-fg reset \033[39m must appear after the link */
    ASSERT(strstr(r, "\033[39m") != NULL, "color bleed fg: fg reset present");
    /* 'normal' must come after the reset */
    const char *reset = strstr(r, "\033[39m");
    ASSERT(reset && strstr(reset, "normal") != NULL,
           "color bleed fg: 'normal' after fg reset");
    free(r);
}

/* 57. <span style="background-color:#0000FF"> — bg suppressed,
 *     no bleed possible, 'after' renders in default colors. */
static void test_hr_57_span_style_background_color_0000ff_bg(void) {
    char *r = html_render(
        "<span style=\"background-color:#0000FF\">bg</span> after", 0, 1);
    ASSERT(r != NULL, "color bleed bg: not NULL");
    ASSERT(strstr(r, "\033[48;2;") == NULL, "color bleed bg: bg escape suppressed");
    ASSERT(strstr(r, "\033[49m")   == NULL, "color bleed bg: no bg reset needed");
    ASSERT(strstr(r, "after") != NULL, "color bleed bg: 'after' present");
    free(r);
}

void test_html_render(void) {
    RUN_TEST(test_hr_1_null_input_null);
    RUN_TEST(test_hr_2_empty_input_empty_string);
    RUN_TEST(test_hr_3_plain_text_passthrough);
    RUN_TEST(test_hr_4_b_x_b_ansi_1_bold_escapes);
    RUN_TEST(test_hr_5_b_x_b_ansi_0_escapes_just_x);
    RUN_TEST(test_hr_6_i_x_i_ansi_1_italic_escapes);
    RUN_TEST(test_hr_7_u_x_u_ansi_1_underline_escapes);
    RUN_TEST(test_hr_8_br_n);
    RUN_TEST(test_hr_9_p_p_p_b_p_n_nb_n_n);
    RUN_TEST(test_hr_10_h1_bold_blank_ansi_1);
    RUN_TEST(test_hr_11_ul_li_li_li_b_li_ul_bullets);
    RUN_TEST(test_hr_12_ol_li_li_li_b_li_ol_numbered);
    RUN_TEST(test_hr_13_script_empty_output);
    RUN_TEST(test_hr_14_style_empty_output);
    RUN_TEST(test_hr_15_entities_decoded_output);
    RUN_TEST(test_hr_16_word_wrap_width_10_10_chars);
    RUN_TEST(test_hr_17_width_0_breaks_from_wrapping);
    RUN_TEST(test_hr_18_img_alt_kep_kep);
    RUN_TEST(test_hr_19_href_url_text_link_text_href_url_emitted);
    RUN_TEST(test_hr_20_blockquote_prefix);
    RUN_TEST(test_hr_21_strong_same_as_b);
    RUN_TEST(test_hr_22_em_same_as_i);
    RUN_TEST(test_hr_23_nested_bold_only_one_pair_escapes);
    RUN_TEST(test_hr_24_s_x_s_ansi_1_strikethrough_escapes);
    RUN_TEST(test_hr_25_del_x_del_same_as_s);
    RUN_TEST(test_hr_26_h2_title_h2_bold_blank);
    RUN_TEST(test_hr_27_hr_dashes);
    RUN_TEST(test_hr_28_table_tr_td_td_td_b_td_tr_table_b_present);
    RUN_TEST(test_hr_29_th_head_th_heading_content_present);
    RUN_TEST(test_hr_30_input_value_val_value_output);
    RUN_TEST(test_hr_31_pre_mode_word_wrap_newlines_preserved);
    RUN_TEST(test_hr_32_multi_byte_utf_8_word_wrap);
    RUN_TEST(test_hr_33_ansi_skip_visible_width_ansi_escapes_not);
    RUN_TEST(test_hr_34_style_font_weight_bold_bold_escape_parse);
    RUN_TEST(test_hr_35_style_font_style_italic_italic_escape);
    RUN_TEST(test_hr_36_style_text_decoration_underline_underline);
    RUN_TEST(test_hr_37_style_color_ff0000_24_bit_ansi_color_escape);
    RUN_TEST(test_hr_38_style_color_f00_24_bit_ansi_shorthand_rgb);
    RUN_TEST(test_hr_39_style_color_red_named_css_color_ansi_escape);
    RUN_TEST(test_hr_40_style_background_color_blue_bg_colors);
    RUN_TEST(test_hr_41_style_background_color_0000ff_bg_colors);
    RUN_TEST(test_hr_42_3_byte_utf_8_text_html_render_triggers_utf8);
    RUN_TEST(test_hr_43_4_byte_utf_8_text_triggers_utf8_adv_4_byte);
    RUN_TEST(test_hr_44_invalid_hex_digit_css_color_hex_val_returns_0);
    RUN_TEST(test_hr_45_ansi_escape_img_alt_str_vis_width_ansi_skip);
    RUN_TEST(test_hr_46_img_alt_space_only_rendered_blank_str);
    RUN_TEST(test_hr_47_img_alt_nbsp_only_u_00a0_rendered);
    RUN_TEST(test_hr_48_img_alt_zwnj_only_u_200c_rendered);
    RUN_TEST(test_hr_49_zwnj_entity_invisible_zero_width_does_not);
    RUN_TEST(test_hr_50_compact_many_consecutive_blank_collapsed_one);
    RUN_TEST(test_hr_51_compact_paragraph_spacing_preserved_1_blank);
    RUN_TEST(test_hr_52_style_text_decoration_underline_must_not);
    RUN_TEST(test_hr_53_span_style_font_weight_bold_non_b_element);
    RUN_TEST(test_hr_55_compact_trailing_whitespace_trimmed_from);
    RUN_TEST(test_hr_56_style_color_ff0000_must_not_bleed_foreground);
    RUN_TEST(test_hr_57_span_style_background_color_0000ff_bg);
}

/* ── Style-balance comprehensive tests ───────────────────────────────── */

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
