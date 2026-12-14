/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-27 */
/* The account configuration type shared by all layers. */
#ifndef CORE_CONFIG_H
#define CORE_CONFIG_H

/**
 * @file config.h
 * @brief IMAP account configuration type shared across all layers.
 */

/** IMAP account configuration. */
typedef struct {
    /* IMAP (incoming) */
    char *host;            /**< IMAP URL, e.g. "imaps://imap.example.com". */
    char *user;            /**< IMAP / default username (often an email address). */
    char *pass;            /**< IMAP password. */
    char *folder;          /**< Default IMAP folder name. */
    char *sent_folder;     /**< Folder to save sent messages into (default: "Sent"). */
    char *archive_folder;  /**< Folder used as Archive for IMAP (default: "Archive"). */
    char *trash_folder;    /**< Folder used as Trash for IMAP (default: "Trash"). */
    int   ssl_no_verify;   /**< 1 = disable SSL peer verification (for self-signed certs in test envs). */
    int   sync_interval;   /**< Sync interval in minutes; 0 = online mode, >0 = cron mode. */
    /* SMTP (outgoing) */
    char *smtp_host;       /**< SMTP URL, e.g. "smtp://smtp.example.com" or "smtps://…". NULL = derive from host. */
    int   smtp_port;       /**< SMTP port override; 0 = use protocol default (587 / 465). */
    char *smtp_user;       /**< SMTP username; NULL = reuse cfg->user. */
    char *smtp_pass;       /**< SMTP password; NULL = reuse cfg->pass. */
    /* Gmail (native API) */
    int   gmail_mode;      /**< 1 = use Gmail REST API instead of IMAP/SMTP; 0 = standard IMAP. */
    char *gmail_refresh_token; /**< OAuth2 long-lived refresh token (persisted to config). */
    char *gmail_client_id;     /**< OAuth2 client ID override; NULL = use built-in default. */
    char *gmail_client_secret; /**< OAuth2 client secret override; NULL = use built-in default. */
    /* Endpoints and test switches (EMAIL-347): never read from or written to
     * config.ini.  The program's edge fills them (mail_account.h), a test sets
     * them; NULL / 0 means the real Google service. */
    char *gmail_api_base;      /**< Gmail REST base URL; NULL = Google's. */
    char *gmail_token_url;     /**< OAuth2 token endpoint; NULL = Google's. */
    char *gmail_test_token;    /**< Access token used as is, without a refresh (tests). */
    char *gmail_oauth_state;   /**< Fixed OAuth2 state instead of a random one (tests). */
    int   gmail_no_builtin_credentials; /**< 1 = act as a build without built-in client credentials. */
} Config;

/**
 * @brief Frees all heap-allocated fields of cfg, then frees cfg itself.
 * Safe to call with NULL.
 */
void config_free(Config *cfg);

#endif /* CORE_CONFIG_H */
