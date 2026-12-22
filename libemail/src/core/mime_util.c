/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-26 */
/* RFC 2822 header extraction and MIME body parsing. */
#include "mime_util.h"
#include "fs_util.h"
#include "html_render.h"
#include "raii.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include "charset.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

/* ── Header extraction ──────────────────────────────────────────────── */

char *mime_get_header(const char *msg, const char *name) {
    if (!msg || !name) return NULL;
    size_t nlen = strlen(name);
    const char *p = msg;

    while (p && *p) {
        /* Stop at the blank line separating headers from body. */
        if (*p == '\r' || *p == '\n')
            break;

        if (strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
            const char *val = p + nlen + 1;
            while (*val == ' ' || *val == '\t') val++;

            size_t cap = 512, n = 0;
            char *result = malloc(cap);
            if (!result) return NULL;

            /* Collect value, unfolding continuation lines */
            while (*val) {
                if (*val == '\r' || *val == '\n') {
                    const char *next = val;
                    if (*next == '\r') next++;
                    if (*next == '\n') next++;
                    if (*next == ' ' || *next == '\t') {
                        /* Continuation line: skip CRLF and the leading whitespace */
                        val = next;
                        while (*val == ' ' || *val == '\t') val++;
                        /* Add a single space to separate folded content if needed */
                        if (n > 0 && result[n-1] != ' ') {
                            if (n + 1 >= cap) {
                                cap *= 2;
                                char *tmp = realloc(result, cap);
                                if (!tmp) { free(result); return NULL; }
                                result = tmp;
                            }
                            result[n++] = ' ';
                        }
                        continue;
                    } else {
                        /* Not a continuation line: we are done with this header */
                        break;
                    }
                }

                if (n + 1 >= cap) {
                    cap *= 2;
                    char *tmp = realloc(result, cap);
                    if (!tmp) { free(result); return NULL; }
                    result = tmp;
                }
                result[n++] = *val++;
            }
            result[n] = '\0';
            return result;
        }

        /* Advance to next line */
        p = strchr(p, '\n');
        if (p) p++;
    }
    return NULL;
}

/* ── Base64 decoder ─────────────────────────────────────────────────── */

static int b64val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static char *decode_base64(const char *in, size_t inlen, size_t *out_len) {
    size_t max = (inlen / 4 + 1) * 3 + 4;
    char *out = malloc(max);
    if (!out) return NULL;
    size_t n = 0;
    /* unsigned: the accumulator wraps on a long input, and only its low
     * bits+8 bits are ever used (a signed shift overflow is undefined, EMAIL-224) */
    unsigned int buf = 0;
    int bits = 0;
    for (size_t i = 0; i < inlen; i++) {
        int v = b64val((unsigned char)in[i]);
        if (v < 0) continue;
        buf = (buf << 6) | (unsigned int)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[n++] = (char)((buf >> bits) & 0xFF);
        }
    }
    out[n] = '\0';
    if (out_len) *out_len = n;
    return out;
}

/* ── Quoted-Printable decoder ───────────────────────────────────────── */

static char *decode_qp(const char *in, size_t inlen) {
    char *out = malloc(inlen + 1);
    if (!out) return NULL;
    size_t n = 0, i = 0;
    while (i < inlen) {
        if (in[i] == '=' && i + 1 < inlen &&
            (in[i + 1] == '\r' || in[i + 1] == '\n')) {
            /* Soft line break — skip */
            i++;
            if (i < inlen && in[i] == '\r') i++;
            if (i < inlen && in[i] == '\n') i++;
        } else if (in[i] == '=' && i + 2 < inlen &&
                   isxdigit((unsigned char)in[i + 1]) &&
                   isxdigit((unsigned char)in[i + 2])) {
            char hex[3] = { in[i + 1], in[i + 2], '\0' };
            out[n++] = (char)strtol(hex, NULL, 16);
            i += 3;
        } else {
            out[n++] = in[i++];
        }
    }
    out[n] = '\0';
    return out;
}

/* ── Body helpers ───────────────────────────────────────────────────── */

static const char *body_start(const char *msg) {
    const char *p = strstr(msg, "\r\n\r\n");
    if (p) return p + 4;
    p = strstr(msg, "\n\n");
    if (p) return p + 2;
    return NULL;
}

