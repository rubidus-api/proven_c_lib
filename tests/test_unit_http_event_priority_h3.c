/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "../net/src/proven_internal_h3.h"
#include "../net/src/proven_internal_http_priority.h"
#include "../net/src/proven_internal_quic_net.h"
#include "test_unit_tls_pki.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * HTTP priorities (RFC 9218) in the event-driven server, over HTTP/3.
 *
 * As test_unit_http_event_priority does for HTTP/2: a response without end, the plug, at urgency
 * 7 fills the connection's flow-control window first, because the client stops reading it. A
 * batch is asked for and answered; then the client reads the plug, the window opens, and what
 * follows is the order QUIC's packets are filled in. The client writes down how many bytes of
 * every other stream it had when each one ended.
 */

#ifndef PROVEN_NO_HTTP3

static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }

#define WINDOW ((proven_u32)65536)             /* the client's, for the connection: no more than its socket holds, as a datagram lost comes later than its turn */
#define STREAM_WINDOW ((proven_u32)1 << 20)
#define MAX_STREAMS 64
#define MAX_BODY ((proven_size_t)4 << 20)

static proven_allocator_t g_heap;
static proven_loop_t *g_loop;
static proven_http_event_server_t *g_server;
static proven_job_sys_t *g_threads;
static proven_job_group_t g_running;
static proven_tls_config_t *g_server_tls, *g_client_tls;
static proven_byte_t *g_body;

static proven_byte_t pat(proven_size_t i) { return (proven_byte_t)('a' + (i * 7 + i / 251) % 26); }

// -----------------------------------------------------------------------------
// The application. A path is a letter and a size: r respond, w write until refused, z the same
// compressed; p the plug, which never ends.
// -----------------------------------------------------------------------------

typedef struct { proven_http_stream_t *stream; proven_size_t sent, total; char how; } app_t;

static int g_batch, g_held;
static bool g_backwards;
static app_t *g_app[MAX_STREAMS];
static int g_override_at = -1;
static proven_http_priority_t g_override, g_seen[MAX_STREAMS];
static atomic_int g_done, g_done_ok, g_bad, g_refused, g_answered;
static int g_in_call;

static void app_write(app_t *a) {
    while (a->sent < a->total) {
        const proven_size_t n = a->total - a->sent < 8192 ? a->total - a->sent : 8192;
        g_in_call++;
        proven_result_size_t w = proven_http_stream_write(a->stream, (proven_mem_view_t){ g_body + a->sent % 26000, n });
        g_in_call--;
        if (w.err != PROVEN_OK) return;
        a->sent += w.value;
        if (w.value < n) { atomic_fetch_add(&g_refused, 1); return; }
    }
    (void)proven_http_stream_end(a->stream);
}

static void app_answer(app_t *a) {
    if (a->how == 'r') { (void)proven_http_stream_respond(a->stream, 200, NULL, 0, (proven_mem_view_t){ g_body, a->total }); return; }
    if (a->how == 'z') proven_http_stream_compress(a->stream);
    if (proven_http_stream_begin(a->stream, 200, NULL, 0, PROVEN_HTTP_EVENT_LENGTH_UNKNOWN) == PROVEN_OK) app_write(a);
}

static void on_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *req) {
    (void)ctx;
    app_t *a = calloc(1, sizeof *a);
    char num[16] = { 0 };
    if (!a || req->target.size < 2 || req->target.size > 15) { atomic_fetch_add(&g_bad, 1); free(a); return; }
    memcpy(num, req->target.ptr + 2, req->target.size - 2);
    *a = (app_t){ .stream = s, .how = (char)req->target.ptr[1], .total = (proven_size_t)strtoul(num, NULL, 10) };
    proven_http_stream_set_user(s, a);
    if (a->how == 'p') { a->total = (proven_size_t)1 << 30; app_answer(a); return; }
    if (g_override_at == g_held && proven_http_stream_set_priority(s, g_override) != PROVEN_OK) atomic_fetch_add(&g_bad, 1);
    g_app[g_held++] = a;
    if (g_held < g_batch) return;
    const int n = g_held;
    g_held = 0;
    app_t *all[MAX_STREAMS];
    memcpy(all, g_app, sizeof all);
    for (int i = 0; i < n; i++) g_seen[i] = proven_http_stream_priority(all[i]->stream);
    for (int i = 0; i < n; i++) app_answer(all[g_backwards ? n - 1 - i : i]);
    atomic_fetch_add(&g_answered, n);
}
static void on_writable(void *ctx, proven_http_stream_t *s) {
    (void)ctx;
    if (g_in_call) atomic_fetch_add(&g_bad, 1);        /* never from inside a call of the handler's */
    app_write(proven_http_stream_user(s));
}
static void on_done(void *ctx, proven_http_stream_t *s, proven_err_t why) {
    (void)ctx;
    app_t *a = proven_http_stream_user(s);
    if (a && a->how != 'p') { if (why == PROVEN_OK) atomic_fetch_add(&g_done_ok, 1); atomic_fetch_add(&g_done, 1); }
    free(a);
}

static void run_loop(void *arg) { (void)arg; (void)proven_loop_run(g_loop); }
static atomic_int g_ran;
static void do_destroy(void *ctx) { (void)ctx; proven_http_event_server_destroy(g_server); g_server = NULL; atomic_fetch_add(&g_ran, 1); }

