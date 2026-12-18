/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* Cleaning and reading of the records of contacts.tsv (EMAIL-356). */
#ifndef CONTACTS_LINE_H
#define CONTACTS_LINE_H

#include <stddef.h>

/** 1 when @p s is a non-empty address with no space and no control character. */
int contact_addr_ok(const char *s);

/** Decodes the display name in place and drops its control characters. */
void contact_name_clean(char *name, size_t cap);

/**
 * Reads one contacts.tsv line: exactly "address TAB name TAB number", no other
 * control character, no space in the address (EMAIL-356).  Splits @p line in
 * place: on success it holds the address, *name points into it.
 * Returns 1 when accepted, 0 when the line is not to be trusted.
 */
int local_contact_parse(char *line, const char **name, int *freq);

#endif /* CONTACTS_LINE_H */
