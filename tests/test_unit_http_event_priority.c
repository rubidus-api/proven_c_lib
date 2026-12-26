/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "../net/src/proven_internal_h2.h"
#include "../net/src/proven_internal_http_priority.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * HTTP priorities (RFC 9218) in the event-driven server.
 *
 * The server's handler holds its requests until a whole batch has come and then answers all of
 * them inside one callback. A socket would still take the first answer whole before the second
 * was given; so a response of exactly the connection's window goes first, the plug, whose bytes
 * the client does not give back until the batch has been answered. Then everything waits, and
 * what follows is the scheduler's order alone. The client is this library's HTTP/2 engine; it
 * writes down how many bytes of every other stream it had when each one ended.
 */

static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
#define H(n, v) { .name = { (const proven_byte_t *)(n), sizeof(n) - 1 }, .value = { (const proven_byte_t *)(v), strlen(v) } }

#define TURN ((proven_size_t)65536)            /* H2_TURN_BYTES, and the default max_buffered_output */
#define PLUG ((proven_size_t)4 << 20)          /* the client's window, and the plug's size */
#define MAX_STREAMS 64
#define MAX_BODY PLUG

static proven_allocator_t g_heap;
static proven_loop_t *g_loop;
static proven_http_event_server_t *g_server;
static proven_job_sys_t *g_threads;
static proven_job_group_t g_running;
static proven_byte_t *g_body;                  /* what every response is a beginning of */

static proven_byte_t pat(proven_size_t i) { return (proven_byte_t)('a' + (i * 7 + i / 251) % 26); }

// -----------------------------------------------------------------------------
// The application. A path is a letter and a size: r respond, b respond_borrowed, w write until
// refused, z the same compressed. Set only while no request is under way.
// -----------------------------------------------------------------------------

typedef struct { proven_http_stream_t *stream; proven_size_t sent, total; char how; } app_t;

static int g_batch, g_held;                    /* answer when this many have come */
static bool g_backwards;                       /* the last to come is answered first */
static app_t *g_app[MAX_STREAMS];
static int g_override_at = -1;                 /* this one of the batch is given g_override by the handler */
static proven_http_priority_t g_override;
static proven_http_priority_t g_seen[MAX_STREAMS];
static int g_late_at = -1;                     /* this one is answered when the first of the others is done, from its on_done */
static app_t *g_late;
static atomic_int g_done, g_done_ok, g_bad, g_refused, g_told, g_answered;
static int g_in_call;

static void app_write(app_t *a) {
    while (a->sent < a->total) {
        const proven_size_t n = a->total - a->sent < 8192 ? a->total - a->sent : 8192;
        g_in_call++;
        proven_result_size_t w = proven_http_stream_write(a->stream, (proven_mem_view_t){ g_body + a->sent, n });
        g_in_call--;
        if (w.err != PROVEN_OK) return;
        a->sent += w.value;
        if (w.value < n) { atomic_fetch_add(&g_refused, 1); return; }
    }
    if (a->how != 'p') (void)proven_http_stream_end(a->stream);
}

static void app_answer(app_t *a) {
    const proven_mem_view_t body = { g_body, a->total };
    if (a->how == 'r') { (void)proven_http_stream_respond(a->stream, 200, NULL, 0, body); return; }
    if (a->how == 'b') { (void)proven_http_stream_respond_borrowed(a->stream, 200, NULL, 0, body); return; }
    if (a->how == 'z') proven_http_stream_compress(a->stream);
    if (proven_http_stream_begin(a->stream, 200, NULL, 0, PROVEN_HTTP_EVENT_LENGTH_UNKNOWN) == PROVEN_OK) app_write(a);
}

/* A WebSocket that sends without end. */
static atomic_int g_ws_sent;
static void ws_more(void *ctx, proven_ws_stream_t *ws) {
    (void)ctx;
    for (int i = 0; i < 1000 && proven_ws_stream_send(ws, false, (proven_mem_view_t){ g_body, 4000 }) == PROVEN_OK; i++) atomic_fetch_add(&g_ws_sent, 1);
}
static void ws_got(void *ctx, proven_ws_stream_t *ws, bool text, proven_mem_view_t piece, bool first, bool last) { (void)text; (void)piece; (void)first; if (last) ws_more(ctx, ws); }

static void on_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *req) {
    (void)ctx;
    if (req->target.size > 1 && req->target.ptr[1] == '!') {
        proven_ws_event_config_t wc = { .on = { .on_message = ws_got, .on_writable = ws_more }, .max_buffered_output = 65536 };
        proven_ws_stream_t *ws = NULL;
        if (proven_ws_event_accept(s, req, &wc, &ws) != PROVEN_OK) atomic_fetch_add(&g_bad, 1);
        return;
    }
    if (req->target.size > 1 && req->target.ptr[1] == 'p') {
        app_t *plug = calloc(1, sizeof *plug);         /* never ended: a stream that is over gives its window back */
        if (!plug) { atomic_fetch_add(&g_bad, 1); return; }
        *plug = (app_t){ .stream = s, .how = 'p', .total = PLUG };
        proven_http_stream_set_user(s, plug);
        if (proven_http_stream_begin(s, 200, NULL, 0, PROVEN_HTTP_EVENT_LENGTH_UNKNOWN) == PROVEN_OK) app_write(plug);
        return;
    }
    app_t *a = calloc(1, sizeof *a);
    char num[16] = { 0 };
    if (!a || req->target.size < 3 || req->target.size > 15) { atomic_fetch_add(&g_bad, 1); free(a); return; }
    memcpy(num, req->target.ptr + 2, req->target.size - 2);
    *a = (app_t){ .stream = s, .how = (char)req->target.ptr[1], .total = (proven_size_t)strtoul(num, NULL, 10) };
    proven_http_stream_set_user(s, a);
    if (g_override_at == g_held && proven_http_stream_set_priority(s, g_override) != PROVEN_OK) atomic_fetch_add(&g_bad, 1);
    g_app[g_held++] = a;
    if (g_held < g_batch) return;
    const int n = g_held;
    g_held = 0;
    for (int i = 0; i < n; i++) g_seen[i] = proven_http_stream_priority(g_app[i]->stream);
    app_t *all[MAX_STREAMS];
    memcpy(all, g_app, sizeof all);
    g_late = g_late_at >= 0 ? all[g_late_at] : NULL;
    for (int i = 0; i < n; i++) { app_t *a_i = all[g_backwards ? n - 1 - i : i]; if (a_i != g_late) app_answer(a_i); }
    atomic_fetch_add(&g_answered, n);
}
static void on_writable(void *ctx, proven_http_stream_t *s) {
    (void)ctx;
    if (g_in_call) atomic_fetch_add(&g_bad, 1);        /* never from inside a call of the handler's */
    atomic_fetch_add(&g_told, 1);
    app_write(proven_http_stream_user(s));
}
static void on_done(void *ctx, proven_http_stream_t *s, proven_err_t why) {
    (void)ctx;
    app_t *a = proven_http_stream_user(s);
    const bool counts = a && a->how != 'p';            /* not the plug, nor a WebSocket's exchange */
    free(a);
    if (!counts) return;
    if (g_late) { app_t *late = g_late; g_late = NULL; app_answer(late); }
    if (why == PROVEN_OK) atomic_fetch_add(&g_done_ok, 1);
    atomic_fetch_add(&g_done, 1);
}

