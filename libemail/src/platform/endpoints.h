/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-14 */
/* The endpoints and test files the environment may point a program at (EMAIL-347). */
#ifndef PLATFORM_ENDPOINTS_H
#define PLATFORM_ENDPOINTS_H

/**
 * @file endpoints.h
 * @brief The one place where a program reads the environment variables that
 *        point it at a mock server (policies/code-design-model.md, "No hidden
 *        environment").  The library reads none: the program hands the values
 *        in (mail_account.h, emc_endpoints).
 */

/** @brief What the environment says; a field is NULL / 0 when not set. */
typedef struct {
    const char *gmail_api_base;    /**< GMAIL_API_BASE_URL */
    const char *gmail_token_url;   /**< GMAIL_TEST_TOKEN_URL */
    const char *gmail_test_token;  /**< GMAIL_TEST_TOKEN */
    const char *gmail_oauth_state; /**< GMAIL_TEST_OAUTH_STATE */
    int         gmail_no_builtin_credentials; /**< GMAIL_TEST_NO_CLIENT_ID non-empty */
    const char *notice_log;        /**< EMAIL_TUI_NOTICE_LOG: the file of email-tui's notices */
} PlatformEndpoints;

/**
 * @brief Fill @p out from the process environment.  The strings belong to
 *        the environment: valid until it changes.  An empty value counts as
 *        not set.
 */
void platform_endpoints(PlatformEndpoints *out);

#endif /* PLATFORM_ENDPOINTS_H */