static char *decode_transfer(const char *body, size_t len, const char *enc) {
    if (enc && strcasecmp(enc, "base64") == 0)
        return decode_base64(body, len, NULL);
    if (enc && strcasecmp(enc, "quoted-printable") == 0)
        return decode_qp(body, len);
    return strndup(body, len);
}

/* Extract the charset parameter value from a Content-Type header value.
 * E.g. "text/plain; charset=iso-8859-2" → "iso-8859-2".
 * Returns a malloc'd string or NULL if not found. */
static char *extract_charset(const char *ctype) {
    if (!ctype) return NULL;

    /* RFC 2045 §5.1: parameters are  attribute [LWSP] "=" [LWSP] value,
     * and the value may be a token or a quoted-string.  All of these are
     * legal and must yield "iso-8859-2":
     *
     *     charset=iso-8859-2
     *     charset="iso-8859-2"
     *     charset = "iso-8859-2"
     *
     * Matching the literal "charset=" misses the spaced forms, and the
     * conversion is then skipped silently, emitting the raw bytes. */
    for (const char *p = ctype; (p = strcasestr(p, "charset")) != NULL; p += 7) {
        /* Must start a parameter, so that e.g. "x-charset" does not match. */
        if (p != ctype) {
            char prev = p[-1];
            if (prev != ';' && prev != ' ' && prev != '\t' &&
                prev != '\r' && prev != '\n')
                continue;
        }

        const char *q = p + 7;                       /* past "charset" */
        while (*q == ' ' || *q == '\t') q++;
        if (*q != '=') continue;
        q++;
        while (*q == ' ' || *q == '\t') q++;

        if (*q == '"') {                             /* quoted-string value */
            q++;
            const char *end = strchr(q, '"');
            if (!end || end == q) return NULL;
            return strndup(q, (size_t)(end - q));
        }

        const char *start = q;                       /* bare token value */
        while (*q && *q != ';' && *q != ' ' && *q != '\t' &&
               *q != '"' && *q != '\r' && *q != '\n')
            q++;
        if (q == start) return NULL;
        return strndup(start, (size_t)(q - start));
    }
    return NULL;
}

/* Convert s from from_charset to UTF-8 (charset.h).
 * Returns a malloc'd UTF-8 string; on failure returns strdup(s).
 *
 * @param info  Optional; records what happened so that callers can report a
 *              pass-through instead of letting undecoded bytes reach the user
 *              unannounced.  The core layer only records — deciding whether to
 *              tell the user is the caller's job. */
static char *charset_to_utf8_info(const char *s, const char *from_charset,
                                  MimeTextInfo *info) {
    if (!s) return NULL;
    if (info && from_charset && !info->declared_charset[0])
        snprintf(info->declared_charset, sizeof(info->declared_charset),
                 "%s", from_charset);

    if (!from_charset ||
        strcasecmp(from_charset, "utf-8")  == 0 ||
        strcasecmp(from_charset, "utf8")   == 0 ||
        strcasecmp(from_charset, "us-ascii") == 0)
        return strdup(s);

    CharsetStatus st;
    char *out = charset_decode(from_charset, s, strlen(s), NULL, &st);
    if (!out) {
        if (info) {
            if (st == CHARSET_UNKNOWN) info->unknown_charset = 1;
            else info->invalid_sequence = 1;
        }
        return strdup(s);
    }
    if (info) info->converted = 1;
    return out;
}

/* Backwards-compatible wrapper for call sites that do not want diagnostics. */
static char *charset_to_utf8(const char *s, const char *from_charset) {
    return charset_to_utf8_info(s, from_charset, NULL);
}

/* Nesting limit of multipart containers (EMAIL-299): deeper parts are skipped. */
#define MIME_MAX_DEPTH 32
static __thread int mime_depth;

static char *text_from_part_info(const char *part, MimeTextInfo *info);