static proven_u16 server_start(proven_http_event_server_config_t cfg) {
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &g_loop) == PROVEN_OK, "a loop", "");
    cfg.on = (proven_http_event_callbacks_t){ .on_request = on_request, .on_writable = on_writable, .on_done = on_done };
    cfg.http3 = true;
    cfg.tls = g_server_tls;
    PROVEN_TEST_ASSERT(proven_http_event_server_create(g_loop, &cfg, &g_server) == PROVEN_OK, "a server", "");
    proven_net_addr_t bound;
    PROVEN_TEST_ASSERT(proven_http_event_server_listen(g_server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &bound) == PROVEN_OK, "listening", "");
    proven_job_group_init(&g_running);
    PROVEN_TEST_ASSERT(proven_job_group_submit(g_threads, &g_running, run_loop, NULL) == PROVEN_OK, "the loop's thread", "");
    return bound.port;
}
static void server_stop(void) {
    const int before = atomic_load(&g_ran);
    PROVEN_TEST_ASSERT(proven_loop_post(g_loop, do_destroy, NULL) == PROVEN_OK, "posted", "");
    for (int i = 0; i < 20000 && atomic_load(&g_ran) == before; i++) proven_time_sleep(1);
    proven_loop_stop(g_loop);
    proven_job_group_wait(g_threads, &g_running);
    proven_loop_destroy(g_loop);
    g_loop = NULL;
}

// -----------------------------------------------------------------------------
// The client: request k is stream 4k + 4; stream 0 is the plug, or a first request
// -----------------------------------------------------------------------------

typedef struct {
    proven_net_udp_t udp;
    proven_net_addr_t server;
    proven_quic_conn_t *q;
    proven_h3_conn_t *h;
    proven_tls_session_t session;
    bool established, closed, bad;
    proven_u64 code;
    int n, ended, given_up;
    proven_size_t plug, got[MAX_STREAMS + 1], at_end[MAX_STREAMS + 1][MAX_STREAMS + 1];
    bool end[MAX_STREAMS + 1], zipped[MAX_STREAMS + 1];
    int order[MAX_STREAMS + 1];
} cl_t;

static proven_u64 us_now(void) { return (proven_u64)proven_time_monotonic_now() / 1000u; }
static proven_u64 sid(int k) { return 4u * (proven_u64)k + 4u; }

static void cl_event(cl_t *c, const proven_h3_event_t *ev) {
    if (ev->kind == PROVEN_H3_EV_CLOSED) { c->closed = true; c->code = ev->code; return; }
    if (ev->kind == PROVEN_H3_EV_QUIC) { if (ev->quic.kind == PROVEN_QUIC_EV_ESTABLISHED) c->established = true; return; }
    if (ev->kind == PROVEN_H3_EV_GOAWAY) return;
    if (ev->stream_id == 0) { c->plug += ev->data.size; if (ev->end_stream) c->end[MAX_STREAMS] = true; return; }
    const int k = (int)(ev->stream_id / 4) - 1;
    if (k >= c->n || k < c->given_up) return;                              /* not one of a batch whose order is looked at */
    if (ev->kind == PROVEN_H3_EV_STREAM_RESET) c->bad = true;
    if (ev->kind == PROVEN_H3_EV_HEADERS) for (proven_size_t i = 0; i < ev->field_count; i++) if (proven_u8str_view_eq_ascii_ci(ev->fields[i].name, sv("content-encoding"))) c->zipped[k] = true;
    if (ev->kind == PROVEN_H3_EV_DATA) c->got[k] += ev->data.size;
    if (ev->end_stream && !c->end[k]) {
        c->end[k] = true;
        c->order[c->ended++] = k;
        memcpy(c->at_end[k], c->got, sizeof c->got);
    }
}

/* One round: what is queued goes out, datagrams are waited for at most `ms`, events are read. */
static void cl_pump(cl_t *c, proven_u32 ms) {
    static proven_byte_t dg[65536];
    for (int k = 0; k < 256; ++k) {
        proven_size_t len = 0;
        proven_quic_addr_t to;
        if (proven_quic_conn_send(c->q, us_now(), (proven_mem_mut_t){ dg, sizeof dg }, &len, &to, NULL) != PROVEN_OK || len == 0) break;
        (void)proven_net_udp_send_to(&c->udp, c->server, (proven_mem_view_t){ dg, len }, proven_net_deadline_in(100));
    }
    const proven_quic_addr_t sa = proven_quic_addr_of_(&c->server);
    proven_net_addr_t from;
    proven_result_size_t r = proven_net_udp_recv_from(&c->udp, (proven_mem_mut_t){ dg, sizeof dg }, &from, ms ? proven_net_deadline_in(ms) : PROVEN_NET_DONT_WAIT);
    proven_h3_event_t ev;
    for (int k = 0; r.err == PROVEN_OK && k < 256; ++k) {
        (void)proven_quic_conn_receive(c->q, (proven_mem_view_t){ dg, r.value }, &sa, 0, us_now());
        while (proven_h3_conn_poll(c->h, &ev)) cl_event(c, &ev);       /* one datagram at a time: what came first is counted first */
        r = proven_net_udp_recv_from(&c->udp, (proven_mem_mut_t){ dg, sizeof dg }, &from, PROVEN_NET_DONT_WAIT);
    }
    if (proven_quic_conn_deadline(c->q) <= us_now()) proven_quic_conn_timeout(c->q, us_now());
    while (proven_h3_conn_poll(c->h, &ev)) cl_event(c, &ev);
}