static void run_loop(void *arg) { (void)arg; (void)proven_loop_run(g_loop); }
static atomic_int g_ran;
static void do_destroy(void *ctx) { (void)ctx; proven_http_event_server_destroy(g_server); g_server = NULL; atomic_fetch_add(&g_ran, 1); }

static proven_u16 server_start(proven_http_event_server_config_t cfg) {
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &g_loop) == PROVEN_OK, "a loop", "");
    cfg.on = (proven_http_event_callbacks_t){ .on_request = on_request, .on_writable = on_writable, .on_done = on_done };
    cfg.http2 = cfg.http2_websocket = true;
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
// The client
// -----------------------------------------------------------------------------

typedef struct {
    proven_net_conn_t sock;
    proven_transport_t t;
    proven_h2_conn_t *e;
    proven_byte_t *q; proven_size_t q_len;     /* what one send will carry: a batch of requests is one write */
    int n, ended;
    bool closed, broken, bad;
    proven_u32 keep_shut;                      /* a stream whose bytes are not given back */
    bool plugged;
    proven_size_t plug;                        /* what has come of stream 1 */
    proven_size_t got[MAX_STREAMS + 1];
    proven_size_t at_end[MAX_STREAMS + 1][MAX_STREAMS + 1];       /* what each other stream had when this one ended */
    bool end[MAX_STREAMS + 1], packed[MAX_STREAMS + 1];
    int order[MAX_STREAMS + 1];
} cl_t;

/* The plug, or the WebSocket, is stream 1; request 0 is stream 3. */
static int nth(proven_u32 id) { return id < 3 ? MAX_STREAMS : (int)((id - 3) / 2); }
static proven_u32 sid(int k) { return 2 * (proven_u32)k + 3; }

static void cl_take(cl_t *c) {
    for (proven_mem_view_t out = proven_h2_conn_pending_output(c->e); out.size > 0; out = proven_h2_conn_pending_output(c->e)) {
        if (c->q_len + out.size > (1u << 20)) { c->broken = true; return; }
        memcpy(c->q + c->q_len, out.ptr, out.size);
        c->q_len += out.size;
        proven_h2_conn_output_sent(c->e, out.size);
    }
}
static void cl_flush(cl_t *c) {
    cl_take(c);
    if (c->q_len > 0 && proven_transport_write_all(c->t, (proven_mem_view_t){ c->q, c->q_len }, proven_net_deadline_in(5000)).err != PROVEN_OK) c->broken = true;
    c->q_len = 0;
}

/* Read once, for at most `ms`. */
static void cl_pump(cl_t *c, proven_u32 ms) {
    static proven_byte_t in[65536];
    cl_flush(c);
    proven_result_size_t r = proven_transport_read(c->t, (proven_mem_mut_t){ in, sizeof in }, proven_net_deadline_in(ms));
    if (r.err != PROVEN_OK && r.err != PROVEN_ERR_TIMEOUT) c->broken = true;
    const proven_size_t n = r.err == PROVEN_OK ? r.value : 0;
    for (proven_size_t pos = 0; !c->closed;) {
        proven_size_t used = 0;
        proven_h2_event_t ev;
        if (proven_h2_conn_feed(c->e, (proven_mem_view_t){ n - pos ? in + pos : NULL, n - pos }, &used, &ev) != PROVEN_OK) { c->closed = true; break; }
        pos += used;
        if (ev.stream_id == 1) {
            c->plug += ev.data.size;
            if (!c->plugged) proven_h2_conn_consumed(c->e, 1, ev.data.size);
            continue;
        }
        const int k = ev.stream_id && nth(ev.stream_id) < MAX_STREAMS ? nth(ev.stream_id) : MAX_STREAMS;
        if (ev.kind == PROVEN_H2_EVENT_HEADERS) {
            for (proven_size_t i = 0; i < ev.field_count; i++) if (proven_u8str_view_eq_ascii_ci(ev.fields[i].name, sv("content-encoding"))) c->packed[k] = true;
        }
        if (ev.kind == PROVEN_H2_EVENT_DATA) {
            if (!c->packed[k] && k < c->n && (c->got[k] + ev.data.size > MAX_BODY || memcmp(ev.data.ptr ? ev.data.ptr : g_body, g_body + c->got[k], ev.data.size) != 0)) c->bad = true;
            c->got[k] += ev.data.size;
            if (ev.stream_id != c->keep_shut) proven_h2_conn_consumed(c->e, ev.stream_id, ev.data.size);
        }
        if (ev.kind == PROVEN_H2_EVENT_STREAM_RESET && !ev.end_stream) c->bad = true;
        if (ev.kind == PROVEN_H2_EVENT_CLOSED) c->closed = true;
        if (ev.end_stream && (ev.kind == PROVEN_H2_EVENT_DATA || ev.kind == PROVEN_H2_EVENT_HEADERS || ev.kind == PROVEN_H2_EVENT_TRAILERS) && !c->end[k]) {
            c->end[k] = true;
            c->order[c->ended++] = k;
            memcpy(c->at_end[k], c->got, sizeof c->got);
        }
        if (ev.kind == PROVEN_H2_EVENT_NONE && pos == n) break;
    }
}

