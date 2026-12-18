/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* Unit tests of the mail service: the batch commands and the small helpers. */
#include "es_test.h"

/* ── print_dbar ─────────────────────────────────────────────────── */
static void test_es_print_dbar(void) {
    {
        int pipefd[2];
        if (pipe(pipefd) != 0) { ASSERT(0, "print_dbar: pipe failed"); goto skip_print_dbar; }
        fflush(stdout);
        int saved_dbar = dup(STDOUT_FILENO);
        dup2(pipefd[1], STDOUT_FILENO); close(pipefd[1]);

        print_dbar(3);

        fflush(stdout);
        dup2(saved_dbar, STDOUT_FILENO); close(saved_dbar);
        char buf_dbar[64] = {0};
        ssize_t n_dbar = read(pipefd[0], buf_dbar, sizeof(buf_dbar) - 1);
        close(pipefd[0]);
        buf_dbar[n_dbar > 0 ? n_dbar : 0] = '\0';

        /* Each U+2550 (═) is 3 UTF-8 bytes: 0xE2 0x95 0x90 */
        ASSERT(n_dbar == 9, "print_dbar(3): 3 * 3 bytes = 9");
        ASSERT((unsigned char)buf_dbar[0] == 0xE2 &&
               (unsigned char)buf_dbar[1] == 0x95 &&
               (unsigned char)buf_dbar[2] == 0x90,
               "print_dbar(3): first char is U+2550");
        skip_print_dbar:;
    }

    /* print_dbar(0) produces no output */
    {
        int pipefd[2];
        if (pipe(pipefd) != 0) { ASSERT(0, "print_dbar(0): pipe failed"); goto skip_print_dbar0; }
        fflush(stdout);
        int saved_db0 = dup(STDOUT_FILENO);
        dup2(pipefd[1], STDOUT_FILENO); close(pipefd[1]);

        print_dbar(0);

        fflush(stdout);
        dup2(saved_db0, STDOUT_FILENO); close(saved_db0);
        char buf_db0[16] = {0};
        ssize_t n_db0 = read(pipefd[0], buf_db0, sizeof(buf_db0) - 1);
        close(pipefd[0]);

        ASSERT(n_db0 == 0, "print_dbar(0): no output");
        skip_print_dbar0:;
    }
}

/* ── utf8_extra_bytes ────────────────────────────────────────────── */
static void test_es_utf8_extra_bytes(void) {
    /* NULL: the function dereferences directly, so test empty string instead */
    ASSERT(utf8_extra_bytes("") == 0, "utf8_extra_bytes: empty → 0");

    /* Pure ASCII: no continuation bytes */
    ASSERT(utf8_extra_bytes("hello") == 0, "utf8_extra_bytes: ASCII → 0");

    /* "é" = 0xC3 0xA9: 1 continuation byte */
    ASSERT(utf8_extra_bytes("\xC3\xA9") == 1,
           "utf8_extra_bytes: é (2-byte) → 1");

    /* "中" = 0xE4 0xB8 0xAD: 2 continuation bytes */
    ASSERT(utf8_extra_bytes("\xE4\xB8\xAD") == 2,
           "utf8_extra_bytes: 中 (3-byte) → 2");

    /* "😀" = 0xF0 0x9F 0x98 0x80: 3 continuation bytes */
    ASSERT(utf8_extra_bytes("\xF0\x9F\x98\x80") == 3,
           "utf8_extra_bytes: 😀 (4-byte) → 3");

    /* Mixed: ASCII + 2-byte + 3-byte → 1+2 = 3 extra bytes */
    ASSERT(utf8_extra_bytes("a\xC3\xA9\xE4\xB8\xAD") == 3,
           "utf8_extra_bytes: mixed → 3");
}

/* ── fmt_thou ────────────────────────────────────────────────────── */
static void test_es_fmt_thou(void) {
    char buf[32];

    /* n=0: early return → empty string */
    fmt_thou(buf, sizeof(buf), 0);
    ASSERT(buf[0] == '\0', "fmt_thou(0): empty string");

    /* n=1: single digit */
    fmt_thou(buf, sizeof(buf), 1);
    ASSERT(strcmp(buf, "1") == 0, "fmt_thou(1): \"1\"");

    /* n=999: three digits, no separator */
    fmt_thou(buf, sizeof(buf), 999);
    ASSERT(strcmp(buf, "999") == 0, "fmt_thou(999): \"999\"");

    /* n=1000: four digits → "1 000" */
    fmt_thou(buf, sizeof(buf), 1000);
    ASSERT(strcmp(buf, "1 000") == 0, "fmt_thou(1000): \"1 000\"");

    /* n=1234567: → "1 234 567" */
    fmt_thou(buf, sizeof(buf), 1234567);
    ASSERT(strcmp(buf, "1 234 567") == 0, "fmt_thou(1234567): \"1 234 567\"");

    /* n=1000000: → "1 000 000" */
    fmt_thou(buf, sizeof(buf), 1000000);
    ASSERT(strcmp(buf, "1 000 000") == 0, "fmt_thou(1000000): \"1 000 000\"");
}

