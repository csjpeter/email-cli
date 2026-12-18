/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* Text layout of a message and of a column: wrapping, widths, headers. */
#include "email_internal.h"
#include "sort_ctx.h"
#include "history_service.h"
#include "history_view.h"
#include "sync_lock.h"
#include "sync_flags.h"
#include "server_push.h"
#include "cron_table.h"
#include "notice_log.h"
#include "input_line.h"
#include "view_doc.h"
#include "status_line.h"
#include <tuikit/text.h>
#include <tuikit/dialog.h>
#include "fs_util.h"
#include "html_render.h"
#include "imap_util.h"
#include "raii.h"
#include "logger.h"
#include "platform/path.h"
#include "platform/clock.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <stdint.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <errno.h>

/* ── Column-aware printing ───────────────────────────────────────────── */

/**
 * Print a UTF-8 string left-aligned in exactly `width` terminal columns.
 * Truncates at character boundaries so that the output never exceeds `width`
 * columns, then pads with spaces to reach exactly `width` columns.
 * Uses wcwidth(3) for per-character column measurement (handles multi-byte
 * UTF-8, wide/emoji characters, and combining marks correctly).
 * Requires setlocale(LC_ALL, "") to have been called in main().
 */
void print_padded_col(const char *s, int width) {
    if (!s) s = "";
    /* width == 0: non-TTY batch mode — print full string, no truncation, no padding */
    if (width <= 0) { cli_print_clean(stdout, "%s", &s); return; }
    const unsigned char *p = (const unsigned char *)s;
    int used = 0;

    while (*p) {
        /* Decode one UTF-8 code point. */
        uint32_t cp;
        int seqlen;
        if      (*p < 0x80) { cp = *p;        seqlen = 1; }
        else if (*p < 0xC2) { cp = 0xFFFD;    seqlen = 1; } /* invalid lead byte */
        else if (*p < 0xE0) { cp = *p & 0x1F; seqlen = 2; }
        else if (*p < 0xF0) { cp = *p & 0x0F; seqlen = 3; }
        else if (*p < 0xF8) { cp = *p & 0x07; seqlen = 4; }
        else                { cp = 0xFFFD;    seqlen = 1; } /* invalid lead byte */

        for (int i = 1; i < seqlen; i++) {
            if ((p[i] & 0xC0) != 0x80) { seqlen = i; cp = 0xFFFD; break; }
            cp = (cp << 6) | (p[i] & 0x3F);
        }

        int w = terminal_wcwidth(cp);
        if (w == 0) { p += seqlen; continue; }  /* skip control/non-printable */
        if (used + w > width) break;             /* doesn't fit — stop here */

        fwrite(p, 1, (size_t)seqlen, stdout);
        used += w;
        p    += seqlen;
    }

    for (int i = used; i < width; i++) putchar(' ');
}

/** Print n copies of the double-horizontal-bar character ═ (U+2550). */
void print_dbar(int n) {
    for (int i = 0; i < n; i++) fputs("\xe2\x95\x90", stdout);
}

/**
 * Count extra bytes introduced by multi-byte UTF-8 sequences in s.
 * printf("%-*s", w, s) pads by byte count; adding this value corrects
 * the width for strings containing accented/non-ASCII characters.
 */
int utf8_extra_bytes(const char *s) {
    int extra = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if ((*p & 0xC0) == 0x80) extra++;   /* continuation byte */
    return extra;
}

/**
 * Format an integer with space as thousands separator into buf (size >= 16).
 * Returns buf.  Zero → empty string (blank cell).
 */
char *fmt_thou(char *buf, size_t sz, int n) {
    if (n <= 0) { buf[0] = '\0'; return buf; }
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%d", n);
    int len = (int)strlen(tmp);
    int out = 0;
    for (int i = 0; i < len; i++) {
        int rem = len - i;          /* digits remaining including this one */
        if (i > 0 && rem % 3 == 0)
            buf[out++] = ' ';
        buf[out++] = tmp[i];
    }
    buf[out] = '\0';
    (void)sz;
    return buf;
}

/**
 * Soft-wrap text at word boundaries so no output line exceeds `width`
 * terminal columns (measured by wcwidth).  Long words that exceed `width`
 * are emitted on a line of their own.  Returns a heap-allocated string;
 * caller must free.  Returns strdup(text) on allocation failure.
 */