static void cl_open(cl_t *c, proven_u16 port, proven_u32 window) {
    memset(c, 0, sizeof *c);
    c->q = malloc(1u << 20);
    PROVEN_TEST_ASSERT(c->q && proven_net_connect(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, port), proven_net_deadline_in(5000), &c->sock) == PROVEN_OK, "a connection", "");
    c->t = proven_net_conn_transport(&c->sock);
    proven_h2_config_t cfg = { .alloc = g_heap, .initial_window = window ? window : (proven_u32)PLUG };
    PROVEN_TEST_ASSERT(proven_h2_conn_create(&cfg, &c->e) == PROVEN_OK, "the client's engine", "");
    for (int i = 0; i < 3; i++) cl_pump(c, i ? 3 : 1000);      /* the settings of both */
}
static void cl_close(cl_t *c) { proven_h2_conn_destroy(c->e); (void)proven_transport_close(c->t); free(c->q); }

static proven_u32 cl_begin(cl_t *c, const char *path, const char *prio) {
    proven_http_header_t h[] = { H(":method", "GET"), H(":scheme", "http"), H(":authority", "a"), H(":path", path), H("accept-encoding", "gzip"), H("priority", prio ? prio : "") };
    proven_u32 id = 0;
    PROVEN_TEST_ASSERT(proven_h2_conn_submit_request(c->e, h, prio ? 6 : 5, true, &id) == PROVEN_OK, "a request", path);
    cl_take(c);
    return id;
}
static void cl_ask(cl_t *c, const char *path, const char *prio) { PROVEN_TEST_ASSERT(cl_begin(c, path, prio) == sid(c->n), "the stream it should be", ""); c->n++; }

static void batch(int n, bool backwards) { g_batch = n; g_backwards = backwards; g_held = 0; atomic_store(&g_done, 0); atomic_store(&g_done_ok, 0); atomic_store(&g_refused, 0); atomic_store(&g_told, 0); atomic_store(&g_answered, 0); }

/* Stream 1 used up, where nothing is to be plugged. */
static void cl_first(cl_t *c) {
    batch(1, false);
    (void)cl_begin(c, "/r1", NULL);
    for (int i = 0; i < 400 && atomic_load(&g_done) < 1; i++) cl_pump(c, 10);
}

/* A connection whose window the plug has filled, for a batch of `n`. */
static void cl_plugged(cl_t *c, proven_u16 port, int n, bool backwards) {
    cl_open(c, port, 0);
    batch(n, backwards);
    c->plugged = true;
    (void)cl_begin(c, "/p", NULL);
    for (int i = 0; i < 1000 && c->plug < PLUG; i++) cl_pump(c, 10);
    PROVEN_TEST_ASSERT(c->plug == PLUG, "the plug fills the window", "");
}
/* The batch has been asked for: when it has been answered, the window opens - by `n` bytes of it. */
static void cl_unplug(cl_t *c, proven_size_t n) {
    for (int i = 0; i < 1000 && atomic_load(&g_answered) < g_batch; i++) cl_pump(c, 5);
    bool none = true;
    for (int i = 0; i < c->n; i++) none = none && c->got[i] == 0;
    if (!none || atomic_load(&g_answered) != g_batch) for (int i = 0; i < c->n; i++) printf("    request %d has %zu; %d answered\n", i, (size_t)c->got[i], atomic_load(&g_answered));
    PROVEN_TEST_ASSERT(atomic_load(&g_answered) == g_batch && none, "all are answered, and nothing of any has been sent", "");
    proven_h2_conn_consumed(c->e, 1, n);
}

static proven_size_t put_update(proven_byte_t *p, proven_u32 on, proven_u32 id, const char *text, proven_size_t n) {
    p[0] = 0; p[1] = (proven_byte_t)((n + 4) >> 8); p[2] = (proven_byte_t)(n + 4); p[3] = PROVEN_H2_PRIORITY_UPDATE; p[4] = 0;
    proven_store_u32_be(p + 5, on);
    proven_store_u32_be(p + 9, id);
    memcpy(p + 13, text, n);
    return 13 + n;
}
static void cl_update(cl_t *c, proven_u32 id, const char *text) { cl_take(c); c->q_len += put_update(c->q + c->q_len, 0, id, text, strlen(text)); }

/* Until `n` have ended. */
static bool cl_all(cl_t *c, int n) {
    for (int idle = 0; c->ended < n && !c->closed && !c->broken && idle < 400;) {
        proven_size_t before = 0, after = 0;
        for (int i = 0; i < MAX_STREAMS; i++) before += c->got[i];
        cl_pump(c, 25);
        for (int i = 0; i < MAX_STREAMS; i++) after += c->got[i];
        idle = before == after ? idle + 1 : 0;
    }
    return c->ended == n && !c->bad && !c->broken;
}

static bool settled(int n) { for (int i = 0; i < 5000 && atomic_load(&g_done) < n; i++) proven_time_sleep(1); return atomic_load(&g_done) == n && atomic_load(&g_done_ok) == n && atomic_load(&g_bad) == 0; }

static bool order_is(const cl_t *c, const int *want, int n) {
    bool same = true;
    for (int i = 0; i < n; i++) same = same && c->order[i] == want[i];
    if (!same) { for (int i = 0; i < n; i++) printf("    ended %d: request %d\n", i, c->order[i]); }
    return same;
}

// -----------------------------------------------------------------------------
// The value
// -----------------------------------------------------------------------------

