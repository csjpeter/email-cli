/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-14 */
/* The endpoint variables of the process environment (EMAIL-347). */
#include "../endpoints.h"

#include <stdlib.h>
#include <string.h>

/** The value of @p name, or NULL when it is not set or empty. */
static const char *env_value(const char *name) {
    const char *v = getenv(name);
    return (v && v[0]) ? v : NULL;
}

void platform_endpoints(PlatformEndpoints *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->gmail_api_base    = env_value("GMAIL_API_BASE_URL");
    out->gmail_token_url   = env_value("GMAIL_TEST_TOKEN_URL");
    out->gmail_test_token  = env_value("GMAIL_TEST_TOKEN");
    out->gmail_oauth_state = env_value("GMAIL_TEST_OAUTH_STATE");
    out->gmail_no_builtin_credentials = env_value("GMAIL_TEST_NO_CLIENT_ID") != NULL;
    out->notice_log        = env_value("EMAIL_TUI_NOTICE_LOG");
}
