/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* Unit tests of the mail service: the processes it starts and the sync lock. */
#include "es_test.h"

/* No child of this process is left: every background child has exited and
 * been reaped (by the test or by bg_sync_sigchld). */
int no_child_left(void *arg) {
    (void)arg;
    int st;
    pid_t r = waitpid(-1, &st, WNOHANG);
    return r < 0 && errno == ECHILD;
}

int bg_sync_ended(void *arg) {
    (void)arg;
    return bg_sync_done != 0;
}

/* The list of @p cfg drawn once and left with Esc; its screen output. */
char *fk_draw_list(const Config *cfg, const EmailListOpts *opts) {
    const char *path = TP("sync-done-screen");
    int in[2];
    if (pipe(in) != 0 || write(in[1], "\033", 1) != 1) return NULL;
    close(in[1]);
    int saved_in = dup(STDIN_FILENO);
    dup2(in[0], STDIN_FILENO);
    close(in[0]);
    fflush(stdout);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    int saved_out = dup(STDOUT_FILENO);
    dup2(fd, STDOUT_FILENO);
    close(fd);
    EmailListOpts o = *opts;
    (void)email_service_list(cfg, &o);
    fflush(stdout);
    dup2(saved_out, STDOUT_FILENO);
    close(saved_out);
    dup2(saved_in, STDIN_FILENO);
    close(saved_in);
    static char screen[65536];
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(screen, 1, sizeof(screen) - 1, f) : 0;
    if (f) fclose(f);
    screen[n] = '\0';
    return screen;
}