char *word_wrap(const char *text, int width) {
    if (!text) return NULL;
    if (width < 20) width = 20;

    size_t in_len = strlen(text);
    /* Hard breaks add one '\n' per `width` chars; space-breaks are net-zero. */
    char *out = malloc(in_len + in_len / (size_t)width + 4);
    if (!out) return strdup(text);
    char *wp = out;

    const char *src = text;
    while (*src) {
        /* Isolate one source line. */
        const char *eol      = strchr(src, '\n');
        const char *line_end = eol ? eol : src + strlen(src);

        /* Emit the source line as one or more width-limited output lines. */
        const char *seg = src;
        while (seg < line_end) {
            const unsigned char *p = (const unsigned char *)seg;
            int col = 0;
            const char *brk = NULL;   /* last candidate break (space) */

            while ((const char *)p < line_end) {
                uint32_t cp; int seqlen;
                if      (*p < 0x80) { cp = *p;        seqlen = 1; }
                else if (*p < 0xC2) { cp = 0xFFFD;    seqlen = 1; }
                else if (*p < 0xE0) { cp = *p & 0x1F; seqlen = 2; }
                else if (*p < 0xF0) { cp = *p & 0x0F; seqlen = 3; }
                else if (*p < 0xF8) { cp = *p & 0x07; seqlen = 4; }
                else                { cp = 0xFFFD;    seqlen = 1; }
                for (int i = 1; i < seqlen; i++) {
                    if ((p[i] & 0xC0) != 0x80) { seqlen = i; cp = 0xFFFD; break; }
                    cp = (cp << 6) | (p[i] & 0x3F);
                }
                if ((const char *)p + seqlen > line_end) break;

                int cw = terminal_wcwidth(cp);
                /* cw is already 0 for non-printable characters */
                if (col + cw > width) break;

                if (*p == ' ') brk = (const char *)p;
                col += cw;
                p   += seqlen;
            }

            const char *chunk_end = (const char *)p;

            if (chunk_end >= line_end) {
                /* Rest of line fits. */
                size_t n = (size_t)(line_end - seg);
                memcpy(wp, seg, n); wp += n;
                seg = line_end;
            } else if (brk) {
                /* Break at last space (replace space with newline). */
                size_t n = (size_t)(brk - seg);
                memcpy(wp, seg, n); wp += n;
                *wp++ = '\n';
                seg = brk + 1;
            } else {
                /* No space found: never hard-break a word — emit the whole
                 * token and let the terminal handle visual wrapping. */
                const char *word_end = (const char *)p;
                while (word_end < line_end && !isspace((unsigned char)*word_end))
                    word_end++;
                size_t n = (size_t)(word_end - seg);
                if (n == 0) {
                    /* Single wide char exceeds width: emit it anyway. */
                    const unsigned char *u = (const unsigned char *)seg;
                    int sl = (*u < 0x80) ? 1
                           : (*u < 0xE0) ? 2
                           : (*u < 0xF0) ? 3 : 4;
                    memcpy(wp, seg, (size_t)sl); wp += sl; seg += sl;
                } else {
                    memcpy(wp, seg, n); wp += n;
                    seg = word_end;
                }
            }
        }

        *wp++ = '\n';
        src = eol ? eol + 1 : line_end;
    }
    *wp = '\0';
    return out;
}

/** Count newlines in s (= number of lines). */
/**
 * Count visible terminal columns in bytes [p, end), skipping ANSI SGR
 * and OSC escape sequences.  Uses terminal_wcwidth for multi-byte chars.
 */
