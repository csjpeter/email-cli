/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-29 */
/* Unit tests of the HTML parser. */
#include "test_helpers.h"
#include "html_parser.h"
#include "raii.h"
#include <string.h>
#include <stdlib.h>

/* The entity cases at the edges: out of range, and in attribute values. */
static void check_entity_edges(void) {
    /* 38. Codepoint > 0x10FFFF → cp_to_utf8 returns 0 (entity dropped) */
    {
        /* &#x200000; is 0x200000 > 0x10FFFF → cp_to_utf8 returns 0, entity skipped */
        RAII_HTML_NODE HtmlNode *r = html_parse("&#x200000;");
        ASSERT(r != NULL, "cp>0x10FFFF: root not NULL");
        /* Entity is dropped: text node has empty text or no children */
        HtmlNode *c = r->first_child;
        /* Either no child (empty text) or text is empty string */
        if (c) {
            ASSERT(c->type == HTML_NODE_TEXT, "cp>0x10FFFF: text node type");
            ASSERT(c->text != NULL && c->text[0] == '\0',
                   "cp>0x10FFFF: entity dropped → empty text");
        }
    }

    /* 39. Attribute values are entity-decoded like text (EMAIL-348) */
    {
        static const struct { const char *html, *want, *what; } CASES[] = {
            {"<a href=\"u?a=1&amp;b=2\">x</a>",  "u?a=1&b=2",  "attr: named, double quoted"},
            {"<a href='u?a=1&#38;b=2'>x</a>",    "u?a=1&b=2",  "attr: decimal, single quoted"},
            {"<a href=\"u?a=1&#x26;b=2\">x</a>", "u?a=1&b=2",  "attr: hex"},
            {"<a href=u?a=1&amp;b=2>x</a>",      "u?a=1&b=2",  "attr: unquoted, ends at '>'"},
            {"<a href=u?a=1&amp;b=2 id=i>x</a>", "u?a=1&b=2",  "attr: unquoted, ends at space"},
            {"<a href=\"u?a=1&b=2&foo;&\">x</a>", "u?a=1&b=2&foo;&",
                                                 "attr: bare '&' and unknown entity stay"},
            {"<a href=\"&#27;[2J\">x</a>",       "?[2J",       "attr: no control character"},
        };
        for (size_t i = 0; i < sizeof(CASES) / sizeof(CASES[0]); i++) {
            RAII_HTML_NODE HtmlNode *r = html_parse(CASES[i].html);
            const char *v = r ? html_attr_get(r->first_child, "href") : NULL;
            ASSERT(v && strcmp(v, CASES[i].want) == 0, CASES[i].what);
        }
        RAII_HTML_NODE HtmlNode *r = html_parse("<img alt=\"Q&amp;A &eacute;\" title=\"\">");
        const char *alt = r ? html_attr_get(r->first_child, "alt") : NULL;
        ASSERT(alt && strcmp(alt, "Q&A \xc3\xa9") == 0, "attr: img alt decoded");
    }
}

/* 1. NULL input → NULL */
static void test_hp_1_null_input_null(void) {
    HtmlNode *r = html_parse(NULL);
    ASSERT(r == NULL, "html_parse(NULL) should return NULL");
}

/* 2. Empty string → root with no children */
static void test_hp_2_empty_string_root_children(void) {
    HtmlNode *r = html_parse("");
    ASSERT(r != NULL, "html_parse empty: root not NULL");
    ASSERT(r->first_child == NULL, "html_parse empty: no children");
    html_node_free(r);
}