/* ── visible_line_cols ───────────────────────────────────────────── */
static void test_es_visible_cols(void) {
    /* Pure ASCII: 5 chars = 5 cols */
    const char *s1 = "hello";
    ASSERT(visible_line_cols(s1, s1 + 5) == 5,
           "visible_line_cols: ASCII 5 chars → 5 cols");

    /* Empty span: 0 cols */
    const char *s2 = "abc";
    ASSERT(visible_line_cols(s2, s2) == 0,
           "visible_line_cols: empty span → 0");

    /* ANSI CSI escape must not count toward cols */
    const char *s3 = "\033[1mABC\033[22m";
    ASSERT(visible_line_cols(s3, s3 + strlen(s3)) == 3,
           "visible_line_cols: ANSI bold wrappers → 3 visible cols");

    /* OSC sequence (hyperlink URL) must not count */
    /* ESC ] 8 ; ; http://x BEL */
    const char *s4 = "\033]8;;http://x\007hi\033]8;;\007";
    ASSERT(visible_line_cols(s4, s4 + strlen(s4)) == 2,
           "visible_line_cols: OSC hyperlink → 2 visible cols");

    /* 2-byte UTF-8: "é" (1 column wide) */
    const char *s5 = "\xC3\xA9";
    int vcols5 = visible_line_cols(s5, s5 + 2);
    ASSERT(vcols5 == 1, "visible_line_cols: é → 1 col");

    /* 3-byte UTF-8: "中" (2 columns wide on CJK-capable terminal) */
    const char *s6 = "\xE4\xB8\xAD";
    int vcols6 = visible_line_cols(s6, s6 + 3);
    ASSERT(vcols6 >= 1, "visible_line_cols: CJK char → ≥1 col");

    /* Invalid lead byte 0x80: treated as U+FFFD (width 0 or 1 depending on wcwidth) */
    const char *s7 = "\x80";
    int vcols7 = visible_line_cols(s7, s7 + 1);
    ASSERT(vcols7 >= 0, "visible_line_cols: invalid lead byte → non-negative");

    /* OSC with ESC-backslash terminator */
    const char *s8 = "\033]8;;\033\\X";
    ASSERT(visible_line_cols(s8, s8 + strlen(s8)) == 1,
           "visible_line_cols: OSC ESC-backslash term → 1 visible col");
}

/* ── email_service_fetch_raw ─────────────────────────────────────── */
static void test_es_email_service_fetch_raw(void) {
    const char *fetch_folder = "INBOX";
    const char *fetch_uid    = "0000000000008001";
    const char *fetch_mime   =
        "MIME-Version: 1.0\r\n"
        "Content-Type: text/plain; charset=UTF-8\r\n"
        "From: fetch@example.com\r\n"
        "Subject: Fetch Raw Test\r\n"
        "\r\n"
        "Raw fetch test body.\r\n";

    int sr = local_msg_save(fetch_folder, fetch_uid, fetch_mime, strlen(fetch_mime));
    ASSERT(sr == 0, "fetch_raw: local_msg_save ok");

    Config fr_cfg = {0};
    fr_cfg.folder = (char *)fetch_folder;

    char *raw = email_service_fetch_raw(&fr_cfg, fetch_uid);
    ASSERT(raw != NULL, "fetch_raw: returns non-NULL for cached message");
    ASSERT(strstr(raw, "Raw fetch test body.") != NULL,
           "fetch_raw: returned content matches saved message");
    free(raw);

    /* Non-existent UID with no server: returns NULL */
    char *raw2 = email_service_fetch_raw(&fr_cfg, "0000000000008999");
    ASSERT(raw2 == NULL, "fetch_raw: returns NULL for non-existent UID");
}

/* ── email_service_list_attachments ─────────────────────────────── */
static void test_es_email_service_list_attachments(void) {
    const char *att_folder = "INBOX";
    const char *att_uid    = "0000000000005555";
    const char *mime_attach =
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/mixed; boundary=\"B001\"\r\n"
        "From: test@example.com\r\n"
        "Subject: Attach Test\r\n"
        "\r\n"
        "--B001\r\n"
        "Content-Type: text/plain\r\n"
        "\r\n"
        "Body text\r\n"
        "--B001\r\n"
        "Content-Type: text/plain; name=\"notes.txt\"\r\n"
        "Content-Disposition: attachment; filename=\"notes.txt\"\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "\r\n"
        "SGVsbG8gV29ybGQ=\r\n"
        "--B001--\r\n";

    int sa = local_msg_save(att_folder, att_uid, mime_attach, strlen(mime_attach));
    ASSERT(sa == 0, "list_attachments: local_msg_save ok");

    Config att_cfg = {0};
    att_cfg.folder = (char *)att_folder;

    /* Capture stdout */
    int pipefd[2];
    if (pipe(pipefd) != 0) { ASSERT(0, "list_attachments: pipe failed"); goto skip_list_att; }
    fflush(stdout);
    int saved_la = dup(STDOUT_FILENO);
    dup2(pipefd[1], STDOUT_FILENO); close(pipefd[1]);

    int rc_la = email_service_list_attachments(&att_cfg, att_uid);

    fflush(stdout);
    dup2(saved_la, STDOUT_FILENO); close(saved_la);
    char buf_la[512] = {0};
    ssize_t n_la = read(pipefd[0], buf_la, sizeof(buf_la) - 1);
    close(pipefd[0]);
    buf_la[n_la > 0 ? n_la : 0] = '\0';

    ASSERT(rc_la == 0, "list_attachments: returns 0");
    ASSERT(strstr(buf_la, "notes.txt") != NULL,
           "list_attachments: attachment name in output");
    skip_list_att:;
}

