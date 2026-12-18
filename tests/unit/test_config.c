/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-25 */
/* Unit tests of the account configuration. */
#include "test_helpers.h"
#include "config_store.h"
#include "local_store.h"
#include "fs_util.h"
#include "logger.h"
#include "raii.h"
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>

static void config_cleanup(void *ptr) {
    Config **cfg = (Config **)ptr;
    if (cfg && *cfg) {
        config_free(*cfg);
        *cfg = NULL;
    }
}

/* Pre-clean: remove any leftover account from previous test runs */
static void test_cfg_pre_clean_remove_any_leftover_account_from(void) {
    unlink(TP("email-cli-test-home/.config/email-cli/accounts/test@test.com/config.ini"));
    rmdir(TP("email-cli-test-home/.config/email-cli/accounts/test@test.com"));
    rmdir(TP("email-cli-test-home/.config/email-cli/accounts"));
}

// 1. Test Save
static void test_cfg_1_test_save(void) {
    Config cfg = {0};
    cfg.host   = strdup("imaps://imap.test.com");
    cfg.user   = strdup("test@test.com");
    cfg.pass   = strdup("password123");
    cfg.folder = strdup("INBOX");

    int res = config_save_to_store(&cfg);
    ASSERT(res == 0, "config_save_to_store should return 0");

    free(cfg.host);
    free(cfg.user);
    free(cfg.pass);
    free(cfg.folder);
}

// 2. Test Load - full config
static void test_cfg_2_test_load_full_config(void) {
    RAII_WITH_CLEANUP(config_cleanup) Config *loaded = config_load_from_store();
    ASSERT(loaded != NULL, "config_load_from_store should not return NULL");
    ASSERT(strcmp(loaded->host, "imaps://imap.test.com") == 0, "Host should match");
    ASSERT(strcmp(loaded->user, "test@test.com") == 0, "User should match");
    ASSERT(strcmp(loaded->pass, "password123") == 0, "Pass should match");
}

// 3. Test Load - incomplete config (missing host) → should return NULL
static void test_cfg_3_test_load_incomplete_config_missing_host(void) {
    const char *acct_path =
        TP("email-cli-test-home/.config/email-cli/accounts/test@test.com/config.ini");
    FILE *fp = fopen(acct_path, "w");
    if (fp) {
        fprintf(fp, "EMAIL_USER=test@test.com\n");
        fprintf(fp, "EMAIL_PASS=password123\n");
        fclose(fp);
    }
    RAII_WITH_CLEANUP(config_cleanup) Config *loaded = config_load_from_store();
    ASSERT(loaded == NULL, "config_load_from_store should return NULL for incomplete config");
}

// 4. Test Load - no config file → should return NULL
static void test_cfg_4_test_load_config_file_should_return_null(void) {
    unlink(TP("email-cli-test-home/.config/email-cli/accounts/test@test.com/config.ini"));
    RAII_WITH_CLEANUP(config_cleanup) Config *loaded = config_load_from_store();
    ASSERT(loaded == NULL, "config_load_from_store should return NULL when file is missing");
}

// 5. Test Save/Load with ssl_no_verify=1
static void test_cfg_5_test_save_load_ssl_verify_1(void) {
    Config cfg2 = {0};
    cfg2.host        = strdup("imaps://imap.test.com");
    cfg2.user        = strdup("test@test.com");
    cfg2.pass        = strdup("password123");
    cfg2.folder      = strdup("INBOX");
    cfg2.ssl_no_verify = 1;

    int res = config_save_to_store(&cfg2);
    ASSERT(res == 0, "config_save_to_store with ssl_no_verify=1 should return 0");

    RAII_WITH_CLEANUP(config_cleanup) Config *loaded2 = config_load_from_store();
    ASSERT(loaded2 != NULL, "config_load_from_store should not return NULL");
    ASSERT(loaded2->ssl_no_verify == 1, "ssl_no_verify should be 1 after load");

    free(cfg2.host);
    free(cfg2.user);
    free(cfg2.pass);
    free(cfg2.folder);
}

// 6. Test Load - host without protocol prefix → should return NULL with error
static void test_cfg_6_test_load_host_without_protocol_prefix_should(void) {
    const char *acct_path =
        TP("email-cli-test-home/.config/email-cli/accounts/test@test.com/config.ini");
    FILE *fp = fopen(acct_path, "w");
    if (fp) {
        fprintf(fp, "EMAIL_HOST=box.example.com\n");
        fprintf(fp, "EMAIL_USER=test@test.com\n");
        fprintf(fp, "EMAIL_PASS=password123\n");
        fclose(fp);
    }
    RAII_WITH_CLEANUP(config_cleanup) Config *loaded = config_load_from_store();
    ASSERT(loaded == NULL, "config_load_from_store should return NULL for host without protocol");
    unlink(acct_path);
}