static void value_cases(void) {
    PROVEN_TEST_SECTION("the value", "A Structured Fields dictionary: u and i are read, whatever else is in it is passed over, and one that does not parse says nothing.", "Inspect net/src/http_priority.c.");
    static const struct { const char *text; int want; } t[] = {      /* the urgency, and 8 for incremental; -1: does not parse */
        { "", 3 }, { "u=0", 0 }, { "u=7", 7 }, { "i", 3 + 8 }, { "u=1, i", 1 + 8 }, { "u=1,i", 1 + 8 }, { "i,u=5", 5 + 8 }, { "  u=2  ", 2 }, { "u=2 \t,\t i", 2 + 8 },
        { "i=?1", 3 + 8 }, { "i=?0", 3 }, { "i, i=?0", 3 }, { "u=1, u=2", 2 },
        { "u=8", 3 }, { "u=-1", 3 }, { "u=1, u=9", 3 }, { "u=2.0", 3 }, { "u=\"1\"", 3 }, { "u=x", 3 }, { "u", 3 }, { "u=?1", 3 }, { "i=1", 3 }, { "i=yes", 3 }, { "u=(1 2)", 3 }, { "u=999999999999999", 3 },
        { "u=1;a=2;b, i;c", 1 + 8 }, { "x=1, u=4", 4 }, { "x=\"a,\\\"u=0\\\\\", u=4", 4 }, { "x=:aGk=:, u=4", 4 }, { "x=(a \"b\" 1.5;q);z, u=4, *k=tok/en:1", 4 }, { "x=(), i", 3 + 8 }, { "uu=1, ii", 3 }, { "a_b-c.d*9=1, u=6", 6 },
        { "u=", -1 }, { "u=1,", -1 }, { "u=1, ", -1 }, { ",u=1", -1 }, { "u=1 i", -1 }, { "U=1", -1 }, { "=1", -1 }, { "u=1;", -1 }, { "u = 1", -1 }, { "u=1,,i", -1 }, { "x=\"open, u=1", -1 }, { "x=\"\\n\"", -1 }, { "x=:a", -1 },
        { "x=(1 2, u=1", -1 }, { "x=(1\"a\")", -1 }, { "u=1000000000000000", -1 }, { "u=-", -1 }, { "u=1.", -1 }, { "u=1.2345", -1 }, { "i=?2", -1 }, { "i=?", -1 }, { "u=1\n", -1 }, { "\tu=1", -1 },
    };
    int wrong = 0;
    for (proven_size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        /* In memory of its own size: a byte read past the end is a sanitizer's to find. */
        const proven_size_t n = strlen(t[i].text);
        proven_byte_t *m = malloc(n ? n : 1);
        memcpy(m, t[i].text, n);
        proven_u8 prio = PROVEN_HTTP_PRIO_DEFAULT;
        const bool ok = proven_http_priority_read_((proven_mem_view_t){ .ptr = m, .size = n }, &prio);
        if ((ok ? (int)prio : -1) != t[i].want || (!ok && prio != PROVEN_HTTP_PRIO_DEFAULT)) { printf("    \"%s\": %d, not %d\n", t[i].text, ok ? (int)prio : -1, t[i].want); wrong++; }
        free(m);
    }
    PROVEN_TEST_ASSERT(wrong == 0, "every text in the table is read as RFC 9218 section 4 and RFC 8941 say", "");
    proven_http_header_t two[] = { H("x", "u=0"), H("priority", "u=1"), H("Priority", "i"), H("priority2", "u=7") }, spoilt[] = { H("priority", "u=1"), H("priority", "?") };
    PROVEN_TEST_ASSERT(proven_http_priority_of_(two, 4) == (1 | PROVEN_HTTP_PRIO_INCREMENTAL), "two fields are one list", "");
    PROVEN_TEST_ASSERT(proven_http_priority_of_(spoilt, 2) == PROVEN_HTTP_PRIO_DEFAULT && proven_http_priority_of_(NULL, 0) == PROVEN_HTTP_PRIO_DEFAULT, "a list with a part that does not parse counts as not sent", "");
}

// -----------------------------------------------------------------------------
// The frame, in the engine
// -----------------------------------------------------------------------------

/* A server's engine given the preface, a SETTINGS frame, perhaps the acknowledgement of its own,
 * and `frames`; whether it ended, with which code. A byte at a time, or whole. */
static int engine_says(proven_h2_conn_t **keep, bool acked, proven_u32 streams, const proven_byte_t *frames, proven_size_t n, bool drip) {
    proven_h2_conn_t *e = NULL;
    proven_h2_config_t cfg = { .alloc = g_heap, .server = true, .max_concurrent_streams = streams };
    if (proven_h2_conn_create(&cfg, &e) != PROVEN_OK || !proven_h2_conn_priorities_(e)) return -2;
    static proven_byte_t all[70000];
    proven_size_t len = 0;
    memcpy(all, PROVEN_H2_PREFACE, PROVEN_H2_PREFACE_SIZE); len = PROVEN_H2_PREFACE_SIZE;
    static const proven_byte_t st[18] = { 0, 0, 0, PROVEN_H2_SETTINGS, 0, 0, 0, 0, 0, 0, 0, 0, PROVEN_H2_SETTINGS, PROVEN_H2_FLAG_ACK, 0, 0, 0, 0 };
    memcpy(all + len, st, acked ? 18 : 9); len += acked ? 18 : 9;
    memcpy(all + len, frames, n); len += n;
    int code = -1;
    for (proven_size_t pos = 0; pos < len && code < 0;) {
        proven_size_t used = 0;
        proven_h2_event_t ev;
        if (proven_h2_conn_feed(e, (proven_mem_view_t){ all + pos, drip ? 1 : len - pos }, &used, &ev) != PROVEN_OK) { code = -3; break; }
        pos += used;
        if (ev.kind == PROVEN_H2_EVENT_CLOSED) code = (int)ev.code;
    }
    if (keep) *keep = e;
    else proven_h2_conn_destroy(e);
    return code;
}