/* 3. Plain text → single TEXT child */
static void test_hp_3_plain_text_single_text_child(void) {
    HtmlNode *r = html_parse("Hello World");
    ASSERT(r != NULL, "plain text: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c != NULL, "plain text: has child");
    ASSERT(c->type == HTML_NODE_TEXT, "plain text: child is TEXT");
    ASSERT(strcmp(c->text, "Hello World") == 0, "plain text: content matches");
    html_node_free(r);
}

/* 4. <b>text</b> → ELEMENT(b) → TEXT child */
static void test_hp_4_b_text_b_element_b_text_child(void) {
    HtmlNode *r = html_parse("<b>text</b>");
    ASSERT(r != NULL, "b: root not NULL");
    HtmlNode *b = r->first_child;
    ASSERT(b != NULL, "b: element present");
    ASSERT(b->type == HTML_NODE_ELEMENT, "b: type ELEMENT");
    ASSERT(strcmp(b->tag, "b") == 0, "b: tag is 'b'");
    HtmlNode *txt = b->first_child;
    ASSERT(txt != NULL, "b: has text child");
    ASSERT(txt->type == HTML_NODE_TEXT, "b: child is TEXT");
    ASSERT(strcmp(txt->text, "text") == 0, "b: text content matches");
    html_node_free(r);
}

/* 5. Void element <br> — no children */
static void test_hp_5_void_element_br_children(void) {
    HtmlNode *r = html_parse("<br>");
    ASSERT(r != NULL, "br: root not NULL");
    HtmlNode *br = r->first_child;
    ASSERT(br != NULL, "br: element present");
    ASSERT(strcmp(br->tag, "br") == 0, "br: tag is 'br'");
    ASSERT(br->first_child == NULL, "br: no children");
    html_node_free(r);
}

/* 6. Self-closing <br/> — no children */
static void test_hp_6_self_closing_br_children(void) {
    HtmlNode *r = html_parse("<br/>");
    ASSERT(r != NULL, "br/: root not NULL");
    HtmlNode *br = r->first_child;
    ASSERT(br != NULL, "br/: element present");
    ASSERT(br->first_child == NULL, "br/: no children");
    html_node_free(r);
}

/* 7. Attributes: double-quoted */
static void test_hp_7_attributes_double_quoted(void) {
    HtmlNode *r = html_parse("<img src=\"foo.png\" alt=\"bar\">");
    ASSERT(r != NULL, "attrs: root not NULL");
    HtmlNode *img = r->first_child;
    ASSERT(img != NULL, "attrs: img present");
    const char *src = html_attr_get(img, "src");
    const char *alt = html_attr_get(img, "alt");
    ASSERT(src && strcmp(src, "foo.png") == 0, "attrs: src matches");
    ASSERT(alt && strcmp(alt, "bar") == 0, "attrs: alt matches");
    html_node_free(r);
}

/* 8. Attributes: unquoted */
static void test_hp_8_attributes_unquoted(void) {
    HtmlNode *r = html_parse("<input type=text>");
    ASSERT(r != NULL, "unquoted attr: root not NULL");
    HtmlNode *inp = r->first_child;
    ASSERT(inp != NULL, "unquoted attr: input present");
    const char *type = html_attr_get(inp, "type");
    ASSERT(type && strcmp(type, "text") == 0, "unquoted attr: type matches");
    html_node_free(r);
}

/* 9. Boolean attribute */
static void test_hp_9_boolean_attribute(void) {
    HtmlNode *r = html_parse("<input disabled>");
    ASSERT(r != NULL, "bool attr: root not NULL");
    HtmlNode *inp = r->first_child;
    ASSERT(inp != NULL, "bool attr: input present");
    const char *dis = html_attr_get(inp, "disabled");
    ASSERT(dis != NULL, "bool attr: disabled present");
    html_node_free(r);
}

/* 10. Entity: &amp; → & */
static void test_hp_10_entity_amp(void) {
    HtmlNode *r = html_parse("a &amp; b");
    ASSERT(r != NULL, "entity amp: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "entity amp: text node");
    ASSERT(strcmp(c->text, "a & b") == 0, "entity amp: decoded");
    html_node_free(r);
}

/* 11. Entity: &lt; → < */
static void test_hp_11_entity_lt(void) {
    HtmlNode *r = html_parse("&lt;tag&gt;");
    ASSERT(r != NULL, "entity lt gt: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "entity lt gt: text node");
    ASSERT(strcmp(c->text, "<tag>") == 0, "entity lt gt: decoded");
    html_node_free(r);
}

/* 12. Entity: &nbsp; → UTF-8 0xC2 0xA0 */
static void test_hp_12_entity_nbsp_utf_8_0xc2_0xa0(void) {
    HtmlNode *r = html_parse("&nbsp;");
    ASSERT(r != NULL, "entity nbsp: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "entity nbsp: text node");
    ASSERT(c->text && (unsigned char)c->text[0] == 0xC2
           && (unsigned char)c->text[1] == 0xA0, "entity nbsp: UTF-8 correct");
    html_node_free(r);
}

/* 13. Numeric entity: &#65; → 'A' */
static void test_hp_13_numeric_entity_65(void) {
    HtmlNode *r = html_parse("&#65;");
    ASSERT(r != NULL, "entity #65: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "entity #65: text node");
    ASSERT(c->text && c->text[0] == 'A', "entity #65: decoded to A");
    html_node_free(r);
}

/* 14. Hex entity: &#x41; → 'A' */
static void test_hp_14_hex_entity_x41(void) {
    HtmlNode *r = html_parse("&#x41;");
    ASSERT(r != NULL, "entity #x41: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "entity #x41: text node");
    ASSERT(c->text && c->text[0] == 'A', "entity #x41: decoded to A");
    html_node_free(r);
}

/* 15. Comment ignored */
static void test_hp_15_comment_ignored(void) {
    HtmlNode *r = html_parse("<!-- foo -->bar");
    ASSERT(r != NULL, "comment: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c != NULL, "comment: has child");
    ASSERT(c->type == HTML_NODE_TEXT, "comment: child is TEXT");
    ASSERT(strcmp(c->text, "bar") == 0, "comment: only text after comment");
    html_node_free(r);
}

/* 16. <script> body not in tree */
static void test_hp_16_script_body_not_tree(void) {
    HtmlNode *r = html_parse("<script>alert(1)</script>after");
    ASSERT(r != NULL, "script: root not NULL");
    HtmlNode *c = r->first_child;
    /* Should be text "after", not the script content */
    ASSERT(c != NULL, "script: has child");
    ASSERT(c->type == HTML_NODE_TEXT, "script: child is TEXT");
    ASSERT(strcmp(c->text, "after") == 0, "script: only text after script");
    html_node_free(r);
}

/* 17. <style> body not in tree */
static void test_hp_17_style_body_not_tree(void) {
    HtmlNode *r = html_parse("<style>body{color:red}</style>text");
    ASSERT(r != NULL, "style: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c != NULL, "style: has child");
    ASSERT(c->type == HTML_NODE_TEXT, "style: child is TEXT");
    ASSERT(strcmp(c->text, "text") == 0, "style: only text after style");
    html_node_free(r);
}

/* 18. Bad close tag — no crash, best-effort */
static void test_hp_18_bad_close_tag_crash_best_effort(void) {
    HtmlNode *r = html_parse("<b>bold</x>after");
    ASSERT(r != NULL, "bad close: root not NULL");
    /* Just ensure no crash and root is valid */
    html_node_free(r);
}

/* 19. Nested elements */
static void test_hp_19_nested_elements(void) {
    HtmlNode *r = html_parse("<div><p><b>x</b></p></div>");
    ASSERT(r != NULL, "nested: root not NULL");
    HtmlNode *div = r->first_child;
    ASSERT(div && strcmp(div->tag, "div") == 0, "nested: div");
    HtmlNode *p = div->first_child;
    ASSERT(p && strcmp(p->tag, "p") == 0, "nested: p inside div");
    HtmlNode *b = p->first_child;
    ASSERT(b && strcmp(b->tag, "b") == 0, "nested: b inside p");
    HtmlNode *txt = b->first_child;
    ASSERT(txt && txt->type == HTML_NODE_TEXT, "nested: text inside b");
    ASSERT(strcmp(txt->text, "x") == 0, "nested: text content");
    html_node_free(r);
}

/* 20. html_node_free(NULL) — no crash */
static void test_hp_20_html_node_free_null_crash(void) {
    html_node_free(NULL); /* must not crash */
    ASSERT(1, "html_node_free(NULL): no crash");
}

/* 21. html_attr_get on NULL — no crash */
static void test_hp_21_html_attr_get_null_crash(void) {
    const char *v = html_attr_get(NULL, "foo");
    ASSERT(v == NULL, "html_attr_get(NULL): returns NULL");
}

/* 22. Numeric entity in BMP (3-byte UTF-8): &#x2022; → U+2022 bullet */
static void test_hp_22_numeric_entity_bmp_3_byte_utf_8_x2022_u_2022(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("&#x2022;");
    ASSERT(r != NULL, "entity bullet hex: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "entity bullet hex: text node");
    /* U+2022 = E2 80 A2 in UTF-8 */
    ASSERT(c->text &&
           (unsigned char)c->text[0] == 0xE2 &&
           (unsigned char)c->text[1] == 0x80 &&
           (unsigned char)c->text[2] == 0xA2,
           "entity bullet hex: 3-byte UTF-8");
}

/* 23. Hex entity with uppercase A-F: &#xA0; → U+00A0 non-breaking space */
static void test_hp_23_hex_entity_uppercase_f_xa0_u_00a0_non(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("&#xA0;");
    ASSERT(r != NULL, "entity nbsp hex upper: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "entity nbsp hex upper: text node");
    ASSERT(c->text &&
           (unsigned char)c->text[0] == 0xC2 &&
           (unsigned char)c->text[1] == 0xA0,
           "entity nbsp hex upper: UTF-8 correct");
}

/* 24. Hex entity with lowercase a-f: &#xa0; → U+00A0 */
static void test_hp_24_hex_entity_lowercase_f_xa0_u_00a0(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("&#xa0;");
    ASSERT(r != NULL, "entity nbsp hex lower: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "entity nbsp hex lower: text node");
    ASSERT(c->text &&
           (unsigned char)c->text[0] == 0xC2 &&
           (unsigned char)c->text[1] == 0xA0,
           "entity nbsp hex lower: UTF-8 correct");
}

/* 25. 4-byte UTF-8 entity: &#x1F600; → U+1F600 emoji */
static void test_hp_25_4_byte_utf_8_entity_x1f600_u_1f600_emoji(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("&#x1F600;");
    ASSERT(r != NULL, "entity emoji: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "entity emoji: text node");
    /* U+1F600 = F0 9F 98 80 in UTF-8 */
    ASSERT(c->text &&
           (unsigned char)c->text[0] == 0xF0 &&
           (unsigned char)c->text[1] == 0x9F,
           "entity emoji: 4-byte UTF-8");
}

/* 26. Unknown entity: &unknown; → copied verbatim */
static void test_hp_26_unknown_entity_unknown_copied_verbatim(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("&unknown;");
    ASSERT(r != NULL, "entity unknown: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "entity unknown: text node");
    ASSERT(c->text && c->text[0] == '&', "entity unknown: & preserved");
}

/* 27. Auto-close list items: <li>one<li>two triggers stk_pop */
static void test_hp_27_auto_close_list_items_li_one_li_two_triggers(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("<ul><li>one<li>two</ul>");
    ASSERT(r != NULL, "auto-close li: root not NULL");
    HtmlNode *ul = r->first_child;
    ASSERT(ul && strcmp(ul->tag, "ul") == 0, "auto-close li: ul present");
    /* Should have two li children */
    int count = 0;
    HtmlNode *ch = ul->first_child;
    while (ch) { if (strcmp(ch->tag, "li") == 0) count++; ch = ch->next_sibling; }
    ASSERT(count == 2, "auto-close li: two li children");
}

/* 28. <!DOCTYPE html> → PS_DECL, no tree node created */
static void test_hp_28_doctype_html_ps_decl_tree_node_created(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("<!DOCTYPE html>text");
    ASSERT(r != NULL, "doctype: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c != NULL, "doctype: has child");
    ASSERT(c->type == HTML_NODE_TEXT, "doctype: child is text");
    ASSERT(strcmp(c->text, "text") == 0, "doctype: only text after DOCTYPE");
}

/* 29. <script> with no closing tag — no crash, skip to end */
static void test_hp_29_script_closing_tag_crash_skip_end(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("<script>orphan");
    ASSERT(r != NULL, "script no close: root not NULL");
    /* No children (script content skipped, nothing after) */
}

/* 30. <br /> (space before /) triggers PS_ATTR_SEP self-close */
static void test_hp_30_br_space_before_triggers_ps_attr_sep_self(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("<br />");
    ASSERT(r != NULL, "br space slash: root not NULL");
    HtmlNode *br = r->first_child;
    ASSERT(br && strcmp(br->tag, "br") == 0, "br space slash: tag is br");
    ASSERT(br->first_child == NULL, "br space slash: no children");
}

/* 31. Boolean attr followed by another attr: <input disabled class="x"> */
static void test_hp_31_boolean_attr_followed_by_another_attr_input(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("<input disabled class=\"x\">");
    ASSERT(r != NULL, "bool attr space: root not NULL");
    HtmlNode *inp = r->first_child;
    ASSERT(inp != NULL, "bool attr space: input present");
    const char *dis = html_attr_get(inp, "disabled");
    const char *cls = html_attr_get(inp, "class");
    ASSERT(dis != NULL, "bool attr space: disabled present");
    ASSERT(cls && strcmp(cls, "x") == 0, "bool attr space: class is x");
}

/* 32. Unquoted attr followed by space+attr: <input type=text class="x"> */
static void test_hp_32_unquoted_attr_followed_by_space_attr_input(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("<input type=text class=\"x\">");
    ASSERT(r != NULL, "unquoted+space attr: root not NULL");
    HtmlNode *inp = r->first_child;
    ASSERT(inp != NULL, "unquoted+space attr: input present");
    const char *type = html_attr_get(inp, "type");
    const char *cls  = html_attr_get(inp, "class");
    ASSERT(type && strcmp(type, "text") == 0, "unquoted+space attr: type=text");
    ASSERT(cls  && strcmp(cls,  "x")    == 0, "unquoted+space attr: class=x");
}

/* 33. Malformed tag: < followed by non-alpha treated as text */
static void test_hp_33_malformed_tag_followed_by_non_alpha_treated(void) {
    /* Starting with < so the entire result is one TEXT node */
    RAII_HTML_NODE HtmlNode *r = html_parse("<3 love");
    ASSERT(r != NULL, "malformed lt: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "malformed lt: text node");
    /* Content should include the < treated as text */
    ASSERT(strstr(c->text, "<") != NULL, "malformed lt: < preserved");
}

/* 34. Comment with single dash in content: <!-- foo - bar --> */
static void test_hp_34_comment_single_dash_content_foo_bar(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("<!-- foo - bar -->baz");
    ASSERT(r != NULL, "comment single dash: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "comment single dash: text node");
    ASSERT(strcmp(c->text, "baz") == 0, "comment single dash: only text after");
}

/* 35. <!- (single dash, no comment) → PS_DECL */
static void test_hp_35_single_dash_comment_ps_decl(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("<!-not-a-comment>text");
    ASSERT(r != NULL, "bang single dash: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "bang single dash: text node");
    ASSERT(strcmp(c->text, "text") == 0, "bang single dash: only text after");
}

/* 36. <!-- --x --> double-dash then non-> in comment → PS_CMT resumes */
static void test_hp_36_x_double_dash_then_non_comment_ps_cmt_resumes(void) {
    RAII_HTML_NODE HtmlNode *r = html_parse("<!-- --x -->end");
    ASSERT(r != NULL, "comment double dash non-close: root not NULL");
    HtmlNode *c = r->first_child;
    ASSERT(c && c->type == HTML_NODE_TEXT, "comment dd non-close: text node");
    ASSERT(strcmp(c->text, "end") == 0, "comment dd non-close: only text after");
}

/* 37. Attr name starting immediately after tag name (no space): PS_OPEN else branch */
static void test_hp_37_attr_name_starting_immediately_after_tag_name(void) {
    /* "<div=text>" — 'd','i','v' collected in nb, then '=' is not alnum/-/_/:.
     * so done=1, cur=node_elem("div"), then c='=' → else branch line 342 */
    RAII_HTML_NODE HtmlNode *r = html_parse("<div=text>");
    ASSERT(r != NULL, "attr immediate: root not NULL");
    /* div element should exist as first child */
    HtmlNode *c = r->first_child;
    ASSERT(c != NULL, "attr immediate: has child");
    ASSERT(c->type == HTML_NODE_ELEMENT, "attr immediate: element node");
    ASSERT(strcmp(c->tag, "div") == 0, "attr immediate: tag is div");
}

/* 38b. Latin-1 named entities (aacute, eacute, uuml, ouml, uacute, iacute) */
static void test_hp_38b_latin_1_named_entities_aacute_eacute_uuml(void) {
    {
        /* &aacute; → á = U+00E1 = 0xC3 0xA1 in UTF-8 */
        RAII_HTML_NODE HtmlNode *r = html_parse("&aacute;");
        ASSERT(r != NULL, "latin1 aacute: root not NULL");
        HtmlNode *c = r->first_child;
        ASSERT(c && c->type == HTML_NODE_TEXT, "latin1 aacute: text node");
        ASSERT(c->text &&
               (unsigned char)c->text[0] == 0xC3 &&
               (unsigned char)c->text[1] == 0xA1,
               "latin1 aacute: UTF-8 C3 A1");
    }
    {
        /* &eacute; → é = U+00E9 = 0xC3 0xA9 */
        RAII_HTML_NODE HtmlNode *r = html_parse("&eacute;");
        HtmlNode *c = r ? r->first_child : NULL;
        ASSERT(c && c->text &&
               (unsigned char)c->text[0] == 0xC3 &&
               (unsigned char)c->text[1] == 0xA9,
               "latin1 eacute: UTF-8 C3 A9");
    }
    {
        /* &uuml; → ü = U+00FC = 0xC3 0xBC */
        RAII_HTML_NODE HtmlNode *r = html_parse("&uuml;");
        HtmlNode *c = r ? r->first_child : NULL;
        ASSERT(c && c->text &&
               (unsigned char)c->text[0] == 0xC3 &&
               (unsigned char)c->text[1] == 0xBC,
               "latin1 uuml: UTF-8 C3 BC");
    }
    {
        /* sentence with multiple Latin-1 entities */
        RAII_HTML_NODE HtmlNode *r = html_parse("Cs&aacute;sz&aacute;r");
        HtmlNode *c = r ? r->first_child : NULL;
        ASSERT(c && c->text && strstr(c->text, "á") != NULL,
               "latin1 multi: entities decoded in sentence");
    }

    check_entity_edges();
}

void test_html_parser(void) {
    RUN_TEST(test_hp_1_null_input_null);
    RUN_TEST(test_hp_2_empty_string_root_children);
    RUN_TEST(test_hp_3_plain_text_single_text_child);
    RUN_TEST(test_hp_4_b_text_b_element_b_text_child);
    RUN_TEST(test_hp_5_void_element_br_children);
    RUN_TEST(test_hp_6_self_closing_br_children);
    RUN_TEST(test_hp_7_attributes_double_quoted);
    RUN_TEST(test_hp_8_attributes_unquoted);
    RUN_TEST(test_hp_9_boolean_attribute);
    RUN_TEST(test_hp_10_entity_amp);
    RUN_TEST(test_hp_11_entity_lt);
    RUN_TEST(test_hp_12_entity_nbsp_utf_8_0xc2_0xa0);
    RUN_TEST(test_hp_13_numeric_entity_65);
    RUN_TEST(test_hp_14_hex_entity_x41);
    RUN_TEST(test_hp_15_comment_ignored);
    RUN_TEST(test_hp_16_script_body_not_tree);
    RUN_TEST(test_hp_17_style_body_not_tree);
    RUN_TEST(test_hp_18_bad_close_tag_crash_best_effort);
    RUN_TEST(test_hp_19_nested_elements);
    RUN_TEST(test_hp_20_html_node_free_null_crash);
    RUN_TEST(test_hp_21_html_attr_get_null_crash);
    RUN_TEST(test_hp_22_numeric_entity_bmp_3_byte_utf_8_x2022_u_2022);
    RUN_TEST(test_hp_23_hex_entity_uppercase_f_xa0_u_00a0_non);
    RUN_TEST(test_hp_24_hex_entity_lowercase_f_xa0_u_00a0);
    RUN_TEST(test_hp_25_4_byte_utf_8_entity_x1f600_u_1f600_emoji);
    RUN_TEST(test_hp_26_unknown_entity_unknown_copied_verbatim);
    RUN_TEST(test_hp_27_auto_close_list_items_li_one_li_two_triggers);
    RUN_TEST(test_hp_28_doctype_html_ps_decl_tree_node_created);
    RUN_TEST(test_hp_29_script_closing_tag_crash_skip_end);
    RUN_TEST(test_hp_30_br_space_before_triggers_ps_attr_sep_self);
    RUN_TEST(test_hp_31_boolean_attr_followed_by_another_attr_input);
    RUN_TEST(test_hp_32_unquoted_attr_followed_by_space_attr_input);
    RUN_TEST(test_hp_33_malformed_tag_followed_by_non_alpha_treated);
    RUN_TEST(test_hp_34_comment_single_dash_content_foo_bar);
    RUN_TEST(test_hp_35_single_dash_comment_ps_decl);
    RUN_TEST(test_hp_36_x_double_dash_then_non_comment_ps_cmt_resumes);
    RUN_TEST(test_hp_37_attr_name_starting_immediately_after_tag_name);
    RUN_TEST(test_hp_38b_latin_1_named_entities_aacute_eacute_uuml);
}