static void test_cfg_7_test_config_free_null_should_not_crash(void) {
    // 7. Test config_free with NULL (should not crash)
    config_free(NULL);
}

// 8. config_save_to_store fails: fs_mkdir_p fails
// Make .config directory non-writable so subdirectory creation fails
static void test_cfg_8_config_save_store_fails_fs_mkdir_p_fails(void) {
    setenv("HOME", TP("email-cli-test-home-fail"), 1);
    fs_mkdir_p(TP("email-cli-test-home-fail/.config"), 0700);
    chmod(TP("email-cli-test-home-fail/.config"), 0000);

    Config cfg_fail = {0};
    cfg_fail.host   = strdup("imaps://imap.test.com");
    cfg_fail.user   = strdup("test@test.com");
    cfg_fail.pass   = strdup("password123");
    cfg_fail.folder = strdup("INBOX");

    RAII_STRING char *why = NULL;
    ASSERT(config_save_account_why(&cfg_fail, &why) == -1, "config_save_to_store: mkdir fail should return -1");
    ASSERT(strstr(config_why(why), "cannot create directory") != NULL &&
           strstr(config_why(why), "test@test.com") != NULL &&
           strstr(config_why(why), "Permission denied") != NULL,
           "config_save_to_store: the error names the operation, the path and the errno text");

    chmod(TP("email-cli-test-home-fail/.config"), 0700);
    free(cfg_fail.host);
    free(cfg_fail.user);
    free(cfg_fail.pass);
    free(cfg_fail.folder);
}

// 9. config_save_to_store fails: fopen fails
// Create account dir, then place a directory at the config.ini path
static void test_cfg_9_config_save_store_fails_fopen_fails(void) {
    setenv("HOME", TP("email-cli-test-home-fopen"), 1);
    fs_mkdir_p(TP("email-cli-test-home-fopen/.config/email-cli/accounts/test@test.com"),
               0700);
    // Create a directory at the config file path to make fopen("w") fail
    mkdir(TP("email-cli-test-home-fopen/.config/email-cli/accounts/test@test.com/config.ini"),
          0700);

    Config cfg_fopen = {0};
    cfg_fopen.host   = strdup("imaps://imap.test.com");
    cfg_fopen.user   = strdup("test@test.com");
    cfg_fopen.pass   = strdup("password123");
    cfg_fopen.folder = strdup("INBOX");

    RAII_STRING char *why = NULL;
    ASSERT(config_save_account_why(&cfg_fopen, &why) == -1, "config_save_to_store: fopen on dir should return -1");
    ASSERT(strstr(config_why(why), "cannot write") != NULL &&
           strstr(config_why(why), "config.ini") != NULL &&
           strstr(config_why(why), "Is a directory") != NULL,
           "config_save_to_store: the fopen error names the file and the errno text");

    rmdir(TP("email-cli-test-home-fopen/.config/email-cli/accounts/test@test.com/config.ini"));
    free(cfg_fopen.host);
    free(cfg_fopen.user);
    free(cfg_fopen.pass);
    free(cfg_fopen.folder);
}

// 10. SMTP fields round-trip (covers lines 79-82 in config_store.c)
static void test_cfg_10_smtp_fields_round_trip_covers_79_82_config(void) {
    setenv("HOME", TP("email-cli-test-home"), 1);
    const char *acct_path =
        TP("email-cli-test-home/.config/email-cli/accounts/test@test.com/config.ini");
    FILE *fp = fopen(acct_path, "w");
    if (fp) {
        fprintf(fp, "EMAIL_HOST=imaps://imap.test.com\n");
        fprintf(fp, "EMAIL_USER=test@test.com\n");
        fprintf(fp, "EMAIL_PASS=password123\n");
        fprintf(fp, "SMTP_HOST=smtps://smtp.test.com\n");
        fprintf(fp, "SMTP_PORT=465\n");
        fprintf(fp, "SMTP_USER=test@test.com\n");
        fprintf(fp, "SMTP_PASS=smtppass\n");
        fclose(fp);
    }
    RAII_WITH_CLEANUP(config_cleanup) Config *loaded = config_load_from_store();
    ASSERT(loaded != NULL, "smtp fields: should load");
    if (loaded) {
        ASSERT(loaded->smtp_host && strcmp(loaded->smtp_host, "smtps://smtp.test.com") == 0,
               "smtp fields: smtp_host matches");
        ASSERT(loaded->smtp_port == 465, "smtp fields: smtp_port matches");
        ASSERT(loaded->smtp_user && strcmp(loaded->smtp_user, "test@test.com") == 0,
               "smtp fields: smtp_user matches");
        ASSERT(loaded->smtp_pass && strcmp(loaded->smtp_pass, "smtppass") == 0,
               "smtp fields: smtp_pass matches");
    }
    unlink(acct_path);
}