static char *text_from_multipart_info(const char *msg, const char *ctype,
                                      MimeTextInfo *info) {
    const char *b = strcasestr(ctype, "boundary=");
    if (!b) return NULL;
    b += strlen("boundary=");

    char boundary[512] = {0};
    if (*b == '"') {
        b++;
        const char *end = strchr(b, '"');
        if (!end) return NULL;
        snprintf(boundary, sizeof(boundary), "%.*s", (int)(end - b), b);
    } else {
        size_t i = 0;
        while (*b && *b != ';' && *b != ' ' && *b != '\r' && *b != '\n' &&
               i < sizeof(boundary) - 1)
            boundary[i++] = *b++;
        boundary[i] = '\0';
    }
    if (!boundary[0]) return NULL;

    char delim[520];
    snprintf(delim, sizeof(delim), "--%s", boundary);
    size_t dlen = strlen(delim);

    const char *p = strstr(msg, delim);
    while (p) {   /* p always points at a delimiter here */
        if (p[dlen] == '-' && p[dlen + 1] == '-') break; /* end boundary */
        p = strchr(p + dlen, '\n');
        if (!p) break;
        p++;

        const char *next = strstr(p, delim);
        if (!next) break;

        size_t partlen = (size_t)(next - p);
        char *part = strndup(p, partlen);
        if (!part) break;
        char *result = text_from_part_info(part, info);
        free(part);
        if (result) return result;

        p = next;   /* next delimiter: skipped past its line at loop top */
    }
    return NULL;
}

static char *text_from_part_info(const char *part, MimeTextInfo *info) {
    char *ctype   = mime_get_header(part, "Content-Type");
    char *enc     = mime_get_header(part, "Content-Transfer-Encoding");
    char *charset = extract_charset(ctype);
    const char *body = body_start(part);
    char *result = NULL;

    if (!ctype || strncasecmp(ctype, "text/plain", 10) == 0) {
        if (body) {
            char *raw = decode_transfer(body, strlen(body), enc);
            if (raw) {
                result = charset_to_utf8_info(raw, charset, info);
                free(raw);
            }
        }
    } else if (strncasecmp(ctype, "multipart/", 10) == 0) {
        if (mime_depth < MIME_MAX_DEPTH) {
            mime_depth++;
            result = text_from_multipart_info(part, ctype, info);
            mime_depth--;
        }
    } else if (strncasecmp(ctype, "text/html", 9) == 0) {
        if (body) {
            char *raw = decode_transfer(body, strlen(body), enc);
            if (raw) {
                char *utf8 = charset_to_utf8_info(raw, charset, info);
                free(raw);
                if (utf8) {
                    result = html_render(utf8, 0, 0);
                    free(utf8);
                }
            }
        }
    }

    free(ctype);
    free(enc);
    free(charset);
    return result;
}

/* ── RFC 2047 encoded-word decoder ──────────────────────────────────── */

/**
 * Decode the text portion of one encoded word and convert to UTF-8.
 *
 * enc == 'Q'/'q': quoted-printable variant (underscore = space).
 * enc == 'B'/'b': base64.
 * charset: the declared charset of the encoded bytes.
 *
 * Returns a malloc'd NUL-terminated UTF-8 string, or NULL on failure.
 */
static char *decode_encoded_word(const char *charset, char enc,
                                  const char *text, size_t text_len) {
    char *raw = NULL;

    if (enc == 'Q' || enc == 'q') {
        raw = malloc(text_len + 1);
        if (!raw) return NULL;
        size_t i = 0, j = 0;
        while (i < text_len) {
            if (text[i] == '_') {
                raw[j++] = ' ';
                i++;
            } else if (text[i] == '=' && i + 2 < text_len &&
                       isxdigit((unsigned char)text[i + 1]) &&
                       isxdigit((unsigned char)text[i + 2])) {
                char hex[3] = { text[i + 1], text[i + 2], '\0' };
                raw[j++] = (char)strtol(hex, NULL, 16);
                i += 3;
            } else {
                raw[j++] = text[i++];
            }
        }
        raw[j] = '\0';
    } else {
        /* B encoding */
        raw = decode_base64(text, text_len, NULL);
        if (!raw) return NULL;
    }

    /* If the declared charset is already UTF-8, return as-is. */
    if (strcasecmp(charset, "utf-8") == 0 || strcasecmp(charset, "utf8") == 0)
        return raw;

    /* Otherwise convert (built-in tables, then the system's iconv). */
    char *utf8 = charset_decode(charset, raw, strlen(raw), NULL, NULL);
    if (!utf8) return raw;   /* unknown or invalid: the raw bytes */
    free(raw);
    return utf8;
}

