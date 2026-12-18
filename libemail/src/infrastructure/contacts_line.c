/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* Cleaning and reading of the records of contacts.tsv (EMAIL-356). */
#include "contacts_line.h"
#include "mime_util.h"
#include "raii.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/** Returns the length in bytes of the control character (C0, DEL, C1) at @p s, else 0. */
static size_t contact_ctrl_len(const char *s) {
    unsigned char c = (unsigned char)s[0];
    if (c != 0 && (c < 0x20 || c == 0x7f)) return 1;
    if (c == 0xc2 && ((unsigned char)s[1] & 0xe0) == 0x80) return 2;
    return 0;
}

/* A field of contacts.tsv is safe with no control character; an address has no space either. */
int contact_addr_ok(const char *s) {
    for (const char *p = s; *p; p++)
        if (*p == ' ' || contact_ctrl_len(p)) return 0;
    return s[0] != '\0';
}

/* Decodes the display name and drops its control characters (EMAIL-356). */
void contact_name_clean(char *name, size_t cap) {
    RAII_STRING char *dec = mime_decode_words(name);
    size_t n = 0;
    for (const char *p = dec; p && *p && n + 1 < cap; ) {
        size_t skip = contact_ctrl_len(p);
        if (skip) p += skip;
        else name[n++] = *p++;
    }
    name[n] = '\0';
}

int local_contact_parse(char *line, const char **name, int *freq) {
    line[strcspn(line, "\r\n")] = '\0';
    char *t1 = strchr(line, '\t');
    char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
    if (!t2) return 0;
    *t1 = '\0';
    *t2 = '\0';
    const char *num = t2 + 1;
    if (!num[0] || num[strspn(num, "0123456789")]) return 0;
    for (const char *p = t1 + 1; *p; p++)
        if (contact_ctrl_len(p)) return 0;
    if (!contact_addr_ok(line)) return 0;
    long v = strtol(num, NULL, 10);
    *freq = v < 1 ? 1 : v > INT_MAX ? INT_MAX : (int)v;
    *name = t1 + 1;
    return 1;
}