// 11. Gmail mode config load (covers lines 83-86 in config_store.c)
static void test_cfg_11_gmail_mode_config_load_covers_83_86_config(void) {
    setenv("HOME", TP("email-cli-test-home"), 1);
    const char *acct_path =
        TP("email-cli-test-home/.config/email-cli/accounts/test@test.com/config.ini");
    FILE *fp = fopen(acct_path, "w");
    if (fp) {
        fprintf(fp, "EMAIL_USER=gmailuser@gmail.com\n");
        fprintf(fp, "GMAIL_MODE=1\n");
        fprintf(fp, "GMAIL_REFRESH_TOKEN=myrefreshtoken\n");
        fprintf(fp, "GMAIL_CLIENT_ID=myclientid\n");
        fprintf(fp, "GMAIL_CLIENT_SECRET=myclientsecret\n");
        fclose(fp);
    }
    RAII_WITH_CLEANUP(config_cleanup) Config *loaded = config_load_from_store();
    ASSERT(loaded != NULL, "gmail mode: should load");
    if (loaded) {
        ASSERT(loaded->gmail_mode == 1, "gmail mode: gmail_mode=1");
        ASSERT(loaded->gmail_refresh_token &&
               strcmp(loaded->gmail_refresh_token, "myrefreshtoken") == 0,
               "gmail mode: refresh token matches");
        ASSERT(loaded->gmail_client_id &&
               strcmp(loaded->gmail_client_id, "myclientid") == 0,
               "gmail mode: client_id matches");
        ASSERT(loaded->gmail_client_secret &&
               strcmp(loaded->gmail_client_secret, "myclientsecret") == 0,
               "gmail mode: client_secret matches");
    }
    unlink(acct_path);
}

// 12. Gmail mode: missing refresh token → NULL (covers line 92)
static void test_cfg_12_gmail_mode_missing_refresh_token_null_covers(void) {
    setenv("HOME", TP("email-cli-test-home"), 1);
    const char *acct_path =
        TP("email-cli-test-home/.config/email-cli/accounts/test@test.com/config.ini");
    FILE *fp = fopen(acct_path, "w");
    if (fp) {
        fprintf(fp, "EMAIL_USER=gmailuser@gmail.com\n");
        fprintf(fp, "GMAIL_MODE=1\n");
        /* no GMAIL_REFRESH_TOKEN */
        fclose(fp);
    }
    RAII_WITH_CLEANUP(config_cleanup) Config *loaded = config_load_from_store();
    ASSERT(loaded == NULL,
           "gmail missing token: config_load should return NULL");
    unlink(acct_path);
}

// 13. SMTP host without smtps:// prefix → rejected (covers lines 110-118)
static void test_cfg_13_smtp_host_without_smtps_prefix_rejected(void) {
    setenv("HOME", TP("email-cli-test-home"), 1);
    const char *acct_path =
        TP("email-cli-test-home/.config/email-cli/accounts/test@test.com/config.ini");
    FILE *fp = fopen(acct_path, "w");
    if (fp) {
        fprintf(fp, "EMAIL_HOST=imaps://imap.test.com\n");
        fprintf(fp, "EMAIL_USER=test@test.com\n");
        fprintf(fp, "EMAIL_PASS=password123\n");
        fprintf(fp, "SMTP_HOST=smtp.test.com\n");  /* missing smtps:// */
        fclose(fp);
    }
    RAII_WITH_CLEANUP(config_cleanup) Config *loaded = config_load_from_store();
    ASSERT(loaded == NULL,
           "insecure smtp host: config_load should return NULL");
    unlink(acct_path);
}

