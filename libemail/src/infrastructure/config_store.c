/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-03-24 */
/* Loads and saves the account configuration with obfuscated credentials. */
#include "config_store.h"
#include "op_history.h"
#include "config.h"
#include "local_store.h"
#include "fs_util.h"
#include "platform/path.h"
#include "platform/credential_key.h"
#include "raii.h"
#include "logger.h"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>

#define CONFIG_APP_DIR "email-cli"

/** @brief Trims leading and trailing whitespace from a string in-place. */
static char* trim(char *str) {
    char *end;
    while (isspace((unsigned char)*str)) str++;
    if (*str == 0) return str;
    end = str + strlen(str) - 1;
    while (end > str && isspace((unsigned char)*end)) end--;
    end[1] = '\0';
    return str;
}

/** Returns heap-allocated path to the accounts/ directory. Caller must free. */
static char *get_accounts_dir(void) {
    const char *config_base = platform_config_dir();
    if (!config_base) return NULL;
    char *dir = NULL;
    if (asprintf(&dir, "%s/%s/accounts", config_base, CONFIG_APP_DIR) == -1)
        return NULL;
    return dir;
}

/* ── Global application settings ────────────────────────────────────────── *
 * The shipped value of every key is built in (credential_obfuscation=true).
 * Drop-ins in <config>/email-cli/settings.d/NAME.conf override it in name order;
 * an editor (the TUI, the CLI) writes only 99-operator.conf, and only the keys
 * whose value differs from what the shipped value and the other drop-ins give
 * (policies/network-and-config-model.md).  The retired settings.ini is read
 * once, moved into the drop-in and removed. */

#define SETTINGS_OPERATOR_FILE "99-operator.conf"

/** One run-time setting: its key, shipped value and kind. */
typedef struct { const char *name; int dflt; int is_bool; } SettingDef;

enum { SET_OBFUSCATION = 0, SET_FOLDER_VIEW, SET_COUNT };
static const SettingDef SETTING_DEFS[SET_COUNT] = {
    { "credential_obfuscation", 1, 1 },   /* shipped: ON */
    { "folder_view_mode",       1, 0 },   /* 1 = tree, 0 = flat (EMAIL-351) */
};

#define SOURCE_LEN 4400
/* The cached settings of this process. */
static struct {
    int  loaded;
    int  values[SET_COUNT];
    char sources[SET_COUNT][SOURCE_LEN];
} g_settings;

/** Integer value of @p text (0 when it is not a number). */
static int setting_int(const char *text) {
    long v = strtol(text, NULL, 10);
    return v < 0 || v > 1000000 ? 0 : (int)v;
}

static char *get_settings_dir(void) {
    const char *config_base = platform_config_dir();
    if (!config_base) return NULL;
    char *path = NULL;
    if (asprintf(&path, "%s/%s/settings.d", config_base, CONFIG_APP_DIR) == -1)
        return NULL;
    return path;
}

static char *get_legacy_settings_path(void) {
    const char *config_base = platform_config_dir();
    if (!config_base) return NULL;
    char *path = NULL;
    if (asprintf(&path, "%s/%s/settings.ini", config_base, CONFIG_APP_DIR) == -1)
        return NULL;
    return path;
}

/** Parses the known keys of @p path into @p vals; found[i] is set for each key it sets. */
static void settings_read_file(const char *path, int *vals, int *found) {
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char *key = strtok(line, "=");
        char *val = strtok(NULL, "\n");
        if (!key || !val) continue;
        key = trim(key); val = trim(val);
        if (key[0] == '#') continue;
        int known = 0;
        for (int i = 0; i < SET_COUNT; i++) {
            if (strcmp(key, SETTING_DEFS[i].name) != 0) continue;
            known = 1;
            vals[i] = SETTING_DEFS[i].is_bool
                ? ((strcmp(val, "true") == 0 || strcmp(val, "1") == 0) ? 1 : 0)
                : setting_int(val);
            if (found) found[i] = 1;
        }
        if (!known)
            fprintf(stderr, "Error: unknown key '%s' in %s\n", key, path);
    }
    fclose(fp);
}

static int name_cmp(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/** Sorted names of the *.conf drop-ins of @p dir (skipping the operator's when asked); *n counts them. */
static char **settings_list(const char *dir, int skip_operator, size_t *n) {
    *n = 0;
    DIR *d = opendir(dir);
    if (!d) return NULL;
    char **names = NULL;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        int conf = e->d_name[0] != '.' && l >= 6 && strcmp(e->d_name + l - 5, ".conf") == 0;
        if (!conf || (skip_operator && strcmp(e->d_name, SETTINGS_OPERATOR_FILE) == 0)) continue;
        char **nn = realloc(names, (*n + 1) * sizeof(*names));
        if (!nn) break;
        names = nn;
        names[*n] = strdup(e->d_name);
        if (names[*n]) (*n)++;
    }
    closedir(d);
    if (*n > 1) qsort(names, *n, sizeof(*names), name_cmp);
    return names;
}

/**
 * Values after the shipped defaults and every drop-in, except the operator's
 * file when @p skip_operator.  @p sources (may be NULL) receives where each
 * effective value comes from.
 */
static void settings_effective(int skip_operator, int *vals, char (*sources)[SOURCE_LEN]) {
    for (int i = 0; i < SET_COUNT; i++) {
        vals[i] = SETTING_DEFS[i].dflt;
        if (sources) snprintf(sources[i], SOURCE_LEN, "shipped");
    }
    RAII_STRING char *dir = get_settings_dir();
    size_t n = 0;
    char **names = dir ? settings_list(dir, skip_operator, &n) : NULL;
    for (size_t i = 0; i < n; i++) {
        char path[4096];
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        int found[SET_COUNT] = { 0 };
        settings_read_file(path, vals, found);
        int op = strcmp(names[i], SETTINGS_OPERATOR_FILE) == 0;
        for (int k = 0; k < SET_COUNT && sources; k++)
            if (found[k])
                snprintf(sources[k], SOURCE_LEN, op ? "operator (%s)" : "drop-in %s", path);
        free(names[i]);
    }
    free(names);
}

