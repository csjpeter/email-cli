/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-06 */
/* Unit tests of the mail service against in-process mocks (EMAIL-335); included by test_email_service.c for the statics. */
#include "es_test.h"

#include "test_helpers.h"
#include "test_scratch.h"
#include "config.h"
#include "email_service.h"
#include "local_store.h"
#include "platform/path.h"
#include "mail_rules.h"
#include "config_store.h"
#include "pty_stdio.h"

#include <errno.h>
#include <limits.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>


/** What the mock does: bits of NetMode. */
enum {
    NM_REFUSE_WRITE = 1,   /**< STORE, COPY, MOVE, EXPUNGE, APPEND, CREATE and DELETE answer NO */
    NM_EMPTY        = 2,   /**< every folder is empty */
    NM_NO_FOLDERS   = 4,   /**< LIST answers nothing */
    NM_REFUSE_UID2  = 8,   /**< STORE on UID 2 answers NO, the others are taken */
    NM_REFUSE_FLAGQ = 16   /**< the flag queries (CHANGEDSINCE, SEARCH FLAGGED) answer NO */
};

/** The header of message @p uid of the mock: UID n has the subject "Mock subject n". */
static const char *net_hdr(int uid, char *buf, size_t n) {
    const char *ctype = "text/plain; charset=utf-8";
    if (uid == 2) ctype = "multipart/mixed; boundary=\"BND\"";
    if (uid == 3) ctype = "text/html; charset=utf-8";
    snprintf(buf, n,
             "From: Sender %d <sender%d@example.org>\r\n"
             "To: testuser@example.org\r\n"
             "Cc: other@example.org\r\n"
             "Subject: Mock subject %d\r\n"
             "Date: Mon, 0%d Jan 2024 10:00:00 +0000\r\n"
             "Message-ID: <mock%d@example.org>\r\n"
             "MIME-Version: 1.0\r\n"
             "Content-Type: %s\r\n"
             "\r\n", uid, uid, uid, uid, uid, ctype);
    return buf;
}

/** The body of message @p uid: long text, a text with an attachment, or HTML. */
static void net_body(int uid, char *buf, size_t n) {
    if (uid == 2) {
        snprintf(buf, n,
                 "--BND\r\nContent-Type: text/plain; charset=utf-8\r\n\r\nSee the attachment.\r\n"
                 "--BND\r\nContent-Type: text/plain; name=\"hello.txt\"\r\n"
                 "Content-Disposition: attachment; filename=\"hello.txt\"\r\n"
                 "Content-Transfer-Encoding: base64\r\n\r\naGVsbG8gd29ybGQK\r\n--BND--\r\n");
    } else if (uid == 3) {
        snprintf(buf, n, "<html><body><h1>Title</h1><p>Hello <b>bold</b> <a href=\"http://example.org/x\">link</a></p></body></html>\r\n");
    } else {
        size_t len = 0;
        buf[0] = '\0';
        for (int i = 1; i <= 80 && len + 120 < n; i++)
            len += (size_t)snprintf(buf + len, n - len,
                                    "Line %d of the body of message %d, a sentence long enough to be wrapped by the reader at some width.\r\n",
                                    i, uid);
    }
}

static int net_write(SSL *ssl, const char *s) { return SSL_write(ssl, s, (int)strlen(s)); }

/** Reads one CRLF-terminated command line; returns its length or -1. */
static int net_read_line(SSL *ssl, char *buf, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        int r = SSL_read(ssl, &c, 1);
        if (r <= 0) return -1;
        buf[n++] = c;
        if (c == '\n') break;
    }
    buf[n] = '\0';
    return (int)n;
}

static void net_serve_list(SSL *ssl, int mode, const char *tag) {
    char resp[2048];
        if (!(mode & NM_NO_FOLDERS))
            net_write(ssl,
                      "* LIST (\\HasNoChildren) \".\" \"INBOX\"\r\n"
                      "* LIST (\\HasNoChildren \\Sent) \".\" \"Sent\"\r\n"
                      "* LIST (\\HasNoChildren \\Trash) \".\" \"Trash\"\r\n"
                      "* LIST (\\HasNoChildren) \".\" \"Archive\"\r\n");
        snprintf(resp, sizeof(resp), "%s OK LIST completed\r\n", tag);
        net_write(ssl, resp);
}

static void net_serve_search(SSL *ssl, int nmsg, const char *tag, const char *cmd) {
    char resp[2048];
        const char *list = "";
        if (nmsg) {
            if (strstr(cmd, "UNSEEN")) list = " 1 4";
            else if (strstr(cmd, "FLAGGED")) list = " 3";
            else if (strstr(cmd, "ANSWERED")) list = " 5";
            else if (strstr(cmd, "ALL")) list = " 1 2 3 4 5 6";
        }
        snprintf(resp, sizeof(resp), "* SEARCH%s\r\n%s OK SEARCH completed\r\n", list, tag);
        net_write(ssl, resp);
}

static void net_serve_fetch(SSL *ssl, const char *tag, const char *cmd) {
    char resp[2048], hdr[1024];
        int uid = atoi(cmd + 10);
        if (strstr(cmd, "CHANGEDSINCE")) {
            snprintf(resp, sizeof(resp),
                     "* 2 FETCH (UID 2 FLAGS (\\Flagged) MODSEQ (11))\r\n%s OK FETCH completed\r\n", tag);
            net_write(ssl, resp);
        } else if (strstr(cmd, "BODY.PEEK[HEADER]") || strstr(cmd, "BODY.PEEK[]")) {
            net_hdr(uid, hdr, sizeof(hdr));
            char full[16384], bd[12288];
            int body = strstr(cmd, "BODY.PEEK[]") != NULL;
            net_body(uid, bd, sizeof(bd));
            snprintf(full, sizeof(full), "%s%s", hdr, body ? bd : "");
            snprintf(resp, sizeof(resp), "* 1 FETCH (UID %d BODY[%s] {%d}\r\n", uid,
                     body ? "" : "HEADER", (int)strlen(full));
            net_write(ssl, resp);
            net_write(ssl, full);
            snprintf(resp, sizeof(resp), ")\r\n%s OK FETCH completed\r\n", tag);
            net_write(ssl, resp);
        } else {
            snprintf(resp, sizeof(resp),
                     "* 1 FETCH (UID %d FLAGS (%s%s%s))\r\n%s OK FETCH completed\r\n", uid,
                     (uid == 1 || uid == 4) ? "" : "\\Seen", uid == 3 ? " \\Flagged" : "",
                     uid == 5 ? " \\Answered" : "", tag);
            net_write(ssl, resp);
        }
}

/* APPEND with its literal; -1 when the client went away. */
static int net_serve_append(SSL *ssl, int refuse, const char *tag, const char *cmd) {
    char resp[2048];
        char *lb = strrchr(cmd, '{');
        long size = lb ? strtol(lb + 1, NULL, 10) : 0;
        int sync = !(lb && strchr(lb, '+'));
        if (refuse) {
            snprintf(resp, sizeof(resp), "%s NO [CANNOT] mock refuses\r\n", tag);
            net_write(ssl, resp);
            return 0;
        }
        if (sync) net_write(ssl, "+ go\r\n");
        char tmp[512];
        while (size > 0) {
            int r = SSL_read(ssl, tmp, size > (long)sizeof(tmp) ? (int)sizeof(tmp) : (int)size);
            if (r <= 0) return -1;
            size -= r;
        }
        char rest[64];
        net_read_line(ssl, rest, sizeof(rest));
        snprintf(resp, sizeof(resp), "%s OK [APPENDUID 1 99] APPEND completed\r\n", tag);
        net_write(ssl, resp);
    return 0;
}

/* Whether @p mode makes the mock refuse @p cmd. */
static int net_refuses(int mode, const char *cmd) {
    if ((mode & NM_REFUSE_FLAGQ) && (strstr(cmd, "CHANGEDSINCE") ||
        (strncmp(cmd, "UID SEARCH", 10) == 0 && strstr(cmd, "FLAGGED")))) return 1;
    if ((mode & NM_REFUSE_UID2) && strncmp(cmd, "UID STORE ", 10) == 0 && atoi(cmd + 10) == 2) return 1;
    if (!(mode & NM_REFUSE_WRITE)) return 0;
    static const char *const writes[] = { "UID STORE", "UID COPY", "UID MOVE", "UID EXPUNGE",
                                          "CREATE", "DELETE" };
    for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++)
        if (strncmp(cmd, writes[i], strlen(writes[i])) == 0) return 1;
    return 0;
}