// 14. ssl_no_verify=1 with non-TLS host and SMTP → warnings logged
//     (covers lines 124 and 128-129)
static void test_cfg_14_ssl_verify_1_non_tls_host_smtp_warnings(void) {
    setenv("HOME", TP("email-cli-test-home"), 1);
    const char *acct_path =
        TP("email-cli-test-home/.config/email-cli/accounts/test@test.com/config.ini");
    FILE *fp = fopen(acct_path, "w");
    if (fp) {
        fprintf(fp, "EMAIL_HOST=imap.insecure.com\n");
        fprintf(fp, "EMAIL_USER=test@test.com\n");
        fprintf(fp, "EMAIL_PASS=password123\n");
        fprintf(fp, "SSL_NO_VERIFY=1\n");
        fprintf(fp, "SMTP_HOST=smtp.insecure.com\n");
        fclose(fp);
    }
    RAII_WITH_CLEANUP(config_cleanup) Config *loaded = config_load_from_store();
    ASSERT(loaded != NULL,
           "ssl_no_verify non-tls: should still load (warnings only)");
    if (loaded) {
        ASSERT(loaded->ssl_no_verify == 1, "ssl_no_verify non-tls: flag set");
    }
    unlink(acct_path);
}

// 15. config_delete_account: non-empty dir → rmdir fails, returns -1
//     (covers lines 194-195)
static void test_cfg_15_config_delete_account_non_empty_dir_rmdir(void) {
    setenv("HOME", TP("email-cli-test-home"), 1);
    const char *dir =
        TP("email-cli-test-home/.config/email-cli/accounts/nodelete@test.com");
    const char *extra_file =
        TP("email-cli-test-home/.config/email-cli/accounts/nodelete@test.com/extra.txt");
    fs_mkdir_p(dir, 0700);
    FILE *fp = fopen(extra_file, "w");
    if (fp) { fprintf(fp, "extra\n"); fclose(fp); }

    int rc = config_delete_account("nodelete@test.com");
    ASSERT(rc == -1, "delete non-empty dir: should return -1");

    /* cleanup */
    unlink(extra_file);
    rmdir(dir);
}

// 16. Multiple accounts → sorting path exercised (covers lines 243-264)
static void test_cfg_16_multiple_accounts_sorting_path_exercised(void) {
    setenv("HOME", TP("email-cli-test-multiacct"), 1);
    unsetenv("XDG_CONFIG_HOME");
    const char *base =
        TP("email-cli-test-multiacct/.config/email-cli/accounts");

    /* Account 1: bob@beta.com — different domain */
    char path[256];
    snprintf(path, sizeof(path), "%s/bob@beta.com", base);
    fs_mkdir_p(path, 0700);
    snprintf(path, sizeof(path), "%s/bob@beta.com/config.ini", base);
    {
        FILE *fp = fopen(path, "w");
        if (fp) {
            fprintf(fp, "EMAIL_HOST=imaps://imap.beta.com\n");
            fprintf(fp, "EMAIL_USER=bob@beta.com\n");
            fprintf(fp, "EMAIL_PASS=pass1\n");
            fclose(fp);
        }
    }
    /* Account 2: alice@alpha.com — different domain */
    snprintf(path, sizeof(path), "%s/alice@alpha.com", base);
    fs_mkdir_p(path, 0700);
    snprintf(path, sizeof(path), "%s/alice@alpha.com/config.ini", base);
    {
        FILE *fp = fopen(path, "w");
        if (fp) {
            fprintf(fp, "EMAIL_HOST=imaps://imap.alpha.com\n");
            fprintf(fp, "EMAIL_USER=alice@alpha.com\n");
            fprintf(fp, "EMAIL_PASS=pass2\n");
            fclose(fp);
        }
    }
    /* Account 3: zara@alpha.com — same domain as alice → hits same-domain
     * sort branch (lines 256-259). zara > alice alphabetically, so alice
     * should sort before zara. */
    snprintf(path, sizeof(path), "%s/zara@alpha.com", base);
    fs_mkdir_p(path, 0700);
    snprintf(path, sizeof(path), "%s/zara@alpha.com/config.ini", base);
    {
        FILE *fp = fopen(path, "w");
        if (fp) {
            fprintf(fp, "EMAIL_HOST=imaps://imap.alpha.com\n");
            fprintf(fp, "EMAIL_USER=zara@alpha.com\n");
            fprintf(fp, "EMAIL_PASS=pass3\n");
            fclose(fp);
        }
    }

    int count = 0;
    AccountEntry *list = config_list_accounts(&count);
    ASSERT(count == 3, "multi-acct sort: count=3");
    if (list && count >= 3) {
        /* After sorting: alpha.com accounts first (alice, zara), then beta.com */
        ASSERT(strstr(list[0].name, "alpha.com") != NULL,
               "multi-acct sort: first account is alpha.com");
        ASSERT(strstr(list[1].name, "alpha.com") != NULL,
               "multi-acct sort: second account is alpha.com");
        /* Within alpha.com: alice < zara */
        ASSERT(strncmp(list[0].name, "alice", 5) == 0,
               "multi-acct sort: alice before zara");
        ASSERT(strstr(list[2].name, "beta.com") != NULL,
               "multi-acct sort: beta.com last");
    }
    config_free_account_list(list, count);

    /* cleanup */
    unlink(TP("email-cli-test-multiacct/.config/email-cli/accounts/bob@beta.com/config.ini"));
    rmdir(TP("email-cli-test-multiacct/.config/email-cli/accounts/bob@beta.com"));
    unlink(TP("email-cli-test-multiacct/.config/email-cli/accounts/alice@alpha.com/config.ini"));
    rmdir(TP("email-cli-test-multiacct/.config/email-cli/accounts/alice@alpha.com"));
    unlink(TP("email-cli-test-multiacct/.config/email-cli/accounts/zara@alpha.com/config.ini"));
    rmdir(TP("email-cli-test-multiacct/.config/email-cli/accounts/zara@alpha.com"));
}

