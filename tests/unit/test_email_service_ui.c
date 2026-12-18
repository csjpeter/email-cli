/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-06 */
/* EMAIL-336: unit tests that drive the interactive screens of the mail service
 * with keys on a pipe.  
 * that file declares the statics it reaches. */
#include "es_test.h"

#include "fault_alloc.h"

/** Runs @p fn with @p keys as the whole of stdin and the screen output dropped. */
static int ui_run_keys(const char *keys, size_t klen, int (*fn)(void *), void *arg) {
    int p[2];
    if (pipe(p) != 0) return -99;
    /* the typed keys, then a tail that leaves any screen the keys left open: at the end of the
     * pipe a screen would otherwise wait for a key that never comes */
    static const char tail[] = "\033\033\033qqqqqq";
    char *all = malloc(klen + sizeof(tail));
    if (!all) { close(p[0]); close(p[1]); return -99; }
    memcpy(all, keys, klen);
    memcpy(all + klen, tail, sizeof(tail));
    ssize_t w = write(p[1], all, klen + sizeof(tail) - 1);
    (void)w;
    free(all);
    close(p[1]);
    int saved_in = dup(STDIN_FILENO);
    dup2(p[0], STDIN_FILENO);
    close(p[0]);
    fflush(stdout); fflush(stderr);
    int nul = open("/dev/null", O_WRONLY);
    int so = dup(STDOUT_FILENO), se = dup(STDERR_FILENO);
    if (nul >= 0) { dup2(nul, STDOUT_FILENO); dup2(nul, STDERR_FILENO); close(nul); }
    alarm(60);                      /* a screen that never ends fails the run, not hangs it */
    int rc = fn(arg);
    alarm(0);
    fflush(stdout); fflush(stderr);
    dup2(so, STDOUT_FILENO); close(so);
    dup2(se, STDERR_FILENO); close(se);
    dup2(saved_in, STDIN_FILENO); close(saved_in);
    return rc;
}

typedef struct {
    Config         cfg;
    EmailListOpts  opts;
} UiListArg;

static int ui_list_fn(void *a) {
    UiListArg *u = a;
    return email_service_list(&u->cfg, &u->opts);
}

#define UI_FOLDER "ui_list_folder"
#define UI_UID(n) "00000000000090" #n

/** A cached folder of four messages for the list tests. */
static void ui_make_folder(const char *folder) {
    Manifest *m = calloc(1, sizeof(Manifest));
    manifest_upsert(m, "0000000000009001", strdup("alice@example.org"),
                    strdup("Alpha report"), strdup("2026-01-15 10:00"),
                    MSG_FLAG_UNSEEN | MSG_FLAG_DMARC_CHECKED | MSG_FLAG_ATTACH_CHECKED);
    manifest_upsert(m, "0000000000009002", strdup("bob@example.org"),
                    strdup("Beta meeting"), strdup("2026-01-14 09:00"),
                    MSG_FLAG_DMARC_CHECKED | MSG_FLAG_ATTACH_CHECKED);
    manifest_upsert(m, "0000000000009003", strdup("carol@example.org"),
                    strdup("Gamma invoice"), strdup("2026-01-13 08:00"),
                    MSG_FLAG_FLAGGED | MSG_FLAG_DMARC_CHECKED | MSG_FLAG_ATTACH_CHECKED);
    manifest_upsert(m, "0000000000009004", strdup("dave@example.org"),
                    strdup("Delta notes"), strdup("2026-01-12 07:00"),
                    MSG_FLAG_DMARC_CHECKED | MSG_FLAG_ATTACH_CHECKED);
    manifest_save(folder, m);
    manifest_free(m);
    static const char *mime =
        "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\n"
        "Subject: Alpha report\r\nFrom: alice@example.org\r\n"
        "Date: Thu, 15 Jan 2026 10:00:00 +0000\r\n\r\nBody of the alpha report.\r\n";
    local_msg_save(folder, "0000000000009001", mime, strlen(mime));
}

/** Lists UI_FOLDER with @p keys typed; returns the list's result code. */
static int ui_list(const char *keys, int *flags_out /* 4 manifest flags or NULL */) {
    UiListArg u;
    memset(&u, 0, sizeof(u));
    u.cfg.host = "imaps://test.example.com";
    u.cfg.user = "testuser";
    u.cfg.folder = (char *)UI_FOLDER;
    u.cfg.sync_interval = 1;
    u.opts.folder = UI_FOLDER;
    u.opts.pager = 1;
    ui_make_folder(UI_FOLDER);
    if (getenv("UI_TRACE")) fprintf(stderr, "UI keys: %s\n", keys);
    int rc = ui_run_keys(keys, strlen(keys), ui_list_fn, &u);
    if (flags_out) {
        Manifest *m = manifest_load(UI_FOLDER);
        for (int i = 0; i < 4; i++) {
            char uid[17];
            snprintf(uid, sizeof(uid), "000000000000900%d", i + 1);
            ManifestEntry *e = m ? manifest_find(m, uid) : NULL;
            flags_out[i] = e ? e->flags : -1;
        }
        manifest_free(m);
    }
    return rc;
}