/* The answer to one command; -1 ends the connection. */
static int net_answer(SSL *ssl, int mode, const char *tag, const char *cmd) {
    char resp[2048];
    int nmsg = (mode & NM_EMPTY) ? 0 : 6;
    if (strncmp(cmd, "LOGOUT", 6) == 0) {
        net_write(ssl, "* BYE bye\r\n");
        snprintf(resp, sizeof(resp), "%s OK LOGOUT completed\r\n", tag);
        net_write(ssl, resp);
        return -1;
    } else if (strncmp(cmd, "CAPABILITY", 10) == 0) {
        snprintf(resp, sizeof(resp),
                 "* CAPABILITY IMAP4rev1 MOVE CONDSTORE QRESYNC UIDPLUS\r\n%s OK done\r\n", tag);
    } else if (strncmp(cmd, "LIST", 4) == 0) {
        net_serve_list(ssl, mode, tag);
        return 0;
    } else if (strncmp(cmd, "SELECT", 6) == 0) {
        snprintf(resp, sizeof(resp),
                 "* %d EXISTS\r\n* 0 RECENT\r\n* OK [UIDVALIDITY 7] ok\r\n"
                 "* OK [HIGHESTMODSEQ 10] ok\r\n%s OK [READ-WRITE] SELECT completed\r\n",
                 nmsg, tag);
    } else if (net_refuses(mode, cmd)) {
        snprintf(resp, sizeof(resp), "%s NO [CANNOT] mock refuses\r\n", tag);
    } else if (strncmp(cmd, "UID SEARCH", 10) == 0) {
        net_serve_search(ssl, nmsg, tag, cmd);
        return 0;
    } else if (strncmp(cmd, "UID FETCH", 9) == 0) {
        net_serve_fetch(ssl, tag, cmd);
        return 0;
    } else if (strncmp(cmd, "APPEND", 6) == 0) {
        return net_serve_append(ssl, (mode & NM_REFUSE_WRITE) != 0, tag, cmd);
    } else if (strncmp(cmd, "UID STORE", 9) == 0) {
        snprintf(resp, sizeof(resp), "* 1 FETCH (FLAGS (\\Seen))\r\n%s OK STORE completed\r\n", tag);
    } else {
        snprintf(resp, sizeof(resp), "%s OK done\r\n", tag);
    }
    net_write(ssl, resp);
    return 0;
}

static void net_serve(SSL *ssl, int mode) {
    char line[4096];
    net_write(ssl, "* OK [CAPABILITY IMAP4rev1 LITERAL+] Mock ready\r\n");
    for (;;) {
        if (net_read_line(ssl, line, sizeof(line)) < 0) return;
        char tag[32] = "*";
        sscanf(line, "%31s", tag);
        const char *cmd = strchr(line, ' ');
        if (net_answer(ssl, mode, tag, cmd ? cmd + 1 : "") < 0) return;
    }
}

/** The mock child: accepts connections one process each until it is killed. */
static void net_run(int lfd, SSL_CTX *ctx, int mode) {
    for (;;) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0 && errno == EINTR) continue;
        if (cfd < 0) break;
        pid_t pid = fork();
        if (pid == 0) {
            close(lfd);
            struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
            setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            SSL *ssl = SSL_new(ctx);
            SSL_set_fd(ssl, cfd);
            if (SSL_accept(ssl) > 0) net_serve(ssl, mode);
            SSL_free(ssl);
            close(cfd);
            /* a mock child writes no counters: its code is the test's */
            _exit(0);
        }
        close(cfd);
        int st;
        while (waitpid(-1, &st, WNOHANG) > 0) { /* reap the finished sessions */ }
    }
    /* a mock child writes no counters: its code is the test's */
    _exit(0);
}

/** Starts the mock; returns its pid and its port, or -1. */
static pid_t net_start(int mode, int *port) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) return -1;
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(lfd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(lfd, 16) < 0) { close(lfd); return -1; }
    socklen_t len = sizeof(a);
    getsockname(lfd, (struct sockaddr *)&a, &len);
    *port = ntohs(a.sin_port);
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx || SSL_CTX_use_certificate_file(ctx, TEST_CERT_PATH, SSL_FILETYPE_PEM) <= 0 ||
        SSL_CTX_use_PrivateKey_file(ctx, TEST_KEY_PATH, SSL_FILETYPE_PEM) <= 0) {
        close(lfd);
        return -1;
    }
    pid_t pid = fork();
    if (pid == 0) net_run(lfd, ctx, mode);
    SSL_CTX_free(ctx);
    close(lfd);
    return pid;
}

static void net_stop(pid_t pid) {
    if (pid <= 0) return;
    kill(pid, SIGTERM);
    int st;
    waitpid(pid, &st, 0);
}

/* ── the Gmail REST mock (plain HTTP on loopback, Config::gmail_api_base) ── */

/* The API base gm_cfg() puts into the account: the last mock started, or a
 * port nothing listens on (gm_offline()). */
#define GM_OFFLINE_BASE "http://127.0.0.1:1/gmail/v1/users/me"
static char g_gm_base[128] = GM_OFFLINE_BASE;
static void gm_offline(void) { snprintf(g_gm_base, sizeof(g_gm_base), "%s", GM_OFFLINE_BASE); }

static const char b64u[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static char *net_b64url(const char *d, size_t len) {
    char *out = malloc(((len + 2) / 3) * 4 + 1);
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3) {
        unsigned n = (unsigned)(unsigned char)d[i] << 16;
        if (i + 1 < len) n |= (unsigned)(unsigned char)d[i + 1] << 8;
        if (i + 2 < len) n |= (unsigned)(unsigned char)d[i + 2];
        out[o++] = b64u[(n >> 18) & 63];
        out[o++] = b64u[(n >> 12) & 63];
        if (i + 1 < len) out[o++] = b64u[(n >> 6) & 63];
        if (i + 2 < len) out[o++] = b64u[n & 63];
    }
    out[o] = '\0';
    return out;
}

static void net_http(int fd, int code, const char *body) {
    char h[256];
    snprintf(h, sizeof(h), "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
             "Connection: close\r\n\r\n", code, code == 200 ? "OK" : code == 204 ? "No Content" : "Error",
             strlen(body));
    if (write(fd, h, strlen(h)) < 0 || write(fd, body, strlen(body)) < 0) { /* the client left */ }
}

/** The ids of the Gmail mock's messages. */
static const char *const g_gids[3] = { "00000000000000a1", "00000000000000a2", "00000000000000a3" };

/* The whole request of the client: the head and the body it announces. */
static void net_gmail_request(int cfd, char *buf, size_t size) {
    int total = 0;
    while (total < (int)size - 1) {
        ssize_t n = read(cfd, buf + total, size - 1 - (size_t)total);
        if (n <= 0) break;
        total += (int)n;
        buf[total] = '\0';
        char *he = strstr(buf, "\r\n\r\n");
        if (he) {
            const char *cl = strcasestr(buf, "Content-Length:");
            int want = cl ? atoi(cl + 15) : 0;
            if (total >= (int)(he - buf) + 4 + want) break;
        }
    }
    buf[total] = '\0';
}

/* One message, raw, with the labels of its place. */
static void net_gmail_message(int cfd, const char *path) {
    int k = 0;
    for (int i = 0; i < 3; i++) if (strstr(path, g_gids[i])) k = i;
    char hdr[1024], body[12288], full[16384];
    net_hdr(k + 1, hdr, sizeof(hdr));
    net_body(k + 1, body, sizeof(body));
    snprintf(full, sizeof(full), "%s%s", hdr, body);
    char *b = net_b64url(full, strlen(full));
    char *out = malloc(strlen(b) + 256);
    snprintf(out, strlen(b) + 256, "{\"id\":\"%s\",\"labelIds\":[\"INBOX\"%s%s],\"raw\":\"%s\"}", g_gids[k],
             k == 0 ? ",\"UNREAD\"" : "", k == 2 ? ",\"STARRED\",\"Label_7\"" : "", b);
    net_http(cfd, 200, out);
    free(b);
    free(out);
}

/* What the mock answers to a GET other than one message. */
static void net_gmail_get(int cfd, const char *path) {
    if (strstr(path, "/messages")) {
        net_http(cfd, 200, "{\"messages\":[{\"id\":\"00000000000000a1\",\"threadId\":\"t1\"},"
                 "{\"id\":\"00000000000000a2\",\"threadId\":\"t2\"},{\"id\":\"00000000000000a3\",\"threadId\":\"t3\"}],"
                 "\"resultSizeEstimate\":3}");
    } else if (strstr(path, "/labels")) {
        net_http(cfd, 200, "{\"labels\":[{\"id\":\"INBOX\",\"name\":\"INBOX\",\"type\":\"system\"},"
                 "{\"id\":\"UNREAD\",\"name\":\"UNREAD\",\"type\":\"system\"},{\"id\":\"STARRED\",\"name\":\"STARRED\",\"type\":\"system\"},"
                 "{\"id\":\"SENT\",\"name\":\"SENT\",\"type\":\"system\"},{\"id\":\"TRASH\",\"name\":\"TRASH\",\"type\":\"system\"},"
                 "{\"id\":\"SPAM\",\"name\":\"SPAM\",\"type\":\"system\"},{\"id\":\"Label_7\",\"name\":\"Projects\",\"type\":\"user\"},"
                 "{\"id\":\"Label_8\",\"name\":\"Work\",\"type\":\"user\"}]}");
    } else if (strstr(path, "/profile")) {
        net_http(cfd, 200, "{\"historyId\":\"99001\",\"emailAddress\":\"gm@example.org\"}");
    } else if (strstr(path, "/history")) {
        net_http(cfd, 200, "{\"historyId\":\"99002\"}");
    } else {
        net_http(cfd, 200, "{}");
    }
}

