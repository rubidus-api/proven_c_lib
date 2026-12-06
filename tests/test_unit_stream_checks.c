/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <string.h>

/* RFC-0060: what a library built with PROVEN_HTTP_STREAM_CHECKS finds. Built without it there is
 * nothing to find, and the test says so. */

#if !PROVEN_HTTP_STREAM_CHECKS
int main(void) {
    PROVEN_TEST_SUITE("stream checks", "A library built without PROVEN_HTTP_STREAM_CHECKS has none.", "");
    PROVEN_TEST_PASS("Not built with the checks: ./nob build -cflags -DPROVEN_HTTP_STREAM_CHECKS=1 runs this.");
    return 0;
}
#else

static int g_panics;
static char g_said[128];
static void on_panic(const char *msg) { g_panics++; snprintf(g_said, sizeof g_said, "%s", msg); }

static proven_allocator_t g_heap;
static long g_live;
static proven_result_mem_mut_t count_alloc(void *ctx, proven_size_t n, proven_size_t align) { proven_result_mem_mut_t r = g_heap.alloc_fn(ctx, n, align); if (r.err == PROVEN_OK) g_live++; return r; }
static proven_result_mem_mut_t count_realloc(void *ctx, void *p, proven_size_t old, proven_size_t n, proven_size_t align) { proven_result_mem_mut_t r = g_heap.realloc_fn(ctx, p, old, n, align); if (r.err == PROVEN_OK && !p) g_live++; return r; }
static void count_free(void *ctx, void *p) { if (p) g_live--; g_heap.free_fn(ctx, p); }

static proven_loop_t *g_loop;
static proven_http_stream_t *g_stream;
static int g_done, g_mode;
static proven_byte_t g_body[200000];

static void on_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *h) {
    (void)ctx; (void)h;
    g_stream = s;
    const proven_mem_view_t b = { g_body, sizeof g_body };
    if (g_mode == 0) (void)proven_http_stream_respond(s, 200, NULL, 0, (proven_mem_view_t){ g_body, 10 });
    else (void)proven_http_stream_respond_borrowed(s, 200, NULL, 0, b);
    if (g_mode == 2 && g_done == 0) g_body[sizeof g_body - 1] ^= 1;       /* the mistake: still lent */
}
static void on_done(void *ctx, proven_http_stream_t *s, proven_err_t why) { (void)ctx; (void)s; (void)why; g_done++; }

static bool g_cl_done;
static void cl_done(void *ctx, proven_http_event_request_t *r, proven_err_t why) { (void)ctx; (void)r; (void)why; g_cl_done = true; }

static void ask(proven_http_event_client_t *cl, proven_net_addr_t at) {
    proven_http_event_request_options_t o = { .url = PROVEN_LIT("http://localhost/"), .address = &at, .on = { .on_done = cl_done } };
    g_cl_done = false;
    g_done = 0;
    PROVEN_TEST_ASSERT(proven_http_event_client_start(cl, &o, NULL) == PROVEN_OK, "a request", "");
    const proven_net_deadline_t until = proven_net_deadline_in(20000);
    while ((!g_cl_done || g_done == 0) && proven_time_monotonic_now() < until) PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round", "");
    PROVEN_TEST_ASSERT(g_cl_done && g_done == 1, "answered and done", "");
}

static void stale(const char *how) {
    proven_http_stream_t *const s = g_stream;
    static const proven_http_header_t t = { PROVEN_LIT_INIT("a"), PROVEN_LIT_INIT("b") };
    proven_http_request_t head = { 0 };
    proven_ws_event_config_t ws = { 0 };
    proven_ws_stream_t *out = NULL;
    proven_size_t n = 0;
    (void)head; (void)ws; (void)out;
    g_panics = 0;
    bool ok = proven_http_stream_respond(s, 200, NULL, 0, (proven_mem_view_t){ 0 }) == PROVEN_ERR_INVALID_STATE && g_panics == 1;
    ok = ok && strstr(g_said, "after on_done") && proven_http_stream_respond_borrowed(s, 200, NULL, 0, (proven_mem_view_t){ 0 }) == PROVEN_ERR_INVALID_STATE && g_panics == 2;
    ok = ok && proven_http_stream_begin(s, 200, NULL, 0, 5) == PROVEN_ERR_INVALID_STATE && g_panics == 3;
    ok = ok && proven_http_stream_write(s, (proven_mem_view_t){ g_body, 1 }).err == PROVEN_ERR_INVALID_STATE && g_panics == 4;
    ok = ok && proven_http_stream_flush(s) == PROVEN_ERR_INVALID_STATE && proven_http_stream_end(s) == PROVEN_ERR_INVALID_STATE && g_panics == 6;
    ok = ok && proven_http_stream_end_trailers(s, &t, 1) == PROVEN_ERR_INVALID_STATE && proven_http_stream_trailers(s, NULL, 0, &n) == PROVEN_ERR_INVALID_STATE && g_panics == 8;
    if (ok) { proven_http_stream_abort(s); proven_http_stream_pause(s); proven_http_stream_resume(s); proven_http_stream_compress(s); proven_http_stream_set_user(s, &n); }
    ok = ok && g_panics == 13 && proven_http_stream_user(s) == NULL && proven_http_stream_buffered(s) == 0 && g_panics == 15;
    if (ok) { (void)proven_http_stream_peer(s); (void)proven_http_stream_protocol(s); (void)proven_http_stream_early(s); }
    PROVEN_TEST_ASSERT(ok && g_panics == 18, how, "each public call on the stale stream panics once and answers INVALID_STATE, NULL, 0 or nothing");
}