int visible_line_cols(const char *p, const char *end) {
    int cols = 0;
    while (p < end) {
        unsigned char c = (unsigned char)*p;
        /* Skip ANSI CSI sequence: ESC [ ... final_byte (0x40–0x7E) */
        if (c == 0x1b && p + 1 < end && (unsigned char)*(p + 1) == '[') {
            p += 2;
            while (p < end && ((unsigned char)*p < 0x40 || (unsigned char)*p > 0x7e))
                p++;
            if (p < end) p++;
            continue;
        }
        /* Skip OSC sequence: ESC ] ... BEL  or  ESC ] ... ESC \ */
        if (c == 0x1b && p + 1 < end && (unsigned char)*(p + 1) == ']') {
            p += 2;
            while (p < end) {
                if ((unsigned char)*p == 0x07) { p++; break; }
                if ((unsigned char)*p == 0x1b && p + 1 < end &&
                    (unsigned char)*(p + 1) == '\\') { p += 2; break; }
                p++;
            }
            continue;
        }
        /* Decode one UTF-8 codepoint */
        uint32_t cp; int sl;
        if      (c < 0x80) { cp = c;        sl = 1; }
        else if (c < 0xC2) { cp = 0xFFFD;   sl = 1; }
        else if (c < 0xE0) { cp = c & 0x1F; sl = 2; }
        else if (c < 0xF0) { cp = c & 0x0F; sl = 3; }
        else if (c < 0xF8) { cp = c & 0x07; sl = 4; }
        else               { cp = 0xFFFD;   sl = 1; }
        for (int i = 1; i < sl && p + i < end; i++) {
            if (((unsigned char)p[i] & 0xC0) != 0x80) { sl = i; cp = 0xFFFD; break; }
            cp = (cp << 6) | ((unsigned char)p[i] & 0x3F);
        }
        int w = terminal_wcwidth((wchar_t)cp);
        if (w > 0) cols += w;
        p += sl;
    }
    return cols;
}

/**
 * Count total visual (physical terminal) rows that 'body' occupies when
 * rendered in a terminal of 'term_cols' columns.  A logical line whose
 * visible width exceeds term_cols wraps onto ceil(width/term_cols) rows.
 * Semantics mirror count_lines: each newline-terminated segment plus the
 * final segment (even if empty) each contribute at least 1 visual row.
 */
int count_visual_rows(const char *body, int term_cols) {
    if (!body || !*body || term_cols <= 0) return 0;
    int total = 0;
    const char *p = body;
    for (;;) {
        const char *eol = strchr(p, '\n');
        const char *seg_end = eol ? eol : (p + strlen(p));
        int cols = visible_line_cols(p, seg_end);
        int rows = (cols == 0 || cols <= term_cols) ? 1
                   : (cols + term_cols - 1) / term_cols;
        total += rows;
        if (!eol) break;
        p = eol + 1;
    }
    return total;
}

/** Copies @p src into @p dst (size @p n), cutting at a character boundary. */
void cut_utf8(char *dst, size_t n, const char *src, size_t max) {
    size_t len = strlen(src);
    if (len > max) {
        len = max;
        while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) len--;
    }
    if (len >= n) len = n - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

/** Scan bytes [begin, end) for SGR sequences and update *st. */
void ansi_scan(const char *begin, const char *end, AnsiState *st)
{
    const char *p = begin;
    while (p < end) {
        if (*p != '\033' || p + 1 >= end || *(p+1) != '[') { p++; continue; }
        p += 2;
        char seq[64]; int si = 0;
        while (p < end && *p != 'm' && si < 62) seq[si++] = *p++;
        seq[si] = '\0';
        if (p < end && *p == 'm') p++;
        if      (!strcmp(seq,"0"))   { st->bold=0; st->italic=0; st->uline=0;
                                       st->strike=0; st->fg_on=0; st->bg_on=0; }
        else if (!strcmp(seq,"1"))   { st->bold   = 1; }
        else if (!strcmp(seq,"22"))  { st->bold   = 0; }
        else if (!strcmp(seq,"3"))   { st->italic = 1; }
        else if (!strcmp(seq,"23"))  { st->italic = 0; }
        else if (!strcmp(seq,"4"))   { st->uline  = 1; }
        else if (!strcmp(seq,"24"))  { st->uline  = 0; }
        else if (!strcmp(seq,"9"))   { st->strike = 1; }
        else if (!strcmp(seq,"29"))  { st->strike = 0; }
        else if (!strcmp(seq,"39"))  { st->fg_on  = 0; }
        else if (!strcmp(seq,"49"))  { st->bg_on  = 0; }
        else if (!strncmp(seq,"38;2;",5)) {
            st->fg_on = 1;
            sscanf(seq+5, "%d;%d;%d", &st->fg_r, &st->fg_g, &st->fg_b);
        }
        else if (!strncmp(seq,"48;2;",5)) {
            st->bg_on = 1;
            sscanf(seq+5, "%d;%d;%d", &st->bg_r, &st->bg_g, &st->bg_b);
        }
    }
}