static void frame_cases(void) {
    PROVEN_TEST_SECTION("the frame", "RFC 9218 section 7.1's rules for PRIORITY_UPDATE, each broken and just kept.", "Inspect h2c_prio_id and h2c_prio_text in net/src/h2_conn.c.");
    static proven_byte_t f[60000];
    for (int drip = 0; drip < 2; drip++) {
        proven_size_t n = put_update(f, 0, 1, "u=1", 3);
        PROVEN_TEST_ASSERT(engine_says(NULL, true, 0, f, n, drip) == -1, "one for a stream still idle is taken", "");
        n = put_update(f, 1, 1, "u=1", 3);
        PROVEN_TEST_ASSERT(engine_says(NULL, true, 0, f, n, drip) == PROVEN_H2_PROTOCOL_ERROR, "one that is itself on a stream ends the connection", "");
        n = put_update(f, 0, 0, "u=1", 3);
        PROVEN_TEST_ASSERT(engine_says(NULL, true, 0, f, n, drip) == PROVEN_H2_PROTOCOL_ERROR, "one that names stream 0 does", "");
        n = put_update(f, 0, 2, "u=1", 3);
        PROVEN_TEST_ASSERT(engine_says(NULL, true, 0, f, n, drip) == PROVEN_H2_PROTOCOL_ERROR, "one that names a push stream never promised does", "");
        n = put_update(f, 0, 1, "u=1", 3); f[2] = 3; n = 12;
        PROVEN_TEST_ASSERT(engine_says(NULL, true, 0, f, n, drip) == PROVEN_H2_FRAME_SIZE_ERROR, "one of three bytes is a FRAME_SIZE_ERROR", "");
        proven_h2_conn_t *e = NULL;
        proven_u8 prio = 99;
        n = put_update(f, 0, 1, "u=1", 3); n += put_update(f + n, 0, 3, "u=,", 3); n += put_update(f + n, 0, 1, "i", 1); n += put_update(f + n, 0, 0x80000005u, "", 0);
        PROVEN_TEST_ASSERT(engine_says(&e, true, 0, f, n, drip) == -1, "one that does not parse, and one with an empty value, are no error", "");
        PROVEN_TEST_ASSERT(proven_h2_conn_take_priority_(e, 1, &prio) && prio == (3 | PROVEN_HTTP_PRIO_INCREMENTAL), "the newest is kept, whole: what it leaves out is the default again", "");
        PROVEN_TEST_ASSERT(!proven_h2_conn_take_priority_(e, 1, &prio) && !proven_h2_conn_take_priority_(e, 3, &prio), "it is given once; one that did not parse is not kept", "");
        PROVEN_TEST_ASSERT(proven_h2_conn_take_priority_(e, 5, &prio) && prio == PROVEN_HTTP_PRIO_DEFAULT, "an empty value is the default; the reserved bit is not looked at", "");
        proven_h2_conn_destroy(e);
        static char pad[300];
        memset(pad, ' ', sizeof pad); memcpy(pad, "u=1", 3);
        n = put_update(f, 0, 1, pad, 256); n += put_update(f + n, 0, 3, pad, 257);
        PROVEN_TEST_ASSERT(engine_says(&e, true, 0, f, n, drip) == -1 && proven_h2_conn_take_priority_(e, 1, &prio) && prio == 1 && !proven_h2_conn_take_priority_(e, 3, &prio), "256 bytes of value are read, 257 are passed over", "");
        proven_h2_conn_destroy(e);
        n = 0;
        for (proven_u32 i = 0; i < 4; i++) n += put_update(f + n, 0, 2 * i + 1, "u=1", 3);
        n += put_update(f + n, 0, 3, "u=2", 3);
        PROVEN_TEST_ASSERT(engine_says(NULL, true, 4, f, n, drip) == -1, "as many idle streams as may be open can be named, and one of them again", "");
        n += put_update(f + n, 0, 9, "u=1", 3);
        PROVEN_TEST_ASSERT(engine_says(NULL, true, 4, f, n, drip) == PROVEN_H2_PROTOCOL_ERROR, "one more ends the connection", "");
        PROVEN_TEST_ASSERT(engine_says(NULL, false, 4, f, n, drip) == -1, "but not before the client can know the limit", "");
        n = 0;
        for (proven_u32 i = 0; i < 2000; i++) n += put_update(f + n, 0, 2 * i + 1, "u=1", 3);
        PROVEN_TEST_ASSERT(engine_says(&e, true, 100000, f, n, drip) == -1 && proven_h2_conn_take_priority_(e, 511, &prio) && !proven_h2_conn_take_priority_(e, 513, &prio), "of two thousand, 256 are kept", "");
        proven_h2_conn_destroy(e);
    }
    /* A client that is sent one, and a plain server that never asked for them. */
    proven_h2_conn_t *cl = NULL, *plain = NULL;
    proven_h2_config_t cc = { .alloc = g_heap }, pc = { .alloc = g_heap, .server = true };
    proven_byte_t in[64] = { 0, 0, 0, PROVEN_H2_SETTINGS };
    proven_size_t n = 9 + put_update(in + 9, 0, 1, "u=1", 3), used = 0;
    proven_h2_event_t ev;
    PROVEN_TEST_ASSERT(proven_h2_conn_create(&cc, &cl) == PROVEN_OK && proven_h2_conn_feed(cl, (proven_mem_view_t){ in, n }, &used, &ev) == PROVEN_OK && ev.kind == PROVEN_H2_EVENT_CLOSED && ev.code == PROVEN_H2_PROTOCOL_ERROR,
        "a client that receives the frame ends the connection", "");
    static proven_byte_t two[128];
    memcpy(two, PROVEN_H2_PREFACE, PROVEN_H2_PREFACE_SIZE); memcpy(two + PROVEN_H2_PREFACE_SIZE, in, n);
    PROVEN_TEST_ASSERT(proven_h2_conn_create(&pc, &plain) == PROVEN_OK && proven_h2_conn_feed(plain, (proven_mem_view_t){ two, PROVEN_H2_PREFACE_SIZE + n }, &used, &ev) == PROVEN_OK && ev.kind == PROVEN_H2_EVENT_NONE,
        "a plain h2.h server skips it, as before", "");
    proven_h2_conn_destroy(cl); proven_h2_conn_destroy(plain);
}

/* What the server's first SETTINGS frame says for `id`, or -1. */
static long setting_of(proven_u16 port, proven_u16 id) {
    proven_net_conn_t sock;
    proven_byte_t b[512];
    proven_size_t n = 0;
    long found = -1;
    if (proven_net_connect(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, port), proven_net_deadline_in(5000), &sock) != PROVEN_OK) return -2;
    proven_transport_t t = proven_net_conn_transport(&sock);
    memcpy(b, PROVEN_H2_PREFACE, PROVEN_H2_PREFACE_SIZE); memset(b + PROVEN_H2_PREFACE_SIZE, 0, 9); b[PROVEN_H2_PREFACE_SIZE + 3] = PROVEN_H2_SETTINGS;
    (void)proven_transport_write_all(t, (proven_mem_view_t){ b, PROVEN_H2_PREFACE_SIZE + 9 }, proven_net_deadline_in(5000));
    while (n < 9 || n < 9 + ((proven_size_t)b[1] << 8 | b[2])) {
        proven_result_size_t r = proven_transport_read(t, (proven_mem_mut_t){ b + n, sizeof b - n }, proven_net_deadline_in(5000));
        if (r.err != PROVEN_OK || r.value == 0) break;
        n += r.value;
    }
    for (proven_size_t at = 9; n >= 9 && at + 6 <= 9 + ((proven_size_t)b[1] << 8 | b[2]); at += 6)
        if (proven_load_u16_be(b + at) == id) found = (long)proven_load_u32_be(b + at + 2);
    (void)proven_transport_close(t);
    return found;
}

// -----------------------------------------------------------------------------
// The order
// -----------------------------------------------------------------------------