static proven_http_event_server_t *serve(proven_net_addr_t *at) {
    proven_http_event_server_config_t c = { .alloc = { .ctx = g_heap.ctx, .alloc_fn = count_alloc, .realloc_fn = count_realloc, .free_fn = count_free },
                                            .on = { .on_request = on_request, .on_done = on_done }, .http2 = true };
    proven_http_event_server_t *s = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_server_create(g_loop, &c, &s) == PROVEN_OK &&
                       proven_http_event_server_listen(s, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), at) == PROVEN_OK, "a server", "");
    return s;
}

int main(void) {
    PROVEN_TEST_SUITE("stream checks", "RFC-0060: a stream used after on_done, and a lent body changed, are panics; what is kept for it is bounded and given back.",
                      "Inspect EV_GONE, proven_http_stream_gone_ and H2_LENT_CHECK in net/src.");
    g_heap = proven_heap_allocator();
    proven_set_panic_handler(on_panic);
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &g_loop) == PROVEN_OK, "a loop", "");
    proven_net_addr_t at;
    proven_http_event_server_t *server = serve(&at);
    proven_http_event_client_config_t h2 = { .alloc = g_heap, .http2_cleartext = true }, h1 = { .alloc = g_heap };
    proven_http_event_client_t *two = NULL, *one = NULL;
    PROVEN_TEST_ASSERT(proven_http_event_client_create(g_loop, &h2, &two) == PROVEN_OK && proven_http_event_client_create(g_loop, &h1, &one) == PROVEN_OK, "clients of both protocols", "");

    PROVEN_TEST_SECTION("after on_done", "Each public function on a finished stream.", "EV_GONE in net/src/http_event.c.");
    g_mode = 0;
    ask(two, at);
    stale("HTTP/2");
    ask(one, at);
    g_panics = 0;
    PROVEN_TEST_ASSERT(proven_http_stream_respond(g_stream, 200, NULL, 0, (proven_mem_view_t){ 0 }) == PROVEN_ERR_INVALID_STATE && g_panics == 0, "HTTP/1.1, the connection still open: refused, no panic", "");
    proven_http_event_client_destroy(one);
    for (int i = 0; i < 30; ++i) PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round", "");
    stale("HTTP/1.1, the connection gone");

    PROVEN_TEST_SECTION("a lent body", "Unchanged until on_done, and changed while it is lent.", "H2_LENT_CHECK in net/src/http_event_h2.c.");
    g_panics = 0;
    g_mode = 1;
    ask(two, at);
    PROVEN_TEST_ASSERT(g_panics == 0, "left alone: no panic", "");
    g_mode = 2;
    ask(two, at);
    PROVEN_TEST_ASSERT(g_panics == 1 && strstr(g_said, "changed before on_done"), "one byte changed: one panic", "");

    PROVEN_TEST_SECTION("what is kept", "256 finished streams, and none after the server.", "proven_http_stream_gone_ and ev_server_free.");
    g_mode = 0;
    g_panics = 0;
    for (int i = 0; i < 300; ++i) ask(two, at);
    const long full = g_live;
    for (int i = 0; i < 300; ++i) ask(two, at);
    PROVEN_TEST_ASSERT(g_live <= full + 2 && g_panics == 0, "three hundred more hold no more memory", "");
    proven_http_event_client_destroy(two);
    proven_http_event_server_destroy(server);
    for (int i = 0; i < 30; ++i) PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round", "");
    proven_loop_destroy(g_loop);
    PROVEN_TEST_ASSERT(g_live == 0, "the server's end gives all of it back", "");
    PROVEN_TEST_PASS("the mistakes are found, and nothing is kept past the server.");
    return 0;
}
#endif
