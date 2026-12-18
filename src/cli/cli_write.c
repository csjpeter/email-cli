/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-18 */
/* The commands of email-cli that send or change messages, labels and folders. */
#include "cli_write.h"
#include "cli_opts.h"
#include "email_service.h"
#include "local_store.h"
#include "mail_account.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ATTACHMENTS 8

/* Arguments of a command on one message. */
typedef struct {
    const char *uid_str;
    const char *folder;
    const char *extra;     /* the second positional word */
} MessageArgs;

/* <uid> [--folder <name>], with @p words positional words. */
static int message_args(const CliContext *c, MessageArgs *m, int words) {
    const CliOpt opts[] = {
        { .name = "--folder", .value = &m->folder, .what = "a folder name" },
        { .name = NULL }
    };
    const char *pos[2] = { NULL, NULL };
    const CliArgs args = { c->cmd, opts, pos, words, 0 };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    m->uid_str = pos[0];
    m->extra = pos[1];
    return 0;
}

/* The UID of the command, or the reason there is none. */
static int need_uid(const CliContext *c, const char *uid_str, CliUid *uid) {
    if (!uid_str) {
        fprintf(stderr, "Error: '%s' requires a UID argument.\n", c->cmd);
        cli_help(c, c->cmd);
        return -1;
    }
    return cli_uid(c, uid_str, uid);
}

/* mark-read, mark-unread, mark-starred, remove-starred. */
static int set_flag(CliContext *c, int flag, const char *adding) {
    MessageArgs m = {0};
    CliUid uid;
    if (message_args(c, &m, 1) != 0 || need_uid(c, m.uid_str, &uid) != 0) return -1;
    return email_service_set_flag(c->cfg, uid.text, m.folder, flag, strcmp(c->cmd, adding) == 0);
}

static int run_mark_read(CliContext *c) {
    return set_flag(c, MSG_FLAG_UNSEEN, "mark-unread");
}

static int run_mark_starred(CliContext *c) {
    return set_flag(c, MSG_FLAG_FLAGGED, "mark-starred");
}

static int run_label(CliContext *c) {
    const char *pos[2] = { NULL, NULL };   /* UID, label */
    const CliArgs args = { c->cmd, NULL, pos, 2, CLI_ARGS_EXTRA_IGNORED };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    if (!pos[0] || !pos[1]) {
        fprintf(stderr, "Error: '%s' requires a UID and a label.\n", c->cmd);
        cli_help(c, c->cmd);
        return -1;
    }
    CliUid uid;
    if (cli_uid(c, pos[0], &uid) != 0) return -1;
    return email_service_set_label(c->cfg, uid.text, pos[1], strcmp(c->cmd, "add-label") == 0);
}

/* The one name the label and folder commands take; NULL (reported) without. */
static const char *need_name(const CliContext *c, const char *what) {
    const char *pos[1] = { NULL };
    const CliArgs args = { c->cmd, NULL, pos, 1, CLI_ARGS_EXTRA_IGNORED };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return NULL;
    if (!pos[0]) {
        fprintf(stderr, "Error: '%s' requires %s.\n", c->cmd, what);
        cli_help(c, c->cmd);
    }
    return pos[0];
}

static int run_create_label(CliContext *c) {
    const char *name = need_name(c, "a label name");
    return name ? email_service_create_label(c->cfg, name) : -1;
}

static int run_delete_label(CliContext *c) {
    const char *id = need_name(c, "a label ID");
    if (!id) return -1;
    char q[512];
    snprintf(q, sizeof(q), "Delete the label '%s'.", id);
    if (c->cfg->gmail_mode && !cli_confirm(c, q)) return cli_declined();
    return email_service_delete_label(c->cfg, id);
}

static int run_create_folder(CliContext *c) {
    const char *name = need_name(c, "a folder name");
    return name ? email_service_create_folder(c->cfg, name) : -1;
}

static int run_delete_folder(CliContext *c) {
    const char *name = need_name(c, "a folder name");
    if (!name) return -1;
    char q[512];
    snprintf(q, sizeof(q), "Delete the folder '%s' with every message in it.", name);
    if (!c->cfg->gmail_mode && !cli_confirm(c, q)) return cli_declined();
    return email_service_delete_folder(c->cfg, name);
}

static int run_move(CliContext *c) {
    MessageArgs m = {0};
    if (message_args(c, &m, 2) != 0) return -1;
    if (!m.uid_str || !m.extra) {
        fprintf(stderr, "Error: 'move' requires a UID and a destination folder.\n");
        cli_help(c, "move");
        return -1;
    }
    CliUid uid;
    if (cli_uid(c, m.uid_str, &uid) != 0) return -1;
    return email_service_move(c->cfg, uid.text, m.folder, m.extra);
}

/* mark-junk, mark-notjunk. */
static int run_junk(CliContext *c) {
    const char *pos[1] = { NULL };
    const CliArgs args = { c->cmd, NULL, pos, 1, 0 };
    CliUid uid;
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0 || need_uid(c, pos[0], &uid) != 0)
        return -1;
    return strcmp(c->cmd, "mark-junk") == 0 ? email_service_mark_junk(c->cfg, uid.text)
                                             : email_service_mark_notjunk(c->cfg, uid.text);
}

static int run_trash(CliContext *c) {
    MessageArgs m = {0};
    CliUid uid;
    if (message_args(c, &m, 1) != 0 || need_uid(c, m.uid_str, &uid) != 0) return -1;
    char q[512];
    snprintf(q, sizeof(q), "Delete message %s for good.", m.uid_str);
    if (email_service_trash_is_permanent(c->cfg, m.folder) && !cli_confirm(c, q))
        return cli_declined();
    return email_service_trash(c->cfg, uid.text, m.folder);
}

