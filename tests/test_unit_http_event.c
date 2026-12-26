/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "test_unit_tls_pki.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The event-driven HTTP server, over loopback.
 *
 * The loop runs on its own thread; the callbacks below are the "application" and run there.
 * The test's main thread is the clients: the library's blocking HTTP client where a client
 * that behaves is wanted, and raw sockets where one that does not is.
 *
 * What the callbacks record is read from the main thread, so it is atomic or guarded by the
 * exchange being over. Every case is run plain and then again over TLS.
 */

static proven_mem_view_t mv(const char *s) { return (proven_mem_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }

static proven_allocator_t g_heap;
static proven_loop_t *g_loop;
static proven_http_event_server_t *g_server;
static proven_job_sys_t *g_threads, *g_workers;
/* The work jobs of /work, waited for before the loop they post to is destroyed: a post that has
 * been taken may still be waking the loop. */
static proven_job_group_t g_work;
static proven_tls_config_t *g_server_tls, *g_client_tls;

static atomic_int g_requests, g_done_ok, g_done_err, g_writable_calls, g_refused, g_last_error;
static atomic_ulong g_max_buffered;

/* Per-stream state the handlers attach. */
typedef struct {
    proven_http_stream_t *stream;
    proven_loop_timer_t timer;
    proven_size_t sent, total;         /* /big: bytes written so far, and to write */
    proven_size_t received;            /* /upload: bytes seen */
    unsigned sum;
    bool paused_once;
    char path[32];
} app_t;

static proven_byte_t big_byte(proven_size_t i) { return (proven_byte_t)('a' + (i * 7 + i / 251) % 26); }

/* Write as much of the big body as the server will take; the rest waits for on_writable. */
static void big_pump(app_t *a) {
    static _Thread_local proven_byte_t chunk[8192];
    while (a->sent < a->total) {
        proven_size_t n = a->total - a->sent < sizeof chunk ? a->total - a->sent : sizeof chunk;
        for (proven_size_t i = 0; i < n; ++i) chunk[i] = big_byte(a->sent + i);
        proven_result_size_t w = proven_http_stream_write(a->stream, (proven_mem_view_t){ .ptr = chunk, .size = n });
        if (w.err != PROVEN_OK) return;
        a->sent += w.value;
        unsigned long held = (unsigned long)proven_http_stream_buffered(a->stream);
        if (held > atomic_load(&g_max_buffered)) atomic_store(&g_max_buffered, held);
        if (w.value < n) { atomic_fetch_add(&g_refused, 1); return; }   /* refused: wait to be told there is room */
    }
    (void)proven_http_stream_end(a->stream);
}

/* The time a request head may take. Over TLS the handshake shares it, and a handshake under
 * ThreadSanitizer on a busy machine does not fit in half a second: the suite's TSan run
 * failed here twice, at a different check each time, with other tests running beside it. */
#if defined(__SANITIZE_THREAD__)
#define HEAD_MS 4000u
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define HEAD_MS 4000u
#endif
#endif
#ifndef HEAD_MS
#define HEAD_MS 500u
#endif

static void later_fire(void *ctx) {
    app_t *a = ctx;
    (void)proven_http_stream_respond(a->stream, 200, NULL, 0, mv("later"));
}

static void resume_fire(void *ctx) { proven_http_stream_resume(((app_t *)ctx)->stream); }

/* Work done on another thread, and its answer posted back to the loop. */
static void work_reply(void *ctx) {
    app_t *a = ctx;
    (void)proven_http_stream_respond(a->stream, 200, NULL, 0, mv("worked"));
}
static void work_job(void *ctx) {
    proven_time_sleep(30);                        /* something that takes time, off the loop */
    while (proven_loop_post(g_loop, work_reply, ctx) != PROVEN_OK) { }
}

static void on_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *req) {
    (void)ctx;
    atomic_fetch_add(&g_requests, 1);
    app_t *a = calloc(1, sizeof *a);
    a->stream = s;
    proven_size_t n = req->target.size < sizeof a->path - 1 ? req->target.size : sizeof a->path - 1;
    memcpy(a->path, req->target.ptr, n);
    proven_http_stream_set_user(s, a);
    if (strcmp(a->path, "/") == 0) {
        proven_http_header_t type = { PROVEN_LIT("Content-Type"), PROVEN_LIT("text/plain") };
        (void)proven_http_stream_respond(s, 200, &type, 1, mv("hello"));
    } else if (strncmp(a->path, "/big/", 5) == 0) {
        a->total = (proven_size_t)atoi(a->path + 5);
        /* /big/N sends N bytes with a Content-Length; /big/N?c sends them chunked. */
        bool chunked = strchr(a->path, '?') != NULL;
        if (proven_http_stream_begin(s, 200, NULL, 0, chunked ? PROVEN_HTTP_EVENT_LENGTH_UNKNOWN : a->total) == PROVEN_OK) big_pump(a);
    } else if (strcmp(a->path, "/later") == 0) {
        proven_loop_timer_set(g_loop, &a->timer, 40, later_fire, a);
    } else if (strcmp(a->path, "/work") == 0) {
        if (proven_job_group_submit(g_workers, &g_work, work_job, a) != PROVEN_OK) (void)proven_http_stream_respond(s, 503, NULL, 0, mv(""));
    } else if (strcmp(a->path, "/never") == 0) {
        /* No answer: the test closes the connection, or destroys the server, under it. */
    } else if (strcmp(a->path, "/abort") == 0) {
        proven_http_stream_abort(s);
    } else if (strcmp(a->path, "/nothing") == 0) {
        (void)proven_http_stream_respond(s, 204, NULL, 0, mv("ignored"));
    } else if (strcmp(a->path, "/early") == 0) {
        /* Answers before the body has arrived. */
        (void)proven_http_stream_respond(s, 403, NULL, 0, mv("no"));
    } else if (strcmp(a->path, "/bad-header") == 0) {
        proven_http_header_t own = { PROVEN_LIT("Content-Length"), PROVEN_LIT("3") };
        proven_err_t e = proven_http_stream_respond(s, 200, &own, 1, mv("abc"));
        atomic_store(&g_last_error, (int)e);
        (void)proven_http_stream_respond(s, 200, NULL, 0, mv("ok"));
    } else if (strcmp(a->path, "/short") == 0) {
        /* Promises ten bytes and ends after three. */
        (void)proven_http_stream_begin(s, 200, NULL, 0, 10);
        (void)proven_http_stream_write(s, mv("abc"));
        atomic_store(&g_last_error, (int)proven_http_stream_end(s));
    } else if (strcmp(a->path, "/limit-4") == 0) {
        proven_err_t over = proven_http_stream_set_body_limit(s, 3 * 1024 * 1024);
        if (over != PROVEN_ERR_INVALID_ARG) {
            (void)proven_http_stream_respond(s, 500, NULL, 0, mv("bad-over"));
            return;
        }
        proven_err_t le = proven_http_stream_set_body_limit(s, 4);
        atomic_store(&g_last_error, (int)le);
        /* Leave unanswered when over limit so server sends 413 without 100 Continue. */
        if (le == PROVEN_OK) strcpy(a->path, "/upload");
    } else if (strcmp(a->path, "/upload") != 0 && strcmp(a->path, "/upload-slow") != 0) {
        (void)proven_http_stream_respond(s, 404, NULL, 0, mv("not here"));
    }
    /* /upload and /upload-slow answer when the body is complete: see on_body. */
}

static void on_body(void *ctx, proven_http_stream_t *s, proven_mem_view_t piece, bool last) {
    (void)ctx;
    app_t *a = proven_http_stream_user(s);
    if (!a) return;
    for (proven_size_t i = 0; i < piece.size; ++i) a->sum += piece.ptr[i];
    a->received += piece.size;
    if (strcmp(a->path, "/upload-slow") == 0 && !a->paused_once && !last) {
        /* Take a breath: stop the body for 60 ms, then let it flow again. */
        a->paused_once = true;
        proven_http_stream_pause(s);
        proven_loop_timer_set(g_loop, &a->timer, 60, resume_fire, a);
    }
    if (last && strncmp(a->path, "/upload", 7) == 0) {
        char text[64];
        int n = snprintf(text, sizeof text, "%u %u", (unsigned)a->received, a->sum);
        (void)proven_http_stream_respond(s, 200, NULL, 0, (proven_mem_view_t){ .ptr = (const proven_byte_t *)text, .size = (proven_size_t)n });
    }
}

static void on_writable(void *ctx, proven_http_stream_t *s) {
    (void)ctx;
    atomic_fetch_add(&g_writable_calls, 1);
    app_t *a = proven_http_stream_user(s);
    if (a && a->total > 0) big_pump(a);
}

static void on_done(void *ctx, proven_http_stream_t *s, proven_err_t why) {
    (void)ctx;
    app_t *a = proven_http_stream_user(s);
    if (a) { proven_loop_timer_cancel(g_loop, &a->timer); free(a); }
    if (why == PROVEN_OK) atomic_fetch_add(&g_done_ok, 1);
    else { atomic_fetch_add(&g_done_err, 1); atomic_store(&g_last_error, (int)why); }
}

static void run_loop(void *arg) { (void)arg; (void)proven_loop_run(g_loop); }

