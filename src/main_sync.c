/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-04-13 */
/* Entry point of email-sync: background synchronisation and cron management. */
/**
 * @file main_sync.c
 * @brief Entry point for email-sync — background sync binary with cron management.
 *
 * email-sync downloads all messages from all IMAP folders to the local store.
 * It also manages its own cron scheduling via the 'cron' subcommand.
 *
 * Typical crontab entry (installed by 'email-sync cron setup'):
 *   *\/15 * * * * /path/to/email-sync >> ~/.cache/email-cli/sync.log 2>&1
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <locale.h>
#include "config_store.h"
#include "email_service.h"
#include "platform/path.h"
#include "platform/terminal.h"
#include "raii.h"
#include "logger.h"
#include "mail_account.h"
#include "local_store.h"
#include "fs_util.h"

static void help(void) {
    printf(
        "Usage: email-sync [--account <email>] [--rebuild-index] [--apply-rules]\n"
        "                  [--rebuild-contacts] [--reconcile] [--scheduled] [--verbose]\n"
        "       email-sync cron <setup|remove|status>\n"
        "\n"
        "Downloads all messages from all accounts to the local store.\n"
        "Without --account, every configured account is synced in alphabetical\n"
        "order.  With --account, only the specified account is synced.\n"
        "Messages already stored locally are skipped.\n"
        "\n"
        "Subcommands:\n"
        "  cron setup    Install a crontab entry to run email-sync periodically.\n"
        "                Runs every minute; email-sync applies SYNC_INTERVAL\n"
        "                from config (default: 5 minutes) at each beat.\n"
        "  cron remove   Remove the email-sync crontab entry.\n"
        "  cron status   Show whether an automatic sync entry is installed.\n"
        "\n"
        "Options:\n"
        "  --account <email>   Sync only the account with this email address\n"
        "  --rebuild-index     Rebuild label index files from cached .hdr files\n"
        "                      (Gmail only; does not re-download messages)\n"
        "  --apply-rules       Apply mail sorting rules from rules.ini to all\n"
        "                      locally cached messages (retroactive; no download)\n"
        "  --rebuild-contacts  Rebuild contacts.tsv from all cached message headers\n"
        "                      (no download; useful after first-time bulk sync)\n"
        "  --reconcile         Force a full server reconcile for Gmail accounts\n"
        "                      (bypass the incremental fast path; use when the\n"
        "                      automatic sync seems stuck or out of sync)\n"
        "  --scheduled         The cron beat: sync only when SYNC_INTERVAL minutes have\n"
        "                      passed since the last scheduled run (else exit 0)\n"
        "  --verbose, -v       Print per-rule firing details during sync or\n"
        "                      --apply-rules\n"
        "  --debug             Write a protocol traffic log\n"
        "  --help, -h          Show this help message\n"
        "\n"
        "Exit Codes:\n"
        "  0   Completed successfully (or already up to date)\n"
        "  1   Error (no config, connection failure, etc.)\n"
    );
}

static void help_cron(void) {
    printf(
        "Usage: email-sync cron <setup|remove|status>\n"
        "\n"
        "Manages automatic background synchronisation via user crontab.\n"
        "No sudo or system-level access is required.\n"
        "\n"
        "Subcommands:\n"
        "  setup    Install a crontab entry to run email-sync periodically.\n"
        "           The entry runs email-sync --scheduled every minute; the interval\n"
        "           is read from config SYNC_INTERVAL (default: 5 minutes if not set).\n"
        "           Saves the interval to config if a default was applied.\n"
        "  remove   Remove the email-sync crontab entry.\n"
        "  status   Show whether an automatic sync entry is currently installed.\n"
        "\n"
        "Examples:\n"
        "  email-sync cron setup\n"
        "  email-sync cron status\n"
        "  email-sync cron remove\n"
    );
}

#ifndef EMAIL_CLI_VERSION
#define EMAIL_CLI_VERSION "unknown"
#endif

/* --scheduled (the cron beat): removed from argv; exits 0 at once when the
 * configured SYNC_INTERVAL has not passed since the last run (EMAIL-351). */
static void scheduled_gate(int *argc, char **argv) {
    int scheduled = 0;
    for (int i = 1; i < *argc; i++) {
        if (strcmp(argv[i], "--scheduled") != 0) continue;
        for (int j = i; j < *argc; j++) argv[j] = argv[j + 1];
        (*argc)--;
        scheduled = 1;
        i--;
    }
    if (scheduled && !email_service_sync_due()) exit(EXIT_SUCCESS);
}