static void cl_open(cl_t *c, proven_u16 port, proven_u32 stream_window) {
    memset(c, 0, sizeof *c);
    c->server = proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, port);
    PROVEN_TEST_ASSERT(proven_net_udp_open(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &c->udp, NULL) == PROVEN_OK, "a socket", "");
    (void)proven_net_udp_set_buffers(&c->udp, 0, 4u << 20, NULL, NULL);      /* the system's own may not hold a whole flight */
    const proven_quic_config_t qc = { .alloc = g_heap, .tls = g_client_tls, .stream_window = stream_window ? stream_window : STREAM_WINDOW, .conn_window = WINDOW };
    const proven_quic_addr_t sa = proven_quic_addr_of_(&c->server);
    const proven_h3_config_t hc = { .alloc = g_heap };
    PROVEN_TEST_ASSERT(proven_quic_conn_client_create(&qc, sv("example.test"), &c->session, &sa, us_now(), &c->q) == PROVEN_OK && proven_h3_conn_create(&hc, c->q, &c->h) == PROVEN_OK, "the client's engines", "");
    for (int i = 0; i < 2000 * (int)PROVEN_TEST_BULK_SCALE && !c->established && !c->closed; i++) cl_pump(c, 5);
    PROVEN_TEST_ASSERT(c->established, "a connection", "");
    cl_pump(c, 2);
}
static void cl_close(cl_t *c) {
    if (!c->closed) proven_quic_conn_close(c->q, true, PROVEN_H3_NO_ERROR);
    cl_pump(c, 0);
    proven_h3_conn_destroy(c->h); proven_quic_conn_destroy(c->q);
    (void)proven_net_udp_close(&c->udp);
}

static proven_u64 cl_begin(cl_t *c, const char *path, const char *prio) {
    const proven_http_header_t h[] = { { sv(":method"), sv("GET") }, { sv(":scheme"), sv("https") }, { sv(":authority"), sv("example.test") }, { sv(":path"), sv(path) },
                                       { sv("accept-encoding"), sv("gzip") }, { sv("priority"), sv(prio ? prio : "") } };
    proven_u64 id = 0;
    PROVEN_TEST_ASSERT(proven_h3_submit_request(c->h, h, prio ? 6 : 5, true, &id) == PROVEN_OK, "a request", path);
    return id;
}
static void cl_ask(cl_t *c, const char *path, const char *prio) { PROVEN_TEST_ASSERT(cl_begin(c, path, prio) == sid(c->n), "the stream it should be", ""); c->n++; }

/* Bytes on the client's control stream, its first unidirectional one. */
static void cl_control(cl_t *c, const proven_byte_t *p, proven_size_t n) {
    proven_size_t taken = 0;
    PROVEN_TEST_ASSERT(proven_quic_stream_write(c->q, 2, (proven_mem_view_t){ p, n }, false, &taken) == PROVEN_OK && taken == n, "bytes on the control stream", "");
}
static proven_size_t put_update(proven_byte_t *p, proven_u64 type, proven_u64 id, const char *text, proven_size_t n) {
    proven_size_t at = proven_quic_varint_put(type, p);
    at += proven_quic_varint_put(proven_quic_varint_len(id) + n, p + at);
    at += proven_quic_varint_put(id, p + at);
    memcpy(p + at, text, n);
    return at + n;
}
static void cl_update(cl_t *c, proven_u64 id, const char *text) {
    proven_byte_t f[64];
    cl_control(c, f, put_update(f, PROVEN_H3_FRAME_PRIORITY_UPDATE, id, text, strlen(text)));
}

static void batch(int n, bool backwards) { g_batch = n; g_backwards = backwards; g_held = 0; atomic_store(&g_done, 0); atomic_store(&g_done_ok, 0); atomic_store(&g_refused, 0); atomic_store(&g_answered, 0); }

static void cl_first(cl_t *c) {
    batch(1, false);
    (void)cl_begin(c, "/r1", NULL);
    for (int i = 0; i < 2000 && !(c->end[MAX_STREAMS] && atomic_load(&g_done) == 1); i++) cl_pump(c, 5);
}

/* A connection whose window the plug has filled, for a batch of `n`. */
static void cl_plugged(cl_t *c, proven_u16 port, int n, bool backwards) {
    cl_open(c, port, 0);
    batch(n, backwards);
    proven_quic_stats_t st;
    proven_quic_conn_stats(c->q, &st);
    const proven_u64 first = st.bytes_received;
    (void)cl_begin(c, "/p", "u=7");
    proven_h3_stream_pause(c->h, 0, true);         /* nothing of it is read, so the window stays what it is */
    /* Until the window is what the plug has in it: that many bytes have come (packets add over 1 in 64), and
     * nothing more does. Quiet alone would not say it: a loaded machine can stop the server for longer. */
    proven_u64 last = 0;
    for (int still = 0, i = 0; still < 6 || st.bytes_received - first < WINDOW + WINDOW / 64; ++i) {
        PROVEN_TEST_ASSERT(i < 10000, "the plug fills the window", "");
        cl_pump(c, 5);
        proven_quic_conn_stats(c->q, &st);
        still = st.packets_received == last ? still + 1 : 0;
        last = st.packets_received;
    }
}
/* The batch has been asked for: when it has been answered, the plug is read again. */
static void cl_unplug(cl_t *c) {
    for (int i = 0; i < 1000 && atomic_load(&g_answered) < g_batch; i++) cl_pump(c, 5);
    for (int i = 0; i < 3; i++) cl_pump(c, 5);
    proven_size_t most = 0;
    for (int i = 0; i < c->n; i++) if (c->got[i] > most) most = c->got[i];
    if (most > 0 || atomic_load(&g_answered) != g_batch) printf("    %zu bytes of one; %d answered\n", (size_t)most, atomic_load(&g_answered));
    PROVEN_TEST_ASSERT(atomic_load(&g_answered) == g_batch && most == 0, "all are answered, and nothing of any has been sent", "");
    proven_h3_stream_pause(c->h, 0, false);
}

static bool cl_all(cl_t *c, int n) {
    for (int idle = 0; c->ended < n && !c->closed && idle < 400 * (int)PROVEN_TEST_BULK_SCALE;) {
        proven_size_t before = 0, after = 0;
        for (int i = 0; i < MAX_STREAMS; i++) before += c->got[i];
        cl_pump(c, 10);
        for (int i = 0; i < MAX_STREAMS; i++) after += c->got[i];
        idle = before == after ? idle + 1 : 0;
    }
    return c->ended == n && !c->bad && !c->closed;
}
static bool settled(int n) { for (int i = 0; i < 5000 && atomic_load(&g_done) < n; i++) proven_time_sleep(1); return atomic_load(&g_done) == n && atomic_load(&g_done_ok) == n && atomic_load(&g_bad) == 0; }

