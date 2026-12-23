/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-23 */
/* What the three tests of the programs' main files share (EMAIL-380). */
/**
 * @file main_fixture.h
 * @brief slurp(), home_end(), add_imap(), add_gmail() and add_cached_mail().  The including
 *        test defines, before the include: g_saved_home (char array) and UID42.
 */
#ifndef MAIN_FIXTURE_H
#define MAIN_FIXTURE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config_store.h"
#include "local_store.h"
#include "raii.h"
#include "test_scratch.h"

static inline void slurp(const char *path, char *buf, size_t size) {
    buf[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return;
    size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
}

static inline void home_end(void) {
    setenv("HOME", g_saved_home, 1);
    app_settings_reload();
}

#ifndef MAIN_FIXTURE_OWN_ADD_IMAP   /* test_main_cli.c saves another account shape */
static inline void add_imap(const char *user) {
    char host[64];
    snprintf(host, sizeof(host), "imaps://127.0.0.1:%d", test_unused_port());
    Config c = {0};
    c.host = host;
    c.user = (char *)user;
    c.pass = (char *)"secret-pw";
    c.folder = (char *)"INBOX";
    c.smtp_host = (char *)"smtps://127.0.0.1";
    c.smtp_port = test_unused_port();
    c.sync_interval = 5;
    RAII_STRING char *why = NULL;
    if (config_save_account_why(&c, &why) != 0) printf("  cannot save %s: %s\n", user, config_why(why));
}
#endif

static inline void add_gmail(const char *user) {
    Config c = {0};
    c.user = (char *)user;
    c.gmail_mode = 1;
    c.gmail_refresh_token = (char *)"not-a-real-token";
    RAII_STRING char *why = NULL;
    if (config_save_account_why(&c, &why) != 0) printf("  cannot save %s: %s\n", user, config_why(why));
}

static inline void add_cached_mail(const char *user) {
    Config *c = config_load_account(user);
    if (!c) return;
    local_store_init(c->host, c->user);
    const char *msg =
        "From: Dave <dave@example.org>\r\nTo: alice@example.org\r\n"
        "Subject: Cached greeting\r\nDate: Tue, 01 Dec 2026 10:00:00 +0000\r\n"
        "Message-ID: <cached-42@example.org>\r\n"
        "Content-Type: text/plain\r\n\r\nHello from the cache.\r\n";
    local_msg_save("INBOX", UID42, msg, strlen(msg));
    local_hdr_save("INBOX", UID42, msg, strlen(msg));
    Manifest *m = calloc(1, sizeof(*m));
    manifest_upsert(m, UID42, strdup("Dave <dave@example.org>"), strdup("Cached greeting"),
                    strdup("2026-12-01 10:00"), MSG_FLAG_UNSEEN);
    manifest_save("INBOX", m);
    manifest_free(m);
    config_free(c);
}

#endif /* MAIN_FIXTURE_H */
