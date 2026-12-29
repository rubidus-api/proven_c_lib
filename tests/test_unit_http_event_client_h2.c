/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "test_unit_tls_pki.h"
#include "../net/src/proven_internal_http_event_client.h"
#include "../net/src/proven_internal_http_event.h"
#include "../platform/proven_sys_thread.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * HTTP/2 in the event-driven client, over loopback.
 *
 * One thread: the client and the event-driven server it talks to sit on the same loop, and the
 * test drives that loop by hand. The handlers on both sides are the ones an HTTP/1.1 program
 * would write. What is shown is that requests share one connection, that each still ends
 * exactly once, and that an origin which turns out to speak only HTTP/1.1 is served as that
 * without the caller's objects changing under it. That a server which is not this library's
 * agrees is a private program's evidence (Node's http2 server).
 */

static proven_mem_view_t mv(const char *s) { return (proven_mem_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }

static proven_allocator_t g_heap;
static proven_loop_t *g_loop;
static proven_tls_config_t *g_server_tls_h2, *g_server_tls_h1, *g_client_tls;

static proven_byte_t pattern(proven_size_t i) { return (proven_byte_t)('a' + (i * 7 + i / 251) % 26); }

static void spin_until(const bool *flag, proven_u32 ms) {
    proven_net_deadline_t until = proven_net_deadline_in(ms);
    while (!*flag && proven_time_monotonic_now() < until) PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round", "");
}
/* Some rounds, however little of the time the machine gave this process. */
static void spin(proven_u32 ms) { bool never = false; spin_until(&never, ms); for (int i = 0; i < 3; ++i) PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, PROVEN_NET_DONT_WAIT) == PROVEN_OK, "a round", ""); }

// -----------------------------------------------------------------------------
// The server: an ordinary handler
// -----------------------------------------------------------------------------

typedef struct { proven_http_stream_t *stream; proven_loop_timer_t timer; proven_size_t sent, total, got; proven_byte_t *echo; proven_size_t cap; bool echoing; } served_t;
static int g_served, g_served_done, g_served_h2;
#define ZST_PLAIN ((proven_size_t)200000)
static char g_who_target[80], g_who_host[80];      /* what the last /who request looked like to the handler */

static void served_pump(served_t *a) {
    static proven_byte_t piece[8192];
    while (a->sent < a->total) {
        proven_size_t n = a->total - a->sent < sizeof piece ? a->total - a->sent : sizeof piece;
        for (proven_size_t i = 0; i < n; i++) piece[i] = pattern(a->sent + i);
        proven_result_size_t w = proven_http_stream_write(a->stream, (proven_mem_view_t){ piece, n });
        if (w.err != PROVEN_OK) return;
        a->sent += w.value;
        if (w.value < n) return;
    }
    (void)proven_http_stream_end(a->stream);
}

static void served_later(void *ctx) { served_t *a = ctx; (void)proven_http_stream_respond(a->stream, 200, NULL, 0, mv("later")); }

static bool target_is(const proven_http_request_t *req, const char *p) { return req->target.size == strlen(p) && memcmp(req->target.ptr, p, req->target.size) == 0; }
static bool target_starts(const proven_http_request_t *req, const char *p) { return req->target.size >= strlen(p) && memcmp(req->target.ptr, p, strlen(p)) == 0; }

static void srv_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *req) {
    (void)ctx;
    g_served++;
    if (proven_http_stream_protocol(s) == 2) g_served_h2++;
    served_t *a = calloc(1, sizeof *a);
    a->stream = s;
    proven_http_stream_set_user(s, a);
    char num[24] = { 0 };
    if (target_is(req, "/hello")) (void)proven_http_stream_respond(s, 200, NULL, 0, mv("hello"));
    else if (target_starts(req, "/big/") || target_starts(req, "/zip/")) {
        memcpy(num, req->target.ptr + 5, req->target.size - 5 < 23 ? req->target.size - 5 : 23);
        a->total = (proven_size_t)strtoul(num, NULL, 10);
        if (req->target.ptr[1] == 'z') proven_http_stream_compress(s);
        if (proven_http_stream_begin(s, 200, NULL, 0, a->total) == PROVEN_OK) served_pump(a);
    } else if (target_is(req, "/echo")) {
        a->echoing = true;
        if (proven_http_header_count(req->headers, req->header_count, sv("Content-Length")) == 0 && proven_http_header_count(req->headers, req->header_count, sv("Transfer-Encoding")) == 0)
            (void)proven_http_stream_respond(s, 200, NULL, 0, mv(""));
    } else if (target_starts(req, "/who")) {
        proven_u8str_view_t host = { 0 };
        (void)proven_http_header_find(req->headers, req->header_count, sv("Host"), &host);
        snprintf(g_who_target, sizeof g_who_target, "%.*s", (int)req->target.size, (const char *)req->target.ptr);
        snprintf(g_who_host, sizeof g_who_host, "%.*s", (int)host.size, (const char *)host.ptr);
        (void)proven_http_stream_respond(s, 200, NULL, 0, mv("who"));
    } else if (target_is(req, "/zst")) {
        /* A handler's own Zstandard (a frame of two raw blocks, built here): the client must ask
         * for it, and decodes it. */
        static proven_byte_t frame[ZST_PLAIN + 64];
        proven_size_t n = 0;
        const proven_byte_t head[] = { 0x28, 0xb5, 0x2f, 0xfd, 0x00, (17 - 10) << 3 };
        memcpy(frame, head, sizeof head);
        n = sizeof head;
        for (proven_size_t at = 0; at < ZST_PLAIN;) {
            proven_size_t k = ZST_PLAIN - at < 131072 ? ZST_PLAIN - at : 131072;
            const proven_u32 bh = (proven_u32)(k << 3) | (at + k == ZST_PLAIN ? 1u : 0u);
            frame[n++] = (proven_byte_t)bh; frame[n++] = (proven_byte_t)(bh >> 8); frame[n++] = (proven_byte_t)(bh >> 16);
            for (proven_size_t i = 0; i < k; i++) frame[n++] = pattern(at + i);
            at += k;
        }
        proven_u8str_view_t ae = { 0 };
        (void)proven_http_header_find(req->headers, req->header_count, sv("Accept-Encoding"), &ae);
        snprintf(g_who_target, sizeof g_who_target, "%.*s", (int)ae.size, (const char *)ae.ptr);
        const proven_http_header_t ce = { .name = sv("Content-Encoding"), .value = sv("zstd") };
        (void)proven_http_stream_respond(s, 200, &ce, 1, (proven_mem_view_t){ frame, n });
    } else if (target_is(req, "/later")) proven_loop_timer_set(g_loop, &a->timer, 60, served_later, a);
    else if (target_is(req, "/never")) { /* thinking */ }
    else (void)proven_http_stream_respond(s, 404, NULL, 0, mv("no"));
}

static proven_u32 g_srv_win_min, g_srv_win_max;     /* the windows of HTTP/2 request streams, seen as bodies arrive */
static void srv_body(void *ctx, proven_http_stream_t *s, proven_mem_view_t piece, bool last) {
    (void)ctx;
    if (proven_http_stream_protocol(s) == 2 && !last) {
        const proven_u32 w = proven_http_event_h2_test_window_(s);
        if (w && (g_srv_win_min == 0 || w < g_srv_win_min)) g_srv_win_min = w;
        if (w > g_srv_win_max) g_srv_win_max = w;
    }
    served_t *a = proven_http_stream_user(s);
    if (!a || !a->echoing) return;
    if (a->got + piece.size > a->cap) { a->cap = (a->got + piece.size) * 2 + 1024; a->echo = realloc(a->echo, a->cap); }
    if (piece.size) memcpy(a->echo + a->got, piece.ptr, piece.size);
    a->got += piece.size;
    if (last) (void)proven_http_stream_respond(s, 200, NULL, 0, (proven_mem_view_t){ a->echo, a->got });
}

static void srv_writable(void *ctx, proven_http_stream_t *s) { (void)ctx; served_t *a = proven_http_stream_user(s); if (a && a->total) served_pump(a); }
static void srv_done(void *ctx, proven_http_stream_t *s, proven_err_t why) {
    (void)ctx; (void)why;
    served_t *a = proven_http_stream_user(s);
    g_served_done++;
    if (a) { proven_loop_timer_cancel(g_loop, &a->timer); free(a->echo); free(a); }
}

// -----------------------------------------------------------------------------
// The client's side
// -----------------------------------------------------------------------------

typedef struct {
    proven_http_event_request_t *request;
    proven_loop_timer_t timer;
    proven_size_t got, to_send, sent;
    int status, protocol, responses, dones, writables;
    proven_err_t why;
    bool done, bad, plain, pause_once, paused_now, body_while_paused;
    int tag;
    proven_byte_t first[8];
    char coding[8];                     /* the response's Content-Encoding, if any */
} call_t;

static bool g_in_start, g_done_in_start;
static int g_in_write, g_reentered;

static void call_resume(void *ctx) { call_t *c = ctx; c->paused_now = false; proven_http_event_request_resume(c->request); }

static proven_u32 g_pause_ms = 100;         /* how long a call with pause_once stays paused */

static void on_response(void *ctx, proven_http_event_request_t *r, const proven_http_response_t *head) {
    call_t *c = ctx;
    c->responses++;
    c->status = head->status;
    c->protocol = proven_http_event_request_protocol(r);
    proven_u8str_view_t ce;
    c->coding[0] = '\0';
    if (proven_http_header_find(head->headers, head->header_count, sv("Content-Encoding"), &ce) && ce.size < sizeof c->coding) {
        memcpy(c->coding, ce.ptr, ce.size);
        c->coding[ce.size] = '\0';
    }
    if (proven_http_event_request_user(r) != c || head->version_minor != 1) c->bad = true;
    if (c->pause_once) {
        c->pause_once = false;
        c->paused_now = true;
        proven_http_event_request_pause(r);
        proven_loop_timer_set(g_loop, &c->timer, g_pause_ms, call_resume, c);
    }
}

static proven_u32 g_cl_win_min, g_cl_win_max;       /* the windows of HTTP/2 response streams, seen as bodies arrive */
static void on_body(void *ctx, proven_http_event_request_t *r, proven_mem_view_t piece, bool last) {
    (void)last;
    call_t *c = ctx;
    if (!last) {
        const proven_u32 w = proven_http_event_client_h2_test_window_(r);
        if (w && (g_cl_win_min == 0 || w < g_cl_win_min)) g_cl_win_min = w;
        if (w > g_cl_win_max) g_cl_win_max = w;
    }
    if (c->paused_now) c->body_while_paused = true;
    for (proven_size_t i = 0; i < piece.size; i++) {
        if (c->got + i < sizeof c->first) c->first[c->got + i] = piece.ptr[i];
        if (!c->plain && piece.ptr[i] != pattern(c->got + i)) c->bad = true;
    }
    c->got += piece.size;
}

static void call_pump(call_t *c) {
    static proven_byte_t piece[8192];
    while (c->sent < c->to_send) {
        proven_size_t n = c->to_send - c->sent < sizeof piece ? c->to_send - c->sent : sizeof piece;
        for (proven_size_t i = 0; i < n; i++) piece[i] = pattern(c->sent + i);
        g_in_write++;
        proven_result_size_t w = proven_http_event_request_write(c->request, (proven_mem_view_t){ piece, n });
        g_in_write--;
        if (w.err != PROVEN_OK) return;
        c->sent += w.value;
        if (w.value < n) return;
    }
    (void)proven_http_event_request_end(c->request);
}

static void on_writable(void *ctx, proven_http_event_request_t *r) {
    (void)r;
    call_t *c = ctx;
    c->writables++;
    if (g_in_write > 0) g_reentered++;
    call_pump(c);
}

static void on_done(void *ctx, proven_http_event_request_t *r, proven_err_t why) {
    (void)r;
    call_t *c = ctx;
    if (g_in_start) g_done_in_start = true;
    c->dones++;
    c->done = true;
    c->why = why;
    proven_loop_timer_cancel(g_loop, &c->timer);
}

static char g_url[200];
static proven_u16 g_port;
static bool g_https;
static proven_u8str_view_t url(const char *path) {
    int n = snprintf(g_url, sizeof g_url, "%s://127.0.0.1:%u%s", g_https ? "https" : "http", (unsigned)g_port, path);
    return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)g_url, .size = (proven_size_t)n };
}

static proven_err_t start(proven_http_event_client_t *client, call_t *c, const char *method, const char *path, proven_mem_view_t body, proven_u64 body_length) {
    memset(c, 0, sizeof *c);
    proven_http_event_request_options_t o = { .method = sv(method), .url = url(path), .body = body, .body_length = body_length,
        .on = { .on_response = on_response, .on_body = on_body, .on_writable = on_writable, .on_done = on_done }, .ctx = c };
    g_in_start = true;
    proven_err_t e = proven_http_event_client_start(client, &o, &c->request);
    g_in_start = false;
    if (e == PROVEN_OK) proven_http_event_request_set_user(c->request, c);
    return e;
}

static bool g_server_zstd;                  /* the next server offers zstd too */