static void order_cases(proven_u16 port, char how) {
    cl_t *c = malloc(sizeof *c);
    char p2[16], p3[16], p6[16];
    snprintf(p2, sizeof p2, "/%c200000", how); snprintf(p3, sizeof p3, "/%c300000", how); snprintf(p6, sizeof p6, "/%c600000", how);
    printf("  -- answered with '%c'\n", how);

    cl_plugged(c, port, 5, false);
    { const char *u[] = { "u=5", "u=3", "u=0", "u=7", "u=1" }; for (int i = 0; i < 5; i++) cl_ask(c, p2, u[i]); }
    cl_unplug(c, PLUG);
    PROVEN_TEST_ASSERT(cl_all(c, 5) && order_is(c, (int[]){ 2, 4, 1, 0, 3 }, 5), "the most urgent ends first, then the next", "");
    PROVEN_TEST_ASSERT(c->at_end[2][0] + c->at_end[2][1] + c->at_end[2][3] + c->at_end[2][4] == 0 && c->at_end[1][0] == 0, "one ends before anything less urgent is sent", "");
    PROVEN_TEST_ASSERT(settled(5) && g_seen[0].urgency == 5 && g_seen[2].urgency == 0 && !g_seen[2].incremental, "each is done; the handler is told what the client asked for", "");
    cl_close(c);

    cl_plugged(c, port, 4, true);
    for (int i = 0; i < 4; i++) cl_ask(c, p2, i == 2 ? "u=3" : NULL);
    cl_unplug(c, PLUG);
    PROVEN_TEST_ASSERT(cl_all(c, 4) && order_is(c, (int[]){ 0, 1, 2, 3 }, 4), "nothing said, or u=3: one after another in the order asked, though answered backwards", "");
    PROVEN_TEST_ASSERT(c->at_end[0][1] + c->at_end[0][2] + c->at_end[0][3] == 0 && c->at_end[1][2] + c->at_end[2][3] == 0, "one ends before the next begins", "");
    PROVEN_TEST_ASSERT(settled(4) && g_seen[0].urgency == 3 && !g_seen[0].incremental, "urgency 3, not incremental, is what the handler reads", "");
    cl_close(c);

    cl_plugged(c, port, 4, false);
    for (int i = 0; i < 4; i++) cl_ask(c, p3, "i");
    cl_unplug(c, PLUG);
    PROVEN_TEST_ASSERT(cl_all(c, 4), "four incremental ones", "");
    { proven_size_t least = MAX_BODY; for (int i = 0; i < 4; i++) if (c->at_end[c->order[0]][i] < least) least = c->at_end[c->order[0]][i];
      printf("    when the first ended, the last had %zu of 300000\n", (size_t)least);
      PROVEN_TEST_ASSERT(least + TURN >= 300000, "share the line: when the first ends no other is more than a turn behind", ""); }
    PROVEN_TEST_ASSERT(settled(4) && g_seen[0].incremental, "the handler reads incremental", "");
    cl_close(c);

    for (int turn = 0; turn < 2; turn++) {
        cl_plugged(c, port, 2, false);
        cl_ask(c, p6, turn ? "i" : "u=3"); cl_ask(c, p6, turn ? "u=3" : "u=3, i");
        cl_unplug(c, PLUG);
        const bool both = cl_all(c, 2);
        printf("    one of each kind: when request %d ended, the other had %zu of 600000\n", c->order[0], (size_t)c->at_end[c->order[0]][c->order[1]]);
        PROVEN_TEST_ASSERT(both && c->at_end[c->order[0]][c->order[1]] + TURN >= 600000, turn ? "an incremental response does not starve a later one that is not" : "nor the other way round", "");
        PROVEN_TEST_ASSERT(settled(2), "both done", "");
        cl_close(c);
    }

    cl_plugged(c, port, 3, false);
    cl_ask(c, p6, "u=2, i"); cl_ask(c, p6, "u=2"); cl_ask(c, p2, "u=1");
    cl_unplug(c, PLUG);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && c->order[0] == 2 && c->at_end[2][0] + c->at_end[2][1] == 0, "a more urgent one is ahead of both kinds", "");
    PROVEN_TEST_ASSERT(settled(3), "all done", "");
    cl_close(c);

    /* An answer given while another more urgent waits, and there is room: from on_done, in the
     * middle of the round. */
    cl_plugged(c, port, 3, false);
    g_late_at = 2;
    cl_ask(c, p2, "u=1"); cl_ask(c, p2, "u=1"); cl_ask(c, p2, "u=7");
    cl_unplug(c, PLUG);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && c->at_end[1][2] == 0 && settled(3), "an answer given in between does not slip in before what is more urgent", "");
    g_late_at = -1;
    cl_close(c);

    /* A stream whose own window is shut is ahead of nobody. The connection's stays wide. */
    cl_open(c, port, 0); cl_first(c); batch(3, false);
    PROVEN_TEST_ASSERT(proven_h2_conn_set_initial_window(c->e, 20000) == PROVEN_OK, "small windows for the streams", "");
    for (int i = 0; i < 4; i++) cl_pump(c, 10);
    c->keep_shut = sid(0);
    cl_ask(c, p2, "u=0"); cl_ask(c, p2, "u=4"); cl_ask(c, p2, "u=5");
    PROVEN_TEST_ASSERT(cl_all(c, 2) && c->got[0] == 20000, "an urgent response whose window is shut holds up nobody", "");
    c->keep_shut = 0;
    proven_h2_conn_consumed(c->e, sid(0), 20000);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && settled(3), "and goes on when it opens", "");
    cl_close(c);
    free(c);
}