/**
 * Makes 99-operator.conf hold the keys of @p vals that differ from @p base,
 * and removes the file when none does.  Written atomically (temp file, rename).
 * @return 0 on success, -1 on error.
 */
static int settings_write_operator(const int *vals, const int *base) {
    RAII_STRING char *dir = get_settings_dir();
    if (!dir) return -1;
    char path[4096];
    snprintf(path, sizeof(path), "%s/%s", dir, SETTINGS_OPERATOR_FILE);
    int differs = 0;
    for (int i = 0; i < SET_COUNT; i++) if (vals[i] != base[i]) differs = 1;
    if (!differs) {
        if (unlink(path) != 0 && errno != ENOENT) return -1;
        return 0;
    }
    if (fs_mkdir_p(dir, 0700) != 0) return -1;
    char tmp[4200];
    snprintf(tmp, sizeof(tmp), "%s/.%s.%d.tmp", dir, SETTINGS_OPERATOR_FILE, (int)getpid());
    FILE *fp = fopen(tmp, "w");
    if (!fp) return -1;
    for (int i = 0; i < SET_COUNT; i++) {
        if (vals[i] == base[i]) continue;
        if (SETTING_DEFS[i].is_bool)
            fprintf(fp, "%s=%s\n", SETTING_DEFS[i].name, vals[i] ? "true" : "false");
        else
            fprintf(fp, "%s=%d\n", SETTING_DEFS[i].name, vals[i]);
    }
    if (fclose(fp) != 0) { unlink(tmp); return -1; }
    fs_ensure_permissions(tmp, 0600);
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

/** Moves a legacy settings.ini into the operator drop-in, once. */
static void settings_migrate_legacy(void) {
    RAII_STRING char *old = get_legacy_settings_path();
    if (!old || access(old, F_OK) != 0) return;
    int legacy[SET_COUNT], found[SET_COUNT] = { 0 };
    for (int i = 0; i < SET_COUNT; i++) legacy[i] = SETTING_DEFS[i].dflt;
    settings_read_file(old, legacy, found);
    /* This program never writes settings.ini, so one that exists was written
     * after the last drop-in: its value wins and is moved into the drop-in. */
    if (found[SET_OBFUSCATION]) {
        int base[SET_COUNT], cur[SET_COUNT];
        settings_effective(1, base, NULL);
        settings_effective(0, cur, NULL);
        cur[SET_OBFUSCATION] = legacy[SET_OBFUSCATION];
        if (settings_write_operator(cur, base) != 0)
            return; /* keep the old file; try again next run */
    }
    if (unlink(old) != 0)
        fprintf(stderr, "Warning: cannot remove the migrated %s: %s\n", old, strerror(errno));
}

/**
 * Moves folder_view_mode out of ui.ini (a state file in the data directory)
 * into the operator drop-in, once (EMAIL-351).  The line is removed from
 * ui.ini only after the drop-in was written; last_account and the folder
 * cursors stay there as state.
 */
static void settings_migrate_ui_ini(void) {
    RAII_STRING char *old = ui_pref_get_str("folder_view_mode");
    if (!old) return;
    int base[SET_COUNT], cur[SET_COUNT];
    settings_effective(1, base, NULL);
    settings_effective(0, cur, NULL);
    cur[SET_FOLDER_VIEW] = setting_int(old) ? 1 : 0;
    if (settings_write_operator(cur, base) != 0) return; /* try again next run */
    if (ui_pref_set_str("folder_view_mode", NULL) != 0)
        fprintf(stderr, "Warning: cannot remove the migrated folder_view_mode from ui.ini\n");
}

static void load_settings_once(void) {
    if (g_settings.loaded) return;
    g_settings.loaded = 1;
    settings_migrate_legacy();
    settings_migrate_ui_ini();
    settings_effective(0, g_settings.values, g_settings.sources);
}

int app_settings_get_obfuscation(void) {
    load_settings_once();
    return g_settings.values[SET_OBFUSCATION];
}

void app_settings_reload(void) {
    g_settings.loaded = 0;
}

const char *app_settings_obfuscation_source(void) {
    load_settings_once();
    return g_settings.sources[SET_OBFUSCATION];
}

/** Sets setting @p which to @p value: operator drop-in written in the same step. */
static int settings_set(int which, int value) {
    load_settings_once();
    int cur[SET_COUNT], base[SET_COUNT];
    settings_effective(0, cur, NULL);
    settings_effective(1, base, NULL);
    cur[which] = value;
    if (settings_write_operator(cur, base) != 0) return -1;
    g_settings.loaded = 0; /* re-read the values and their sources */
    load_settings_once();
    return 0;
}

int app_settings_set_obfuscation(int enabled) {
    load_settings_once();
    int was = g_settings.values[SET_OBFUSCATION];
    if (settings_set(SET_OBFUSCATION, enabled ? 1 : 0) != 0) return -1;
    OpRecord rec = { "", "setting", "settings", "credential_obfuscation",
                     was ? "true" : "false", g_settings.values[SET_OBFUSCATION] ? "true" : "false",
                     "", OPH_REVERTABLE, 0 };
    op_history_record(&rec);
    return 0;
}

int app_settings_get_folder_view_mode(void) {
    load_settings_once();
    return g_settings.values[SET_FOLDER_VIEW];
}

const char *app_settings_folder_view_mode_source(void) {
    load_settings_once();
    return g_settings.sources[SET_FOLDER_VIEW];
}

int app_settings_set_folder_view_mode(int tree) {
    int rc = settings_set(SET_FOLDER_VIEW, tree ? 1 : 0);
    if (rc != 0)
        fprintf(stderr, "Warning: could not save folder_view_mode to settings.d/99-operator.conf: %s\n",
                strerror(errno));
    return rc;
}

/* ── Base64 encode / decode ──────────────────────────────────────────────── */

static const char B64CHARS[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/** Returns heap-allocated base64 string. Caller must free(). */
static char *b64_encode(const unsigned char *src, size_t src_len) {
    size_t out_len = ((src_len + 2) / 3) * 4 + 1;
    char *out = malloc(out_len);
    if (!out) return NULL;
    size_t i, j = 0;
    for (i = 0; i + 2 < src_len; i += 3) {
        out[j++] = B64CHARS[src[i] >> 2];
        out[j++] = B64CHARS[((src[i] & 3) << 4)   | (src[i+1] >> 4)];
        out[j++] = B64CHARS[((src[i+1] & 0xf) << 2) | (src[i+2] >> 6)];
        out[j++] = B64CHARS[src[i+2] & 0x3f];
    }
    size_t rem = src_len - i;
    if (rem == 1) {
        out[j++] = B64CHARS[src[i] >> 2];
        out[j++] = B64CHARS[(src[i] & 3) << 4];
        out[j++] = '='; out[j++] = '=';
    } else if (rem == 2) {
        out[j++] = B64CHARS[src[i] >> 2];
        out[j++] = B64CHARS[((src[i] & 3) << 4) | (src[i+1] >> 4)];
        out[j++] = B64CHARS[(src[i+1] & 0xf) << 2];
        out[j++] = '=';
    }
    out[j] = '\0';
    return out;
}

static int b64_char_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    if (c == '=') return 0;
    return -1;
}

/**
 * Decode base64 string into *out (heap-allocated). Caller must free().
 * Returns 0 on success, -1 on error.
 */
static int b64_decode(const char *src, unsigned char **out, size_t *out_len) {
    size_t src_len = strlen(src);
    if (src_len == 0 || src_len % 4 != 0) return -1;

    size_t dec_len = (src_len / 4) * 3;
    if (src[src_len - 1] == '=') dec_len--;
    if (src[src_len - 2] == '=') dec_len--;

    unsigned char *buf = malloc(dec_len + 1);
    if (!buf) return -1;

    size_t j = 0;
    for (size_t i = 0; i < src_len; i += 4) {
        int a = b64_char_val(src[i]);
        int b = b64_char_val(src[i+1]);
        int c = b64_char_val(src[i+2]);
        int d = b64_char_val(src[i+3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) { free(buf); return -1; }
        buf[j++] = (unsigned char)((a << 2) | (b >> 4));
        if (src[i+2] != '=') buf[j++] = (unsigned char)((b << 4) | (c >> 2));
        if (src[i+3] != '=') buf[j++] = (unsigned char)((c << 6) | d);
    }
    buf[j] = '\0';
    *out = buf;
    *out_len = j;
    return 0;
}

/* ── Credential encryption / decryption (AES-256-GCM) ───────────────────── */

/**
 * Encrypt plaintext with AES-256-GCM using a key derived from the email.
 * Returns heap-allocated "enc:<base64(iv|ciphertext|tag)>" string,
 * or NULL if key derivation failed (caller falls back to plaintext).
 */
static char *encrypt_credential(const char *plaintext, const char *email) {
    if (!plaintext || !*plaintext)
        return strdup(plaintext ? plaintext : "");

    unsigned char key[32];
    if (platform_derive_credential_key(email, key) != 0)
        return NULL; /* no key source available — store plaintext */

    unsigned char iv[12];
    if (RAND_bytes(iv, sizeof(iv)) != 1) return NULL;

    size_t pt_len = strlen(plaintext);
    unsigned char *ct = malloc(pt_len + 1);
    if (!ct) return NULL;

    unsigned char tag[16];
    int outl = 0, finl = 0;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) { free(ct); return NULL; }
    EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, key, iv);
    EVP_EncryptUpdate(ctx, ct, &outl, (const unsigned char *)plaintext, (int)pt_len);
    EVP_EncryptFinal_ex(ctx, ct + outl, &finl);
    EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag);
    EVP_CIPHER_CTX_free(ctx);

    /* Pack: iv[12] | ciphertext[pt_len] | tag[16] */
    size_t packed_len = 12 + pt_len + 16;
    unsigned char *packed = malloc(packed_len);
    if (!packed) { free(ct); return NULL; }
    memcpy(packed,              iv,  12);
    memcpy(packed + 12,         ct,  pt_len);
    memcpy(packed + 12 + pt_len, tag, 16);
    free(ct);

    char *b64 = b64_encode(packed, packed_len);
    free(packed);
    if (!b64) return NULL;

    char *result = NULL;
    if (asprintf(&result, "enc:%s", b64) == -1) result = NULL;
    free(b64);
    return result;
}