static proven_http_event_server_t *server_on(const proven_tls_config_t *tls, bool http2, proven_size_t max_streams) {
    proven_http_event_server_config_t cfg = { .on = { srv_request, srv_body, srv_writable, srv_done }, .tls = tls, .http2 = http2, .max_concurrent_streams = max_streams,
                                              .compress_zstd = g_server_zstd };
    g_server_zstd = false;
    proven_http_event_server_t *server = NULL;
    proven_net_addr_t at;
    PROVEN_TEST_ASSERT(proven_http_event_server_create(g_loop, &cfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server", "");
    g_port = at.port;
    g_https = tls != NULL;
    g_served = g_served_done = g_served_h2 = 0;
    return server;
}

static void cases(bool tls) {
    const char *how = tls ? "over TLS, by ALPN" : "in the clear, by prior knowledge";
    g_server_zstd = tls;                    /* in the clear the server compresses in gzip; over TLS, in zstd */
    proven_http_event_server_t *server = server_on(tls ? g_server_tls_h2 : NULL, true, 0);
    proven_http_event_client_config_t ccfg = { .alloc = g_heap, .tls = tls ? g_client_tls : NULL, .http2 = tls, .http2_cleartext = !tls, .decompress = true, .decompress_zstd = true, .idle_timeout_ms = 400 };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client that may speak HTTP/2", how);
    static call_t c, many[40];

    c.plain = true;
    PROVEN_TEST_ASSERT(start(client, &c, "GET", "/hello", mv(""), 0) == PROVEN_OK, "a request is started", how);
    c.plain = true;
    PROVEN_TEST_ASSERT(proven_http_event_request_protocol(c.request) == 1, "while its connection is being made, a request does not yet claim HTTP/2", how);
    spin_until(&c.done, 5000);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.status == 200 && c.got == 5 && memcmp(c.first, "hello", 5) == 0 && c.protocol == 2 && c.responses == 1 && !c.bad,
        "and is answered over HTTP/2, with the user pointer it was given", how);
    PROVEN_TEST_ASSERT(g_served_h2 == 1 && proven_http_event_server_connections(server) == 1 && proven_http_event_client_requests(client) == 0, "the server agrees: one connection, HTTP/2", how);

    /* Forty at once, on the connection that is already there. */
    for (int i = 0; i < 40; i++) { PROVEN_TEST_ASSERT(start(client, &many[i], "GET", i % 2 ? "/big/20000" : "/later", mv(""), 0) == PROVEN_OK, "a request is started", how); many[i].plain = i % 2 == 0; }
    PROVEN_TEST_ASSERT(proven_http_event_client_requests(client) == 40, "forty requests are under way", how);
    for (int i = 0; i < 40; i++) spin_until(&many[i].done, 8000);
    bool all = true;
    for (int i = 0; i < 40; i++) all = all && many[i].done && many[i].why == PROVEN_OK && many[i].status == 200 && many[i].dones == 1 && !many[i].bad && many[i].got == (proven_size_t)(i % 2 ? 20000 : 5) && many[i].protocol == 2;
    PROVEN_TEST_ASSERT(all && proven_http_event_server_connections(server) == 1, "all forty are answered in full, each ended once - on the one connection", how);

    /* Bodies: down, compressed, up from memory, up in pieces of known and of unknown length. */
    PROVEN_TEST_ASSERT(start(client, &c, "GET", "/big/400000", mv(""), 0) == PROVEN_OK, "a large download", how);
    spin_until(&c.done, 8000);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.got == 400000 && !c.bad, "arrives whole", how);
    PROVEN_TEST_ASSERT(start(client, &c, "GET", "/zip/300000", mv(""), 0) == PROVEN_OK, "a compressed download", how);
    spin_until(&c.done, 8000);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.got == 300000 && !c.bad, "is delivered decoded, every byte", how);
    PROVEN_TEST_ASSERT(strcmp(c.coding, tls ? "zstd" : "gzip") == 0, "compressed by the server in zstd where it offers it, in gzip where it does not", how);
    PROVEN_TEST_ASSERT(start(client, &c, "GET", "/zst", mv(""), 0) == PROVEN_OK, "a download in Zstandard", how);
    spin_until(&c.done, 8000);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.got == ZST_PLAIN && !c.bad && strcmp(g_who_target, "zstd, gzip") == 0,
        "asked for with decompress_zstd, and delivered decoded", how);
    PROVEN_TEST_ASSERT(start(client, &c, "HEAD", "/big/5000", mv(""), 0) == PROVEN_OK, "HEAD", how);
    spin_until(&c.done, 5000);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.status == 200 && c.got == 0, "has a head and no body", how);
    static proven_byte_t up[200000];
    for (proven_size_t i = 0; i < sizeof up; i++) up[i] = pattern(i);
    PROVEN_TEST_ASSERT(start(client, &c, "POST", "/echo", (proven_mem_view_t){ up, sizeof up }, 0) == PROVEN_OK, "a body held in memory, larger than a window", how);
    spin_until(&c.done, 8000);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.got == sizeof up && !c.bad, "is sent whole and echoed whole", how);
    for (int unknown = 0; unknown < 2; unknown++) {
        PROVEN_TEST_ASSERT(start(client, &c, "POST", "/echo", mv(""), unknown ? PROVEN_HTTP_EVENT_LENGTH_UNKNOWN : 150000) == PROVEN_OK, "a body to be written in pieces", how);
        c.to_send = 150000;
        call_pump(&c);
        spin_until(&c.done, 8000);
        PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.got == 150000 && !c.bad && c.writables > 0, unknown ? "of unknown length: written as the windows allow, echoed whole" : "of known length: written as the windows allow, echoed whole", how);
    }
    PROVEN_TEST_ASSERT(g_reentered == 0, "on_writable is never called from inside the caller's own write", how);

    /* Pause: nothing of the body until resume, and then all of it - decoded, if it was compressed. */
    for (int zip = 0; zip < 2; zip++) {
        PROVEN_TEST_ASSERT(start(client, &c, "GET", zip ? "/zip/200000" : "/big/200000", mv(""), 0) == PROVEN_OK, "a download that will be paused at its head", how);
        c.pause_once = true;
        spin_until(&c.done, 8000);
        PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.got == 200000 && !c.bad && !c.body_while_paused, zip ? "a paused compressed download is held back and then delivered decoded" : "a paused download is held back and then delivered whole", how);
    }

    /* Giving up, and a server that does not answer: one request ends; the connection does not. */
    PROVEN_TEST_ASSERT(start(client, &c, "GET", "/never", mv(""), 0) == PROVEN_OK, "a request that will be given up", how);
    spin(50);
    PROVEN_TEST_ASSERT(!c.done, "still waiting for its answer when it is given up", how);     /* (abort after on_done is the caller's fault) */
    proven_http_event_request_abort(c.request);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_ERR_RESET && c.dones == 1, "an aborted request ends at once, with PROVEN_ERR_RESET", how);
    c.plain = true;
    PROVEN_TEST_ASSERT(start(client, &c, "GET", "/hello", mv(""), 0) == PROVEN_OK, "the next request", how);
    c.plain = true;
    spin_until(&c.done, 5000);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.got == 5 && proven_http_event_server_connections(server) == 1, "goes over the same connection", how);
    PROVEN_TEST_ASSERT(!g_done_in_start, "on_done was never called from inside proven_http_event_client_start", how);

    /* An idle connection is let go, and the next request makes another. */
    spin(700);
    PROVEN_TEST_ASSERT(proven_http_event_server_connections(server) == 0, "left idle past the idle timeout, the connection is closed", how);
    PROVEN_TEST_ASSERT(start(client, &c, "GET", "/hello", mv(""), 0) == PROVEN_OK, "a request after that", how);
    c.plain = true;
    spin_until(&c.done, 5000);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.protocol == 2 && proven_http_event_server_connections(server) == 1, "makes a new connection and is answered", how);

    /* Destroying the client ends what is open, each once. */
    for (int i = 0; i < 5; i++) PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/never", mv(""), 0) == PROVEN_OK, "a request that will not be answered", how);
    spin(100);
    proven_http_event_client_destroy(client);
    bool cut = true;
    for (int i = 0; i < 5; i++) cut = cut && many[i].done && many[i].dones == 1 && many[i].why == PROVEN_ERR_RESET;
    PROVEN_TEST_ASSERT(cut, "a client destroyed with requests open tells each, once, that it was cut off", how);
    spin(100);
    proven_http_event_server_destroy(server);
    PROVEN_TEST_ASSERT(g_served == g_served_done, "and the server's handlers each saw their end", how);
}

// -----------------------------------------------------------------------------
// The test as an HTTP/2 server: the engine and a socket, driven by hand between rounds
// -----------------------------------------------------------------------------

typedef struct {
    proven_net_conn_t conn;
    proven_h2_conn_t *engine;
    proven_u32 ids[16];                /* the requests that came, in the order they came */
    char paths[16][24];
    proven_size_t bodies[16];
    int n;
    bool eof, broken;
} h2peer_t;

static proven_u32 g_peer_window;      /* what the next scripted server lets a client send before it reads. 0: the default */

static bool h2peer_accept(proven_net_listener_t *l, h2peer_t *p, proven_u32 max_streams, int rounds) {
    memset(p, 0, sizeof *p);
    bool got = false;
    for (int i = 0; i < rounds && !got; ++i) { spin(5); got = proven_net_accept(l, PROVEN_NET_DONT_WAIT, &p->conn, NULL) == PROVEN_OK; }
    if (!got) return false;
    proven_h2_config_t cfg = { .alloc = g_heap, .server = true, .max_concurrent_streams = max_streams, .initial_window = g_peer_window };
    return proven_h2_conn_create(&cfg, &p->engine) == PROVEN_OK;
}

static void h2peer_flush(h2peer_t *p) {
    proven_mem_view_t out = proven_h2_conn_pending_output(p->engine);
    if (out.size == 0) return;
    if (proven_net_write_all(&p->conn, out, proven_net_deadline_in(5000)).err != PROVEN_OK) p->broken = true;
    proven_h2_conn_output_sent(p->engine, out.size);
}

static void h2peer_turn(h2peer_t *p) {
    static proven_byte_t in[65536];
    spin(5);
    proven_result_size_t got = proven_net_read(&p->conn, (proven_mem_mut_t){ in, sizeof in }, PROVEN_NET_DONT_WAIT);
    if (got.err == PROVEN_ERR_EOF) p->eof = true;
    proven_size_t pos = 0, n = got.err == PROVEN_OK ? got.value : 0;
    for (;;) {
        proven_size_t used = 0;
        proven_h2_event_t ev;
        if (proven_h2_conn_feed(p->engine, (proven_mem_view_t){ in + pos, n - pos }, &used, &ev) != PROVEN_OK) { p->broken = true; break; }
        pos += used;
        if (ev.kind == PROVEN_H2_EVENT_HEADERS && p->n < 16) {
            p->ids[p->n] = ev.stream_id;
            snprintf(p->paths[p->n], sizeof p->paths[0], "%.*s", (int)ev.request.path.size, (const char *)ev.request.path.ptr);
            p->n++;
        } else if (ev.kind == PROVEN_H2_EVENT_DATA) {
            for (int i = 0; i < p->n; i++) if (p->ids[i] == ev.stream_id) p->bodies[i] += ev.data.size;
            proven_h2_conn_consumed(p->engine, ev.stream_id, ev.data.size);
        } else if (ev.kind == PROVEN_H2_EVENT_NONE && pos == n) break;
    }
    h2peer_flush(p);
}

/* Until so many requests have come. */
static bool h2peer_has(h2peer_t *p, int n) {
    for (int i = 0; i < 400 && p->n < n && !p->broken; ++i) h2peer_turn(p);
    return p->n >= n && !p->broken;
}

static bool h2peer_answer(h2peer_t *p, int which) {
    proven_http_header_t head = { sv(":status"), sv("200") };
    bool ok = proven_h2_conn_submit_response(p->engine, p->ids[which], &head, 1, false) == PROVEN_OK &&
              proven_h2_conn_send_data(p->engine, p->ids[which], mv("ok"), true).value == 2;
    h2peer_flush(p);
    return ok;
}

static bool h2peer_refuse(h2peer_t *p, int which) {
    bool ok = proven_h2_conn_reset(p->engine, p->ids[which], PROVEN_H2_REFUSED_STREAM) == PROVEN_OK;
    h2peer_flush(p);
    return ok;
}

/* A goodbye that names the last request acted on, written past the engine: the test goes on
 * answering what it likes. */
static bool h2peer_goodbye(h2peer_t *p, proven_u32 last) {
    proven_byte_t frame[64];
    proven_size_t len = 0;
    return proven_h2_write_goaway((proven_mem_mut_t){ frame, sizeof frame }, &len, last, PROVEN_H2_NO_ERROR, (proven_mem_view_t){ 0 }) == PROVEN_OK &&
           proven_net_write_all(&p->conn, (proven_mem_view_t){ frame, len }, proven_net_deadline_in(5000)).err == PROVEN_OK;
}

static void h2peer_end(h2peer_t *p) { proven_h2_conn_destroy(p->engine); p->engine = NULL; (void)proven_net_close(&p->conn); }

/* A response head - with a content-length when `length` is not null - and `body`, without
 * END_STREAM, and then RST_STREAM with `code`. */
static bool h2peer_reset_after(h2peer_t *p, int which, const char *length, const char *body, proven_u32 code) {
    proven_http_header_t head[2] = { { sv(":status"), sv("200") }, { sv("content-length"), sv(length ? length : "") } };
    bool ok = proven_h2_conn_submit_response(p->engine, p->ids[which], head, length ? 2 : 1, false) == PROVEN_OK &&
              proven_h2_conn_send_data(p->engine, p->ids[which], mv(body), false).value == strlen(body) &&
              proven_h2_conn_reset(p->engine, p->ids[which], code) == PROVEN_OK;
    h2peer_flush(p);
    return ok;
}

/* The heap, and a switch that makes it refuse: for what a client does when it cannot begin. */
static bool g_refuse_memory;
static proven_result_mem_mut_t stingy_alloc(void *ctx, proven_size_t size, proven_size_t align) {
    (void)ctx;
    if (g_refuse_memory) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    return g_heap.alloc_fn(g_heap.ctx, size, align);
}
static proven_allocator_t stingy(void) { proven_allocator_t a = g_heap; a.alloc_fn = stingy_alloc; return a; }

static bool call_ok(const call_t *c) { return c->done && c->why == PROVEN_OK && c->dones == 1 && c->responses == 1 && c->got == 2 && memcmp(c->first, "ok", 2) == 0; }

/* A server that ends a response with RST_STREAM and NO_ERROR where END_STREAM belongs, after
 * every byte its content-length declared: the response is complete. One byte short, without a
 * length or with another code, it is not. */
/* A response head over the client's max_head_bytes, written by hand past the engine (which would
 * honour the client's SETTINGS_MAX_HEADER_LIST_SIZE and refuse to send it): :status 200 from the
 * static table and a literal field of 700 bytes, not indexed. */
static void big_head(void) {
    proven_net_listener_t l;
    proven_net_addr_t at;
    static h2peer_t a;
    static call_t c;
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &l, &at) == PROVEN_OK, "a listener the test answers on, as an HTTP/2 server", "");
    g_port = at.port; g_https = false;
    proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true, .max_head_bytes = 600 };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client that takes heads of 600 bytes", "");
    PROVEN_TEST_ASSERT(start(client, &c, "GET", "/big-head", mv(""), 0) == PROVEN_OK, "a request is started", "");
    c.plain = true;
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &a, 16, 400) && h2peer_has(&a, 1), "it reaches the server", "");
    static proven_byte_t frame[9 + 1 + 7 + 3 + 700];
    proven_size_t n = 9;
    frame[n++] = 0x88;                                       /* :status 200 */
    frame[n++] = 0x00; frame[n++] = 5; memcpy(frame + n, "x-big", 5); n += 5;
    frame[n++] = 0x7f; frame[n++] = 0xbd; frame[n++] = 0x04; /* 700 = 127 + 573 */
    memset(frame + n, 'a', 700); n += 700;
    const proven_size_t len = n - 9;
    const proven_u32 id = a.ids[0];
    frame[0] = (proven_byte_t)(len >> 16); frame[1] = (proven_byte_t)(len >> 8); frame[2] = (proven_byte_t)len;
    frame[3] = 0x01; frame[4] = 0x05;                        /* HEADERS, END_STREAM | END_HEADERS */
    frame[5] = (proven_byte_t)(id >> 24); frame[6] = (proven_byte_t)(id >> 16); frame[7] = (proven_byte_t)(id >> 8); frame[8] = (proven_byte_t)id;
    PROVEN_TEST_ASSERT(proven_net_write_all(&a.conn, (proven_mem_view_t){ frame, n }, proven_net_deadline_in(5000)).err == PROVEN_OK, "the server sends a head with a 700-byte field", "");
    spin_until(&c.done, 5000);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_ERR_OUT_OF_BOUNDS && c.dones == 1 && c.responses == 0 && c.got == 0,
        "a head over max_head_bytes: PROVEN_ERR_OUT_OF_BOUNDS, as over HTTP/1.1 and HTTP/3, nothing delivered", "");
    h2peer_end(&a);
    proven_http_event_client_destroy(client);
    (void)proven_net_listener_close(&l);
    spin(20);
}

static void reset_after_length(void) {
    proven_net_listener_t l;
    proven_net_addr_t at;
    static h2peer_t a;
    static call_t c[6];
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &l, &at) == PROVEN_OK, "a listener the test answers on, as an HTTP/2 server", "");
    g_port = at.port; g_https = false;
    proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
    static const char *paths[6] = { "/full", "/short", "/no-length", "/cancel", "/paused", "/early" };
    for (int i = 0; i < 6; i++) {
        PROVEN_TEST_ASSERT(start(client, &c[i], i == 5 ? "POST" : "GET", paths[i], mv(""), i == 5 ? 300000 : 0) == PROVEN_OK, "a request is started", "");
        c[i].plain = true;
        if (i == 4) c[i].pause_once = true;                                  /* paused when its head comes, for g_pause_ms */
        if (i == 5) c[i].to_send = 300000;                                   /* a body far larger than the server reads before it answers */
    }
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &a, 16, 400) && h2peer_has(&a, 6), "all six reach the server", "");
    int at_[6];
    for (int i = 0; i < 6; i++) { at_[i] = -1; for (int j = 0; j < a.n; j++) if (strcmp(a.paths[j], paths[i]) == 0) at_[i] = j; }
    PROVEN_TEST_ASSERT(at_[0] >= 0 && at_[1] >= 0 && at_[2] >= 0 && at_[3] >= 0 && at_[4] >= 0 && at_[5] >= 0, "each by its path", "");
    PROVEN_TEST_ASSERT(h2peer_reset_after(&a, at_[0], "5", "hello", PROVEN_H2_NO_ERROR) && h2peer_reset_after(&a, at_[1], "6", "hello", PROVEN_H2_NO_ERROR) &&
                       h2peer_reset_after(&a, at_[2], (void *)0, "hello", PROVEN_H2_NO_ERROR) && h2peer_reset_after(&a, at_[3], "5", "hello", PROVEN_H2_CANCEL) &&
                       h2peer_reset_after(&a, at_[4], "5", "hello", PROVEN_H2_NO_ERROR) && h2peer_reset_after(&a, at_[5], "5", "hello", PROVEN_H2_NO_ERROR),
        "the server answers each with five bytes and a reset", "");
    for (int i = 0; i < 6; i++) spin_until(&c[i].done, 5000);
    for (int i = 0; i < 20; i++) h2peer_turn(&a);
    PROVEN_TEST_ASSERT(c[0].done && c[0].why == PROVEN_OK && c[0].dones == 1 && c[0].responses == 1 && c[0].got == 5 && memcmp(c[0].first, "hello", 5) == 0,
        "every byte content-length declared, then RST_STREAM with NO_ERROR: the response, complete - PROVEN_OK", "");
    PROVEN_TEST_ASSERT(c[1].done && c[1].why == PROVEN_ERR_RESET && c[1].dones == 1 && c[1].got == 5, "one byte short of its length: PROVEN_ERR_RESET, as before", "");
    PROVEN_TEST_ASSERT(c[2].done && c[2].why == PROVEN_ERR_RESET && c[2].dones == 1, "no length to say it is whole: PROVEN_ERR_RESET", "");
    PROVEN_TEST_ASSERT(c[3].done && c[3].why == PROVEN_ERR_RESET && c[3].dones == 1, "every byte, but a code other than NO_ERROR: PROVEN_ERR_RESET", "");
    PROVEN_TEST_ASSERT(c[4].done && c[4].why == PROVEN_OK && c[4].dones == 1 && c[4].got == 5 && !c[4].body_while_paused,
        "a request paused when the body and the reset came: given the body when resumed, then PROVEN_OK", "");
    PROVEN_TEST_ASSERT(c[5].done && c[5].why == PROVEN_OK && c[5].dones == 1 && c[5].got == 5 && c[5].sent < c[5].to_send,
        "a request whose body was still going out: the complete response is PROVEN_OK, and the rest of the body is not sent", "");
    PROVEN_TEST_ASSERT(!a.broken && !a.eof, "and the connection goes on", "");
    h2peer_end(&a);
    proven_http_event_client_destroy(client);
    (void)proven_net_listener_close(&l);
    spin(20);
}