static void net_gmail_serve(int cfd, int mode) {
    char buf[8192] = "";
    net_gmail_request(cfd, buf, sizeof(buf));
    char method[16] = "", path[1024] = "";
    sscanf(buf, "%15s %1023s", method, path);
    int get = strcmp(method, "GET") == 0;
    if (mode & NM_REFUSE_WRITE && !get) {
        net_http(cfd, 403, "{\"error\":{\"code\":403,\"message\":\"Mock refuses\",\"status\":\"PERMISSION_DENIED\"}}");
    } else if (get && strstr(path, "/messages/")) {
        net_gmail_message(cfd, path);
    } else if (get) {
        net_gmail_get(cfd, path);
    } else if (strstr(path, "/labels") && strcmp(method, "POST") == 0) {
        net_http(cfd, 200, "{\"id\":\"Label_9\",\"name\":\"Created\"}");
    } else if (strcmp(method, "DELETE") == 0) {
        net_http(cfd, 204, "");
    } else {
        net_http(cfd, 200, "{}");
    }
}

static void net_gmail_run(int lfd, int mode) {
    for (;;) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0 && errno == EINTR) continue;
        if (cfd < 0) break;
        pid_t pid = fork();
        if (pid == 0) {
            close(lfd);
            struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
            setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            net_gmail_serve(cfd, mode);
            close(cfd);
            /* a mock child writes no counters: its code is the test's */
            _exit(0);
        }
        close(cfd);
        int st;
        while (waitpid(-1, &st, WNOHANG) > 0) { /* reap */ }
    }
    /* a mock child writes no counters: its code is the test's */
    _exit(0);
}

/** Starts the Gmail mock and points the client library at it. */
static pid_t net_gmail_start(int mode, int *port) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) return -1;
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(lfd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(lfd, 16) < 0) { close(lfd); return -1; }
    socklen_t len = sizeof(a);
    getsockname(lfd, (struct sockaddr *)&a, &len);
    *port = ntohs(a.sin_port);
    snprintf(g_gm_base, sizeof(g_gm_base), "http://127.0.0.1:%d/gmail/v1/users/me", *port);
    pid_t pid = fork();
    if (pid == 0) net_gmail_run(lfd, mode);
    close(lfd);
    return pid;
}

static char g_url[64];

/** A config that points at the mock; the store is the scratch account of @p user. */
static void net_cfg(Config *c, int port, const char *user) {
    memset(c, 0, sizeof(*c));
    snprintf(g_url, sizeof(g_url), "imaps://127.0.0.1:%d", port);
    c->host = g_url;
    c->user = (char *)user;
    c->pass = "secret";
    c->folder = "INBOX";
    c->ssl_no_verify = 1;
    local_store_init(c->host, c->user);
}