/* The background sync, the pushes and crontab through the port. */
void test_process_port_use(void) {
    local_store_init("imaps://test.example.com", "testuser");
    const char *folder = "sd";
    Manifest *m = calloc(1, sizeof(Manifest));
    manifest_upsert(m, "0000000000008101", strdup("alice@example.com"),
                    strdup("Hello"), strdup("2026-01-15 10:00"), 0);
    manifest_save(folder, m);
    manifest_free(m);
    Config cfg = {0};
    cfg.host = "imaps://test.example.com";
    cfg.user = "testuser";
    cfg.folder = (char *)folder;
    cfg.sync_interval = 1;
    EmailListOpts opts = { .folder = folder, .pager = 1, .proc = &fk_port };   /* the fake, passed */

    /* the sync is started, runs, and is done: the list says so */
    fk_begin();
    bg_sync_done = 0;
    ASSERT(sync_start_background(&fk_port, NULL, 0) == 1 && fk.programs == 1,
           "background sync: one program is started");
    ASSERT(strstr(fk.program, "email-sync") != NULL, "background sync: it is email-sync");
    char *screen = fk_draw_list(&cfg, &opts);
    ASSERT(screen && strstr(screen, "syncing") && !strstr(screen, "New mail"),
           "background sync: the list says it runs");
    fk.done();
    screen = fk_draw_list(&cfg, &opts);
    ASSERT(screen && strstr(screen, "New mail") && !strstr(screen, "syncing"), "background sync: the list says it is done");
    bg_sync_done = 0;

    /* a process that cannot be made is reported with its cause */
    fk.fail = 1;
    char err[256] = "";
    ASSERT(sync_start_background(&fk_port, err, sizeof(err)) == -1 && strstr(err, "email-sync")
           && strstr(err, strerror(EAGAIN)), "background sync: a failed start says why");
    ASSERT(!bg_sync_running, "background sync: a failed start is not running");
    const PushRequest seen = { &cfg, "0000000000001111", "\\Seen", 1 };
    const PushRequest junk = { &cfg, "0000000000001111", NULL, 1 }, notjunk = { &cfg, "0000000000001111", NULL, 0 };
    ASSERT(push_background(&fk_port, &seen, err, sizeof(err)) == -1
           && strstr(err, "\\Seen") && strstr(err, strerror(EAGAIN)),
           "push_background: a failed flag start says why");
    ASSERT(push_background(&fk_port, &junk, err, sizeof(err)) == -1
           && strstr(err, "junk") && strstr(err, strerror(EAGAIN)),
           "push_background: a failed junk start says why");
    fk.fail = 0;
    ASSERT(push_background(&fk_port, &seen, err, sizeof(err)) == 0
           && push_background(&fk_port, &notjunk, err, sizeof(err)) == 0
           && fk.works == 2, "flag and junk push: one background request each");

    /* crontab: a table that cannot be read is never written over */
    Config cron_cfg = {0};
    cron_cfg.sync_interval = 30;
    fk.read_status = 1;
    fk.read_err = "crontabs/tester: Permission denied\n";
    int out, errfd;
    fflush(stdout); fflush(stderr);
    const char *msg_path = TP("cron-error");
    errfd = dup(STDERR_FILENO);
    out = open(msg_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    dup2(out, STDERR_FILENO);
    close(out);
    int setup = email_service_cron_setup(&cron_cfg, &fk_port);
    int removed = email_service_cron_remove(&fk_port);
    int status = email_service_cron_status(&fk_port);
    fflush(stderr);
    dup2(errfd, STDERR_FILENO);
    close(errfd);
    ASSERT(setup == -1 && removed == -1 && status == -1 && fk.writes == 0,
           "cron: an unreadable crontab fails and nothing is written");
    char said[2048] = "";
    FILE *f = fopen(msg_path, "r");
    if (f) { size_t n = fread(said, 1, sizeof(said) - 1, f); said[n] = '\0'; fclose(f); }
    ASSERT(strstr(said, "exit 1") && strstr(said, "Permission denied"),
           "cron: the message holds what crontab said");

    /* a table past 64 KiB is written back whole */
    size_t big = 100000;
    char *table = malloc(big + 1);
    memset(table, '#', big);
    for (size_t i = 79; i < big; i += 80) table[i] = '\n';
    table[big] = '\0';
    fk.read_status = 0;
    fk.read_out = table;
    ASSERT(email_service_cron_setup(&cron_cfg, &fk_port) == 0 && fk.written
           && strncmp(fk.written, table, big) == 0 && strstr(fk.written + big, "email-sync"),
           "cron: a long crontab is kept whole");
    free(table);
    fk_end();
}

/* The lock is held for the whole run, not dropped after each account. */
void test_sync_lock_span(void) {
    /* the suites after this one keep the home they had */
    static const char *const vars[] = { "HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME" };
    char *saved[4];
    for (int i = 0; i < 4; i++) {
        const char *v = getenv(vars[i]);
        saved[i] = v ? strdup(v) : NULL;
    }
    test_set_home(TP("sync-lock-span"));
    local_store_init("imaps://127.0.0.1:1", "span@example.org");
    Config cfg = {0};
    cfg.host = "imaps://127.0.0.1:1";
    cfg.user = "span@example.org";
    cfg.pass = "x";
    cfg.folder = "INBOX";
    char path[2048];
    snprintf(path, sizeof(path), "%s/email-cli/sync.pid", platform_cache_dir());
    ASSERT(sync_lock_take() == 0 && access(path, F_OK) == 0, "sync lock: taken");
    int out = dup(STDOUT_FILENO), err = dup(STDERR_FILENO);
    int null = open("/dev/null", O_WRONLY);
    fflush(stdout); fflush(stderr);
    dup2(null, STDOUT_FILENO); dup2(null, STDERR_FILENO); close(null);
    int rc = sync_account(&cfg, 0);
    int kept = access(path, F_OK) == 0;
    int rc_one = email_service_sync(&cfg, 0);
    fflush(stdout); fflush(stderr);
    dup2(out, STDOUT_FILENO); dup2(err, STDERR_FILENO); close(out); close(err);
    for (int i = 0; i < 4; i++) {
        if (saved[i]) setenv(vars[i], saved[i], 1);
        else unsetenv(vars[i]);
        free(saved[i]);
    }
    local_store_init("imaps://test.example.com", "testuser");
    ASSERT(rc == -1 && kept, "sync lock: an account's sync leaves the run's lock");
    ASSERT(rc_one == -1 && access(path, F_OK) != 0, "sync lock: a single sync releases it");
}

void es_folder_cache(void) {
    /* label_idx_add creates the account directory tree (mkdir_p) so that
     * local_folder_list_save can write folders.cache there. */
    local_store_init("imaps://test.example.com", "foldercache@example.com");
    label_idx_add("_setup_", "0000000000000001");  /* ensures account dir exists */
    const char *flist[] = { "INBOX", "INBOX.Sent", "INBOX.Archive", "Trash" };
    local_folder_list_save(flist, 4, '.');
}

void es_read_message(void) {
    const char *rmsg =
        "From: reader@example.com\r\n"
        "Subject: Read Test\r\n"
        "MIME-Version: 1.0\r\n"
        "Content-Type: text/plain; charset=UTF-8\r\n"
        "\r\n"
        "This is the message body for reader test.\r\n";
    local_msg_save("INBOX", "0000000000008888", rmsg, strlen(rmsg));
}