static bool order_is(const cl_t *c, const int *want, int n) {
    bool same = true;
    for (int i = 0; i < n; i++) same = same && c->order[i] == want[i];
    if (!same) for (int i = 0; i < n; i++) printf("    ended %d: request %d\n", i, c->order[i]);
    return same;
}

// -----------------------------------------------------------------------------
// The order
// -----------------------------------------------------------------------------

/* What may have come of a later one when an earlier one ends: a packet or two put in its place
 * on the way, not a share. A datagram lost at the end of one is more than that: what comes after
 * it goes on until it is sent again. So a batch that shows more is asked for again, three times in
 * all; an order that is wrong is wrong each time. */
#define STRAY ((proven_size_t)6000)
#define TRIES 3

static void order_cases(proven_u16 port, char how) {
    cl_t *c = malloc(sizeof *c);
    char p[16];
    snprintf(p, sizeof p, "/%c100000", how);
    printf("  -- answered with '%c'\n", how);

    for (int k = 1;; k++) {
    cl_plugged(c, port, 5, false);
    { const char *u[] = { "u=5", "u=3", "u=0", "u=6", "u=1" }; for (int i = 0; i < 5; i++) cl_ask(c, p, u[i]); }
    cl_unplug(c);
    PROVEN_TEST_ASSERT(cl_all(c, 5) && order_is(c, (int[]){ 2, 4, 1, 0, 3 }, 5), "the most urgent ends first, then the next", "");
    printf("    when u=0 ended: %zu %zu %zu %zu; when u=3 ended, u=5 had %zu\n", (size_t)c->at_end[2][4], (size_t)c->at_end[2][1], (size_t)c->at_end[2][0], (size_t)c->at_end[2][3], (size_t)c->at_end[1][0]);
    if (c->at_end[2][0] + c->at_end[2][1] + c->at_end[2][3] + c->at_end[2][4] <= STRAY && c->at_end[1][0] <= STRAY) break;
    PROVEN_TEST_ASSERT(k < TRIES && settled(5), "one ends before anything less urgent is sent", "");
    cl_close(c);
    }
    PROVEN_TEST_ASSERT(settled(5) && g_seen[0].urgency == 5 && g_seen[2].urgency == 0 && !g_seen[2].incremental, "each is done; the handler is told what the client asked for", "");
    cl_close(c);

    for (int k = 1;; k++) {
    cl_plugged(c, port, 4, true);
    for (int i = 0; i < 4; i++) cl_ask(c, p, i == 2 ? "u=3" : NULL);
    cl_unplug(c);
    PROVEN_TEST_ASSERT(cl_all(c, 4) && order_is(c, (int[]){ 0, 1, 2, 3 }, 4), "nothing said, or u=3: one after another in the order asked, though answered backwards", "");
    if (c->at_end[0][1] + c->at_end[0][2] + c->at_end[0][3] <= STRAY && c->at_end[1][2] + c->at_end[2][3] <= STRAY) break;
    PROVEN_TEST_ASSERT(k < TRIES && settled(4), "one ends before the next begins", "");
    cl_close(c);
    }
    PROVEN_TEST_ASSERT(settled(4) && g_seen[0].urgency == 3 && !g_seen[0].incremental, "urgency 3, not incremental, is what the handler reads", "");
    cl_close(c);

    cl_plugged(c, port, 4, false);
    for (int i = 0; i < 4; i++) cl_ask(c, p, "i");
    cl_unplug(c);
    PROVEN_TEST_ASSERT(cl_all(c, 4), "four incremental ones", "");
    { proven_size_t least = MAX_BODY; for (int i = 0; i < 4; i++) if (c->at_end[c->order[0]][i] < least) least = c->at_end[c->order[0]][i];
      printf("    when the first ended, the last had %zu of 100000\n", (size_t)least);
      PROVEN_TEST_ASSERT(least + 16384 >= 100000, "share the line", ""); }
    PROVEN_TEST_ASSERT(settled(4) && g_seen[0].incremental, "the handler reads incremental", "");
    cl_close(c);

    for (int turn = 0; turn < 2; turn++) {
        cl_plugged(c, port, 2, false);
        cl_ask(c, p, turn ? "i" : "u=3"); cl_ask(c, p, turn ? "u=3" : "u=3, i");
        cl_unplug(c);
        PROVEN_TEST_ASSERT(cl_all(c, 2) && c->at_end[c->order[0]][c->order[1]] + 16384 >= 100000, turn ? "an incremental response does not starve a later one that is not" : "nor the other way round", "");
        PROVEN_TEST_ASSERT(settled(2), "both done", "");
        cl_close(c);
    }

    /* The send buffers are full of what is less urgent when the urgent one is asked for: it has
     * the room that comes free. */
    snprintf(p, sizeof p, "/%c900000", how);
    cl_plugged(c, port, 7, false);
    for (int i = 0; i < 6; i++) cl_ask(c, p, i % 2 ? "u=5" : "u=5, i");
    cl_ask(c, p, "u=1");
    cl_unplug(c);
    PROVEN_TEST_ASSERT(cl_all(c, 7), "seven of 900,000 bytes", "");
    { proven_size_t others = 0; for (int i = 0; i < 6; i++) others += c->at_end[6][i];
      printf("    when the urgent one ended, the six others had %zu of 5400000\n", (size_t)others);
      PROVEN_TEST_ASSERT(c->order[0] == 6 && others <= 2700000, "the urgent one, answered last into full buffers, ends first and ahead", "Inspect d_round and s_ahead in net/src/http_event_h3.c."); }
    PROVEN_TEST_ASSERT(settled(7), "all done", "");
    cl_close(c);

    /* The same six times over, all alike: who has the freed room next. By turns, three times: turns that
     * are not of equal bytes come out even now and then. */
    for (int round = 0; round < 4; round++) {
        const bool shares = round > 0;
        cl_plugged(c, port, 6, true);
        for (int i = 0; i < 6; i++) cl_ask(c, p, shares ? "i" : NULL);
        cl_unplug(c);
        PROVEN_TEST_ASSERT(cl_all(c, 6) && settled(6), "six of 900,000 bytes", "");
        proven_size_t least = MAX_BODY;
        for (int i = 0; i < 6; i++) if (c->at_end[c->order[0]][i] < least) least = c->at_end[c->order[0]][i];
        printf("    %s: when the first ended, the last had %zu of 900000\n", shares ? "incremental" : "not", (size_t)least);
        if (shares) PROVEN_TEST_ASSERT(least >= 700000, "incremental ones have it by turns", "Inspect `served` in net/src/http_event_h3.c.");
        else PROVEN_TEST_ASSERT(order_is(c, (int[]){ 0, 1, 2, 3, 4, 5 }, 6), "the others in the order asked", "");
        cl_close(c);
    }

    /* Those that come late share from then on: they are not owed what the others had before them. Six, so that
     * they could fill the connection's send buffer (1 MiB, 256 KiB a stream) by themselves. */
    snprintf(p, sizeof p, "/%c4000000", how);
    cl_open(c, port, 0); cl_first(c); batch(1, false);
    cl_ask(c, p, "u=3, i"); cl_ask(c, p, "u=3, i");
    for (int i = 0; i < 20000 && c->got[0] + c->got[1] < 3000000; i++) cl_pump(c, 5);
    snprintf(p, sizeof p, "/%c1200000", how);
    for (int i = 0; i < 6; i++) cl_ask(c, p, "u=3, i");
    for (int i = 0; i < 20000 && c->got[2] < 400000; i++) cl_pump(c, 5);
    const proven_size_t before = c->got[0] + c->got[1], late = c->got[2];
    for (int i = 0; i < 20000 && c->got[2] < 1000000; i++) cl_pump(c, 5);
    printf("    while a late one had %zu, the two before it had %zu\n", (size_t)(c->got[2] - late), (size_t)(c->got[0] + c->got[1] - before));
    PROVEN_TEST_ASSERT(c->got[2] >= 1000000 && c->got[0] + c->got[1] - before >= 600000, "the late ones do not have the line to themselves", "Inspect `turn` in net/src/http_event_h3.c.");
    PROVEN_TEST_ASSERT(cl_all(c, 8) && settled(8), "all end", "");
    cl_close(c);

    /* The one that waits for room is given up, again and again: the next one waits in its place. */
    for (int k = 0; k < 6; k++) {
        cl_plugged(c, port, 6, false);
        for (int i = 0; i < 6; i++) cl_ask(c, p, i < 3 ? "u=2" : "u=4, i");
        cl_unplug(c);
        for (int i = 0; i < 3; i++) {
            for (int j = 0; j <= k; j++) cl_pump(c, 1);
            PROVEN_TEST_ASSERT(proven_h3_stream_reset(c->h, sid(i), PROVEN_H3_REQUEST_CANCELLED) == PROVEN_OK, "given up", "");
            c->given_up++;
        }
        const bool all = cl_all(c, 3);
        if (!all) printf("    k %d: ended %d, closed %d, bad %d; %zu %zu %zu\n", k, c->ended, c->closed, c->bad, (size_t)c->got[3], (size_t)c->got[4], (size_t)c->got[5]);
        PROVEN_TEST_ASSERT(all, "the others end", "Inspect d->ready in s_finish, net/src/http_event_h3.c.");
        for (int i = 0; i < 5000 && atomic_load(&g_done) < 6; i++) cl_pump(c, 1);
        PROVEN_TEST_ASSERT(atomic_load(&g_done) == 6 && atomic_load(&g_done_ok) >= 3 && atomic_load(&g_bad) == 0, "every handler is told of its end", "");
        cl_close(c);
    }

    /* A stream whose own window is shut is ahead of nobody. */
    cl_open(c, port, 20000); cl_first(c); batch(3, false);
    snprintf(p, sizeof p, "/%c100000", how);
    cl_ask(c, p, "u=0"); proven_h3_stream_pause(c->h, sid(0), true);
    cl_ask(c, p, "u=4"); cl_ask(c, p, "u=5");
    PROVEN_TEST_ASSERT(cl_all(c, 2) && c->got[0] == 0, "an urgent response whose window is shut holds up nobody", "");
    proven_h3_stream_pause(c->h, sid(0), false);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && settled(3), "and goes on when it opens", "");
    cl_close(c);
    free(c);
}

