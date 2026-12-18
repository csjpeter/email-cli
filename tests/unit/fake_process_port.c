/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The fake process port of the mail service tests (EMAIL-340, EMAIL-343). */
#include "es_test.h"

FakeProcesses fk;

static int fk_run(char *const argv[], const char *input, const PlatformRunLimits *limits,
                  PlatformRunResult *r) {
    memset(r, 0, sizeof(*r));
    fk.limits_given += limits != NULL;     /* the product runs with the defaults */
    int writing = strcmp(argv[1], "-") == 0;
    if (writing) {
        fk.writes++;
        free(fk.written);
        fk.written = strdup(input);
    }
    r->status = writing ? 0 : fk.read_status;
    r->out = strdup(writing || !fk.read_out ? "" : fk.read_out);
    r->err = strdup(writing || !fk.read_err ? "" : fk.read_err);
    return 0;
}

static int fk_spawn_work(void (*work)(void *), void *arg) {
    if (fk.fail) { errno = EAGAIN; return -1; }
    fk.works++;
    if (fk.run_work) work(arg);
    return 0;
}

static int fk_spawn_program(char *const argv[], void (*done)(void)) {
    if (fk.fail) { errno = EAGAIN; return -1; }
    fk.programs++;
    snprintf(fk.program, sizeof(fk.program), "%s", argv[0]);
    fk.done = done;
    return 0;
}

const PlatformProcessPort fk_port = { fk_run, fk_spawn_work, fk_spawn_program };

void fk_begin(void) {
    free(fk.written);
    memset(&fk, 0, sizeof(fk));
    fk.read_status = 1;
    fk.read_err = "no crontab for tester\n";
}

void fk_end(void) {
    free(fk.written);
    fk.written = NULL;
    ASSERT(fk.limits_given == 0, "process port: the product runs within the default limits");
}
