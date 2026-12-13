/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Peter Csaszar (Császár Péter) */
/* Created: 2026-12-13 */
/* Regression test of the security finding EMAIL-346: bounds of the Gmail requests. */
/*
 * CWE-787; policies/security-testing-model.md, "The proof of concept becomes a test".
 *
 * The proof: gmail_modify_labels() built its body in a heap buffer of
 * 256 + 80 per label and added up the snprintf results, so a label of 340
 * bytes moved the offset past the buffer and the next snprintf wrote after
 * the heap block (ASan: heap-buffer-overflow WRITE).  A '"' in a label went
 * into the JSON as it was.  note_failure() added snprintf results into the
 * 512-byte error text the same way: a long endpoint and a refusal with
 * long fields wrote the hint past the client.
 *
 * Each test sends the request to a one-connection mock in a forked child that
 * hands the received body back through a pipe, and checks the exact body.
 * Without the fix the unit runner (built with ASan) stops at the overflow.
 */
#include "test_helpers.h"
#include "test_scratch.h"
#include "gmail_client.h"
#include "config.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#ifdef ENABLE_GCOV
extern void __gcov_dump(void);
#  define GCOV_FLUSH() __gcov_dump()
#else
#  define GCOV_FLUSH() ((void)0)
#endif

/* ── One-connection mock that returns the request body ─────────────── */

typedef struct {
    pid_t pid;
    int   port;
    int   body_fd;   /* read end: the body the mock received */
} BodyMock;

static int write_all(int fd, const char *p, size_t n) {
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

/* The child: accept one request, send its body into @p out, answer. */
static void body_mock_serve(int lfd, int out, int status, const char *reply) {
    int cfd = accept(lfd, NULL, NULL);
    if (cfd >= 0) {
        struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        size_t cap = 65536, len = 0;
        char *buf = malloc(cap);
        char *hdr_end = NULL;
        size_t want = 0;
        while (buf && len + 1 < cap) {
            ssize_t r = read(cfd, buf + len, cap - len - 1);
            if (r <= 0) break;
            len += (size_t)r;
            buf[len] = '\0';
            if (!hdr_end && (hdr_end = strstr(buf, "\r\n\r\n")) != NULL) {
                const char *cl = strcasestr(buf, "Content-Length:");
                want = cl && cl < hdr_end ? (size_t)strtoul(cl + 15, NULL, 10) : 0;
            }
            if (hdr_end && len - (size_t)(hdr_end + 4 - buf) >= want) break;
        }
        if (buf && hdr_end) {
            const char *body = hdr_end + 4;
            (void)write_all(out, body, len - (size_t)(body - buf));
        }
        free(buf);
        char head[256];
        size_t rlen = reply ? strlen(reply) : 0;
        snprintf(head, sizeof(head),
                 "HTTP/1.1 %d X\r\nContent-Type: application/json\r\n"
                 "Content-Length: %zu\r\nConnection: close\r\n\r\n", status, rlen);
        (void)write_all(cfd, head, strlen(head));
        if (rlen) (void)write_all(cfd, reply, rlen);
        close(cfd);
    }
    close(out);
    close(lfd);
    GCOV_FLUSH();
    _exit(0);
}

static int body_mock_start(BodyMock *m, int status, const char *reply) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) return -1;
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct timeval acc = {.tv_sec = 3, .tv_usec = 0};
    setsockopt(lfd, SOL_SOCKET, SO_RCVTIMEO, &acc, sizeof(acc));
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t al = sizeof(a);
    int p[2];
    if (bind(lfd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(lfd, 1) < 0 ||
        getsockname(lfd, (struct sockaddr *)&a, &al) < 0 || pipe(p) < 0) {
        close(lfd);
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) { close(lfd); close(p[0]); close(p[1]); return -1; }
    if (pid == 0) { close(p[0]); body_mock_serve(lfd, p[1], status, reply); }
    close(lfd);
    close(p[1]);
    m->pid = pid;
    m->port = ntohs(a.sin_port);
    m->body_fd = p[0];
    return 0;
}

/* The body the mock received (heap, caller frees); reaps the mock. */
static char *body_mock_finish(BodyMock *m) {
    size_t cap = 65536, len = 0;
    char *out = malloc(cap);
    while (out && len + 1 < cap) {
        ssize_t r = read(m->body_fd, out + len, cap - len - 1);
        if (r <= 0) break;
        len += (size_t)r;
    }
    if (out) out[len] = '\0';
    close(m->body_fd);
    (void)test_wait_child(m->pid, NULL, 5000);
    return out;
}

static GmailClient *client_at(int port, Config *cfg) {
    char base[128];
    snprintf(base, sizeof(base), "http://127.0.0.1:%d/gmail/v1/users/me", port);
    setenv("GMAIL_TEST_TOKEN", "test_access_token_12345", 1);
    setenv("GMAIL_API_BASE_URL", base, 1);
    memset(cfg, 0, sizeof(*cfg));
    cfg->gmail_mode = 1;
    cfg->gmail_refresh_token = "fake_refresh_token";
    return gmail_connect(cfg);
}

static void restore_env(void) {
    unsetenv("GMAIL_TEST_TOKEN");
    unsetenv("GMAIL_API_BASE_URL");
}

/* ── The proofs ──────────────────────────────────────────────────── */