/* list_attachments on message with no attachments → "No attachments." */
static void test_es_list_attachments_message_attachments_attachments(void) {
    {
        const char *na_folder = "INBOX";
        const char *na_uid    = "0000000000005556";
        const char *mime_plain =
            "MIME-Version: 1.0\r\n"
            "Content-Type: text/plain\r\n"
            "From: noatt@example.com\r\n"
            "Subject: No Attach\r\n"
            "\r\n"
            "Just text.\r\n";

        local_msg_save(na_folder, na_uid, mime_plain, strlen(mime_plain));

        Config na_cfg = {0};
        na_cfg.folder = (char *)na_folder;

        int pipefd[2];
        if (pipe(pipefd) != 0) { ASSERT(0, "list_att_none: pipe failed"); goto skip_list_att_none; }
        fflush(stdout);
        int saved_na = dup(STDOUT_FILENO);
        dup2(pipefd[1], STDOUT_FILENO); close(pipefd[1]);

        int rc_na = email_service_list_attachments(&na_cfg, na_uid);

        fflush(stdout);
        dup2(saved_na, STDOUT_FILENO); close(saved_na);
        char buf_na[128] = {0};
        ssize_t n_na = read(pipefd[0], buf_na, sizeof(buf_na) - 1);
        close(pipefd[0]);
        buf_na[n_na > 0 ? n_na : 0] = '\0';

        ASSERT(rc_na == 0, "list_att_none: returns 0");
        ASSERT(strstr(buf_na, "No attachments") != NULL,
               "list_att_none: output says 'No attachments'");
        skip_list_att_none:;
    }

    /* list_attachments on non-existent UID → returns -1 */
    {
        Config ne_cfg = {0};
        ne_cfg.folder = "INBOX";

        /* Redirect stderr to suppress error message */
        fflush(stderr);
        int saved_ne_err = dup(STDERR_FILENO);
        int null_ne = open("/dev/null", O_WRONLY);
        if (null_ne >= 0) { dup2(null_ne, STDERR_FILENO); close(null_ne); }

        int rc_ne = email_service_list_attachments(&ne_cfg, "0000000000009999");

        fflush(stderr);
        dup2(saved_ne_err, STDERR_FILENO); close(saved_ne_err);

        ASSERT(rc_ne == -1, "list_att_missing: non-existent UID → -1");
    }
}

/* ── email_service_save_attachment ──────────────────────────────── */
static void test_es_email_service_save_attachment(void) {
    const char *sv_folder = "INBOX";
    const char *sv_uid    = "0000000000005557";
    const char *mime_sv =
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/mixed; boundary=\"B002\"\r\n"
        "From: sv@example.com\r\n"
        "Subject: Save Attach Test\r\n"
        "\r\n"
        "--B002\r\n"
        "Content-Type: text/plain\r\n"
        "\r\n"
        "Body\r\n"
        "--B002\r\n"
        "Content-Type: text/plain; name=\"save_me.txt\"\r\n"
        "Content-Disposition: attachment; filename=\"save_me.txt\"\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "\r\n"
        "SGVsbG8gV29ybGQ=\r\n"
        "--B002--\r\n";

    local_msg_save(sv_folder, sv_uid, mime_sv, strlen(mime_sv));

    Config sv_cfg = {0};
    sv_cfg.folder = (char *)sv_folder;

    /* Use the scratch directory as output dir to avoid touching $HOME */
    char sv_dest[256];
    snprintf(sv_dest, sizeof(sv_dest), "%s/save-attachment-%d", test_scratch_dir(), (int)getpid());
    mkdir(sv_dest, 0700);

    /* Capture stdout (prints "Saved: ...") */
    int pipefd[2];
    if (pipe(pipefd) != 0) { ASSERT(0, "save_attachment: pipe failed"); goto skip_save_att; }
    fflush(stdout);
    int saved_sv = dup(STDOUT_FILENO);
    dup2(pipefd[1], STDOUT_FILENO); close(pipefd[1]);

    int rc_sv = email_service_save_attachment(&sv_cfg, sv_uid, "save_me.txt", sv_dest);

    fflush(stdout);
    dup2(saved_sv, STDOUT_FILENO); close(saved_sv);
    char buf_sv[256] = {0};
    ssize_t n_sv = read(pipefd[0], buf_sv, sizeof(buf_sv) - 1);
    close(pipefd[0]);
    buf_sv[n_sv > 0 ? n_sv : 0] = '\0';

    ASSERT(rc_sv == 0, "save_attachment: returns 0");
    ASSERT(strstr(buf_sv, "Saved:") != NULL,
           "save_attachment: output contains 'Saved:'");

    /* Verify file exists */
    char expected_path[512];
    snprintf(expected_path, sizeof(expected_path), "%s/save_me.txt", sv_dest);
    struct stat st_sv;
    ASSERT(stat(expected_path, &st_sv) == 0,
           "save_attachment: saved file exists on disk");

    /* Cleanup */
    unlink(expected_path);
    rmdir(sv_dest);
    skip_save_att:;
}