// 17. config_list_accounts realloc path: create 9 accounts (cap starts at
//     8, so the 9th triggers realloc) — covers lines 227-230
static void test_cfg_17_config_list_accounts_realloc_path_create_9(void) {
    setenv("HOME", TP("email-cli-test-manyacct"), 1);
    unsetenv("XDG_CONFIG_HOME");
    const char *base =
        TP("email-cli-test-manyacct/.config/email-cli/accounts");

    /* usernames chosen to produce a valid IMAP host pattern */
    const char *users[] = {
        "u1@svc.io", "u2@svc.io", "u3@svc.io", "u4@svc.io",
        "u5@svc.io", "u6@svc.io", "u7@svc.io", "u8@svc.io",
        "u9@svc.io"
    };
    int nacct = (int)(sizeof(users) / sizeof(users[0]));
    char path[256];
    for (int i = 0; i < nacct; i++) {
        snprintf(path, sizeof(path), "%s/%s", base, users[i]);
        fs_mkdir_p(path, 0700);
        snprintf(path, sizeof(path), "%s/%s/config.ini", base, users[i]);
        FILE *fp = fopen(path, "w");
        if (fp) {
            fprintf(fp, "EMAIL_HOST=imaps://imap.svc.io\n");
            fprintf(fp, "EMAIL_USER=%s\n", users[i]);
            fprintf(fp, "EMAIL_PASS=pass\n");
            fclose(fp);
        }
    }

    int count = 0;
    AccountEntry *list = config_list_accounts(&count);
    ASSERT(count == nacct, "many accounts: count=9");
    config_free_account_list(list, count);

    /* cleanup */
    for (int i = 0; i < nacct; i++) {
        snprintf(path, sizeof(path),
                 "%s/email-cli-test-manyacct/.config/email-cli/accounts/%s/config.ini",
                 test_scratch_dir(), users[i]);
        unlink(path);
        snprintf(path, sizeof(path),
                 "%s/email-cli-test-manyacct/.config/email-cli/accounts/%s",
                 test_scratch_dir(), users[i]);
        rmdir(path);
    }
}

// 18. TRASH_FOLDER round-trip (covers TRASH_FOLDER save/load paths)
static void test_cfg_18_trash_folder_round_trip_covers_trash_folder(void) {
    setenv("HOME", TP("email-cli-test-home"), 1);
    const char *acct_path =
        TP("email-cli-test-home/.config/email-cli/accounts/test@test.com/config.ini");
    FILE *fp = fopen(acct_path, "w");
    if (fp) {
        fprintf(fp, "EMAIL_HOST=imaps://imap.test.com\n");
        fprintf(fp, "EMAIL_USER=test@test.com\n");
        fprintf(fp, "EMAIL_PASS=password123\n");
        fprintf(fp, "TRASH_FOLDER=MyTrash\n");
        fprintf(fp, "ARCHIVE_FOLDER=MyArchive\n");
        fclose(fp);
    }
    RAII_WITH_CLEANUP(config_cleanup) Config *loaded = config_load_from_store();
    ASSERT(loaded != NULL, "trash_folder: should load");
    if (loaded) {
        ASSERT(loaded->trash_folder &&
               strcmp(loaded->trash_folder, "MyTrash") == 0,
               "trash_folder: value matches");
        ASSERT(loaded->archive_folder &&
               strcmp(loaded->archive_folder, "MyArchive") == 0,
               "archive_folder: value matches");
    }
    unlink(acct_path);
}