/**
 * Decrypt a credential value.
 * - If value starts with "enc:", decrypt using a key derived from email.
 * - Otherwise return a copy of the plaintext value.
 * Returns heap-allocated plaintext, or NULL on decryption failure.
 */
static char *decrypt_credential(const char *value, const char *email) {
    if (!value) return NULL;
    if (strncmp(value, "enc:", 4) != 0) return strdup(value);

    unsigned char *packed = NULL;
    size_t packed_len = 0;
    if (b64_decode(value + 4, &packed, &packed_len) != 0) return NULL;
    if (packed_len < 12 + 16) { free(packed); return NULL; }

    unsigned char key[32];
    if (platform_derive_credential_key(email, key) != 0) {
        free(packed);
        return NULL;
    }

    unsigned char *iv  = packed;
    size_t ct_len      = packed_len - 12 - 16;
    unsigned char *ct  = packed + 12;
    unsigned char *tag = packed + 12 + ct_len;

    unsigned char *pt = malloc(ct_len + 1);
    if (!pt) { free(packed); return NULL; }

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) { free(packed); free(pt); return NULL; }

    EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, key, iv);
    EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, tag);
    int outl = 0, finl = 0;
    EVP_DecryptUpdate(ctx, pt, &outl, ct, (int)ct_len);
    int ok = EVP_DecryptFinal_ex(ctx, pt + outl, &finl);
    EVP_CIPHER_CTX_free(ctx);
    free(packed);

    if (ok != 1) {
        /* Authentication failed — wrong key (system data changed) */
        free(pt);
        return NULL;
    }
    pt[ct_len] = '\0';
    return (char *)pt;
}