static void retries(void) {
    proven_net_listener_t l;
    proven_net_addr_t at;
    static h2peer_t a, b, d;
    static call_t many[5], one;
    static proven_byte_t large[3000];
    for (proven_size_t i = 0; i < sizeof large; i++) large[i] = pattern(i);
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &l, &at) == PROVEN_OK, "a listener the test answers on, as an HTTP/2 server", "");
    g_port = at.port; g_https = false;
    proven_http_event_client_config_t ccfg = { .alloc = stingy(), .http2_cleartext = true, .retry_unsent = 1 };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client that puts a request again once", "");

    /* A goodbye with requests waiting: they move to a new connection, in the order of starting. */
    static const char *paths[5] = { "/r0", "/r1", "/r2", "/r3", "/r4" };
    for (int i = 0; i < 5; i++) { PROVEN_TEST_ASSERT(start(client, &many[i], i == 3 ? "POST" : "GET", paths[i], i == 3 ? (proven_mem_view_t){ large, sizeof large } : mv(""), 0) == PROVEN_OK, "a request is started", ""); many[i].plain = true; }
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &a, 2, 400) && h2peer_has(&a, 2) && strcmp(a.paths[0], "/r0") == 0 && strcmp(a.paths[1], "/r1") == 0, "at a limit of two streams the first two are sent, and three wait", "");
    PROVEN_TEST_ASSERT(h2peer_goodbye(&a, a.ids[1]), "the server says goodbye, having taken both", "");
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &b, 2, 400) && h2peer_has(&b, 2) && strcmp(b.paths[0], "/r2") == 0 && strcmp(b.paths[1], "/r3") == 0,
        "the three that waited are not ended: they go to a new connection, the oldest first", "");
    PROVEN_TEST_ASSERT(!many[2].done && !many[3].done && !many[4].done && proven_http_event_client_requests(client) == 5, "and nothing was told of the goodbye", "");
    PROVEN_TEST_ASSERT(h2peer_answer(&a, 0) && h2peer_answer(&a, 1) && h2peer_answer(&b, 0) && h2peer_answer(&b, 1) && h2peer_has(&b, 3) && strcmp(b.paths[2], "/r4") == 0 && h2peer_answer(&b, 2),
        "both connections answer what they have", "");
    for (int i = 0; i < 5; i++) spin_until(&many[i].done, 5000);
    bool all = true;
    for (int i = 0; i < 5; i++) all = all && call_ok(&many[i]);
    PROVEN_TEST_ASSERT(all && b.bodies[1] == sizeof large, "all five are answered, once each, and the body of the one that had one arrived whole on the new connection", "");
    h2peer_end(&a);

    /* A goodbye that names a request it did not take: that one was sent, and is sent again. */
    PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/taken", mv(""), 0) == PROVEN_OK && start(client, &many[1], "POST", "/not-taken", (proven_mem_view_t){ large, sizeof large }, 0) == PROVEN_OK &&
                       h2peer_has(&b, 5), "two requests on the connection that is left", "");
    many[0].plain = many[1].plain = true;
    PROVEN_TEST_ASSERT(h2peer_goodbye(&b, b.ids[3]) && h2peer_accept(&l, &a, 2, 400) && h2peer_has(&a, 1) && strcmp(a.paths[0], "/not-taken") == 0,
        "a goodbye that leaves the second out: it comes again on a new connection", "");
    for (int i = 0; i < 100 && a.bodies[0] < sizeof large; i++) h2peer_turn(&a);
    PROVEN_TEST_ASSERT(a.bodies[0] == sizeof large && h2peer_answer(&a, 0) && h2peer_answer(&b, 3), "with its body, which the client still had; both are answered", "");
    spin_until(&many[0].done, 5000); spin_until(&many[1].done, 5000);
    PROVEN_TEST_ASSERT(call_ok(&many[0]) && call_ok(&many[1]), "and each ends once, with its response", "");
    h2peer_end(&b);

    /* One stream refused on a connection that goes on: the request is put on it again. */
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/refused-once", mv(""), 0) == PROVEN_OK && h2peer_has(&a, 2) && h2peer_refuse(&a, 1), "a request, and its stream refused", "");
    one.plain = true;
    PROVEN_TEST_ASSERT(h2peer_has(&a, 3) && strcmp(a.paths[2], "/refused-once") == 0 && a.ids[2] != a.ids[1] && !h2peer_accept(&l, &d, 2, 6) && h2peer_answer(&a, 2),
        "it comes again on the same connection, on a new stream", "");
    spin_until(&one.done, 5000);
    PROVEN_TEST_ASSERT(call_ok(&one), "and is answered, with one on_done", "");
    /* Refused twice, with one try more allowed: the caller is told. */
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/refused-twice", mv(""), 0) == PROVEN_OK && h2peer_has(&a, 4) && h2peer_refuse(&a, 3) && h2peer_has(&a, 5) && h2peer_refuse(&a, 4), "a request refused, and refused again", "");
    spin_until(&one.done, 5000);
    for (int i = 0; i < 6; i++) h2peer_turn(&a);
    PROVEN_TEST_ASSERT(one.done && one.why == PROVEN_ERR_AGAIN && one.dones == 1 && one.responses == 0 && a.n == 5, "retry_unsent of one: PROVEN_ERR_AGAIN after the second refusal, and no third sending", "");
    /* Not once a response has begun. */
    proven_http_header_t head = { sv(":status"), sv("200") };
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/answered-then-refused", mv(""), 0) == PROVEN_OK && h2peer_has(&a, 6) &&
                       proven_h2_conn_submit_response(a.engine, a.ids[5], &head, 1, false) == PROVEN_OK, "a request, and the head of a response", "");
    h2peer_flush(&a);
    spin(30);
    PROVEN_TEST_ASSERT(one.responses == 1 && h2peer_refuse(&a, 5), "then its stream refused", "");
    spin_until(&one.done, 5000);
    for (int i = 0; i < 6; i++) h2peer_turn(&a);
    PROVEN_TEST_ASSERT(one.done && one.why == PROVEN_ERR_AGAIN && one.dones == 1 && one.responses == 1 && a.n == 6, "after on_response nothing is sent again: the caller has seen an answer begin", "");
    /* Nor a request whose body is written in pieces. */
    PROVEN_TEST_ASSERT(start(client, &one, "POST", "/pieces", mv(""), 3) == PROVEN_OK && h2peer_has(&a, 7) && h2peer_refuse(&a, 6), "a request whose body is to be written, refused", "");
    spin_until(&one.done, 5000);
    for (int i = 0; i < 6; i++) h2peer_turn(&a);
    PROVEN_TEST_ASSERT(one.done && one.why == PROVEN_ERR_AGAIN && one.dones == 1 && a.n == 7, "PROVEN_ERR_AGAIN: the client does not have its body to send again", "");

    /* The connection lost with a request waiting for a stream: sent, it is PROVEN_ERR_RESET;
     * waiting, it goes to a new connection. */
    PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/s0", mv(""), 0) == PROVEN_OK && start(client, &many[1], "GET", "/s1", mv(""), 0) == PROVEN_OK &&
                       start(client, &many[2], "GET", "/waits", mv(""), 0) == PROVEN_OK && h2peer_has(&a, 9), "two requests on streams, and a third behind the limit", "");
    many[2].plain = true;
    h2peer_end(&a);
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &b, 2, 400) && h2peer_has(&b, 1) && strcmp(b.paths[0], "/waits") == 0 && h2peer_answer(&b, 0), "the server goes away: the one that waited comes on a new connection", "");
    for (int i = 0; i < 3; i++) spin_until(&many[i].done, 5000);
    PROVEN_TEST_ASSERT(many[0].why == PROVEN_ERR_RESET && many[1].why == PROVEN_ERR_RESET && many[0].dones == 1 && many[1].dones == 1 && call_ok(&many[2]),
        "and is answered; the two that were sent end with PROVEN_ERR_RESET, as they did - the server may have acted on them", "");

    /* Each goodbye counts: with one try more, a second goodbye is the end. */
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/twice-goodbye", mv(""), 0) == PROVEN_OK && h2peer_has(&b, 2) && h2peer_goodbye(&b, b.ids[0]), "a request, and a goodbye that leaves it out", "");
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &a, 2, 400) && h2peer_has(&a, 1) && strcmp(a.paths[0], "/twice-goodbye") == 0 && h2peer_goodbye(&a, 0), "it comes on a new connection, which says goodbye too", "");
    spin_until(&one.done, 5000);
    PROVEN_TEST_ASSERT(one.done && one.why == PROVEN_ERR_AGAIN && one.dones == 1 && !h2peer_accept(&l, &d, 2, 6), "retry_unsent of one: PROVEN_ERR_AGAIN, and no third connection", "");
    h2peer_end(&a); h2peer_end(&b);

    /* To a connection that is already there: a second goodbye, lower than the first, leaves
     * out a request the first had taken - and by then the origin has another connection. */
    PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/x", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 2, 400) && h2peer_has(&a, 1) && h2peer_goodbye(&a, a.ids[0]), "a request, and a goodbye that takes it", "");
    many[0].plain = true;
    spin(20);
    PROVEN_TEST_ASSERT(start(client, &many[1], "GET", "/y", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &b, 2, 400) && h2peer_has(&b, 1) && strcmp(b.paths[0], "/y") == 0 && h2peer_answer(&b, 0), "the next request makes a new connection, and is answered", "");
    many[1].plain = true;
    spin_until(&many[1].done, 5000);
    PROVEN_TEST_ASSERT(call_ok(&many[1]) && !many[0].done && h2peer_goodbye(&a, 0), "then the first server says goodbye again, and this time leaves the request out", "");
    PROVEN_TEST_ASSERT(h2peer_has(&b, 2) && strcmp(b.paths[1], "/x") == 0 && !h2peer_accept(&l, &d, 2, 6) && h2peer_answer(&b, 1), "it comes on the connection the origin already has, and on no third", "");
    spin_until(&many[0].done, 5000);
    PROVEN_TEST_ASSERT(call_ok(&many[0]), "and is answered there", "");
    h2peer_end(&a); h2peer_end(&b);
    spin(30);

    /* A client destroyed with a request waiting does not put it anywhere. */
    PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/s0", mv(""), 0) == PROVEN_OK && start(client, &many[1], "GET", "/s1", mv(""), 0) == PROVEN_OK &&
                       start(client, &many[2], "GET", "/waits", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 2, 400) && h2peer_has(&a, 2), "two on streams and one waiting", "");
    proven_http_event_client_destroy(client);
    PROVEN_TEST_ASSERT(many[0].done && many[1].done && many[2].done && many[2].why == PROVEN_ERR_AGAIN && many[2].dones == 1 && !h2peer_accept(&l, &d, 2, 6),
        "destroyed: all three end, the waiting one with PROVEN_ERR_AGAIN as it did, and no connection is made for it", "");
    h2peer_end(&a);

    /* With two tries more, the second goodbye is survived; and the time limits are each try's. */
    ccfg.retry_unsent = 2;
    ccfg.connect_timeout_ms = 300;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client that puts a request again twice, and waits 300 ms to be connected", "");
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/third-time", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 2, 400) && h2peer_has(&a, 1) && h2peer_goodbye(&a, 0) &&
                       h2peer_accept(&l, &b, 2, 400) && h2peer_has(&b, 1) && h2peer_goodbye(&b, 0) && h2peer_accept(&l, &d, 2, 400) && h2peer_has(&d, 1) && strcmp(d.paths[0], "/third-time") == 0 && h2peer_answer(&d, 0),
        "a request meets two goodbyes and is answered on the third connection", "");
    one.plain = true;
    spin_until(&one.done, 5000);
    PROVEN_TEST_ASSERT(call_ok(&one), "with one on_done and one response", "");
    h2peer_end(&a); h2peer_end(&b);
    const proven_time_t t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/slow-second", mv(""), 0) == PROVEN_OK && h2peer_has(&d, 2), "a request on the connection that is left", "");
    spin(200);
    PROVEN_TEST_ASSERT(h2peer_goodbye(&d, d.ids[0]) && h2peer_accept(&l, &a, 2, 400), "200 ms later a goodbye leaves it out, and the new connection is taken by a server that says nothing", "");
    spin_until(&one.done, 5000);
    PROVEN_TEST_ASSERT(one.done && one.why == PROVEN_ERR_TIMEOUT && one.dones == 1 && proven_time_monotonic_now() - t0 > 450000000,
        "PROVEN_ERR_TIMEOUT after connect_timeout_ms of the second try, counted from that try - and a time limit is not tried again", "");
    PROVEN_TEST_ASSERT(!h2peer_accept(&l, &b, 2, 6), "no third connection", "");
    h2peer_end(&a); h2peer_end(&d);

    /* A server that is not HTTP/2 is not asked again. */
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/not-h2", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 2, 400), "a request, and a server that takes the connection", "");
    h2peer_end(&a);
    spin_until(&one.done, 5000);
    PROVEN_TEST_ASSERT(one.done && one.why == PROVEN_ERR_UNSUPPORTED && one.dones == 1 && !h2peer_accept(&l, &b, 2, 6), "and closes it without a word: PROVEN_ERR_UNSUPPORTED, and it is not tried again", "");

    /* A try that cannot be begun ends the request as that try would have. */
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/no-memory", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 2, 400) && h2peer_has(&a, 1), "a request on a stream", "");
    spin(20);
    g_refuse_memory = true;
    PROVEN_TEST_ASSERT(h2peer_goodbye(&a, 0), "a goodbye that leaves the request out, with no memory to be had for a new connection", "");
    spin_until(&one.done, 5000);
    g_refuse_memory = false;
    PROVEN_TEST_ASSERT(one.done && one.why == PROVEN_ERR_NOMEM && one.dones == 1 && one.responses == 0 && !h2peer_accept(&l, &b, 2, 6), "PROVEN_ERR_NOMEM, once: what the try ended with, not PROVEN_ERR_AGAIN", "");
    h2peer_end(&a);
    spin(20);
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/nowhere", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 2, 400) && h2peer_has(&a, 1), "a request on a stream", "");
    (void)proven_net_listener_close(&l);
    PROVEN_TEST_ASSERT(h2peer_goodbye(&a, 0), "the server stops listening, and says a goodbye that leaves the request out", "");
    spin_until(&one.done, 5000);
    /* (Where a refusal takes longer to arrive than this client waits to be connected - Windows
     * tries for a second or two - the try runs out of time instead. Either is the try's end.) */
    PROVEN_TEST_ASSERT(one.done && (one.why == PROVEN_ERR_REFUSED || one.why == PROVEN_ERR_TIMEOUT) && one.dones == 1 && one.responses == 0,
        "the new connection cannot be made: PROVEN_ERR_REFUSED or PROVEN_ERR_TIMEOUT, once - the try's own end, not PROVEN_ERR_AGAIN", "");
    h2peer_end(&a);
    proven_http_event_client_destroy(client);
    spin(20);
}

// -----------------------------------------------------------------------------
// A connection that has used its stream numbers
// -----------------------------------------------------------------------------

/* A client may open 2^30 streams on a connection (the odd numbers below 2^31) and no test can
 * ask so often: the next number is put near the end by hand. What must hold: the connection
 * that has none left is finished with - what is on it ends as it would, and the next request
 * to its origin makes another connection, at once and not when the old one has idled out. */
// -----------------------------------------------------------------------------
// body_timeout_ms and write_timeout_ms
// -----------------------------------------------------------------------------