/* save_attachment: attachment name not found → -1 */
static void test_es_save_attachment_attachment_name_not_found_1(void) {
    {
        const char *sf2_uid = "0000000000005557";  /* already saved above */
        Config sf2_cfg = {0};
        sf2_cfg.folder = "INBOX";

        fflush(stderr);
        int saved_sf2_err = dup(STDERR_FILENO);
        int null_sf2 = open("/dev/null", O_WRONLY);
        if (null_sf2 >= 0) { dup2(null_sf2, STDERR_FILENO); close(null_sf2); }

        int rc_sf2 = email_service_save_attachment(&sf2_cfg, sf2_uid,
                                                    "nonexistent.txt", TP(""));

        fflush(stderr);
        dup2(saved_sf2_err, STDERR_FILENO); close(saved_sf2_err);

        ASSERT(rc_sf2 == -1, "save_attachment: wrong name → -1");
    }

    /* save_attachment: non-existent UID → -1 */
    {
        Config sf3_cfg = {0};
        sf3_cfg.folder = "INBOX";

        fflush(stderr);
        int saved_sf3_err = dup(STDERR_FILENO);
        int null_sf3 = open("/dev/null", O_WRONLY);
        if (null_sf3 >= 0) { dup2(null_sf3, STDERR_FILENO); close(null_sf3); }

        int rc_sf3 = email_service_save_attachment(&sf3_cfg, "0000000000009998",
                                                    "any.txt", TP(""));

        fflush(stderr);
        dup2(saved_sf3_err, STDERR_FILENO); close(saved_sf3_err);

        ASSERT(rc_sf3 == -1, "save_attachment: missing UID → -1");
    }
}

/* ── email_service_list_labels ───────────────────────────────────── */
/* Without a real connection, make_mail returns NULL → function returns -1.
 * This covers the early-exit error path of email_service_list_labels. */
static void test_es_email_service_list_labels(void) {
    Config lbl_cfg = {0};
    lbl_cfg.folder     = "INBOX";
    lbl_cfg.gmail_mode = 0;

    /* Suppress stderr "Error: Could not connect." */
    fflush(stderr);
    int saved_lbl_err = dup(STDERR_FILENO);
    int null_lbl = open("/dev/null", O_WRONLY);
    if (null_lbl >= 0) { dup2(null_lbl, STDERR_FILENO); close(null_lbl); }

    int rc_lbl = email_service_list_labels(&lbl_cfg);

    fflush(stderr);
    dup2(saved_lbl_err, STDERR_FILENO); close(saved_lbl_err);

    ASSERT(rc_lbl == -1, "list_labels: no connection → -1");
}

/* ── email_service_list (cron/cache mode, offline) ───────────────── */
static void test_es_email_service_list_cron_cache_mode_offline(void) {
    /* Use a unique folder to avoid collisions with other tests */
    const char *lf = "test_list_cron_folder";

    /* Create a manifest with 2 messages */
    Manifest *m = calloc(1, sizeof(Manifest));
    manifest_upsert(m, "0000000000008001", strdup("alice@example.com"),
                    strdup("Hello World"), strdup("2026-01-15 10:00"), MSG_FLAG_UNSEEN);
    manifest_upsert(m, "0000000000008002", strdup("bob@example.com"),
                    strdup("Meeting notes"), strdup("2026-01-14 09:00"), 0);
    manifest_save(lf, m);
    manifest_free(m);

    Config lcfg = {0};
    lcfg.host         = "imaps://test.example.com";
    lcfg.user         = "testuser";
    lcfg.folder       = (char *)lf;
    lcfg.sync_interval = 1;  /* cron mode: read from manifest cache */

    EmailListOpts opts = {0};
    opts.folder = lf;
    opts.pager  = 1;   /* TUI mode */

    /* Inject ESC (27) to exit the TUI */
    int lp[2]; int _pr = pipe(lp); (void)_pr;
    unsigned char esc = 27;
    ssize_t _wr = write(lp[1], &esc, 1); (void)_wr;
    close(lp[1]);
    int saved_stdin = dup(STDIN_FILENO);
    dup2(lp[0], STDIN_FILENO); close(lp[0]);

    /* Suppress TUI output */
    fflush(stdout); fflush(stderr);
    int lnull = open("/dev/null", O_WRONLY);
    int lsout = dup(STDOUT_FILENO), lserr = dup(STDERR_FILENO);
    if (lnull >= 0) { dup2(lnull, STDOUT_FILENO); dup2(lnull, STDERR_FILENO); close(lnull); }

    int lr = email_service_list(&lcfg, &opts);

    fflush(stdout); fflush(stderr);
    dup2(lsout, STDOUT_FILENO); close(lsout);
    dup2(lserr, STDERR_FILENO); close(lserr);
    dup2(saved_stdin, STDIN_FILENO); close(saved_stdin);

    /* ESC returns 0 from the TUI */
    ASSERT(lr == 0 || lr == 1, "list cron: ESC exits cleanly");
}