static void change_cases(proven_u16 port) {
    cl_t *c = malloc(sizeof *c);
    PROVEN_TEST_SECTION("changed on the way", "PRIORITY_UPDATE before a stream is opened and after, and the handler's own choice.", "Inspect prio_frame and prio_keep in net/src/h3_conn.c, s_priority and s_take_priority in net/src/http_event_h3.c.");

    cl_plugged(c, port, 3, false);
    cl_update(c, sid(2), "u=5"); cl_update(c, sid(2), "u=1"); cl_update(c, sid(2), "?");
    for (int i = 0; i < 4; i++) cl_pump(c, 5);              /* there before the request is */
    cl_ask(c, "/r100000", NULL); cl_ask(c, "/r100000", NULL); cl_ask(c, "/r100000", "u=6, i");
    cl_unplug(c);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && order_is(c, (int[]){ 2, 0, 1 }, 3), "one that came before the request counts, over the request's own field", "");
    PROVEN_TEST_ASSERT(settled(3) && g_seen[2].urgency == 1 && !g_seen[2].incremental, "and is what the handler reads: the last that parses", "");
    cl_close(c);

    /* An open stream's: before it is answered, and when all of them are in the engine. */
    cl_plugged(c, port, 3, false);
    cl_ask(c, "/r100000", NULL); cl_ask(c, "/r100000", NULL);
    for (int i = 0; i < 4; i++) cl_pump(c, 5);
    cl_update(c, sid(1), "u=0"); cl_update(c, sid(1), "u=1, i");
    for (int i = 0; i < 4; i++) cl_pump(c, 5);
    cl_ask(c, "/r100000", "u=2");
    cl_unplug(c);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && order_is(c, (int[]){ 1, 2, 0 }, 3) && settled(3) && g_seen[1].urgency == 1 && g_seen[1].incremental, "one for an open stream counts", "");
    cl_close(c);

    cl_plugged(c, port, 3, false);
    for (int i = 0; i < 3; i++) cl_ask(c, "/r100000", NULL);
    for (int i = 0; i < 1000 && atomic_load(&g_answered) < 3; i++) cl_pump(c, 5);
    cl_update(c, sid(0), "u=6");
    for (int i = 0; i < 4; i++) cl_pump(c, 5);
    cl_unplug(c);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && order_is(c, (int[]){ 1, 2, 0 }, 3) && settled(3), "so does one for a response already given", "");
    cl_close(c);

    cl_plugged(c, port, 3, false);
    g_override_at = 1; g_override = (proven_http_priority_t){ .urgency = 0 };
    cl_ask(c, "/r100000", "u=1"); cl_ask(c, "/r100000", "u=6");
    for (int i = 0; i < 4; i++) cl_pump(c, 5);
    cl_update(c, sid(1), "u=5");
    for (int i = 0; i < 4; i++) cl_pump(c, 5);
    cl_ask(c, "/r100000", "u=1");
    cl_unplug(c);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && order_is(c, (int[]){ 1, 0, 2 }, 3) && settled(3) && g_seen[1].urgency == 0, "the handler's choice holds, over the field and over a frame that comes after", "");
    g_override_at = -1;
    cl_close(c);
    free(c);
}

