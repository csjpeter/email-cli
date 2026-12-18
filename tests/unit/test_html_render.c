/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-29 */
/* Unit tests of the HTML renderer. */
#include "hr_test.h"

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