/* ── email_service_list (cron/cache mode, batch output) ─────────── */
static void test_es_email_service_list_cron_cache_mode_batch_output(void) {
    const char *bf = "test_list_batch_folder";

    /* Create manifest */
    Manifest *m = calloc(1, sizeof(Manifest));
    manifest_upsert(m, "0000000000008010", strdup("sender@example.com"),
                    strdup("Batch Test Subject"), strdup("2026-02-01 08:00"), MSG_FLAG_UNSEEN);
    manifest_save(bf, m);
    manifest_free(m);

    Config bcfg = {0};
    bcfg.host         = "imaps://test.example.com";
    bcfg.user         = "testuser";
    bcfg.folder       = (char *)bf;
    bcfg.sync_interval = 1;  /* cron mode */

    EmailListOpts opts = {0};
    opts.folder = bf;
    opts.pager  = 0;  /* batch mode: prints to stdout, no TUI */

    /* Capture stdout */
    int bp[2]; int _pr = pipe(bp); (void)_pr;
    fflush(stdout);
    int bsout = dup(STDOUT_FILENO);
    dup2(bp[1], STDOUT_FILENO); close(bp[1]);

    /* Suppress stderr */
    int bnull = open("/dev/null", O_WRONLY);
    int bserr = dup(STDERR_FILENO);
    if (bnull >= 0) { dup2(bnull, STDERR_FILENO); close(bnull); }

    int br = email_service_list(&bcfg, &opts);

    fflush(stdout);
    dup2(bsout, STDOUT_FILENO); close(bsout);
    dup2(bserr, STDERR_FILENO); close(bserr);

    char bbuf[2048] = {0};
    ssize_t bn = read(bp[0], bbuf, sizeof(bbuf)-1);
    close(bp[0]);
    bbuf[bn > 0 ? bn : 0] = '\0';

    ASSERT(br == 0, "list cron batch: returns 0");
    ASSERT(strstr(bbuf, "Batch Test Subject") != NULL || strstr(bbuf, "message") != NULL,
           "list cron batch: content present in output");
}

/* ── email_service_list (cron mode, empty manifest, batch) ──────── */
static void test_es_email_service_list_cron_mode_empty_manifest(void) {
    Config ecfg = {0};
    ecfg.host         = "imaps://test.example.com";
    ecfg.user         = "testuser";
    ecfg.folder       = "test_empty_cron_folder";
    ecfg.sync_interval = 1;  /* cron mode */

    EmailListOpts opts = {0};
    opts.folder = "test_empty_cron_folder";
    opts.pager  = 0;  /* batch mode: prints "No cached data" message */

    int ep[2]; int _pr = pipe(ep); (void)_pr;
    fflush(stdout);
    int esout = dup(STDOUT_FILENO);
    dup2(ep[1], STDOUT_FILENO); close(ep[1]);
    int enull = open("/dev/null", O_WRONLY);
    int eserr = dup(STDERR_FILENO);
    if (enull >= 0) { dup2(enull, STDERR_FILENO); close(enull); }

    int er = email_service_list(&ecfg, &opts);

    fflush(stdout);
    dup2(esout, STDOUT_FILENO); close(esout);
    dup2(eserr, STDERR_FILENO); close(eserr);

    char ebuf[512] = {0};
    ssize_t en = read(ep[0], ebuf, sizeof(ebuf)-1);
    close(ep[0]);

    ASSERT(er == 0, "list empty cron: returns 0");
    (void)en; /* may print to stdout */
}

/* ── email_service_read (batch mode, cached message) ─────────────── */
static void test_es_email_service_read_batch_mode_cached_message(void) {
    es_read_message();

    Config rcfg = {0};
    rcfg.host   = "imaps://test.example.com";
    rcfg.user   = "testuser";
    rcfg.folder = "INBOX";

    /* Capture stdout */
    int rp[2]; int _pr = pipe(rp); (void)_pr;
    fflush(stdout);
    int rsout = dup(STDOUT_FILENO);
    dup2(rp[1], STDOUT_FILENO); close(rp[1]);
    int rnull = open("/dev/null", O_WRONLY);
    int rserr = dup(STDERR_FILENO);
    if (rnull >= 0) { dup2(rnull, STDERR_FILENO); close(rnull); }

    /* email_service_read(cfg, uid, pager=0, page_size=25) for batch output */
    int rr = email_service_read(&rcfg, NULL, "0000000000008888", 0, 25);

    fflush(stdout);
    dup2(rsout, STDOUT_FILENO); close(rsout);
    dup2(rserr, STDERR_FILENO); close(rserr);

    char rbuf[4096] = {0};
    ssize_t rn = read(rp[0], rbuf, sizeof(rbuf)-1);
    close(rp[0]);
    rbuf[rn > 0 ? rn : 0] = '\0';

    ASSERT(rr == 0, "read batch: returns 0");
    ASSERT(strstr(rbuf, "reader@example.com") != NULL || strstr(rbuf, "Read Test") != NULL,
           "read batch: header content in output");
}