static void time_limits(void) {
    proven_net_listener_t l;
    proven_net_addr_t at;
    static h2peer_t a;
    static call_t c;
    static proven_byte_t large[48u * 1024 * 1024];
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &l, &at) == PROVEN_OK, "a listener the test answers on, as an HTTP/2 server", "");
    g_port = at.port; g_https = false;
    proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true, .body_timeout_ms = 300, .response_timeout_ms = 5000 };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client that waits 300 ms for a piece of a body", "");
    c.plain = true;
    proven_http_header_t head = { sv(":status"), sv("200") };
    PROVEN_TEST_ASSERT(start(client, &c, "GET", "/half", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 8, 400) && h2peer_has(&a, 1) &&
                       proven_h2_conn_submit_response(a.engine, a.ids[0], &head, 1, false) == PROVEN_OK && proven_h2_conn_send_data(a.engine, a.ids[0], mv("abc"), false).value == 3,
        "a response head and three bytes of a body that is not ended", "");
    h2peer_flush(&a);
    proven_time_t t0 = proven_time_monotonic_now();
    spin_until(&c.done, 5000);
    proven_time_t took = proven_time_monotonic_now() - t0;
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_ERR_TIMEOUT && c.dones == 1 && c.responses == 1 && c.got == 3, "the rest does not come: PROVEN_ERR_TIMEOUT, after the head and the three bytes were given", "");
    PROVEN_TEST_ASSERT(took > 250000000 && took < 3000000000, "after body_timeout_ms, not response_timeout_ms", "");
    h2peer_end(&a);
    proven_http_event_client_destroy(client);
    spin(20);

    ccfg.body_timeout_ms = 0; ccfg.write_timeout_ms = 300; ccfg.response_timeout_ms = 20000;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client that waits 300 ms for output to be accepted", "");
    g_peer_window = 0x7fffffffu;
    memset(&c, 0, sizeof c); c.plain = true;
    PROVEN_TEST_ASSERT(start(client, &c, "POST", "/deaf", (proven_mem_view_t){ large, sizeof large }, 0) == PROVEN_OK && h2peer_accept(&l, &a, 8, 400) && h2peer_has(&a, 1),
        "forty-eight megabytes to a server that lets them all be sent, takes the head, and then reads nothing", "");
    g_peer_window = 0;
    spin_until(&c.done, 15000);
    PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_ERR_TIMEOUT && c.dones == 1 && c.responses == 0 && a.bodies[0] < sizeof large,
        "what the system will hold fills, and nothing more is accepted for write_timeout_ms: PROVEN_ERR_TIMEOUT, long before response_timeout_ms", "");
    h2peer_end(&a);
    proven_http_event_client_destroy(client);
    (void)proven_net_listener_close(&l);
    spin(20);
}

static bool waited(bool *flag, proven_u32 ms) { spin_until(flag, ms); return *flag; }

// -----------------------------------------------------------------------------
// Turns: two request bodies at once
// -----------------------------------------------------------------------------

static void turns(void) {
    proven_net_listener_t l;
    proven_net_addr_t at;
    static h2peer_t a;
    static call_t small, large;
    static proven_byte_t body[8u * 1024 * 1024];
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &l, &at) == PROVEN_OK, "a listener the test answers on, as an HTTP/2 server", "");
    g_port = at.port; g_https = false;
    proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
    /* A server whose windows hold both bodies: what bounds them is the client's own output bound. */
    g_peer_window = 0x7fffffffu;
    small.plain = large.plain = true;
    PROVEN_TEST_ASSERT(start(client, &small, "POST", "/small", (proven_mem_view_t){ body, 4000000 }, 0) == PROVEN_OK &&
                       start(client, &large, "POST", "/large", (proven_mem_view_t){ body, sizeof body }, 0) == PROVEN_OK, "a request with a body of four megabytes, and with it one of eight", "");
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &a, 8, 400) && h2peer_has(&a, 2) && strcmp(a.paths[0], "/small") == 0, "both reach the server", "");
    g_peer_window = 0;
    for (int i = 0; i < 8000 && a.bodies[0] < 4000000 && !a.broken; ++i) h2peer_turn(&a);
    const proven_size_t large_then = a.bodies[1];
    PROVEN_TEST_ASSERT(a.bodies[0] == 4000000, "the smaller body, begun first, arrives whole", "");
    PROVEN_TEST_ASSERT(large_then < 7000000, "while the larger, begun with it, is under way: the newer request did not take every turn", "");
    for (int i = 0; i < 8000 && a.bodies[1] < sizeof body && !a.broken; ++i) h2peer_turn(&a);
    PROVEN_TEST_ASSERT(a.bodies[1] == sizeof body && h2peer_answer(&a, 0) && h2peer_answer(&a, 1) && waited(&small.done, 5000) && waited(&large.done, 5000) && call_ok(&small) && call_ok(&large),
        "which then arrives whole too, and both are answered", "");
    h2peer_end(&a);
    proven_http_event_client_destroy(client);
    (void)proven_net_listener_close(&l);
    spin(20);
}

// -----------------------------------------------------------------------------
// retry_delay_ms and max_connections
// -----------------------------------------------------------------------------

/* The first wait of the growing-wait case. One request must be seen to come back alone, in
 * the time between its wait and another's that is twice as long: 150 ms of margin, which is
 * plenty, and four times that under ThreadSanitizer, where a round of the loop on a busy
 * machine has been seen to take longer than a test's whole budget (v0.41.0). */
#if defined(__SANITIZE_THREAD__)
#define GROW_MS 600u
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define GROW_MS 600u
#endif
#endif
#ifndef GROW_MS
#define GROW_MS 150u
#endif

/* By the clock, not by rounds: a round of the loop is 5 ms on one system and 15 on another. */
static bool h2peer_accept_within(proven_net_listener_t *l, h2peer_t *p, proven_u32 max_streams, proven_u32 ms) {
    const proven_time_t until = proven_time_monotonic_now() + (proven_time_t)ms * 1000000;
    while (proven_time_monotonic_now() < until) if (h2peer_accept(l, p, max_streams, 1)) return true;
    return false;
}
static void h2peer_turn_for(h2peer_t *p, proven_u32 ms) {
    const proven_time_t until = proven_time_monotonic_now() + (proven_time_t)ms * 1000000;
    while (proven_time_monotonic_now() < until) h2peer_turn(p);
}

static void delay_and_limit(void) {
    proven_net_listener_t l, l2;
    proven_net_addr_t at, at2;
    static h2peer_t a, b;
    static call_t many[5], one;
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &l, &at) == PROVEN_OK &&
                       proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &l2, &at2) == PROVEN_OK, "two listeners the test answers on, as HTTP/2 servers", "");
    g_port = at.port; g_https = false;
    proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true, .retry_unsent = 2, .retry_delay_ms = 300 };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client that puts a request again twice, 300 ms after each loss", "");

    /* A goodbye with three waiting: they go to a new connection when the wait is over, in order. */
    static const char *paths[5] = { "/r0", "/r1", "/r2", "/r3", "/r4" };
    for (int i = 0; i < 5; i++) { PROVEN_TEST_ASSERT(start(client, &many[i], "GET", paths[i], mv(""), 0) == PROVEN_OK, "a request is started", ""); many[i].plain = true; }
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &a, 2, 400) && h2peer_has(&a, 2), "at a limit of two streams the first two are sent, and three wait", "");
    PROVEN_TEST_ASSERT(h2peer_goodbye(&a, a.ids[1]), "the server says goodbye, having taken both", "");
    proven_time_t t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(!h2peer_accept_within(&l, &b, 2, 100) && !many[2].done && proven_http_event_client_requests(client) == 5, "no new connection in the first 100 ms, and nothing told: the three wait to be tried again", "");
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &b, 2, 400) && proven_time_monotonic_now() - t0 > 250000000 && proven_time_monotonic_now() - t0 < 2000000000, "the connection comes when the 300 ms have passed", "");
    PROVEN_TEST_ASSERT(h2peer_has(&b, 2) && strcmp(b.paths[0], "/r2") == 0 && strcmp(b.paths[1], "/r3") == 0, "and they are put in the order they were started", "");
    /* A stream refused: back on the same connection, after the wait. */
    PROVEN_TEST_ASSERT(h2peer_refuse(&b, 0), "the server refuses the stream of /r2", "");
    t0 = proven_time_monotonic_now();
    h2peer_turn_for(&b, 100);
    PROVEN_TEST_ASSERT(b.n == 3 && strcmp(b.paths[2], "/r4") == 0 && !many[2].done, "it does not come back at once: the stream it left goes to /r4, which had been waiting for one", "");
    PROVEN_TEST_ASSERT(h2peer_answer(&b, 1) && waited(&many[3].done, 5000) && call_ok(&many[3]), "/r3 is answered meanwhile", "");
    PROVEN_TEST_ASSERT(h2peer_has(&b, 4) && strcmp(b.paths[3], "/r2") == 0 && proven_time_monotonic_now() - t0 > 250000000, "after the wait /r2 is put again, on the same connection", "");
    PROVEN_TEST_ASSERT(h2peer_answer(&b, 2) && h2peer_answer(&b, 3) && waited(&many[2].done, 5000) && waited(&many[4].done, 5000) && call_ok(&many[2]) && call_ok(&many[4]), "and both are answered", "");
    PROVEN_TEST_ASSERT(h2peer_answer(&a, 0) && h2peer_answer(&a, 1) && waited(&many[0].done, 5000) && waited(&many[1].done, 5000) && call_ok(&many[0]) && call_ok(&many[1]), "as are the two the first connection had taken", "");
    h2peer_end(&a);
    /* Two that are refused 150 ms apart: each has its own wait. */
    memset(many, 0, sizeof many); many[0].plain = many[1].plain = true;
    PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/p", mv(""), 0) == PROVEN_OK && start(client, &many[1], "GET", "/q", mv(""), 0) == PROVEN_OK && h2peer_has(&b, 6), "two more requests, on streams", "");
    PROVEN_TEST_ASSERT(h2peer_refuse(&b, 4), "the first is refused", "");
    h2peer_turn_for(&b, 150);
    PROVEN_TEST_ASSERT(h2peer_refuse(&b, 5), "and, 150 ms later, the second", "");
    t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(h2peer_has(&b, 7) && b.n == 7 && strcmp(b.paths[6], "/p") == 0, "the first is put again when its own wait is over, and the second is not yet", "");
    PROVEN_TEST_ASSERT(h2peer_has(&b, 8) && strcmp(b.paths[7], "/q") == 0 && proven_time_monotonic_now() - t0 > 250000000, "the second when its own is", "");
    PROVEN_TEST_ASSERT(h2peer_answer(&b, 6) && h2peer_answer(&b, 7) && waited(&many[0].done, 5000) && waited(&many[1].done, 5000) && call_ok(&many[0]) && call_ok(&many[1]), "and both are answered", "");
    /* Aborted while it waits to be tried again; and the client destroyed while one does. */
    one.plain = true;
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/gone", mv(""), 0) == PROVEN_OK && h2peer_has(&b, 9) && h2peer_refuse(&b, 8), "a request, refused", "");
    spin(60);
    PROVEN_TEST_ASSERT(!one.done && proven_http_event_client_requests(client) == 1, "it waits to be tried again", "");
    proven_http_event_request_abort(one.request);
    const int before = b.n;
    for (int i = 0; i < 80; ++i) h2peer_turn(&b);
    PROVEN_TEST_ASSERT(one.done && one.dones == 1 && proven_http_event_client_requests(client) == 0 && b.n == before, "aborted while it waits: it ends once, and is not put again", "");
    memset(&one, 0, sizeof one); one.plain = true;
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/left", mv(""), 0) == PROVEN_OK && h2peer_has(&b, 10) && h2peer_refuse(&b, 9), "another, refused", "");
    spin(60);
    PROVEN_TEST_ASSERT(!one.done, "it waits to be tried again", "");
    proven_http_event_client_destroy(client);
    PROVEN_TEST_ASSERT(one.done && one.why == PROVEN_ERR_AGAIN && one.dones == 1, "the client destroyed while it waits: PROVEN_ERR_AGAIN, once", "");
    h2peer_end(&b);
    spin(20);

    /* retry_delay_max_ms: the wait doubles with each try of a request, up to the bound. */
    {
        proven_http_event_client_config_t grow = { .alloc = g_heap, .http2_cleartext = true, .retry_unsent = 3, .retry_delay_ms = GROW_MS, .retry_delay_max_ms = GROW_MS * 3 + GROW_MS / 3 };
        proven_http_event_client_config_t bad = grow;
        proven_http_event_client_t *none = NULL;
        bad.retry_delay_max_ms = GROW_MS - 1;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &bad, &none) == PROVEN_ERR_INVALID_ARG && none == NULL, "a bound below the first wait is PROVEN_ERR_INVALID_ARG", "");
        bad.retry_delay_max_ms = GROW_MS * 3; bad.retry_delay_ms = 0;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &bad, &none) == PROVEN_ERR_INVALID_ARG && none == NULL, "and so is a bound with no wait to bound", "");
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &grow, &client) == PROVEN_OK, "a client whose wait grows from 150 ms to 500 at most (four times those under ThreadSanitizer)", "");
        PROVEN_TEST_ASSERT(proven_http_event_client_retry_delay_(client, 0) == GROW_MS && proven_http_event_client_retry_delay_(client, 1) == 2 * GROW_MS && proven_http_event_client_retry_delay_(client, 2) == GROW_MS * 3 + GROW_MS / 3 &&
                           proven_http_event_client_retry_delay_(client, 3) == GROW_MS * 3 + GROW_MS / 3 && proven_http_event_client_retry_delay_(client, 40) == GROW_MS * 3 + GROW_MS / 3 &&
                           proven_http_event_client_retry_delay_(client, 0xffffffffu) == GROW_MS * 3 + GROW_MS / 3,
            "the first wait, twice it, and then the bound, however many tries there have been", "Check proven_http_event_client_retry_delay_ in net/src/http_event_client.c.");
        g_port = at.port;
        memset(many, 0, sizeof many); many[0].plain = many[1].plain = true;
        PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/p", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 8, 400) && h2peer_has(&a, 1) && h2peer_refuse(&a, 0), "a request, refused", "");
        t0 = proven_time_monotonic_now();
        PROVEN_TEST_ASSERT(h2peer_has(&a, 2) && proven_time_monotonic_now() - t0 > (proven_time_t)GROW_MS * 800000 && h2peer_refuse(&a, 1), "put again after the first wait, and refused again", "");
        t0 = proven_time_monotonic_now();
        /* While it waits its second, longer wait, another request is refused for the first
         * time: that one's wait is the short one, and it is due first though it came later. */
        PROVEN_TEST_ASSERT(start(client, &many[1], "GET", "/q", mv(""), 0) == PROVEN_OK && h2peer_has(&a, 3) && h2peer_refuse(&a, 2), "a second request, refused once", "");
        PROVEN_TEST_ASSERT(h2peer_has(&a, 4) && a.n == 4 && strcmp(a.paths[3], "/q") == 0 && proven_time_monotonic_now() - t0 < (proven_time_t)GROW_MS * 1870000,
            "the second request is put again alone, when its own, shorter wait is over: the list is kept in the order they are due",
            "Check the insertion in r_delay: behind every record that is due no later. (Appended instead, it waits for the one before it and the two are put again together.)");
        PROVEN_TEST_ASSERT(h2peer_has(&a, 5) && strcmp(a.paths[4], "/p") == 0 && proven_time_monotonic_now() - t0 > (proven_time_t)GROW_MS * 1800000, "and the first when its doubled wait is, not the first wait over again", "Check the use of proven_http_event_client_retry_delay_ in r_delay.");
        PROVEN_TEST_ASSERT(h2peer_answer(&a, 3) && h2peer_answer(&a, 4) && waited(&many[0].done, 5000) && waited(&many[1].done, 5000) && call_ok(&many[0]) && call_ok(&many[1]), "both are answered", "");
        h2peer_end(&a);
        proven_http_event_client_destroy(client);
        proven_http_event_client_config_t flat = { .alloc = g_heap, .http2_cleartext = true, .retry_unsent = 3, .retry_delay_ms = 60 };
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &flat, &client) == PROVEN_OK && proven_http_event_client_retry_delay_(client, 0) == 60 && proven_http_event_client_retry_delay_(client, 9) == 60,
            "with no bound set the wait is the same before every try", "");
        proven_http_event_client_destroy(client);
        spin(20);
    }

    /* max_connections 1: a request to a second origin waits - on no connection - while the
     * first's is in use, and has the place when that connection has nothing on it any more. */
    proven_http_event_client_config_t one_conn = { .alloc = g_heap, .http2_cleartext = true, .max_connections = 1, .max_waiting_requests = 2, .connect_timeout_ms = 400 };
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &one_conn, &client) == PROVEN_OK, "a client that may have one connection, with two requests waiting at most", "");
    memset(many, 0, sizeof many); for (int i = 0; i < 5; ++i) many[i].plain = true;
    PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/first", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 8, 400) && h2peer_has(&a, 1), "a request to the first origin, on its connection", "");
    g_port = at2.port;
    PROVEN_TEST_ASSERT(start(client, &many[1], "GET", "/second", mv(""), 0) == PROVEN_OK && proven_http_event_client_requests(client) == 2 && !h2peer_accept(&l2, &b, 8, 10),
        "a request to a second origin is taken and waits while that connection is in use: counted, and no connection made for it", "Check r_wait_room and its call in proven_http_event_client_h2_start_.");
    PROVEN_TEST_ASSERT(start(client, &many[2], "GET", "/third", mv(""), 0) == PROVEN_OK && start(client, &many[3], "GET", "/fourth", mv(""), 0) == PROVEN_ERR_BUSY && proven_http_event_client_requests(client) == 3,
        "a second waits behind it, and a third is PROVEN_ERR_BUSY: max_waiting_requests", "");
    proven_http_event_request_abort(many[2].request);
    PROVEN_TEST_ASSERT(many[2].done && many[2].dones == 1 && many[2].why == PROVEN_ERR_RESET && proven_http_event_client_requests(client) == 2, "aborted while it waits for a place: it ends once", "");
    PROVEN_TEST_ASSERT(!many[1].done && h2peer_answer(&a, 0) && waited(&many[0].done, 5000) && call_ok(&many[0]), "the first is answered: its connection has nothing on it", "");
    PROVEN_TEST_ASSERT(h2peer_accept(&l2, &b, 8, 400) && h2peer_has(&b, 1) && strcmp(b.paths[0], "/second") == 0, "and the request that waited has a connection to the second origin",
        "Check proven_http_event_client_h2_freed_ and its callers: c_pump for a connection that has fallen idle, c_kill, and the HTTP/1.1 side's cl_conn_close and cl_conn_keep.");
    for (int i = 0; i < 100 && !a.eof; ++i) h2peer_turn(&a);
    PROVEN_TEST_ASSERT(a.eof, "for which the first origin's, idle, was closed", "");
    PROVEN_TEST_ASSERT(h2peer_answer(&b, 0) && waited(&many[1].done, 5000) && call_ok(&many[1]), "and it is answered there", "");
    h2peer_end(&a);
    /* The wait is the wait for a connection: connect_timeout_ms ends it. */
    PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/busy", mv(""), 0) == PROVEN_OK && h2peer_has(&b, 2), "a request that keeps the one connection in use", "");
    g_port = at.port;
    t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(start(client, &many[2], "GET", "/late", mv(""), 0) == PROVEN_OK, "and one to the other origin, which waits", "");
    PROVEN_TEST_ASSERT(waited(&many[2].done, 5000) && many[2].why == PROVEN_ERR_TIMEOUT && many[2].dones == 1 && proven_time_monotonic_now() - t0 > 300000000 && !many[0].done,
        "with no place in connect_timeout_ms it ends with PROVEN_ERR_TIMEOUT, and the request in flight is not disturbed", "Check c_on_room_timer.");
    /* A body written in pieces, for a request that is on no connection yet: nothing is
     * taken, an end that keeps the promise is an end, and one that does not ends the request. */
    PROVEN_TEST_ASSERT(start(client, &many[4], "POST", "/five", mv(""), 5) == PROVEN_OK && !many[4].done, "a request that promised five bytes of body, waiting for a place", "");
    PROVEN_TEST_ASSERT(proven_http_event_request_end(many[4].request) == PROVEN_ERR_INVALID_FORMAT && many[4].done && many[4].dones == 1 && many[4].why == PROVEN_ERR_INVALID_FORMAT,
        "ended with none written: PROVEN_ERR_INVALID_FORMAT, as on a connection, and it ends once", "Check the branch of proven_http_event_client_h2_end_ for a request with no connection.");
    PROVEN_TEST_ASSERT(start(client, &many[4], "POST", "/unknown", mv(""), PROVEN_HTTP_EVENT_LENGTH_UNKNOWN) == PROVEN_OK, "one whose body has no announced length, waiting", "");
    proven_result_size_t took = proven_http_event_request_write(many[4].request, mv("abc"));
    PROVEN_TEST_ASSERT(took.err == PROVEN_OK && took.value == 0 && proven_http_event_request_end(many[4].request) == PROVEN_OK && !many[4].done, "a write takes nothing yet, and an end with nothing written makes it a request with no body: it goes on waiting", "");
    /* Destroyed while two wait. */
    PROVEN_TEST_ASSERT(start(client, &many[3], "GET", "/left", mv(""), 0) == PROVEN_OK && !many[3].done, "another that waits", "");
    proven_http_event_client_destroy(client);
    PROVEN_TEST_ASSERT(many[3].done && many[3].why == PROVEN_ERR_RESET && many[3].dones == 1 && many[4].done && many[4].why == PROVEN_ERR_RESET && many[4].dones == 1 && many[0].done && many[0].why == PROVEN_ERR_RESET,
        "the client destroyed while they wait: PROVEN_ERR_RESET, once each, as for the request in flight", "");
    h2peer_end(&b);
    spin(20);

    /* A request that was refused, waited its retry_delay_ms, and then finds the one place
     * taken by another origin: it waits for the place, and has it when that is free. */
    proven_http_event_client_config_t again_cfg = { .alloc = g_heap, .http2_cleartext = true, .max_connections = 1, .retry_unsent = 1, .retry_delay_ms = 100 };
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &again_cfg, &client) == PROVEN_OK, "a client with one connection, one more try, and a wait before it", "");
    memset(many, 0, sizeof many); for (int i = 0; i < 5; ++i) many[i].plain = true;
    PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/again", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 8, 400) && h2peer_has(&a, 1) && h2peer_refuse(&a, 0), "a request to the first origin, refused", "");
    spin(20);
    g_port = at2.port;
    PROVEN_TEST_ASSERT(!many[0].done && start(client, &many[1], "GET", "/other", mv(""), 0) == PROVEN_OK && h2peer_accept(&l2, &b, 8, 400) && h2peer_has(&b, 1),
        "while it waits to be tried again, a request to the second origin takes the place: the first origin's connection, idle, is closed for it", "");
    spin(200);
    PROVEN_TEST_ASSERT(!many[0].done && proven_http_event_client_requests(client) == 2, "the wait before the try is over and there is no place: the request waits for one", "Check c_on_delay: PROVEN_ERR_BUSY from c_open is a wait, not an end.");
    PROVEN_TEST_ASSERT(h2peer_answer(&b, 0) && waited(&many[1].done, 5000) && call_ok(&many[1]), "the second origin's request is answered", "");
    h2peer_end(&a);
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &a, 8, 400) && h2peer_has(&a, 1) && strcmp(a.paths[0], "/again") == 0 && h2peer_answer(&a, 0) && waited(&many[0].done, 5000) && call_ok(&many[0]),
        "and the one that waited is put to the first origin again, on a new connection, and answered", "");
    h2peer_end(&a); h2peer_end(&b);
    proven_http_event_client_destroy(client);

    /* A goodbye that leaves a request out while the connection still has one to finish: the
     * one left out needs a new connection, there is no place for it yet, and it waits. */
    proven_http_event_client_config_t bye_cfg = { .alloc = g_heap, .http2_cleartext = true, .max_connections = 1, .retry_unsent = 1 };
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &bye_cfg, &client) == PROVEN_OK, "a client with one connection and one more try", "");
    g_port = at.port;
    memset(many, 0, sizeof many); for (int i = 0; i < 5; ++i) many[i].plain = true;
    PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/kept", mv(""), 0) == PROVEN_OK && start(client, &many[1], "GET", "/left-out", mv(""), 0) == PROVEN_OK &&
                       h2peer_accept(&l, &a, 8, 400) && h2peer_has(&a, 2), "two requests on one connection", "");
    PROVEN_TEST_ASSERT(h2peer_goodbye(&a, 1), "the server says goodbye, having acted on the first only", "");
    spin(60);
    h2peer_t a2;
    PROVEN_TEST_ASSERT(!many[0].done && !many[1].done && proven_http_event_client_requests(client) == 2 && !h2peer_accept(&l, &a2, 8, 10),
        "the second cannot go on a new connection while the old one is finishing the first: it waits for the place", "Check r_unsent: PROVEN_ERR_BUSY from c_open is a wait, not an end.");
    PROVEN_TEST_ASSERT(h2peer_answer(&a, 0) && waited(&many[0].done, 5000) && call_ok(&many[0]), "the first is answered, and the old connection ends", "");
    PROVEN_TEST_ASSERT(h2peer_accept(&l, &a2, 8, 400) && h2peer_has(&a2, 1) && strcmp(a2.paths[0], "/left-out") == 0 && h2peer_answer(&a2, 0) && waited(&many[1].done, 5000) && call_ok(&many[1]),
        "and the second has its new connection, and is answered", "");
    h2peer_end(&a); h2peer_end(&a2);
    proven_http_event_client_destroy(client);
    (void)proven_net_listener_close(&l); (void)proven_net_listener_close(&l2);
    g_port = at.port;
    spin(20);
}