/** Re-emit escapes needed to restore *st on a freshly-reset terminal. */
static void ansi_replay(const AnsiState *st)
{
    if (st->bold)   printf("\033[1m");
    if (st->italic) printf("\033[3m");
    if (st->uline)  printf("\033[4m");
    if (st->strike) printf("\033[9m");
    if (st->fg_on)  printf("\033[38;2;%d;%d;%dm", st->fg_r, st->fg_g, st->fg_b);
    if (st->bg_on)  printf("\033[48;2;%d;%d;%dm", st->bg_r, st->bg_g, st->bg_b);
}

/**
 * Print up to 'vrow_budget' visual rows from 'body', starting at visual
 * row 'from_vrow'.  A logical line whose visible width exceeds 'term_cols'
 * counts as ceil(width/term_cols) visual rows.
 *
 * Replays any ANSI SGR state accumulated in skipped content so that
 * multi-line styled spans remain correct across page boundaries.
 *
 * At least one logical line is always shown even if it alone exceeds the
 * budget (ensures very long URLs are never silently skipped).
 */
void print_body_page(const char *body, int from_vrow, int vrow_budget,
                             int term_cols) {
    if (!body) return;

    /* ── Skip to from_vrow ──────────────────────────────────────────── */
    const char *p = body;
    int vrow = 0;
    while (*p) {
        const char *eol = strchr(p, '\n');
        const char *seg = eol ? eol : (p + strlen(p));
        int cols = visible_line_cols(p, seg);
        int rows = (cols == 0 || (term_cols > 0 && cols <= term_cols)) ? 1
                   : (cols + term_cols - 1) / term_cols;
        if (vrow + rows > from_vrow) break;   /* this line spans from_vrow */
        vrow += rows;
        p = eol ? eol + 1 : seg;
        if (!eol) break;
    }

    /* Restore ANSI state that was active at the start of the visible region */
    if (p > body) {
        AnsiState st = {0};
        ansi_scan(body, p, &st);
        ansi_replay(&st);
    }

    /* ── Display up to vrow_budget visual rows ───────────────────────── */
    int displayed = 0;
    int any_shown = 0;
    while (*p) {
        const char *eol = strchr(p, '\n');
        const char *seg = eol ? eol : (p + strlen(p));
        int cols = visible_line_cols(p, seg);
        int rows = (cols == 0 || (term_cols > 0 && cols <= term_cols)) ? 1
                   : (cols + term_cols - 1) / term_cols;

        /* Stop when budget exhausted, but always show at least one line */
        if (any_shown && displayed + rows > vrow_budget) break;

        if (eol) {
            printf("%.*s\n", (int)(eol - p), p);
            p = eol + 1;
        } else {
            printf("%s\n", p);
            p += strlen(p);
        }
        displayed += rows;
        any_shown = 1;
    }
}
#define SHOW_SEPARATOR \
    "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500" \
    "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500" \
    "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500" \
    "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500" \
    "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500" \
    "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500" \
    "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500" \
    "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\n"

/*
 * Print s (cleaning control chars), truncating at max_cols display columns.
 * Falls back to `fallback` if s is NULL.  Uses terminal_wcwidth for accurate
 * multi-byte / wide-character measurement.
 */
void print_clean(const char *s, const char *fallback, int max_cols) {
    const unsigned char *p = (const unsigned char *)(s ? s : fallback);
    int col = 0;
    while (*p) {
        uint32_t cp; int sl;
        if      (*p < 0x80) { cp = *p;        sl = 1; }
        else if (*p < 0xC2) { cp = 0xFFFD;    sl = 1; }
        else if (*p < 0xE0) { cp = *p & 0x1F; sl = 2; }
        else if (*p < 0xF0) { cp = *p & 0x0F; sl = 3; }
        else if (*p < 0xF8) { cp = *p & 0x07; sl = 4; }
        else                { cp = 0xFFFD;    sl = 1; }
        for (int i = 1; i < sl; i++) {
            if ((p[i] & 0xC0) != 0x80) { sl = i; cp = 0xFFFD; break; }
            cp = (cp << 6) | (p[i] & 0x3F);
        }
        int w = terminal_wcwidth(cp);
        if (w < 0) w = 0;
        if (col + w > max_cols) break;
        if (cp < 0x20 && cp != '\t') putchar(' ');
        else fwrite(p, 1, (size_t)sl, stdout);
        col += w;
        p   += sl;
    }
}

