/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-27 */
/* Allocation and release of the account configuration. */
#include "config.h"
#include <stdlib.h>

/**
 * @brief Frees all heap-allocated fields of cfg, then frees cfg itself.
 */
void config_free(Config *cfg) {
    if (!cfg) return;
    free(cfg->host);
    free(cfg->user);
    free(cfg->pass);
    free(cfg->folder);
    free(cfg->sent_folder);
    free(cfg->archive_folder);
    free(cfg->trash_folder);
    free(cfg->smtp_host);
    free(cfg->smtp_user);
    free(cfg->smtp_pass);
    free(cfg->gmail_refresh_token);
    free(cfg->gmail_client_id);
    free(cfg->gmail_client_secret);
    free(cfg->gmail_api_base);
    free(cfg->gmail_token_url);
    free(cfg->gmail_test_token);
    free(cfg->gmail_oauth_state);
    free(cfg);
}
