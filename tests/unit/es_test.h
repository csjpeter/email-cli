/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* What the unit tests of the mail service share: includes and stdin/stdout capture. */
#ifndef ES_TEST_H
#define ES_TEST_H

#include "test_helpers.h"
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <locale.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

/* The statics of the service modules the tests reach are in the internal headers. */
#include "screen_internal.h"
#include "sort_ctx.h"
#include "history_service.h"
#include "history_view.h"
#include "sync_lock.h"
#include "sync_flags.h"
#include "server_push.h"
#include "cron_table.h"
#include "notice_log.h"
#include "input_line.h"
#include "view_doc.h"
#include "status_line.h"
#include <tuikit/text.h>
#include <tuikit/dialog.h>
#include "fs_util.h"
#include "html_render.h"
#include "imap_util.h"
#include "raii.h"
#include "logger.h"
#include "platform/path.h"
#include "platform/clock.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <stdint.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <errno.h>

#include <errno.h>
#include <sys/wait.h>

/* The fake processes (EMAIL-340): what was asked of them and how they answer. */
typedef struct {
    int         fail;             /* every spawn fails with EAGAIN */
    int         works, programs;  /* background requests seen */
    char        program[1024];
    void      (*done)(void);
    int         read_status;      /* what "crontab -l" answers */
    const char *read_out, *read_err;
    int         writes;
    char       *written;          /* the last table handed to "crontab -" */
    int         limits_given;     /* run() calls that named their own limits */
    int         run_work;         /* spawn_work() runs the work at once (EMAIL-343) */
} FakeProcesses;

extern FakeProcesses fk;
extern const PlatformProcessPort fk_port;

/** Forget what the fake saw; "crontab -l" answers that there is no table. */
void fk_begin(void);
/** Drop the written table and check that no call named its own limits. */
void fk_end(void);
/** Whether every background child has exited and been reaped. */
int no_child_left(void *arg);
/** Whether the background sync said that it is done. */
int bg_sync_ended(void *arg);
/** The list of @p cfg drawn once and left with Esc; its screen output. */
char *fk_draw_list(const Config *cfg, const EmailListOpts *opts);
/** The processes of the list, through the fake port. */
void test_process_port_use(void);
/** The sync lock is held for the whole run. */
void test_sync_lock_span(void);

/** Select the account "foldercache" and cache its four folders. */
void es_folder_cache(void);
/** Cache the plain text message 0000000000008888 in INBOX. */
void es_read_message(void);

/* A screen reads @p keys as its stdin; its output is dropped. */
#define INJECT_STDIN(keys, klen, saved)  do { \
        int _pfd[2]; int _pr = pipe(_pfd); (void)_pr; \
        ssize_t _wr = write(_pfd[1], (keys), (klen)); (void)_wr; \
        close(_pfd[1]); \
        (saved) = dup(STDIN_FILENO); \
        dup2(_pfd[0], STDIN_FILENO); close(_pfd[0]); } while(0)
#define RESTORE_STDIN(saved)  do { dup2((saved), STDIN_FILENO); close(saved); } while(0)
#define SUPPRESS_OUT(so, se)  do { \
        fflush(stdout); fflush(stderr); \
        int _nfd = open("/dev/null", O_WRONLY); \
        (so) = dup(STDOUT_FILENO); (se) = dup(STDERR_FILENO); \
        if (_nfd >= 0) { dup2(_nfd,STDOUT_FILENO); dup2(_nfd,STDERR_FILENO); close(_nfd); } \
    } while(0)
#define RESTORE_OUT(so, se)   do { \
        fflush(stdout); fflush(stderr); \
        dup2((so),STDOUT_FILENO); close(so); \
        dup2((se),STDERR_FILENO); close(se); } while(0)

#endif /* ES_TEST_H */