/**
 * Try to parse and decode one encoded word starting exactly at *pp.
 * Format: =?charset?Q|B?encoded_text?=
 *
 * On success, *pp is advanced past the closing "?=" and the decoded
 * UTF-8 string (malloc'd) is returned.
 * On failure, *pp is unchanged and NULL is returned.
 */
static char *try_decode_encoded_word(const char **pp) {
    const char *p = *pp;
    if (p[0] != '=' || p[1] != '?') return NULL;
    p += 2;

    /* charset */
    const char *cs = p;
    while (*p && *p != '?') p++;
    if (!*p) return NULL;
    size_t cs_len = (size_t)(p - cs);
    if (cs_len == 0 || cs_len >= 64) return NULL;
    char charset[64];
    memcpy(charset, cs, cs_len);
    charset[cs_len] = '\0';
    p++;   /* skip ? */

    /* encoding indicator */
    char enc = *p;
    if (enc != 'Q' && enc != 'q' && enc != 'B' && enc != 'b') return NULL;
    p++;
    if (*p != '?') return NULL;
    p++;   /* skip ? */

    /* encoded text — ends at next ?= */
    const char *txt = p;
    while (*p && !(*p == '?' && p[1] == '=')) p++;
    if (!*p) return NULL;
    size_t txt_len = (size_t)(p - txt);
    p += 2;   /* skip ?= */

    char *decoded = decode_encoded_word(charset, enc, txt, txt_len);
    if (!decoded) return NULL;
    *pp = p;
    return decoded;
}

char *mime_decode_words(const char *value) {
    if (!value) return NULL;

    size_t vlen = strlen(value);
    /* Upper bound: each raw byte can expand to at most 4 UTF-8 bytes. */
    size_t cap = vlen * 4 + 1;
    char  *out = malloc(cap);
    if (!out) return NULL;

    size_t      n             = 0;
    const char *p             = value;
    int         prev_encoded  = 0;

    while (*p) {
        /* RFC 2047 §6.2: linear whitespace between adjacent encoded words
         * must be ignored. */
        if (prev_encoded && (*p == ' ' || *p == '\t')) {
            const char *ws = p;
            while (*ws == ' ' || *ws == '\t') ws++;
            if (ws[0] == '=' && ws[1] == '?') {
                p = ws;
                continue;
            }
        }

        if (p[0] == '=' && p[1] == '?') {
            char *decoded = try_decode_encoded_word(&p);
            if (decoded) {
                size_t dlen = strlen(decoded);
                if (n + dlen >= cap) {
                    cap = n + dlen + vlen + 1;
                    char *tmp = realloc(out, cap);
                    if (!tmp) { free(decoded); break; }
                    out = tmp;
                }
                memcpy(out + n, decoded, dlen);
                n += dlen;
                free(decoded);
                prev_encoded = 1;
                continue;
            }
        }

        prev_encoded = 0;
        out[n++] = *p++;
    }

    out[n] = '\0';
    return out;
}

/* ── Date formatting ────────────────────────────────────────────────── */

time_t mime_parse_date(const char *date) {
    if (!date || !*date) return 0;

    static const char * const fmts[] = {
        "%a, %d %b %Y %T %z",  /* "Tue, 10 Mar 2026 15:07:40 +0000"     */
        "%d %b %Y %T %z",       /* "10 Mar 2026 15:07:40 +0000"          */
        "%a, %d %b %Y %T %Z",  /* "Tue, 24 Mar 2026 16:38:21 GMT"       */
        "%d %b %Y %T %Z",       /* "24 Mar 2026 16:38:21 UTC"            */
        NULL
    };

    struct tm tm;
    int parsed = 0;
    for (int i = 0; fmts[i]; i++) {
        memset(&tm, 0, sizeof(tm));
        if (strptime(date, fmts[i], &tm)) { parsed = 1; break; }
    }
    if (!parsed) return 0;

    /* Save tm_gmtoff before calling timegm(): timegm() normalises the struct
     * and resets tm_gmtoff to 0.  timegm() treats the fields as UTC, so
     * subtracting the original offset converts to true UTC. */
    long gmtoff = tm.tm_gmtoff;
    time_t utc = timegm(&tm) - gmtoff;
    if (utc == (time_t)-1) return 0;
    return utc;
}

