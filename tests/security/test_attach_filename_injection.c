/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-29 */
/* Regression test of the security finding EMAIL-388: CRLF in an attachment file name. */
/*
 * CWE-93; policies/security-testing-model.md, "The proof of concept becomes a test".
 *
 * The proof: an attachment named  poc.txt"<CR><LF>X-Injected-By-Pentest: compromised<CR><LF>x
 * closed the filename="" token and added a header line to the built message.
 */
#include "test_helpers.h"
#include "test_scratch.h"
#include "compose_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_attach_name_cannot_inject_header(void) {
    const char *name = "poc.txt\"\r\nX-Injected-By-Pentest: compromised\r\nx";
    char *path = NULL;
    ASSERT(asprintf(&path, "%s/%s", test_scratch_dir(), name) > 0, "attach name: path built");
    FILE *f = fopen(path, "wb");
    ASSERT(f != NULL, "attach name: file with CR LF in its name created");
    if (!f) { free(path); return; }
    fputs("payload", f);
    fclose(f);

    const char *atts[] = { path, NULL };
    ComposeParams p = { .from = "a@example.org", .to = "c@example.org",
                        .subject = "s", .body = "b",
                        .attachments = atts, .attach_count = 1 };
    char *out = NULL; size_t len = 0;
    int rc = compose_build_message(&p, &out, &len);
    ASSERT(rc == 0 && out != NULL, "attach name: message built");
    if (out) {
        ASSERT(strstr(out, "\r\nX-Injected-By-Pentest:") == NULL,
               "attach name: no injected header line");
        ASSERT(strstr(out, "\nX-Injected-By-Pentest:") == NULL,
               "attach name: no injected line after a bare LF");
        ASSERT(strstr(out, "filename=\"poc.txtX-Injected-By-Pentest: compromisedx\"\r\n") != NULL,
               "attach name: control characters and quote stripped, still one token");
        free(out);
    }
    unlink(path);
    free(path);
}

/* Run by test_security_contacts_forging (the runner of main() is at its line limit). */
void test_security_attach_filename_injection(void) {
    RUN_TEST(test_attach_name_cannot_inject_header);
}