/* ── Config read / write ────────────────────────────────────────────────── */

/** Write one config struct to an open FILE, encrypting credentials if enabled. */
static void write_config_to_fp(FILE *fp, const Config *cfg) {
    int obfus = app_settings_get_obfuscation();
    const char *email = cfg->user ? cfg->user : "";

    fprintf(fp, "EMAIL_HOST=%s\n",   cfg->host   ? cfg->host   : "");
    fprintf(fp, "EMAIL_USER=%s\n",   cfg->user   ? cfg->user   : "");

    /* Credentials: encrypt when obfuscation is on */
    {
        char *enc = (obfus && cfg->pass && *cfg->pass)
                    ? encrypt_credential(cfg->pass, email) : NULL;
        fprintf(fp, "EMAIL_PASS=%s\n", enc ? enc : (cfg->pass ? cfg->pass : ""));
        free(enc);
    }

    fprintf(fp, "EMAIL_FOLDER=%s\n", cfg->folder ? cfg->folder : "INBOX");
    if (cfg->sent_folder)  fprintf(fp, "EMAIL_SENT_FOLDER=%s\n", cfg->sent_folder);
    if (cfg->trash_folder) fprintf(fp, "TRASH_FOLDER=%s\n",      cfg->trash_folder);
    if (cfg->archive_folder) fprintf(fp, "ARCHIVE_FOLDER=%s\n",  cfg->archive_folder);
    if (cfg->ssl_no_verify) fprintf(fp, "SSL_NO_VERIFY=1\n");
    fprintf(fp, "SYNC_INTERVAL=%d\n", cfg->sync_interval);
    if (cfg->smtp_host) fprintf(fp, "SMTP_HOST=%s\n", cfg->smtp_host);
    if (cfg->smtp_port) fprintf(fp, "SMTP_PORT=%d\n", cfg->smtp_port);
    if (cfg->smtp_user) fprintf(fp, "SMTP_USER=%s\n", cfg->smtp_user);
    if (cfg->smtp_pass) {
        char *enc = (obfus && *cfg->smtp_pass)
                    ? encrypt_credential(cfg->smtp_pass, email) : NULL;
        fprintf(fp, "SMTP_PASS=%s\n", enc ? enc : cfg->smtp_pass);
        free(enc);
    }
    if (cfg->gmail_mode) fprintf(fp, "GMAIL_MODE=1\n");
    if (cfg->gmail_refresh_token) {
        char *enc = (obfus && *cfg->gmail_refresh_token)
                    ? encrypt_credential(cfg->gmail_refresh_token, email) : NULL;
        fprintf(fp, "GMAIL_REFRESH_TOKEN=%s\n", enc ? enc : cfg->gmail_refresh_token);
        free(enc);
    }
    if (cfg->gmail_client_id) fprintf(fp, "GMAIL_CLIENT_ID=%s\n", cfg->gmail_client_id);
    if (cfg->gmail_client_secret) fprintf(fp, "GMAIL_CLIENT_SECRET=%s\n", cfg->gmail_client_secret);
}

/** Load a config from a specific file path. Decrypts enc: credentials transparently.
 *  Sets *out_needs_resave to 1 if any credential was plaintext and obfuscation is ON.
 *  @p quiet: print nothing (a library caller); @p reason receives a CFG_LOAD_*
 *  value, the cause of a NULL (EMAIL-347: returned, not left in a global). */