/* max_connections across the two protocols: an HTTP/1.1 request that waits for a place has
 * the place of an HTTP/2 connection when that has nothing on it any more. */
static void mixed_limit(void) {
    proven_http_event_server_t *server = server_on(g_server_tls_h2, true, 0);
    const proven_u16 h2_port = g_port;
    proven_net_listener_t plain;
    proven_net_addr_t at;
    proven_net_conn_t x;
    static call_t two, one;
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 4, &plain, &at) == PROVEN_OK, "and a listener in the clear, which the test answers as an HTTP/1.1 server", "");
    proven_http_event_client_config_t ccfg = { .alloc = g_heap, .tls = g_client_tls, .http2 = true, .max_connections = 1 };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client that may have one connection: HTTP/2 over TLS, HTTP/1.1 in the clear", "");
    two.plain = one.plain = true;
    PROVEN_TEST_ASSERT(start(client, &two, "GET", "/later", mv(""), 0) == PROVEN_OK, "a request over HTTP/2, answered in a little while", "");
    g_https = false; g_port = at.port;
    bool early = false;
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/h1", mv(""), 0) == PROVEN_OK && proven_http_event_client_requests(client) == 2, "a request to the other origin, over HTTP/1.1: it waits", "");
    for (int i = 0; i < 4 && !early; ++i) { spin(5); early = proven_net_accept(&plain, PROVEN_NET_DONT_WAIT, &x, NULL) == PROVEN_OK; }
    PROVEN_TEST_ASSERT(!early || two.done, "and no connection is made for it while the HTTP/2 connection is in use", "");
    spin_until(&two.done, 5000);
    PROVEN_TEST_ASSERT(two.done && two.why == PROVEN_OK && two.protocol == 2, "the HTTP/2 request is answered", "");
    /* Waits of up to 10 s (2,000 rounds of at least 5 ms): the close and the connect it lets
     * through follow from the client's state, but a loaded machine can take seconds to show it. */
    bool came = early;                                /* the machine was slow enough for it to have come above */
    for (int i = 0; i < 2000 && !came; ++i) { spin(5); came = proven_net_accept(&plain, PROVEN_NET_DONT_WAIT, &x, NULL) == PROVEN_OK; }
    PROVEN_TEST_ASSERT(came, "and the HTTP/2 connection, with nothing on it, is closed for the one that waited: its connection is made", "");
    static const char answer[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
    char req[512]; proven_size_t have = 0;
    memset(req, 0, sizeof req);
    for (int i = 0; i < 2000 && !strstr(req, "\r\n\r\n"); ++i) {
        spin(5);
        proven_result_size_t r = proven_net_read(&x, (proven_mem_mut_t){ (proven_byte_t *)req + have, sizeof req - 1 - have }, PROVEN_NET_DONT_WAIT);
        if (r.err == PROVEN_OK) have += r.value;
    }
    PROVEN_TEST_ASSERT(strstr(req, "GET /h1 HTTP/1.1") != NULL && proven_net_write_all(&x, (proven_mem_view_t){ (const proven_byte_t *)answer, sizeof answer - 1 }, proven_net_deadline_in(5000)).err == PROVEN_OK,
        "the request arrives there as HTTP/1.1, and is answered", "");
    spin_until(&one.done, 5000);
    PROVEN_TEST_ASSERT(call_ok(&one), "which its caller is told", "");
    (void)proven_net_close(&x);
    spin(40);

    /* And the other way round: an HTTP/2 request waits for the place an HTTP/1.1 connection
     * has, and gets it when that connection's exchange is over. */
    one.plain = true;
    PROVEN_TEST_ASSERT(start(client, &one, "GET", "/h1-first", mv(""), 0) == PROVEN_OK, "an HTTP/1.1 request, which takes the one place", "");
    came = false;
    for (int i = 0; i < 2000 && !came; ++i) { spin(5); came = proven_net_accept(&plain, PROVEN_NET_DONT_WAIT, &x, NULL) == PROVEN_OK; }
    have = 0; memset(req, 0, sizeof req);
    for (int i = 0; came && i < 2000 && !strstr(req, "\r\n\r\n"); ++i) {
        spin(5);
        proven_result_size_t r = proven_net_read(&x, (proven_mem_mut_t){ (proven_byte_t *)req + have, sizeof req - 1 - have }, PROVEN_NET_DONT_WAIT);
        if (r.err == PROVEN_OK) have += r.value;
    }
    PROVEN_TEST_ASSERT(came && strstr(req, "GET /h1-first HTTP/1.1") != NULL, "it is on its connection, not yet answered", "");
    g_https = true; g_port = h2_port;
    two.plain = true;
    PROVEN_TEST_ASSERT(start(client, &two, "GET", "/later", mv(""), 0) == PROVEN_OK && proven_http_event_client_requests(client) == 2, "a request over HTTP/2 to the other origin: it waits for the place", "");
    spin(80);
    PROVEN_TEST_ASSERT(!two.done && !one.done, "and nothing comes of it while the HTTP/1.1 exchange is open", "");
    PROVEN_TEST_ASSERT(proven_net_write_all(&x, (proven_mem_view_t){ (const proven_byte_t *)answer, sizeof answer - 1 }, proven_net_deadline_in(5000)).err == PROVEN_OK, "the HTTP/1.1 request is answered", "");
    spin_until(&one.done, 5000);
    spin_until(&two.done, 5000);
    PROVEN_TEST_ASSERT(call_ok(&one) && two.done && two.why == PROVEN_OK && two.protocol == 2, "and its connection, kept with nothing on it, is closed for the HTTP/2 request, which is answered",
        "Check cl_conn_keep and cl_conn_close in net/src/http_event_client.c: with no HTTP/1.1 request waiting they ask proven_http_event_client_h2_waiting_ and call proven_http_event_client_h2_freed_.");
    (void)proven_net_close(&x);
    g_https = false; g_port = at.port;
    proven_http_event_client_destroy(client);
    (void)proven_net_listener_close(&plain);
    spin(20);
    proven_http_event_server_destroy(server);
    g_port = h2_port;
}

// -----------------------------------------------------------------------------
// http2_window_bytes
// -----------------------------------------------------------------------------

static void window(void) {
    proven_net_listener_t l;
    proven_net_addr_t at;
    static h2peer_t a;
    static call_t c;
    static proven_byte_t zeros[1 << 16];
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &l, &at) == PROVEN_OK, "a listener the test answers on, as an HTTP/2 server", "");
    g_port = at.port; g_https = false;
    proven_http_event_client_t *client = NULL;
    proven_http_event_client_config_t bad = { .alloc = g_heap, .http2_cleartext = true, .http2_window_bytes = 0x80000000u };
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &bad, &client) == PROVEN_ERR_INVALID_ARG, "a window above 2^31-1 is refused", "");
    static const proven_u32 windows[2] = { 0, 300000 };
    g_pause_ms = 20000;
    for (int w = 0; w < 2; ++w) {
        proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true, .http2_window_bytes = windows[w] };
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        memset(&c, 0, sizeof c); c.plain = true;
        PROVEN_TEST_ASSERT(start(client, &c, "GET", "/long", mv(""), 0) == PROVEN_OK, "a request whose caller pauses at the head and takes nothing of the body", "");
        c.pause_once = true;
        proven_http_header_t head = { sv(":status"), sv("200") };
        PROVEN_TEST_ASSERT(h2peer_accept(&l, &a, 8, 400) && h2peer_has(&a, 1) && proven_h2_conn_submit_response(a.engine, a.ids[0], &head, 1, false) == PROVEN_OK, "the server answers", "");
        proven_size_t sent = 0;
        for (int round = 0, still = 0; round < 2000 && still < 20 && !a.broken; ++round) {
            proven_result_size_t r = proven_h2_conn_send_data(a.engine, a.ids[0], (proven_mem_view_t){ zeros, sizeof zeros }, false);
            if (r.err != PROVEN_OK) break;
            sent += r.value;
            still = r.value == 0 ? still + 1 : 0;
            h2peer_flush(&a);
            h2peer_turn(&a);
        }
        PROVEN_TEST_ASSERT(sent == (windows[w] ? windows[w] : 65535u) && c.responses == 1 && c.got == 0,
            windows[w] ? "with http2_window_bytes 300,000 the server can send 300,000 bytes of a paused response and then no more" : "by default the server can send 65,535 bytes of a paused response and then no more", "");
        proven_http_event_request_abort(c.request);
        proven_loop_timer_cancel(g_loop, &c.timer);
        h2peer_end(&a);
        proven_http_event_client_destroy(client);
        spin(20);
    }
    g_pause_ms = 100;
    (void)proven_net_listener_close(&l);
}