/* Things that must happen on the loop's thread, asked for from the test's. */
static atomic_int g_ran;
static atomic_ulong g_conn_count;
static void do_count(void *ctx) { (void)ctx; atomic_store(&g_conn_count, (unsigned long)proven_http_event_server_connections(g_server)); atomic_fetch_add(&g_ran, 1); }
static void do_destroy(void *ctx) { (void)ctx; proven_http_event_server_destroy(g_server); g_server = NULL; atomic_fetch_add(&g_ran, 1); }
static void on_loop(proven_loop_fn fn) {
    int before = atomic_load(&g_ran);
    PROVEN_TEST_ASSERT(proven_loop_post(g_loop, fn, NULL) == PROVEN_OK, "posted to the loop", "");
    for (int i = 0; i < 4000 && atomic_load(&g_ran) == before; ++i) proven_time_sleep(1);
}
static unsigned long connections(void) { on_loop(do_count); return atomic_load(&g_conn_count); }

static bool settled(int requests) {
    for (int i = 0; i < 4000; ++i) {
        if (atomic_load(&g_done_ok) + atomic_load(&g_done_err) == requests) return true;
        proven_time_sleep(1);
    }
    return false;
}

static char g_url[160];
static proven_u8str_view_t url(bool tls, proven_u16 port, const char *path) {
    int n = snprintf(g_url, sizeof g_url, "%s://127.0.0.1:%u%s", tls ? "https" : "http", (unsigned)port, path);
    return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)g_url, .size = (proven_size_t)n };
}

static bool body_is(proven_http_client_response_t *resp, const char *want) {
    proven_u8str_t body = { 0 };
    bool ok = proven_http_client_read_all(resp, g_heap, &body, 1024 * 1024) == PROVEN_OK;
    proven_u8str_view_t v = proven_u8str_as_view(&body);
    ok = ok && v.size == strlen(want) && (v.size == 0 || memcmp(v.ptr, want, v.size) == 0);
    proven_u8str_destroy(g_heap, &body);
    return ok;
}

/* A raw client: plain, or TLS over the same socket. */
typedef struct { proven_net_conn_t sock; proven_transport_t t; bool tls; } raw_t;
static bool raw_open(raw_t *r, bool tls, proven_u16 port) {
    r->tls = tls;
    if (proven_net_connect(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, port), proven_net_deadline_in(5000), &r->sock) != PROVEN_OK) return false;
    r->t = proven_net_conn_transport(&r->sock);
    if (!tls) return true;
    return proven_tls_transport_client(r->t, g_client_tls, sv("127.0.0.1"), NULL, proven_net_deadline_in(5000), &r->t) == PROVEN_OK;
}
static bool raw_send(raw_t *r, const char *text) { return proven_transport_write_all(r->t, mv(text), proven_net_deadline_in(5000)).err == PROVEN_OK; }
/* Read until the peer closes or `ms` passes with nothing; returns what came. */
static proven_size_t raw_read(raw_t *r, char *out, proven_size_t cap, proven_u32 ms, proven_err_t *end) {
    proven_size_t n = 0;
    for (;;) {
        proven_result_size_t got = proven_transport_read(r->t, (proven_mem_mut_t){ .ptr = (proven_byte_t *)out + n, .size = cap - 1 - n }, proven_net_deadline_in(ms));
        if (got.err != PROVEN_OK) { if (end) *end = got.err; break; }
        n += got.value;
        if (n == cap - 1) { if (end) *end = PROVEN_OK; break; }
    }
    out[n] = 0;
    return n;
}
static void raw_close(raw_t *r) { (void)proven_transport_close(r->t); }
static int count_of(const char *hay, const char *needle) { int c = 0; for (const char *p = hay; (p = strstr(p, needle)) != NULL; ++p) c++; return c; }