int main(int argc, char *argv[]) {
    /* --debug: the traffic log is written only on request (EMAIL-284). */
    int debug_trace = logger_debug_requested(&argc, argv);
    setlocale(LC_ALL, "");
    scheduled_gate(&argc, argv);

    /* TERM unset or dumb: no colour or erase codes in the output (EMAIL-108). */
    terminal_plain_output_if_needed();

    const char *cmd = argc > 1 ? argv[1] : NULL;

    if (cmd && (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0)) {
        printf("email-sync %s\n", EMAIL_CLI_VERSION);
        return EXIT_SUCCESS;
    }

    /* Handle --help / -h */
    if (cmd && (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0)) {
        help();
        return EXIT_SUCCESS;
    }

    /* cron status and remove don't need config — handle early */
    if (cmd && strcmp(cmd, "cron") == 0) {
        const char *subcmd = argc > 2 ? argv[2] : "";
        if (strcmp(subcmd, "--help") == 0 || strcmp(subcmd, "-h") == 0) {
            help_cron();
            return EXIT_SUCCESS;
        }
        if (strcmp(subcmd, "status") == 0)
            return email_service_cron_status(platform_process_port()) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
        if (strcmp(subcmd, "remove") == 0)
            return email_service_cron_remove(platform_process_port()) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
        if (strcmp(subcmd, "setup") != 0) {
            fprintf(stderr, "Usage: email-sync cron <setup|remove|status>\n");
            return EXIT_FAILURE;
        }
        /* 'cron setup' falls through — needs config */
    }

    /* Determine cache directory for logs */
    const char *cache_base = platform_cache_dir();
    if (!cache_base) {
        fprintf(stderr, "Fatal: Could not determine cache directory.\n");
        return EXIT_FAILURE;
    }

    RAII_STRING char *log_dir  = NULL;
    RAII_STRING char *log_file = NULL;
    if (asprintf(&log_dir,  "%s/email-cli/logs", cache_base) == -1 ||
        asprintf(&log_file, "%s/sync-session.log", log_dir)  == -1) {
        fprintf(stderr, "Fatal: Memory allocation failed.\n");
        return EXIT_FAILURE;
    }

    /* Initialize logger */
    if (debug_trace) {
        if (fs_mkdir_p(log_dir, 0700) != 0)
            fprintf(stderr, "Warning: Could not create log directory %s\n", log_dir);
        if (logger_init(log_file) != 0)
            fprintf(stderr, "Warning: Logging system failed to initialize.\n");
        emc_log_open(log_file, 1);   /* libemail-client logs into the same file */
    } else {
        logger_stderr_only();        /* no file: errors still reach the user */
    }

    /* 'cron setup' needs config for sync_interval */
    if (cmd && strcmp(cmd, "cron") == 0) {
        Config *cfg = config_load_from_store();
        if (!cfg) {
            fprintf(stderr, "Error: No configuration found. Run 'email-cli config' or "
                            "the setup wizard first.\n");
            logger_close();
            return EXIT_FAILURE;
        }
        if (cfg->sync_interval <= 0) {
            cfg->sync_interval = 5;
            printf("sync_interval not configured; using default of 5 minutes.\n");
            if (config_save_to_store(cfg) != 0)
                fprintf(stderr, "Warning: could not save sync_interval to config.\n");
        }
        int rc = email_service_cron_setup(cfg, platform_process_port());
        config_free(cfg);
        logger_close();
        return rc == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    /* Parse remaining options (sync mode) */
    const char *account_filter    = NULL;
    int do_rebuild_index    = 0;
    int do_apply_rules      = 0;
    int do_rebuild_contacts = 0;
    int do_force_reconcile  = 0;
    int do_verbose          = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--account") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --account requires an email address.\n");
                logger_close();
                return EXIT_FAILURE;
            }
            account_filter = argv[++i];
            continue;
        }
        if (strcmp(argv[i], "--rebuild-index") == 0) {
            do_rebuild_index = 1;
            continue;
        }
        if (strcmp(argv[i], "--apply-rules") == 0) {
            do_apply_rules = 1;
            continue;
        }
        if (strcmp(argv[i], "--rebuild-contacts") == 0) {
            do_rebuild_contacts = 1;
            continue;
        }
        if (strcmp(argv[i], "--reconcile") == 0) {
            do_force_reconcile = 1;
            continue;
        }
        if (strcmp(argv[i], "--verbose") == 0 || strcmp(argv[i], "-v") == 0) {
            do_verbose = 1;
            continue;
        }
        fprintf(stderr, "Unknown option '%s'.\nRun 'email-sync --help' for usage.\n",
                argv[i]);
        logger_close();
        return EXIT_FAILURE;
    }

    /* Run requested operation */
    if (do_rebuild_index) {
        int rc = email_service_rebuild_indexes(account_filter);
        logger_close();
        return rc == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (do_apply_rules) {
        email_service_set_verbose(do_verbose);
        int rc = email_service_apply_rules(account_filter, 0, do_verbose);
        if (rc >= 0) {
            /* Immediately sync back to push rule-fired changes to the server */
            printf("\nSyncing rule changes to server...\n");
            email_service_sync_all(account_filter, 0);
        }
        logger_close();
        return rc >= 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (do_rebuild_contacts) {
        int rc = email_service_rebuild_contacts(account_filter);
        logger_close();
        return rc == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    /* Normal sync */
    email_service_set_verbose(do_verbose);
    int result = email_service_sync_all(account_filter, do_force_reconcile);

    logger_close();

    if (result >= 0)
        return EXIT_SUCCESS;
    if (debug_trace)
        fprintf(stderr, "\nSync failed. Check logs in %s\n", log_file);
    else
        fprintf(stderr, "\nSync failed. Run again with --debug to write a trace to %s\n", log_file);
    return EXIT_FAILURE;
}
