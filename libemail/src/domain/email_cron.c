/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-14 */
/* The cron entry of email-sync: install, remove, show (EMAIL-347: out of email_service.c). */
#include "email_service.h"
#include "cron_table.h"
#include "raii.h"
#include "config_store.h"
#include "local_store.h"
#include "platform/clock.h"
#include "platform/path.h"
#include "platform/process.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const PlatformProcessPort *proc_or_platform(const PlatformProcessPort *proc) {
    return proc ? proc : platform_process_port();
}

/* Says what crontab did, in its own words. */
static void crontab_failed(const char *what, const PlatformRunResult *r) {
    size_t n = strnlen(r->err, 1024);
    while (n > 0 && r->err[n - 1] == '\n') n--;
    fprintf(stderr, "%s (exit %d): %.*s\n", what, r->status,
            (int)n, n ? r->err : "no message");
}

/* The user's crontab, "" when there is none; NULL (reported) when it cannot
 * be read, so that nothing is ever written over an unread table. */
static char *crontab_load(const PlatformProcessPort *proc) {
    char *argv[] = { "crontab", "-l", NULL };
    PlatformRunResult r;
    if (proc_or_platform(proc)->run(argv, NULL, NULL, &r) != 0) {
        fprintf(stderr, "Cannot run 'crontab -l': %s\n", strerror(errno));
        return NULL;
    }
    char *table = NULL;
    if (r.status == 0)                          table = strdup(r.out);
    else if (cron_read_means_empty(r.status, r.err)) table = strdup("");
    else crontab_failed("Cannot read the crontab with 'crontab -l', nothing was changed", &r);
    platform_run_result_free(&r);
    return table;
}

/* Installs @p table as the user's crontab; -1 is reported. */
static int crontab_store(const PlatformProcessPort *proc, const char *table) {
    char *argv[] = { "crontab", "-", NULL };
    PlatformRunResult r;
    if (!table || proc_or_platform(proc)->run(argv, table, NULL, &r) != 0) {
        fprintf(stderr, "Failed to update crontab: %s\n", strerror(errno));
        return -1;
    }
    int rc = r.status == 0 ? 0 : -1;
    if (rc != 0) crontab_failed("crontab update failed", &r);
    platform_run_result_free(&r);
    return rc;
}

/* The one beat of the crontab line.  The interval is not in it: email-sync
 * --scheduled reads SYNC_INTERVAL from the configuration at each beat
 * (EMAIL-351: one home for the setting). */
#define CRON_BEAT "* * * * *"

int email_service_cron_setup(const Config *cfg, const PlatformProcessPort *proc) {
    (void)cfg;   /* the interval is read by email-sync at each beat, not baked in */

    /* email-sync stands beside the running binary */
    RAII_STRING char *sync_bin = email_service_sync_bin();
    if (!sync_bin) {
        fprintf(stderr, "Cannot determine binary path.\n");
        return -1;
    }
    RAII_STRING char *cron_line = NULL;
    if (asprintf(&cron_line, CRON_BEAT " %s --scheduled >> ~/.cache/email-cli/sync.log 2>&1",
                 sync_bin) == -1) {
        fprintf(stderr, "Out of memory.\n");
        return -1;
    }

    RAII_STRING char *table = crontab_load(proc);
    if (!table) return -1;
    if (cron_has_sync_line(table)) {
        RAII_STRING char *lines = cron_sync_lines(table);
        size_t have = lines ? strcspn(lines, "\n") : 0;   /* the first line, without its newline */
        if (lines && strncmp(lines, cron_line, have) == 0 && cron_line[have] == '\0' &&
            lines[have + (lines[have] == '\n')] == '\0') {
            printf("Cron job already installed (it runs every minute and email-sync "
                   "applies SYNC_INTERVAL from the configuration).\n");
            return 0;
        }
        /* an older line (a baked-in interval): replaced in the same step */
        RAII_STRING char *stripped = cron_remove_sync_lines(table);
        RAII_STRING char *replaced = stripped ? cron_add_line(stripped, cron_line) : NULL;
        if (crontab_store(proc, replaced) != 0) return -1;
        printf("Cron job updated: %s\n", cron_line);
        return 0;
    }
    RAII_STRING char *changed = cron_add_line(table, cron_line);
    if (crontab_store(proc, changed) != 0) return -1;

    printf("Cron job installed: %s\n", cron_line);
    return 0;
}

int email_service_cron_remove(const PlatformProcessPort *proc) {
    RAII_STRING char *table = crontab_load(proc);
    if (!table) return -1;
    if (!cron_has_sync_line(table)) {
        printf("No email-sync cron entry found.\n");
        return 0;
    }
    RAII_STRING char *changed = cron_remove_sync_lines(table);
    if (crontab_store(proc, changed) != 0) return -1;

    printf("Cron job removed.\n");
    return 0;
}

int email_service_cron_status(const PlatformProcessPort *proc) {
    char *table = crontab_load(proc);
    if (!table) return -1;
    RAII_STRING char *lines = cron_sync_lines(table);
    free(table);
    if (!lines) {
        fprintf(stderr, "Out of memory.\n");
        return -1;
    }
    if (lines[0]) {
        printf("Cron entry found:\n");
        for (const char *line = lines; *line; ) {
            /* the last line may lack its newline (EMAIL-347: no NULL dereference) */
            size_t len = strcspn(line, "\n");
            printf("  %.*s\n", (int)len, line);
            line += len + (line[len] == '\n');
        }
    } else {
        printf("No email-sync cron entry found.\n");
    }
    return 0;
}

/* ── Is a scheduled run due? ─────────────────────────────────────────── */

/* Slack that absorbs the seconds a run takes, so a beat is not missed. */
#define SYNC_DUE_SLACK_S 30

int email_service_sync_due(void) {
    int count = 0;
    AccountEntry *accounts = config_list_accounts(&count);
    int interval = 0;
    for (int i = 0; i < count; i++)
        if (accounts[i].cfg && accounts[i].cfg->sync_interval > 0 &&
            (interval == 0 || accounts[i].cfg->sync_interval < interval))
            interval = accounts[i].cfg->sync_interval;
    config_free_account_list(accounts, count);
    if (interval == 0) return 1;   /* nothing configured: a beat runs the sync */

    /* the time of the last scheduled run is state: a key of ui.ini */
    time_t now = clock_now();
    RAII_STRING char *text = ui_pref_get_str("last_scheduled_sync");
    long long last = text ? strtoll(text, NULL, 10) : 0;
    if (last > 0 && now >= (time_t)last && (long long)now - last < (long long)interval * 60 - SYNC_DUE_SLACK_S)
        return 0;

    RAII_STRING char *stamp = NULL;
    if (asprintf(&stamp, "%lld", (long long)now) != -1 && ui_pref_set_str("last_scheduled_sync", stamp) != 0)
        fprintf(stderr, "Warning: cannot record the time of the sync: %s\n", strerror(errno));
    return 1;
}