/* The output of a call (stdout and stderr) goes to a file of the scratch directory. */
static int g_so, g_se;
static char g_out[65536];
static void quiet(void) {
    fflush(stdout); fflush(stderr);
    g_so = dup(1); g_se = dup(2);
    int n = open(TP("net-out.txt"), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    dup2(n, 1); dup2(n, 2);
    close(n);
}
static void loud(void) {
    fflush(stdout); fflush(stderr);
    dup2(g_so, 1); dup2(g_se, 2);
    close(g_so); close(g_se);
    g_out[0] = '\0';
    FILE *f = fopen(TP("net-out.txt"), "r");
    if (f) { size_t n = fread(g_out, 1, sizeof(g_out) - 1, f); g_out[n] = '\0'; fclose(f); }
}

/* ── helpers of the tests ─────────────────────────────────────────────── */

#define UID1 "0000000000000001"
#define UID2 "0000000000000002"

/** Runs @p fn(cfg) against a mock started in @p mode, output into g_out. */
typedef int (*NetCall)(const Config *cfg);

static int net_run_call(int mode, const char *home, NetCall fn) {
    test_set_home(TP(home));
    int port = 0;
    pid_t pid = net_start(mode, &port);
    if (pid <= 0) return -1000;
    Config cfg;
    net_cfg(&cfg, port, "nettest@example.org");
    cfg.trash_folder = "Trash";
    cfg.archive_folder = "Archive";
    quiet();
    int rc = fn(&cfg);
    loud();
    net_stop(pid);
    return rc;
}

static int call_move(const Config *c)       { return email_service_move(c, UID1, "INBOX", "Archive"); }
static int call_move_same(const Config *c)  { return email_service_move(c, UID1, "INBOX", "INBOX"); }
static int call_trash(const Config *c)      { return email_service_trash(c, UID1, "INBOX"); }
static int call_trash_perm(const Config *c) { return email_service_trash(c, UID1, "Trash"); }
static int call_archive(const Config *c)    { return email_service_archive(c, UID1, "INBOX"); }
static int call_archive_in(const Config *c) { return email_service_archive(c, UID1, "Archive"); }
static int call_flag_unseen(const Config *c) { return email_service_set_flag(c, UID1, "INBOX", MSG_FLAG_UNSEEN, 1); }
static int call_flag_star(const Config *c)  { return email_service_set_flag(c, UID1, "INBOX", MSG_FLAG_FLAGGED, 1); }
static int call_flag_done(const Config *c)  { return email_service_set_flag(c, UID1, "INBOX", MSG_FLAG_DONE, 0); }
static int call_junk(const Config *c)       { return email_service_mark_junk(c, UID1); }
static int call_notjunk(const Config *c)    { return email_service_mark_notjunk(c, UID1); }
static int call_mkfolder(const Config *c)   { return email_service_create_folder(c, "Projects"); }
static int call_rmfolder(const Config *c)   { return email_service_delete_folder(c, "Projects"); }
static int call_folders(const Config *c)    { return email_service_list_folders(c, 1); }
static int call_folders_flat(const Config *c) { return email_service_list_folders(c, 0); }
static int call_read_raw(const Config *c)   { return email_service_read_raw(c, "INBOX", UID1); }
static int call_read(const Config *c)       { return email_service_read(c, "INBOX", UID1, 0, 24); }
static int call_attach(const Config *c)     { return email_service_list_attachments(c, UID1); }
static int call_answered(const Config *c)   { return email_service_mark_answered(c, "INBOX", UID1); }
static int call_check(const Config *c)      { return email_service_check_credential(c); }
static int call_labels(const Config *c)     { return email_service_list_labels(c); }

static void test_es_net_writes(void) {
    ASSERT(net_run_call(0, "net-move", call_move) == 0, "move: the server accepts");
    ASSERT(strstr(g_out, "moved to 'Archive'") != NULL, "move: the message names its target");
    ASSERT(net_run_call(NM_REFUSE_WRITE, "net-move-no", call_move) == -1, "move: the server refuses");
    ASSERT(strstr(g_out, "could not move") != NULL, "move: the refusal is reported");
    ASSERT(net_run_call(0, "net-move-same", call_move_same) == -1, "move: same folder is refused");
    ASSERT(net_run_call(0, "net-trash", call_trash) == 0, "trash: moved to the trash folder");
    ASSERT(strstr(g_out, "moved to the trash") != NULL, "trash: reported");
    ASSERT(net_run_call(0, "net-trash-perm", call_trash_perm) == 0, "trash: deleted for good in Trash");
    ASSERT(strstr(g_out, "deleted for good") != NULL, "trash: permanent reported");
    ASSERT(net_run_call(NM_REFUSE_WRITE, "net-trash-no", call_trash) == -1, "trash: refused");
    ASSERT(strstr(g_out, "Could not move to the trash") != NULL, "trash: refusal reported");
    ASSERT(net_run_call(0, "net-archive", call_archive) == 0, "archive: moved");
    ASSERT(net_run_call(NM_REFUSE_WRITE, "net-archive-no", call_archive) == -1, "archive: refused");
    ASSERT(net_run_call(0, "net-archive-in", call_archive_in) == 0, "archive: already archived");
    ASSERT(strstr(g_out, "already in") != NULL, "archive: no change reported");
    ASSERT(net_run_call(0, "net-flag1", call_flag_unseen) == 0, "set_flag: unseen");
    ASSERT(net_run_call(0, "net-flag2", call_flag_star) == 0, "set_flag: flagged");
    ASSERT(net_run_call(0, "net-flag3", call_flag_done) == 0, "set_flag: done");
    ASSERT(net_run_call(NM_REFUSE_WRITE, "net-flag4", call_flag_star) == 0, "set_flag: refused is queued");
    (void)net_run_call(0, "net-junk", call_junk);
    (void)net_run_call(0, "net-notjunk", call_notjunk);
    ASSERT(net_run_call(0, "net-mkf", call_mkfolder) == 0, "create_folder");
    ASSERT(net_run_call(NM_REFUSE_WRITE, "net-mkf-no", call_mkfolder) != 0, "create_folder refused");
    ASSERT(net_run_call(0, "net-rmf", call_rmfolder) == 0, "delete_folder");
    ASSERT(net_run_call(NM_REFUSE_WRITE, "net-rmf-no", call_rmfolder) != 0, "delete_folder refused");
    (void)net_run_call(0, "net-answered", call_answered);
}

static void test_es_net_reads(void) {
    ASSERT(net_run_call(0, "net-folders", call_folders) == 0, "folders tree");
    ASSERT(strstr(g_out, "Archive") != NULL, "folders: the server's folder is listed");
    ASSERT(net_run_call(0, "net-folders2", call_folders_flat) == 0, "folders flat");
    ASSERT(net_run_call(0, "net-rawread", call_read_raw) == 0, "read_raw");
    ASSERT(strstr(g_out, "Line 1 of the body of message 1") != NULL, "read_raw: the body is printed");
    ASSERT(net_run_call(0, "net-read", call_read) == 0, "read");
    ASSERT(net_run_call(0, "net-attach", call_attach) == 0, "list_attachments");
    (void)net_run_call(0, "net-check", call_check);
    (void)net_run_call(0, "net-labels", call_labels);
}

/* ── the message list on a pseudo-terminal ───────────────────────────── */

static char g_screen[524288];

/** @p keys behind a pause, in a buffer of this call's own: the program is waiting on a mock while it starts, and what is
 *  typed before it sets the terminal's raw mode is thrown away. */
static const char *net_lead(const char *keys) {
    static char buf[512];
    snprintf(buf, sizeof(buf), "|%s", keys);
    return buf;
}

/** Fills the manifest of @p folder with six messages (UIDs 1 to 6, 1 and 4 unread, 3 flagged). */
static void net_fill_folder(const char *folder) {
    Manifest *m = calloc(1, sizeof(Manifest));
    static const int fl[6] = { MSG_FLAG_UNSEEN, 0, MSG_FLAG_FLAGGED, MSG_FLAG_UNSEEN, MSG_FLAG_ANSWERED, 0 };
    for (int i = 1; i <= 6; i++) {
        char uid[17], from[64], subj[64], date[32];
        snprintf(uid, sizeof(uid), "%016d", i);
        snprintf(from, sizeof(from), "Sender %d <sender%d@example.org>", i, i);
        snprintf(subj, sizeof(subj), "Mock subject %d", i);
        snprintf(date, sizeof(date), "2024-01-0%d 10:00", i);
        manifest_upsert(m, uid, strdup(from), strdup(subj), strdup(date), fl[i - 1]);
    }
    manifest_save(folder, m);
    manifest_free(m);
}

/** Runs the list of @p folder on a terminal that is typed @p keys; returns the list's result. */
static int net_list(const Config *cfg, const char *folder, const char *keys, int all) {
    EmailListOpts o = {0};
    o.folder = folder;
    o.pager = 1;
    o.all = all;
    PtyStdio p;
    if (pty_stdio_begin(&p, 24, 100, keys) != 0) return -99;
    int rc = email_service_list(cfg, &o);
    pty_stdio_end(&p, g_screen, sizeof(g_screen));
    return rc;
}

/** One list session against the mock (online) or the cache alone (cron mode). */
static int net_list_session(int online, int mode, const char *home, const char *keys) {
    test_set_home(TP(home));
    int port = 0;
    pid_t pid = online == 1 ? net_start(mode, &port) : 0;
    Config cfg;
    net_cfg(&cfg, online == 2 ? 1 : port, "listtest@example.org");
    if (online == 0) { snprintf(g_url, sizeof(g_url), "imaps://127.0.0.1:1"); cfg.sync_interval = 1; }
    cfg.trash_folder = "Trash";
    cfg.archive_folder = "Archive";
    net_fill_folder("INBOX");
    /* The program waits on the mock while it starts, which the typist takes for
     * waiting on a key, and what is typed before raw mode is set is thrown away:
     * a pause first lets the startup end. */
    char typed[400];
    snprintf(typed, sizeof(typed), "%s%s", online == 1 ? "|" : "", keys);
    int rc = net_list(&cfg, "INBOX", typed, 1);
    net_stop(pid);
    return rc;
}

static void test_es_net_reader_keys(void) {
    static const char *rd[] = {
        "jk\033[6~\033[5~Gg|v|v|/Line 5\r|nN|?|q|*+!|H|q|q|q", "a|q|q|q", "a|1|q|q|q", "r", "A", "F", "d|y",
        "-|t|q|q|q", "-|m|\r|q|q",
    };


    char keys[256], home[48];
    static const int targets[3] = { 0, 2, 5 };       /* a plain message, the HTML one, the one with an attachment */
    for (int ti = 0; ti < 3; ti++) {
        int target = targets[ti];
        for (size_t i = 0; i < sizeof(rd) / sizeof(rd[0]); i++) {
            if (ti > 0 && i > 2) break;      /* the other messages: the keys that look at them */
            size_t n = 0;
            for (int j = 0; j < target; j++) keys[n++] = 'j';
            snprintf(keys + n, sizeof(keys) - n, "\r|%s", rd[i]);
            snprintf(home, sizeof(home), "net-rd-%d-%zu", target, i);
            ASSERT(net_list_session(1, 0, home, keys) != -99, "the reader ran on a terminal");
            if (target == 0 && i == 0) {
                ASSERT(strstr(g_screen, "Line 1 of the body of message 4") != NULL, "the reader shows the body");
                ASSERT(strstr(g_screen, "Subject: Mock subject 4") != NULL, "the reader shows the headers");
            }
            if (target == 0 && i == 0) {
                snprintf(home, sizeof(home), "net-rdc-%d-%zu", target, i);
                ASSERT(net_list_session(0, 0, home, keys) != -99, "the cached reader ran on a terminal");
                snprintf(home, sizeof(home), "net-rdd-%d-%zu", target, i);
                ASSERT(net_list_session(2, 0, home, keys) != -99, "the reader of an unreachable server ran on a terminal");
            }
        }
    }
}

static void test_es_net_list_keys(void) {
    static const char *seqs[] = {
        "jjkgG\033[B\033[A\033[6~\033[5~ j j x*+!jj*|?|q|-|q|H|q|L|q|/Mock\r|\033|/zzz\r|\033|q",
        "d|y|-|d|y|-|m|\r|q", "c", "r", "F", "A", "U", "l", "\r|j|q|q",
    };


    for (size_t i = 0; i < sizeof(seqs) / sizeof(seqs[0]); i++) {
        char home[40];
        snprintf(home, sizeof(home), "net-list-%zu", i);
        int rc = net_list_session(1, 0, home, seqs[i]);
        ASSERT(rc != -99, "the list ran on a terminal");
        if (i == 8) {
            ASSERT(strstr(g_screen, "6 of 6 message(s) in INBOX (2 unread)") != NULL, "the list says what the server has");
            ASSERT(strstr(g_screen, "Mock subject 4") != NULL, "the list shows the subjects");
        }
        if (i == 0 || i == 1 || i == 8) {
            snprintf(home, sizeof(home), "net-listc-%zu", i);
            rc = net_list_session(0, 0, home, seqs[i]);
            ASSERT(rc != -99, "the cached list ran on a terminal");
        }
        if (i == 0 || i == 8) {
            snprintf(home, sizeof(home), "net-listd-%zu", i);
            rc = net_list_session(2, 0, home, seqs[i]);
            ASSERT(rc != -99, "the list of an unreachable server ran on a terminal");
        }
    }
}

/* ── sync ─────────────────────────────────────────────────────────────── */

/* ── Gmail ────────────────────────────────────────────────────────────── */

static void gm_cfg(Config *c) {
    memset(c, 0, sizeof(*c));
    c->user = "gm@example.org";
    c->gmail_mode = 1;
    c->gmail_refresh_token = "fake";
    c->gmail_test_token = "test_access_token";
    c->gmail_api_base = g_gm_base;
    c->folder = "INBOX";
    local_store_init(NULL, c->user);
}

/* The syncs and every change of a message or label, the server up or down. */
static void net_gmail_changes(Config cfg, int alive, pid_t *pid) {
    quiet();
    int rc = alive == 2 ? 0 : email_service_sync(&cfg, 1);
    int rc2 = alive == 2 ? 0 : email_service_sync(&cfg, 0);
    if (alive == 0) {
        net_stop(*pid);
        *pid = 0;
        local_msg_delete("", g_gids[1]);     /* a message whose body is not cached: the reader must fetch it */
        local_msg_delete("", g_gids[2]);
    }
    int rl = email_service_list_labels(&cfg);
    int rc1 = email_service_create_label(&cfg, "Created");
    int rd = email_service_delete_label(&cfg, "Label_9");
    int rs1 = email_service_set_label(&cfg, g_gids[0], "Label_7", 1);
    int rs2 = email_service_set_label(&cfg, g_gids[0], "Label_7", 0);
    int rf1 = email_service_set_flag(&cfg, g_gids[0], "INBOX", MSG_FLAG_UNSEEN, 0);
    int rf2 = email_service_set_flag(&cfg, g_gids[1], "INBOX", MSG_FLAG_FLAGGED, 1);
    int rm = email_service_move(&cfg, g_gids[1], "INBOX", "Label_7");
    int rar = email_service_archive(&cfg, g_gids[1], "INBOX");
    int rt = email_service_trash(&cfg, g_gids[2], "INBOX");
    int rtp = email_service_trash(&cfg, g_gids[2], "TRASH");
    int rj = email_service_mark_junk(&cfg, g_gids[0]);
    int rnj = email_service_mark_notjunk(&cfg, g_gids[0]);
    loud();
    ASSERT(rc == 0 && rc2 == 0, "gmail: both syncs end well");
    if (alive == 1) ASSERT(rl == 0, "gmail: labels listed");
    if (alive == 1) {
        ASSERT(rc1 == 0 && rd == 0, "gmail: label created and deleted");
        ASSERT(rs1 == 0 && rs2 == 0, "gmail: label added and removed");
        ASSERT(rf1 == 0 && rf2 == 0, "gmail: flags set");
        ASSERT(rm == 0, "gmail: moved");
        ASSERT(rar == 0 && rt == 0 && rtp == 0, "gmail: archive, trash and delete");
    } else {
        ASSERT(rc1 != 0 && rm != 0 && rar != 0 && rt != 0, "gmail down: the changes that need the server fail");
        ASSERT(rf1 == 0 && rf2 == 0, "gmail down: flags are queued");
    }
    (void)rj; (void)rnj;
}

static void net_gmail_lists(void) {
    /* The list and the label browser on a terminal. */
    static const char *seqs[] = {
        "jj|*|+|!|-|q|t|q|t|\r|?|q|q", "d|y|q", "A", "\r|-|q|q|q", "\r|d|y", "\r|j|k|*|+|!|q|q",
    };

    static const char *views[] = { "INBOX", "Label_7", "_trash", "_nolabel" };
    for (size_t v = 0; v < sizeof(views) / sizeof(views[0]); v++) {
        for (size_t i = 0; i < sizeof(seqs) / sizeof(seqs[0]); i++) {
            if (v > 0 && i > 2) continue;
            Config lc;
            gm_cfg(&lc);
            EmailListOpts o = {0};
            o.folder = views[v];
            o.pager = 1;
            o.all = 1;
            PtyStdio pt;
            if (pty_stdio_begin(&pt, 24, 100, net_lead(seqs[i])) != 0) { ASSERT(0, "a terminal"); continue; }
            (void)email_service_list(&lc, &o);
            pty_stdio_end(&pt, g_screen, sizeof(g_screen));
        }
    }
}

static void net_gmail_label_browser(void) {
    static const char *lkeys[] = {
        "q", "jj|q", "kk|\r", "G|g|q", "\033[6~|\033[5~|q", "?|q|q", "-|q|q", "-|\r|q|q", "j|\r", "jjjjjjj|\r",
    };

    for (size_t i = 0; i < sizeof(lkeys) / sizeof(lkeys[0]); i++) {
        Config lc;
        gm_cfg(&lc);
        PtyStdio pt;
        if (pty_stdio_begin(&pt, 24, 100, net_lead(lkeys[i])) != 0) { ASSERT(0, "a terminal"); continue; }
        int up = 0;
        char *sel = email_service_list_labels_interactive(&lc, "INBOX", &up);
        pty_stdio_end(&pt, g_screen, sizeof(g_screen));
        free(sel);
    }
}

static void test_es_net_gmail(int alive) {
    test_set_home(TP(alive == 1 ? "net-gmail" : alive == 0 ? "net-gmail-down" : "net-gmail-never"));
    int port = 0;
    pid_t pid = 0;
    if (alive == 2) {
        gm_offline();
    } else {
        pid = net_gmail_start(0, &port);
        ASSERT(pid > 0, "the Gmail mock starts");
    }
    Config cfg;
    gm_cfg(&cfg);
    net_gmail_changes(cfg, alive, &pid);
    net_gmail_lists();
    net_gmail_label_browser();
    net_stop(pid);
}

/* ── the bulk actions of the list, called on the statics ────────────────── */

/** Three entries and their manifest: an unread, a flagged and a plain message. */
static void bk_entries(MsgEntry e[3], Manifest **m, const char *const uids[3], const char *folder) {
    *m = manifest_load(folder);
    if (!*m) *m = calloc(1, sizeof(Manifest));
    for (int k = 0; k < 3; k++) {
        memset(&e[k], 0, sizeof(e[k]));
        snprintf(e[k].uid, sizeof(e[k].uid), "%s", uids[k]);
        e[k].flags = k == 0 ? MSG_FLAG_UNSEEN : k == 1 ? MSG_FLAG_FLAGGED : 0;
        if (!manifest_find(*m, uids[k]))
            manifest_upsert(*m, uids[k], strdup("a@example.org"), strdup("Subject"), strdup("2026-01-01 10:00"),
                            e[k].flags);
    }
}

static void bk_run(const Config *cfg, emc_client *mc, const char *folder, const char *const uids[3]) {
    const int gmail = cfg->gmail_mode;
    MsgEntry e[3];
    Manifest *m = NULL;
    bk_entries(e, &m, uids, folder);
    int rm[3] = {0}, lb[3] = {0}, rs[3] = {0};
    BulkCtx b = { cfg, mc, m, e, folder, gmail, 0, 0, rm, lb, rs, NULL };
    static const EmailAction acts[] = { EA_STAR, EA_READ, EA_DONE, EA_JUNK, EA_STAR, EA_READ, EA_JUNK,
                                        EA_ARCHIVE, EA_RESTORE, EA_RM_LABEL, EA_DELETE };
    const char *view = gmail ? EKV_LIST_GMAIL : EKV_LIST_IMAP;
    char fb[256];
    for (size_t a = 0; a < sizeof(acts) / sizeof(acts[0]); a++) {
        if (!gmail && (acts[a] == EA_ARCHIVE || acts[a] == EA_RESTORE || acts[a] == EA_RM_LABEL)) continue;
        int tg[3] = { 0, 1, 2 };
        (void)list_act(acts[a], &b, tg, 1, 0, view, 1, fb, sizeof(fb));
        (void)list_act(acts[a], &b, tg, 3, 1, view, 1, fb, sizeof(fb));
    }
    int tg2[1] = { 2 };
    (void)list_act(EA_NONE, &b, tg2, 1, 0, view, 1, fb, sizeof(fb));
    (void)bulk_move(&b, 1, "Archive");
    (void)bulk_move(&b, 2, "Label_7");
    (void)bulk_label(&b, 0, "Label_8", 1);
    (void)bulk_label(&b, 0, "Label_8", 0);
    manifest_free(m);
}

static void test_es_net_bulk(void) {
    /* IMAP: connected, refused, and offline (queued for the next sync) */
    static const int imodes[] = { 0, NM_REFUSE_WRITE };
    for (int k = 0; k < 3; k++) {
        char home[32];
        snprintf(home, sizeof(home), "net-bulk-i%d", k);
        test_set_home(TP(home));
        int port = 0;
        pid_t pid = k < 2 ? net_start(imodes[k], &port) : 0;
        Config cfg;
        net_cfg(&cfg, port, "bulk@example.org");
        cfg.trash_folder = "Trash";
        net_fill_folder("INBOX");
        net_fill_folder("Trash");
        const char *uids[3] = { UID1, UID2, "0000000000000003" };
        emc_client *mc = k < 2 ? make_mail(&cfg) : NULL;
        quiet();
        bk_run(&cfg, mc, "INBOX", uids);
        bk_run(&cfg, mc, "Trash", uids);
        loud();
        if (mc) emc_close(mc);
        net_stop(pid);
    }
    /* Gmail: connected, refused, offline; in the inbox, a label, the trash and the archive */
    static const int gmodes[] = { 0, NM_REFUSE_WRITE };
    for (int k = 0; k < 3; k++) {
        char home[32];
        snprintf(home, sizeof(home), "net-bulk-g%d", k);
        test_set_home(TP(home));
        int port = 0;
        pid_t pid = 0;
        if (k < 2) pid = net_gmail_start(gmodes[k], &port);
        else {
            gm_offline();
        }
        Config cfg;
        gm_cfg(&cfg);
        for (int j = 0; j < 3; j++) {
            char hdr[256];
            snprintf(hdr, sizeof(hdr), "sender%d@example.org\tMock subject %d\t2026-01-0%d 10:00\tINBOX,Label_7\t0", j, j, j + 1);
            label_idx_add("INBOX", g_gids[j]);
            label_idx_add("Label_7", g_gids[j]);
            local_hdr_save("", g_gids[j], hdr, strlen(hdr));
        }
        emc_client *mc = k < 2 ? make_mail(&cfg) : NULL;
        quiet();
        static const char *const views[] = { "INBOX", "Label_7", "_trash", "_nolabel" };
        for (size_t v = 0; v < 4; v++) bk_run(&cfg, mc, views[v], g_gids);
        loud();
        if (mc) emc_close(mc);
        net_stop(pid);
    }
}

/* ── small statics and the reader's one-shot paths ─────────────────────── */

static long long fk_advance_ms(void *ctx) { return *(long long *)ctx += 20; }
static int fk_key_waits(void) { return 1; }

static void test_es_net_small_status(void) {
    char sts[8];
    list_sts_plain(MSG_FLAG_PHISHING | MSG_FLAG_FLAGGED | MSG_FLAG_DONE | MSG_FLAG_ATTACH | MSG_FLAG_FORWARDED | MSG_FLAG_DMARC_FAIL, sts);
    ASSERT(strcmp(sts, "P*DAFx") == 0, "list_sts_plain: phishing, starred, done, attachment, forwarded, dmarc fail");
    list_sts_plain(MSG_FLAG_JUNK | MSG_FLAG_ANSWERED | MSG_FLAG_DMARC_PASS, sts);
    ASSERT(strcmp(sts, "J---Rv") == 0, "list_sts_plain: junk, answered, dmarc pass");
    list_sts_plain(MSG_FLAG_UNSEEN, sts);
    ASSERT(strcmp(sts, "N-----") == 0, "list_sts_plain: unread");
}

/* Three cached messages in INBOX and Other of one account. */
static void net_small_store(void) {
    test_set_home(TP("net-small"));
    local_store_init("imaps://small.example.org", "small@example.org");
    for (int k = 1; k <= 3; k++) {
        char uid[17], raw[128];
        snprintf(uid, sizeof(uid), "%016d", k);
        snprintf(raw, sizeof(raw), "Subject: s\r\n\r\nthe %s body\r\n", k == 2 ? "needle" : "plain");
        local_msg_save("INBOX", uid, raw, strlen(raw));
        local_msg_save("Other", uid, raw, strlen(raw));
    }
    net_fill_folder("INBOX");
    net_fill_folder("Other");
}

static void test_es_net_small_body_search(void) {
    net_small_store();
    MsgEntry me[3];
    memset(me, 0, sizeof(me));
    for (int k = 0; k < 3; k++) snprintf(me[k].uid, sizeof(me[k].uid), "%016d", k + 1);
    Config sc = {0};
    sc.host = "imaps://small.example.org";
    sc.user = "small@example.org";
    int fe[3], fc = 0, pos = 0;
    ASSERT(list_filter_body_step(me, 3, &sc, "INBOX", "needle", &pos, fe, &fc, 1000, NULL) == 1 && fc == 1,
           "body search: the one message with the word is found");
    pos = 0; fc = 0;
    /* a fake clock on which every message takes 20 ms */
    long long fake_ms = 0;
    const ClockSource step_clock = { fk_advance_ms, fk_advance_ms, &fake_ms };
    clock_set_source(&step_clock);
    ASSERT(list_filter_body_step(me, 3, &sc, "INBOX", "plain", &pos, fe, &fc, 30, NULL) == 0 && pos == 2,
           "body search: a spent budget stops the slice");
    clock_set_source(NULL);
    pos = 0; fc = 0;
    ASSERT(list_filter_body_step(me, 3, &sc, "INBOX", "plain", &pos, fe, &fc, 1000, fk_key_waits) == 0
           && pos == 1, "body search: a waiting key ends the slice");
    sc.gmail_mode = 1;
    pos = 0; fc = 0;
    (void)list_filter_body_step(me, 3, &sc, "INBOX", "needle", &pos, fe, &fc, 1000, NULL);
}

static void test_es_net_small_resolve_folder(void) {
    net_small_store();
    /* a UID held by two folders */
    int fatal = 0;
    char *f1 = resolve_folder_for_uid("0000000000000002", "Other", &fatal);
    ASSERT(f1 && strcmp(f1, "Other") == 0 && !fatal, "resolve_folder: the preferred copy wins");
    free(f1);
    f1 = resolve_folder_for_uid("0000000000000002", NULL, &fatal);
    ASSERT(f1 == NULL && fatal, "resolve_folder: an ambiguous UID is fatal");
    f1 = resolve_folder_for_uid("0000000000000002", "Nowhere", &fatal);
    ASSERT(f1 == NULL && fatal, "resolve_folder: no copy in the preferred folder is fatal");
}

static void net_small_reader_keys(const Config *icp) {
    static const char *rk[] = { "q", "\033[B|\033[6~|q", "\033|q", "j|j|\033[5~|q" };
    for (int k = 0; k < 4; k++) {
        PtyStdio pt;
        if (pty_stdio_begin(&pt, 24, 100, rk[k]) != 0) { ASSERT(0, "a terminal"); continue; }
        (void)email_service_read(icp, "INBOX", k % 2 ? UID2 : UID1, 1, 24);
        pty_stdio_end(&pt, g_screen, sizeof(g_screen));
        if (pty_stdio_begin(&pt, 24, 100, rk[k]) != 0) { ASSERT(0, "a terminal"); continue; }
        int esc = 0;
        char *fo = NULL;
        (void)email_service_show_embedded(icp, "INBOX", k % 2 ? UID2 : UID1, 24, &esc, &fo);
        free(fo);
        pty_stdio_end(&pt, g_screen, sizeof(g_screen));
    }
}

/* the reader's one-shot paths, against the IMAP mock */
static void test_es_net_small_reader(void) {
    test_set_home(TP("net-small-r"));
    int p2 = 0;
    pid_t sp = net_start(0, &p2);
    Config ic;
    net_cfg(&ic, p2, "small-r@example.org");
    net_fill_folder("INBOX");
    quiet();
    (void)email_service_read(&ic, "INBOX", UID2, 0, 24);     /* the message with an attachment */
    (void)email_service_list_attachments(&ic, UID2);
    (void)email_service_save_attachment(&ic, UID2, "hello.txt", TP("net-small-r/saved.txt"));
    (void)email_service_save_attachment(&ic, UID2, "nofile.txt", TP("net-small-r/saved2.txt"));
    loud();
    ASSERT(email_service_mark_answered(&ic, "INBOX", UID1) == 0, "mark_answered: a cached message");
    ASSERT(email_service_mark_answered(&ic, "INBOX", "0000000000000abc") == -1, "mark_answered: not cached");
    net_small_reader_keys(&ic);
    ASSERT(email_service_show_embedded(&ic, "INBOX", "0000000000000abc", 24, NULL, NULL) == -1,
           "show_embedded: a message that is not there");
    ASSERT(email_service_show_embedded(&ic, "INBOX", "", 24, NULL, NULL) == -1, "show_embedded: no UID");
    net_stop(sp);
}

/* Three messages in every Gmail label index, and the change of a label. */
static void test_es_net_small_gmail_labels(void) {
    /* the Gmail label indexes and the label change */
    test_set_home(TP("net-small-g"));
    int port = 0;
    pid_t pid = net_gmail_start(0, &port);
    Config gc;
    gm_cfg(&gc);
    char *names[4] = { "INBOX", "TRASH", "SPAM", "Label_7" };
    for (int k = 0; k < 3; k++) {
        label_idx_add("INBOX", g_gids[k]);
        label_idx_add("UNREAD", g_gids[k]);
        label_idx_add("STARRED", g_gids[k]);
        label_idx_add("_trash", g_gids[k]);
        label_idx_add("_spam", g_gids[k]);
    }
    FolderStatus *fs = fetch_all_folder_statuses(&gc, names, 4);
    ASSERT(fs && fs[0].messages == 3 && fs[0].unseen == 3, "folder statuses: Gmail counts come from the indexes");
    ASSERT(fs && fs[1].messages == 3 && fs[2].messages == 3, "folder statuses: TRASH and SPAM read the underscore indexes");
    free(fs);
    emc_client *mc = make_mail(&gc);
    quiet();
    apply_label_change(&gc, mc, g_gids[0], "Label_7", 1);     /* an untrash: leaves the trash index */
    apply_label_change(&gc, mc, g_gids[0], "Label_7", 0);
    apply_label_change(&gc, mc, g_gids[1], "STARRED", 1);
    apply_label_change(&gc, mc, g_gids[1], "UNREAD", 0);
    apply_label_change(&gc, NULL, g_gids[2], "Label_8", 1);
    loud();
    ASSERT(label_idx_contains("_trash", g_gids[0]) <= 0, "apply_label_change: adding a label takes the message out of the trash");
    if (mc) emc_close(mc);
    net_stop(pid);
}

/* the label picker: toggle the first entry and confirm, then cancel */
static void test_es_net_small_label_picker(void) {
    test_set_home(TP("net-small-p"));
    int port = 0;
    pid_t pid = net_gmail_start(0, &port);
    Config gc;
    gm_cfg(&gc);
    for (int k = 0; k < 3; k++) label_idx_add("INBOX", g_gids[k]);
    emc_client *mc = make_mail(&gc);
    static const char *pk[] = { " |\r", "j| |\r", "\033|q" };
    for (int k = 0; k < 3; k++) {
        char fb[200] = "";
        PtyStdio pt;
        if (pty_stdio_begin(&pt, 24, 100, pk[k]) != 0) { ASSERT(0, "a terminal"); continue; }
        show_label_picker(&gc, mc, g_gids[1], fb, sizeof(fb));
        pty_stdio_end(&pt, g_screen, sizeof(g_screen));
    }
    if (mc) emc_close(mc);
    net_stop(pid);
}

/* ── the rules over the cached messages ───────────────────────────────── */

static int rs_count_cb(const RuleScanMsg *m, void *ctx) {
    (void)m;
    (*(int *)ctx)++;
    return *(int *)ctx >= 3;       /* stops after three: the scan's stop path */
}

static void rs_write_rules(const char *account, const char *when, const char *add, const char *rm) {
    MailRules rules;
    memset(&rules, 0, sizeof(rules));
    MailRule r;
    memset(&r, 0, sizeof(r));
    r.name = (char *)"Mock rule";
    r.when = (char *)when;
    r.then_add_label[0] = (char *)add;
    r.then_add_count = 1;
    if (rm) { r.then_rm_label[0] = (char *)rm; r.then_rm_count = 1; }
    rules.rules = &r;
    rules.count = 1;
    rules.cap = 1;
    mail_rules_save(account, &rules);
}

static long long fk_fixed_ms(void *ctx) { return *(long long *)ctx; }

/* An account with three cached messages and one rule over them. */
static void rs_account(const char *acc, int gm) {
    test_set_home(TP(gm ? "net-rules-g" : "net-rules-i"));
    Config c = {0};
    c.host = gm ? NULL : "imaps://no.such.host.invalid";
    c.user = (char *)acc;
    c.pass = "x";
    c.folder = "INBOX";
    c.gmail_mode = gm;
    c.gmail_refresh_token = gm ? "fake" : NULL;
    config_save_account(&c);
    local_store_init(c.host, c.user);
    if (gm) {
        for (int k = 0; k < 3; k++) {
            char hdr[256];
            snprintf(hdr, sizeof(hdr), "sender%d@example.org\tMock subject %d\t2026-01-0%d 10:00\tINBOX,Label_7\t0",
                     k, k, k + 1);
            label_idx_add("INBOX", g_gids[k]);
            local_hdr_save("", g_gids[k], hdr, strlen(hdr));
        }
    } else {
        net_fill_folder("INBOX");
        FILE *f = fopen(TP(gm ? "x" : "net-rules-i/.local/share/email-cli/accounts/rules-imap@example.org/applied_labels.tsv"), "w");
        if (f) { fprintf(f, "%s\tAlpha,Beta\n%s\tAlpha\n", "0000000000000001", "0000000000000002"); fclose(f); }
    }
    rs_write_rules(acc, "from:*example.org", "Matched", "INBOX");
}

/* Scan, preview, known labels and statistics of the rules of @p acc. */
static void rs_check_scan(const char *acc) {
    int seen = 0;
    ASSERT(email_service_rules_scan(acc, rs_count_cb, &seen) >= 1, "rules_scan: messages are seen");
    ASSERT(email_service_rules_scan("nobody@example.org", rs_count_cb, &seen) == -1, "rules_scan: no such account");
    int total = 0, count = 0;
    RulePreviewMsg first[4];
    ASSERT(email_service_rules_preview(acc, "from:*sender*", &total, &count, first, 4) == 0, "rules_preview");
    ASSERT(total >= 1 && count >= 1, "rules_preview: the cached messages match");
    ASSERT(email_service_rules_preview(acc, "from:*sender*", &total, &count, first, 1) == 0, "rules_preview: max 1");
    ASSERT(email_service_rules_preview(acc, "from:(", &total, &count, first, 4) == -1, "rules_preview: a bad condition");
    int nl = 0;
    char **labels = email_service_rules_known_labels(acc, &nl);
    for (int k = 0; k < nl; k++) free(labels[k]);
    free(labels);
    RuleStat stats[1];
    MailRules *rl = mail_rules_load(acc);
    ASSERT(rl && email_service_rules_stats(acc, rl, stats) == 0, "rules_stats");
    mail_rules_free(rl);
}

/* The age of a message against a fixed now (a Gmail account). */
static void rs_check_age(const char *acc) {
    int total = 0, count = 0;
    RulePreviewMsg first[4];
    RuleStat stats[1];
    /* a fixed now: the three messages are 10, 9 and 8 days old */
    struct tm at = { .tm_year = 126, .tm_mon = 0, .tm_mday = 11,
                     .tm_hour = 12, .tm_isdst = -1 };
    long long at_ms = (long long)mktime(&at) * 1000;
    const ClockSource fixed = { fk_fixed_ms, fk_fixed_ms, &at_ms };
    for (int k = 0; k < 3; k++) {          /* the age comes from the message */
        char raw[160];
        snprintf(raw, sizeof(raw), "Date: %d Jan 2026 10:00:00 +0000\r\n"
                 "From: sender%d@example.org\r\n\r\nbody\r\n", k + 1, k);
        local_msg_save("", g_gids[k], raw, strlen(raw));
    }
    clock_set_source(&fixed);
    ASSERT(email_service_rules_preview(acc, "age-gt:8", &total, &count, first, 4) == 0
           && total == 3 && count == 2, "rules_preview: age at a fixed now");
    rs_write_rules(acc, "age-gt:9", "Old", NULL);
    MailRules *aged = mail_rules_load(acc);
    ASSERT(aged && email_service_rules_stats(acc, aged, stats) == 0
           && stats[0].matches == 1, "rules_stats: age at a fixed now");
    mail_rules_free(aged);
    clock_set_source(NULL);
    rs_write_rules(acc, "from:*example.org", "Matched", "INBOX");
}

/* Apply for real, then ask why each message matched. */
static void rs_check_apply(const char *acc, int gm) {
    char *out = NULL;
    size_t outn = 0;
    /* apply for real, then ask why */
    FILE *mem = open_memstream(&out, &outn);
    ASSERT(mem != NULL, "a memory stream");
    if (!mem) return;
    int ap = email_service_apply_rules_to(mem, acc, 0, 1);
    fclose(mem);
    free(out);
    ASSERT(ap >= 0, "apply_rules_to: ends");
    const char *keys[] = { gm ? g_gids[0] : "0000000000000001", gm ? g_gids[0] : "1", "<mock1@example.org>", "nosuchmessage" };
    for (int k = 0; k < 4; k++) {
        out = NULL;
        mem = open_memstream(&out, &outn);
        (void)email_service_rules_test(mem, acc, keys[k]);
        fclose(mem);
        free(out);
    }
}

/* A sender's escape sequences never reach the terminal (EMAIL-355); only the
 * Gmail cache keeps the raw bytes, the manifest is cleaned when it is saved. */
static void rs_check_forged(const char *acc) {
    char *out = NULL;
    size_t outn = 0;
    FILE *mem;
    char hdr[256];
    snprintf(hdr, sizeof(hdr), "%s\t%s\t2026-01-01 10:00\tINBOX\t0", "ev\033[2Jil@example.org",
             "Urgent\033]52;c;eA==\a\xc2\x9b" "2J");
    local_hdr_save("", g_gids[0], hdr, strlen(hdr));
    out = NULL;
    mem = open_memstream(&out, &outn);
    ASSERT(mem != NULL, "a memory stream");
    if (!mem) return;
    int found = email_service_rules_test(mem, acc, g_gids[0]);
    fclose(mem);
    ASSERT(found == 0 && out && strstr(out, "ev?[2Jil@example.org") &&
           strstr(out, "Urgent?]52;c;eA==??2J") && !strchr(out, '\033') && !strchr(out, '\a') &&
           !strstr(out, "\xc2\x9b"), "rules_test: From and Subject are filtered");
    free(out);
}

/* Revert, then a second apply without the dry run. */
static void rs_check_revert(const char *acc) {
    char *out = NULL;
    size_t outn = 0;
    FILE *mem;
    out = NULL;
    mem = open_memstream(&out, &outn);
    (void)email_service_rules_revert(mem, acc);
    fclose(mem);
    free(out);
    /* a second apply and a revert to the first state */
    out = NULL;
    mem = open_memstream(&out, &outn);
    (void)email_service_apply_rules_to(mem, acc, 1, 0);
    fclose(mem);
    free(out);
}

static void test_es_net_rules(void) {
    const char *accounts[2] = { "rules-imap@example.org", "rules-gmail@example.org" };
    for (int gm = 0; gm < 2; gm++) {
        const char *acc = accounts[gm];
        rs_account(acc, gm);
        rs_check_scan(acc);
        if (gm) rs_check_age(acc);
        rs_check_apply(acc, gm);
        if (gm) rs_check_forged(acc);
        rs_check_revert(acc);
        config_delete_account(acc);
    }
    local_store_init("imaps://test.example.com", "testuser");
}

static void test_es_net_folders_keys(void) {
    static const char *fkeys[] = {
        "q", "jj|q", "kk|\r", "G|g|q", "t|q", "t|j|\r", "l|h|q", "?|q|q", "-|q|q", "-|\r|q", "jjj|\r", "c",
    };

    for (size_t i = 0; i < sizeof(fkeys) / sizeof(fkeys[0]); i++) {
        char home[48];
        snprintf(home, sizeof(home), "net-fold-%zu", i);
        test_set_home(TP(home));
        int port = 0;
        pid_t pid = net_start(0, &port);
        Config cfg;
        net_cfg(&cfg, port, "foldtest@example.org");
        PtyStdio pt;
        if (pty_stdio_begin(&pt, 24, 100, net_lead(fkeys[i])) != 0) { ASSERT(0, "a terminal"); net_stop(pid); continue; }
        int up = 0;
        char *sel = email_service_list_folders_interactive(&cfg, "INBOX", &up);
        pty_stdio_end(&pt, g_screen, sizeof(g_screen));
        free(sel);
        net_stop(pid);
    }
}

static void rs_write_rules(const char *account, const char *when, const char *add, const char *rm);
static void gm_cfg(Config *c);

static void test_es_net_sync(void) {
    test_set_home(TP("net-sync"));
    int port = 0;
    pid_t pid = net_start(0, &port);
    ASSERT(pid > 0, "the mock starts");
    Config cfg;
    net_cfg(&cfg, port, "synctest@example.org");
    cfg.trash_folder = "Trash";
    /* a rule that marks what arrives as junk, queued uploads, moves and flags */
    rs_write_rules("synctest@example.org", "from:*example.org", "_junk", NULL);
    const char *draft = "From: me@example.org\nTo: you@example.org\nSubject: Queued\n\nBody\n";
    local_save_outgoing("Sent", draft, strlen(draft));
    local_pending_append_add("Sent", "0000000000000999");      /* its message is gone: dropped */
    local_pending_move_add("INBOX", UID1, "Archive");
    local_pending_flag_add("INBOX", UID2, "\\Flagged", 1);
    quiet();
    int rc = email_service_sync(&cfg, 0);
    int rc2 = email_service_sync(&cfg, 0);      /* second run: saved state, up to date */
    FolderSyncState st = { 7, 5 };               /* an older mod-sequence: the incremental path */
    local_sync_state_save("INBOX", &st);
    Manifest *m = manifest_load("INBOX");
    if (m) { manifest_remove(m, "0000000000000006"); manifest_save("INBOX", m); manifest_free(m); }
    local_msg_delete("INBOX", "0000000000000006");
    int rc3 = email_service_sync(&cfg, 0);
    FolderSyncState st2 = { 99, 10 };            /* another UIDVALIDITY: a full resync */
    local_sync_state_save("INBOX", &st2);
    int rc4 = email_service_sync(&cfg, 0);
    int rc5 = email_service_sync(&cfg, 1);      /* forced reconcile */
    local_pending_move_add("INBOX", UID1, "Archive");
    local_pending_append_add("Sent", "0000000000000998");
    loud();
    ASSERT(rc == 0 && rc2 == 0 && rc3 == 0 && rc4 == 0 && rc5 == 0, "the syncs end well");
    Manifest *synced = manifest_load("INBOX");
    ASSERT(synced && synced->count == 6, "sync: the six messages of the server are in the manifest");
    ManifestEntry *se = synced ? manifest_find(synced, "0000000000000003") : NULL;
    ASSERT(se && (se->flags & MSG_FLAG_FLAGGED), "sync: the flagged message keeps its flag");
    manifest_free(synced);
    ASSERT(local_msg_exists("INBOX", "0000000000000002"), "sync: a message body is cached");
    net_stop(pid);

    /* the server refuses what is queued, then has nothing, then no folder */
    static const int modes[] = { NM_REFUSE_WRITE, NM_EMPTY, NM_NO_FOLDERS };
    for (int k = 0; k < 3; k++) {
        char home[32];
        snprintf(home, sizeof(home), "net-sync-%d", k);
        test_set_home(TP(home));
        pid = net_start(modes[k], &port);
        net_cfg(&cfg, port, "synctest2@example.org");
        local_save_outgoing("Sent", draft, strlen(draft));
        local_pending_move_add("INBOX", UID1, "Archive");
        FolderSyncState es = { 7, 5 };
        local_sync_state_save("INBOX", &es);
        quiet();
        int r = email_service_sync(&cfg, 0);
        loud();
        if (k == 2) ASSERT(r == -1, "no folder list: the sync fails");
        if (k == 0) ASSERT(strstr(g_out, "stays queued") != NULL, "a refused move stays queued and is said so");
        net_stop(pid);
    }
    /* a Gmail sync with the server down */
    test_set_home(TP("net-sync-g"));
    gm_offline();
    Config gc;
    gm_cfg(&gc);
    quiet();
    (void)email_service_sync(&gc, 0);
    loud();
}

/* One sync of the account "refusals@example.org" against a mock in @p mode. */
static int net_sync_in(int mode, const char *home, int fresh) {
    if (fresh) test_set_home(TP(home));
    int port = 0;
    pid_t pid = net_start(mode, &port);
    if (pid <= 0) return -1000;
    Config cfg;
    net_cfg(&cfg, port, "refusals@example.org");
    quiet();
    int rc = email_service_sync(&cfg, 0);
    loud();
    net_stop(pid);
    return rc;
}

/* What the server refuses in a sync stays queued or unknown (EMAIL-343). */
static void test_es_net_sync_refusals(void) {
    /* a refused STORE: only that change stays queued */
    test_set_home(TP("net-sync-r1"));
    local_store_init("imaps://127.0.0.1:1", "refusals@example.org");
    local_pending_flag_add("INBOX", UID1, "\\Seen", 1);
    local_pending_flag_add("INBOX", UID2, "\\Flagged", 1);
    ASSERT(net_sync_in(NM_REFUSE_UID2, "net-sync-r1", 0) == -1, "refused STORE: the sync fails");
    int n = 0;
    PendingFlag *q = local_pending_flag_load("INBOX", &n);
    ASSERT(q && n == 1 && strcmp(q[0].uid, UID2) == 0 && strcmp(q[0].flag_name, "\\Flagged") == 0,
           "refused STORE: the refused change stays queued, the other is gone");
    free(q);
    ASSERT(strstr(g_out, "\\Flagged on message " UID2) && strstr(g_out, "mock refuses")
           && strstr(g_out, "stays queued"), "refused STORE: said with the server's words");

    /* a refused CHANGEDSINCE: the saved mod-sequence is not moved on */
    FolderSyncState st = { 7, 5 };
    local_sync_state_save("INBOX", &st);
    ASSERT(net_sync_in(NM_REFUSE_FLAGQ, "net-sync-r1", 0) == -1, "refused CHANGEDSINCE: the sync fails");
    FolderSyncState got = { 0, 0 };
    ASSERT(local_sync_state_load("INBOX", &got) == 0 && got.uidvalidity == 7 && got.highestmodseq == 5,
           "refused CHANGEDSINCE: the saved state stays, so the next sync asks again");
    ASSERT(strstr(g_out, "could not be fetched") && strstr(g_out, "mock refuses"),
           "refused CHANGEDSINCE: said with the server's words");
    ASSERT(net_sync_in(0, "net-sync-r1", 0) == 0 && local_sync_state_load("INBOX", &got) == 0
           && got.highestmodseq == 10, "answered CHANGEDSINCE: the state moves on");

    /* a refused SEARCH FLAGGED: the stored star stays */
    Manifest *m = manifest_load("INBOX");
    ManifestEntry *e3 = m ? manifest_find(m, "0000000000000003") : NULL;
    ASSERT(e3 && (e3->flags & MSG_FLAG_FLAGGED), "refused SEARCH: message 3 is starred first");
    manifest_free(m);
    char state[PATH_MAX];
    snprintf(state, sizeof(state), "%s/email-cli/accounts/refusals@example.org/sync_state/INBOX.tsv",
             getenv("XDG_DATA_HOME"));
    ASSERT(unlink(state) == 0, "refused SEARCH: no saved state, the full path");
    ASSERT(net_sync_in(NM_REFUSE_FLAGQ, "net-sync-r1", 0) == -1, "refused SEARCH: the sync fails");
    m = manifest_load("INBOX");
    e3 = m ? manifest_find(m, "0000000000000003") : NULL;
    ASSERT(e3 && (e3->flags & MSG_FLAG_FLAGGED), "refused SEARCH: the stored star stays");
    manifest_free(m);
    ASSERT(local_sync_state_load("INBOX", &got) == -1, "refused SEARCH: no state is saved");
    ASSERT(strstr(g_out, "search of the flagged messages of INBOX failed") && strstr(g_out, "mock refuses"),
           "refused SEARCH: said with the server's words");
}

/* A background push the Gmail server refuses is noted and queued (EMAIL-343). */
static void test_es_net_push_refused(void) {
    test_set_home(TP("net-push-r"));
    int port = 0;
    pid_t pid = net_gmail_start(NM_REFUSE_WRITE, &port);
    ASSERT(pid > 0, "push: the Gmail mock starts");
    Config cfg;
    gm_cfg(&cfg);
    fk_begin();
    fk.run_work = 1;
    notice_log_reset();
    char err[256] = "";
    quiet();
    int rc = push_background(&fk_port, &(PushRequest){ &cfg, g_gids[0], NULL, 1 }, err, sizeof(err));
    loud();
    fk_end();
    net_stop(pid);
    const NoticeEntry *e = notice_log_entry(0);
    if (!(e && strstr(e->text, "Mock refuses")))   /* the observed value, for the failure */
        printf("  push: %d errors, first notice: %s\n", notice_log_errors(), e ? e->text : "(none)");
    ASSERT(rc == 0 && fk.works == 1, "push: one background request, run at once");
    ASSERT(notice_log_errors() == 1 && e && strstr(e->text, "Server refused the junk mark of message")
           && strstr(e->text, g_gids[0]) && strstr(e->text, "Mock refuses"),
           "push: the refusal is in the notice log with the server's words");
    int n = 0;
    PendingLabel *q = local_pending_label_load(&n);
    ASSERT(q && n == 2 && strcmp(q[0].label, "SPAM") == 0 && q[0].add == 1
           && strcmp(q[1].label, "INBOX") == 0 && q[1].add == 0,
           "push: the refused junk mark is queued for the sync");
    free(q);
    notice_log_reset();
}

void test_email_service_net(void) {
    const char *home = getenv("HOME");
    char saved[PATH_MAX];
    snprintf(saved, sizeof(saved), "%s", home ? home : "");
    test_es_net_sync();
    test_es_net_writes();
    test_es_net_reads();
    test_es_net_list_keys();
    test_es_net_reader_keys();
    test_es_net_gmail(1);
    test_es_net_gmail(0);
    test_es_net_gmail(2);
    test_es_net_bulk();
    RUN_TEST(test_es_net_small_status);
    RUN_TEST(test_es_net_small_body_search);
    RUN_TEST(test_es_net_small_resolve_folder);
    RUN_TEST(test_es_net_small_reader);
    RUN_TEST(test_es_net_small_gmail_labels);
    RUN_TEST(test_es_net_small_label_picker);
    test_es_net_rules();
    test_es_net_folders_keys();
    test_es_net_sync_refusals();
    test_es_net_push_refused();
    test_set_home(saved);
}