static int run_archive(CliContext *c) {
    MessageArgs m = {0};
    CliUid uid;
    if (message_args(c, &m, 1) != 0 || need_uid(c, m.uid_str, &uid) != 0) return -1;
    return email_service_archive(c->cfg, uid.text, m.folder);
}

static int run_reply(CliContext *c) {
    const char *uid_str = NULL, *folder = NULL, *body = NULL;
    int all = 0;
    const CliOpt opts[] = {
        { .name = "--all", .flag = &all },
        { .name = "--folder", .value = &folder, .what = "a folder name" },
        { .name = "--body", .value = &body, .what = "text" },
        { .name = NULL }
    };
    const CliArgs args = { "reply", opts, &uid_str, 1, 0 };
    CliUid uid;
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0 || need_uid(c, uid_str, &uid) != 0)
        return -1;
    if (!cli_confirm(c, "Send the reply.")) return cli_declined();
    return email_service_reply(c->cfg, uid.text, folder, all, body);
}

static int run_forward(CliContext *c) {
    const char *uid_str = NULL, *folder = NULL, *to = NULL, *cc = NULL, *note = NULL;
    const CliOpt opts[] = {
        { .name = "--to", .value = &to, .what = "an address" },
        { .name = "--cc", .value = &cc, .what = "an address" },
        { .name = "--body", .value = &note, .what = "text" },
        { .name = "--folder", .value = &folder, .what = "a folder name" },
        { .name = NULL }
    };
    const CliArgs args = { "forward", opts, &uid_str, 1, CLI_ARGS_NO_DASH };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    if (uid_str && (!to || !to[0])) {
        fprintf(stderr, "Error: --to is required.\n");
        cli_help(c, "forward");
        return -1;
    }
    CliUid uid;
    if (need_uid(c, uid_str, &uid) != 0) return -1;
    if (!cli_confirm(c, "Send the forwarded message.")) return cli_declined();
    return email_service_forward(c->cfg, uid.text, folder, to, cc, note);
}

/* US-84: --attach <path> may appear several times. */
typedef struct {
    const char *path[MAX_ATTACHMENTS];
    int         count;
} Attachments;

static int take_attachment(void *arg, const char *name, const char *value) {
    Attachments *a = arg;
    (void)name;
    if (a->count >= MAX_ATTACHMENTS) {
        fprintf(stderr, "Error: maximum 8 attachments allowed.\n");
        return -1;
    }
    a->path[a->count++] = value;
    return 0;
}

/* Compose the message, send it and keep a copy in the Sent folder. */
static int send_message(const Config *cfg, emc_message *p) {
    char *msg = NULL;
    size_t msg_len = 0;
    if (mail_compose(p, &msg, &msg_len) != 0) {
        fprintf(stderr, "Error: Failed to build message.\n");
        return -1;
    }
    int result = mail_send_wire(cfg, p->from, p->to, msg, msg_len);
    if (result == 0) {
        printf("Message sent.\n");
        if (email_service_save_sent(cfg, msg, msg_len) == 0)
            printf("Saved.\n");
        else
            fprintf(stderr, "(Could not save to Sent folder — "
                    "check EMAIL_SENT_FOLDER in config.)\n");
    }
    free(msg);
    return result;
}

static int run_send(CliContext *c) {
    const char *to = NULL, *subject = NULL, *body = NULL;
    Attachments att = {0};
    const CliOpt opts[] = {
        { .name = "--to", .value = &to, .what = "an address" },
        { .name = "--subject", .value = &subject, .what = "text" },
        { .name = "--body", .value = &body, .what = "text" },
        { .name = "--attach", .what = "a file path", .take = take_attachment, .take_arg = &att },
        { .name = NULL }
    };
    const CliArgs args = { "send", opts, NULL, 0, 0 };
    if (cli_args_parse(c, &args, c->cmd_idx + 1) != 0) return -1;
    if (!to || !to[0] || !subject || !body) {
        fprintf(stderr, "Error: --to, --subject, and --body are all required.\n");
        cli_help(c, "send");
        return -1;
    }
    char q[600];
    snprintf(q, sizeof(q), "Send the message to %s.", to);
    if (!cli_confirm(c, q)) return cli_declined();
    emc_message p = {.from = c->cfg->smtp_user ? c->cfg->smtp_user : c->cfg->user,
                     .to = to, .subject = subject, .body = body,
                     .attachments = att.count > 0 ? att.path : NULL,
                     .attachment_count = att.count};
    return send_message(c->cfg, &p);
}

const CliCommand cli_write_commands[] = {
    { "send",           run_send,          0 },
    { "mark-read",      run_mark_read,     0 },
    { "mark-unread",    run_mark_read,     0 },
    { "mark-starred",   run_mark_starred,  0 },
    { "remove-starred", run_mark_starred,  0 },
    { "add-label",      run_label,         0 },
    { "remove-label",   run_label,         0 },
    { "create-label",   run_create_label,  0 },
    { "delete-label",   run_delete_label,  0 },
    { "create-folder",  run_create_folder, 0 },
    { "delete-folder",  run_delete_folder, 0 },
    { "move",           run_move,          0 },
    { "mark-junk",      run_junk,          0 },
    { "mark-notjunk",   run_junk,          0 },
    { "trash",          run_trash,         0 },
    { "archive",        run_archive,       0 },
    { "reply",          run_reply,         0 },
    { "forward",        run_forward,       0 },
    { NULL, NULL, 0 }
};