/** Decoded display text of an optional address header (Cc, Bcc); NULL when absent or empty. */
char *show_addr_header(const char *raw, const char *name) {
    char *h = mime_get_header(raw, name);
    char *d = h ? mime_decode_words(h) : NULL;
    free(h);
    if (d && !d[0]) { free(d); d = NULL; }
    return d;
}

/** Rows a header line printed whole takes ("Label:   " and @p text) on a
 *  terminal of @p cols columns; 0 when the line is not printed. */
int show_line_rows(const char *text, int cols) {
    if (!text || !text[0]) return 0;
    int n = 9;                                      /* the label */
    for (const unsigned char *p = (const unsigned char *)text; *p; p++)
        if ((*p & 0xC0) != 0x80) n++;               /* one column per character */
    if (cols <= 0) return 1;
    return (n + cols - 1) / cols;
}

void print_show_headers(const char *from, const char *to,
                                const char *cc, const char *bcc,
                                const char *subject,
                                const char *date, const char *uid,
                                const char *labels,
                                const char *file_path,
                                const char *dmarc_desc,
                                const char *attachments) {
    /* label = 9 chars ("From:    "), remaining = SHOW_WIDTH - 9 = 71 */
    printf("From:    "); print_clean(from,    "(none)", SHOW_WIDTH - 9); putchar('\n');
    if (to && to[0]) {
        printf("To:      "); print_clean(to, "", SHOW_WIDTH - 9); putchar('\n');
    }
    if (cc && cc[0]) {
        printf("Cc:      "); print_clean(cc, "", SHOW_WIDTH - 9); putchar('\n');
    }
    if (bcc && bcc[0]) {
        printf("Bcc:     "); print_clean(bcc, "", SHOW_WIDTH - 9); putchar('\n');
    }
    printf("Subject: "); print_clean(subject, "(none)", SHOW_WIDTH - 9); putchar('\n');
    printf("Date:    "); print_clean(date,    "(none)", SHOW_WIDTH - 9); putchar('\n');
    printf("UID:     %s\n", uid ? uid : "(none)");
    if (labels && labels[0])
        printf("Labels:  %s\n", labels);
    if (file_path && file_path[0])
        printf("File:    %s\n", file_path);
    if (dmarc_desc && dmarc_desc[0]) {
        printf("DMARC:   "); print_clean(dmarc_desc, "", SHOW_WIDTH - 9); putchar('\n');
    }
    if (attachments && attachments[0]) {
        printf("Attach:  "); print_clean(attachments, "", SHOW_WIDTH - 9); putchar('\n');
    }
    printf(SHOW_SEPARATOR);
}

/* Find the line number (0-based) in body containing term.
 * Searches forward (dir >= 0) or backward (dir < 0) from from_line.
 * Wraps around. Returns -1 if no match. */
int find_match_line(const char *body, const char *term, int from_line, int dir) {
    if (!term || !*term || !body) return -1;
    int matches[8192]; int nm = 0;
    const char *p = body; int ln = 0;
    while (*p && nm < 8192) {
        const char *nl = strchr(p, '\n');
        size_t llen = nl ? (size_t)(nl - p) : strlen(p);
        char tmp[512];
        size_t cp = llen < sizeof(tmp) - 1 ? llen : sizeof(tmp) - 1;
        memcpy(tmp, p, cp); tmp[cp] = '\0';
        if (strcasestr(tmp, term)) matches[nm++] = ln;
        p = nl ? nl + 1 : p + strlen(p);
        ln++;
    }
    if (nm == 0) return -1;
    if (dir >= 0) {
        for (int i = 0; i < nm; i++) if (matches[i] > from_line) return matches[i];
        return matches[0]; /* wrap */
    } else {
        for (int i = nm - 1; i >= 0; i--) if (matches[i] < from_line) return matches[i];
        return matches[nm - 1]; /* wrap */
    }
}