char *mime_format_date(const char *date) {
    if (!date || !*date) return NULL;
    time_t utc = mime_parse_date(date);
    if (utc == 0) return strdup(date);

    struct tm local;
    localtime_r(&utc, &local);

    char *buf = malloc(17);   /* "YYYY-MM-DD HH:MM\0" */
    if (!buf) return NULL;
    if (strftime(buf, 17, "%Y-%m-%d %H:%M", &local) == 0) {
        free(buf);
        return strdup(date);
    }
    return buf;
}

/* ── HTML part extractor ────────────────────────────────────────────── */

static char *html_from_part(const char *part);

static char *html_from_multipart(const char *msg, const char *ctype) {
    const char *b = strcasestr(ctype, "boundary=");
    if (!b) return NULL;
    b += strlen("boundary=");

    char boundary[512] = {0};
    if (*b == '"') {
        b++;
        const char *end = strchr(b, '"');
        if (!end) return NULL;
        snprintf(boundary, sizeof(boundary), "%.*s", (int)(end - b), b);
    } else {
        size_t i = 0;
        while (*b && *b != ';' && *b != ' ' && *b != '\r' && *b != '\n' &&
               i < sizeof(boundary) - 1)
            boundary[i++] = *b++;
        boundary[i] = '\0';
    }
    if (!boundary[0]) return NULL;

    char delim[520];
    snprintf(delim, sizeof(delim), "--%s", boundary);
    size_t dlen = strlen(delim);

    const char *p = strstr(msg, delim);
    while (p) {
        if (p[dlen] == '-' && p[dlen+1] == '-') break; /* end boundary */
        p = strchr(p + dlen, '\n');
        if (!p) break;
        p++;
        const char *next = strstr(p, delim);
        if (!next) break;
        size_t partlen = (size_t)(next - p);
        char *part = strndup(p, partlen);
        if (!part) break;
        char *result = html_from_part(part);
        free(part);
        if (result) return result;
        p = next; /* keep p pointing at delimiter for next iteration */
    }
    return NULL;
}

static char *html_from_part(const char *part) {
    char *ctype   = mime_get_header(part, "Content-Type");
    char *enc     = mime_get_header(part, "Content-Transfer-Encoding");
    char *charset = extract_charset(ctype);
    const char *body = body_start(part);
    char *result = NULL;

    if (ctype && strncasecmp(ctype, "text/html", 9) == 0) {
        if (body) {
            char *raw = decode_transfer(body, strlen(body), enc);
            if (raw) {
                result = charset_to_utf8(raw, charset);
                free(raw);
            }
        }
    } else if (ctype && strncasecmp(ctype, "multipart/", 10) == 0) {
        if (mime_depth < MIME_MAX_DEPTH) {
            mime_depth++;
            result = html_from_multipart(part, ctype);
            mime_depth--;
        }
    }

    free(ctype); free(enc); free(charset);
    return result;
}

/* ── Public API ─────────────────────────────────────────────────────── */

char *mime_get_text_body(const char *msg) {
    return mime_get_text_body_ex(msg, NULL);
}

char *mime_get_text_body_ex(const char *msg, MimeTextInfo *info) {
    if (info) memset(info, 0, sizeof(*info));
    if (!msg) return NULL;
    return html_sanitize_display(text_from_part_info(msg, info));
}

char *mime_get_html_part(const char *msg) {
    if (!msg) return NULL;
    return html_from_part(msg);
}

/* ── Attachment extraction ──────────────────────────────────────────── */

/* Extract a MIME header parameter value, e.g. filename="foo.pdf" or name=bar.
 * Handles quoted and unquoted values.  Returns malloc'd string or NULL. */