static void change_cases(proven_u16 port) {
    cl_t *c = malloc(sizeof *c);
    PROVEN_TEST_SECTION("changed on the way", "PRIORITY_UPDATE before a stream is opened and after, and the handler's own choice.", "Inspect s_priority, d_event and proven_http_event_h2_set_priority_ in net/src/http_event_h2.c.");

    cl_plugged(c, port, 3, false);
    cl_update(c, sid(2), "u=1");
    cl_ask(c, "/r200000", NULL); cl_ask(c, "/r200000", NULL); cl_ask(c, "/r200000", "u=6, i");
    cl_unplug(c, PLUG);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && order_is(c, (int[]){ 2, 0, 1 }, 3), "one that came before the request counts, over the request's own field", "");
    PROVEN_TEST_ASSERT(settled(3) && g_seen[2].urgency == 1 && !g_seen[2].incremental, "and is what the handler reads", "");
    cl_close(c);

    cl_plugged(c, port, 3, false);
    cl_ask(c, "/r200000", NULL); cl_ask(c, "/r200000", NULL);
    cl_update(c, sid(1), "u=0"); cl_update(c, sid(1), "u=1, i"); cl_update(c, sid(1), "?");
    cl_ask(c, "/r200000", "u=2");
    cl_unplug(c, PLUG);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && order_is(c, (int[]){ 1, 2, 0 }, 3) && settled(3) && g_seen[1].urgency == 1 && g_seen[1].incremental, "one for an open stream counts, the last that parses", "");
    cl_close(c);

    /* While it is being sent: half the window first - all of the first, some of the second. */
    cl_plugged(c, port, 3, false);
    for (int i = 0; i < 3; i++) cl_ask(c, "/r1500000", NULL);
    c->keep_shut = sid(0);
    cl_unplug(c, PLUG / 2);
    for (int i = 0; i < 200 && c->got[0] + c->got[1] < PLUG / 2; i++) cl_pump(c, 10);
    PROVEN_TEST_ASSERT(c->end[0] && c->got[1] > 0 && c->got[1] < 1500000 && c->got[2] == 0, "the second is under way", "");
    cl_update(c, sid(1), "u=7");
    cl_flush(c);
    proven_h2_conn_consumed(c->e, 1, PLUG / 2);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && order_is(c, (int[]){ 0, 2, 1 }, 3) && settled(3), "a frame for a response half sent moves the rest of it back", "");
    cl_close(c);

    cl_plugged(c, port, 3, false);
    g_override_at = 1; g_override = (proven_http_priority_t){ .urgency = 0 };
    cl_ask(c, "/r200000", "u=1"); cl_ask(c, "/r200000", "u=7"); cl_update(c, sid(1), "u=6"); cl_ask(c, "/r200000", "u=1");
    cl_unplug(c, PLUG);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && order_is(c, (int[]){ 1, 0, 2 }, 3) && settled(3) && g_seen[1].urgency == 0, "the handler's choice holds, over the field and over a frame that comes after", "");
    g_override_at = -1;
    PROVEN_TEST_ASSERT(proven_http_stream_set_priority(NULL, g_override) == PROVEN_ERR_INVALID_ARG, "no stream: refused", "");
    cl_close(c);
    free(c);
}

/* Nothing holds the responses back but the socket: how much of the others is ahead of the urgent
 * one that was asked for, and answered, last. The client reads nothing until all are answered. */
static proven_size_t ahead_of_urgent(proven_u16 port) {
    cl_t *c = malloc(sizeof *c);
    cl_open(c, port, 16u << 20); cl_first(c); batch(9, false);
    for (int i = 0; i < 8; i++) cl_ask(c, "/r1000000", "u=5");
    cl_ask(c, "/r20000", "u=0");
    cl_flush(c);
    for (int i = 0; i < 5000 && atomic_load(&g_answered) < 9; i++) proven_time_sleep(1);
    PROVEN_TEST_ASSERT(cl_all(c, 9) && settled(9), "eight long responses and an urgent one end, whole", "");
    proven_size_t ahead = 0;
    for (int i = 0; i < 8; i++) ahead += c->at_end[8][i];
    printf("    ahead of the urgent response: %zu bytes of the others\n", (size_t)ahead);
    cl_close(c);
    free(c);
    return ahead;
}

static void tunnel_case(proven_u16 port) {
    PROVEN_TEST_SECTION("a WebSocket beside an urgent response", "RFC 9218 section 10.1: a tunnel has some of the line whatever else is sent.", "Inspect s_is_tunnel and d_next.");
    cl_t *c = malloc(sizeof *c);
    cl_open(c, port, 0); batch(1, false);
    proven_http_header_t h[] = { H(":method", "CONNECT"), H(":protocol", "websocket"), H(":scheme", "http"), H(":authority", "a"), H(":path", "/!"), H("sec-websocket-version", "13"), H("priority", "u=7") };
    proven_u32 ws = 0;
    PROVEN_TEST_ASSERT(proven_h2_conn_submit_request(c->e, h, 7, false, &ws) == PROVEN_OK, "an extended CONNECT", "");
    static const proven_byte_t hello[8] = { 0x82, 0x82, 0, 0, 0, 0, 'h', 'i' };
    PROVEN_TEST_ASSERT(proven_h2_conn_send_data(c->e, ws, (proven_mem_view_t){ hello, sizeof hello }, false).value == sizeof hello, "a message", "");
    /* It fills the connection's window; then the response is asked for, and the window opens for both. */
    c->plugged = true;
    for (int i = 0; i < 1000 && c->plug < PLUG; i++) cl_pump(c, 10);
    PROVEN_TEST_ASSERT(c->plug == PLUG, "the WebSocket fills the window", "");
    cl_ask(c, "/r2000000", "u=0");
    cl_unplug(c, PLUG);
    PROVEN_TEST_ASSERT(cl_all(c, 1), "the response at u=0 ends", "");
    printf("    of the 2000000 bytes' time the WebSocket had %zu\n", (size_t)(c->plug - PLUG));
    PROVEN_TEST_ASSERT(c->plug - PLUG >= 1000000, "and the WebSocket had its turns meanwhile", "");
    cl_close(c);
    free(c);
}

// -----------------------------------------------------------------------------
// Nobody is forgotten: a refused write is always followed by on_writable
// -----------------------------------------------------------------------------

static proven_u64 g_rand = 1;
static proven_u32 rnd(proven_u32 n) { g_rand ^= g_rand << 13; g_rand ^= g_rand >> 7; g_rand ^= g_rand << 17; return (proven_u32)(g_rand >> 20) % n; }