// -----------------------------------------------------------------------------
// The frame's rules
// -----------------------------------------------------------------------------

/* How the connection ends when these bytes come on the control stream (or as a request
 * stream's): the code, or 0 when a request after them is answered. */
static proven_u64 says(proven_u16 port, const proven_byte_t *p, proven_size_t n, bool on_request) {
    cl_t *c = malloc(sizeof *c);
    proven_u64 code = 0;
    cl_open(c, port, 0);
    if (on_request) {
        proven_u64 id = 0;
        proven_size_t taken = 0;
        PROVEN_TEST_ASSERT(proven_quic_stream_open(c->q, true, &id) == PROVEN_OK && proven_quic_stream_write(c->q, id, (proven_mem_view_t){ p, n }, false, &taken) == PROVEN_OK, "a stream of raw bytes", "");
        for (int i = 0; i < 60 && !c->closed; i++) cl_pump(c, 5);
    } else {
        cl_control(c, p, n);
        for (int i = 0; i < 4 && !c->closed; i++) cl_pump(c, 5);       /* read before the request comes */
        if (!c->closed) cl_first(c);
        if (!c->closed && !c->end[MAX_STREAMS]) code = 1;
    }
    if (c->closed) code = c->code;
    cl_close(c);
    free(c);
    return code;
}

static void frame_cases(proven_u16 port, bool on) {
    static proven_byte_t f[1000];
    static char pad[300];
    memset(pad, ' ', sizeof pad); memcpy(pad, "u=1", 3);
    const struct { const char *what; proven_u64 type, id; const char *text; proven_size_t n; proven_u64 code; bool on_request; } t[] = {
        { "one for the next stream is taken", PROVEN_H3_FRAME_PRIORITY_UPDATE, 0, "u=1", 3, 0, false },
        { "one whose value does not parse, or is empty, is no error", PROVEN_H3_FRAME_PRIORITY_UPDATE, 0, "u=,", 3, 0, false },
        { "an empty value", PROVEN_H3_FRAME_PRIORITY_UPDATE, 0, "", 0, 0, false },
        { "a value of 256 bytes", PROVEN_H3_FRAME_PRIORITY_UPDATE, 0, pad, 256, 0, false },
        { "a longer one is passed over", PROVEN_H3_FRAME_PRIORITY_UPDATE, 0, pad, 300, 0, false },
        { "the last stream that may be opened", PROVEN_H3_FRAME_PRIORITY_UPDATE, 4 * 99, "u=1", 3, 0, false },
        { "one past the streams granted is H3_ID_ERROR", PROVEN_H3_FRAME_PRIORITY_UPDATE, 4 * 100, "u=1", 3, PROVEN_H3_ID_ERROR, false },
        { "one that names the server's stream is", PROVEN_H3_FRAME_PRIORITY_UPDATE, 1, "u=1", 3, PROVEN_H3_ID_ERROR, false },
        { "one that names a one-way stream is", PROVEN_H3_FRAME_PRIORITY_UPDATE, 2, "u=1", 3, PROVEN_H3_ID_ERROR, false },
        { "one for a push, never promised, is", PROVEN_H3_FRAME_PRIORITY_UPDATE_PUSH, 0, "u=1", 3, PROVEN_H3_ID_ERROR, false },
        { "on a request stream it is H3_FRAME_UNEXPECTED", PROVEN_H3_FRAME_PRIORITY_UPDATE, 0, "u=1", 3, PROVEN_H3_FRAME_UNEXPECTED, true },
        { "and so is one for a push", PROVEN_H3_FRAME_PRIORITY_UPDATE_PUSH, 0, "u=1", 3, PROVEN_H3_FRAME_UNEXPECTED, true },
    };
    for (proven_size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        const proven_u64 code = says(port, f, put_update(f, t[i].type, t[i].id, t[i].text, t[i].n), t[i].on_request);
        if (code != (on ? t[i].code : 0)) printf("    %s: 0x%llx\n", t[i].what, (unsigned long long)code);
        PROVEN_TEST_ASSERT(code == (on ? t[i].code : 0), on ? t[i].what : "with no_priorities the frame is passed over, whatever it says", "");
    }
    if (!on) return;
    proven_size_t n = proven_quic_varint_put(PROVEN_H3_FRAME_PRIORITY_UPDATE, f);
    f[n++] = 0;
    PROVEN_TEST_ASSERT(says(port, f, n, false) == PROVEN_H3_FRAME_ERROR, "a frame of no bytes is H3_FRAME_ERROR", "");
    f[n - 1] = 1; f[n++] = 0x40;
    PROVEN_TEST_ASSERT(says(port, f, n, false) == PROVEN_H3_FRAME_ERROR, "so is one that ends inside the stream's ID", "");
}