static Config *load_config_from_path(const char *path, int *out_needs_resave, int quiet, int *reason) {
    *reason = CFG_LOAD_OK;
    RAII_FILE FILE *fp = fopen(path, "r");
    if (!fp) {
        *reason = errno == ENOENT ? CFG_LOAD_NOT_FOUND : CFG_LOAD_UNREADABLE;
        return NULL;
    }

    Config *cfg = calloc(1, sizeof(Config));
    if (!cfg) { *reason = CFG_LOAD_NO_MEMORY; return NULL; }

    int plaintext_cred_found  = 0; /* set if any credential lacks enc: prefix */
    int encrypted_cred_found  = 0; /* set if any credential has  enc: prefix */
    char line[1024]; /* wider than before — enc: values can be long */
    while (fgets(line, sizeof(line), fp)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim(line);
        char *val = trim(eq + 1);
        /* Strip trailing newline from val */
        size_t vlen = strlen(val);
        while (vlen > 0 && (val[vlen-1] == '\n' || val[vlen-1] == '\r'))
            val[--vlen] = '\0';

        if      (strcmp(key, "EMAIL_HOST")          == 0) cfg->host               = strdup(val);
        else if (strcmp(key, "EMAIL_USER")          == 0) cfg->user               = strdup(val);
        else if (strcmp(key, "EMAIL_PASS")          == 0) {
            cfg->pass = strdup(val);
            if (val[0]) { if (strncmp(val, "enc:", 4) == 0) encrypted_cred_found = 1;
                          else                               plaintext_cred_found  = 1; }
        }
        else if (strcmp(key, "EMAIL_FOLDER")        == 0) cfg->folder             = strdup(val);
        else if (strcmp(key, "EMAIL_SENT_FOLDER")   == 0) cfg->sent_folder        = strdup(val);
        else if (strcmp(key, "TRASH_FOLDER")        == 0) cfg->trash_folder       = strdup(val);
        else if (strcmp(key, "ARCHIVE_FOLDER")      == 0) cfg->archive_folder    = strdup(val);
        else if (strcmp(key, "SSL_NO_VERIFY")       == 0) cfg->ssl_no_verify      = atoi(val);
        else if (strcmp(key, "SYNC_INTERVAL")       == 0) cfg->sync_interval      = atoi(val);
        else if (strcmp(key, "SMTP_HOST")           == 0) cfg->smtp_host          = strdup(val);
        else if (strcmp(key, "SMTP_PORT")           == 0) cfg->smtp_port          = atoi(val);
        else if (strcmp(key, "SMTP_USER")           == 0) cfg->smtp_user          = strdup(val);
        else if (strcmp(key, "SMTP_PASS")           == 0) {
            cfg->smtp_pass = strdup(val);
            if (val[0]) { if (strncmp(val, "enc:", 4) == 0) encrypted_cred_found = 1;
                          else                               plaintext_cred_found  = 1; }
        }
        else if (strcmp(key, "GMAIL_MODE")          == 0) cfg->gmail_mode         = atoi(val);
        else if (strcmp(key, "GMAIL_REFRESH_TOKEN") == 0) {
            cfg->gmail_refresh_token = strdup(val);
            if (val[0]) { if (strncmp(val, "enc:", 4) == 0) encrypted_cred_found = 1;
                          else                               plaintext_cred_found  = 1; }
        }
        else if (strcmp(key, "GMAIL_CLIENT_ID")     == 0) cfg->gmail_client_id    = strdup(val);
        else if (strcmp(key, "GMAIL_CLIENT_SECRET") == 0) cfg->gmail_client_secret = strdup(val);
    }
    if (!cfg->folder) cfg->folder = strdup("INBOX");

    /* Decrypt any enc: credential fields using the account email as key context */
    const char *email = cfg->user ? cfg->user : "";

    if (cfg->pass && strncmp(cfg->pass, "enc:", 4) == 0) {
        char *dec = decrypt_credential(cfg->pass, email);
        free(cfg->pass);
        if (dec) {
            cfg->pass = dec;
        } else {
            if (!quiet) fprintf(stderr,
                "Warning: Could not decrypt stored password for '%s'.\n"
                "  The system key may have changed. Re-enter the password with:\n"
                "    email-cli config password\n", email);
            cfg->pass = NULL;
            *reason = CFG_LOAD_UNDECRYPTABLE;
        }
    }

    if (cfg->smtp_pass && strncmp(cfg->smtp_pass, "enc:", 4) == 0) {
        char *dec = decrypt_credential(cfg->smtp_pass, email);
        free(cfg->smtp_pass);
        cfg->smtp_pass = dec; /* NULL on failure is acceptable for SMTP */
        if (!dec) *reason = CFG_LOAD_UNDECRYPTABLE;
    }

    if (cfg->gmail_refresh_token && strncmp(cfg->gmail_refresh_token, "enc:", 4) == 0) {
        char *dec = decrypt_credential(cfg->gmail_refresh_token, email);
        free(cfg->gmail_refresh_token);
        if (dec) {
            cfg->gmail_refresh_token = dec;
        } else {
            if (!quiet) fprintf(stderr,
                "Warning: Could not decrypt stored refresh token for '%s'.\n"
                "  Re-run the Gmail OAuth2 setup: email-cli add-account\n", email);
            cfg->gmail_refresh_token = NULL;
            *reason = CFG_LOAD_UNDECRYPTABLE;
        }
    }

    if (*reason == CFG_LOAD_UNDECRYPTABLE && quiet) { config_free(cfg); return NULL; }

    /* Gmail mode requires user + refresh token; IMAP mode requires host + user + pass */
    if (cfg->gmail_mode) {
        if (!cfg->user || !cfg->gmail_refresh_token) { *reason = CFG_LOAD_UNREADABLE; config_free(cfg); return NULL; }
    } else {
        if (!cfg->host || !cfg->user || !cfg->pass) { *reason = CFG_LOAD_UNREADABLE; config_free(cfg); return NULL; }
    }

    /* TLS enforcement (IMAP mode only — Gmail uses OAuth2 over HTTPS) */
    if (!cfg->gmail_mode && !cfg->ssl_no_verify) {
        if (strncmp(cfg->host, "imaps://", 8) != 0) {
            if (!quiet) fprintf(stderr,
                "Error: EMAIL_HOST must start with imaps:// (TLS required).\n"
                "  Got: %s\n", cfg->host);
            *reason = CFG_LOAD_UNREADABLE;
            config_free(cfg);
            return NULL;
        }
        if (cfg->smtp_host && cfg->smtp_host[0] &&
            strncmp(cfg->smtp_host, "smtps://", 8) != 0) {
            if (!quiet) fprintf(stderr,
                "Error: SMTP_HOST must start with smtps:// (TLS required).\n"
                "  Got: %s\n", cfg->smtp_host);
            *reason = CFG_LOAD_UNREADABLE;
            config_free(cfg);
            return NULL;
        }
    }
    if (out_needs_resave)
        *out_needs_resave = (plaintext_cred_found &&  app_settings_get_obfuscation())  /* plaintext → encrypt */
                         || (encrypted_cred_found && !app_settings_get_obfuscation()); /* enc: → plaintext  */
    return cfg;
}

