/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-23 */
/* The layout of the Gmail .hdr record, in one place (EMAIL-380). */
#include "local_store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void hdr_record_parse(char *text, HdrRecord *rec) {
    const char *f[5] = { "", "", "", "", "" };
    int n = 0;
    char *p = text;
    while (n < 5) {
        f[n++] = p;
        char *tab = strchr(p, '\t');
        if (!tab) break;
        *tab = '\0';
        p = tab + 1;
    }
    char *nl = strchr(f[n - 1], '\n');   /* the last field carries the line end */
    if (nl) *nl = '\0';
    rec->from    = f[0];
    rec->subject = f[1];
    rec->date    = f[2];
    rec->labels  = f[3];
    rec->flags   = n >= 5 ? atoi(f[4]) : 0;
    rec->fields  = n;
}

char *hdr_record_format(const HdrRecord *r) {
    char *text = NULL;
    if (asprintf(&text, "%s\t%s\t%s\t%s\t%d", r->from ? r->from : "",
                 r->subject ? r->subject : "", r->date ? r->date : "",
                 r->labels ? r->labels : "", r->flags) == -1)
        return NULL;
    return text;
}