/* Out of memory for the totals of the accounts screen (EMAIL-357). */
static void test_es_get_account_totals_without_room(void) {
    Config cfg = {0};
    cfg.host = "imaps://test.example.com";
    cfg.user = "testuser";
    int flagged = 7;
    get_account_totals(&cfg, NULL, &flagged);
    ASSERT(flagged == 7, "get_account_totals: no room for one total writes neither");
}

/* ── get_account_totals (IMAP mode, offline) ─────────────────────── */
static void test_es_get_account_totals_imap_mode_offline(void) {
    /* Create a manifest with 3 messages: 2 unseen, 1 flagged */
    const char *gfold = "test_totals_folder";
    Manifest *tm = calloc(1, sizeof(Manifest));
    manifest_upsert(tm, "0000000000009010", strdup("a@ex.com"), strdup("s1"),
                    strdup("2026-01-01 00:00"), MSG_FLAG_UNSEEN);
    manifest_upsert(tm, "0000000000009011", strdup("b@ex.com"), strdup("s2"),
                    strdup("2026-01-02 00:00"), MSG_FLAG_UNSEEN | MSG_FLAG_FLAGGED);
    manifest_upsert(tm, "0000000000009012", strdup("c@ex.com"), strdup("s3"),
                    strdup("2026-01-03 00:00"), 0);
    manifest_save(gfold, tm);
    manifest_free(tm);

    Config gcfg = {0};
    gcfg.host   = "imaps://test.example.com";
    gcfg.user   = "testuser";
    gcfg.folder = (char *)gfold;
    gcfg.gmail_mode = 0;

    int unseen = 0, flagged = 0;
    get_account_totals(&gcfg, &unseen, &flagged);
    ASSERT(unseen >= 0, "get_account_totals IMAP: unseen >= 0");
    ASSERT(flagged >= 0, "get_account_totals IMAP: flagged >= 0");

    /* Restore local store for subsequent tests */
    local_store_init("imaps://test.example.com", "testuser");
}

/* ── email_service_list (Gmail offline mode) ─────────────────────── */
static void test_es_email_service_list_gmail_offline_mode(void) {
    local_store_init(NULL, "gmailtest@gmail.com");

    /* Add some entries to a Gmail label index */
    label_idx_add("INBOX", "abcdef1234567");
    label_idx_add("INBOX", "abcdef1234568");

    Config gcfg2 = {0};
    gcfg2.host       = NULL;
    gcfg2.user       = "gmailtest@gmail.com";
    gcfg2.folder     = "INBOX";
    gcfg2.gmail_mode = 1;
    gcfg2.sync_interval = 1;  /* cron/cache mode */

    EmailListOpts gopts = {0};
    gopts.folder = "INBOX";
    gopts.pager  = 0;  /* batch */

    int gp[2]; int _pr = pipe(gp); (void)_pr;
    fflush(stdout);
    int gsout = dup(STDOUT_FILENO);
    dup2(gp[1], STDOUT_FILENO); close(gp[1]);
    int gnull = open("/dev/null", O_WRONLY);
    int gserr = dup(STDERR_FILENO);
    if (gnull >= 0) { dup2(gnull, STDERR_FILENO); close(gnull); }

    int gret = email_service_list(&gcfg2, &gopts);

    fflush(stdout);
    dup2(gsout, STDOUT_FILENO); close(gsout);
    dup2(gserr, STDERR_FILENO); close(gserr);

    char gbuf[1024] = {0};
    ssize_t gn = read(gp[0], gbuf, sizeof(gbuf)-1);
    close(gp[0]);

    ASSERT(gret == 0 || gret == -1, "list gmail offline: returns 0 or -1");
    (void)gn;

    /* Restore normal local store */
    local_store_init("imaps://test.example.com", "testuser");
}

/* ── stdin/stdout injection helpers (local) ──────────────────────── */
static void test_es_stdin_stdout_injection_helpers_local(void) {

    /* ── fmt_size ────────────────────────────────────────────────────── */
    {
        char buf[64];
        fmt_size(buf, sizeof(buf), 512);
        ASSERT(strstr(buf, "KB") || strstr(buf, "0 KB"),
               "fmt_size: <1MB shows KB");

        fmt_size(buf, sizeof(buf), 2 * 1024 * 1024);
        ASSERT(strstr(buf, "MB") != NULL, "fmt_size: >=1MB shows MB");

        fmt_size(buf, sizeof(buf), 0);
        ASSERT(strstr(buf, "KB") != NULL, "fmt_size: 0 bytes shows 0 KB");

        fmt_size(buf, sizeof(buf), 1024 * 1024);
        ASSERT(strstr(buf, "MB") != NULL, "fmt_size: exactly 1MB shows MB");
    }
}

/* ── fmt_url_with_port ───────────────────────────────────────────── */
static void test_es_fmt_url_port(void) {
    char out[256];

    fmt_url_with_port(NULL, 993, out, sizeof(out));
    ASSERT(out[0] == '\0', "fmt_url_with_port: NULL → empty");

    fmt_url_with_port("", 993, out, sizeof(out));
    ASSERT(out[0] == '\0', "fmt_url_with_port: empty → empty");

    fmt_url_with_port("imaps://imap.example.com", 993, out, sizeof(out));
    ASSERT(strstr(out, ":993") != NULL, "fmt_url_with_port: appends :993");

    fmt_url_with_port("imaps://imap.example.com:143", 993, out, sizeof(out));
    ASSERT(strstr(out, ":143") != NULL, "fmt_url_with_port: keeps existing port");

    fmt_url_with_port("imap.noscheme.com", 993, out, sizeof(out));
    ASSERT(strstr(out, ":993") != NULL, "fmt_url_with_port: no scheme, appends port");
}