static void random_cases(proven_u16 port, int rounds) {
    cl_t *c = malloc(sizeof *c);
    int hung = 0;
    unsigned long refused = 0;
    for (int round = 0; round < rounds; round++) {
        g_rand = 0x9e3779b97f4a7c15u * (proven_u64)(round + 1);
        static const proven_u32 windows[] = { 100, 3000, 16384, 65535, 1000000, 0 };
        const proven_u32 window = windows[rnd(6)], most = window && window < 3000 ? 50 * window : 300000;
        cl_open(c, port, window);
        const int n = 2 + (int)rnd(30);
        cl_first(c);
        batch(1 + (int)rnd((proven_u32)n), rnd(2) != 0);
        while (n % g_batch != 0) g_batch--;
        for (int i = 0; i < n; i++) {
            char path[16], prio[16];
            snprintf(path, sizeof path, "/%c%u", "rbwz"[rnd(4)], rnd(4) == 0 ? rnd(most) : rnd(most < 20000 ? most : 20000));
            snprintf(prio, sizeof prio, "u=%u%s", rnd(8), rnd(2) ? ", i" : "");
            if (rnd(4) == 0) cl_update(c, sid(i + (int)rnd(3)), "u=2");
            cl_ask(c, path, rnd(4) ? prio : NULL);
            if (rnd(6) == 0) cl_pump(c, 1);
            if (rnd(4) == 0) { snprintf(prio, sizeof prio, "u=%u%s", rnd(8), rnd(2) ? ", i" : ""); cl_update(c, sid((int)rnd((proven_u32)i + 1)), prio); }
        }
        if (!cl_all(c, n) || !settled(n)) { printf("    round %d: %d of %d ended, closed %d, bad %d\n", round, c->ended, n, c->closed, c->bad); hung++; }
        refused += (unsigned long)atomic_load(&g_refused);
        cl_close(c);
        if (hung) break;
    }
    free(c);
    printf("    %d rounds, %lu writes refused\n", rounds, refused);
    PROVEN_TEST_ASSERT(hung == 0, "every response of every round ends, whole", "Inspect s_outranked against d_next: a write refused for a stream d_next does not come to is a handler never told.");
}

int main(void) {
    PROVEN_TEST_SUITE("HTTP priorities (RFC 9218) in the event-driven server",
        "The Priority field and the PRIORITY_UPDATE frame read as RFC 9218 says, and the order responses leave in on one HTTP/2 connection: by urgency, one after another or by turns, changed on the way, by the client and by the handler.",
        "Inspect net/src/http_priority.c for the value, h2c_prio_* in net/src/h2_conn.c for the frame, and d_next and s_outranked in net/src/http_event_h2.c for the order.");
    g_heap = proven_heap_allocator();
    g_body = malloc(MAX_BODY);
    PROVEN_TEST_ASSERT(g_body && proven_job_system_init(g_heap, 1, 4, &g_threads) == PROVEN_OK, "a thread for the loop", "");
    for (proven_size_t i = 0; i < MAX_BODY; i++) g_body[i] = pat(i);
    value_cases();
    frame_cases();

    proven_u16 port = server_start((proven_http_event_server_config_t){ 0 });
    PROVEN_TEST_SECTION("the order", "Each rule of RFC 9218 section 10, for a response given whole, lent, and written until refused.", "Inspect d_next and s_outranked in net/src/http_event_h2.c.");
    PROVEN_TEST_ASSERT(setting_of(port, PROVEN_H2_SETTINGS_NO_RFC7540_PRIORITIES) == 1 && setting_of(port, PROVEN_H2_SETTINGS_MAX_CONCURRENT_STREAMS) == 100, "the first SETTINGS says NO_RFC7540_PRIORITIES, beside the rest", "");
    order_cases(port, 'r'); order_cases(port, 'b'); order_cases(port, 'w');
    change_cases(port);
    tunnel_case(port);
    PROVEN_TEST_SECTION("what the system holds", "The socket takes little that it cannot send yet, so an urgent response is not behind a megabyte of others. Linux: elsewhere the figure is only shown.", "Inspect H2_UNSENT_MAX in net/src/http_event_h2.c and proven_sys_net_set_unsent_max.");
    {
        const proven_size_t ahead = ahead_of_urgent(port);
#if defined(__linux__)
        PROVEN_TEST_ASSERT(ahead < 1000000, "less than a megabyte is ahead of the urgent response", "");
#else
        (void)ahead;
#endif
    }
    PROVEN_TEST_SECTION("many at once", "Random sizes, priorities, windows and ways to answer, with changes on the way.", "");
    random_cases(port, (int)(120u / PROVEN_TEST_BULK_SCALE));
    server_stop();

    PROVEN_TEST_SECTION("a small output bound", "The same with 2 KiB of room: most writes are refused.", "");
    port = server_start((proven_http_event_server_config_t){ .max_buffered_output = 2048 });
    random_cases(port, (int)(60u / PROVEN_TEST_BULK_SCALE));
    server_stop();

    PROVEN_TEST_SECTION("turns cut short", "With room that is no whole number of turns, some are cut short: it goes on when there is room again, so the shares stay equal in bytes.", "Inspect `turn` and `kind_turn` in d_pump, and what a write takes off the turn, in net/src/http_event_h2.c.");
    static const proven_size_t bounds[] = { 110000, 400000 };
    for (int i = 0; i < 2; i++) {
        port = server_start((proven_http_event_server_config_t){ .max_buffered_output = bounds[i] });
        order_cases(port, 'r'); order_cases(port, 'w');
        server_stop();
    }

    PROVEN_TEST_SECTION("no_priorities", "The order of before: everyone an equal turn, whatever is asked.", "");
    port = server_start((proven_http_event_server_config_t){ .no_priorities = true });
    PROVEN_TEST_ASSERT(setting_of(port, PROVEN_H2_SETTINGS_NO_RFC7540_PRIORITIES) == -1, "the setting is not said", "");
    cl_t *c = malloc(sizeof *c);
    cl_plugged(c, port, 3, false);
    g_override_at = 0; g_override = (proven_http_priority_t){ .urgency = 0 };
    cl_ask(c, "/r300000", "u=7"); cl_ask(c, "/r300000", "u=0"); cl_ask(c, "/r300000", NULL);
    cl_unplug(c, PLUG);
    PROVEN_TEST_ASSERT(cl_all(c, 3) && settled(3), "three responses", "");
    PROVEN_TEST_ASSERT(c->at_end[c->order[0]][c->order[1]] + TURN >= 300000 && c->at_end[c->order[0]][c->order[2]] + TURN >= 300000, "share the line", "");
    PROVEN_TEST_ASSERT(g_seen[0].urgency == 3 && g_seen[0].incremental && g_seen[1].urgency == 3, "and that is what the handler reads, whoever asked for what", "");
    g_override_at = -1;
    cl_close(c);
    free(c);
    (void)ahead_of_urgent(port);                /* the system's own limits: shown beside the figure above */
    random_cases(port, (int)(20u / PROVEN_TEST_BULK_SCALE));
    server_stop();

    proven_job_system_close(g_threads); proven_job_system_destroy(g_threads);
    free(g_body);
    PROVEN_TEST_PASS("HTTP priorities in the event-driven server");
    return 0;
}