void test_config_store(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    setenv("HOME", TP("email-cli-test-home"), 1);
    unsetenv("XDG_CONFIG_HOME");
    RUN_TEST(test_cfg_pre_clean_remove_any_leftover_account_from);
    RUN_TEST(test_cfg_1_test_save);
    RUN_TEST(test_cfg_2_test_load_full_config);
    RUN_TEST(test_cfg_3_test_load_incomplete_config_missing_host);
    RUN_TEST(test_cfg_4_test_load_config_file_should_return_null);
    RUN_TEST(test_cfg_5_test_save_load_ssl_verify_1);
    RUN_TEST(test_cfg_6_test_load_host_without_protocol_prefix_should);
    RUN_TEST(test_cfg_7_test_config_free_null_should_not_crash);
    RUN_TEST(test_cfg_8_config_save_store_fails_fs_mkdir_p_fails);
    RUN_TEST(test_cfg_9_config_save_store_fails_fopen_fails);
    RUN_TEST(test_cfg_10_smtp_fields_round_trip_covers_79_82_config);
    RUN_TEST(test_cfg_11_gmail_mode_config_load_covers_83_86_config);
    RUN_TEST(test_cfg_12_gmail_mode_missing_refresh_token_null_covers);
    RUN_TEST(test_cfg_13_smtp_host_without_smtps_prefix_rejected);
    RUN_TEST(test_cfg_14_ssl_verify_1_non_tls_host_smtp_warnings);
    RUN_TEST(test_cfg_15_config_delete_account_non_empty_dir_rmdir);
    RUN_TEST(test_cfg_16_multiple_accounts_sorting_path_exercised);
    RUN_TEST(test_cfg_17_config_list_accounts_realloc_path_create_9);
    RUN_TEST(test_cfg_18_trash_folder_round_trip_covers_trash_folder);
    if (old_home) setenv("HOME", old_home, 1);
    else unsetenv("HOME");
    if (old_xdg) setenv("XDG_CONFIG_HOME", old_xdg, 1);
}

/* ── app_settings_set_obfuscation ────────────────────────────────────── */

void test_config_settings(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    setenv("HOME", TP("email-cli-settings-test"), 1);
    unsetenv("XDG_CONFIG_HOME");

    int rc = app_settings_set_obfuscation(0);
    ASSERT(rc == 0, "settings: set_obfuscation(0) returns 0");

    int val = app_settings_get_obfuscation();
    ASSERT(val == 0, "settings: get_obfuscation returns 0 after set");

    rc = app_settings_set_obfuscation(1);
    ASSERT(rc == 0, "settings: set_obfuscation(1) returns 0");

    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
}


/* ── settings drop-in (EMAIL-294) ────────────────────────────────────── */

static int file_exists(const char *p) { return access(p, F_OK) == 0; }

static char *slurp(const char *p, char *buf, size_t n) {
    buf[0] = '\0';
    FILE *f = fopen(p, "r");
    if (!f) return buf;
    size_t r = fread(buf, 1, n - 1, f);
    buf[r] = '\0';
    fclose(f);
    return buf;
}

static void put_file(const char *p, const char *text) {
    FILE *f = fopen(p, "w");
    if (f) { fputs(text, f); fclose(f); }
}

static void test_config_folder_view_mode(void);