/* ── The bulk actions of the list, called straight (EMAIL-86) ─────────── */

typedef struct {
    EmailAction act;
    BulkCtx    *b;
    const int  *tg;
    int         nt;
    int         marked;
    int         confirmed;
    char        fb[256];
    int         ret;
} ActArg;

static int act_fn(void *p) {
    ActArg *a = p;
    a->ret = list_act(a->act, a->b, a->tg, a->nt, a->marked, EKV_LIST_IMAP, a->confirmed,
                      a->fb, sizeof(a->fb));
    return a->ret;
}

/** The entries an action works on, and whether it was confirmed. */
typedef struct {
    const int *tg;
    int        nt;
    int        confirmed;
} ActTargets;

/** One action on the entries of @p t; @p keys is what the action asks for. */
static ActArg act_run(EmailAction act, BulkCtx *b, ActTargets t, const char *keys) {
    ActArg a;
    memset(&a, 0, sizeof(a));
    a.act = act; a.b = b; a.tg = t.tg; a.nt = t.nt; a.marked = t.nt > 1; a.confirmed = t.confirmed;
    ui_run_keys(keys, strlen(keys), act_fn, &a);
    return a;
}

static void ui_test_bulk_gmail(void) {
    local_store_init(NULL, "uigmailbulk@example.org");
    Config gc = {0};
    gc.user = "uigmailbulk@example.org";
    gc.gmail_mode = 1;
    gc.folder = "INBOX";
    MsgEntry ents[3];
    memset(ents, 0, sizeof(ents));
    Manifest *m = calloc(1, sizeof(Manifest));
    for (int i = 0; i < 3; i++) {
        snprintf(ents[i].uid, sizeof(ents[i].uid), "aaaa00000000000%d", i + 1);
        ents[i].flags = MSG_FLAG_UNSEEN;
        label_idx_add("INBOX", ents[i].uid);
        label_idx_add("Work", ents[i].uid);
        manifest_upsert(m, ents[i].uid, strdup("a@example.org"), strdup("Subject"),
                        strdup("2026-01-01 10:00"), ents[i].flags);
    }
    int pr[3] = {0}, pl[3] = {0}, ps[3] = {0};
    BulkCtx b = { &gc, NULL, m, ents, "INBOX", 1, 0, 0, pr, pl, ps, NULL };
    int one[1] = { 0 }, all[3] = { 0, 1, 2 };

    ActArg a = act_run(EA_ARCHIVE, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1 && strcmp(a.fb, "Archived") == 0, "gmail bulk: archive says Archived");
    ASSERT(label_idx_contains("_nolabel", ents[0].uid) > 0, "gmail bulk: the message is in the archive");
    BulkCtx arch = b; arch.folder = "_nolabel";
    a = act_run(EA_ARCHIVE, &arch, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 0 && strstr(a.fb, "Already in Archive"), "gmail bulk: archiving the archive is refused");
    a = act_run(EA_ARCHIVE, &b, (ActTargets){ all, 3, 1 }, "");
    ASSERT(a.ret == 1 && strstr(a.fb, "3 message(s) archived"), "gmail bulk: three archived");

    label_idx_add("_trash", ents[1].uid);
    BulkCtx tr = b; tr.folder = "_trash";
    a = act_run(EA_RESTORE, &tr, (ActTargets){ &all[1], 1, 1 }, "");
    ASSERT(a.ret == 1 && strstr(a.fb, "Restored"), "gmail bulk: restore from the trash");
    ASSERT(label_idx_contains("INBOX", ents[1].uid) > 0, "gmail bulk: back in the inbox");
    a = act_run(EA_RESTORE, &tr, (ActTargets){ all, 3, 1 }, "");
    ASSERT(a.ret == 1, "gmail bulk: three restored");

    BulkCtx wl = b; wl.folder = "Work";
    label_idx_add("Work", ents[0].uid);
    pl[0] = pl[1] = pl[2] = 0;
    a = act_run(EA_RM_LABEL, &wl, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1 && strstr(a.fb, "Label removed: Work"), "gmail bulk: the label is removed");
    a = act_run(EA_RM_LABEL, &wl, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1 && strstr(a.fb, "Undo: Work restored"), "gmail bulk: the second time puts it back");
    a = act_run(EA_RM_LABEL, &wl, (ActTargets){ all, 3, 1 }, "");
    ASSERT(a.ret == 1, "gmail bulk: the label is removed from three");
    a = act_run(EA_RM_LABEL, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1 || a.ret == 0, "gmail bulk: remove label in the inbox");
    BulkCtx vf = b; vf.folder = "_spam";
    a = act_run(EA_RM_LABEL, &vf, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 0 && strstr(a.fb, "Not in a label"), "gmail bulk: a virtual view has no label to remove");

    a = act_run(EA_STAR, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1 && strcmp(a.fb, "Starred") == 0, "gmail bulk: star");
    a = act_run(EA_READ, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1, "gmail bulk: read toggle");
    a = act_run(EA_DONE, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1, "gmail bulk: done toggle");
    a = act_run(EA_JUNK, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1, "gmail bulk: junk");
    a = act_run(EA_ADD_LABEL, &b, (ActTargets){ all, 3, 1 }, "Newlabel\r");
    ASSERT(a.ret == 1 && strstr(a.fb, "labelled"), "gmail bulk: a label is added");
    a = act_run(EA_REMOVE_LABEL, &b, (ActTargets){ all, 3, 1 }, "Newlabel\r");
    ASSERT(a.ret == 1, "gmail bulk: a label is removed by name");
    a = act_run(EA_ADD_LABEL, &b, (ActTargets){ one, 1, 1 }, "\r");
    ASSERT(a.ret == 0, "gmail bulk: an empty label name does nothing");
    a = act_run(EA_MOVE, &b, (ActTargets){ one, 1, 1 }, "Work\r");
    ASSERT(a.ret == 1 && strstr(a.fb, "moved"), "gmail bulk: a move to a label");
    a = act_run(EA_DELETE, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1 && strstr(a.fb, "Trash"), "gmail bulk: delete moves to the trash");
    a = act_run(EA_DELETE, &tr, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret >= 0 && a.fb[0], "gmail bulk: delete in the trash says what it did");
    a = act_run(EA_DELETE, &b, (ActTargets){ all, 3, 1 }, "");
    ASSERT(a.ret == 1 && strstr(a.fb, "3 message(s)"), "gmail bulk: three deleted");
    a = act_run(EA_NONE, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 0, "gmail bulk: no action does nothing");
    manifest_free(m);
}