/* A 340-byte label (the probe of the finding) reaches the server whole. */
static void test_modify_long_label(void) {
    char label[341];
    memset(label, 'A', 340);
    label[340] = '\0';
    char expect[512];
    snprintf(expect, sizeof(expect), "{\"addLabelIds\":[\"%s\"],\"removeLabelIds\":[\"UNREAD\"]}", label);

    BodyMock m;
    if (body_mock_start(&m, 200, "{}") != 0) { ASSERT(0, "long label: mock started"); return; }
    Config cfg;
    GmailClient *c = client_at(m.port, &cfg);
    ASSERT(c != NULL, "long label: client connected");
    const char *add[] = { label };
    const char *rm[]  = { "UNREAD" };
    int rc = c ? gmail_modify_labels(c, "msg001", add, 1, rm, 1) : -1;
    char *got = body_mock_finish(&m);
    ASSERT(rc == 0, "long label: modify returns 0");
    ASSERT(got && strcmp(got, expect) == 0, "long label: the body holds the whole label, well formed");
    free(got);
    gmail_disconnect(c);
    restore_env();
}

/* Many long labels on both sides: the body grows with the real lengths. */
static void test_modify_body_many_long(void) {
    enum { N = 6, L = 1000 };
    static char ids[N][L + 1];
    const char *add[N], *rm[N];
    for (int i = 0; i < N; i++) {
        memset(ids[i], 'a' + i, L);
        ids[i][L] = '\0';
        add[i] = ids[i];
        rm[i]  = ids[N - 1 - i];
    }
    char *body = gmail_modify_body(add, N, rm, N);
    ASSERT(body != NULL, "many long: body built");
    /* 2 arrays * N * (L + 2 quotes) + N-1 commas each + keys and braces */
    size_t expect_len = strlen("{\"addLabelIds\":[],\"removeLabelIds\":[]}")
                        + 2 * (size_t)N * (L + 2) + 2 * (N - 1);
    ASSERT(body && strlen(body) == expect_len, "many long: body length matches the ids");
    ASSERT(body && strncmp(body, "{\"addLabelIds\":[\"aaa", 20) == 0, "many long: body starts right");
    ASSERT(body && body[strlen(body) - 1] == '}', "many long: body closed");
    free(body);
}

/* '"', '\' and a control character are escaped: the label cannot add a key. */
static void test_modify_label_escaped(void) {
    const char *add[] = { "x\",\"removeLabelIds\":[\"INBOX" };
    const char *rm[]  = { "a\\b\nc" };
    char *body = gmail_modify_body(add, 1, rm, 1);
    ASSERT(body && strcmp(body,
        "{\"addLabelIds\":[\"x\\\",\\\"removeLabelIds\\\":[\\\"INBOX\"],"
        "\"removeLabelIds\":[\"a\\\\b\\u000ac\"]}") == 0,
        "escape: quote, backslash and newline are escaped");
    free(body);

    char *only_rm = gmail_modify_body(NULL, 0, rm, 1);
    ASSERT(only_rm && strcmp(only_rm, "{\"removeLabelIds\":[\"a\\\\b\\u000ac\"]}") == 0,
           "escape: remove-only body");
    free(only_rm);
    char *empty = gmail_modify_body(NULL, 0, NULL, 0);
    ASSERT(empty && strcmp(empty, "{}") == 0, "escape: empty body is {}");
    free(empty);
}

/* The label name of create-label is escaped the same way. */
static void test_create_label_escaped(void) {
    BodyMock m;
    if (body_mock_start(&m, 200, "{\"id\":\"Label_1\"}") != 0) {
        ASSERT(0, "create escaped: mock started");
        return;
    }
    Config cfg;
    GmailClient *c = client_at(m.port, &cfg);
    ASSERT(c != NULL, "create escaped: client connected");
    char *id = NULL;
    int rc = c ? gmail_create_label(c, "a\"b", &id) : -1;
    char *got = body_mock_finish(&m);
    ASSERT(rc == 0, "create escaped: returns 0");
    ASSERT(got && strcmp(got, "{\"name\":\"a\\\"b\"}") == 0, "create escaped: name escaped");
    free(got);
    free(id);
    gmail_disconnect(c);
    restore_env();
}

/* A refusal with fields of the maximum length to a long endpoint: the error
 * text is cut inside its 512 bytes instead of written past the client. */
static void test_error_text_bounded(void) {
    char reply[1024];
    char status[80], msg[260], reason[80];
    memset(status, 'S', 79); status[79] = '\0';
    memset(msg, 'M', 259);   msg[259] = '\0';
    memset(reason, 'R', 79); reason[79] = '\0';
    snprintf(reply, sizeof(reply),
             "{\"error\":{\"code\":404,\"message\":\"%s\",\"status\":\"%s\","
             "\"errors\":[{\"reason\":\"%s\"}]}}", msg, status, reason);
    char label[301];
    memset(label, 'L', 300);
    label[300] = '\0';

    BodyMock m;
    if (body_mock_start(&m, 404, reply) != 0) { ASSERT(0, "error text: mock started"); return; }
    Config cfg;
    GmailClient *c = client_at(m.port, &cfg);
    ASSERT(c != NULL, "error text: client connected");
    int rc = c ? gmail_delete_label(c, label) : 0;
    free(body_mock_finish(&m));
    ASSERT(rc == -1, "error text: delete refused");
    const char *e = gmail_last_error(c);
    ASSERT(e && strlen(e) < 512, "error text: fits its buffer");
    ASSERT(e && strncmp(e, "Gmail DELETE /labels/LLL", 24) == 0, "error text: names the call");
    ASSERT(e && strstr(e, "HTTP 404 SSSS") != NULL, "error text: holds the server status");
    gmail_disconnect(c);
    restore_env();
}

void test_security_gmail_request_bounds(void) {
    RUN_TEST(test_modify_long_label);
    RUN_TEST(test_modify_body_many_long);
    RUN_TEST(test_modify_label_escaped);
    RUN_TEST(test_create_label_escaped);
    RUN_TEST(test_error_text_bounded);
}