void test_config_settings_dropin(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    const char *home = TP("email-cli-dropin-home");
    setenv("HOME", home, 1);
    unsetenv("XDG_CONFIG_HOME");
    char dir[1024], op[1100], other[1100], legacy[1100], buf[256];
    snprintf(dir, sizeof(dir), "%s/.config/email-cli/settings.d", home);
    snprintf(op, sizeof(op), "%s/99-operator.conf", dir);
    snprintf(other, sizeof(other), "%s/50-infra-mgr.conf", dir);
    snprintf(legacy, sizeof(legacy), "%s/.config/email-cli/settings.ini", home);
    fs_mkdir_p(dir, 0700);
    unlink(op); unlink(other); unlink(legacy);
    app_settings_reload();

    /* shipped value, nothing on disk */
    ASSERT(app_settings_get_obfuscation() == 1, "dropin: shipped default is ON");
    ASSERT(strcmp(app_settings_obfuscation_source(), "shipped") == 0, "dropin: source shipped");
    ASSERT(!file_exists(op), "dropin: reading writes nothing");

    /* first change goes to the operator drop-in, nothing else */
    ASSERT(app_settings_set_obfuscation(0) == 0, "dropin: first change saved");
    ASSERT(file_exists(op), "dropin: 99-operator.conf written");
    ASSERT(strcmp(slurp(op, buf, sizeof(buf)), "credential_obfuscation=false\n") == 0,
           "dropin: the file holds the differing key");
    ASSERT(strncmp(app_settings_obfuscation_source(), "operator", 8) == 0, "dropin: source operator");
    ASSERT(!file_exists(legacy), "dropin: no settings.ini is created");

    /* back to the shipped value: the file is removed */
    ASSERT(app_settings_set_obfuscation(1) == 0, "dropin: back to default saved");
    ASSERT(!file_exists(op), "dropin: an empty drop-in is removed");
    ASSERT(strcmp(app_settings_obfuscation_source(), "shipped") == 0, "dropin: source shipped again");

    /* a drop-in of another program is read, shown and never touched */
    put_file(other, "credential_obfuscation=false\n");
    app_settings_reload();
    ASSERT(app_settings_get_obfuscation() == 0, "dropin: another program's drop-in is read");
    ASSERT(strstr(app_settings_obfuscation_source(), "drop-in") &&
           strstr(app_settings_obfuscation_source(), "50-infra-mgr.conf"),
           "dropin: source names the other drop-in");
    ASSERT(app_settings_set_obfuscation(0) == 0, "dropin: same as the other drop-in");
    ASSERT(!file_exists(op), "dropin: equal to the base, so no operator line");
    ASSERT(app_settings_set_obfuscation(1) == 0, "dropin: operator overrides the other drop-in");
    ASSERT(strcmp(slurp(op, buf, sizeof(buf)), "credential_obfuscation=true\n") == 0,
           "dropin: the override is the operator's line");
    ASSERT(strcmp(slurp(other, buf, sizeof(buf)), "credential_obfuscation=false\n") == 0,
           "dropin: the other program's file is unchanged");

    /* two editors: a second process image sees the first one's change */
    app_settings_reload();
    ASSERT(app_settings_get_obfuscation() == 1, "dropin: a second editor reads the operator file");
    unlink(op); unlink(other);

    /* a legacy settings.ini is moved once and removed */
    app_settings_reload();
    put_file(legacy, "credential_obfuscation=false\n");
    ASSERT(app_settings_get_obfuscation() == 0, "dropin: legacy value is kept");
    ASSERT(!file_exists(legacy), "dropin: legacy file is removed");
    ASSERT(strcmp(slurp(op, buf, sizeof(buf)), "credential_obfuscation=false\n") == 0,
           "dropin: legacy value moved into the operator drop-in");

    /* a legacy file holding the shipped value leaves no drop-in */
    unlink(op);
    app_settings_reload();
    put_file(legacy, "credential_obfuscation=true\n");
    ASSERT(app_settings_get_obfuscation() == 1, "dropin: legacy default value");
    ASSERT(!file_exists(legacy) && !file_exists(op), "dropin: legacy cleaned, no drop-in needed");

    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
    app_settings_reload();
    test_config_folder_view_mode();   /* the second key of the same drop-in (EMAIL-351) */
}

/* ── folder_view_mode: one home, the operator drop-in (EMAIL-351) ───── */