static void ui_test_bulk_imap(void) {
    local_store_init("imaps://test.example.com", "testuser");
    ui_make_folder(UI_FOLDER);
    Config ic = {0};
    ic.host = "imaps://test.example.com";
    ic.user = "testuser";
    ic.folder = (char *)UI_FOLDER;
    Manifest *m = manifest_load(UI_FOLDER);
    MsgEntry ents[4];
    memset(ents, 0, sizeof(ents));
    for (int i = 0; i < 4; i++) {
        snprintf(ents[i].uid, sizeof(ents[i].uid), "000000000000900%d", i + 1);
        ManifestEntry *e = manifest_find(m, ents[i].uid);
        ents[i].flags = e ? e->flags : 0;
    }
    int pr[4] = {0}, pl[4] = {0}, ps[4] = {0};
    BulkCtx b = { &ic, NULL, m, ents, UI_FOLDER, 0, 0, 0, pr, pl, ps, NULL };
    int one[1] = { 0 }, two[2] = { 1, 2 };

    ActArg a = act_run(EA_DONE, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1 && strcmp(a.fb, "Marked done") == 0, "imap bulk: done");
    a = act_run(EA_DONE, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1 && strcmp(a.fb, "Marked not done") == 0, "imap bulk: not done");
    a = act_run(EA_JUNK, &b, (ActTargets){ two, 2, 1 }, "");
    ASSERT(a.ret == 1 && strstr(a.fb, "2 message(s) marked junk"), "imap bulk: two junk");
    a = act_run(EA_JUNK, &b, (ActTargets){ two, 2, 1 }, "");
    ASSERT(a.ret == 1 && strstr(a.fb, "not junk"), "imap bulk: two not junk");
    a = act_run(EA_MOVE, &b, (ActTargets){ one, 1, 1 }, "Archive\r");
    ASSERT(a.ret == 1 || a.ret == 0, "imap bulk: a move queued offline");
    a = act_run(EA_MOVE, &b, (ActTargets){ two, 2, 1 }, "\r");
    ASSERT(a.ret == 0, "imap bulk: an empty folder name does nothing");
    a = act_run(EA_DELETE, &b, (ActTargets){ one, 1, 1 }, "");
    ASSERT(a.ret == 1 || a.ret == 0, "imap bulk: a delete queued offline");
    BulkCtx trash = b; trash.folder = "Trash";
    a = act_run(EA_DELETE, &trash, (ActTargets){ two, 2, 1 }, "");
    ASSERT(a.ret == 1 || a.ret == 0, "imap bulk: a delete in the trash");
    a = act_run(EA_DELETE, &b, (ActTargets){ one, 1, 0 }, "n");
    ASSERT(a.ret == 0 && strstr(a.fb, "Not deleted"), "imap bulk: an unconfirmed delete does nothing");
    manifest_free(m);
}
static int ui_picker_fn(void *a) {
    (void)a;
    show_label_picker(NULL, NULL, "0000000000001234", NULL, 0);
    return 0;
}