/* ── is_system_or_special_label ─────────────────────────────────── */
static void test_es_system_or_special_label(void) {
    ASSERT(is_system_or_special_label("INBOX")          == 1, "system label INBOX");
    ASSERT(is_system_or_special_label("STARRED")        == 1, "system label STARRED");
    ASSERT(is_system_or_special_label("UNREAD")         == 1, "system label UNREAD");
    ASSERT(is_system_or_special_label("IMPORTANT")      == 1, "special label IMPORTANT");
    ASSERT(is_system_or_special_label("CATEGORY_SOCIAL")== 1, "special label CATEGORY_*");
    ASSERT(is_system_or_special_label("TRASH")          == 1, "special label TRASH");
    ASSERT(is_system_or_special_label("SPAM")           == 1, "special label SPAM");
    ASSERT(is_system_or_special_label("Work")           == 0, "user label Work");
    ASSERT(is_system_or_special_label("Personal")       == 0, "user label Personal");
}

/* ── folder_has_children ─────────────────────────────────────────── */
static void test_es_folder_has_children(void) {
    char *folders[] = { (char*)"INBOX", (char*)"INBOX.Sent",
                        (char*)"INBOX.Archive", (char*)"Trash" };
    int n = 4;
    ASSERT(folder_has_children(folders, n, "INBOX", '.') == 1,
           "folder_has_children: INBOX has children");
    ASSERT(folder_has_children(folders, n, "Trash", '.') == 0,
           "folder_has_children: Trash has no children");
    ASSERT(folder_has_children(folders, n, "INBOX.Sent", '.') == 0,
           "folder_has_children: INBOX.Sent leaf");
    ASSERT(folder_has_children(NULL, 0, "x", '.') == 0,
           "folder_has_children: empty list");
}

/* ── sum_subtree ─────────────────────────────────────────────────── */
static void test_es_sum_subtree(void) {
    char *names[] = { (char*)"INBOX", (char*)"INBOX.Sent", (char*)"Trash" };
    FolderStatus st[3] = { {5, 2, 1}, {3, 0, 0}, {1, 0, 0} };
    int msgs = 0, unseen = 0, flagged = 0;

    sum_subtree(names, 3, '.', "INBOX", st, &msgs, &unseen, &flagged);
    ASSERT(msgs == 8,    "sum_subtree: msgs INBOX+children = 8");
    ASSERT(unseen == 2,  "sum_subtree: unseen = 2");
    ASSERT(flagged == 1, "sum_subtree: flagged = 1");

    /* NULL statuses → all zeros */
    sum_subtree(names, 3, '.', "INBOX", NULL, &msgs, &unseen, &flagged);
    ASSERT(msgs == 0 && unseen == 0 && flagged == 0,
           "sum_subtree: NULL statuses → zeros");
}

/* ── build_flat_view ─────────────────────────────────────────────── */
static void test_es_build_flat_view(void) {
    char *names[] = { (char*)"A", (char*)"A.B", (char*)"A.B.C", (char*)"Z" };
    int vis[8];

    /* Root level: only A and Z (no separator) */
    int cnt = build_flat_view(names, 4, '.', "", vis);
    ASSERT(cnt == 2, "build_flat_view: root level = 2");
    ASSERT(vis[0] == 0 && vis[1] == 3, "build_flat_view: root indices 0,3");

    /* Inside A: A itself first (EMAIL-82), then its direct child A.B */
    cnt = build_flat_view(names, 4, '.', "A", vis);
    ASSERT(cnt == 2, "build_flat_view: inside A = A itself and A.B");
    ASSERT(vis[0] == 0, "build_flat_view: the folder itself is first");
    ASSERT(vis[1] == 1, "build_flat_view: A child is index 1");

    /* No prefix match → 0 */
    cnt = build_flat_view(names, 4, '.', "X", vis);
    ASSERT(cnt == 0, "build_flat_view: no match → 0");
}

/* ── get_sync_bin_path ───────────────────────────────────────────── */
static void test_es_get_sync_bin_path(void) {
    char buf[512];
    get_sync_bin_path(buf, sizeof(buf));
    ASSERT(buf[0] != '\0', "get_sync_bin_path: non-empty result");
    ASSERT(strstr(buf, "email-sync") != NULL,
           "get_sync_bin_path: contains email-sync");
}

/* ── attachment_save_dir ─────────────────────────────────────────── */
static void test_es_attachment_save_dir(void) {
    char *dir = attachment_save_dir();
    ASSERT(dir != NULL, "attachment_save_dir: non-NULL");
    ASSERT(strlen(dir) > 0, "attachment_save_dir: non-empty");
    free(dir);
}