static void cases(bool tls) {
    const char *how = tls ? "over TLS" : "plain";
    atomic_store(&g_requests, 0); atomic_store(&g_done_ok, 0); atomic_store(&g_done_err, 0);
    atomic_store(&g_writable_calls, 0); atomic_store(&g_max_buffered, 0); atomic_store(&g_last_error, 0);
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &g_loop) == PROVEN_OK, "a loop", how);
    proven_http_event_server_config_t cfg = {
        .on = { on_request, on_body, on_writable, on_done },
        .max_buffered_output = 32 * 1024, .max_body_bytes = 2 * 1024 * 1024, .max_head_bytes = 4096,
        .head_timeout_ms = HEAD_MS, .idle_timeout_ms = 60000, .tls = tls ? g_server_tls : NULL,
    };
    proven_net_addr_t at;
    PROVEN_TEST_ASSERT(proven_http_event_server_create(g_loop, &cfg, &g_server) == PROVEN_OK &&
                       proven_http_event_server_listen(g_server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server on it", how);
    proven_job_group_t running;
    proven_job_group_init(&running);
    proven_job_group_init(&g_work);
    PROVEN_TEST_ASSERT(proven_job_group_submit(g_threads, &running, run_loop, NULL) == PROVEN_OK, "the loop runs on its own thread", how);

    proven_http_client_config_t ccfg = { .alloc = g_heap, .max_idle_connections = 2, .tls_wrap = tls ? proven_tls_http_wrap : NULL, .tls_ctx = g_client_tls,
                                         .expect_timeout_ms = 30000 };
    proven_http_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_client_create(&ccfg, &client) == PROVEN_OK, "a client", how);
    proven_http_client_response_t resp;
    int expected = 0;

    for (int i = 0; i < 3; ++i) {
        proven_err_t e = proven_http_client_get(client, url(tls, at.port, "/"), &resp);
        PROVEN_TEST_ASSERT(e == PROVEN_OK && resp.status == 200 && body_is(&resp, "hello"), "a request answered inside on_request", how);
        proven_http_client_finish(&resp);
        expected++;
    }
    PROVEN_TEST_ASSERT(settled(expected) && connections() == 1, "three requests on one kept connection, each ended with on_done", how);

    /* An upload: the body arrives in pieces and is answered when the last has come. */
    static proven_byte_t upload[300000];
    unsigned sum = 0;
    for (proven_size_t i = 0; i < sizeof upload; ++i) { upload[i] = (proven_byte_t)(i * 5 + 3); sum += upload[i]; }
    char want[64];
    snprintf(want, sizeof want, "%u %u", (unsigned)sizeof upload, sum);
    proven_http_client_request_t req = { .method = sv("POST"), .url = url(tls, at.port, "/upload"), .body = { .ptr = upload, .size = sizeof upload } };
    PROVEN_TEST_ASSERT(proven_http_client_send(client, &req, &resp) == PROVEN_OK && resp.status == 200 && body_is(&resp, want), "a 300,000-byte body delivered in pieces, all of it", how);
    proven_http_client_finish(&resp);
    req.url = url(tls, at.port, "/upload-slow");
    proven_time_t t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(proven_http_client_send(client, &req, &resp) == PROVEN_OK && resp.status == 200 && body_is(&resp, want) && proven_time_monotonic_now() - t0 > 50000000,
        "a handler that pauses the body and resumes it later still receives every byte", how);
    proven_http_client_finish(&resp);
    /* The client asks first: the body goes when the server's 100 has come - not when the
     * client's wait for it (thirty seconds here) has run out. */
    req.url = url(tls, at.port, "/upload");
    req.expect_continue = true;
    t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(proven_http_client_send(client, &req, &resp) == PROVEN_OK && resp.status == 200 && body_is(&resp, want),
        "a client that sends Expect: 100-continue is told to go on, and its body arrives whole", how);
    PROVEN_TEST_ASSERT(proven_time_monotonic_now() - t0 < 20000000000, "on the server's word, not by waiting it out", how);
    proven_http_client_finish(&resp);
    req.expect_continue = false;
    expected += 3;

    /* A download far larger than the output limit and than any socket buffer, to a client that
     * does not read at first: the server must hold back rather than pile it up. Then a smaller
     * one sent chunked, for the framing. */
    for (int chunked = 0; chunked < 2; ++chunked) {
        const proven_size_t total = chunked ? 3000000 : 16000000;
        atomic_store(&g_max_buffered, 0);
        int writable_before = atomic_load(&g_writable_calls), refused_before = atomic_load(&g_refused);
        PROVEN_TEST_ASSERT(proven_http_client_get(client, url(tls, at.port, chunked ? "/big/3000000?c" : "/big/16000000"), &resp) == PROVEN_OK && resp.status == 200, "a large response begins", how);
        static proven_byte_t piece[65536];
        proven_size_t got = 0;
        bool intact = true;
        proven_err_t last_read = PROVEN_OK;
        /* Read nothing until the server has been refused once: how soon that is depends on the
         * machine, and a client that starts early may keep up and never let it happen. */
        if (!chunked) { for (int i = 0; i < 20000 && atomic_load(&g_refused) == refused_before; ++i) proven_time_sleep(1); }
        else proven_time_sleep(150);
        for (;;) {
            proven_result_size_t r = proven_http_client_read(&resp, (proven_mem_mut_t){ .ptr = piece, .size = sizeof piece });
            if (r.err != PROVEN_OK) { last_read = r.err; break; }
            for (proven_size_t i = 0; i < r.value; i += 61) intact = intact && piece[i] == big_byte(got + i);
            got += r.value;
        }
        proven_http_client_finish(&resp);
        expected++;
        if (got != total || !intact) fprintf(stderr, "download: got %u of %u, intact %d, last client error %d, done ok %d err %d (last %d)\n", (unsigned)got, (unsigned)total, (int)intact, (int)last_read, atomic_load(&g_done_ok), atomic_load(&g_done_err), atomic_load(&g_last_error));
        PROVEN_TEST_ASSERT(got == total && intact, chunked ? "3 MB arrive intact, chunked" : "16 MB arrive intact, with a Content-Length", how);
        if (!chunked) {
            PROVEN_TEST_ASSERT(atomic_load(&g_refused) > refused_before && atomic_load(&g_writable_calls) > writable_before, "writes were refused while the client was not reading, and resumed through on_writable", how);
        }
        PROVEN_TEST_ASSERT(atomic_load(&g_max_buffered) <= 32 * 1024 + 20 * 1024, "the server never held more than the output limit and one piece", how);
    }

    /* Answers that come later: from a timer, and from another thread through the loop. */
    PROVEN_TEST_ASSERT(proven_http_client_get(client, url(tls, at.port, "/later"), &resp) == PROVEN_OK && body_is(&resp, "later"), "a response sent from a timer, after on_request returned", how);
    proven_http_client_finish(&resp);
    PROVEN_TEST_ASSERT(proven_http_client_get(client, url(tls, at.port, "/work"), &resp) == PROVEN_OK && body_is(&resp, "worked"), "a response computed on another thread and posted back", how);
    proven_http_client_finish(&resp);
    PROVEN_TEST_ASSERT(proven_http_client_get(client, url(tls, at.port, "/nothing"), &resp) == PROVEN_OK && resp.status == 204 && body_is(&resp, ""), "a 204 carries no body whatever was given", how);
    proven_http_client_finish(&resp);
    PROVEN_TEST_ASSERT(proven_http_client_get(client, url(tls, at.port, "/missing"), &resp) == PROVEN_OK && resp.status == 404, "a 404", how);
    proven_http_client_finish(&resp);
    PROVEN_TEST_ASSERT(proven_http_client_get(client, url(tls, at.port, "/bad-header"), &resp) == PROVEN_OK && body_is(&resp, "ok") && atomic_load(&g_last_error) == PROVEN_ERR_INVALID_ARG,
        "a header the server writes itself is PROVEN_ERR_INVALID_ARG, and the stream can still be answered", how);
    proven_http_client_finish(&resp);
    expected += 5;
    PROVEN_TEST_ASSERT(settled(expected) && atomic_load(&g_done_err) == 0, "every exchange so far ended with on_done(PROVEN_OK)", how);

    /* Three requests in one write, the middle one answered late: the answers keep their order. */
    raw_t raw;
    static char text[70000];
    proven_err_t end = PROVEN_OK;
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "GET / HTTP/1.1\r\nHost: x\r\n\r\nGET /later HTTP/1.1\r\nHost: x\r\n\r\nGET /missing HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"), "three pipelined requests", how);
    raw_read(&raw, text, sizeof text, 10000, &end);
    const char *first = strstr(text, "hello"), *second = strstr(text, "later"), *third = strstr(text, "not here");
    PROVEN_TEST_ASSERT(first && second && third && first < second && second < third && count_of(text, "HTTP/1.1 ") == 3 && end == PROVEN_ERR_EOF,
        "three answers in the order asked, then the connection closes as the last request said", how);
    raw_close(&raw);
    expected += 3;

    /* A head that arrives in three pieces, the first request whole in the second piece with the
     * start of another behind it: the server keeps what it could not use of a buffer it already
     * owns, moved to its front, and the rest is added behind it. A byte lost in that move changes
     * the second request's Content-Length or its body. */
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "GET / HTTP/1.1\r\nHo"), "a head in pieces: the first", how);
    proven_time_sleep(50);
    PROVEN_TEST_ASSERT(raw_send(&raw, "st: x\r\n\r\nPOST /upload HTTP/1.1\r\nHost: x\r\nConnection: close\r\nContent-Length: 1"), "the second: the first head's end and most of another", how);
    proven_time_sleep(50);
    PROVEN_TEST_ASSERT(raw_send(&raw, "2\r\n\r\nabcdefghijkl"), "the third: the rest of that head and its body", how);
    raw_read(&raw, text, sizeof text, 10000, &end);
    {
        unsigned sum = 0;
        for (const char *p = "abcdefghijkl"; *p; ++p) sum += (unsigned char)*p;
        char want[32];
        snprintf(want, sizeof want, "\r\n\r\n12 %u", sum);
        PROVEN_TEST_ASSERT(strstr(text, "hello") != NULL && strstr(text, want) != NULL && count_of(text, "HTTP/1.1 200") == 2 && end == PROVEN_ERR_EOF,
            "both answered, the second with every byte of its head and body", how);
    }
    raw_close(&raw);
    expected += 2;

    /* HEAD, HTTP/1.0, and a request whose answer comes before its body. */
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "HEAD / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"), "HEAD", how);
    raw_read(&raw, text, sizeof text, 10000, &end);
    PROVEN_TEST_ASSERT(strstr(text, "Content-Length: 5\r\n") && !strstr(text, "hello"), "a response to HEAD has the headers of the body and none of its bytes", how);
    raw_close(&raw);
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "GET /big/100?c HTTP/1.0\r\n\r\n"), "an HTTP/1.0 request", how);
    proven_size_t n10 = raw_read(&raw, text, sizeof text, 10000, &end);
    const char *body10 = strstr(text, "\r\n\r\n");
    PROVEN_TEST_ASSERT(body10 && (proven_size_t)(text + n10 - (body10 + 4)) == 100 && !strstr(text, "chunked") && strstr(text, "Connection: close") && end == PROVEN_ERR_EOF,
        "to HTTP/1.0 a body of unknown length is sent plain and ended by closing", how);
    raw_close(&raw);
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "POST /early HTTP/1.1\r\nHost: x\r\nContent-Length: 100000\r\n\r\nonly a little"), "a request answered before its body arrives", how);
    raw_read(&raw, text, sizeof text, 10000, &end);
    PROVEN_TEST_ASSERT(strstr(text, "HTTP/1.1 403") && strstr(text, "Connection: close") && end == PROVEN_ERR_EOF, "the answer says the connection will close, and it does", how);
    raw_close(&raw);
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "POST /upload HTTP/1.1\r\nHost: x\r\nContent-Length: 3\r\nExpect: 100-continue\r\n\r\n"), "Expect: 100-continue", how);
    proven_time_sleep(150);
    PROVEN_TEST_ASSERT(raw_send(&raw, "abc"), "the body follows", how);
    raw_read(&raw, text, sizeof text, 600, &end);
    PROVEN_TEST_ASSERT(strstr(text, "HTTP/1.1 100 Continue\r\n\r\n") && strstr(text, "HTTP/1.1 200") && strstr(text, "3 294"), "the server says 100 Continue, then answers the upload", how);
    raw_close(&raw);
    expected += 4;
    PROVEN_TEST_ASSERT(settled(expected), "all of those ended", how);

    /* Requests the server refuses itself: no on_request, an answer, a closed connection. */
    static const struct { const char *send; const char *status; const char *what; } refused[] = {
        { "NOT A REQUEST LINE\r\n\r\n", "HTTP/1.1 400", "a malformed request line is 400" },
        { "GET / HTTP/1.1\r\n\r\n", "HTTP/1.1 400", "HTTP/1.1 without Host is 400" },
        { "GET / HTTP/2.0\r\nHost: x\r\n\r\n", "HTTP/1.1 505", "another HTTP version is 505" },
        { "POST /upload HTTP/1.1\r\nHost: x\r\nContent-Length: 9999999\r\n\r\n", "HTTP/1.1 413", "a body announced above the limit is 413" },
        { "POST /upload HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: gzip\r\n\r\n", "HTTP/1.1 501", "a transfer coding it does not know is 501" },
    };
    int before = atomic_load(&g_requests);
    for (proven_size_t i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
        PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, refused[i].send), "a request to refuse", how);
        raw_read(&raw, text, sizeof text, 10000, &end);
        PROVEN_TEST_ASSERT(strstr(text, refused[i].status) && end == PROVEN_ERR_EOF, refused[i].what, how);
        raw_close(&raw);
    }
    static char long_head[6000];
    memset(long_head, 'a', sizeof long_head - 1);
    memcpy(long_head, "GET /", 5);
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, long_head), "a head that never ends", how);
    raw_read(&raw, text, sizeof text, 10000, &end);
    PROVEN_TEST_ASSERT(strstr(text, "HTTP/1.1 431") && atomic_load(&g_requests) == before, "a head larger than the limit is 431; none of these reached on_request", how);
    raw_close(&raw);

    /* A chunked upload with broken framing fails after on_request: the handler is told. */
    int err_before = atomic_load(&g_done_err);
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "POST /upload HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\nZZ\r\n"), "a chunked body with a bad size line", how);
    raw_read(&raw, text, sizeof text, 10000, &end);
    expected++;
    PROVEN_TEST_ASSERT(strstr(text, "HTTP/1.1 400") && settled(expected) && atomic_load(&g_done_err) == err_before + 1 && atomic_load(&g_last_error) == PROVEN_ERR_INVALID_FORMAT,
        "it is answered 400, and on_done says PROVEN_ERR_INVALID_FORMAT", how);
    raw_close(&raw);

    /* Per-stream body limit on HTTP/1.1 (RFC-0082 P-7). */
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) &&
                       raw_send(&raw, "POST /limit-4 HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\nExpect: 100-continue\r\n\r\n"),
                       "H1 request above per-stream limit", how);
    raw_read(&raw, text, sizeof text, 10000, &end);
    expected++;
    PROVEN_TEST_ASSERT(strstr(text, "HTTP/1.1 413") && !strstr(text, "100 Continue") && settled(expected) &&
                       atomic_load(&g_last_error) == (int)PROVEN_ERR_OUT_OF_BOUNDS,
                       "H1 per-stream limit suppresses 100 Continue and returns 413", how);
    raw_close(&raw);

    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) &&
                       raw_send(&raw, "POST /limit-4 HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n"),
                       "H1 chunked request above per-stream limit", how);
    raw_read(&raw, text, sizeof text, 10000, &end);
    expected++;
    PROVEN_TEST_ASSERT(strstr(text, "HTTP/1.1 413") && settled(expected),
                       "H1 chunked per-stream limit returns 413", how);
    raw_close(&raw);

    /* A handler that ends short of what it promised: the connection is cut, not completed. */
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "GET /short HTTP/1.1\r\nHost: x\r\n\r\n"), "a handler that writes less than its Content-Length", how);
    raw_read(&raw, text, sizeof text, 10000, &end);
    expected++;
    PROVEN_TEST_ASSERT(strstr(text, "Content-Length: 10") && settled(expected) && atomic_load(&g_last_error) == PROVEN_ERR_INVALID_FORMAT && end != PROVEN_OK,
        "proven_http_stream_end reports PROVEN_ERR_INVALID_FORMAT and the client sees the connection end early", how);
    raw_close(&raw);

    /* The client goes away while the handler has not answered; and a handler that aborts. */
    err_before = atomic_load(&g_done_err);
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "GET /big/50000000 HTTP/1.1\r\nHost: x\r\n\r\n"), "a 50 MB response is begun", how);
    proven_time_sleep(80);
    raw_close(&raw);
    expected++;
    PROVEN_TEST_ASSERT(settled(expected) && atomic_load(&g_done_err) == err_before + 1, "a client that leaves in the middle of a response ends the exchange with an error", how);
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "GET /abort HTTP/1.1\r\nHost: x\r\n\r\n"), "a request the handler aborts", how);
    proven_size_t na = raw_read(&raw, text, sizeof text, 10000, &end);
    expected++;
    PROVEN_TEST_ASSERT(na == 0 && end != PROVEN_OK && settled(expected) && atomic_load(&g_last_error) == PROVEN_ERR_RESET, "proven_http_stream_abort closes the connection with nothing sent, and on_done says PROVEN_ERR_RESET", how);
    raw_close(&raw);

    /* Time limits. */
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "GET / HTTP/1.1\r\nHost"), "half a request head, and then silence", how);
    t0 = proven_time_monotonic_now();
    raw_read(&raw, text, sizeof text, 10000, &end);
    proven_time_t took = proven_time_monotonic_now() - t0;
    PROVEN_TEST_ASSERT(strstr(text, "HTTP/1.1 408") && took > (proven_time_t)HEAD_MS * 500000 && took < (proven_time_t)HEAD_MS * 6000000, "after the head timeout the server answers 408 and closes", how);
    raw_close(&raw);

    PROVEN_TEST_ASSERT(connections() <= 2, "nothing is left open but the client's kept connection", how);

    /* Many connections that say nothing: what one costs. */
    {
        enum { IDLE = 400 };
        static proven_net_conn_t idle[IDLE];
        static raw_t idle_tls[40];
        int opened = 0;
        int n = tls ? 40 : IDLE;
        for (int i = 0; i < n; ++i) {
            if (tls) { if (raw_open(&idle_tls[i], true, at.port) && raw_send(&idle_tls[i], "GET / HTTP/1.1\r\nHost: x\r\n\r\n")) opened++; }
            else if (proven_net_connect(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, at.port), proven_net_deadline_in(5000), &idle[i]) == PROVEN_OK &&
                     proven_net_write_all(&idle[i], mv("GET / HTTP/1.1\r\nHost: x\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK) opened++;
        }
        expected += opened;
        if (!(opened == n && settled(expected) && connections() >= (unsigned long)n)) fprintf(stderr, "idle: opened %d of %d, done %d of %d (err %d, last %d), connections %lu\n", opened, n, atomic_load(&g_done_ok) + atomic_load(&g_done_err), expected, atomic_load(&g_done_err), atomic_load(&g_last_error), connections());
        PROVEN_TEST_ASSERT(opened == n && settled(expected) && connections() >= (unsigned long)n, "many connections, each having made one request, now idle", how);
        PROVEN_TEST_ASSERT(proven_http_client_get(client, url(tls, at.port, "/"), &resp) == PROVEN_OK && body_is(&resp, "hello"), "and a request among them is served as before", how);
        proven_http_client_finish(&resp);
        expected++;
        for (int i = 0; i < n; ++i) { if (tls) raw_close(&idle_tls[i]); else (void)proven_net_close(&idle[i]); }
        for (int i = 0; i < 3000 && connections() > 2; ++i) proven_time_sleep(2);
        PROVEN_TEST_ASSERT(connections() <= 2, "they close when their clients do", how);
    }

    /* Destroying the server under an exchange that has not been answered. */
    err_before = atomic_load(&g_done_err);
    PROVEN_TEST_ASSERT(raw_open(&raw, tls, at.port) && raw_send(&raw, "GET /never HTTP/1.1\r\nHost: x\r\n\r\n"), "a request the handler never answers", how);
    expected++;
    for (int i = 0; i < 2000 && atomic_load(&g_requests) < expected - 0 && atomic_load(&g_requests) < before + 1000; ++i) { if (atomic_load(&g_requests) >= 1 && atomic_load(&g_done_ok) + atomic_load(&g_done_err) == expected - 1) break; proven_time_sleep(1); }
    proven_time_sleep(60);
    proven_http_client_destroy(client);
    on_loop(do_destroy);
    PROVEN_TEST_ASSERT(g_server == NULL && settled(expected) && atomic_load(&g_done_err) == err_before + 1 && atomic_load(&g_last_error) == PROVEN_ERR_RESET,
        "destroying the server ends it with on_done(PROVEN_ERR_RESET)", how);
    raw_read(&raw, text, sizeof text, 1000, &end);
    PROVEN_TEST_ASSERT(end != PROVEN_OK, "and the client's connection is closed", how);
    raw_close(&raw);
    PROVEN_TEST_ASSERT(atomic_load(&g_requests) == atomic_load(&g_done_ok) + atomic_load(&g_done_err), "on_done was called exactly once for every on_request", how);

    proven_loop_stop(g_loop);
    proven_job_group_wait(g_threads, &running);
    proven_job_group_wait(g_workers, &g_work);
    proven_loop_destroy(g_loop);
    g_loop = NULL;
}

/* What an idle connection holds, measured with a counting allocator and the loop driven by
 * hand on this thread. */
typedef struct { proven_allocator_t heap; _Atomic proven_size_t live; } counting_t;
typedef struct { proven_size_t size; proven_size_t pad; } count_head_t;
static proven_result_mem_mut_t count_alloc(void *ctx, proven_size_t size, proven_size_t align) {
    counting_t *c = ctx; (void)align;
    proven_result_mem_mut_t m = c->heap.alloc_fn(c->heap.ctx, size + sizeof(count_head_t), 16);
    if (m.err != PROVEN_OK) return m;
    ((count_head_t *)(void *)m.value.ptr)->size = size;
    c->live += size;
    m.value.ptr += sizeof(count_head_t); m.value.size = size;
    return m;
}
static void count_free(void *ctx, void *ptr) {
    counting_t *c = ctx;
    if (!ptr) return;
    count_head_t *h = (count_head_t *)(void *)((proven_byte_t *)ptr - sizeof(count_head_t));
    c->live -= h->size;
    c->heap.free_fn(c->heap.ctx, h);
}
static proven_result_mem_mut_t count_realloc(void *ctx, void *old, proven_size_t old_size, proven_size_t new_size, proven_size_t align) {
    proven_result_mem_mut_t m = count_alloc(ctx, new_size, align);
    if (m.err != PROVEN_OK) return m;
    memcpy(m.value.ptr, old, old_size < new_size ? old_size : new_size);
    count_free(ctx, old);
    return m;
}
static void quiet_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *req) {
    (void)ctx; (void)req;
    (void)proven_http_stream_respond(s, 200, NULL, 0, mv("ok"));
}