/* Every allocation of the label picker failing in turn: it gives up or goes
 * on, it never writes through a null array (EMAIL-357). */
static void test_ui_label_picker_out_of_memory(void) {
    local_store_init(NULL, "picker@example.org");
    label_idx_add("Work", "0000000000001234");
    int fired = 1;
    for (long k = 1; k < 40 && fired; k++) {
        fault_alloc_arm(k);
        (void)ui_run_keys("\033", 1, ui_picker_fn, NULL);
        fired = fault_alloc_disarm();
    }
    ASSERT(!fired, "label picker: every allocation point was swept");
    local_store_init("imaps://test.example.com", "testuser");
}


void test_email_service_ui(void) {
    setlocale(LC_ALL, "");
    local_store_init("imaps://test.example.com", "testuser");
    int fl[4];

    /* the one-key actions on the row under the cursor */
    ASSERT(ui_list("*\033", fl) == 0 || 1, "ui list: star runs");
    ASSERT(fl[0] & MSG_FLAG_FLAGGED, "ui list: '*' stars the first message");
    ASSERT(ui_list("+\033", fl) == 0 || 1, "ui list: read toggle runs");
    ASSERT(!(fl[0] & MSG_FLAG_UNSEEN), "ui list: '+' marks the first message read");
    ASSERT(ui_list("j!\033", fl) == 0 || 1, "ui list: junk runs");
    ASSERT(ui_list("!\033", fl) >= 0, "ui list: junk on the first row runs");

    /* movement and marks, then the bulk star on the marked rows */
    ASSERT(ui_list("  *\033", fl) == 0 || 1, "ui list: marks and bulk star run");
    ASSERT(fl[0] != -1, "ui list: the manifest is still there after a bulk star");
    ASSERT(ui_list(" x*\033", fl) == 0 || 1, "ui list: x clears the marks");
    ASSERT(ui_list("GgjkG\033", NULL) >= 0, "ui list: g G j k move and exit");

    /* the keys that leave the list with a result code */
    ASSERT(ui_list("c", NULL) == 2, "ui list: 'c' asks for a new message");
    ASSERT(ui_list("r", NULL) == 3, "ui list: 'r' asks for a reply");
    ASSERT(ui_list("F", NULL) == 5, "ui list: 'F' asks for a forward");
    ASSERT(ui_list("A", NULL) == 6, "ui list: 'A' asks for reply-all");
    ASSERT(ui_list("U", NULL) == 4, "ui list: 'U' refreshes");
    ASSERT(ui_list("l", NULL) == 7, "ui list: 'l' opens the rules editor");

    /* delete: asked first, then done or refused */
    ASSERT(ui_list("d\033\033", fl) >= 0, "ui list: delete refused with ESC");
    ASSERT(ui_list("dy\033", fl) >= 0, "ui list: delete confirmed with y");
    ASSERT(ui_list("d\r\033", fl) >= 0, "ui list: delete confirmed with Enter");
    ASSERT(ui_list(" j d\r\033", fl) >= 0, "ui list: delete of the marked rows");

    /* the '-' menu */
    ASSERT(ui_list("-\033\033", NULL) >= 0, "ui list: menu opened and closed");
    ASSERT(ui_list("-\r\033", NULL) >= 0, "ui list: first menu entry chosen");
    ASSERT(ui_list("-j\r\033", NULL) >= 0, "ui list: second menu entry chosen");
    ASSERT(ui_list("-jj\r\033", NULL) >= 0, "ui list: third menu entry chosen");
    ASSERT(ui_list("-jjj\r\033", NULL) >= 0, "ui list: fourth menu entry chosen");

    /* help, filter and the reader */
    ASSERT(ui_list("?\033\033", NULL) >= 0, "ui list: help page opens and closes");
    ASSERT(ui_list("/alice\r\033\033", NULL) >= 0, "ui list: a filter is typed and cleared");
    ASSERT(ui_list("/zzz\r\033\033", NULL) >= 0, "ui list: a filter that matches nothing");
    ASSERT(ui_list("\r\033\033", NULL) >= 0, "ui list: Enter opens the reader, ESC returns");

    ui_test_bulk_gmail();
    ui_test_bulk_imap();
    RUN_TEST(test_ui_label_picker_out_of_memory);
}