static void test_config_folder_view_mode(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    char *old_data = getenv("XDG_DATA_HOME");
    const char *home = TP("email-cli-fvm-home");
    test_rmtree(home);
    setenv("HOME", home, 1);
    unsetenv("XDG_CONFIG_HOME");
    unsetenv("XDG_DATA_HOME");
    char op[1200], ui[1200], dir[1000], buf[512];
    snprintf(dir, sizeof(dir), "%s/.config/email-cli/settings.d", home);
    snprintf(op, sizeof(op), "%s/99-operator.conf", dir);
    snprintf(ui, sizeof(ui), "%s/.local/share/email-cli/ui.ini", home);
    char cmd[1000];
    snprintf(cmd, sizeof(cmd), "%s/.local/share/email-cli", home);
    fs_mkdir_p(cmd, 0700);
    app_settings_reload();

    ASSERT(app_settings_get_folder_view_mode() == 1, "fvm: shipped default is tree");

    ASSERT(app_settings_set_folder_view_mode(0) == 0, "fvm: flat saved");
    ASSERT(strcmp(slurp(op, buf, sizeof(buf)), "folder_view_mode=0\n") == 0,
           "fvm: the operator drop-in holds only the key that differs");
    ASSERT(!file_exists(ui), "fvm: nothing is written to ui.ini");
    app_settings_reload();
    ASSERT(app_settings_get_folder_view_mode() == 0, "fvm: a new process reads the drop-in");

    /* the other setting does not disturb it, and both keys live in one file */
    ASSERT(app_settings_set_obfuscation(0) == 0, "fvm: obfuscation saved beside it");
    slurp(op, buf, sizeof(buf));
    ASSERT(strstr(buf, "credential_obfuscation=false\n") && strstr(buf, "folder_view_mode=0\n"),
           "fvm: one drop-in, both keys");
    ASSERT(app_settings_set_obfuscation(1) == 0, "fvm: obfuscation back");
    ASSERT(strcmp(slurp(op, buf, sizeof(buf)), "folder_view_mode=0\n") == 0, "fvm: the key stays");

    ASSERT(app_settings_set_folder_view_mode(1) == 0, "fvm: back to the shipped value");
    ASSERT(!file_exists(op), "fvm: the shipped value leaves no drop-in");

    /* ui.ini of an older version: moved once, the state keys stay */
    put_file(ui, "last_account=a@example.org\nfolder_view_mode=0\nfolder_cursor_x=INBOX\n");
    app_settings_reload();
    ASSERT(app_settings_get_folder_view_mode() == 0, "fvm: the ui.ini value is kept");
    ASSERT(strcmp(slurp(op, buf, sizeof(buf)), "folder_view_mode=0\n") == 0,
           "fvm: moved into the operator drop-in");
    slurp(ui, buf, sizeof(buf));
    ASSERT(!strstr(buf, "folder_view_mode") && strstr(buf, "last_account=a@example.org\n") &&
           strstr(buf, "folder_cursor_x=INBOX\n"),
           "fvm: ui.ini loses the key and keeps the state");
    ASSERT(ui_pref_get_str("folder_view_mode") == NULL, "fvm: ui.ini no longer answers for it");

    unlink(op);
    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
    if (old_data) setenv("XDG_DATA_HOME", old_data, 1); else unsetenv("XDG_DATA_HOME");
    app_settings_reload();
}

/* ── config_load_account ─────────────────────────────────────────────── */

void test_config_load_account(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    setenv("HOME", TP("email-cli-load-acct-test"), 1);
    unsetenv("XDG_CONFIG_HOME");

    Config cfg = {0};
    cfg.host   = strdup("imaps://imap.load-test.com");
    cfg.user   = strdup("load-acct@load-test.com");
    cfg.pass   = strdup("testpass");
    cfg.folder = strdup("INBOX");
    config_save_account(&cfg);
    free(cfg.host); free(cfg.user); free(cfg.pass); free(cfg.folder);

    Config *loaded = config_load_account("load-acct@load-test.com");
    ASSERT(loaded != NULL, "config_load_account: found by user");
    if (loaded) {
        ASSERT(strcmp(loaded->user, "load-acct@load-test.com") == 0,
               "config_load_account: user matches");
        config_free(loaded);
    }

    Config *miss = config_load_account("nobody@nowhere.invalid");
    ASSERT(miss == NULL, "config_load_account: missing returns NULL");

    Config *null_r = config_load_account(NULL);
    ASSERT(null_r == NULL, "config_load_account: NULL arg returns NULL");

    Config *empty_r = config_load_account("");
    ASSERT(empty_r == NULL, "config_load_account: empty arg returns NULL");

    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
}

/* ── config_migrate_credentials ──────────────────────────────────────── */

void test_config_migrate(void) {
    char *old_home = getenv("HOME");
    char *old_xdg  = getenv("XDG_CONFIG_HOME");
    setenv("HOME", TP("email-cli-migrate-test"), 1);
    unsetenv("XDG_CONFIG_HOME");

    Config cfg = {0};
    cfg.host   = strdup("imaps://imap.mig.com");
    cfg.user   = strdup("migrate@mig.com");
    cfg.pass   = strdup("pass");
    cfg.folder = strdup("INBOX");
    config_save_account(&cfg);
    free(cfg.host); free(cfg.user); free(cfg.pass); free(cfg.folder);

    int rc = config_migrate_credentials();
    ASSERT(rc == 0, "config_migrate_credentials: returns 0");

    /* No accounts → also returns 0 */
    setenv("HOME", TP("email-cli-migrate-empty-test"), 1);
    rc = config_migrate_credentials();
    ASSERT(rc == 0, "config_migrate_credentials: empty home returns 0");

    if (old_home) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg)  setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
}