/* More values than are kept at once, for streams that come and go; one too long to be read. */
static void many_frames_case(proven_u16 port) {
    cl_t *c = malloc(sizeof *c);
    cl_open(c, port, 0); cl_first(c);
    static char pad[300];
    memset(pad, ' ', sizeof pad); memcpy(pad, "u=1", 3); pad[299] = 0;
    cl_t *o = malloc(sizeof *o);
    cl_open(o, port, 0); cl_first(o); batch(1, false);
    proven_byte_t f[400];
    cl_control(o, f, put_update(f, PROVEN_H3_FRAME_PRIORITY_UPDATE, sid(0), pad, 299));
    for (int i = 0; i < 4; i++) cl_pump(o, 5);
    cl_ask(o, "/r100", "u=4");
    PROVEN_TEST_ASSERT(cl_all(o, 1) && settled(1) && g_seen[0].urgency == 4, "a value of 299 bytes is not read", "");
    cl_close(o);
    free(o);
    for (int round = 0; round < 6; round++) {
        for (int i = 0; i < 90; i++) cl_update(c, sid(round * 10 + i), i % 2 ? "u=1" : "u=6");
        cl_pump(c, 2); cl_pump(c, 2);
        batch(10, false);
        for (int i = 0; i < 10; i++) cl_ask(c, "/r100", NULL);
        PROVEN_TEST_ASSERT(cl_all(c, (round + 1) * 10) && settled(10), "ten more", "");
        for (int i = 0; i < 10; i++) PROVEN_TEST_ASSERT(g_seen[i].urgency == (i % 2 ? 1 : 6), "each with the value that came before it", "");
    }
    cl_close(c);
    cl_open(c, port, 0); cl_first(c);
    for (int i = 89; i >= 0; i--) cl_update(c, sid(i), "u=6");
    for (int i = 0; i < 4; i++) cl_pump(c, 5);
    batch(40, false);
    for (int i = 0; i < 40; i++) cl_ask(c, "/r100", NULL);
    PROVEN_TEST_ASSERT(cl_all(c, 40) && settled(40), "forty of ninety named", "");
    for (int i = 0; i < 40; i++) PROVEN_TEST_ASSERT(g_seen[i].urgency == 6, "ninety values are kept at once", "");
    cl_close(c);
    cl_open(c, port, 0); cl_first(c);
    for (int round = 0; round < 40; round++) {          /* 280 streams on one connection: what one took from the table is free for another */
        for (int i = 0; i < 7; i++) cl_update(c, sid(i), "u=2");
        for (int i = 0; i < 7; i++) cl_update(c, sid(i) + 28u * (proven_u64)round, "u=6");
        cl_pump(c, 2); cl_pump(c, 2);
        batch(7, false);
        for (int i = 0; i < 7; i++) (void)cl_begin(c, "/r100", NULL);
        for (int i = 0; i < 1000 && atomic_load(&g_done) < 7; i++) cl_pump(c, 2);
        for (int i = 0; i < 4; i++) cl_pump(c, 1);
        PROVEN_TEST_ASSERT(settled(7) && !c->closed, "seven more", "");
        for (int i = 0; i < 7; i++) PROVEN_TEST_ASSERT(g_seen[i].urgency == 6, "with their values, however many came before", "");
    }
    cl_close(c);
    free(c);
}

// -----------------------------------------------------------------------------
// Nobody is forgotten
// -----------------------------------------------------------------------------

static proven_u64 g_rand = 1;
static proven_u32 rnd(proven_u32 n) { g_rand ^= g_rand << 13; g_rand ^= g_rand >> 7; g_rand ^= g_rand << 17; return (proven_u32)(g_rand >> 20) % n; }

static void random_cases(proven_u16 port, int rounds) {
    cl_t *c = malloc(sizeof *c);
    int hung = 0;
    unsigned long refused = 0;
    for (int round = 0; round < rounds && !hung; round++) {
        g_rand = 0x9e3779b97f4a7c15u * (proven_u64)(round + 1);
        static const proven_u32 windows[] = { 3000, 16384, 65535, 0 };
        cl_open(c, port, windows[rnd(4)]);
        const int n = 2 + (int)rnd(30);
        cl_first(c);
        batch(1 + (int)rnd((proven_u32)n), rnd(2) != 0);
        while (n % g_batch != 0) g_batch--;
        for (int i = 0; i < n; i++) {
            char path[16], prio[16];
            snprintf(path, sizeof path, "/%c%u", "rwz"[rnd(3)], rnd(3) == 0 ? rnd(600000) : rnd(20000));
            snprintf(prio, sizeof prio, "u=%u%s", rnd(8), rnd(2) ? ", i" : "");
            if (rnd(4) == 0) cl_update(c, sid(i + (int)rnd(3)), "u=2");
            cl_ask(c, path, rnd(4) ? prio : NULL);
            if (rnd(6) == 0) cl_pump(c, 1);
            if (rnd(4) == 0) cl_update(c, sid((int)rnd((proven_u32)i + 1)), "u=5, i");
        }
        if (!cl_all(c, n) || !settled(n)) { printf("    round %d: %d of %d ended, closed %d (0x%llx), bad %d\n", round, c->ended, n, c->closed, (unsigned long long)c->code, c->bad); hung++; }
        refused += (unsigned long)atomic_load(&g_refused);
        cl_close(c);
    }
    free(c);
    printf("    %d rounds, %lu writes refused\n", rounds, refused);
    PROVEN_TEST_ASSERT(hung == 0, "every response of every round ends, whole", "Inspect d_round: a stream unblocked that it does not come to is a handler never told.");
}