static void memory_case(void) {
    counting_t count = { .heap = g_heap, .live = 0 };
    proven_allocator_t alloc = { .ctx = &count, .alloc_fn = count_alloc, .realloc_fn = count_realloc, .free_fn = count_free };
    proven_loop_t *loop = NULL;
    proven_http_event_server_t *server = NULL;
    proven_http_event_server_config_t cfg = { .alloc = alloc, .on = { .on_request = quiet_request } };
    proven_net_addr_t at;
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &loop) == PROVEN_OK && proven_http_event_server_create(loop, &cfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server with a counting allocator", "");
    enum { N = 300 };
    static proven_net_conn_t socks[N];
    proven_size_t base = count.live;
    for (int i = 0; i < N; ++i) {
        PROVEN_TEST_ASSERT(proven_net_connect(at, proven_net_deadline_in(5000), &socks[i]) == PROVEN_OK &&
                           proven_net_write_all(&socks[i], mv("GET / HTTP/1.1\r\nHost: x\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK, "a connection that makes one request", "");
        if (i % 16 == 15) PROVEN_TEST_ASSERT(proven_loop_poll(loop, proven_net_deadline_in(20)) == PROVEN_OK, "a round", "");
    }
    proven_net_deadline_t until = proven_net_deadline_in(400);
    while (proven_time_monotonic_now() < until) PROVEN_TEST_ASSERT(proven_loop_poll(loop, until) == PROVEN_OK, "a round", "");
    PROVEN_TEST_ASSERT(proven_http_event_server_connections(server) == N, "three hundred connections, each answered once, all idle", "");
    proven_size_t each = (count.live - base) / N;
    fprintf(stderr, "[PROVEN][TEST][INFO] an idle plain connection holds %u bytes\n", (unsigned)each);
#if defined(_WIN32) || defined(_WIN64)
    /* The loop's socket holds an OVERLAPPED and a link for destroy there: 48 bytes more. */
    PROVEN_TEST_ASSERT(each < 576, "an idle connection holds less than 576 bytes on Windows: its struct, and no buffer", "");
#else
    PROVEN_TEST_ASSERT(each < 512, "an idle connection holds less than 512 bytes: its struct, and no buffer", "");
#endif
    for (int i = 0; i < N; ++i) (void)proven_net_close(&socks[i]);
    /* Until it is so, for ten seconds at most: 300 ms were not enough once on a machine at twice its load. */
    until = proven_net_deadline_in(10000);
    while (proven_time_monotonic_now() < until && !(proven_http_event_server_connections(server) == 0 && (count.live == base || PROVEN_HTTP_STREAM_CHECKS)))
        PROVEN_TEST_ASSERT(proven_loop_poll(loop, proven_net_deadline_in(50)) == PROVEN_OK, "a round", "");
    PROVEN_TEST_ASSERT(proven_http_event_server_connections(server) == 0 && (count.live == base || PROVEN_HTTP_STREAM_CHECKS), "closed by their clients, they have given everything back", "");
    proven_http_event_server_destroy(server);
    /* Its listener's accept was in flight: the server's last bytes go when the loop has
     * answered that it was cancelled (RFC-0025), in the next round. */
    PROVEN_TEST_ASSERT(proven_loop_poll(loop, PROVEN_NET_DONT_WAIT) == PROVEN_OK && count.live == 0, "and so has the server, destroyed, once the loop has had a round", "");
    proven_loop_destroy(loop);
}

/* The same over TLS, with the loop on its own thread (a TLS client's handshake needs the loop
 * to answer while it waits). The target: an idle TLS connection under 2 KiB, the connection
 * and the engine together (owner decision 2026-10-23; the engine alone is about 1.25 KiB). */
static void memory_case_tls(void) {
    counting_t count = { .heap = g_heap, .live = 0 };
    proven_allocator_t alloc = { .ctx = &count, .alloc_fn = count_alloc, .realloc_fn = count_realloc, .free_fn = count_free };
    proven_tls_options_t so = { .alloc = alloc, .certificate_pem = { (const proven_byte_t *)TP_SERVER_ED, strlen(TP_SERVER_ED) }, .private_key_pem = { (const proven_byte_t *)TP_SERVER_ED_KEY, strlen(TP_SERVER_ED_KEY) } };
    proven_tls_config_t *tls = NULL;
    proven_http_event_server_config_t cfg = { .alloc = alloc, .on = { .on_request = quiet_request } };
    proven_net_addr_t at;
    PROVEN_TEST_ASSERT(proven_tls_config_create(&so, &tls) == PROVEN_OK && (cfg.tls = tls, proven_loop_create(g_heap, &g_loop) == PROVEN_OK) &&
                       proven_http_event_server_create(g_loop, &cfg, &g_server) == PROVEN_OK &&
                       proven_http_event_server_listen(g_server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a TLS server with a counting allocator", "");
    proven_job_group_t running;
    proven_job_group_init(&running);
    PROVEN_TEST_ASSERT(proven_job_group_submit(g_threads, &running, run_loop, NULL) == PROVEN_OK, "the loop runs on its own thread", "");
    (void)connections();
    const proven_size_t base = atomic_load(&count.live);
    enum { N = 40 };
    static raw_t socks[N];
    char text[256];
    for (int i = 0; i < N; ++i) {
        proven_err_t end = PROVEN_OK;
        PROVEN_TEST_ASSERT(raw_open(&socks[i], true, at.port) && raw_send(&socks[i], "GET / HTTP/1.1\r\nHost: x\r\n\r\n") &&
                           raw_read(&socks[i], text, sizeof text, 200, &end) > 0 && strstr(text, "\r\n\r\nok") != NULL, "a TLS connection that makes one request and is answered", "");
    }
    proven_time_sleep(300);
    PROVEN_TEST_ASSERT(connections() == N, "forty TLS connections, each answered once, all idle", "");
    const proven_size_t each = (atomic_load(&count.live) - base) / N;
    fprintf(stderr, "[PROVEN][TEST][INFO] an idle TLS connection holds %u bytes\n", (unsigned)each);
    PROVEN_TEST_ASSERT(each < 2048, "an idle TLS connection holds less than 2 KiB: the connection's struct and the engine's keys, no buffer", "");
    /* Quiet for more than a second, its record keys are compacted (RFC-0025 step 3). */
    proven_time_sleep(1200);
    const proven_size_t quiet = (atomic_load(&count.live) - base) / N;
    fprintf(stderr, "[PROVEN][TEST][INFO] an idle TLS connection quiet for a second holds %u bytes\n", (unsigned)quiet);
    /* (Most were quiet that long already at the first count: forty handshakes in turn take more
     * than a second. What compacting gives back is measured exactly in test_unit_tls.) */
    PROVEN_TEST_ASSERT(quiet < 1216 && quiet <= each, "quiet for a second, it holds under 1,216 bytes: its keys' expanded contexts are given back", "");
    for (int i = 0; i < N; ++i) {
        proven_err_t end = PROVEN_OK;
        PROVEN_TEST_ASSERT(raw_send(&socks[i], "GET / HTTP/1.1\r\nHost: x\r\n\r\n") && raw_read(&socks[i], text, sizeof text, 200, &end) > 0 && strstr(text, "\r\n\r\nok") != NULL,
            "and a request after the quiet second is answered: the keys are remade", "");
    }
    for (int i = 0; i < N; ++i) raw_close(&socks[i]);
    for (int i = 0; i < 3000 && connections() > 0; ++i) proven_time_sleep(2);
    PROVEN_TEST_ASSERT(connections() == 0 && (atomic_load(&count.live) == base || PROVEN_HTTP_STREAM_CHECKS), "closed by their clients, they have given everything back", "");
    proven_loop_stop(g_loop);
    proven_job_group_wait(g_threads, &running);
    proven_http_event_server_destroy(g_server);
    g_server = NULL;
    proven_loop_destroy(g_loop);
    g_loop = NULL;
    proven_tls_config_destroy(tls);
    PROVEN_TEST_ASSERT(atomic_load(&count.live) == 0, "and the server and its configuration give back the rest", "");
}

/* A connection that has been answered and then says nothing is closed after the idle timeout. */
static void idle_case(void) {
    proven_loop_t *loop = NULL;
    proven_http_event_server_t *server = NULL;
    proven_http_event_server_config_t cfg = { .on = { .on_request = quiet_request }, .idle_timeout_ms = 200 };
    proven_net_addr_t at;
    proven_net_conn_t sock;
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &loop) == PROVEN_OK && proven_http_event_server_create(loop, &cfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server with a 200 ms idle timeout", "");
    PROVEN_TEST_ASSERT(proven_net_connect(at, proven_net_deadline_in(5000), &sock) == PROVEN_OK &&
                       proven_net_write_all(&sock, mv("GET / HTTP/1.1\r\nHost: x\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK, "a connection that makes one request", "");
    bool seen = false;
    proven_time_t answered = 0, closed = 0;
    proven_net_deadline_t until = proven_net_deadline_in(5000);
    while (proven_time_monotonic_now() < until && closed == 0) {
        PROVEN_TEST_ASSERT(proven_loop_poll(loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round", "");
        proven_size_t open = proven_http_event_server_connections(server);
        if (!seen && open == 1) { seen = true; answered = proven_time_monotonic_now(); }
        if (seen && open == 0) closed = proven_time_monotonic_now();
    }
    char text[256];
    proven_result_size_t got = proven_net_read(&sock, (proven_mem_mut_t){ .ptr = (proven_byte_t *)text, .size = sizeof text - 1 }, proven_net_deadline_in(2000));
    PROVEN_TEST_ASSERT(got.err == PROVEN_OK && got.value > 12 && memcmp(text, "HTTP/1.1 200", 12) == 0, "it was answered", "");
    PROVEN_TEST_ASSERT(seen && closed != 0 && closed - answered >= 100000000, "and closed by the server after the idle timeout, not before", "");
    got = proven_net_read(&sock, (proven_mem_mut_t){ .ptr = (proven_byte_t *)text, .size = sizeof text }, proven_net_deadline_in(2000));
    PROVEN_TEST_ASSERT(got.err != PROVEN_OK || got.value == 0, "the client sees the end of the connection", "");
    (void)proven_net_close(&sock);
    proven_http_event_server_destroy(server);
    proven_loop_destroy(loop);
}

/* A connection the server is closing is still read from for linger_ms. */
static void linger_case(void) {
    proven_loop_t *loop = NULL;
    proven_http_event_server_t *server = NULL;
    proven_http_event_server_config_t cfg = { .on = { .on_request = quiet_request }, .linger_ms = 1300 };
    proven_net_addr_t at;
    proven_net_conn_t sock;
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &loop) == PROVEN_OK && proven_http_event_server_create(loop, &cfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server that lingers 1300 ms", "");
    PROVEN_TEST_ASSERT(proven_net_connect(at, proven_net_deadline_in(5000), &sock) == PROVEN_OK &&
                       proven_net_write_all(&sock, mv("GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK,
                       "a request that asks for the connection to be closed", "");
    char text[256];
    proven_size_t have = 0;
    proven_time_t answered = 0, closed = 0;
    proven_net_deadline_t until = proven_net_deadline_in(10000);
    while (proven_time_monotonic_now() < until && closed == 0) {
        PROVEN_TEST_ASSERT(proven_loop_poll(loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round", "");
        if (answered == 0) {
            proven_result_size_t got = proven_net_read(&sock, (proven_mem_mut_t){ .ptr = (proven_byte_t *)text + have, .size = sizeof text - 1 - have }, proven_net_deadline_in(0));
            if (got.err == PROVEN_OK) have += got.value;
            text[have] = '\0';
            if (strstr(text, "\r\n\r\n") != NULL) answered = proven_time_monotonic_now();
        } else if (proven_http_event_server_connections(server) == 0) {
            closed = proven_time_monotonic_now();
        }
    }
    PROVEN_TEST_ASSERT(answered != 0 && memcmp(text, "HTTP/1.1 200", 12) == 0 && strstr(text, "\r\nConnection: close\r\n") != NULL, "it is answered, and told the connection ends", "");
    PROVEN_TEST_ASSERT(closed != 0 && closed - answered >= 1200000000, "the server lets go of it after linger_ms, not after the second it would be by default",
        "Inspect ev_linger and ev_arm in net/src/http_event.c.");
    (void)proven_net_close(&sock);
    proven_http_event_server_destroy(server);
    proven_loop_destroy(loop);
}

/* A handler that answers another connection: that one's next request head, already here, must
 * not be read into the memory the running handler's head is in (v0.109.0). */
static proven_http_stream_t *g_nest_waiting;
static char g_nest_before[32], g_nest_after[32], g_nest_second[32];
static int g_nest_second_depth;
static bool g_nest_in_go;

static void nest_who(const proven_http_request_t *head, char out[32]) {
    proven_u8str_view_t v = { 0 };
    out[0] = '\0';
    if (proven_http_header_find(head->headers, head->header_count, PROVEN_LIT("X-Who"), &v) && v.size < 32) { memcpy(out, v.ptr, v.size); out[v.size] = '\0'; }
}

static void nest_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *head) {
    (void)ctx;
    if (proven_u8str_view_eq(head->target, PROVEN_LIT("/wait"))) { g_nest_waiting = s; return; }
    if (proven_u8str_view_eq(head->target, PROVEN_LIT("/second"))) {
        nest_who(head, g_nest_second);
        g_nest_second_depth = g_nest_in_go ? 1 : 0;
    }
    if (proven_u8str_view_eq(head->target, PROVEN_LIT("/go"))) {
        g_nest_in_go = true;
        nest_who(head, g_nest_before);
        if (g_nest_waiting) (void)proven_http_stream_respond(g_nest_waiting, 200, NULL, 0, mv("woke"));
        g_nest_waiting = NULL;
        nest_who(head, g_nest_after);
        g_nest_in_go = false;
    }
    (void)proven_http_stream_respond(s, 200, NULL, 0, mv("ok"));
}

static void nested_case(void) {
    proven_loop_t *loop = NULL;
    proven_http_event_server_t *server = NULL;
    proven_http_event_server_config_t cfg = { .on = { .on_request = nest_request } };
    proven_net_addr_t at;
    proven_net_conn_t a, b;
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &loop) == PROVEN_OK && proven_http_event_server_create(loop, &cfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server", "");
    PROVEN_TEST_ASSERT(proven_net_connect(at, proven_net_deadline_in(5000), &b) == PROVEN_OK &&
                       proven_net_write_all(&b, mv("GET /wait HTTP/1.1\r\nHost: x\r\nX-Who: B\r\n\r\nGET /second HTTP/1.1\r\nHost: x\r\nX-Who: B-second\r\nX-Pad: 1\r\n\r\n"),
                                            proven_net_deadline_in(5000)).err == PROVEN_OK, "B sends two requests at once; the first waits", "");
    proven_net_deadline_t until = proven_net_deadline_in(5000);
    while (!g_nest_waiting && proven_time_monotonic_now() < until) (void)proven_loop_poll(loop, proven_net_deadline_in(5));
    PROVEN_TEST_ASSERT(g_nest_waiting != NULL, "B's first request is held", "");
    PROVEN_TEST_ASSERT(proven_net_connect(at, proven_net_deadline_in(5000), &a) == PROVEN_OK &&
                       proven_net_write_all(&a, mv("GET /go HTTP/1.1\r\nHost: x\r\nX-Who: A\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK,
                       "A's handler answers B", "");
    until = proven_net_deadline_in(5000);
    while (!g_nest_second[0] && proven_time_monotonic_now() < until) (void)proven_loop_poll(loop, proven_net_deadline_in(5));
    PROVEN_TEST_ASSERT(strcmp(g_nest_before, "A") == 0 && strcmp(g_nest_after, "A") == 0,
        "A's head is A's for all of its handler, after answering B too", "Check ev_defer and proven_http_event_request_end_ in net/src/http_event.c.");
    PROVEN_TEST_ASSERT(strcmp(g_nest_second, "B-second") == 0 && g_nest_second_depth == 0,
        "B's second request is read, and handled, once A's handler has returned", "");
    char text[512] = { 0 };
    proven_size_t have = 0;
    until = proven_net_deadline_in(5000);
    while (count_of(text, "HTTP/1.1 200") < 2 && proven_time_monotonic_now() < until) {
        (void)proven_loop_poll(loop, proven_net_deadline_in(5));
        proven_result_size_t got = proven_net_read(&b, (proven_mem_mut_t){ .ptr = (proven_byte_t *)text + have, .size = sizeof text - 1 - have }, proven_net_deadline_in(0));
        if (got.err == PROVEN_OK) have += got.value;
        text[have] = '\0';
    }
    PROVEN_TEST_ASSERT(count_of(text, "HTTP/1.1 200") == 2 && strstr(text, "woke") != NULL && strstr(text, "ok") != NULL, "and B has both answers", "");
    (void)proven_net_close(&a);
    (void)proven_net_close(&b);
    proven_http_event_server_destroy(server);
    for (int i = 0; i < 20; ++i) (void)proven_loop_poll(loop, proven_net_deadline_in(5));
    proven_loop_destroy(loop);
}

/* ---- the graceful end (proven_http_event_server_shutdown) ---- */

typedef struct { proven_http_stream_t *stream; proven_loop_timer_t timer; bool used; } drain_slot_t;
static drain_slot_t g_drain_slots[8];
static int g_drain_ok, g_drain_err, g_drained_calls;
static proven_err_t g_drained_why;
static proven_loop_t *g_drain_loop;

static void drain_answer(void *ctx) { (void)proven_http_stream_respond(((drain_slot_t *)ctx)->stream, 200, NULL, 0, mv("done")); }
/* /half: the head and half the body now - keep-alive, as nothing was ending yet - the rest later. */
static void drain_rest(void *ctx) {
    proven_http_stream_t *st = ((drain_slot_t *)ctx)->stream;
    if (proven_http_stream_write(st, mv("ne")).err == PROVEN_OK) (void)proven_http_stream_end(st);
}

static void drain_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *req) {
    (void)ctx;
    if (req->target.size == 1) { (void)proven_http_stream_respond(s, 200, NULL, 0, mv("hi")); return; }
    if (req->target.size == 6 && memcmp(req->target.ptr, "/never", 6) == 0) return;      /* answered by nobody */
    const bool half = req->target.size == 5 && memcmp(req->target.ptr, "/half", 5) == 0;
    for (int i = 0; i < 8; ++i) {
        if (g_drain_slots[i].used) continue;
        g_drain_slots[i] = (drain_slot_t){ .stream = s, .used = true };
        if (half) {
            if (proven_http_stream_begin(s, 200, NULL, 0, 4) == PROVEN_OK && proven_http_stream_write(s, mv("do")).err == PROVEN_OK)
                proven_loop_timer_set(g_drain_loop, &g_drain_slots[i].timer, 300, drain_rest, &g_drain_slots[i]);
            return;
        }
        proven_loop_timer_set(g_drain_loop, &g_drain_slots[i].timer, 300, drain_answer, &g_drain_slots[i]);      /* /slow */
        return;
    }
}
static void drain_done_cb(void *ctx, proven_http_stream_t *s, proven_err_t why) {
    (void)ctx;
    for (int i = 0; i < 8; ++i) if (g_drain_slots[i].used && g_drain_slots[i].stream == s) g_drain_slots[i].used = false;
    if (why == PROVEN_OK) g_drain_ok++; else g_drain_err++;
}
static void drained(void *ctx, proven_err_t why) { (void)ctx; g_drained_calls++; g_drained_why = why; }

/* A client socket read without waiting, until it ends. */
typedef struct { proven_net_conn_t sock; char text[1024]; proven_size_t have; bool ended; proven_time_t ended_at; } dc_t;
static void dc_read(dc_t *d) {
    if (d->ended) return;
    for (;;) {
        if (d->have == sizeof d->text - 1) return;
        proven_result_size_t got = proven_net_read(&d->sock, (proven_mem_mut_t){ .ptr = (proven_byte_t *)d->text + d->have, .size = sizeof d->text - 1 - d->have }, proven_net_deadline_in(0));
        if (got.err == PROVEN_OK && got.value > 0) { d->have += got.value; d->text[d->have] = '\0'; continue; }
        if (got.err != PROVEN_ERR_TIMEOUT && got.err != PROVEN_ERR_AGAIN) { d->ended = true; d->ended_at = proven_time_monotonic_now(); }
        return;
    }
}
static void dc_pump(proven_loop_t *loop, dc_t *d, int n, proven_u32 ms) {
    proven_net_deadline_t until = proven_net_deadline_in(ms);
    while (proven_time_monotonic_now() < until) {
        PROVEN_TEST_ASSERT(proven_loop_poll(loop, proven_net_deadline_in(5)) == PROVEN_OK, "a round", "");
        for (int i = 0; i < n; ++i) dc_read(&d[i]);
    }
}

static void drain_case(void) {
    proven_loop_t *loop = NULL;
    proven_http_event_server_t *server = NULL;
    proven_http_event_server_config_t cfg = { .on = { .on_request = drain_request, .on_done = drain_done_cb } };
    proven_net_addr_t at;
    static dc_t d[4];
    memset(d, 0, sizeof d);
    g_drain_ok = g_drain_err = g_drained_calls = 0;
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &loop) == PROVEN_OK && proven_http_event_server_create(loop, &cfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server", "");
    g_drain_loop = loop;
    for (int i = 0; i < 4; ++i) PROVEN_TEST_ASSERT(proven_net_connect(at, proven_net_deadline_in(5000), &d[i].sock) == PROVEN_OK, "a connection", "");
    /* 0: answered, and now idle. 1: a request the handler answers after 300 ms. 2: half a
     * request head. 3: a request nobody answers. */
    PROVEN_TEST_ASSERT(proven_net_write_all(&d[0].sock, mv("GET / HTTP/1.1\r\nHost: x\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK, "a request", "");
    dc_pump(loop, d, 4, 100);
    PROVEN_TEST_ASSERT(strstr(d[0].text, "\r\n\r\nhi") != NULL && strstr(d[0].text, "Connection: close") == NULL && !d[0].ended, "answered, and the connection kept", "");
    d[0].have = 0; d[0].text[0] = '\0';
    PROVEN_TEST_ASSERT(proven_net_write_all(&d[1].sock, mv("GET /slow HTTP/1.1\r\nHost: x\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK &&
                       proven_net_write_all(&d[2].sock, mv("GET /slow HTTP/1.1\r\nHo"), proven_net_deadline_in(5000)).err == PROVEN_OK &&
                       proven_net_write_all(&d[3].sock, mv("GET /never HTTP/1.1\r\nHost: x\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK, "three more", "");
    dc_pump(loop, d, 4, 60);
    PROVEN_TEST_ASSERT(proven_http_event_server_connections(server) == 4, "four connections open", "");

    const proven_time_t began = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(proven_http_event_server_shutdown(server, 1500, drained, NULL) == PROVEN_OK, "the server begins to end, with 1.5 s for what is open", "");
    PROVEN_TEST_ASSERT(proven_http_event_server_shutdown(server, 1500, drained, NULL) == PROVEN_ERR_INVALID_STATE, "once", "");
    PROVEN_TEST_ASSERT(proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), NULL) == PROVEN_ERR_INVALID_STATE, "and it is final: no listening again", "");
    dc_pump(loop, d, 4, 100);
    PROVEN_TEST_ASSERT(d[0].ended && d[0].have == 0 && d[0].ended_at - began < 150000000, "the idle connection is closed at once, not at the idle timeout", "");
    /* After that check, not before: a refused connection to a closed port takes Windows a second
     * or so to report, and this wait is not the server's. */
    proven_net_conn_t late;
    bool refused = proven_net_connect(at, proven_net_deadline_in(500), &late) != PROVEN_OK;
    if (!refused) (void)proven_net_close(&late);
    PROVEN_TEST_ASSERT(refused, "a new connection is refused", "");
    PROVEN_TEST_ASSERT(proven_net_write_all(&d[2].sock, mv("st: x\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK, "the half head is finished after the shutdown began", "");
    dc_pump(loop, d, 4, 600);
    PROVEN_TEST_ASSERT(d[1].ended && strstr(d[1].text, "HTTP/1.1 200") == d[1].text && strstr(d[1].text, "\r\nConnection: close\r\n") != NULL && strstr(d[1].text, "\r\n\r\ndone") != NULL,
        "the request in progress is answered in full, told the connection ends, and then it does", "");
    PROVEN_TEST_ASSERT(d[2].ended && strstr(d[2].text, "\r\nConnection: close\r\n") != NULL && strstr(d[2].text, "\r\n\r\ndone") != NULL,
        "a request whose head was arriving is answered the same way: nothing it sent is lost", "");
    PROVEN_TEST_ASSERT(!d[3].ended && g_drained_calls == 0, "the request nobody answers is still open, and the drain not over", "");
    dc_pump(loop, d, 4, 1100);
    PROVEN_TEST_ASSERT(d[3].ended && d[3].have == 0 && d[3].ended_at - began >= 1400000000, "at the deadline it is ended, with no answer", "");
    PROVEN_TEST_ASSERT(g_drained_calls == 1 && g_drained_why == PROVEN_ERR_TIMEOUT && g_drain_ok == 3 && g_drain_err == 1 && proven_http_event_server_connections(server) == 0,
        "on_drained once, with PROVEN_ERR_TIMEOUT; three exchanges ended well and the cut one with an error", "");
    for (int i = 0; i < 4; ++i) (void)proven_net_close(&d[i].sock);
    proven_http_event_server_destroy(server);

    /* Nothing open: over on the next round. Then one request that finishes in time: PROVEN_OK. */
    g_drained_calls = 0;
    PROVEN_TEST_ASSERT(proven_http_event_server_create(loop, &cfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK &&
                       proven_http_event_server_shutdown(server, 5000, drained, NULL) == PROVEN_OK && g_drained_calls == 0, "a server with nothing open begins to end; on_drained is not called inside the call", "");
    dc_pump(loop, d, 0, 60);
    PROVEN_TEST_ASSERT(g_drained_calls == 1 && g_drained_why == PROVEN_OK, "and is called on the next round, with PROVEN_OK", "");
    proven_http_event_server_destroy(server);
    memset(d, 0, sizeof d);
    g_drained_calls = 0;
    PROVEN_TEST_ASSERT(proven_http_event_server_create(loop, &cfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK &&
                       proven_net_connect(at, proven_net_deadline_in(5000), &d[0].sock) == PROVEN_OK &&
                       proven_net_write_all(&d[0].sock, mv("GET /slow HTTP/1.1\r\nHost: x\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK, "another server, and a slow request", "");
    dc_pump(loop, d, 1, 60);
    PROVEN_TEST_ASSERT(proven_http_event_server_shutdown(server, 5000, drained, NULL) == PROVEN_OK, "it begins to end", "");
    dc_pump(loop, d, 1, 1600);                      /* 300 ms of the handler, and up to linger_ms (1 s) after its answer */
    PROVEN_TEST_ASSERT(d[0].ended && strstr(d[0].text, "\r\n\r\ndone") != NULL && g_drained_calls == 1 && g_drained_why == PROVEN_OK,
        "the request finishes inside the deadline: on_drained with PROVEN_OK, well before the 5 s", "");
    (void)proven_net_close(&d[0].sock);
    proven_http_event_server_destroy(server);

    /* A response whose head went out before the shutdown, without Connection: close, and whose
     * body ends after it: the connection is not kept for another request but ends - long before
     * the deadline - and the shutdown is over with PROVEN_OK. */
    memset(d, 0, sizeof d);
    g_drained_calls = 0;
    PROVEN_TEST_ASSERT(proven_http_event_server_create(loop, &cfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK &&
                       proven_net_connect(at, proven_net_deadline_in(5000), &d[0].sock) == PROVEN_OK &&
                       proven_net_write_all(&d[0].sock, mv("GET /half HTTP/1.1\r\nHost: x\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK, "a response begun", "");
    dc_pump(loop, d, 1, 100);
    PROVEN_TEST_ASSERT(strstr(d[0].text, "HTTP/1.1 200") == d[0].text && strstr(d[0].text, "Connection: close") == NULL && !d[0].ended, "its head has gone out, keeping the connection", "");
    const proven_time_t asked = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(proven_http_event_server_shutdown(server, 10000, drained, NULL) == PROVEN_OK, "the server begins to end, with 10 s", "");
    dc_pump(loop, d, 1, 1600);
    PROVEN_TEST_ASSERT(d[0].ended && strstr(d[0].text, "\r\n\r\ndone") != NULL && g_drained_calls == 1 && g_drained_why == PROVEN_OK &&
                       proven_time_monotonic_now() - asked < 3000000000,
        "the body ends, the connection is not kept but ends, and on_drained says PROVEN_OK - not at the 10 s deadline", "Check `reuse` in ev_finish: s->closed_to_new.");
    (void)proven_net_close(&d[0].sock);
    proven_http_event_server_destroy(server);

    /* stop_listening alone: the next HTTP/1.1 response says the connection ends. */
    memset(d, 0, sizeof d);
    PROVEN_TEST_ASSERT(proven_http_event_server_create(loop, &cfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK &&
                       proven_net_connect(at, proven_net_deadline_in(5000), &d[0].sock) == PROVEN_OK, "a server and a connection", "");
    dc_pump(loop, d, 1, 30);
    proven_http_event_server_stop_listening(server);
    PROVEN_TEST_ASSERT(proven_net_write_all(&d[0].sock, mv("GET / HTTP/1.1\r\nHost: x\r\n\r\n"), proven_net_deadline_in(5000)).err == PROVEN_OK, "a request after stop_listening, on the open connection", "");
    dc_pump(loop, d, 1, 200);
    PROVEN_TEST_ASSERT(strstr(d[0].text, "\r\nConnection: close\r\n") != NULL && strstr(d[0].text, "\r\n\r\nhi") != NULL && d[0].ended,
        "after stop_listening alone, an HTTP/1.1 response says Connection: close and its connection ends", "Check the `close` decision in ev_begin: s->closed_to_new.");
    (void)proven_net_close(&d[0].sock);
    proven_http_event_server_destroy(server);
    proven_loop_destroy(loop);
}

int main(void) {
    PROVEN_TEST_SUITE("the event-driven HTTP server",
        "Requests answered at once and later, bodies in pieces with backpressure both ways, pipelining, refusals, time limits and disappearing clients - plain and over TLS - and what an idle connection holds.",
        "Inspect net/src/http_event.c: ev_process for input, ev_flush/ev_progress for output and what follows it, ev_finish for the end of an exchange.");

    g_heap = proven_heap_allocator();
    PROVEN_TEST_ASSERT(tp_build(), "the test's certificates and keys are issued", "");
    PROVEN_TEST_ASSERT(proven_job_system_init(g_heap, 1, 4, &g_threads) == PROVEN_OK && proven_job_system_init(g_heap, 2, 64, &g_workers) == PROVEN_OK, "threads", "");
    proven_cert_store_t *anchors = NULL;
    PROVEN_TEST_ASSERT(proven_cert_store_create(g_heap, &anchors) == PROVEN_OK &&
                       proven_cert_store_add_pem(anchors, (proven_mem_view_t){ (const proven_byte_t *)TP_CA, strlen(TP_CA) }, NULL) == PROVEN_OK, "anchors", "");
    proven_tls_options_t co = { .alloc = g_heap, .anchors = anchors };
    proven_tls_options_t so = { .alloc = g_heap, .certificate_pem = { (const proven_byte_t *)TP_SERVER_ED, strlen(TP_SERVER_ED) }, .private_key_pem = { (const proven_byte_t *)TP_SERVER_ED_KEY, strlen(TP_SERVER_ED_KEY) } };
    PROVEN_TEST_ASSERT(proven_tls_config_create(&co, &g_client_tls) == PROVEN_OK && proven_tls_config_create(&so, &g_server_tls) == PROVEN_OK, "TLS configurations", "");

    PROVEN_TEST_SECTION("making a server", "What a configuration must have.", "Check proven_http_event_server_create.");
    {
        proven_loop_t *loop = NULL;
        proven_http_event_server_t *s = (proven_http_event_server_t *)1;
        proven_http_event_server_config_t none = { 0 }, with_client_tls = { .on = { .on_request = quiet_request }, .tls = g_client_tls };
        PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &loop) == PROVEN_OK, "a loop", "");
        PROVEN_TEST_ASSERT(proven_http_event_server_create(loop, &none, &s) == PROVEN_ERR_INVALID_ARG && s == NULL, "no on_request is PROVEN_ERR_INVALID_ARG", "");
        PROVEN_TEST_ASSERT(proven_http_event_server_create(NULL, &with_client_tls, &s) == PROVEN_ERR_INVALID_ARG, "and so is no loop", "");
        PROVEN_TEST_ASSERT(proven_http_event_server_create(loop, &with_client_tls, &s) == PROVEN_ERR_INVALID_ARG && s == NULL, "a TLS configuration with no certificate cannot serve, and is refused here", "");
        proven_tls_options_t rsa_kex = so;
        rsa_kex.legacy = PROVEN_TLS_LEGACY_RSA_KEY_EXCHANGE;
        proven_tls_config_t *rsa_tls = NULL;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&rsa_kex, &rsa_tls) == PROVEN_OK, "a TLS configuration that names RSA key exchange", "");
        proven_http_event_server_config_t with_rsa_kex = { .on = { .on_request = quiet_request }, .tls = rsa_tls };
        PROVEN_TEST_ASSERT(proven_http_event_server_create(loop, &with_rsa_kex, &s) == PROVEN_ERR_INVALID_ARG && s == NULL, "is refused here too: that key exchange is a client's (v0.78.0)", "");
        proven_tls_config_destroy(rsa_tls);
        proven_http_event_server_destroy(NULL);
        proven_loop_destroy(loop);
    }

    PROVEN_TEST_SECTION("plain HTTP", "Every case over an unencrypted connection.", "");
    cases(false);
    PROVEN_TEST_SECTION("over TLS", "The same cases with the TLS engine between the socket and the parser.", "Check the TLS branches of ev_readable and ev_flush.");
    cases(true);
    PROVEN_TEST_SECTION("over TLS 1.2", "The same cases once more, with clients that speak nothing newer than TLS 1.2.", "Check the TLS branches of ev_readable and ev_flush; the 1.2 handshake itself is test_unit_tls's business.");
    {
        proven_tls_config_t *any = g_client_tls;
        proven_tls_options_t co12 = co;
        co12.max_version = PROVEN_TLS_VERSION_1_2;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&co12, &g_client_tls) == PROVEN_OK, "a client configuration limited to TLS 1.2", "");
        cases(true);
        proven_tls_config_destroy(g_client_tls);
        g_client_tls = any;
    }
    PROVEN_TEST_SECTION("what an idle connection holds", "Three hundred connections that have each made a request and now say nothing.", "Check that ev_process releases the stash and ev_flush the output buffer.");
    memory_case();
    PROVEN_TEST_SECTION("what an idle TLS connection holds", "Forty TLS connections that have each made a request and now say nothing: under 2 KiB each, the connection and the engine together.", "Check that the engine keeps no record buffer or handshake state once idle, and ev_flush the output buffer.");
    memory_case_tls();
    PROVEN_TEST_SECTION("the idle timeout", "A connection that has been answered and then says nothing.", "Check ev_arm: the idle timer is set when an exchange ends with nothing buffered.");
    idle_case();
    PROVEN_TEST_SECTION("the linger time", "A connection that is being closed after its answer.", "Check ev_linger and ev_arm.");
    linger_case();
    PROVEN_TEST_SECTION("a handler that answers another connection", "A held request answered from another's handler, with its connection's next request already here.", "Check ev_defer and proven_http_event_request_end_: no head is read while an on_request runs.");
    nested_case();
    PROVEN_TEST_SECTION("the graceful end", "proven_http_event_server_shutdown with an idle connection, a request in progress, half a request head and a request nobody answers; with nothing open; finishing in time; and stop_listening alone.", "Check proven_http_event_server_shutdown, ev_drain_check and ev_drain_deadline in net/src/http_event.c, and the `close` decision for HTTP/1.1 responses.");
    drain_case();

    proven_tls_config_destroy(g_client_tls); proven_tls_config_destroy(g_server_tls); proven_cert_store_destroy(anchors);
    proven_job_system_close(g_workers); proven_job_system_destroy(g_workers);
    proven_job_system_close(g_threads); proven_job_system_destroy(g_threads);
    PROVEN_TEST_PASS("the event-driven server answers, holds back, refuses and cleans up as it should.");
    return 0;
}