static char *extract_param(const char *header, const char *param) {
    if (!header || !param) return NULL;
    char search[64];
    snprintf(search, sizeof(search), "%s=", param);
    const char *p = strcasestr(header, search);
    if (!p) return NULL;
    p += strlen(search);
    if (*p == '"') {
        p++;
        const char *end = strchr(p, '"');
        if (!end) return NULL;
        return strndup(p, (size_t)(end - p));
    }
    /* unquoted value: ends at ';', whitespace, or end-of-string */
    const char *end = p;
    while (*end && *end != ';' && *end != ' ' && *end != '\t' &&
           *end != '\r' && *end != '\n')
        end++;
    if (end == p) return NULL;
    return strndup(p, (size_t)(end - p));
}

/* Sanitise a filename: strip directory separators and leading dots. */
static char *sanitise_filename(const char *name) {
    if (!name || !*name) return NULL;
    /* take only the basename portion */
    const char *base = name;
    for (const char *p = name; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    if (!*base) return NULL;
    char *s = strdup(base);
    if (!s) return NULL;
    /* strip leading dots (hidden files / directory traversal) */
    char *p = s;
    while (*p == '.') p++;
    if (!*p) { free(s); return strdup("attachment"); }
    if (p != s) memmove(s, p, strlen(p) + 1);
    html_sanitize_display(s);
    return s;
}

/* Dynamic array for building the attachment list */
typedef struct { MimeAttachment *data; int count; int cap; } AttachList;

static int alist_push(AttachList *al, MimeAttachment att) {
    if (al->count >= al->cap) {
        int newcap = al->cap ? al->cap * 2 : 4;
        MimeAttachment *tmp = realloc(al->data,
                                      (size_t)newcap * sizeof(MimeAttachment));
        if (!tmp) return -1;
        al->data = tmp;
        al->cap  = newcap;
    }
    al->data[al->count++] = att;
    return 0;
}

/* Forward declaration */
static void collect_parts(const char *msg, AttachList *al, int *unnamed_idx);

/* Walk a multipart body and collect attachments from each sub-part. */
static void collect_multipart_attachments(const char *msg, const char *ctype,
                                          AttachList *al, int *idx) {
    const char *b = strcasestr(ctype, "boundary=");
    if (!b) return;
    b += strlen("boundary=");

    char boundary[512] = {0};
    if (*b == '"') {
        b++;
        const char *end = strchr(b, '"');
        if (!end) return;
        snprintf(boundary, sizeof(boundary), "%.*s", (int)(end - b), b);
    } else {
        size_t i = 0;
        while (*b && *b != ';' && *b != ' ' && *b != '\r' && *b != '\n' &&
               i < sizeof(boundary) - 1)
            boundary[i++] = *b++;
        boundary[i] = '\0';
    }
    if (!boundary[0]) return;

    char delim[520];
    snprintf(delim, sizeof(delim), "--%s", boundary);
    size_t dlen = strlen(delim);

    const char *p = strstr(msg, delim);
    while (p) {   /* p always points at a delimiter here */
        if (p[dlen] == '-' && p[dlen + 1] == '-') break; /* end boundary */
        p = strchr(p + dlen, '\n');
        if (!p) break;
        p++;

        const char *next = strstr(p, delim);
        if (!next) break;

        size_t partlen = (size_t)(next - p);
        char *part = strndup(p, partlen);
        if (!part) break;
        collect_parts(part, al, idx);
        free(part);

        p = next;   /* next delimiter: skipped past its line at loop top */
    }
}

/* Examine one MIME part (headers + body) and add to al if it is an attachment. */
static void collect_parts(const char *msg, AttachList *al, int *unnamed_idx) {
    char *ctype = mime_get_header(msg, "Content-Type");
    char *disp  = mime_get_header(msg, "Content-Disposition");
    char *enc   = mime_get_header(msg, "Content-Transfer-Encoding");

    /* Recurse into multipart containers */
    if (ctype && strncasecmp(ctype, "multipart/", 10) == 0) {
        if (mime_depth < MIME_MAX_DEPTH) {
            mime_depth++;
            collect_multipart_attachments(msg, ctype, al, unnamed_idx);
            mime_depth--;
        }
        free(ctype); free(disp); free(enc);
        return;
    }

    /* Determine filename from Content-Disposition or Content-Type name= */
    char *filename = NULL;
    int explicit_attach = 0;
    if (disp) {
        if (strncasecmp(disp, "attachment", 10) == 0) explicit_attach = 1;
        filename = extract_param(disp, "filename");
        /* RFC 5987: filename*=charset''encoded — simplified: strip trailing * */
        if (!filename) filename = extract_param(disp, "filename*");
    }
    if (!filename && ctype)
        filename = extract_param(ctype, "name");

    /* Skip non-attachment text and multipart parts unless explicitly marked */
    if (!explicit_attach) {
        if (!filename) {
            free(ctype); free(disp); free(enc);
            return;  /* no filename → body part, skip */
        }
        /* text/plain and text/html without attachment disposition are body parts */
        if (ctype && (strncasecmp(ctype, "text/plain", 10) == 0 ||
                      strncasecmp(ctype, "text/html",   9) == 0)) {
            free(ctype); free(disp); free(enc); free(filename);
            return;
        }
    }

    const char *body = body_start(msg);
    if (!body) {
        free(ctype); free(disp); free(enc); free(filename);
        return;
    }

    /* Decode body content; for base64 capture exact decoded byte count. */
    size_t data_size = 0;
    unsigned char *data;
    if (enc && strcasecmp(enc, "base64") == 0)
        data = (unsigned char *)decode_base64(body, strlen(body), &data_size);
    else {
        data = (unsigned char *)decode_transfer(body, strlen(body), enc);
        data_size = data ? strlen((char *)data) : 0;
    }

    /* Sanitise / generate filename */
    char *safe_name = NULL;
    if (filename) {
        char *decoded = mime_decode_words(filename);
        free(filename);
        safe_name = sanitise_filename(decoded ? decoded : "");
        free(decoded);
    }
    if (!safe_name) {
        char gen[32];
        snprintf(gen, sizeof(gen), "attachment-%d.bin", ++(*unnamed_idx));
        safe_name = strdup(gen);
    }

    MimeAttachment att = {0};
    att.filename     = safe_name;
    att.content_type = ctype ? strdup(ctype) : strdup("application/octet-stream");
    att.data         = data;
    att.size         = data_size;

    if (alist_push(al, att) < 0) {
        free(att.filename); free(att.content_type); free(att.data);
    }

    free(ctype); free(disp); free(enc);
}

MimeAttachment *mime_list_attachments(const char *msg, int *count_out) {
    if (!msg || !count_out) { if (count_out) *count_out = 0; return NULL; }
    AttachList al = {NULL, 0, 0};
    int idx = 0;
    collect_parts(msg, &al, &idx);
    *count_out = al.count;
    if (al.count == 0) { free(al.data); return NULL; }
    return al.data;
}

void mime_free_attachments(MimeAttachment *list, int count) {
    if (!list) return;
    for (int i = 0; i < count; i++) {
        free(list[i].filename);
        free(list[i].content_type);
        free(list[i].data);
    }
    free(list);
}

int mime_save_attachment(const MimeAttachment *att, const char *dest_path) {
    if (!att || !dest_path || !att->data) return -1;
    /* EMAIL-375: never follow a symlink at the destination (the file name comes from the
     * e-mail, so a planted link would redirect the write) and write only to a regular file.
     * O_NONBLOCK keeps a planted FIFO from blocking the open; the file is truncated only
     * after the type check. */
    int fd = open(dest_path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK, 0666); /* flawfinder: ignore (symlink and type checked here) */
    if (fd < 0) {
        if (errno == ELOOP) errno = EEXIST;   /* a symlink: refused, the path stays untouched */
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || ftruncate(fd, 0) != 0) {
        int e = errno ? errno : EEXIST;
        close(fd);
        errno = e;
        return -1;
    }
    RAII_FILE FILE *f = fdopen(fd, "wb");
    if (!f) { int e = errno; close(fd); errno = e; return -1; }
    /* Write the full decoded buffer; for base64 the NUL terminator is not
     * part of the content — use att->size if accurate, else strlen fallback. */
    size_t n = att->size > 0 ? att->size : strlen((char *)att->data);
    (void)fwrite(att->data, 1, n, f);   /* a short write sets the error flag */
    return fs_close_written(&f);       /* -1 with errno: a full disk shows here (EMAIL-343) */
}

char *mime_extract_imap_literal(const char *response) {
    if (!response) return NULL;
    const char *brace = strchr(response, '{');
    if (!brace) return NULL;

    char *end = NULL;
    long size = strtol(brace + 1, &end, 10);
    if (!end || *end != '}' || size <= 0) return NULL;

    const char *content = end + 1;
    if (*content == '\r') content++;
    if (*content == '\n') content++;

    // Safety check
    size_t avail = strlen(content);
    if (avail < (size_t)size) {
        return strndup(content, avail);
    }

    return strndup(content, (size_t)size);
}

int mime_get_dmarc_status(const char *auth_results) {
    if (!auth_results) return 0;
    const char *p = auth_results;
    while ((p = strcasestr(p, "dmarc=")) != NULL) {
        p += 6;
        if (strncasecmp(p, "pass",       4) == 0) return  1;
        if (strncasecmp(p, "fail",       4) == 0) return -1;
        if (strncasecmp(p, "temperror",  9) == 0) return -2;
    }
    return 0;
}

char *mime_describe_dmarc(const char *auth_results) {
    if (!auth_results)
        return strdup("Not evaluated (no Authentication-Results header)");

    const char *dpos = strcasestr(auth_results, "dmarc=");
    if (!dpos)
        return strdup("Not evaluated (no dmarc entry in Authentication-Results)");

    const char *r = dpos + 6;

    /* Extract result token */
    char result[32];
    size_t ri = 0;
    while (*r && *r != ' ' && *r != ';' && *r != '\t' && *r != '\r' && *r != '\n'
           && ri < sizeof(result) - 1)
        result[ri++] = *r++;
    result[ri] = '\0';

    if (strcasecmp(result, "pass") == 0) {
        /* Optionally include header.from= for clarity */
        const char *hf = strcasestr(dpos, "header.from=");
        if (hf) {
            hf += 12;
            char hfrom[64];
            size_t hfi = 0;
            while (*hf && *hf != ' ' && *hf != ';' && *hf != '\t' &&
                   *hf != '\r' && *hf != '\n' && hfi < sizeof(hfrom) - 1)
                hfrom[hfi++] = *hf++;
            hfrom[hfi] = '\0';
            if (hfi > 0) {
                char *out = NULL;
                if (asprintf(&out, "Pass (header.from=%s)", hfrom) >= 0)
                    return out;
            }
        }
        return strdup("Pass");
    }

    if (strcasecmp(result, "fail") == 0) {
        /* Policy is in "(p=REJECT sp=... dis=...)" after the dmarc= token */
        char policy[32] = "";
        const char *pp = strcasestr(dpos, "(p=");
        if (pp) {
            pp += 3;
            size_t pi = 0;
            while (*pp && *pp != ')' && *pp != ' ' && *pp != ';' &&
                   pi < sizeof(policy) - 1)
                policy[pi++] = *pp++;
            policy[pi] = '\0';
        }
        char *out = NULL;
        if (strcasecmp(policy, "reject") == 0)
            out = strdup("Fail — policy: reject (message rejected, likely spoofed)");
        else if (strcasecmp(policy, "quarantine") == 0)
            out = strdup("Fail — policy: quarantine (message may be spoofed or spam)");
        else if (strcasecmp(policy, "none") == 0)
            out = strdup("Fail — policy: none (monitoring only, no enforcement)");
        else if (policy[0]) {
            if (asprintf(&out, "Fail — policy: %s", policy) < 0) out = NULL;
        } else
            out = strdup("Fail (no policy information)");
        return out ? out : strdup("Fail");
    }

    if (strcasecmp(result, "none") == 0)
        return strdup("No record (domain has no DMARC policy)");
    if (strcasecmp(result, "bestguesspass") == 0)
        return strdup("Best-guess pass (no formal DMARC record, implicit pass)");
    if (strcasecmp(result, "temperror") == 0)
        return strdup("Temporary error (DNS lookup may have failed during evaluation)");
    if (strcasecmp(result, "permerror") == 0)
        return strdup("Permanent error (malformed or invalid DMARC record)");

    char *out = NULL;
    if (asprintf(&out, "Unknown result: %s", result) >= 0)
        return out;
    return strdup("Unknown");
}