/* RFC-0019 section 10: with http2_window_bytes 0 each side's windows may grow while bodies are read;
 * with a value they stay at it. On loopback the round trip is too short for them to need to - the
 * growth itself is test_unit_h2_conn's - so what is checked is what each may grow to. */
static void window_growth(void) {
    static proven_byte_t up[1 << 16];
    for (proven_size_t i = 0; i < sizeof up; i++) up[i] = pattern(i);
    for (int set = 0; set < 2; ++set) {
        const proven_u32 w = set ? 300000u : 0u;
        proven_http_event_server_config_t scfg = { .on = { srv_request, srv_body, srv_writable, srv_done }, .http2 = true, .http2_window_bytes = w };
        proven_http_event_server_t *server = NULL;
        proven_net_addr_t at;
        PROVEN_TEST_ASSERT(proven_http_event_server_create(g_loop, &scfg, &server) == PROVEN_OK &&
                           proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server", "");
        g_port = at.port; g_https = false;
        proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true, .http2_window_bytes = w };
        proven_http_event_client_t *client = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        static call_t c;
        g_cl_win_min = g_cl_win_max = g_srv_win_min = g_srv_win_max = 0;
        PROVEN_TEST_ASSERT(start(client, &c, "GET", "/big/8388608", mv(""), 0) == PROVEN_OK, "a download of 8 MiB", "");
        spin_until(&c.done, 20000u * PROVEN_TEST_BULK_SCALE);
        PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.got == 8388608 && !c.bad, "arrives whole", "");
        PROVEN_TEST_ASSERT(set ? g_cl_win_min == 300000u && g_cl_win_max == 300000u : g_cl_win_min == 16u << 20 && g_cl_win_max == 16u << 20,
            set ? "with http2_window_bytes 300,000 the client's windows stay 300,000" : "by default the client's windows may grow to 16 MiB", "");
        PROVEN_TEST_ASSERT(start(client, &c, "POST", "/echo", mv(""), 200000) == PROVEN_OK, "an upload of 200,000 bytes", "");
        c.to_send = 200000;
        call_pump(&c);
        spin_until(&c.done, 20000);
        PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.got == 200000 && !c.bad, "is taken whole and echoed", "");
        PROVEN_TEST_ASSERT(set ? g_srv_win_min == 300000u && g_srv_win_max == 300000u : g_srv_win_min == 16u << 20 && g_srv_win_max == 16u << 20,
            set ? "with http2_window_bytes 300,000 the server's windows stay 300,000" : "by default the server's windows may grow to 16 MiB", "");
        proven_http_event_client_destroy(client);
        spin(50);
        proven_http_event_server_destroy(server);
    }
}

static void numbers_run_out(void) {
    proven_net_listener_t l;
    proven_net_addr_t at;
    static h2peer_t a, b;
    static call_t first, last, late, waits, moved;
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &l, &at) == PROVEN_OK, "a listener the test answers on, as an HTTP/2 server", "");
    g_port = at.port; g_https = false;
    proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client that puts nothing again", "");

    /* Asked from outside, with nothing waiting: the caller is told, and its next call connects. */
    first.plain = last.plain = late.plain = true;
    PROVEN_TEST_ASSERT(start(client, &first, "GET", "/first", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 8, 400) && h2peer_has(&a, 1) && h2peer_answer(&a, 0) &&
                       waited(&first.done, 5000) && call_ok(&first), "a request, answered: the connection is up", "");
    proven_http_event_client_h2_test_next_id_(client, 0x7fffffffu);
    PROVEN_TEST_ASSERT(start(client, &last, "GET", "/last", mv(""), 0) == PROVEN_OK && h2peer_has(&a, 2) && a.ids[1] == 0x7fffffffu, "the next request takes the last stream number there is", "");
    PROVEN_TEST_ASSERT(start(client, &late, "GET", "/late", mv(""), 0) == PROVEN_ERR_AGAIN && proven_http_event_client_requests(client) == 1, "one more is not started: PROVEN_ERR_AGAIN, and no request is counted", "");
    PROVEN_TEST_ASSERT(start(client, &late, "GET", "/late", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &b, 8, 400) && h2peer_has(&b, 1) && b.ids[0] == 1 && strcmp(b.paths[0], "/late") == 0,
        "the same call made again makes a new connection - the old one is not waited for", "");
    PROVEN_TEST_ASSERT(h2peer_answer(&b, 0) && waited(&late.done, 5000) && call_ok(&late) && !last.done, "and is answered there, the last request of the old connection still open", "");
    PROVEN_TEST_ASSERT(h2peer_answer(&a, 1) && waited(&last.done, 5000) && call_ok(&last), "which is answered on its own connection", "");
    for (int i = 0; i < 200 && !a.eof; ++i) h2peer_turn(&a);
    PROVEN_TEST_ASSERT(a.eof, "and the connection with no numbers left is closed by the client when its last request has ended", "");
    h2peer_end(&a);
    h2peer_end(&b);
    proven_http_event_client_destroy(client);
    spin(20);

    /* With a request waiting for a stream when the numbers run out. Without retry_unsent it is
     * told it may be started again; with it, it moves. */
    for (int pass = 0; pass < 2; pass++) {
        ccfg.retry_unsent = pass == 0 ? 0u : 1u;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, pass == 0 ? "a client that puts nothing again" : "a client that puts a request again once", "");
        memset(&first, 0, sizeof first); memset(&waits, 0, sizeof waits); memset(&moved, 0, sizeof moved);
        first.plain = waits.plain = moved.plain = true;
        PROVEN_TEST_ASSERT(start(client, &first, "GET", "/first", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &a, 1, 400) && h2peer_has(&a, 1), "a request on the one stream the server allows", "");
        PROVEN_TEST_ASSERT(start(client, &waits, "GET", "/waits", mv(""), 0) == PROVEN_OK && proven_http_event_client_requests(client) == 2, "a second waits for it", "");
        proven_http_event_client_h2_test_next_id_(client, 0x80000001u);
        PROVEN_TEST_ASSERT(h2peer_answer(&a, 0) && waited(&first.done, 5000) && call_ok(&first), "the first is answered, and there is no number for the one that waited", "");
        if (pass == 0) {
            PROVEN_TEST_ASSERT(waited(&waits.done, 5000) && waits.why == PROVEN_ERR_AGAIN && waits.dones == 1 && waits.responses == 0, "it ends with PROVEN_ERR_AGAIN: nothing of it was sent", "");
            PROVEN_TEST_ASSERT(start(client, &moved, "GET", "/moved", mv(""), 0) == PROVEN_OK && h2peer_accept(&l, &b, 1, 400) && h2peer_has(&b, 1) && h2peer_answer(&b, 0) &&
                               waited(&moved.done, 5000) && call_ok(&moved), "and the next request to the origin is on a new connection, answered", "");
        } else {
            PROVEN_TEST_ASSERT(h2peer_accept(&l, &b, 1, 400) && h2peer_has(&b, 1) && strcmp(b.paths[0], "/waits") == 0 && !waits.done, "it goes to a new connection, and its caller is told nothing", "");
            PROVEN_TEST_ASSERT(h2peer_answer(&b, 0) && waited(&waits.done, 5000) && call_ok(&waits), "where it is answered", "");
        }
        h2peer_end(&a);
        h2peer_end(&b);
        proven_http_event_client_destroy(client);
        spin(20);
    }
    (void)proven_net_listener_close(&l);
}

/* An upload to a server whose window holds all of it, which is read by another thread while it is
 * written: the socket goes on taking, and what ends a turn is the client's own bound. */
typedef struct { proven_http_event_request_t *r; proven_size_t sent, total, in_call; bool done; proven_err_t why; } visit_t;
static proven_loop_t *g_visit_loop;
static void visit_feed(visit_t *v, proven_http_event_request_t *r) {
    static proven_byte_t piece[65536];
    while (v->sent < v->total) {
        const proven_size_t n = v->total - v->sent < sizeof piece ? v->total - v->sent : sizeof piece;
        const proven_result_size_t w = proven_http_event_request_write(r, (proven_mem_view_t){ piece, n });
        if (w.err != PROVEN_OK) return;
        v->sent += w.value; v->in_call += w.value;
        if (w.value < n) return;
    }
    (void)proven_http_event_request_end(r);
}
static void visit_writable(void *ctx, proven_http_event_request_t *r) { visit_feed(ctx, r); }
static void visit_done(void *ctx, proven_http_event_request_t *r, proven_err_t why) { (void)r; visit_t *v = ctx; v->done = true; v->why = why; }
static void visit_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *req) { (void)ctx; (void)s; (void)req; }
static void visit_body(void *ctx, proven_http_stream_t *s, proven_mem_view_t piece, bool last) { (void)ctx; (void)piece; if (last) (void)proven_http_stream_respond(s, 200, NULL, 0, mv("")); }
static void *visit_serve(void *ctx) { (void)proven_loop_run(g_visit_loop); return ctx; }

static void visit_bound(bool http2) {
    proven_http_event_server_config_t scfg = { .alloc = g_heap, .on = { .on_request = visit_request, .on_body = visit_body }, .http2 = true,
                                               .max_body_bytes = (proven_u64)1 << 30, .http2_window_bytes = (proven_u32)256 << 20 };
    proven_http_event_server_t *server = NULL;
    proven_net_addr_t at;
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &g_visit_loop) == PROVEN_OK && proven_http_event_server_create(g_visit_loop, &scfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server on a loop of its own", "");
    const proven_sys_thread_t th = proven_sys_thread_create(visit_serve, NULL);
    proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = http2 };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", http2 ? "HTTP/2" : "HTTP/1.1");
    char url[64];
    snprintf(url, sizeof url, "http://127.0.0.1:%u/", (unsigned)at.port);
    visit_t v = { .total = (proven_size_t)128 << 20 };
    proven_http_event_request_options_t o = { .method = sv("POST"), .url = sv(url), .body_length = v.total, .on = { .on_writable = visit_writable, .on_done = visit_done }, .ctx = &v };
    PROVEN_TEST_ASSERT(proven_http_event_client_start(client, &o, &v.r) == PROVEN_OK, "an upload of 128 MiB", "");
    visit_feed(&v, v.r);
    proven_size_t most = 0;
    const proven_net_deadline_t until = proven_net_deadline_in(60000);
    while (!v.done && proven_time_monotonic_now() < until) {
        v.in_call = 0;
        PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round", "");
        if (v.in_call > most) most = v.in_call;
    }
    PROVEN_TEST_ASSERT(v.done && v.why == PROVEN_OK && v.sent == v.total, "all of it arrives: a connection that left output for its next turn is called back", "Check `yielded` in c_pump.");
    if (most > (proven_size_t)3 << 20) printf("most in one round: %lu\n", (unsigned long)most);
    /* 1 MiB, passed by one write, and what the engine and the request may hold. */
    PROVEN_TEST_ASSERT(most <= (proven_size_t)3 << 20, "and no round of the loop takes more than about 1 MiB of it, whatever the backend", "Check visit_sent, visit_round and C2_VISIT_BYTES in c_pump (HTTP/1.1: cl_turn_over and CL_VISIT_BYTES in http_event_client.c), and proven_loop_round_.");
    proven_http_event_client_destroy(client);
    spin(50);
    proven_loop_stop(g_visit_loop);
    proven_sys_thread_join(th);
    proven_http_event_server_destroy(server);
    proven_loop_destroy(g_visit_loop);
}

/* The same the other way: a download to a client on another thread, which reads while it is written.
 * What ends the server's turn is its own bound. */
typedef struct { proven_size_t sent, total, in_call; bool done; } visit_down_t;
static visit_down_t g_down;
static atomic_bool g_down_ended;
static proven_size_t g_down_got;                        /* the client's thread; read after it is joined */
static proven_err_t g_down_why;
static void down_feed(proven_http_stream_t *s) {
    static proven_byte_t piece[65536];
    while (g_down.sent < g_down.total) {
        const proven_size_t n = g_down.total - g_down.sent < sizeof piece ? g_down.total - g_down.sent : sizeof piece;
        const proven_result_size_t w = proven_http_stream_write(s, (proven_mem_view_t){ piece, n });
        if (w.err != PROVEN_OK) return;
        g_down.sent += w.value; g_down.in_call += w.value;
        if (w.value < n) return;
    }
    (void)proven_http_stream_end(s);
}
static void down_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *req) {
    (void)ctx; (void)req;
    if (proven_http_stream_begin(s, 200, NULL, 0, g_down.total) == PROVEN_OK) down_feed(s);
}
static void down_writable(void *ctx, proven_http_stream_t *s) { (void)ctx; down_feed(s); }
static void down_body(void *ctx, proven_http_event_request_t *r, proven_mem_view_t piece, bool last) { (void)ctx; (void)r; (void)last; g_down_got += piece.size; }
static void down_done(void *ctx, proven_http_event_request_t *r, proven_err_t why) { (void)ctx; (void)r; g_down_why = why; atomic_store(&g_down_ended, true); }

static void visit_bound_server(bool http2, bool tls, proven_size_t buffered) {
    const char *how = tls ? (http2 ? "HTTP/2 over TLS" : "HTTP/1.1 over TLS") : http2 ? "HTTP/2" : "HTTP/1.1";
    proven_http_event_server_config_t scfg = { .alloc = g_heap, .on = { .on_request = down_request, .on_writable = down_writable }, .http2 = http2, .max_buffered_output = buffered,
                                               .tls = tls ? (http2 ? g_server_tls_h2 : g_server_tls_h1) : NULL };
    proven_http_event_server_t *server = NULL;
    proven_net_addr_t at;
    PROVEN_TEST_ASSERT(proven_http_event_server_create(g_loop, &scfg, &server) == PROVEN_OK &&
                       proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server", how);
    proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = http2 && !tls, .http2 = tls, .tls = tls ? g_client_tls : NULL, .http2_window_bytes = (proven_u32)256 << 20 };
    proven_http_event_client_t *client = NULL;
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &g_visit_loop) == PROVEN_OK && proven_http_event_client_create(g_visit_loop, &ccfg, &client) == PROVEN_OK, "a client on a loop of its own", "");
    g_down = (visit_down_t){ .total = (proven_size_t)128 << 20 };
    g_down_got = 0; g_down_why = PROVEN_ERR_RESET;
    atomic_store(&g_down_ended, false);
    char url_[64];
    snprintf(url_, sizeof url_, tls ? "https://127.0.0.1:%u/" : "http://127.0.0.1:%u/", (unsigned)at.port);
    proven_http_event_request_options_t o = { .method = sv("GET"), .url = sv(url_), .on = { .on_body = down_body, .on_done = down_done } };
    proven_http_event_request_t *r = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_start(client, &o, &r) == PROVEN_OK, "a download of 128 MiB", "");
    const proven_sys_thread_t th = proven_sys_thread_create(visit_serve, NULL);
    proven_size_t most = 0;
    const proven_net_deadline_t until = proven_net_deadline_in(60000);
    while (!atomic_load(&g_down_ended) && proven_time_monotonic_now() < until) {
        g_down.in_call = 0;
        PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round", "");
        if (g_down.in_call > most) most = g_down.in_call;
    }
    proven_loop_stop(g_visit_loop);
    proven_sys_thread_join(th);
    PROVEN_TEST_ASSERT(atomic_load(&g_down_ended) && g_down_why == PROVEN_OK && g_down_got == g_down.total, "all of it arrives: a connection that left output for its next turn is called back", "Check ev_next_round and ev_run_due in net/src/http_event.c, and `yielded` in d_pump (http_event_h2.c).");
    const proven_size_t bound = ((proven_size_t)2 << 20) + 2 * buffered;
    if (most > bound) printf("most in one round, %s: %lu\n", how, (unsigned long)most);
    /* 1 MiB, passed by one write, and what the engine may hold before and after. */
    PROVEN_TEST_ASSERT(most <= bound, "and no round of the loop takes more than about 1 MiB of it, whatever the backend", "Check ev_wrote, ev_turn_over and EV_VISIT_BYTES in net/src/http_event.c, and proven_loop_round_.");
    proven_http_event_client_destroy(client);
    proven_loop_destroy(g_visit_loop);
    proven_http_event_server_destroy(server);
    spin(20);
}