/* ── Public API ──────────────────────────────────────────────────────────── */

Config *config_load_account(const char *name) {
    if (!name || !name[0]) return NULL;
    int count = 0;
    AccountEntry *list = config_list_accounts(&count);
    if (!list || count == 0) { config_free_account_list(list, count); return NULL; }
    Config *result = NULL;
    for (int i = 0; i < count; i++) {
        int match = (list[i].name && strcmp(list[i].name, name) == 0) ||
                    (list[i].cfg  && list[i].cfg->user &&
                     strcmp(list[i].cfg->user, name) == 0);
        if (match) { result = list[i].cfg; list[i].cfg = NULL; break; }
    }
    config_free_account_list(list, count);
    return result;
}

/* The account in @p dir whose EMAIL_USER is @p name; NULL with @p reason
 * CFG_LOAD_NOT_FOUND, or CFG_LOAD_NO_MEMORY when a candidate could not be
 * read for want of memory (EMAIL-347: not told as "no such account"). */
static Config *find_by_user(const char *dir, const char *name, int *reason) {
    char path[1024];
    RAII_DIR DIR *d = opendir(dir);
    struct dirent *ent;
    *reason = CFG_LOAD_NOT_FOUND;
    while (d && (ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        snprintf(path, sizeof(path), "%s/%s/config.ini", dir, ent->d_name);
        int why = CFG_LOAD_OK;
        Config *c = load_config_from_path(path, NULL, 1, &why);
        if (why == CFG_LOAD_NO_MEMORY) { *reason = why; return NULL; }
        if (c && c->user && strcmp(c->user, name) == 0) {
            *reason = CFG_LOAD_OK;
            return c;
        }
        config_free(c);
    }
    return NULL;
}

Config *config_load_account_quiet(const char *name, int *reason) {
    int dummy;
    if (!reason) reason = &dummy;
    *reason = CFG_LOAD_NOT_FOUND;
    if (!name || !name[0] || name[0] == '.' || strchr(name, '/')) return NULL;
    RAII_STRING char *dir = get_accounts_dir();
    if (!dir) { *reason = CFG_LOAD_NO_MEMORY; return NULL; }
    char path[1024];
    Config *cfg = NULL;
    snprintf(path, sizeof(path), "%s/%s/config.ini", dir, name);
    cfg = load_config_from_path(path, NULL, 1, reason);
    /* not a directory name: an account whose EMAIL_USER is the name */
    if (!cfg && *reason == CFG_LOAD_NOT_FOUND) cfg = find_by_user(dir, name, reason);
    return cfg;
}

Config* config_load_from_store(void) {
    load_settings_once(); /* migrate a legacy settings.ini */
    int count = 0;
    AccountEntry *list = config_list_accounts(&count);
    if (!list || count == 0) {
        config_free_account_list(list, count);
        return NULL;
    }
    Config *result = list[0].cfg;
    list[0].cfg = NULL;
    config_free_account_list(list, count);
    return result;
}

/* ── The operation history of the account fields ─────────────────────── */

/** One account field as the history sees it. */
typedef struct {
    const char *name;
    int secret;
    const char *(*get)(const Config *c, char *buf, size_t size);
    int (*set)(Config *c, const char *v);
} AcctField;

static const char *nzs(const char *s) { return s ? s : ""; }
static int set_str(char **dst, const char *v) {
    char *d = strdup(v);
    if (!d) return -1;
    free(*dst);
    *dst = d;
    return 0;
}
#define ACCT_STR(NAME, FIELD, SECRET) \
    static const char *get_##FIELD(const Config *c, char *b, size_t n) { (void)b; (void)n; return nzs(c->FIELD); } \
    static int set_##FIELD(Config *c, const char *v) { return set_str(&c->FIELD, v); }
ACCT_STR("host", host, 0)
static const char *get_folder(const Config *c, char *b, size_t n) {
    (void)b; (void)n;
    return c->folder && c->folder[0] ? c->folder : "INBOX";
}
static int set_folder(Config *c, const char *v) { return set_str(&c->folder, v); }
ACCT_STR("sent_folder", sent_folder, 0)
ACCT_STR("archive_folder", archive_folder, 0)
ACCT_STR("trash_folder", trash_folder, 0)
ACCT_STR("smtp_host", smtp_host, 0)
ACCT_STR("smtp_user", smtp_user, 0)
ACCT_STR("gmail_client_id", gmail_client_id, 0)
ACCT_STR("pass", pass, 1)
ACCT_STR("smtp_pass", smtp_pass, 1)
ACCT_STR("gmail_refresh_token", gmail_refresh_token, 1)
ACCT_STR("gmail_client_secret", gmail_client_secret, 1)
#define ACCT_INT(FIELD) \
    static const char *get_##FIELD(const Config *c, char *b, size_t n) { snprintf(b, n, "%d", c->FIELD); return b; } \
    static int set_##FIELD(Config *c, const char *v) { c->FIELD = atoi(v); return 0; }
ACCT_INT(ssl_no_verify)
ACCT_INT(sync_interval)
ACCT_INT(smtp_port)
ACCT_INT(gmail_mode)

static const AcctField g_acct_fields[] = {
    { "host", 0, get_host, set_host },
    { "folder", 0, get_folder, set_folder },
    { "sent_folder", 0, get_sent_folder, set_sent_folder },
    { "archive_folder", 0, get_archive_folder, set_archive_folder },
    { "trash_folder", 0, get_trash_folder, set_trash_folder },
    { "ssl_no_verify", 0, get_ssl_no_verify, set_ssl_no_verify },
    { "sync_interval", 0, get_sync_interval, set_sync_interval },
    { "smtp_host", 0, get_smtp_host, set_smtp_host },
    { "smtp_port", 0, get_smtp_port, set_smtp_port },
    { "smtp_user", 0, get_smtp_user, set_smtp_user },
    { "gmail_mode", 0, get_gmail_mode, set_gmail_mode },
    { "gmail_client_id", 0, get_gmail_client_id, set_gmail_client_id },
    { "pass", 1, get_pass, set_pass },
    { "smtp_pass", 1, get_smtp_pass, set_smtp_pass },
    { "gmail_refresh_token", 1, get_gmail_refresh_token, set_gmail_refresh_token },
    { "gmail_client_secret", 1, get_gmail_client_secret, set_gmail_client_secret },
};
#define ACCT_NFIELDS ((int)(sizeof(g_acct_fields) / sizeof(g_acct_fields[0])))

/** Records one step per field that differs between @p before and @p after;
 *  a new account is one step "add". */
static void record_account_diff(const Config *before, const Config *after) {
    char object[600];
    snprintf(object, sizeof(object), "account %s", after->user);
    if (!before) {
        OpRecord rec = { after->user, "account", object, "add", "", after->host ? after->host
                         : (after->gmail_mode ? "gmail" : ""), "", OPH_COMPENSABLE, 0 };
        op_history_record(&rec);
        return;
    }
    for (int i = 0; i < ACCT_NFIELDS; i++) {
        const AcctField *f = &g_acct_fields[i];
        char b1[32], b2[32];
        const char *ov = f->get(before, b1, sizeof(b1));
        const char *nv = f->get(after, b2, sizeof(b2));
        OpRecord rec = { after->user, "account", object, f->name, ov, nv, "",
                         OPH_REVERTABLE, f->secret };
        op_history_record(&rec);
    }
}

int config_revert_step(const OpStep *st, char *refusal, size_t size) {
    if (strcmp(st->op, "setting") == 0) {
        int cur = app_settings_get_obfuscation();
        if (strcmp(st->thing, "credential_obfuscation") != 0 ||
            strcmp(cur ? "true" : "false", st->new_value) != 0) {
            snprintf(refusal, size, "the setting %s was changed after step %lu",
                     st->thing, st->id);
            return -1;
        }
        op_history_revert_begin(st->id);
        int rc = app_settings_set_obfuscation(strcmp(st->old_value, "true") == 0);
        op_history_revert_end();
        if (rc != 0) snprintf(refusal, size, "the settings file could not be written");
        return rc;
    }
    const char *name = strncmp(st->object, "account ", 8) == 0 ? st->object + 8 : "";
    Config *cfg = config_load_account(name);
    if (!cfg) {
        snprintf(refusal, size, "the account %s does not exist any more", name);
        return -1;
    }
    for (int i = 0; i < ACCT_NFIELDS; i++) {
        const AcctField *f = &g_acct_fields[i];
        if (strcmp(f->name, st->thing) != 0) continue;
        char b[32];
        const char *cur = f->get(cfg, b, sizeof(b));
        if (strcmp(cur, st->new_value) != 0) {
            snprintf(refusal, size, "%s of %s is now '%s', not '%s' as step %lu left it",
                     f->name, name, cur, st->new_value, st->id);
            config_free(cfg);
            return -1;
        }
        int rc = f->set(cfg, st->old_value);
        if (rc == 0) {
            op_history_revert_begin(st->id);
            rc = config_save_account(cfg);
            op_history_revert_end();
        }
        if (rc != 0) snprintf(refusal, size, "the account could not be saved");
        config_free(cfg);
        return rc;
    }
    snprintf(refusal, size, "step %lu names the unknown field '%s'", st->id, st->thing);
    config_free(cfg);
    return -1;
}

/* The words of a failed step into *@p why (NULL @p why: none wanted): what
 * failed, the path and the errno text. */
static void cfg_error(char **why, const char *what, const char *path) {
    const int err = errno;   /* before free() */
    if (!why) return;
    free(*why);
    if (asprintf(why, "%.60s %.1000s: %.100s", what, path, strerror(err)) == -1) *why = NULL;
}

/* A reason without a path or errno into *@p why. */
static void cfg_why_text(char **why, const char *text) {
    if (!why) return;
    free(*why);
    *why = strdup(text);
}

const char *config_why(const char *why) { return why ? why : "out of memory"; }

/* Writes @p cfg as the whole new content of @p path, mode 0600 from the
 * start; the old file stays until the new one is written whole (EMAIL-343).
 * @return 0, or -1 with errno set. */
static int config_write_file(const char *path, const Config *cfg) {
    char tmp[1200];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    FILE *fp = fdopen(fd, "w");
    if (!fp) { int err = errno; close(fd); unlink(tmp); errno = err; return -1; }
    write_config_to_fp(fp, cfg);
    return fs_commit(&fp, tmp, path);
}

int config_save_account(const Config *cfg) {
    return config_save_account_why(cfg, NULL);
}

int config_save_account_why(const Config *cfg, char **why) {
    if (!cfg || !cfg->user || !cfg->user[0]) {
        cfg_why_text(why, "the account has no user name");
        return -1;
    }
    RAII_STRING char *accounts_dir = get_accounts_dir();
    if (!accounts_dir) {
        cfg_why_text(why, "cannot find the configuration directory");
        return -1;
    }
    Config *before = config_load_account(cfg->user);

    char account_dir[1024];
    snprintf(account_dir, sizeof(account_dir), "%s/%s", accounts_dir, cfg->user);

    if (fs_mkdir_p(account_dir, 0700) != 0) {
        cfg_error(why, "cannot create directory", account_dir);
        config_free(before);
        return -1;
    }

    char path[1088];
    snprintf(path, sizeof(path), "%s/config.ini", account_dir);

    if (config_write_file(path, cfg) != 0) {
        cfg_error(why, "cannot write", path);
        config_free(before);
        return -1;
    }

    record_account_diff(before, cfg);
    config_free(before);
    return 0;
}

int config_save_to_store(const Config *cfg) {
    return config_save_account(cfg);
}

int config_delete_account(const char *name) {
    return config_delete_account_why(name, NULL);
}

int config_delete_account_why(const char *name, char **why) {
    if (!name || !name[0]) {
        cfg_why_text(why, "no account name given");
        return -1;
    }
    RAII_STRING char *accounts_dir = get_accounts_dir();
    if (!accounts_dir) {
        cfg_why_text(why, "cannot find the configuration directory");
        return -1;
    }
    Config *before = config_load_account(name);

    char path[1024];
    snprintf(path, sizeof(path), "%s/%s/config.ini", accounts_dir, name);
    unlink(path);

    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/%s", accounts_dir, name);
    if (rmdir(dir) != 0 && errno != ENOENT) {
        cfg_error(why, "cannot remove directory", dir);
        config_free(before);
        return -1;
    }
    if (before) {
        /* Irreversible: the secrets are not in the history, so the account
         * cannot be put back by a revert. */
        char object[600], what[1100];
        snprintf(object, sizeof(object), "account %s", name);
        snprintf(what, sizeof(what), "%s", before->host ? before->host
                 : (before->gmail_mode ? "gmail" : "account"));
        OpRecord rec = { name, "account", object, "remove", what, "", "",
                         OPH_IRREVERSIBLE, 0 };
        op_history_record(&rec);
    }
    config_free(before);
    return 0;
}

AccountEntry *config_list_accounts(int *count_out) {
    load_settings_once(); /* migrate a legacy settings.ini */
    *count_out = 0;

    RAII_STRING char *accounts_dir = get_accounts_dir();
    if (!accounts_dir) return NULL;

    RAII_DIR DIR *d = opendir(accounts_dir);
    if (!d) return NULL;

    int cap = 8;
    AccountEntry *list = malloc((size_t)cap * sizeof(AccountEntry));
    if (!list) return NULL;
    int count = 0;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;

        char path[1024];
        snprintf(path, sizeof(path), "%s/%s/config.ini",
                 accounts_dir, ent->d_name);

        int needs_resave = 0, why = CFG_LOAD_OK;
        Config *cfg = load_config_from_path(path, &needs_resave, 0, &why);
        if (!cfg) continue;
        if (needs_resave && config_write_file(path, cfg) != 0) {
            /* the old form still loads: the account works, the rewrite waits */
            logger_error("config: cannot rewrite %s: %s", path, strerror(errno));
        }

        if (count >= cap) {
            cap *= 2;
            AccountEntry *tmp = realloc(list, (size_t)cap * sizeof(AccountEntry));
            if (!tmp) { config_free(cfg); break; }
            list = tmp;
        }
        list[count].name = strdup(ent->d_name);
        list[count].cfg  = cfg;
        count++;
    }

    if (count == 0) { free(list); return NULL; }

    /* Sort by domain first, then by username within domain */
    for (int i = 0; i < count - 1; i++) {
        for (int j = i + 1; j < count; j++) {
            const char *na = list[i].name ? list[i].name : "";
            const char *nb = list[j].name ? list[j].name : "";
            const char *at_a = strchr(na, '@');
            const char *at_b = strchr(nb, '@');
            const char *dom_a = at_a ? at_a + 1 : na;
            const char *dom_b = at_b ? at_b + 1 : nb;
            int dc = strcmp(dom_a, dom_b);
            int swap;
            if (dc != 0) {
                swap = dc > 0;
            } else {
                size_t ul_a = at_a ? (size_t)(at_a - na) : strlen(na);
                size_t ul_b = at_b ? (size_t)(at_b - nb) : strlen(nb);
                int uc = strncmp(na, nb, ul_a < ul_b ? ul_a : ul_b);
                swap = (uc != 0) ? (uc > 0) : (ul_a > ul_b);
            }
            if (swap) {
                AccountEntry tmp = list[i];
                list[i] = list[j];
                list[j] = tmp;
            }
        }
    }

    *count_out = count;
    return list;
}

void config_free_account_list(AccountEntry *list, int count) {
    if (!list) return;
    for (int i = 0; i < count; i++) {
        free(list[i].name);
        config_free(list[i].cfg);
    }
    free(list);
}

int config_migrate_credentials(void) {
    int count = 0;
    AccountEntry *list = config_list_accounts(&count);
    if (!list) return 0; /* no accounts — nothing to migrate */

    int errors = 0;
    for (int i = 0; i < count; i++) {
        if (list[i].cfg && config_save_account(list[i].cfg) != 0) {
            fprintf(stderr, "Warning: could not migrate account '%s'\n",
                    list[i].name ? list[i].name : "?");
            errors++;
        }
    }
    config_free_account_list(list, count);
    return errors ? -1 : 0;
}