int main(void) {
    PROVEN_TEST_SUITE("HTTP priorities (RFC 9218) in the event-driven server, over HTTP/3",
        "The Priority field and PRIORITY_UPDATE on the control stream, and the order responses leave in on one QUIC connection: by urgency, one after another or by turns, changed on the way, by the client and by the handler, and into send buffers that are full.",
        "Inspect stream_ahead and put_streams_ranked in net/src/quic_conn.c for the order, prio_frame in net/src/h3_conn.c for the frame, d_round and s_ahead in net/src/http_event_h3.c for the room in the send buffers.");
    g_heap = proven_heap_allocator();
    g_body = malloc(MAX_BODY);
    PROVEN_TEST_ASSERT(g_body && tp_build() && proven_job_system_init(g_heap, 1, 4, &g_threads) == PROVEN_OK, "keys, and a thread for the loop", "");
    for (proven_size_t i = 0; i < MAX_BODY; i++) g_body[i] = pat(i);
    proven_cert_store_t *anchors = NULL;
    static const proven_u8str_view_t both[] = { { (const proven_byte_t *)"http/1.1", 8 }, { (const proven_byte_t *)"h3", 2 } };
    PROVEN_TEST_ASSERT(proven_cert_store_create(g_heap, &anchors) == PROVEN_OK && proven_cert_store_add_pem(anchors, (proven_mem_view_t){ (const proven_byte_t *)TP_CA, strlen(TP_CA) }, NULL) == PROVEN_OK, "anchors", "");
    const proven_tls_options_t so = { .alloc = g_heap, .certificate_pem = { (const proven_byte_t *)TP_SERVER_P256, strlen(TP_SERVER_P256) },
                                      .private_key_pem = { (const proven_byte_t *)TP_SERVER_P256_KEY, strlen(TP_SERVER_P256_KEY) }, .alpn = both, .alpn_count = 2 };
    const proven_tls_options_t co = { .alloc = g_heap, .anchors = anchors, .alpn = both + 1, .alpn_count = 1 };
    PROVEN_TEST_ASSERT(proven_tls_config_create(&so, &g_server_tls) == PROVEN_OK && proven_tls_config_create(&co, &g_client_tls) == PROVEN_OK, "TLS configurations", "");

    proven_u16 port = server_start((proven_http_event_server_config_t){ 0 });
    PROVEN_TEST_SECTION("the frame", "RFC 9218 section 7.2's rules for PRIORITY_UPDATE, each broken and just kept.", "Inspect ctl_step, prio_frame and req_frame_start in net/src/h3_conn.c.");
    frame_cases(port, true);
    many_frames_case(port);
    PROVEN_TEST_SECTION("the order", "Each rule of RFC 9218 section 10, for a response given whole and written until refused.", "Inspect stream_ahead in net/src/quic_conn.c.");
    order_cases(port, 'r'); order_cases(port, 'w');
    change_cases(port);
    PROVEN_TEST_SECTION("many at once", "Random sizes, priorities, windows and ways to answer, with changes on the way.", "");
    random_cases(port, (int)(60u / PROVEN_TEST_BULK_SCALE));
    server_stop();

    PROVEN_TEST_SECTION("no_priorities", "The order of before: everyone an equal turn, whatever is asked.", "");
    port = server_start((proven_http_event_server_config_t){ .no_priorities = true });
    frame_cases(port, false);
    cl_t *c = malloc(sizeof *c);
    cl_plugged(c, port, 3, false);
    g_override_at = 0; g_override = (proven_http_priority_t){ .urgency = 0 };
    cl_ask(c, "/r100000", "u=6"); cl_ask(c, "/r100000", "u=0"); cl_ask(c, "/r100000", NULL);
    cl_unplug(c);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && settled(3), "three responses", "");
    PROVEN_TEST_ASSERT(c->at_end[c->order[0]][c->order[1]] + 16384 >= 100000 && c->at_end[c->order[0]][c->order[2]] + 16384 >= 100000, "share the line", "");
    PROVEN_TEST_ASSERT(g_seen[0].urgency == 3 && g_seen[0].incremental && g_seen[1].urgency == 3, "and that is what the handler reads, whoever asked for what", "");
    g_override_at = -1;
    cl_close(c);
    free(c);
    random_cases(port, (int)(20u / PROVEN_TEST_BULK_SCALE));
    server_stop();

    proven_tls_config_destroy(g_server_tls); proven_tls_config_destroy(g_client_tls);
    proven_cert_store_destroy(anchors);
    proven_job_system_close(g_threads); proven_job_system_destroy(g_threads);
    free(g_body);
    PROVEN_TEST_PASS("HTTP priorities in the event-driven server, over HTTP/3");
    return 0;
}

#else

int main(void) {
    PROVEN_TEST_SUITE("HTTP priorities (RFC 9218) in the event-driven server, over HTTP/3", "Built with PROVEN_NO_HTTP3: nothing to test.", "");
    PROVEN_TEST_PASS("skipped: PROVEN_NO_HTTP3");
    return 0;
}

#endif