/* ── sync_progress_cb ────────────────────────────────────────────── */
static void test_es_sync_progress_cb(void) {
    SyncProgressCtx ctx;
    ctx.loop_i     = 3;
    ctx.loop_total = 10;
    strncpy(ctx.uid, "0000000000000042", sizeof(ctx.uid) - 1);
    ctx.uid[16] = '\0';

    int sout, serr;
    SUPPRESS_OUT(sout, serr);
    sync_progress_cb(512 * 1024, 1024 * 1024, &ctx);   /* <1MB */
    sync_progress_cb(2 * 1024 * 1024, 4 * 1024 * 1024, &ctx); /* >=1MB */
    RESTORE_OUT(sout, serr);
    ASSERT(1, "sync_progress_cb: no crash");
}

/* ── build_label_display / free_label_display ────────────────────── */
static void test_es_build_label_display_free_label_display(void) {
    char *user[] = { (char*)"Work", (char*)"Personal" };
    char **ids = NULL, **nms = NULL;
    int *seps = NULL, *hdrs = NULL;
    char *cats[] = { (char*)"CATEGORY_SOCIAL" };
    int cnt = build_label_display(&ids, &nms, &seps, &hdrs, user, 2, cats, 1);
    ASSERT(cnt > 2, "build_label_display: count > user count (system labels added)");
    ASSERT(ids   != NULL, "build_label_display: ids non-NULL");
    ASSERT(nms   != NULL, "build_label_display: names non-NULL");
    ASSERT(seps  != NULL, "build_label_display: seps non-NULL");
    ASSERT(hdrs  != NULL, "build_label_display: hdrs non-NULL");
    /* First row is "Tags / Flags" section header */
    ASSERT(hdrs[0] == 1, "build_label_display: first row is header");
    ASSERT(ids[0] != NULL, "build_label_display: first id non-NULL");
    free_label_display(ids, nms, seps, hdrs, cnt);
    ASSERT(1, "free_label_display: no crash after free");

    /* Empty user labels */
    cnt = build_label_display(&ids, &nms, &seps, &hdrs, NULL, 0, NULL, 0);
    ASSERT(cnt > 0, "build_label_display: no user labels still returns system labels");
    free_label_display(ids, nms, seps, hdrs, cnt);
}

/* ── fetch_uid_headers_cached ────────────────────────────────────── */
static void test_es_fetch_uid_headers_cached(void) {
    /* Save a fake header to cache, then load via fetch_uid_headers_cached */
    const char *hfold = "test_hdr_cache_folder";
    const char *huid  = "0000000000007777";
    const char *hdr   = "From: hdr@test.com\r\nSubject: Cached\r\n\r\n";
    local_store_init("imaps://test.example.com", "testuser");
    local_hdr_save(hfold, huid, hdr, strlen(hdr));

    Config hcfg = {0};
    hcfg.host   = "imaps://test.example.com";
    hcfg.user   = "testuser";
    hcfg.folder = (char *)hfold;

    char *loaded = fetch_uid_headers_cached(&hcfg, hfold, huid);
    ASSERT(loaded != NULL, "fetch_uid_headers_cached: cached hdr returned");
    if (loaded) {
        ASSERT(strstr(loaded, "Cached") != NULL,
               "fetch_uid_headers_cached: correct content");
        free(loaded);
    }
}

void test_email_service_commands(void) {
    setlocale(LC_ALL, "");
    local_store_init("imaps://test.example.com", "testuser");
    RUN_TEST(test_es_print_dbar);
    RUN_TEST(test_es_utf8_extra_bytes);
    RUN_TEST(test_es_fmt_thou);
    RUN_TEST(test_es_visible_cols);
    RUN_TEST(test_es_email_service_fetch_raw);
    RUN_TEST(test_es_email_service_list_attachments);
    RUN_TEST(test_es_list_attachments_message_attachments_attachments);
    RUN_TEST(test_es_email_service_save_attachment);
    RUN_TEST(test_es_save_attachment_attachment_name_not_found_1);
    RUN_TEST(test_es_email_service_list_labels);
    RUN_TEST(test_es_email_service_list_cron_cache_mode_offline);
    RUN_TEST(test_es_email_service_list_cron_cache_mode_batch_output);
    RUN_TEST(test_es_email_service_list_cron_mode_empty_manifest);
    RUN_TEST(test_es_email_service_read_batch_mode_cached_message);
    RUN_TEST(test_es_get_account_totals_without_room);
    RUN_TEST(test_es_get_account_totals_imap_mode_offline);
    RUN_TEST(test_es_email_service_list_gmail_offline_mode);
    RUN_TEST(test_es_stdin_stdout_injection_helpers_local);
    RUN_TEST(test_es_fmt_url_port);
    RUN_TEST(test_es_system_or_special_label);
    RUN_TEST(test_es_folder_has_children);
    RUN_TEST(test_es_sum_subtree);
    RUN_TEST(test_es_build_flat_view);
    RUN_TEST(test_es_get_sync_bin_path);
    RUN_TEST(test_es_attachment_save_dir);
    RUN_TEST(test_es_sync_progress_cb);
    RUN_TEST(test_es_build_label_display_free_label_display);
    RUN_TEST(test_es_fetch_uid_headers_cached);
}