int main(void) {
    PROVEN_TEST_SUITE("the event-driven HTTP client, speaking HTTP/2",
        "Requests that share one connection kept by the client, in the clear and over TLS: bodies both ways, compression, pause, abort, the server's limit on streams, time, and an origin that turns out to speak only HTTP/1.1.",
        "Inspect net/src/http_event_client_h2.c: proven_http_event_client_h2_start_ for the connection a request joins, r_submit for what is sent, c_response and c_body for what arrives, c_fall_back for an HTTP/1.1 origin, c_pump for the round.");

    g_heap = proven_heap_allocator();
    PROVEN_TEST_ASSERT(tp_build(), "the test's certificates and keys are issued", "");
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &g_loop) == PROVEN_OK, "a loop", "");
    proven_cert_store_t *anchors = NULL;
    PROVEN_TEST_ASSERT(proven_cert_store_create(g_heap, &anchors) == PROVEN_OK &&
                       proven_cert_store_add_pem(anchors, (proven_mem_view_t){ (const proven_byte_t *)TP_CA, strlen(TP_CA) }, NULL) == PROVEN_OK, "anchors", "");
    static const proven_u8str_view_t both[] = { { (const proven_byte_t *)"h2", 2 }, { (const proven_byte_t *)"http/1.1", 8 } };
    proven_tls_options_t co = { .alloc = g_heap, .anchors = anchors, .alpn = both, .alpn_count = 2 };
    proven_tls_options_t co_plain = { .alloc = g_heap, .anchors = anchors };
    proven_tls_options_t so = { .alloc = g_heap, .certificate_pem = { (const proven_byte_t *)TP_SERVER_ED, strlen(TP_SERVER_ED) }, .private_key_pem = { (const proven_byte_t *)TP_SERVER_ED_KEY, strlen(TP_SERVER_ED_KEY) },
                                .alpn = both, .alpn_count = 2 };
    proven_tls_options_t so_h1 = so; so_h1.alpn = NULL; so_h1.alpn_count = 0;
    proven_tls_config_t *client_no_alpn = NULL;
    PROVEN_TEST_ASSERT(proven_tls_config_create(&co, &g_client_tls) == PROVEN_OK && proven_tls_config_create(&co_plain, &client_no_alpn) == PROVEN_OK &&
                       proven_tls_config_create(&so, &g_server_tls_h2) == PROVEN_OK && proven_tls_config_create(&so_h1, &g_server_tls_h1) == PROVEN_OK, "TLS configurations", "");

    PROVEN_TEST_SECTION("making a client", "What TLS may agree to and what the client will speak must be the same thing.", "Check the ALPN comparison in proven_http_event_client_create.");
    {
        proven_http_event_client_t *client = NULL;
        proven_http_event_client_config_t cfg = { .alloc = g_heap, .tls = client_no_alpn, .http2 = true };
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &cfg, &client) == PROVEN_ERR_INVALID_ARG && !client, "HTTP/2 with a TLS configuration that does not offer h2 is refused", "");
        cfg.tls = g_client_tls; cfg.http2 = false;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &cfg, &client) == PROVEN_ERR_INVALID_ARG && !client, "and so is a TLS configuration that offers h2 to a client that will not speak it", "");
        cfg.tls = NULL; cfg.http2 = true;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &cfg, &client) == PROVEN_ERR_INVALID_ARG && !client, "and HTTP/2 by ALPN with no TLS at all", "");
    }

    PROVEN_TEST_SECTION("in the clear", "Every case, by prior knowledge.", "Check c_on_io: a connection in the clear is HTTP/2 as soon as it is connected.");
    cases(false);
    PROVEN_TEST_SECTION("over TLS", "The same cases, the protocol chosen by ALPN.", "Check c_readable: the choice is read when the handshake has finished.");
    cases(true);

    PROVEN_TEST_SECTION("the server's limit on streams", "More requests than the server allows at once on a connection.", "Check c_submit_waiting: a request the engine cannot take yet goes on waiting, and is sent when a stream ends.");
    {
        proven_http_event_server_t *server = server_on(NULL, true, 3);
        proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true, .max_waiting_requests = 20 };
        proven_http_event_client_t *client = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        static call_t c, many[21], extra;
        PROVEN_TEST_ASSERT(start(client, &c, "GET", "/hello", mv(""), 0) == PROVEN_OK, "a first request, to make the connection and learn the limit", "");
        c.plain = true;
        spin_until(&c.done, 5000);
        for (int i = 0; i < 21; i++) { PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/later", mv(""), 0) == PROVEN_OK, "a request is started", ""); many[i].plain = true; }
        /* Three are on streams; eighteen wait; the limit on waiting is twenty. */
        PROVEN_TEST_ASSERT(start(client, &extra, "GET", "/later", mv(""), 0) == PROVEN_OK && start(client, &c, "GET", "/later", mv(""), 0) == PROVEN_OK, "the nineteenth and twentieth to wait are taken", "");
        c.plain = extra.plain = true;
        static call_t over;
        PROVEN_TEST_ASSERT(start(client, &over, "GET", "/later", mv(""), 0) == PROVEN_ERR_BUSY, "and the next is PROVEN_ERR_BUSY: nothing waits without bound", "");
        for (int i = 0; i < 21; i++) spin_until(&many[i].done, 10000);
        spin_until(&c.done, 5000); spin_until(&extra.done, 5000);
        bool all = c.done && extra.done && c.why == PROVEN_OK && extra.why == PROVEN_OK;
        for (int i = 0; i < 21; i++) all = all && many[i].done && many[i].why == PROVEN_OK && many[i].got == 5 && many[i].dones == 1;
        PROVEN_TEST_ASSERT(all && proven_http_event_server_connections(server) == 1, "twenty-three requests at a limit of three streams are all answered, three at a time, on one connection", "");
        proven_http_event_client_destroy(client);
        /* And with no first request to learn the limit by: a burst on a connection that does
         * not exist yet waits for the server's settings, so none is sent ahead of them to be
         * refused. */
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a new client", "");
        for (int i = 0; i < 12; i++) { PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/later", mv(""), 0) == PROVEN_OK, "a request is started", ""); many[i].plain = true; }
        for (int i = 0; i < 12; i++) spin_until(&many[i].done, 10000);
        all = true;
        for (int i = 0; i < 12; i++) all = all && many[i].done && many[i].why == PROVEN_OK && many[i].got == 5;
        PROVEN_TEST_ASSERT(all, "twelve requests started at once on a new connection, at a limit of three, are all answered: none was sent before the limit was known", "");
        proven_http_event_client_destroy(client);
        spin(50);
        proven_http_event_server_destroy(server);
    }

    PROVEN_TEST_SECTION("a server that says goodbye", "GOAWAY with requests in flight and requests still waiting.", "Check the GOAWAY case of c_event: what was on a stream finishes, what was waiting is told it may be started again, and the next request makes a new connection.");
    {
        proven_http_event_server_t *server = server_on(NULL, true, 2);
        proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true };
        proven_http_event_client_t *client = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        static call_t many[6], after;
        const int served_before = g_served;
        for (int i = 0; i < 6; i++) { PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/later", mv(""), 0) == PROVEN_OK, "a request is started", ""); many[i].plain = true; }
        /* Until the server has two, its limit; four wait. Their answers come from a timer, which no
         * round runs before the goodbye: neither the order nor the outcome is left to the clock. */
        const proven_net_deadline_t taken = proven_net_deadline_in(5000);
        while (g_served - served_before < 2 && proven_time_monotonic_now() < taken) PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round", "");
        PROVEN_TEST_ASSERT(g_served - served_before == 2, "the server has taken two, its limit", "");
        proven_http_event_server_stop_listening(server);
        for (int i = 0; i < 6; i++) spin_until(&many[i].done, 5000);
        int ok = 0, again = 0; bool once = true;
        for (int i = 0; i < 6; i++) { if (many[i].why == PROVEN_OK && many[i].got == 5) ok++; if (many[i].why == PROVEN_ERR_AGAIN && many[i].responses == 0) again++; once = once && many[i].dones == 1; }
        PROVEN_TEST_ASSERT(ok == 2 && again == 4 && once, "the two the server had taken are answered; the four that were waiting end with PROVEN_ERR_AGAIN - they may be started again - each once", "");
        spin(100);
        PROVEN_TEST_ASSERT(proven_http_event_server_connections(server) == 0, "and the connection is gone", "");
        proven_net_addr_t at;
        PROVEN_TEST_ASSERT(proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "the server listens again", "");
        g_port = at.port;
        PROVEN_TEST_ASSERT(start(client, &after, "GET", "/hello", mv(""), 0) == PROVEN_OK, "a request started again", "");
        after.plain = true;
        spin_until(&after.done, 5000);
        PROVEN_TEST_ASSERT(after.done && after.why == PROVEN_OK && after.protocol == 2 && proven_http_event_server_connections(server) == 1, "makes a new connection and is answered", "");
        proven_http_event_client_destroy(client);
        spin(50);
        proven_http_event_server_destroy(server);
    }

    PROVEN_TEST_SECTION("two origins, one client", "Requests to two servers, interleaved.", "Check the comparison of scheme, host, port and address in proven_http_event_client_h2_start_: a connection is shared by the requests of its own origin and no other's.");
    {
        proven_http_event_server_t *first = server_on(NULL, true, 0);
        const proven_u16 first_port = g_port;
        proven_http_event_server_t *second = server_on(NULL, true, 0);
        const proven_u16 second_port = g_port;
        proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true };
        proven_http_event_client_t *client = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        static call_t many[12];
        for (int i = 0; i < 12; i++) { g_port = i % 2 ? second_port : first_port; PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/hello", mv(""), 0) == PROVEN_OK, "a request is started", ""); many[i].plain = true; }
        for (int i = 0; i < 12; i++) spin_until(&many[i].done, 5000);
        bool all = true;
        for (int i = 0; i < 12; i++) all = all && many[i].done && many[i].why == PROVEN_OK && many[i].got == 5 && many[i].protocol == 2;
        PROVEN_TEST_ASSERT(all && proven_http_event_server_connections(first) == 1 && proven_http_event_server_connections(second) == 1 && g_served_h2 == 12,
            "twelve requests, six to each of two servers, are answered on two connections: one for each origin", "");
        proven_http_event_client_destroy(client);
        spin(50);
        proven_http_event_server_destroy(first);
        proven_http_event_server_destroy(second);
    }

    PROVEN_TEST_SECTION("time", "A request that is not answered.", "Check r_expect and c_on_timer: each request has its own deadline.");
    {
        proven_http_event_server_t *server = server_on(NULL, true, 0);
        proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true, .response_timeout_ms = 150 };
        proven_http_event_client_t *client = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        static call_t slow, quick;
        PROVEN_TEST_ASSERT(start(client, &slow, "GET", "/never", mv(""), 0) == PROVEN_OK, "a request the server will not answer", "");
        spin_until(&slow.done, 3000);
        PROVEN_TEST_ASSERT(slow.done && slow.why == PROVEN_ERR_TIMEOUT && slow.dones == 1, "ends with PROVEN_ERR_TIMEOUT after the response timeout", "");
        PROVEN_TEST_ASSERT(start(client, &quick, "GET", "/hello", mv(""), 0) == PROVEN_OK, "and another, after it", "");
        quick.plain = true;
        spin_until(&quick.done, 3000);
        PROVEN_TEST_ASSERT(quick.done && quick.why == PROVEN_OK && proven_http_event_server_connections(server) == 1, "is answered on the same connection: one request's silence is its own", "");
        proven_http_event_client_destroy(client);
        spin(50);
        proven_http_event_server_destroy(server);
    }

    PROVEN_TEST_SECTION("a burst larger than either side will hold", "Six hundred requests at once on one connection, their answers a few times the output either side keeps.", "Check d_pump and c_pump: what a read sets off is written when the read has been worked through, and what does not fit the output bound waits its turn.");
    {
        proven_http_event_server_t *server = server_on(NULL, true, 1000);
        proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true };
        proven_http_event_client_t *client = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        enum { BURST = 600 };
        static call_t many[BURST];
        for (int i = 0; i < BURST; i++) PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/big/300", mv(""), 0) == PROVEN_OK, "a request is started", "");
        for (int i = 0; i < BURST; i++) spin_until(&many[i].done, 10000);
        int good = 0;
        for (int i = 0; i < BURST; i++) good += many[i].done && many[i].why == PROVEN_OK && many[i].status == 200 && many[i].dones == 1 && !many[i].bad && many[i].got == 300 && many[i].protocol == 2;
        PROVEN_TEST_ASSERT(good == BURST && proven_http_event_server_connections(server) == 1 && g_served_h2 == BURST,
            "every one of six hundred requests started together is answered whole, once, on the one connection", "");
        proven_http_event_client_destroy(client);
        spin(50);
        proven_http_event_server_destroy(server);
    }

    PROVEN_TEST_SECTION("what the server is told", "The URL is read once, when the request is started; the path, the query and the authority that reach the server are its own.", "Check proven_http_event_client_h2_start_ and r_submit: the target is the path and query of the copied URL, and :authority is the connection's host, in lower case, in brackets when it is an IPv6 address, with the port only when it is not the scheme's.");
    {
        proven_http_event_server_t *server = server_on(NULL, true, 100);
        proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true };
        proven_http_event_client_t *client = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        const proven_net_addr_t at = proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, g_port);
        char text[160], want[80];
        call_t c;
        /* Twice each: the first request of an origin waits for its connection, the second is
         * put on a stream from inside the call that starts it. */
        static const struct { const char *host, *rest, *target, *authority; } cases[] = {
            { "127.0.0.1", "/who?a=1&b=%20", "/who?a=1&b=%20", "127.0.0.1" },
            { "LocalHost.Example", "/who/Deep/Path", "/who/Deep/Path", "localhost.example" },
            { "[::1]", "/who?", "/who?", "[::1]" },
        };
        for (int k = 0; k < 6; k++) {
            const int i = k / 2;
            const int n = snprintf(text, sizeof text, "http://%s:%u%s", cases[i].host, (unsigned)g_port, cases[i].rest);
            snprintf(want, sizeof want, "%s:%u", cases[i].authority, (unsigned)g_port);
            memset(&c, 0, sizeof c);
            g_who_target[0] = g_who_host[0] = 0;
            proven_http_event_request_options_t o = { .url = { (const proven_byte_t *)text, (proven_size_t)n }, .address = &at,
                .on = { .on_response = on_response, .on_body = on_body, .on_done = on_done }, .ctx = &c };
            PROVEN_TEST_ASSERT(proven_http_event_client_start(client, &o, &c.request) == PROVEN_OK, "a request is started", cases[i].host);
            proven_http_event_request_set_user(c.request, &c);
            memset(text, '#', sizeof text);            /* the caller's URL is the caller's again once the call returns */
            spin_until(&c.done, 5000);
            PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.status == 200 && c.protocol == 2, "it is answered over HTTP/2", cases[i].host);
            PROVEN_TEST_ASSERT(strcmp(g_who_target, cases[i].target) == 0, "the server saw the path and the query as they were written", g_who_target);
            PROVEN_TEST_ASSERT(strcmp(g_who_host, want) == 0, "and the host in lower case, with its port, as the authority", g_who_host);
        }
        PROVEN_TEST_ASSERT(proven_http_event_server_connections(server) == 3, "three hosts, three connections", "");
        /* A query with no path before it is not a target HTTP/2 can carry. */
        const int n = snprintf(text, sizeof text, "http://127.0.0.1:%u?a=1", (unsigned)g_port);
        memset(&c, 0, sizeof c);
        proven_http_event_request_options_t o = { .url = { (const proven_byte_t *)text, (proven_size_t)n }, .on = { .on_done = on_done }, .ctx = &c };
        PROVEN_TEST_ASSERT(proven_http_event_client_start(client, &o, &c.request) == PROVEN_ERR_INVALID_ARG && c.request == NULL && c.dones == 0,
            "a query without a path is refused by the call, on a connection that is up", "");
        /* A body small enough to lie in the request's own allocation, and one that is not. */
        static proven_byte_t up[3000];
        for (proven_size_t i = 0; i < sizeof up; i++) up[i] = pattern(i);
        for (int k = 0; k < 2; k++) {
            const proven_size_t size = k ? sizeof up : 700;
            PROVEN_TEST_ASSERT(start(client, &c, "POST", "/echo", (proven_mem_view_t){ up, size }, 0) == PROVEN_OK, "a request with a body is started", "");
            spin_until(&c.done, 5000);
            PROVEN_TEST_ASSERT(c.done && c.why == PROVEN_OK && c.status == 200 && c.got == size && !c.bad, "its body comes back whole", k ? "3000 bytes" : "700 bytes");
        }
        proven_http_event_client_destroy(client);
        spin(50);
        proven_http_event_server_destroy(server);
    }

    PROVEN_TEST_SECTION("http2_cleartext, and a server that is not HTTP/2", "The setting says the server speaks HTTP/2 in the clear. This one does not.", "Check c_end_requests: a connection in the clear that was made and ended before the server's settings never was HTTP/2, and its requests end with PROVEN_ERR_UNSUPPORTED; every other ending is what it was. Check c_arm for the server that says nothing.");
    {
        proven_http_event_server_t *server = server_on(NULL, false, 0);
        proven_http_event_client_config_t ccfg = { .alloc = g_heap, .http2_cleartext = true };
        proven_http_event_client_t *client = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client told that its servers speak HTTP/2", "");
        static call_t many[3];
        for (int i = 0; i < 3; i++) PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/hello", mv(""), 0) == PROVEN_OK, "a request is started", "");
        for (int i = 0; i < 3; i++) spin_until(&many[i].done, 5000);
        bool all = true;
        for (int i = 0; i < 3; i++) all = all && many[i].done && many[i].why == PROVEN_ERR_UNSUPPORTED && many[i].dones == 1 && many[i].responses == 0;
        PROVEN_TEST_ASSERT(all && g_served == 0 && proven_http_event_client_requests(client) == 0,
            "each request ends once, with PROVEN_ERR_UNSUPPORTED and no response: the server never spoke HTTP/2, starting again would end the same way, and an HTTP/1.1 server's answer to the preface is not taken for a response", "");
        proven_http_event_client_destroy(client);
        spin(50);
        proven_http_event_server_destroy(server);

        /* A server that takes the connection and closes it without a word. */
        proven_net_listener_t quiet;
        proven_net_addr_t at;
        PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 4, &quiet, &at) == PROVEN_OK, "a listener that is no HTTP server at all", "");
        g_port = at.port; g_https = false;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        for (int i = 0; i < 2; i++) PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/hello", mv(""), 0) == PROVEN_OK, "a request is started", "");
        proven_net_conn_t taken;
        PROVEN_TEST_ASSERT(proven_net_accept(&quiet, proven_net_deadline_in(5000), &taken, NULL) == PROVEN_OK, "the connection is taken", "");
        spin(30);
        PROVEN_TEST_ASSERT(!many[0].done && !many[1].done, "while the server says nothing the requests wait", "");
        (void)proven_net_close(&taken);
        for (int i = 0; i < 2; i++) spin_until(&many[i].done, 5000);
        PROVEN_TEST_ASSERT(many[0].done && many[1].done && many[0].why == PROVEN_ERR_UNSUPPORTED && many[1].why == PROVEN_ERR_UNSUPPORTED && many[0].dones == 1 && many[1].dones == 1 &&
                           proven_http_event_client_requests(client) == 0, "closed without a word: PROVEN_ERR_UNSUPPORTED too, once each", "");
        /* A server that takes the connection, reads what it is sent and says nothing, for ever:
         * becoming an HTTP/2 connection is part of connecting, and has that long. */
        proven_http_event_client_destroy(client);
        spin(20);
        proven_http_event_client_config_t short_cfg = ccfg;
        short_cfg.connect_timeout_ms = 200;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &short_cfg, &client) == PROVEN_OK, "a client that waits 200 ms to be connected", "");
        for (int i = 0; i < 2; i++) PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/hello", mv(""), 0) == PROVEN_OK, "a request is started", "");
        PROVEN_TEST_ASSERT(proven_net_accept(&quiet, proven_net_deadline_in(5000), &taken, NULL) == PROVEN_OK, "the connection is taken", "");
        spin(30);
        static proven_byte_t drained[4096];
        (void)proven_net_read(&taken, (proven_mem_mut_t){ drained, sizeof drained }, PROVEN_NET_DONT_WAIT);
        for (int i = 0; i < 2; i++) spin_until(&many[i].done, 3000);
        PROVEN_TEST_ASSERT(many[0].done && many[1].done && many[0].why == PROVEN_ERR_TIMEOUT && many[1].why == PROVEN_ERR_TIMEOUT && many[0].dones == 1 && many[1].dones == 1,
            "a server that never says it is HTTP/2 is given connect_timeout_ms, and the requests end with PROVEN_ERR_TIMEOUT", "");
        (void)proven_net_close(&taken);
        /* A client destroyed while its connection waits for the server's settings: that says
         * nothing about the server. */
        for (int i = 0; i < 2; i++) PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/hello", mv(""), 0) == PROVEN_OK, "a request is started", "");
        PROVEN_TEST_ASSERT(proven_net_accept(&quiet, proven_net_deadline_in(5000), &taken, NULL) == PROVEN_OK, "the connection is taken", "");
        spin(30);
        PROVEN_TEST_ASSERT(!many[0].done && !many[1].done, "the requests wait", "");
        proven_http_event_client_destroy(client);
        PROVEN_TEST_ASSERT(many[0].done && many[1].done && many[0].why == PROVEN_ERR_AGAIN && many[1].why == PROVEN_ERR_AGAIN && many[0].dones == 1 && many[1].dones == 1,
            "destroying the client ends them with PROVEN_ERR_AGAIN, as it did: nothing was learnt about the server", "");
        (void)proven_net_close(&taken);
        spin(20);
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        /* And one where nothing listens: that is not a judgement on the protocol. */
        (void)proven_net_listener_close(&quiet);
        PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/hello", mv(""), 0) == PROVEN_OK, "a request to a port nobody listens on", "");
        spin_until(&many[0].done, 5000);
        PROVEN_TEST_ASSERT(many[0].done && many[0].why == PROVEN_ERR_REFUSED && many[0].dones == 1, "a connection that cannot be made is PROVEN_ERR_REFUSED, as it was", "");
        proven_http_event_client_destroy(client);
        spin(50);

        /* A server that did speak HTTP/2 and then went away with requests still waiting for a
         * stream: those may be started again, as before - it is the same kind of server. */
        server = server_on(NULL, true, 1);
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client", "");
        PROVEN_TEST_ASSERT(start(client, &many[0], "GET", "/never", mv(""), 0) == PROVEN_OK, "a request the server will sit on", "");
        for (int w = 0; g_served < 1 && w < 1000; w++) spin(5);
        PROVEN_TEST_ASSERT(g_served == 1, "the server has the request", "");
        for (int i = 1; i < 3; i++) PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/hello", mv(""), 0) == PROVEN_OK, "and two that wait for its one stream", "");
        spin(30);
        proven_http_event_server_destroy(server);
        for (int i = 0; i < 3; i++) spin_until(&many[i].done, 5000);
        PROVEN_TEST_ASSERT(many[0].done && many[0].why == PROVEN_ERR_RESET, "the request that was sent ends with PROVEN_ERR_RESET", "");
        PROVEN_TEST_ASSERT(many[1].done && many[2].done && many[1].why == PROVEN_ERR_AGAIN && many[2].why == PROVEN_ERR_AGAIN,
            "the two that were not sent end with PROVEN_ERR_AGAIN: the server had said it speaks HTTP/2", "");
        proven_http_event_client_destroy(client);
        spin(50);

        /* Over TLS the handshake has agreed on HTTP/2, so a server that goes away before its
         * settings was an HTTP/2 server all the same. This one is the TLS engine and a socket. */
        PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 4, &quiet, &at) == PROVEN_OK, "a listener", "");
        g_port = at.port; g_https = true;
        proven_http_event_client_config_t tcfg = { .alloc = g_heap, .tls = g_client_tls, .http2 = true };
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &tcfg, &client) == PROVEN_OK, "a client that asks for HTTP/2 over TLS", "");
        for (int i = 0; i < 2; i++) PROVEN_TEST_ASSERT(start(client, &many[i], "GET", "/hello", mv(""), 0) == PROVEN_OK, "a request is started", "");
        PROVEN_TEST_ASSERT(proven_net_accept(&quiet, proven_net_deadline_in(5000), &taken, NULL) == PROVEN_OK, "the connection is taken", "");
        proven_tls_conn_t *peer = NULL;
        PROVEN_TEST_ASSERT(proven_tls_server_create(g_server_tls_h2, &peer) == PROVEN_OK, "a TLS server's end", "");
        static proven_byte_t in[16384];
        bool broken = false;
        for (int round = 0; round < 400 && !broken && !(proven_tls_is_established(peer) && proven_tls_pending_output(peer).size == 0); round++) {
            spin(5);
            proven_result_size_t got = proven_net_read(&taken, (proven_mem_mut_t){ in, sizeof in }, PROVEN_NET_DONT_WAIT);
            for (proven_size_t pos = 0; got.err == PROVEN_OK && pos < got.value && !broken; ) {
                proven_size_t used = 0;
                if (proven_tls_feed(peer, (proven_mem_view_t){ in + pos, got.value - pos }, &used) != PROVEN_OK || used == 0) broken = true;
                pos += used;
            }
            proven_mem_view_t out = proven_tls_pending_output(peer);
            if (out.size > 0) {
                if (proven_net_write_all(&taken, out, proven_net_deadline_in(5000)).err != PROVEN_OK) broken = true;
                proven_tls_output_sent(peer, out.size);
            }
        }
        PROVEN_TEST_ASSERT(!broken && proven_tls_is_established(peer) && proven_tls_alpn(peer).size == 2 && memcmp(proven_tls_alpn(peer).ptr, "h2", 2) == 0, "the handshake is done, and h2 was agreed", "");
        spin(50);
        PROVEN_TEST_ASSERT(!many[0].done && !many[1].done, "the requests wait for the server's settings", "");
        (void)proven_net_close(&taken);
        for (int i = 0; i < 2; i++) spin_until(&many[i].done, 5000);
        PROVEN_TEST_ASSERT(many[0].done && many[1].done && many[0].why == PROVEN_ERR_AGAIN && many[1].why == PROVEN_ERR_AGAIN && many[0].dones == 1 && many[1].dones == 1,
            "gone before its settings, over TLS: PROVEN_ERR_AGAIN, as it was", "");
        proven_tls_conn_destroy(peer);
        (void)proven_net_listener_close(&quiet);
        proven_http_event_client_destroy(client);
        spin(50);
    }

    PROVEN_TEST_SECTION("retry_unsent", "With the setting, the client itself puts to the server again a request the server did not act on. The test is the server.", "Check r_unsent in http_event_client_h2.c - who may be put again, where, and how often - and its four callers: c_end_requests, the GOAWAY and STREAM_RESET cases of c_event, c_submit_waiting.");
    retries();
    PROVEN_TEST_SECTION("a reset where the end belongs", "A server that sends every byte its content-length declared and then RST_STREAM with NO_ERROR instead of END_STREAM.", "Check the RST_STREAM case of h2c_read in h2_conn.c (`declared_all`) and the STREAM_RESET case of c_event in http_event_client_h2.c.");
    reset_after_length();
    PROVEN_TEST_SECTION("a head too large", "A server that sends a response head larger than the client's max_head_bytes. The test is the server.", "Check `too_big` in h2c_headers in h2_conn.c (ev->too_large) and the STREAM_RESET case of c_event in http_event_client_h2.c.");
    big_head();

    PROVEN_TEST_SECTION("time, for a body and for output", "A response body that stops coming, and a server that stops reading.", "Check r_expect for a request's own deadline (body_timeout_ms once the head has come) and c_arm for the connection's (write_timeout_ms while output is queued).");
    time_limits();
    PROVEN_TEST_SECTION("turns", "Two request bodies at once to a server whose windows hold them both: what bounds them is the client's own output bound.", "Check `turn` and `sharing` in c_pump and c_room in net/src/http_event_client_h2.c: the round goes on behind the request that had the last turn, and a turn moves C2_TURN_BYTES.");
    turns();
    PROVEN_TEST_SECTION("a visit", "An upload that the socket and the server's window would take without end: the other connections of the loop must have their turns.", "Check C2_VISIT_BYTES in net/src/http_event_client_h2.c.");
    visit_bound(true);
    visit_bound(false);
    PROVEN_TEST_SECTION("a visit, the server's", "A download that the socket and the client's window would take without end: the server's other connections must have their turns.", "Check EV_VISIT_BYTES in net/src/http_event.c.");
    visit_bound_server(true, false, (proven_size_t)256 << 10);
    visit_bound_server(true, false, (proven_size_t)4 << 20);
    visit_bound_server(true, true, (proven_size_t)256 << 10);
    visit_bound_server(false, false, (proven_size_t)256 << 10);
    visit_bound_server(false, true, (proven_size_t)256 << 10);
    PROVEN_TEST_SECTION("retry_delay_ms and max_connections", "The wait before a try, and a limit on the connections of the whole client.", "Check r_delay, c_on_delay and r_undelay in http_event_client_h2.c; proven_http_event_client_room_ in c_open, proven_http_event_client_h2_close_idle_.");
    delay_and_limit();
    mixed_limit();
    PROVEN_TEST_SECTION("http2_window_bytes", "How much of a response body a server may send before the caller has taken any.", "Check initial_window where the engine is made in http_event_client_h2.c, and the limit in proven_http_event_client_create.");
    window();
    PROVEN_TEST_SECTION("windows that grow", "With http2_window_bytes 0 the client's and the server's windows may grow to 16 MiB while bodies are read (RFC-0019 section 10); with a value set they stay at it.", "Check where proven_h2_conn_grow_ is called in http_event_client_h2.c and http_event_h2.c, and h2c_stream_credit in h2_conn.c.");
    window_growth();
    PROVEN_TEST_SECTION("a connection out of stream numbers", "A client has 2^30 streams on a connection. The test puts the next number at the end.", "Check proven_http_event_client_h2_start_ and c_submit_waiting: PROVEN_ERR_INVALID_STATE from the engine's submit marks the connection as over, so that c_find passes it by.");
    numbers_run_out();
    PROVEN_TEST_SECTION("an origin that speaks only HTTP/1.1", "A client that asks for HTTP/2, and a server whose TLS does not offer it.", "Check c_fall_back: the requests that were waiting start again as HTTP/1.1 requests, known to their caller by the objects it already had.");
    {
        proven_http_event_server_t *server = server_on(g_server_tls_h1, false, 0);
        proven_http_event_client_config_t ccfg = { .alloc = g_heap, .tls = g_client_tls, .http2 = true };
        proven_http_event_client_t *client = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &ccfg, &client) == PROVEN_OK, "a client that would speak HTTP/2", "");
        static call_t many[6], up, later;
        for (int i = 0; i < 6; i++) { PROVEN_TEST_ASSERT(start(client, &many[i], "GET", i % 2 ? "/big/50000" : "/hello", mv(""), 0) == PROVEN_OK, "a request, before the origin is known", ""); many[i].plain = i % 2 == 0; }
        /* One whose body is written in pieces, begun while it is still waiting. */
        PROVEN_TEST_ASSERT(start(client, &up, "POST", "/echo", mv(""), 60000) == PROVEN_OK, "and one with a body to be written", "");
        up.to_send = 60000;
        call_pump(&up);
        PROVEN_TEST_ASSERT(up.sent == 0 && proven_http_event_client_requests(client) == 7, "which is not taken yet: there is no connection to write to", "");
        proven_http_event_request_t *held = many[0].request;
        for (int i = 0; i < 6; i++) spin_until(&many[i].done, 8000);
        spin_until(&up.done, 8000);
        bool all = true;
        for (int i = 0; i < 6; i++) all = all && many[i].done && many[i].why == PROVEN_OK && many[i].status == 200 && many[i].dones == 1 && !many[i].bad && many[i].protocol == 1 && many[i].got == (proven_size_t)(i % 2 ? 50000 : 5);
        PROVEN_TEST_ASSERT(all, "all six are answered - over HTTP/1.1, each with the user pointer it was given", "");
        PROVEN_TEST_ASSERT(held == many[0].request, "by the objects the caller already held", "");
        PROVEN_TEST_ASSERT(up.done && up.why == PROVEN_OK && up.got == 60000 && !up.bad && up.writables > 0 && up.protocol == 1, "and the body that was waiting to be written is asked for, written and echoed", "");
        PROVEN_TEST_ASSERT(g_served_h2 == 0 && g_served == 7, "the server saw seven HTTP/1.1 requests and no HTTP/2", "");
        /* The origin is remembered: the next request does not try again. */
        PROVEN_TEST_ASSERT(start(client, &later, "GET", "/hello", mv(""), 0) == PROVEN_OK, "a later request", "");
        later.plain = true;
        spin_until(&later.done, 5000);
        PROVEN_TEST_ASSERT(later.done && later.why == PROVEN_OK && later.protocol == 1 && g_served == 8 && proven_http_event_client_requests(client) == 0, "goes straight to HTTP/1.1", "");
        proven_http_event_client_destroy(client);
        spin(50);
        proven_http_event_server_destroy(server);
    }

    proven_tls_config_destroy(g_client_tls); proven_tls_config_destroy(client_no_alpn); proven_tls_config_destroy(g_server_tls_h2); proven_tls_config_destroy(g_server_tls_h1);
    proven_cert_store_destroy(anchors);
    proven_loop_destroy(g_loop);
    PROVEN_TEST_PASS("requests of the event-driven client share an HTTP/2 connection, each ends once, and an HTTP/1.1 origin is served as one.");
    return 0;
}
