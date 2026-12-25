/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "../net/src/proven_internal_tls.h"
#include "../crypto/src/proven_internal_cert_issue.h"

/* sign.c's test hook: the uses of an RSA key's blinding pair, put where the test says. */
proven_u32 proven_pkey_test_rsa_uses_(proven_pkey_t *key, proven_u32 uses);
/* crypto_rsa.c's: the smallest modulus accepted, lowered for small test keys; 0 restores it. */
void proven_crypto_rsa_test_min_bits(proven_size_t bits);
#include "test_unit_tls_pki.h"
#include "test_unit_tls_vectors.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The TLS 1.3 engine, with no network: a client connection and a server connection wired back
 * to back in memory. What one puts in its pending output the test hands to the other - whole,
 * a byte at a time, or with a bit changed.
 *
 * The clock and the random source are the test's own (the config takes both), so every run is
 * the same run and certificates can be made to expire by moving a variable. The certificates
 * and keys are made at start by test_unit_tls_pki.h, so that no key is stored in the tree. The
 * last section replays two handshakes of RFC 8448 through the client, record for record.
 */

static proven_u64 g_rng = 0x9e3779b97f4a7c15ull;
static bool test_random(void *ctx, proven_byte_t *out, proven_size_t len) {
    (void)ctx;
    for (proven_size_t i = 0; i < len; ++i) {
        g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
        out[i] = (proven_byte_t)(g_rng >> 24);
    }
    return true;
}
static proven_i64 test_now(void *ctx) { return *(proven_i64 *)ctx; }
#ifndef PROVEN_FREESTANDING
/* RFC-0068 A-6: an entropy source that fails, and a panic handler that counts and returns. */
static int g_panics;
static void count_panic(const char *msg) { (void)msg; g_panics++; }
static bool failing_source(void *ctx, void *buf, proven_size_t len) { (void)ctx; (void)buf; (void)len; return false; }
/* A source that fails from its draw number `left` on (-1: never), and counts what it gave. */
typedef struct { long left, used; bool failed; } nth_t;
static bool nth_random(void *ctx, proven_byte_t *out, proven_size_t len) {
    nth_t *n = ctx;
    if (n->left == 0) { n->failed = true; return false; }
    if (n->left > 0) n->left--;
    n->used++;
    return test_random(NULL, out, len);
}
#endif

static proven_mem_view_t pem(const char *s) { return (proven_mem_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }

/* A heap that counts what is live, to measure what a connection holds. */
typedef struct { proven_allocator_t heap; proven_size_t live; } counting_t;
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
/* RFC-0068 A-7: when set, every block given back is searched for this plaintext. */
static const char *g_marker;
static int g_marker_freed;
static void count_free(void *ctx, void *ptr) {
    counting_t *c = ctx;
    if (!ptr) return;
    count_head_t *h = (count_head_t *)(void *)((proven_byte_t *)ptr - sizeof(count_head_t));
    if (g_marker) {
        const proven_size_t ml = strlen(g_marker);
        for (proven_size_t i = 0; i + ml <= h->size; ++i) if (memcmp((const proven_byte_t *)ptr + i, g_marker, ml) == 0) { g_marker_freed++; break; }
    }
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

static counting_t g_count;
static proven_allocator_t g_alloc;
static proven_cert_store_t *g_anchors, *g_other_anchors;
static proven_i64 g_now = TP_NOW;

static proven_tls_options_t base_options(void) {
    proven_tls_options_t o = { .alloc = g_alloc, .random = test_random, .now = test_now, .now_ctx = &g_now };
    return o;
}

static proven_tls_config_t *client_config(const proven_tls_options_t *extra) {
    proven_tls_options_t o = extra ? *extra : base_options();
    if (!o.anchors && o.verify == PROVEN_TLS_VERIFY_CHAIN) o.anchors = g_anchors;
    proven_tls_config_t *c = NULL;
    PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_OK, "a client config", "");
    return c;
}

static proven_tls_config_t *server_config(const char *cert, const char *key, const proven_tls_options_t *extra) {
    proven_tls_options_t o = extra ? *extra : base_options();
    o.certificate_pem = pem(cert); o.private_key_pem = pem(key);
    proven_tls_config_t *c = NULL;
    PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_OK, "a server config", "");
    return c;
}

/* Move everything pending from `from` to `to`, `chunk` bytes per feed (0: all at once),
 * flipping bit `flip_bit` of byte number `flip_at` of the stream when *counter reaches it. */
typedef struct { proven_size_t chunk; long flip_at; long *counter; } wire_t;
static proven_err_t g_err_c, g_err_s;

/* Bytes taken from one side that the other would not consume yet (it wants its application
 * data read first). They wait here, per direction, and go first next time. */
static proven_byte_t g_stash[2][70000];
static proven_size_t g_stash_len[2];

static bool move(proven_tls_conn_t *from, proven_tls_conn_t *to, proven_err_t *to_err, const wire_t *w, int dir) {
    bool any = false;
    for (;;) {
        if (g_stash_len[dir] == 0) {
            proven_mem_view_t out = proven_tls_pending_output(from);
            if (out.size == 0) return any;
            proven_size_t n = out.size < sizeof g_stash[0] ? out.size : sizeof g_stash[0];
            memcpy(g_stash[dir], out.ptr, n);
            proven_tls_output_sent(from, n);
            if (w && w->counter) {
                if (w->flip_at >= *w->counter && w->flip_at < *w->counter + (long)n) g_stash[dir][w->flip_at - *w->counter] ^= 0x10;
                *w->counter += (long)n;
            }
            g_stash_len[dir] = n;
        }
        any = true;
        proven_size_t at = 0, n = g_stash_len[dir];
        bool stalled = false;
        while (at < n && *to_err == PROVEN_OK && !stalled) {
            proven_size_t step = (w && w->chunk) ? w->chunk : n - at, used = 0;
            if (step > n - at) step = n - at;
            proven_err_t e = proven_tls_feed(to, (proven_mem_view_t){ .ptr = g_stash[dir] + at, .size = step }, &used);
            if (e != PROVEN_OK) { *to_err = e; break; }
            at += used;
            stalled = used < step;                    /* it wants its application data read first */
        }
        memmove(g_stash[dir], g_stash[dir] + at, n - at);
        g_stash_len[dir] = n - at;
        if (*to_err != PROVEN_OK) { g_stash_len[dir] = 0; return any; }
        if (stalled) return any;
    }
}

/* Run both sides until neither has anything for the other. */
static void pump(proven_tls_conn_t *c, proven_tls_conn_t *s, const wire_t *cs, const wire_t *sc) {
    for (int round = 0; round < 40; ++round) {
        bool a = move(c, s, &g_err_s, cs, 0);
        bool b = move(s, c, &g_err_c, sc, 1);
        if (!a && !b) break;
    }
}

typedef struct { proven_tls_conn_t *c, *s; } pair_t;

static pair_t connect_pair(const proven_tls_config_t *cc, const proven_tls_config_t *sc, const char *name, proven_tls_session_t *session, const wire_t *cs, const wire_t *scw) {
    pair_t p = { NULL, NULL };
    g_err_c = PROVEN_OK; g_err_s = PROVEN_OK;
    g_stash_len[0] = 0; g_stash_len[1] = 0;
    PROVEN_TEST_ASSERT(proven_tls_client_create(cc, sv(name), session, &p.c) == PROVEN_OK, "a client connection", "");
    PROVEN_TEST_ASSERT(proven_tls_server_create(sc, &p.s) == PROVEN_OK, "a server connection", "");
    pump(p.c, p.s, cs, scw);
    return p;
}

/* A client's first flight with `n` records of `len` bytes after its ClientHello, all of type
 * application_data and none that the server can open (early data it has no keys for), then the
 * rest of the handshake as usual. */
static bool g_offer_early;              /* early_pair's client offers early data (RFC-0027) */
static pair_t early_pair(const proven_tls_config_t *cc, const proven_tls_config_t *sc, proven_tls_session_t *session, int n, proven_size_t len) {
    static proven_byte_t rec[PROVEN_TLS_RECORD_HEADER + PROVEN_TLS_MAX_CIPHERTEXT];
    pair_t p = { NULL, NULL };
    g_err_c = PROVEN_OK; g_err_s = PROVEN_OK;
    g_stash_len[0] = 0; g_stash_len[1] = 0;
    PROVEN_TEST_ASSERT((g_offer_early ? proven_tls_client_create_early_(cc, sv("example.test"), session, &p.c)
                                      : proven_tls_client_create(cc, sv("example.test"), session, &p.c)) == PROVEN_OK, "a client connection", "");
    PROVEN_TEST_ASSERT(proven_tls_server_create(sc, &p.s) == PROVEN_OK, "a server connection", "");
    (void)move(p.c, p.s, &g_err_s, NULL, 0);
    rec[0] = 23; rec[1] = 3; rec[2] = 3; rec[3] = (proven_byte_t)(len >> 8); rec[4] = (proven_byte_t)len;
    for (int k = 0; k < n && g_err_s == PROVEN_OK; ++k) {
        for (proven_size_t i = 0; i < len; ++i) rec[PROVEN_TLS_RECORD_HEADER + i] = (proven_byte_t)(i * 7 + (proven_size_t)k);
        proven_size_t at = 0, used = 0;
        while (at < PROVEN_TLS_RECORD_HEADER + len && g_err_s == PROVEN_OK) {
            proven_err_t e = proven_tls_feed(p.s, (proven_mem_view_t){ .ptr = rec + at, .size = PROVEN_TLS_RECORD_HEADER + len - at }, &used);
            if (e != PROVEN_OK) g_err_s = e;
            else if (used == 0) break;
            at += used;
        }
    }
    pump(p.c, p.s, NULL, NULL);
    return p;
}

static void close_pair(pair_t *p) { proven_tls_conn_destroy(p->c); proven_tls_conn_destroy(p->s); p->c = NULL; p->s = NULL; }

/* connect_pair with a server that takes early data (RFC-0027): its tickets allow it over TCP. */
static pair_t connect_take(const proven_tls_config_t *cc, const proven_tls_config_t *sc, proven_tls_session_t *session) {
    pair_t p = { NULL, NULL };
    g_err_c = PROVEN_OK; g_err_s = PROVEN_OK;
    g_stash_len[0] = 0; g_stash_len[1] = 0;
    PROVEN_TEST_ASSERT(proven_tls_client_create(cc, sv("example.test"), session, &p.c) == PROVEN_OK && proven_tls_server_create(sc, &p.s) == PROVEN_OK, "a pair", "");
    proven_tls_server_take_early_(p.s);
    pump(p.c, p.s, NULL, NULL);
    return p;
}

/* 0-RTT over TCP: a client that offers early data writes `early` before anything moves; a server
 * that takes it (when `take`) reads what arrived early, then answers `answer` before the client's
 * Finished when it can; the handshake is run to its end. */
typedef struct {
    pair_t p;
    proven_size_t wrote;                   /* bytes the client could write early */
    char got[32768]; proven_size_t got_len; /* what the server read as early data */
    bool answered_early;                   /* the server's write before its handshake ended was taken */
    int early_c, early_s;                  /* proven_tls_early_ on each side at the end */
} zr_t;
static zr_t g_zr;
static proven_i64 g_zr_late;              /* seconds between the client's hello and the server's reading it */
static void zrtt(const proven_tls_config_t *cc, const proven_tls_config_t *sc, proven_tls_session_t *session, bool take, proven_mem_view_t early, const char *answer) {
    zr_t *z = &g_zr;
    memset(z, 0, sizeof *z);
    g_err_c = PROVEN_OK; g_err_s = PROVEN_OK;
    g_stash_len[0] = 0; g_stash_len[1] = 0;
    PROVEN_TEST_ASSERT(proven_tls_client_create_early_(cc, sv("example.test"), session, &z->p.c) == PROVEN_OK && proven_tls_server_create(sc, &z->p.s) == PROVEN_OK, "a pair", "");
    if (take) proven_tls_server_take_early_(z->p.s);
    if (early.size > 0) {
        proven_result_size_t w = proven_tls_write(z->p.c, early);
        if (w.err == PROVEN_OK) z->wrote = w.value;
    }
    g_now += g_zr_late;
    for (int round = 0; round < 40; ++round) {
        bool a = move(z->p.c, z->p.s, &g_err_s, NULL, 0);
        bool any = false;
        while (proven_tls_pending_early_(z->p.s) && z->got_len < sizeof z->got) {
            proven_result_size_t r = proven_tls_read(z->p.s, (proven_mem_mut_t){ .ptr = (proven_byte_t *)z->got + z->got_len, .size = sizeof z->got - z->got_len });
            if (r.err != PROVEN_OK) break;
            z->got_len += r.value;
            any = true;
        }
        if (any && answer && !proven_tls_is_established(z->p.s)) {
            proven_result_size_t w = proven_tls_write(z->p.s, pem(answer));
            z->answered_early = w.err == PROVEN_OK && w.value == strlen(answer);
        }
        bool b = move(z->p.s, z->p.c, &g_err_c, NULL, 1);
        if (!a && !b && !any) break;
    }
    z->early_c = proven_tls_early_(z->p.c);
    z->early_s = proven_tls_early_(z->p.s);
    g_now -= g_zr_late;
}

/* What the client can read now. */
static proven_size_t read_all(proven_tls_conn_t *c, char *out, proven_size_t cap) {
    proven_size_t n = 0;
    for (;;) {
        proven_result_size_t r = proven_tls_read(c, (proven_mem_mut_t){ .ptr = (proven_byte_t *)out + n, .size = cap - n });
        if (r.err != PROVEN_OK || r.value == 0) break;
        n += r.value;
    }
    return n;
}

static bool both_up(const pair_t *p) {
    return g_err_c == PROVEN_OK && g_err_s == PROVEN_OK && proven_tls_is_established(p->c) && proven_tls_is_established(p->s);
}

/* Send `n` patterned bytes from one side and read them on the other, exactly. */
static bool transfer(proven_tls_conn_t *from, proven_tls_conn_t *to, proven_size_t n, proven_byte_t seed) {
    static proven_byte_t data[200000], got[200000];
    static proven_byte_t wire[70000];
    for (proven_size_t i = 0; i < n; ++i) data[i] = (proven_byte_t)(i * 31 + seed);
    proven_size_t sent = 0, received = 0;
    for (int guard = 0; guard < 2000 && (sent < n || received < n); ++guard) {
        if (sent < n) {
            proven_result_size_t w = proven_tls_write(from, (proven_mem_view_t){ .ptr = data + sent, .size = n - sent });
            if (w.err != PROVEN_OK) return false;
            sent += w.value;
        }
        proven_mem_view_t out = proven_tls_pending_output(from);
        proven_size_t take = out.size < sizeof wire ? out.size : sizeof wire;
        memcpy(wire, out.ptr, take);
        proven_tls_output_sent(from, take);
        proven_size_t at = 0;
        while (at < take) {
            proven_size_t used = 0;
            if (proven_tls_feed(to, (proven_mem_view_t){ .ptr = wire + at, .size = take - at }, &used) != PROVEN_OK) return false;
            at += used;
            for (;;) {
                proven_result_size_t r = proven_tls_read(to, (proven_mem_mut_t){ .ptr = got + received, .size = sizeof got - received });
                if (r.err == PROVEN_ERR_NEED_MORE) break;
                if (r.err != PROVEN_OK) return false;
                received += r.value;
            }
        }
        if (take == 0 && sent >= n) break;
    }
    return sent == n && received == n && memcmp(data, got, n) == 0;
}

/* An OPAQUE login whose messages travel as application data (RFC-0085 section 4.4). */
static proven_chacha_rng_t g_opaque_gen;
static proven_opaque_server_t g_opaque_server;
static proven_byte_t g_opaque_record[PROVEN_OPAQUE_RECORD_SIZE];
static proven_err_t no_stretch(void *ctx, const proven_byte_t in[64], proven_byte_t out[64]) { (void)ctx; memcpy(out, in, 64); return PROVEN_OK; }
static const proven_opaque_ksf_t NO_STRETCH = { .stretch = no_stretch };

static void opaque_site_setup(void) {
    proven_opaque_client_state_t state = { 0 };
    const proven_opaque_ids_t ids = { 0 };
    proven_byte_t request[PROVEN_OPAQUE_REQUEST_SIZE], response[PROVEN_OPAQUE_RESPONSE_SIZE], export_key[PROVEN_OPAQUE_KEY_SIZE], seed[32];
    memset(seed, 0x5a, sizeof seed);
    proven_chacha_rng_seed(&g_opaque_gen, seed);
    const proven_rng_t rng = proven_chacha_rng(&g_opaque_gen);
    PROVEN_TEST_ASSERT(proven_opaque_server_create(rng, &g_opaque_server) == PROVEN_OK &&
                       proven_opaque_register_start(rng, pem("password"), &state, request) == PROVEN_OK &&
                       proven_opaque_register_answer(&g_opaque_server, pem("account"), request, response) == PROVEN_OK &&
                       proven_opaque_register_finish(NO_STRETCH, rng, pem("password"), &state, response, &ids, g_opaque_record, export_key) == PROVEN_OK,
        "an account registered", "");
}

/* One message over the client's connection and, when there is a relay, over the server's too. */
static bool tls_pass(proven_tls_conn_t *from, proven_tls_conn_t *relay_in, proven_tls_conn_t *relay_out, proven_tls_conn_t *to, proven_byte_t *m, proven_size_t n) {
    proven_err_t err = PROVEN_OK;
    for (int hop = 0; hop < (relay_in == to ? 1 : 2); ++hop) {
        proven_tls_conn_t *a = hop ? relay_out : from, *b = hop ? to : relay_in;
        g_stash_len[0] = 0;
        proven_result_size_t w = proven_tls_write(a, (proven_mem_view_t){ .ptr = m, .size = n });
        if (w.err != PROVEN_OK || w.value != n || !move(a, b, &err, NULL, 0) || err != PROVEN_OK) return false;
        memset(m, 0xee, n);
        proven_result_size_t g = proven_tls_read(b, (proven_mem_mut_t){ .ptr = m, .size = n });
        if (g.err != PROVEN_OK || g.value != n) return false;
    }
    return true;
}

typedef struct { proven_err_t client, server; bool same_key; } login_t;
/* The client is on `near`, the server on `far`; not the same, a relay carries every message across unchanged. */
static login_t tls_login(const pair_t *near, const pair_t *far, bool bound) {
    login_t r = { PROVEN_ERR_IO, PROVEN_ERR_IO, false };
    proven_opaque_client_state_t cs = { 0 };
    proven_opaque_server_state_t ss = { 0 };
    proven_byte_t ke1[PROVEN_OPAQUE_KE1_SIZE], ke2[PROVEN_OPAQUE_KE2_SIZE], ke3[PROVEN_OPAQUE_KE3_SIZE], ck[PROVEN_OPAQUE_KEY_SIZE], sk[PROVEN_OPAQUE_KEY_SIZE], ek[PROVEN_OPAQUE_KEY_SIZE], cx[32], sx[32];
    const proven_u8str_view_t label = sv("EXPERIMENTAL-proven-opaque");
    const proven_rng_t rng = proven_chacha_rng(&g_opaque_gen);
    if (proven_tls_export(near->c, label, (proven_mem_view_t){ 0 }, (proven_mem_mut_t){ .ptr = cx, .size = 32 }) != PROVEN_OK ||
        proven_tls_export(far->s, label, (proven_mem_view_t){ 0 }, (proven_mem_mut_t){ .ptr = sx, .size = 32 }) != PROVEN_OK) return r;
    const proven_opaque_ids_t ci = { .context = { .ptr = cx, .size = bound ? 32 : 0 } }, si = { .context = { .ptr = sx, .size = bound ? 32 : 0 } };
    if (proven_opaque_login_start(rng, pem("password"), &cs, ke1) != PROVEN_OK || !tls_pass(near->c, near->s, far->c, far->s, ke1, sizeof ke1)) return r;
    if (proven_opaque_login_answer(rng, &g_opaque_server, (proven_mem_view_t){ .ptr = g_opaque_record, .size = sizeof g_opaque_record }, pem("account"), &si, ke1, &ss, ke2) != PROVEN_OK ||
        !tls_pass(far->s, far->c, near->s, near->c, ke2, sizeof ke2)) return r;
    r.client = proven_opaque_login_finish(NO_STRETCH, pem("password"), &cs, ke2, &ci, ke3, ck, ek);
    if (!tls_pass(near->c, near->s, far->c, far->s, ke3, sizeof ke3)) return r;
    r.server = proven_opaque_login_check(&ss, ke3, sk);
    r.same_key = r.server == PROVEN_OK && memcmp(ck, sk, sizeof ck) == 0;
    return r;
}

static bool view_same(proven_mem_view_t a, proven_mem_view_t b) { return a.size == b.size && memcmp(a.ptr, b.ptr, a.size) == 0; }

static proven_size_t unhex(const char *hex, proven_byte_t *out) {
    proven_size_t n = strlen(hex) / 2;
    for (proven_size_t i = 0; i < n; ++i) { char c[3] = { hex[2 * i], hex[2 * i + 1], 0 }; out[i] = (proven_byte_t)strtoul(c, NULL, 16); }
    return n;
}

/* Replay one RFC 8448 trace through the client. The script gives the client's X25519 key (K),
 * its ClientHello (H), the server's certificate (X), then every record in the order it was
 * sent: the engine is fed the server's (s) and must itself produce the client's (c), byte for
 * byte. An A line is the application data inside the record before it. */
static bool replay(const char *const *steps, proven_size_t count) {
    static proven_byte_t bytes[2048], payload[256], hello[600], key[32], cert_der[1024], got[256];
    proven_size_t hello_len = 0, cert_len = 0;
    proven_tls_conn_t *c = NULL;
    proven_tls_config_t *cfg = NULL;
    bool ok = true;
    /* The trace's keys are 1024-bit RSA, which nothing else here accepts. */
    proven_crypto_rsa_test_min_bits(1024);
    for (proven_size_t i = 0; i < count && ok; ++i) {
        const char *line = steps[i];
        proven_size_t n = unhex(line + (line[0] == 'A' ? 4 : 2), bytes);
        switch (line[0]) {
        case 'K': memcpy(key, bytes, 32); break;
        case 'H': memcpy(hello, bytes, n); hello_len = n; break;
        case 'X': memcpy(cert_der, bytes, n); cert_len = n; break;
        case 'c':
            if (!c) {
                /* The server is verified by its key alone: the trace's certificate chains to nothing. */
                proven_byte_t pin[1][32];
                proven_cert_t leaf;
                ok = cert_len > 0 && proven_cert_parse((proven_mem_view_t){ cert_der, cert_len }, &leaf) == PROVEN_OK &&
                     proven_cert_key_sha256(&leaf, pin[0]) == PROVEN_OK;
                proven_tls_options_t o = base_options();
                o.verify = PROVEN_TLS_VERIFY_PIN_ONLY; o.pins = (const proven_byte_t (*)[32])pin; o.pin_count = 1; o.no_resumption = true;
                ok = ok && proven_tls_config_create(&o, &cfg) == PROVEN_OK &&
                     proven_tls_client_create_replay(cfg, sv("server"), (proven_mem_view_t){ hello, hello_len }, key, &c) == PROVEN_OK;
                if (!ok) break;
            }
            if (proven_tls_pending_output(c).size == 0 && proven_tls_is_established(c)) {
                /* Nothing is waiting: this record is the application's doing. Data if the next
                 * line carries some, otherwise the close. */
                if (i + 1 < count && steps[i + 1][0] == 'A' && steps[i + 1][2] == 'c') {
                    proven_size_t pn = unhex(steps[i + 1] + 4, payload);
                    proven_result_size_t w = proven_tls_write(c, (proven_mem_view_t){ payload, pn });
                    ok = w.err == PROVEN_OK && w.value == pn;
                } else {
                    ok = proven_tls_close(c) == PROVEN_OK;
                }
            }
            {
                proven_mem_view_t out = proven_tls_pending_output(c);
                ok = ok && out.size >= n && memcmp(out.ptr, bytes, n) == 0;
                if (ok) proven_tls_output_sent(c, n);
            }
            break;
        case 's': {
            proven_size_t used = 0;
            ok = c && proven_tls_feed(c, (proven_mem_view_t){ bytes, n }, &used) == PROVEN_OK && used == n;
            break; }
        case 'A':
            if (line[2] == 's') {
                proven_result_size_t r = proven_tls_read(c, (proven_mem_mut_t){ got, sizeof got });
                ok = r.err == PROVEN_OK && r.value == n && memcmp(got, bytes, n) == 0;
            }
            break;
        default: break;
        }
        if (!ok) fprintf(stderr, "replay: step %u (%c) differs\n", (unsigned)i, line[0]);
    }
    /* Everything the client had to say has been accounted for, and the server closed properly. */
    ok = ok && c && proven_tls_pending_output(c).size == 0 && proven_tls_read(c, (proven_mem_mut_t){ got, sizeof got }).err == PROVEN_ERR_EOF;
    proven_crypto_rsa_test_min_bits(0);
    proven_tls_conn_destroy(c);
    proven_tls_config_destroy(cfg);
    return ok;
}

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* ---- Groups (RFC-0084) ---- */
#define GH PROVEN_TLS_GROUP_X25519MLKEM768
#define GX PROVEN_TLS_GROUP_X25519
#define GP PROVEN_TLS_GROUP_P256
typedef struct { proven_u16 g[3]; int n; } groups_t;
/* Every ordered choice of one, two or three of them. */
static const groups_t GROUP_LISTS[15] = {
    { { GH }, 1 }, { { GX }, 1 }, { { GP }, 1 },
    { { GH, GX }, 2 }, { { GH, GP }, 2 }, { { GX, GH }, 2 }, { { GX, GP }, 2 }, { { GP, GH }, 2 }, { { GP, GX }, 2 },
    { { GH, GX, GP }, 3 }, { { GH, GP, GX }, 3 }, { { GX, GH, GP }, 3 }, { { GX, GP, GH }, 3 }, { { GP, GH, GX }, 3 }, { { GP, GX, GH }, 3 },
};
static bool in_list(const groups_t *l, proven_u16 g) { for (int i = 0; i < l->n; ++i) if (l->g[i] == g) return true; return false; }

/* What RFC-0084 4.3 says two TLS 1.3 sides agree on (0: nothing), and whether by a retry. */
static proven_u16 groups_expect(const groups_t *c, const groups_t *s, bool *retry) {
    const proven_u16 share1 = c->g[0], share2 = c->g[0] == GH && in_list(c, GX) ? GX : 0;
    *retry = false;
    if (s->g[0] == GH && in_list(c, GH)) { *retry = share1 != GH; return GH; }
    for (int i = 0; i < s->n; ++i) if (s->g[i] == share1 || s->g[i] == share2) return s->g[i];
    for (int i = 0; i < s->n; ++i) if (in_list(c, s->g[i])) { *retry = true; return s->g[i]; }
    return 0;
}

static proven_tls_config_t *groups_config(bool server, const groups_t *l, proven_u16 min, proven_u16 max, bool early) {
    proven_tls_options_t o = base_options();
    if (l) { o.groups = l->g; o.group_count = (proven_size_t)l->n; }
    o.min_version = min; o.max_version = max; o.early_data = early;
    return server ? server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &o) : client_config(&o);
}

int main(void) {
    PROVEN_TEST_SUITE("the TLS 1.3 engine",
        "A client and a server connection wired together in memory: every suite and key type, retries, ALPN, each way verification fails, client certificates, resumption, tampering, and RFC 8448 replayed.",
        "Inspect net/src/tls13.c (the state machine) and net/src/tls_config.c (identity, tickets). The clock and the random source are the test's, so a failure repeats exactly.");

    g_count.heap = proven_heap_allocator();
    g_alloc = (proven_allocator_t){ .ctx = &g_count, .alloc_fn = count_alloc, .realloc_fn = count_realloc, .free_fn = count_free };
    PROVEN_TEST_ASSERT(tp_build(), "the test's certificates and keys are issued", "Check crypto/src/cert_issue.c.");
    PROVEN_TEST_ASSERT(proven_cert_store_create(g_alloc, &g_anchors) == PROVEN_OK && proven_cert_store_add_pem(g_anchors, pem(TP_CA), NULL) == PROVEN_OK &&
                       proven_cert_store_create(g_alloc, &g_other_anchors) == PROVEN_OK && proven_cert_store_add_pem(g_other_anchors, pem(TP_OTHER_CA), NULL) == PROVEN_OK,
        "trust anchors", "");

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a configuration is checked when it is made",
        "Everything that can be wrong with the options is an error from proven_tls_config_create, not from the first handshake.",
        "Check proven_tls_config_create.");
    {
        proven_tls_config_t *c = (proven_tls_config_t *)1;
        proven_tls_options_t o = base_options();
        PROVEN_TEST_ASSERT(proven_tls_config_create(NULL, &c) == PROVEN_ERR_INVALID_ARG && proven_tls_config_create(&o, NULL) == PROVEN_ERR_INVALID_ARG, "null arguments", "");
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "a client that would verify a chain needs anchors", "");
        o.alloc = (proven_allocator_t){ 0 }; o.anchors = g_anchors;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "no allocator", "");
        o = base_options(); o.verify = PROVEN_TLS_VERIFY_PIN_ONLY;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "PIN_ONLY with no pins", "");
        o = base_options(); o.anchors = g_anchors; o.certificate_pem = pem(TP_SERVER_P256);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "a certificate with no key", "");
        o = base_options(); o.anchors = g_anchors; o.private_key_pem = pem(TP_SERVER_P256_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "a key with no certificate", "");
        o = base_options(); o.certificate_pem = pem("not PEM at all"); o.private_key_pem = pem(TP_SERVER_P256_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_FORMAT, "a certificate file with no certificate is PROVEN_ERR_INVALID_FORMAT", "");
        o.certificate_pem = pem(TP_SERVER_P256); o.private_key_pem = pem(TP_CA);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_FORMAT, "a key file with no key", "");
        o.certificate_pem = pem(TP_SERVER_P256); o.private_key_pem = pem(TP_RSA_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_FORMAT, "something labelled an RSA key that is not one is PROVEN_ERR_INVALID_FORMAT", "");
        o.certificate_pem = pem(TP_SERVER_P256); o.private_key_pem = pem(TP_P384_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_UNSUPPORTED, "and so is a P-384 key", "");
        o.certificate_pem = pem(TP_SERVER_P256); o.private_key_pem = pem(TP_CLIENT_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_STATE, "a key that is not the certificate's is PROVEN_ERR_INVALID_STATE", "");
        o.certificate_pem = pem(TP_SERVER_ED); o.private_key_pem = pem(TP_SERVER_P256_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_STATE, "nor a key of another kind", "");
        o.certificate_pem = pem(TP_SERVER_P256); o.private_key_pem = pem(TP_SERVER_P256_KEY); o.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUIRE;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "a server that asks for client certificates needs anchors to check them against", "");
        o.client_auth = PROVEN_TLS_CLIENT_AUTH_NONE;
        proven_u8str_view_t bad_alpn[1] = { { (const proven_byte_t *)"", 0 } };
        o.alpn = bad_alpn; o.alpn_count = 1;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG && c == (proven_tls_config_t *)1, "an empty ALPN name; and nothing was written to the out pointer by any of these", "");
        o.alpn = NULL; o.alpn_count = 0; o.private_key_pem = pem(TP_SERVER_P256_KEY_SEC1);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_OK, "the same key as an \"EC PRIVATE KEY\" block is accepted", "");
        proven_tls_conn_t *conn = NULL;
        PROVEN_TEST_ASSERT(proven_tls_server_create(c, &conn) == PROVEN_OK, "and serves", "");
        proven_tls_conn_destroy(conn);
        proven_tls_config_destroy(c);
        proven_tls_config_destroy(NULL);

        proven_tls_config_t *cc = client_config(NULL);
        static char long_name[300];
        memset(long_name, 'a', 254);
        PROVEN_TEST_ASSERT(proven_tls_server_create(cc, &conn) == PROVEN_ERR_INVALID_ARG, "a config with no certificate cannot serve", "");
        PROVEN_TEST_ASSERT(proven_tls_client_create(cc, sv(""), NULL, &conn) == PROVEN_ERR_INVALID_ARG && proven_tls_client_create(cc, sv(long_name), NULL, &conn) == PROVEN_ERR_INVALID_ARG &&
                           proven_tls_client_create(NULL, sv("x"), NULL, &conn) == PROVEN_ERR_INVALID_ARG,
            "a client needs the name it means to reach, of at most 253 bytes", "");
        proven_tls_config_destroy(cc);
    }

#ifndef PROVEN_FREESTANDING
    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("the operating system's random source failing",
        "A configuration without its own random function draws from proven_random_bytes; when that fails, the configuration is not made (its ticket key is drawn at once) and a self-signed identity is not issued: PROVEN_ERR_IO, and no panic (RFC-0068 A-6, D-58).",
        "Check cfg_os_random and proven_tls_config_create in net/src/tls_config.c, issue_os_random in crypto/src/cert_issue.c.");
    {
        static const proven_byte_t pin[1][32] = { { 1 } };
        proven_tls_options_t o = { 0 };
        o.alloc = proven_heap_allocator();
        o.verify = PROVEN_TLS_VERIFY_PIN_ONLY;
        o.pins = pin; o.pin_count = 1;
        proven_tls_config_t *cfg = NULL;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &cfg) == PROVEN_OK, "a client configuration with the default source", "");
        proven_byte_t buf[32] = { 0 };
        bool filled = false;
        if (proven_tls_config_random(cfg, buf, sizeof buf)) for (proven_size_t i = 0; i < sizeof buf; ++i) filled = filled || buf[i] != 0;
        PROVEN_TEST_ASSERT(filled, "a working source fills the buffer", "");
        proven_tls_config_destroy(cfg);
        g_panics = 0;
        proven_set_panic_handler(count_panic);
        proven_random_set_source(failing_source, NULL);
        proven_tls_config_t *none = NULL;
        const proven_err_t made = proven_tls_config_create(&o, &none);
        static proven_byte_t cert_pem[1024], key_pem[256];
        proven_size_t cert_len = 0, key_len = 0;
        proven_u8str_view_t one[1] = { PROVEN_LIT("box.example.test") };
        const proven_err_t issued = proven_tls_self_signed_(one, 1, TP_NOW - 10, TP_NOW + 1000, NULL, NULL, (proven_mem_mut_t){ cert_pem, sizeof cert_pem }, &cert_len,
                                                            (proven_mem_mut_t){ key_pem, sizeof key_pem }, &key_len);
        proven_random_set_source(NULL, NULL);
        proven_set_panic_handler(NULL);
        PROVEN_TEST_ASSERT(made == PROVEN_ERR_IO && none == NULL, "a configuration over a failing source is not made: PROVEN_ERR_IO", "");
        PROVEN_TEST_ASSERT(issued == PROVEN_ERR_IO, "nor a self-signed identity: PROVEN_ERR_IO", "");
        PROVEN_TEST_ASSERT(g_panics == 0, "and nothing panics", "");
    }
#endif

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a self-signed identity",
        "proven_tls_self_signed_ makes a certificate this library's own reader accepts, for the names and the period asked, and a key that matches it.",
        "Check crypto/src/cert_issue.c.");
    {
        static proven_byte_t cert_pem[1024], key_pem[256], der[1024];
        proven_size_t cert_len = 0, key_len = 0, pos = 0, der_len = 0;
        proven_u8str_view_t names[3] = { PROVEN_LIT("box.example.test"), PROVEN_LIT("192.0.2.7"), PROVEN_LIT("2001:db8::7") }, label;
        PROVEN_TEST_ASSERT(proven_tls_self_signed_(names, 3, TP_NOW - 10, TP_NOW + 1000, test_random, NULL, (proven_mem_mut_t){ cert_pem, sizeof cert_pem }, &cert_len,
                                                  (proven_mem_mut_t){ key_pem, sizeof key_pem }, &key_len) == PROVEN_OK && cert_len > 300 && key_len > 100, "made", "");
        proven_cert_t c;
        PROVEN_TEST_ASSERT(proven_pem_next((proven_mem_view_t){ cert_pem, cert_len }, &pos, &label, (proven_mem_mut_t){ der, sizeof der }, &der_len) == PROVEN_OK &&
                           proven_u8str_view_eq(label, PROVEN_LIT("CERTIFICATE")) && proven_cert_parse((proven_mem_view_t){ der, der_len }, &c) == PROVEN_OK,
            "the certificate is PEM that the strict reader parses", "");
        PROVEN_TEST_ASSERT(c.version == 3 && c.key_kind == PROVEN_CERT_KEY_ED25519 && c.sig_kind == PROVEN_CERT_SIG_ED25519 && !c.is_ca && view_same(c.subject, c.issuer) &&
                           c.not_before == TP_NOW - 10 && c.not_after == TP_NOW + 1000 && (c.key_usage & PROVEN_CERT_KU_DIGITAL_SIGNATURE) &&
                           c.ext_key_usage == (PROVEN_CERT_EKU_SERVER_AUTH | PROVEN_CERT_EKU_CLIENT_AUTH) && !c.unknown_critical,
            "version 3, Ed25519, self-issued, exactly the period asked for, usable by a server and a client", "");
        PROVEN_TEST_ASSERT(proven_cert_matches_host(&c, PROVEN_LIT("box.example.test")) && proven_cert_matches_host(&c, PROVEN_LIT("192.0.2.7")) &&
                           proven_cert_matches_host(&c, PROVEN_LIT("2001:db8:0:0:0:0:0:7")) && !proven_cert_matches_host(&c, PROVEN_LIT("example.test")),
            "it is for the DNS name and the two addresses, and nothing else", "");
        /* The pair works: a server with it, a client that holds the certificate as its anchor. */
        proven_cert_store_t *own = NULL;
        PROVEN_TEST_ASSERT(proven_cert_store_create(g_alloc, &own) == PROVEN_OK && proven_cert_store_add_pem(own, (proven_mem_view_t){ cert_pem, cert_len }, NULL) == PROVEN_OK, "as an anchor", "");
        proven_tls_options_t so = base_options(), co = base_options();
        so.certificate_pem = (proven_mem_view_t){ cert_pem, cert_len }; so.private_key_pem = (proven_mem_view_t){ key_pem, key_len };
        co.anchors = own;
        proven_tls_config_t *sc = NULL, *cc = NULL;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&so, &sc) == PROVEN_OK && proven_tls_config_create(&co, &cc) == PROVEN_OK, "the key is the certificate's, as the config checks", "");
        pair_t p = connect_pair(cc, sc, "192.0.2.7", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p), "and a client that holds the certificate connects to the server that has the key", "");
        close_pair(&p);
        g_now = TP_NOW + 1001;
        p = connect_pair(cc, sc, "192.0.2.7", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_EXPIRED, "one second past its end it has expired", "");
        close_pair(&p);
        g_now = TP_NOW;
        proven_tls_config_destroy(sc); proven_tls_config_destroy(cc); proven_cert_store_destroy(own);

        proven_u8str_view_t empty_name[1] = { { (const proven_byte_t *)"", 0 } };
        PROVEN_TEST_ASSERT(proven_tls_self_signed_(names, 0, 1, 2, test_random, NULL, (proven_mem_mut_t){ cert_pem, sizeof cert_pem }, &cert_len, (proven_mem_mut_t){ key_pem, sizeof key_pem }, &key_len) == PROVEN_ERR_INVALID_ARG &&
                           proven_tls_self_signed_(empty_name, 1, 1, 2, test_random, NULL, (proven_mem_mut_t){ cert_pem, sizeof cert_pem }, &cert_len, (proven_mem_mut_t){ key_pem, sizeof key_pem }, &key_len) == PROVEN_ERR_INVALID_ARG &&
                           proven_tls_self_signed_(names, 3, 5, 5, test_random, NULL, (proven_mem_mut_t){ cert_pem, sizeof cert_pem }, &cert_len, (proven_mem_mut_t){ key_pem, sizeof key_pem }, &key_len) == PROVEN_ERR_INVALID_ARG,
            "no names, an empty name, and an end that is not after the start are PROVEN_ERR_INVALID_ARG", "");
        PROVEN_TEST_ASSERT(proven_tls_self_signed_(names, 3, 1, 2, test_random, NULL, (proven_mem_mut_t){ cert_pem, 100 }, &cert_len, (proven_mem_mut_t){ key_pem, sizeof key_pem }, &key_len) == PROVEN_ERR_OUT_OF_BOUNDS &&
                           proven_tls_self_signed_(names, 3, 1, 2, test_random, NULL, (proven_mem_mut_t){ cert_pem, sizeof cert_pem }, &cert_len, (proven_mem_mut_t){ key_pem, 50 }, &key_len) == PROVEN_ERR_OUT_OF_BOUNDS,
            "a buffer too small for either is PROVEN_ERR_OUT_OF_BOUNDS", "");
        /* Dates on each side of 2050, where the encoding changes. */
        PROVEN_TEST_ASSERT(proven_tls_self_signed_(names, 1, 2524607999LL, 2524608001LL, test_random, NULL, (proven_mem_mut_t){ cert_pem, sizeof cert_pem }, &cert_len, (proven_mem_mut_t){ key_pem, sizeof key_pem }, &key_len) == PROVEN_OK, "a period across 2050", "");
        pos = 0;
        PROVEN_TEST_ASSERT(proven_pem_next((proven_mem_view_t){ cert_pem, cert_len }, &pos, &label, (proven_mem_mut_t){ der, sizeof der }, &der_len) == PROVEN_OK &&
                           proven_cert_parse((proven_mem_view_t){ der, der_len }, &c) == PROVEN_OK && c.not_before == 2524607999LL && c.not_after == 2524608001LL,
            "2049-12-31 23:59:59 and 2050-01-01 00:00:01 come back as written, each in its own time encoding", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a handshake, and data both ways",
        "Each of the three suites with each kind of server key; then data from one byte to several records, in both directions.",
        "Check client_message and server_message in net/src/tls13.c.");
    {
        static const proven_u16 suites[3] = { PROVEN_TLS_AES_128_GCM_SHA256, PROVEN_TLS_AES_256_GCM_SHA384, PROVEN_TLS_CHACHA20_POLY1305_SHA256 };
        proven_tls_config_t *cc = client_config(NULL);
        bool all = true;
        for (int s = 0; s < 3; ++s) {
            for (int k = 0; k < 2; ++k) {
                proven_tls_config_t *sc = server_config(k ? TP_SERVER_ED : TP_SERVER_P256, k ? TP_SERVER_ED_KEY : TP_SERVER_P256_KEY, NULL);
                proven_tls_test_knobs(suites[s], false);
                pair_t p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
                proven_byte_t ck[32], want[32];
                proven_cert_t leaf;
                static proven_byte_t der[1024];
                proven_size_t pos = 0, len = 0;
                proven_u8str_view_t label;
                bool ok = both_up(&p) && proven_tls_cipher_suite(p.c) == suites[s] && proven_tls_cipher_suite(p.s) == suites[s] &&
                          !proven_tls_resumed(p.c) && !proven_tls_resumed(p.s) && proven_tls_alert_sent(p.c) == -1 && proven_tls_alert_received(p.s) == -1;
                ok = ok && proven_pem_next(pem(k ? TP_SERVER_ED : TP_SERVER_P256), &pos, &label, (proven_mem_mut_t){ der, sizeof der }, &len) == PROVEN_OK &&
                     proven_cert_parse((proven_mem_view_t){ der, len }, &leaf) == PROVEN_OK && proven_cert_key_sha256(&leaf, want) == PROVEN_OK &&
                     proven_tls_peer_key_sha256(p.c, ck) && memcmp(ck, want, 32) == 0 && !proven_tls_peer_key_sha256(p.s, ck) &&
                     proven_tls_peer_certificate(p.c).size == 0;
                ok = ok && transfer(p.c, p.s, 1, 1) && transfer(p.s, p.c, 1, 2) && transfer(p.c, p.s, 1000, 3) && transfer(p.s, p.c, 16384, 4) &&
                     transfer(p.c, p.s, 16385, 5) && transfer(p.s, p.c, 100000, 6) && transfer(p.c, p.s, 150000, 7);
                all = all && ok;
                close_pair(&p);
                proven_tls_config_destroy(sc);
            }
        }
        proven_tls_test_knobs(0, false);
        PROVEN_TEST_ASSERT(all, "three suites by two server key types: established, the server's key as the client saw it, and data of 1 to 150,000 bytes each way", "");

        proven_tls_config_t *sc = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, NULL);
        wire_t slow = { .chunk = 1 };
        pair_t p = connect_pair(cc, sc, "example.test", NULL, &slow, &slow);
        PROVEN_TEST_ASSERT(both_up(&p) && transfer(p.c, p.s, 5000, 9), "the same handshake delivered one byte at a time in both directions", "");

        /* Reading and closing. */
        proven_byte_t buf[64];
        PROVEN_TEST_ASSERT(proven_tls_read(p.c, (proven_mem_mut_t){ buf, sizeof buf }).err == PROVEN_ERR_NEED_MORE, "nothing to read is PROVEN_ERR_NEED_MORE", "");
        PROVEN_TEST_ASSERT(proven_tls_write(p.c, (proven_mem_view_t){ (const proven_byte_t *)"last words", 10 }).value == 10 && proven_tls_close(p.c) == PROVEN_OK &&
                           proven_tls_close(p.c) == PROVEN_OK && proven_tls_write(p.c, (proven_mem_view_t){ buf, 1 }).err == PROVEN_ERR_INVALID_STATE,
            "after proven_tls_close nothing more is written, and closing twice is harmless", "");
        pump(p.c, p.s, NULL, NULL);
        proven_result_size_t r = proven_tls_read(p.s, (proven_mem_mut_t){ buf, sizeof buf });
        PROVEN_TEST_ASSERT(r.err == PROVEN_OK && r.value == 10 && memcmp(buf, "last words", 10) == 0, "what was written before the close arrives", "");
        pump(p.c, p.s, NULL, NULL);
        PROVEN_TEST_ASSERT(proven_tls_read(p.s, (proven_mem_mut_t){ buf, sizeof buf }).err == PROVEN_ERR_EOF && g_err_s == PROVEN_OK, "and then the read reports PROVEN_ERR_EOF: a proper close, not a cut", "");
        PROVEN_TEST_ASSERT(transfer(p.s, p.c, 300, 1), "the other direction is still open after one side has closed", "");
        close_pair(&p);

        /* HelloRetryRequest: the server will not use the share the client sent. */
        proven_tls_test_knobs(0, true);
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && transfer(p.c, p.s, 2000, 5) && transfer(p.s, p.c, 2000, 6), "a HelloRetryRequest to P-256, and data over the result", "");
        close_pair(&p);
        p = connect_pair(cc, sc, "example.test", NULL, &slow, &slow);
        PROVEN_TEST_ASSERT(both_up(&p), "the retry delivered a byte at a time", "");
        close_pair(&p);
        proven_tls_test_knobs(0, false);

        /* Key update. */
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_key_update(p.c) == PROVEN_OK && transfer(p.c, p.s, 500, 1) && transfer(p.s, p.c, 500, 2) &&
                           proven_tls_key_update(p.s) == PROVEN_OK && proven_tls_key_update(p.s) == PROVEN_OK && transfer(p.s, p.c, 500, 3) && transfer(p.c, p.s, 500, 4),
            "each side replaces its sending key, twice in a row for one, and data still arrives", "");
        close_pair(&p);
        proven_tls_config_destroy(sc);
        proven_tls_config_destroy(cc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("ALPN",
        "The server chooses, by its own order, among what the client offers; nothing in common ends the handshake.",
        "Check the ALPN handling in server_client_hello and client_encrypted_extensions.");
    {
        proven_u8str_view_t client_list[2] = { PROVEN_LIT("http/1.1"), PROVEN_LIT("h2") }, server_list[2] = { PROVEN_LIT("h2"), PROVEN_LIT("http/1.1") };
        proven_u8str_view_t odd[1] = { PROVEN_LIT("gopher") };
        proven_tls_options_t co = base_options(), so = base_options();
        co.alpn = client_list; co.alpn_count = 2; so.alpn = server_list; so.alpn_count = 2;
        proven_tls_config_t *cc = client_config(&co), *sc = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, &so);
        pair_t p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_u8str_view_eq(proven_tls_alpn(p.c), PROVEN_LIT("h2")) && proven_u8str_view_eq(proven_tls_alpn(p.s), PROVEN_LIT("h2")),
            "both sides report the server's first choice", "");
        close_pair(&p);
        proven_tls_config_destroy(sc);
        so.alpn = odd; so.alpn_count = 1;
        sc = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, &so);
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 120 && g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_received(p.c) == 120 &&
                           !proven_tls_is_established(p.c) && !proven_tls_is_established(p.s),
            "nothing in common: the server sends no_application_protocol and both ends report PROVEN_ERR_PROTOCOL", "");
        close_pair(&p);
        proven_tls_config_destroy(sc);
        sc = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, NULL);
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_alpn(p.c).size == 0 && proven_tls_alpn(p.s).size == 0, "a server with no list agrees on none, and the connection stands", "");
        close_pair(&p);
        proven_tls_config_destroy(sc); proven_tls_config_destroy(cc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a server the client must not believe",
        "Each way verification fails gives its own error, its own fault, and the alert the RFC names; the server learns of it.",
        "Check cert_process and alert_for_fault.");
    {
        proven_tls_config_t *cc = client_config(NULL);
        proven_tls_config_t *sc = server_config(TP_STRANGER, TP_STRANGER_KEY, NULL);
        pair_t p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_UNTRUSTED && proven_tls_peer_fault(p.c) == PROVEN_CERT_FAULT_NO_ISSUER && proven_tls_alert_sent(p.c) == 48 &&
                           g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_received(p.s) == 48 && !proven_tls_is_established(p.c),
            "a certificate under an unknown CA: PROVEN_ERR_UNTRUSTED, unknown_ca, and the server is told", "");
        /* After a failure. */
        proven_byte_t b[8];
        proven_size_t used = 0;
        PROVEN_TEST_ASSERT(proven_tls_feed(p.c, (proven_mem_view_t){ b, 0 }, &used) == PROVEN_ERR_INVALID_STATE &&
                           proven_tls_read(p.c, (proven_mem_mut_t){ b, sizeof b }).err == PROVEN_ERR_INVALID_STATE &&
                           proven_tls_write(p.c, (proven_mem_view_t){ b, 1 }).err == PROVEN_ERR_INVALID_STATE && proven_tls_close(p.c) == PROVEN_ERR_INVALID_STATE,
            "a failure is reported once; afterwards every call is PROVEN_ERR_INVALID_STATE", "");
        close_pair(&p);
        proven_tls_config_destroy(sc);

        sc = server_config(TP_SERVER_OTHER_NAME, TP_SERVER_P256_KEY, NULL);
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_NAME_MISMATCH && proven_tls_peer_fault(p.c) == PROVEN_CERT_FAULT_NAME_MISMATCH && proven_tls_alert_sent(p.c) == 42,
            "a valid certificate for another name: PROVEN_ERR_NAME_MISMATCH, bad_certificate", "");
        close_pair(&p);
        proven_tls_config_destroy(sc);

        sc = server_config(TP_SERVER_EXPIRED, TP_SERVER_P256_KEY, NULL);
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_EXPIRED && proven_tls_alert_sent(p.c) == 45 && proven_tls_alert_received(p.s) == 45, "an expired certificate: PROVEN_ERR_EXPIRED, certificate_expired", "");
        close_pair(&p);
        g_now = 1735689600;                                    /* 2025-01-01: before any of them begins */
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_NOT_YET_VALID, "the clock set before the certificates begin: PROVEN_ERR_NOT_YET_VALID", "");
        close_pair(&p);
        g_now = TP_NOW;
        proven_tls_config_destroy(sc);
        proven_tls_config_destroy(cc);

        /* Pins. */
        sc = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, NULL);
        proven_byte_t pin[2][32];
        static proven_byte_t der[1024];
        proven_size_t pos = 0, len = 0;
        proven_u8str_view_t label;
        proven_cert_t leaf;
        PROVEN_TEST_ASSERT(proven_pem_next(pem(TP_SERVER_P256), &pos, &label, (proven_mem_mut_t){ der, sizeof der }, &len) == PROVEN_OK &&
                           proven_cert_parse((proven_mem_view_t){ der, len }, &leaf) == PROVEN_OK && proven_cert_key_sha256(&leaf, pin[1]) == PROVEN_OK, "the server's pin", "");
        memset(pin[0], 0x5a, 32);
        proven_tls_options_t o = base_options();
        o.verify = PROVEN_TLS_VERIFY_PIN_ONLY; o.pins = (const proven_byte_t (*)[32])pin; o.pin_count = 2;
        cc = client_config(&o);
        proven_tls_conn_t *nameless = NULL;
        PROVEN_TEST_ASSERT(proven_tls_client_create(cc, sv(""), NULL, &nameless) == PROVEN_OK, "with PIN_ONLY no name is needed", "");
        proven_tls_conn_destroy(nameless);
        p = connect_pair(cc, sc, "whatever.invalid", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p), "PIN_ONLY: the key is one of the pins, and neither the name nor the chain is looked at", "");
        close_pair(&p);
        g_now = 2000000000;                                    /* 2033: nor are the dates */
        proven_tls_config_t *sx = server_config(TP_SERVER_EXPIRED, TP_SERVER_P256_KEY, NULL);
        p = connect_pair(cc, sx, "", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p), "nor the dates: the same key in an expired certificate is accepted by its pin", "");
        close_pair(&p);
        g_now = TP_NOW;
        proven_tls_config_destroy(sx);
        proven_tls_config_destroy(cc);
        o.pin_count = 1;                                       /* only the pin that is not the server's */
        cc = client_config(&o);
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_UNTRUSTED && proven_tls_peer_fault(p.c) == PROVEN_CERT_FAULT_PIN_MISMATCH, "a key that is not pinned: PROVEN_ERR_UNTRUSTED with the fault PIN_MISMATCH", "");
        close_pair(&p);
        proven_tls_config_destroy(cc);
        o.verify = PROVEN_TLS_VERIFY_CHAIN; o.anchors = g_anchors;
        cc = client_config(&o);
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_UNTRUSTED && proven_tls_peer_fault(p.c) == PROVEN_CERT_FAULT_PIN_MISMATCH, "with a chain AND pins, a good chain does not excuse an unpinned key", "");
        close_pair(&p);
        proven_tls_config_destroy(cc);
        o.pin_count = 2;
        cc = client_config(&o);
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p), "and with both satisfied the connection stands", "");
        close_pair(&p);
        proven_tls_config_destroy(cc); proven_tls_config_destroy(sc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("client certificates",
        "A server that requires one gets it or refuses; one that only requests lets a client without in.",
        "Check the CertificateRequest path and server_message.");
    {
        proven_tls_options_t so = base_options(), co = base_options();
        so.anchors = g_anchors; so.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUIRE; so.keep_peer_certificate = true;
        co.certificate_pem = pem(TP_CLIENT); co.private_key_pem = pem(TP_CLIENT_KEY);
        proven_tls_config_t *sc = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, &so), *cc = client_config(&co), *plain = client_config(NULL);
        pair_t p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        proven_byte_t k[32];
        proven_cert_t got;
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_peer_key_sha256(p.s, k) && proven_cert_parse(proven_tls_peer_certificate(p.s), &got) == PROVEN_OK &&
                           got.has_ext_key_usage && (got.ext_key_usage & PROVEN_CERT_EKU_CLIENT_AUTH) && transfer(p.c, p.s, 100, 1),
            "required and given: the server holds the client's key hash and, as configured, its certificate", "");
        close_pair(&p);
        p = connect_pair(plain, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_UNTRUSTED && proven_tls_alert_sent(p.s) == 116 && !proven_tls_is_established(p.s), "required and absent: the server refuses with certificate_required", "");
        /* The client finished its side before the server refused; it learns on its next read. */
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_received(p.c) == 116, "and the client is told", "");
        close_pair(&p);
        proven_tls_config_destroy(sc);
        so.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUEST;
        sc = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, &so);
        p = connect_pair(plain, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_peer_key_sha256(p.s, k) && proven_tls_peer_certificate(p.s).size == 0, "requested and absent: the client is let in, and the server knows it presented nothing", "");
        close_pair(&p);
        proven_tls_config_destroy(cc);
        co.certificate_pem = pem(TP_STRANGER); co.private_key_pem = pem(TP_STRANGER_KEY);
        cc = client_config(&co);
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_UNTRUSTED && !proven_tls_is_established(p.s), "a client certificate the server cannot verify is refused even when one was only requested", "");
        close_pair(&p);
        proven_tls_config_destroy(cc); proven_tls_config_destroy(sc); proven_tls_config_destroy(plain);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("RSA keys for this side",
        "A server with an RSA key, in both of its file forms; a client certificate with one; a chain signed with one; and the keys that are refused.",
        "Check cfg_rsa and cfg_match_key in net/src/tls_config.c, and the RSA branch of cv_build in net/src/tls13.c. The signing itself is test_unit_crypto_rsa's business.");
    {
        proven_tls_config_t *bad = NULL;
        PROVEN_TEST_ASSERT(tp_build_rsa(), "RSA identities are made", "");
        proven_tls_config_t *cc = client_config(NULL);
        for (int form = 0; form < 2; ++form) {
            proven_tls_config_t *sc = server_config(TP_SERVER_RSA, form ? TP_SERVER_RSA_KEY_PKCS1 : TP_SERVER_RSA_KEY, NULL);
            pair_t p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && transfer(p.c, p.s, 3000, 5) && transfer(p.s, p.c, 70000, 6),
                form ? "and the same key as an RSA PRIVATE KEY file" : "a server with a 2048-bit RSA key in PKCS #8 completes a handshake and carries data", "");
            close_pair(&p);
            /* The pair is made afresh after 65,536 uses. The count is put just short of that:
             * the signatures before the renewal, the one that renews, and those after are all
             * signatures the client accepts, and the count begins again. */
            if (form == 0) {
                bool renewed = true;
                const proven_u32 before = proven_pkey_test_rsa_uses_(sc->rsa, 65533);
                for (int i = 0; i < 5; ++i) {
                    p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
                    renewed = renewed && both_up(&p) && transfer(p.c, p.s, 100, 9);
                    close_pair(&p);
                }
                const proven_u32 after = proven_pkey_test_rsa_uses_(sc->rsa, 0);
                PROVEN_TEST_ASSERT(before >= 1 && before < 100 && renewed && after == 2,
                    "five handshakes across the renewal of the blinding pair all complete, and the count of uses begins again at the renewal", "");
            }
            /* Every handshake signs with the next blinding pair. */
            bool all = true;
            for (int i = 0; i < 12 && form == 0; ++i) {
                p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
                all = all && both_up(&p);
                close_pair(&p);
            }
            PROVEN_TEST_ASSERT(all, "twelve more handshakes on the same configuration all complete", "");
            if (form == 0) {
                /* Resumption does not sign: the session from an RSA handshake resumes like any other. */
                proven_tls_session_t session;
                memset(&session, 0, sizeof session);
                p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
                PROVEN_TEST_ASSERT(both_up(&p) && transfer(p.s, p.c, 10, 1), "a session is taken from an RSA handshake", "");
                close_pair(&p);
                p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
                PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.c) && proven_tls_resumed(p.s), "and resumed", "");
                close_pair(&p);
            }
            proven_tls_config_destroy(sc);
        }

        /* Keys that do not belong, or are not acceptable. */
        proven_tls_options_t o = base_options();
        o.certificate_pem = pem(TP_SERVER_RSA); o.private_key_pem = pem(TP_SERVER_P256_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &bad) == PROVEN_ERR_INVALID_STATE, "an RSA certificate with a P-256 key is PROVEN_ERR_INVALID_STATE", "");
        o.certificate_pem = pem(TP_SERVER_P256); o.private_key_pem = pem(TP_SERVER_RSA_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &bad) == PROVEN_ERR_INVALID_STATE, "and a P-256 certificate with an RSA key", "");
        o.certificate_pem = pem(TP_CLIENT_RSA); o.private_key_pem = pem(TP_SERVER_RSA_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &bad) == PROVEN_ERR_INVALID_STATE, "and an RSA certificate with another RSA key", "");
        o.certificate_pem = pem(TP_CLIENT_RSA); o.private_key_pem = pem(TP_CLIENT_RSA_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &bad) == PROVEN_ERR_INVALID_FORMAT, "a 1024-bit RSA key is refused: PROVEN_ERR_INVALID_FORMAT", "");

        /* An id-RSASSA-PSS certificate (RFC 4055; D-61): its key goes with rsa_pss_pss_* only.
         * This side signs with rsa_pss_rsae_*, so it refuses one for itself; a peer with one -
         * the test's server, let hold it and label its signatures by an internal call - is
         * believed under rsa_pss_pss_sha256 and refused under rsa_pss_rsae_sha256, in TLS 1.3,
         * 1.2 and 1.0; an rsaEncryption key labelled rsa_pss_pss_* is refused as well. */
        o.certificate_pem = pem(TP_SERVER_RSA_PSS); o.private_key_pem = pem(TP_SERVER_RSA_KEY);
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &bad) == PROVEN_ERR_UNSUPPORTED, "an id-RSASSA-PSS certificate for this side is PROVEN_ERR_UNSUPPORTED", "");
        {
            proven_tls_options_t o12 = base_options(), l10 = base_options();
            o12.max_version = PROVEN_TLS_VERSION_1_2;
            l10.legacy = PROVEN_TLS_LEGACY_CBC | PROVEN_TLS_LEGACY_DHE; l10.min_version = l10.max_version = PROVEN_TLS_VERSION_1_0;
            proven_tls_config_t *c12 = client_config(&o12), *c10 = client_config(&l10);
            proven_tls_test_pss_cert_(true);
            proven_tls_config_t *pss = server_config(TP_SERVER_RSA_PSS, TP_SERVER_RSA_KEY, NULL), *pss10 = server_config(TP_SERVER_RSA_PSS, TP_SERVER_RSA_KEY, &l10);
            proven_tls_test_pss_cert_(false);
            proven_tls_config_t *rsae = server_config(TP_SERVER_RSA, TP_SERVER_RSA_KEY, NULL);
            bool believed = true, refused = true;
            for (int v = 0; v < 2; ++v) {
                proven_tls_config_t *client = v ? c12 : cc;
                proven_tls_test_pss_label_(true);
                pair_t q = connect_pair(client, pss, "example.test", NULL, NULL, NULL);
                believed = believed && both_up(&q) && transfer(q.s, q.c, 100, 3);
                close_pair(&q);
                q = connect_pair(client, rsae, "example.test", NULL, NULL, NULL);
                refused = refused && !proven_tls_is_established(q.c) && g_err_c == PROVEN_ERR_PROTOCOL;
                close_pair(&q);
                proven_tls_test_pss_label_(false);
                q = connect_pair(client, pss, "example.test", NULL, NULL, NULL);
                refused = refused && !proven_tls_is_established(q.c) && g_err_c == PROVEN_ERR_PROTOCOL;
                close_pair(&q);
            }
            proven_tls_test_only_suite12(0x0033);
            pair_t q = connect_pair(c10, pss10, "example.test", NULL, NULL, NULL);
            proven_tls_test_only_suite12(0);
            refused = refused && !proven_tls_is_established(q.c) && g_err_c == PROVEN_ERR_PROTOCOL;
            close_pair(&q);
            PROVEN_TEST_ASSERT(believed, "a peer's id-RSASSA-PSS key with rsa_pss_pss_sha256: believed in TLS 1.3 and 1.2", "");
            PROVEN_TEST_ASSERT(refused, "and refused with rsa_pss_rsae_sha256 and in TLS 1.0, as an rsaEncryption key with rsa_pss_pss_sha256 is: PROVEN_ERR_PROTOCOL", "");
            proven_tls_config_destroy(pss); proven_tls_config_destroy(pss10); proven_tls_config_destroy(rsae);
            proven_tls_config_destroy(c12); proven_tls_config_destroy(c10);
        }

        /* With the size limit lowered for the test: an RSA client certificate, and a chain signed with RSA. */
        proven_crypto_rsa_test_min_bits(1024);
        {
            proven_tls_options_t so = base_options(), co = base_options();
            so.anchors = g_anchors; so.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUIRE; so.keep_peer_certificate = true;
            co.certificate_pem = pem(TP_CLIENT_RSA); co.private_key_pem = pem(TP_CLIENT_RSA_KEY);
            proven_tls_config_t *sc = server_config(TP_SERVER_RSA, TP_SERVER_RSA_KEY, &so), *rc = client_config(&co);
            pair_t p = connect_pair(rc, sc, "example.test", NULL, NULL, NULL);
            proven_cert_t got;
            PROVEN_TEST_ASSERT(both_up(&p) && proven_cert_parse(proven_tls_peer_certificate(p.s), &got) == PROVEN_OK && got.key_kind == PROVEN_CERT_KEY_RSA && transfer(p.c, p.s, 100, 2),
                "RSA on both sides: the server signs with its key and accepts the client's RSA certificate", "");
            close_pair(&p);
            proven_tls_config_destroy(sc); proven_tls_config_destroy(rc);

            proven_cert_store_t *rsa_anchors = NULL;
            PROVEN_TEST_ASSERT(proven_cert_store_create(g_alloc, &rsa_anchors) == PROVEN_OK && proven_cert_store_add_pem(rsa_anchors, pem(TP_RSA_CA), NULL) == PROVEN_OK, "the RSA authority as an anchor", "");
            proven_tls_options_t ro = base_options();
            ro.anchors = rsa_anchors;
            proven_tls_config_t *by_rsa = server_config(TP_SERVER_RSA_BY_RSA, TP_SERVER_RSA_KEY, NULL), *believer = client_config(&ro);
            p = connect_pair(believer, by_rsa, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p), "a certificate the test's issuer signed with RSA is verified by the client: the issuing signature is a real one", "");
            close_pair(&p);
            p = connect_pair(cc, by_rsa, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_UNTRUSTED && !proven_tls_is_established(p.c), "and a client that trusts only the other authority refuses it", "");
            close_pair(&p);
            proven_tls_config_destroy(by_rsa); proven_tls_config_destroy(believer);
            proven_cert_store_destroy(rsa_anchors);
        }
        proven_crypto_rsa_test_min_bits(0);
        proven_tls_config_destroy(cc);
    }

    PROVEN_TEST_SECTION("TLS 1.2",
        "The six suites with each kind of server key; which version two configurations agree on; the extended master secret, the downgrade mark and ChangeCipherSpec, each refused where it must be; renegotiation declined; client certificates; tickets.",
        "Check the TLS 1.2 part of net/src/tls13.c: client12_server_hello, server12_client_hello, record_process12. Its key derivation and records are test_unit_tls12_keys's business.");
    {
        proven_tls_options_t o12 = base_options(), o13 = base_options();
        o12.max_version = PROVEN_TLS_VERSION_1_2;
        o13.min_version = PROVEN_TLS_VERSION_1_3;
        proven_tls_config_t *c_any = client_config(NULL), *c_12 = client_config(&o12), *c_13 = client_config(&o13);
        proven_tls_config_t *s_any = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, NULL), *s_12 = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &o12),
                            *s_13 = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &o13);

        /* A key of TLS 1.2 cannot be replaced: at 2^24 records this side writes no more (D-59). The
         * count is put there by hand, on both sides, for each kind of record protection. */
        {
            static const proven_u16 kinds[2] = { 0xc02b, 0xcca9 };
            bool limit = true;
            for (int k = 0; k < 2; ++k) {
                proven_tls_test_only_suite12(kinds[k]);
                pair_t p = connect_pair(c_12, s_12, "example.test", NULL, NULL, NULL);
                proven_tls_test_only_suite12(0);
                limit = limit && both_up(&p) && proven_tls_cipher_suite(p.c) == kinds[k];
                proven_tls_test_records_(p.c, p.s, ((proven_u64)1 << 24) - 2);
                limit = limit && transfer(p.c, p.s, 10, 3) && transfer(p.c, p.s, 10, 4);       /* the last two records there are */
                proven_result_size_t w = proven_tls_write(p.c, (proven_mem_view_t){ .ptr = (const proven_byte_t *)"x", .size = 1 });
                limit = limit && w.err == PROVEN_ERR_OVERFLOW && w.value == 0 && proven_tls_pending_output(p.c).size == 0;
                limit = limit && transfer(p.s, p.c, 500, 5);                                   /* the other direction has its own count */
                close_pair(&p);
            }
            PROVEN_TEST_ASSERT(limit, "TLS 1.2: records 2^24 - 1 and 2^24 are written and read, the next write is PROVEN_ERR_OVERFLOW with nothing queued, and the other direction goes on", "");
        }

        /* Every suite, every kind of key. */
        static const proven_u16 order13[3] = { PROVEN_TLS_AES_128_GCM_SHA256, PROVEN_TLS_AES_256_GCM_SHA384, PROVEN_TLS_CHACHA20_POLY1305_SHA256 };
        static const proven_u16 ec_suites[3] = { 0xc02b, 0xc02c, 0xcca9 }, rsa_suites[3] = { 0xc02f, 0xc030, 0xcca8 };
        bool all = true;
        for (int k = 0; k < 3; ++k) {
            proven_tls_config_t *sc = k == 0 ? server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &o12) : k == 1 ? server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, &o12)
                                                                                                           : server_config(TP_SERVER_RSA, TP_SERVER_RSA_KEY, &o12);
            for (int su = 0; su < 3; ++su) {
                proven_tls_test_knobs(order13[su], false);
                pair_t p = connect_pair(c_any, sc, "example.test", NULL, NULL, NULL);
                proven_u16 want = k == 2 ? rsa_suites[su] : ec_suites[su];
                proven_byte_t key[32];
                bool ok = both_up(&p) && proven_tls_version(p.c) == PROVEN_TLS_VERSION_1_2 && proven_tls_version(p.s) == PROVEN_TLS_VERSION_1_2 &&
                          proven_tls_cipher_suite(p.c) == want && proven_tls_cipher_suite(p.s) == want && proven_tls_peer_key_sha256(p.c, key) && !proven_tls_resumed(p.c);
                ok = ok && transfer(p.c, p.s, 1, 1) && transfer(p.s, p.c, 1, 2) && transfer(p.c, p.s, 16384, 3) && transfer(p.s, p.c, 16385, 4) && transfer(p.c, p.s, 100000, 5) && transfer(p.s, p.c, 150000, 6);
                ok = ok && proven_tls_key_update(p.c) == PROVEN_ERR_UNSUPPORTED;
                all = all && ok;
                close_pair(&p);
            }
            proven_tls_config_destroy(sc);
        }
        proven_tls_test_knobs(0, false);
        PROVEN_TEST_ASSERT(all, "three ciphers by three kinds of server key: TLS 1.2 established with the suite for that key, the server's key seen, data of 1 to 150,000 bytes each way, and no key update", "");
        {
            /* P-256 for the key exchange when the server will not take X25519, and a byte at a time. */
            proven_tls_test_knobs(0, true);
            wire_t slow = { .chunk = 1, .flip_at = -1 };
            pair_t p = connect_pair(c_any, s_12, "example.test", NULL, &slow, &slow);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_version(p.c) == PROVEN_TLS_VERSION_1_2 && transfer(p.c, p.s, 3000, 9), "the key exchange on P-256, with every record delivered a byte at a time", "");
            close_pair(&p);
            proven_tls_test_knobs(0, false);
        }

        /* Which version. */
        pair_t p = connect_pair(c_any, s_any, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_version(p.c) == PROVEN_TLS_VERSION_1_3 && proven_tls_version(p.s) == PROVEN_TLS_VERSION_1_3, "two default configurations agree on TLS 1.3", "");
        close_pair(&p);
        p = connect_pair(c_12, s_any, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_version(p.c) == PROVEN_TLS_VERSION_1_2 && proven_tls_version(p.s) == PROVEN_TLS_VERSION_1_2, "a client limited to 1.2 gets 1.2 from a default server", "");
        close_pair(&p);
        p = connect_pair(c_13, s_any, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_version(p.s) == PROVEN_TLS_VERSION_1_3, "a client that insists on 1.3 gets it", "");
        close_pair(&p);
        p = connect_pair(c_12, s_13, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 70 && g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_received(p.c) == 70 && proven_tls_version(p.c) == 0,
            "a 1.2 client and a server that insists on 1.3: protocol_version, and no version was agreed", "");
        close_pair(&p);
        p = connect_pair(c_13, s_12, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(!both_up(&p) && g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 70, "a client that insists on 1.3 and a server limited to 1.2: refused by the server", "");
        close_pair(&p);
        {
            proven_tls_options_t bad = base_options();
            proven_tls_config_t *none = NULL;
            bad.anchors = g_anchors; bad.min_version = PROVEN_TLS_VERSION_1_3; bad.max_version = PROVEN_TLS_VERSION_1_2;
            PROVEN_TEST_ASSERT(proven_tls_config_create(&bad, &none) == PROVEN_ERR_INVALID_ARG, "a minimum above the maximum is PROVEN_ERR_INVALID_ARG", "");
            bad.min_version = 0x0302; bad.max_version = 0;
            PROVEN_TEST_ASSERT(proven_tls_config_create(&bad, &none) == PROVEN_ERR_INVALID_ARG, "and so is a version that is neither 1.2 nor 1.3", "");
        }

        /* The three things a TLS 1.2 handshake is refused for. */
        proven_tls_test_knobs12(1);
        p = connect_pair(c_any, s_any, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.c) == 47 && !proven_tls_is_established(p.c),
            "a server that could have spoken 1.3 and answers 1.2 marks its random, and a client that offered 1.3 refuses: illegal_parameter", "");
        close_pair(&p);
        p = connect_pair(c_12, s_any, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p), "the same mark means nothing to a client that never offered 1.3", "");
        close_pair(&p);
        proven_tls_test_knobs12(2);
        p = connect_pair(c_12, s_12, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 40, "a client without the extended master secret is refused by the server: handshake_failure", "");
        close_pair(&p);
        proven_tls_test_knobs12(4);
        p = connect_pair(c_12, s_12, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.c) == 40, "and a server that does not answer it, by the client", "");
        close_pair(&p);
        proven_tls_test_knobs12(8);
        p = connect_pair(c_12, s_any, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 86 && proven_tls_alert_received(p.c) == 86,
            "a 1.2 hello that says it is a fallback, to a server that speaks 1.3: inappropriate_fallback", "");
        close_pair(&p);
        p = connect_pair(c_12, s_12, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p), "the same hello to a server whose best is 1.2 is in order", "");
        close_pair(&p);
        /* RFC-0068 A-11: renegotiation_info answered only when it was asked for (RFC 5746 3.6). */
        proven_tls_test_knobs12(0);
        p = connect_pair(c_12, s_12, "example.test", NULL, NULL, NULL);
        const bool echoed = both_up(&p) && proven_tls_test_reneg_seen12();
        close_pair(&p);
        proven_tls_test_knobs12(1024);
        p = connect_pair(c_12, s_12, "example.test", NULL, NULL, NULL);
        const bool left_out = both_up(&p) && !proven_tls_test_reneg_seen12();
        close_pair(&p);
        proven_tls_test_knobs12(1024 | 2048);
        p = connect_pair(c_12, s_12, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(echoed && left_out && both_up(&p) && proven_tls_test_reneg_seen12(),
            "the server answers renegotiation_info to a client that sent it or TLS_EMPTY_RENEGOTIATION_INFO_SCSV, and leaves it out for one that sent neither", "");
        close_pair(&p);
        proven_tls_test_knobs12(0);
        {
            /* ChangeCipherSpec where none is due. The server's first flight is four records:
             * ServerHello, Certificate, ServerKeyExchange, ServerHelloDone. */
            static const proven_byte_t ccs[6] = { 20, 3, 3, 0, 1, 1 };
            proven_tls_conn_t *c = NULL, *sv_ = NULL;
            proven_size_t used = 0;
            PROVEN_TEST_ASSERT(proven_tls_client_create(c_12, sv("example.test"), NULL, &c) == PROVEN_OK && proven_tls_server_create(s_12, &sv_) == PROVEN_OK, "a client and a server", "");
            static proven_byte_t kept_hello[2048];
            proven_mem_view_t out = proven_tls_pending_output(c);
            proven_mem_view_t hello = { kept_hello, out.size < sizeof kept_hello ? out.size : 0 };
            memcpy(kept_hello, out.ptr, hello.size);
            proven_tls_output_sent(c, out.size);
            PROVEN_TEST_ASSERT(hello.size > 0 && proven_tls_feed(sv_, hello, &used) == PROVEN_OK && used == hello.size, "the server has the ClientHello", "");
            PROVEN_TEST_ASSERT(proven_tls_feed(sv_, (proven_mem_view_t){ ccs, 6 }, &used) == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(sv_) == 10,
                "a ChangeCipherSpec before the client's key exchange is refused by the server: unexpected_message", "");
            proven_tls_conn_destroy(sv_);
            PROVEN_TEST_ASSERT(proven_tls_server_create(s_12, &sv_) == PROVEN_OK && proven_tls_feed(sv_, hello, &used) == PROVEN_OK, "another server, as far", "");
            proven_mem_view_t flight = proven_tls_pending_output(sv_);
            proven_size_t first = 5 + ((proven_size_t)flight.ptr[3] << 8 | flight.ptr[4]);
            PROVEN_TEST_ASSERT(flight.size > first && proven_tls_feed(c, (proven_mem_view_t){ flight.ptr, first }, &used) == PROVEN_OK && proven_tls_version(c) == PROVEN_TLS_VERSION_1_2,
                "the client has the ServerHello, and knows the version", "");
            PROVEN_TEST_ASSERT(proven_tls_feed(c, (proven_mem_view_t){ ccs, 6 }, &used) == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(c) == 10,
                "a ChangeCipherSpec in place of the server's certificate is refused by the client", "");
            proven_tls_conn_destroy(c); proven_tls_conn_destroy(sv_);
        }

        /* Renegotiation is declined, and the connection goes on. */
        p = connect_pair(c_12, s_12, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_test_send_handshake(p.s, 0), "a server asks its client to start again (HelloRequest)", "");
        pump(p.c, p.s, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_OK && g_err_s == PROVEN_OK && both_up(&p) && transfer(p.c, p.s, 500, 1) && transfer(p.s, p.c, 500, 2),
            "the client declines with a warning, and data still flows both ways", "");
        PROVEN_TEST_ASSERT(proven_tls_test_send_handshake(p.c, 1), "a client starts again by itself (a second ClientHello)", "");
        pump(p.c, p.s, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_OK && g_err_s == PROVEN_OK && both_up(&p) && transfer(p.c, p.s, 500, 3), "the server declines the same way", "");
        bool tolerated = true;
        for (int i = 0; i < 40 && g_err_c == PROVEN_OK; ++i) { tolerated = proven_tls_test_send_handshake(p.s, 0); pump(p.c, p.s, NULL, NULL); }
        PROVEN_TEST_ASSERT(tolerated && g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.c) == 10, "a peer that keeps asking is given up on", "");
        close_pair(&p);

        /* Client certificates. */
        {
            proven_tls_options_t so = o12, co = base_options(), ro = o12;
            so.anchors = g_anchors; so.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUIRE;
            ro.anchors = g_anchors; ro.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUEST;
            co.certificate_pem = pem(TP_CLIENT); co.private_key_pem = pem(TP_CLIENT_KEY);
            proven_tls_config_t *require = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &so), *request = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, &ro), *with = client_config(&co);
            proven_byte_t key[32];
            p = connect_pair(with, require, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_version(p.s) == PROVEN_TLS_VERSION_1_2 && proven_tls_peer_key_sha256(p.s, key) && transfer(p.c, p.s, 100, 1),
                "a client certificate required and given: the server holds the client's key hash", "");
            close_pair(&p);
            p = connect_pair(c_any, require, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_UNTRUSTED && proven_tls_alert_sent(p.s) == 40 && !proven_tls_is_established(p.s), "required and absent: the server refuses, with handshake_failure - TLS 1.2 has no better word", "");
            close_pair(&p);
            p = connect_pair(c_any, request, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_peer_key_sha256(p.s, key), "requested and absent: the client is let in, unidentified", "");
            close_pair(&p);
            proven_tls_options_t eo = base_options();
            eo.certificate_pem = pem(TP_SERVER_ED); eo.private_key_pem = pem(TP_SERVER_ED_KEY);
            proven_tls_config_t *ed_client = client_config(&eo);
            p = connect_pair(ed_client, request, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_peer_key_sha256(p.s, key), "a client whose key is Ed25519 presents no certificate in TLS 1.2, and is let in where one is only requested", "");
            close_pair(&p);
            proven_crypto_rsa_test_min_bits(1024);
            proven_tls_options_t rco = base_options();
            rco.certificate_pem = pem(TP_CLIENT_RSA); rco.private_key_pem = pem(TP_CLIENT_RSA_KEY);
            proven_tls_config_t *rsa_client = client_config(&rco);
            p = connect_pair(rsa_client, require, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_peer_key_sha256(p.s, key), "an RSA client certificate is accepted", "");
            close_pair(&p);
            proven_crypto_rsa_test_min_bits(0);
            proven_tls_config_destroy(require); proven_tls_config_destroy(request); proven_tls_config_destroy(with); proven_tls_config_destroy(ed_client); proven_tls_config_destroy(rsa_client);
        }

        /* Tickets. */
        {
            proven_tls_session_t session;
            memset(&session, 0, sizeof session);
            p = connect_pair(c_12, s_12, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c) && transfer(p.s, p.c, 10, 1), "a first 1.2 connection leaves a session", "");
            close_pair(&p);
            p = connect_pair(c_12, s_12, "example.test", &session, NULL, NULL);
            proven_byte_t key[32];
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.c) && proven_tls_resumed(p.s) && proven_tls_version(p.c) == PROVEN_TLS_VERSION_1_2 &&
                               proven_tls_peer_key_sha256(p.c, key) && transfer(p.c, p.s, 2000, 2) && transfer(p.s, p.c, 2000, 3),
                "the second resumes it: no certificate is sent, the server's key is the one remembered, and data flows", "");
            close_pair(&p);
            p = connect_pair(c_any, s_any, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_version(p.c) == PROVEN_TLS_VERSION_1_3 && !proven_tls_resumed(p.s), "a 1.2 session is not offered to, or honoured by, a 1.3 handshake", "");
            close_pair(&p);
            /* That 1.3 connection left a 1.3 session in the same place. */
            p = connect_pair(c_12, s_12, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c) && !proven_tls_resumed(p.s), "and a 1.3 session is not resumed by a 1.2 handshake", "");
            close_pair(&p);
            p = connect_pair(c_12, s_12, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.c), "which left a 1.2 one again", "");
            close_pair(&p);
            p = connect_pair(c_12, s_12, "elsewhere.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(!proven_tls_resumed(p.s), "a session is offered only to the name it was made with", "");
            close_pair(&p);
            proven_i64 kept = g_now;
            memset(&session, 0, sizeof session);
            p = connect_pair(c_12, s_12, "example.test", &session, NULL, NULL);
            close_pair(&p);
            g_now = kept + 3 * 3600;
            p = connect_pair(c_12, s_12, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c), "three hours on, past the ticket's lifetime, it is not offered", "");
            close_pair(&p);
            g_now = kept;
            proven_tls_options_t nr = o12;
            nr.no_resumption = true;
            proven_tls_config_t *s_nr = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &nr);
            memset(&session, 0, sizeof session);
            p = connect_pair(c_12, s_nr, "example.test", &session, NULL, NULL);
            close_pair(&p);
            p = connect_pair(c_12, s_nr, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c), "a server with resumption off gives no ticket", "");
            close_pair(&p);
            /* A ticket from another server's keys is just not a ticket. */
            proven_tls_config_t *s_other = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &o12);
            memset(&session, 0, sizeof session);
            p = connect_pair(c_12, s_12, "example.test", &session, NULL, NULL);
            close_pair(&p);
            p = connect_pair(c_12, s_other, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c) && !proven_tls_resumed(p.s), "a ticket sealed by another server's keys leads to a full handshake", "");
            close_pair(&p);
            proven_tls_config_destroy(s_nr); proven_tls_config_destroy(s_other);
        }

        /* A changed bit anywhere in a 1.2 handshake. */
        {
            long total_cs = 0, total_sc = 0;
            wire_t count_cs = { .counter = &total_cs, .flip_at = -1 }, count_sc = { .counter = &total_sc, .flip_at = -1 };
            g_rng = 0x9e3779b97f4a7c15ull;
            p = connect_pair(c_12, s_12, "example.test", NULL, &count_cs, &count_sc);
            PROVEN_TEST_ASSERT(both_up(&p) && total_cs > 200 && total_sc > 500, "a clean 1.2 handshake, to learn how many bytes each side sends", "");
            close_pair(&p);
            long survived = 0, tried = 0;
            for (int dir = 0; dir < 2; ++dir) {
                long total = dir ? total_sc : total_cs;
                for (long at = 0; at < total; at += 5) {
                    long n_cs = 0, n_sc = 0;
                    wire_t w_cs = { .counter = &n_cs, .flip_at = dir == 0 ? at : -1 }, w_sc = { .counter = &n_sc, .flip_at = dir == 1 ? at : -1 };
                    g_rng = 0x9e3779b97f4a7c15ull;
                    p = connect_pair(c_12, s_12, "example.test", NULL, &w_cs, &w_sc);
                    tried++;
                    if (both_up(&p)) survived++;
                    close_pair(&p);
                }
            }
            fprintf(stderr, "[PROVEN][TEST][INFO] TLS 1.2: %ld single-bit changes tried, %ld left both sides established\n", tried, survived);
            PROVEN_TEST_ASSERT(tried > 150 && survived <= 6, "a changed bit in a 1.2 handshake leaves at most the unauthenticated record-version bytes unnoticed", "");
        }
        proven_tls_config_destroy(c_any); proven_tls_config_destroy(c_12); proven_tls_config_destroy(c_13);
        proven_tls_config_destroy(s_any); proven_tls_config_destroy(s_12); proven_tls_config_destroy(s_13);
    }

    PROVEN_TEST_SECTION("the legacy set",
        "What a configuration must ask for by name: CBC suites, key exchange by RSA and by finite-field Diffie-Hellman, TLS 1.0 and 1.1, and a peer without the extended master secret. Each works when asked for, is refused when not, and fails the way it should.",
        "Check the legacy branches of client12_server_hello, server12_client_hello, client12_flight and record_process12 in net/src/tls13.c. The pieces underneath are test_unit_tls_legacy's business.");
    {
        const proven_u32 ALL = PROVEN_TLS_LEGACY_CBC | PROVEN_TLS_LEGACY_RSA_KEY_EXCHANGE | PROVEN_TLS_LEGACY_DHE;
        static const proven_u16 VERS[3] = { PROVEN_TLS_VERSION_1_2, PROVEN_TLS_VERSION_1_1, PROVEN_TLS_VERSION_1_0 };
        proven_tls_options_t lo = base_options();
        lo.legacy = ALL; lo.min_version = PROVEN_TLS_VERSION_1_0; lo.max_version = PROVEN_TLS_VERSION_1_2;
        /* Servers allow all of it but RSA key exchange, which is a client's (v0.78.0). */
        proven_tls_options_t lso = lo;
        lso.legacy = ALL & ~PROVEN_TLS_LEGACY_RSA_KEY_EXCHANGE;
        proven_tls_config_t *l_rsa = server_config(TP_SERVER_RSA, TP_SERVER_RSA_KEY, &lso), *l_ec = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &lso),
                            *l_ed = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, &lso);
        proven_tls_config_t *l_client[3];
        for (int v = 0; v < 3; ++v) { proven_tls_options_t co = lo; co.max_version = VERS[v]; l_client[v] = client_config(&co); }
        /* RSA key exchange is a client's (v0.78.0): a server over a configuration that names it
         * is refused, a client is made. This library has no server for it: the client's side of
         * it is checked against other implementations (RFC-0011's oracle), and its encryption in
         * test_unit_tls_legacy. */
        {
            proven_tls_config_t *k_rsa = server_config(TP_SERVER_RSA, TP_SERVER_RSA_KEY, &lo), *k_ec = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &lo);
            proven_tls_conn_t *refused = NULL, *client = NULL;
            PROVEN_TEST_ASSERT(proven_tls_server_create(k_rsa, &refused) == PROVEN_ERR_INVALID_ARG && refused == NULL &&
                               proven_tls_server_create(k_ec, &refused) == PROVEN_ERR_INVALID_ARG && refused == NULL,
                               "a server over a configuration with RSA key exchange is refused", "");
            PROVEN_TEST_ASSERT(proven_tls_client_create(l_client[0], sv("localhost"), NULL, &client) == PROVEN_OK, "and a client over one is made", "");
            proven_tls_conn_destroy(client);
            proven_tls_config_destroy(k_rsa); proven_tls_config_destroy(k_ec);
        }
        /* The twenty-one suites: its number, whether the server's key is RSA, whether it is CBC,
         * and whether its MAC is SHA-1 - which is what TLS 1.0 and 1.1 can use. Bit 2 of `bits`
         * is RSA key exchange: those six have no server here, and are left out of what needs one. */
        static const struct { proven_u16 id; bool rsa, cbc, sha1; proven_u32 bits; } L[21] = {
            { 0x009e, true, false, false, 4 }, { 0x009f, true, false, false, 4 }, { 0xccaa, true, false, false, 4 },
            { 0xc024, false, true, false, 1 }, { 0xc028, true, true, false, 1 }, { 0xc023, false, true, false, 1 }, { 0xc027, true, true, false, 1 }, { 0xc009, false, true, true, 1 }, { 0xc013, true, true, true, 1 },
            { 0xc00a, false, true, true, 1 }, { 0xc014, true, true, true, 1 },
            { 0x0067, true, true, false, 5 }, { 0x006b, true, true, false, 5 }, { 0x0033, true, true, true, 5 }, { 0x0039, true, true, true, 5 },
            { 0x009c, true, false, false, 2 }, { 0x009d, true, false, false, 2 }, { 0x003c, true, true, false, 3 }, { 0x003d, true, true, false, 3 },
            { 0x002f, true, true, true, 3 }, { 0x0035, true, true, true, 3 },
        };
        int made = 0;
        bool all = true;
        for (int v = 0; v < 3; ++v) {
            for (int i = 0; i < 21; ++i) {
                if ((v > 0 && !L[i].sha1) || (L[i].bits & PROVEN_TLS_LEGACY_RSA_KEY_EXCHANGE)) continue;
                for (int mte = 0; mte < (L[i].cbc ? 2 : 1); ++mte) {
                    proven_tls_test_only_suite12(L[i].id);
                    proven_tls_test_knobs12(mte ? 32u : 0u);
                    pair_t p = connect_pair(l_client[v], L[i].rsa ? l_rsa : l_ec, "example.test", NULL, NULL, NULL);
                    bool ok = both_up(&p) && proven_tls_version(p.c) == VERS[v] && proven_tls_version(p.s) == VERS[v] && proven_tls_cipher_suite(p.c) == L[i].id &&
                              proven_tls_cipher_suite(p.s) == L[i].id && transfer(p.c, p.s, 1, 1) && transfer(p.s, p.c, 1, 2) && transfer(p.c, p.s, 16384, 3) &&
                              transfer(p.s, p.c, 20000, 4) && proven_tls_key_update(p.c) == PROVEN_ERR_UNSUPPORTED;
                    if (!ok) fprintf(stderr, "legacy: suite %04x in version %04x (%s) failed: client %d server %d\n", L[i].id, VERS[v], mte ? "MAC then encrypt" : "as agreed", (int)g_err_c, (int)g_err_s);
                    all = all && ok;
                    made++;
                    close_pair(&p);
                }
            }
        }
        proven_tls_test_knobs12(0);
        PROVEN_TEST_ASSERT(all && made == 27 + 12 + 12, "the fifteen suites without RSA key exchange in TLS 1.2 and the six of them with a SHA-1 MAC in 1.1 and 1.0, the CBC ones with and without encrypt_then_mac: each agreed, and data of 1 to 20,000 bytes each way", "");
        {
            /* An Ed25519 key serves the ECDSA suites of 1.2, and nothing older. */
            proven_tls_test_only_suite12(0xc023);
            pair_t p = connect_pair(l_client[0], l_ed, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_cipher_suite(p.s) == 0xc023 && transfer(p.c, p.s, 500, 1), "an Ed25519 server key with a CBC suite in TLS 1.2", "");
            close_pair(&p);
            proven_tls_test_only_suite12(0);
            p = connect_pair(l_client[1], l_ed, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 40, "and refused to a client that speaks nothing newer than 1.1: those versions cannot carry its signature", "");
            close_pair(&p);
        }

        /* Asked for by name, or not at all. */
        {
            proven_tls_options_t bad = base_options();
            proven_tls_config_t *none = NULL;
            bad.anchors = g_anchors; bad.min_version = PROVEN_TLS_VERSION_1_0;
            PROVEN_TEST_ASSERT(proven_tls_config_create(&bad, &none) == PROVEN_ERR_INVALID_ARG, "a minimum below 1.2 without the CBC bit is PROVEN_ERR_INVALID_ARG: those versions have nothing else", "");
            bad.min_version = 0; bad.legacy = 16;
            PROVEN_TEST_ASSERT(proven_tls_config_create(&bad, &none) == PROVEN_ERR_INVALID_ARG, "and so is a legacy bit that does not exist", "");
            bad.legacy = PROVEN_TLS_LEGACY_CBC; bad.min_version = 0x0300;
            PROVEN_TEST_ASSERT(proven_tls_config_create(&bad, &none) == PROVEN_ERR_INVALID_ARG, "and SSL 3.0", "");
        }
        bool refused_by_server = true, refused_by_client = true;
        proven_tls_config_t *plain_rsa = server_config(TP_SERVER_RSA, TP_SERVER_RSA_KEY, NULL), *plain_ec = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, NULL);
        proven_tls_config_t *plain_client = client_config(NULL);
        for (int i = 0; i < 21; ++i) {
            /* A client that asks for the suite, to a default server. */
            proven_tls_test_only_suite12(L[i].id);
            pair_t p = connect_pair(l_client[0], L[i].rsa ? plain_rsa : plain_ec, "example.test", NULL, NULL, NULL);
            refused_by_server = refused_by_server && g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 40;
            close_pair(&p);
            /* A default client made (by the test) to offer it, to a server that would take it:
             * the client must refuse the answer it did not really ask for. (No server here takes
             * RSA key exchange.) */
            if (L[i].bits & PROVEN_TLS_LEGACY_RSA_KEY_EXCHANGE) continue;
            proven_tls_test_knobs12(16);
            p = connect_pair(plain_client, L[i].rsa ? l_rsa : l_ec, "example.test", NULL, NULL, NULL);
            refused_by_client = refused_by_client && g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.c) == 47;
            close_pair(&p);
            proven_tls_test_knobs12(0);
        }
        proven_tls_test_only_suite12(0);
        PROVEN_TEST_ASSERT(refused_by_server, "a default server refuses every one of the twenty-one: handshake_failure", "");
        PROVEN_TEST_ASSERT(refused_by_client, "and a default client refuses a server that picks one of the fifteen a server may: illegal_parameter", "");
        {
            /* One bit does not stand for another. */
            static const struct { proven_u32 has; proven_u16 suite; } X[3] = { { 1, 0x009c }, { 4, 0xc013 }, { 1, 0x009e } };
            bool each = true;
            for (int i = 0; i < 3; ++i) {
                proven_tls_options_t so = base_options();
                so.legacy = X[i].has;
                proven_tls_config_t *sc = server_config(TP_SERVER_RSA, TP_SERVER_RSA_KEY, &so);
                proven_tls_test_only_suite12(X[i].suite);
                pair_t p = connect_pair(l_client[0], sc, "example.test", NULL, NULL, NULL);
                each = each && g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 40;
                close_pair(&p);
                proven_tls_config_destroy(sc);
            }
            proven_tls_test_only_suite12(0);
            PROVEN_TEST_ASSERT(each, "the CBC bit does not allow RSA key exchange, nor the DHE bit CBC, nor the CBC bit DHE", "");
        }
        {
            /* With everything allowed on both sides, nothing legacy is chosen while better is there. */
            pair_t p = connect_pair(l_client[0], l_rsa, "example.test", NULL, NULL, NULL);
            /* Which of the three depends on whether this processor has AES instructions. */
            const proven_u16 chosen = proven_tls_cipher_suite(p.c);
            PROVEN_TEST_ASSERT(both_up(&p) && (chosen == 0xc02f || chosen == 0xc030 || chosen == 0xcca8), "two sides that allow all of it still agree on an ECDHE suite with an AEAD", "");
            close_pair(&p);
        }

        /* Which version, for every pair of ranges. */
        {
            static const proven_u16 V4[4] = { PROVEN_TLS_VERSION_1_0, PROVEN_TLS_VERSION_1_1, PROVEN_TLS_VERSION_1_2, PROVEN_TLS_VERSION_1_3 };
            proven_tls_config_t *cr[4][4], *sr[4][4];
            for (int lo_ = 0; lo_ < 4; ++lo_) for (int hi = lo_; hi < 4; ++hi) {
                proven_tls_options_t o = base_options();
                o.min_version = V4[lo_]; o.max_version = V4[hi]; o.legacy = lo_ < 2 ? PROVEN_TLS_LEGACY_CBC : 0;
                cr[lo_][hi] = client_config(&o);
                sr[lo_][hi] = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &o);
            }
            int pairs = 0, wrong = 0;
            for (int a = 0; a < 4; ++a) for (int b = a; b < 4; ++b) for (int c2 = 0; c2 < 4; ++c2) for (int d = c2; d < 4; ++d) {
                const int top = b < d ? b : d, bottom = a > c2 ? a : c2;
                pair_t p = connect_pair(cr[a][b], sr[c2][d], "example.test", NULL, NULL, NULL);
                bool ok = top >= bottom ? both_up(&p) && proven_tls_version(p.c) == V4[top] && proven_tls_version(p.s) == V4[top]
                                        : !both_up(&p) && g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 70;
                if (!ok) { wrong++; fprintf(stderr, "versions: client %04x-%04x server %04x-%04x: client %d (version %04x) server %d\n", V4[a], V4[b], V4[c2], V4[d], (int)g_err_c, proven_tls_version(p.c), (int)g_err_s); }
                pairs++;
                close_pair(&p);
            }
            PROVEN_TEST_ASSERT(pairs == 100 && wrong == 0, "a hundred pairs of version ranges: the newest version both allow, or protocol_version from the server when there is none", "");
            for (int lo_ = 0; lo_ < 4; ++lo_) for (int hi = lo_; hi < 4; ++hi) { proven_tls_config_destroy(cr[lo_][hi]); proven_tls_config_destroy(sr[lo_][hi]); }
        }
        {
            /* Talked down. */
            proven_tls_test_knobs12(64);
            pair_t p = connect_pair(l_client[0], l_ec, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.c) == 47 && proven_tls_version(p.s) == PROVEN_TLS_VERSION_1_0,
                "a server that could speak 1.2 and answers 1.0 marks its random, and a client that offered 1.2 refuses", "");
            close_pair(&p);
            p = connect_pair(l_client[2], l_ec, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_version(p.c) == PROVEN_TLS_VERSION_1_0, "the mark means nothing to a client whose best is 1.0", "");
            close_pair(&p);
            proven_tls_test_knobs12(8);
            p = connect_pair(l_client[1], l_ec, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 86, "a 1.1 hello that says it is a fallback, to a server that speaks 1.2: inappropriate_fallback", "");
            close_pair(&p);
            proven_tls_test_knobs12(0);
        }

        /* A peer without the extended master secret. */
        {
            proven_tls_options_t eo = lo, ro = lo, qo = lo, ko = lo;
            eo.legacy = lso.legacy | PROVEN_TLS_LEGACY_NO_EXTENDED_MASTER_SECRET;      /* servers among them: no RSA key exchange */
            ro.legacy = eo.legacy; ro.anchors = g_anchors; ro.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUIRE;
            qo.legacy = eo.legacy; qo.anchors = g_anchors; qo.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUEST;
            ko.legacy = eo.legacy; ko.certificate_pem = pem(TP_CLIENT); ko.private_key_pem = pem(TP_CLIENT_KEY);
            proven_tls_config_t *s_ok = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &eo), *s_req = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &ro),
                                *s_ask = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &qo), *c_ok = client_config(&eo), *c_cert = client_config(&ko);
            proven_tls_session_t session;
            proven_byte_t key[32];
            bool empty = true;
            memset(&session, 0, sizeof session);
            for (int v = 0; v < 3; ++v) {
                proven_tls_options_t vo = eo;
                vo.max_version = VERS[v];
                proven_tls_config_t *c_v = client_config(&vo);
                /* The test makes the client leave the extension out; then neither side has it. */
                proven_tls_test_knobs12(2);
                pair_t p = connect_pair(c_v, l_ec, "example.test", NULL, NULL, NULL);
                PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 40, "a client without it, to a server that did not say it may be let in: handshake_failure", "");
                close_pair(&p);
                p = connect_pair(l_client[v], s_ok, "example.test", NULL, NULL, NULL);
                PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.c) == 40, "a server that answers without it, to a client that did not say so: handshake_failure", "");
                close_pair(&p);
                p = connect_pair(c_v, s_ok, "example.test", &session, NULL, NULL);
                PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_version(p.s) == VERS[v] && transfer(p.c, p.s, 3000, 1) && transfer(p.s, p.c, 3000, 2), "both having said so: the connection is made and carries data", "");
                close_pair(&p);
                for (proven_size_t i = 0; i < sizeof session.opaque; ++i) empty = empty && session.opaque[i] == 0;
                p = connect_pair(c_v, s_ok, "example.test", &session, NULL, NULL);
                PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c), "and a second one is a full handshake again", "");
                close_pair(&p);
                proven_tls_test_knobs12(4);
                p = connect_pair(l_client[v], l_ec, "example.test", NULL, NULL, NULL);
                PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.c) == 40, "a server that was offered it and does not answer it is refused too", "");
                close_pair(&p);
                proven_tls_test_knobs12(0);
                p = connect_pair(c_v, s_ok, "example.test", NULL, NULL, NULL);
                PROVEN_TEST_ASSERT(both_up(&p) && transfer(p.c, p.s, 100, 5), "the bit only allows its absence: two sides that have it still use it", "");
                close_pair(&p);
                proven_tls_config_destroy(c_v);
            }
            PROVEN_TEST_ASSERT(empty, "no session is kept from a connection without it: there is nothing to resume", "");
            proven_tls_test_knobs12(2);
            pair_t p = connect_pair(c_cert, s_req, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 40, "a server that requires a client certificate refuses such a client outright: the certificate would prove less than it seems to", "");
            close_pair(&p);
            p = connect_pair(c_cert, s_ask, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_peer_key_sha256(p.s, key), "one that only requests it does not ask", "");
            close_pair(&p);
            proven_tls_test_knobs12(2 | 4096);
            p = connect_pair(c_cert, s_ask, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_peer_key_sha256(p.s, key), "and a client that is asked all the same (the test makes the server ask) shows no certificate", "");
            close_pair(&p);
            proven_tls_test_knobs12(0);
            proven_tls_config_destroy(s_ok); proven_tls_config_destroy(s_req); proven_tls_config_destroy(s_ask); proven_tls_config_destroy(c_ok); proven_tls_config_destroy(c_cert);
        }

        /* Client certificates in the old versions, where the key's kind is the signature scheme. */
        {
            proven_crypto_rsa_test_min_bits(1024);
            proven_tls_options_t so = lso, c1 = lo, c2 = lo, c3 = lo;
            so.anchors = g_anchors; so.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUIRE;
            c1.certificate_pem = pem(TP_CLIENT); c1.private_key_pem = pem(TP_CLIENT_KEY);
            c2.certificate_pem = pem(TP_CLIENT_RSA); c2.private_key_pem = pem(TP_CLIENT_RSA_KEY);
            c3.certificate_pem = pem(TP_SERVER_ED); c3.private_key_pem = pem(TP_SERVER_ED_KEY);
            proven_tls_config_t *require = server_config(TP_SERVER_RSA, TP_SERVER_RSA_KEY, &so);
            bool both = true, none = true;
            proven_byte_t key[32];
            for (int v = 1; v < 3; ++v) {
                proven_tls_options_t a = c1, b = c2, e = c3, n = lo;
                a.max_version = b.max_version = e.max_version = n.max_version = VERS[v];
                proven_tls_config_t *ca = client_config(&a), *cb = client_config(&b), *ce = client_config(&e), *cn = client_config(&n);
                pair_t p = connect_pair(ca, require, "example.test", NULL, NULL, NULL);
                both = both && both_up(&p) && proven_tls_version(p.s) == VERS[v] && proven_tls_peer_key_sha256(p.s, key) && transfer(p.c, p.s, 200, 1);
                close_pair(&p);
                p = connect_pair(cb, require, "example.test", NULL, NULL, NULL);
                both = both && both_up(&p) && proven_tls_peer_key_sha256(p.s, key);
                close_pair(&p);
                p = connect_pair(cn, require, "example.test", NULL, NULL, NULL);
                none = none && g_err_s == PROVEN_ERR_UNTRUSTED && proven_tls_alert_sent(p.s) == 40;
                close_pair(&p);
                p = connect_pair(ce, require, "example.test", NULL, NULL, NULL);
                none = none && g_err_s == PROVEN_ERR_UNTRUSTED;
                close_pair(&p);
                proven_tls_config_destroy(ca); proven_tls_config_destroy(cb); proven_tls_config_destroy(ce); proven_tls_config_destroy(cn);
            }
            PROVEN_TEST_ASSERT(both, "TLS 1.1 and 1.0: a P-256 and an RSA client certificate, required and given, each accepted", "");
            PROVEN_TEST_ASSERT(none, "none, and an Ed25519 one that those versions cannot sign with, each refused where one is required", "");
            proven_tls_config_destroy(require);
            proven_crypto_rsa_test_min_bits(0);
        }

        /* Sessions. */
        {
            proven_tls_session_t session;
            bool empty = true;
            memset(&session, 0, sizeof session);
            (void)empty;
            for (int v = 1; v < 3; ++v) {
                /* A session of an old version is kept, and resumed in that version. */
                memset(&session, 0, sizeof session);
                pair_t q = connect_pair(l_client[v], l_ec, "example.test", &session, NULL, NULL);
                PROVEN_TEST_ASSERT(both_up(&q) && !proven_tls_resumed(q.c) && transfer(q.s, q.c, 10, 1), "a first TLS 1.1 or 1.0 connection", "");
                close_pair(&q);
                q = connect_pair(l_client[v], l_ec, "example.test", &session, NULL, NULL);
                PROVEN_TEST_ASSERT(both_up(&q) && proven_tls_resumed(q.c) && proven_tls_resumed(q.s) && proven_tls_version(q.c) == VERS[v] && proven_tls_version(q.s) == VERS[v] &&
                                   transfer(q.c, q.s, 3000, 2) && transfer(q.s, q.c, 3000, 3), "the second resumes it, in the same version, and data flows", "");
                close_pair(&q);
                /* The same session where a newer version is agreed: offered, not honoured. */
                q = connect_pair(l_client[0], l_ec, "example.test", &session, NULL, NULL);
                PROVEN_TEST_ASSERT(both_up(&q) && !proven_tls_resumed(q.c) && !proven_tls_resumed(q.s) && proven_tls_version(q.c) == PROVEN_TLS_VERSION_1_2,
                    "a client that can also speak 1.2 gets a full 1.2 handshake: a session does not cross versions", "");
                close_pair(&q);
            }
            {
                /* A 1.1 session in the hands of a client that now allows nothing above 1.0. */
                memset(&session, 0, sizeof session);
                pair_t q = connect_pair(l_client[1], l_ec, "example.test", &session, NULL, NULL);
                close_pair(&q);
                q = connect_pair(l_client[2], l_ec, "example.test", &session, NULL, NULL);
                PROVEN_TEST_ASSERT(both_up(&q) && !proven_tls_resumed(q.c) && proven_tls_version(q.c) == PROVEN_TLS_VERSION_1_0, "a session of a version the client no longer allows is not offered", "");
                close_pair(&q);
                memset(&session, 0, sizeof session);
            }
            proven_tls_test_only_suite12(0xc027);
            pair_t p = connect_pair(l_client[0], l_rsa, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && transfer(p.s, p.c, 10, 1), "a 1.2 connection under a CBC suite does", "");
            close_pair(&p);
            p = connect_pair(l_client[0], l_rsa, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.c) && proven_tls_resumed(p.s) && proven_tls_cipher_suite(p.c) == 0xc027 && transfer(p.c, p.s, 5000, 2) && transfer(p.s, p.c, 5000, 3),
                "and it is resumed under that suite, with data both ways", "");
            close_pair(&p);
            proven_tls_test_knobs12(32);
            p = connect_pair(l_client[0], l_rsa, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.c) && transfer(p.c, p.s, 5000, 4), "encrypt_then_mac is agreed afresh each time: resumed without it", "");
            close_pair(&p);
            proven_tls_test_knobs12(0);
            proven_tls_test_only_suite12(0);
            p = connect_pair(plain_client, plain_rsa, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c), "a default client does not offer a session made under a suite it would not now accept", "");
            close_pair(&p);
        }

        /* A changed CBC record: one answer, wherever the change is. */
        {
            int cases = 0, same = 0;
            for (int v = 0; v < 3; ++v) for (int mte = 0; mte < 2; ++mte) {
                for (int where = 0; where < 6; ++where) {
                    static proven_byte_t msg[300], wire[1000];
                    proven_size_t used = 0;
                    proven_tls_test_only_suite12(0xc013);
                    proven_tls_test_knobs12(mte ? 32u : 0u);
                    pair_t p = connect_pair(l_client[v], l_rsa, "example.test", NULL, NULL, NULL);
                    memset(msg, 0x41, sizeof msg);
                    bool ok = both_up(&p) && proven_tls_write(p.c, (proven_mem_view_t){ msg, where == 5 ? 1 : sizeof msg }).err == PROVEN_OK;
                    proven_mem_view_t out = proven_tls_pending_output(p.c);
                    ok = ok && out.size > 30 && out.size <= sizeof wire;
                    if (!ok) fprintf(stderr, "cbc: version %04x, change %d: nothing to change (%u bytes)\n", VERS[v], where, (unsigned)out.size);
                    if (ok) {
                        memcpy(wire, out.ptr, out.size);
                        /* The last record of what was written (TLS 1.0 writes two). */
                        proven_size_t at = 0;
                        while (at + 5 + ((proven_size_t)wire[at + 3] << 8 | wire[at + 4]) < out.size) at += 5 + ((proven_size_t)wire[at + 3] << 8 | wire[at + 4]);
                        const proven_size_t body = out.size - at - 5;
                        proven_size_t flip = where == 0 ? at + 5 : where == 1 ? at + 5 + 16 : where == 2 ? at + 5 + body / 2 : where == 3 ? out.size - 17 : out.size - 1;
                        wire[flip] ^= where == 4 ? 0x80 : 0x01;
                        /* Fed until everything is taken or refused; what opens on the way is read off. */
                        proven_err_t e = PROVEN_OK;
                        for (proven_size_t fed = 0; fed < out.size && e == PROVEN_OK;) {
                            static proven_byte_t sink[400];
                            e = proven_tls_feed(p.s, (proven_mem_view_t){ wire + fed, out.size - fed }, &used);
                            fed += used;
                            while (e == PROVEN_OK && proven_tls_read(p.s, (proven_mem_mut_t){ sink, sizeof sink }).value > 0) { }
                            if (used == 0 && e == PROVEN_OK) break;
                        }
                        if (e == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 20) same++;
                        else fprintf(stderr, "cbc: version %04x %s, change %d: error %d alert %d\n", VERS[v], mte ? "MAC then encrypt" : "encrypt then MAC", where, (int)e, proven_tls_alert_sent(p.s));
                    }
                    cases++;
                    close_pair(&p);
                }
            }
            proven_tls_test_knobs12(0); proven_tls_test_only_suite12(0);
            PROVEN_TEST_ASSERT(cases == 36 && same == 36, "a bit changed in the IV, the first block, the middle, the block before last or the last byte of a CBC record, in each version and both MAC orders: bad_record_mac, every time", "");
        }
        {
            /* TLS 1.0 splits what it writes; the others do not. */
            static proven_byte_t msg[100];
            int records[3] = { 0, 0, 0 };
            for (int v = 0; v < 3; ++v) {
                proven_tls_test_only_suite12(0xc009);
                pair_t p = connect_pair(l_client[v], l_ec, "example.test", NULL, NULL, NULL);
                if (both_up(&p) && proven_tls_write(p.c, (proven_mem_view_t){ msg, sizeof msg }).err == PROVEN_OK) {
                    proven_mem_view_t out = proven_tls_pending_output(p.c);
                    for (proven_size_t at = 0; at + 5 <= out.size; at += 5 + ((proven_size_t)out.ptr[at + 3] << 8 | out.ptr[at + 4])) records[v]++;
                }
                close_pair(&p);
            }
            proven_tls_test_only_suite12(0);
            PROVEN_TEST_ASSERT(records[0] == 1 && records[1] == 1 && records[2] == 2, "a hundred bytes written are one record in TLS 1.2 and 1.1, and two in 1.0: one byte, then the rest", "");
        }

        /* Diffie-Hellman that is not what it should be. */
        {
            proven_tls_test_only_suite12(0x009e);
            proven_tls_test_knobs12(128);
            pair_t p = connect_pair(l_client[0], l_rsa, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.c) == 71, "a server whose prime is not one of the six known: insufficient_security", "");
            close_pair(&p);
            proven_tls_test_knobs12(256);
            p = connect_pair(l_client[0], l_rsa, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.c) == 47, "a server whose value is 1: illegal_parameter", "");
            close_pair(&p);
            proven_tls_test_knobs12(512);
            p = connect_pair(l_client[0], l_rsa, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 47, "a client whose value is 1: illegal_parameter from the server", "");
            close_pair(&p);
            proven_tls_test_knobs12(0);
        }

        /* What it costs in memory, and that the rest pays nothing. */
        {
            proven_size_t before = g_count.live;
            proven_tls_test_only_suite12(0xc013);
            pair_t p = connect_pair(l_client[2], l_rsa, "example.test", NULL, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && transfer(p.c, p.s, 30000, 1) && transfer(p.s, p.c, 30000, 2), "a TLS 1.0 CBC connection that has carried data", "");
            proven_size_t idle = g_count.live - before;
            fprintf(stderr, "[PROVEN][TEST][INFO] an idle TLS 1.0 CBC pair holds %u bytes\n", (unsigned)idle);
            PROVEN_TEST_ASSERT(idle <= 2 * 1500, "idle, the two together hold at most 3,000 bytes", "");
            close_pair(&p);
            PROVEN_TEST_ASSERT(g_count.live == before, "and free it all", "");
            proven_tls_test_only_suite12(0);
        }
        {
            /* A changed bit anywhere in a TLS 1.0 handshake. */
            long total_cs = 0, total_sc = 0;
            wire_t count_cs = { .counter = &total_cs, .flip_at = -1 }, count_sc = { .counter = &total_sc, .flip_at = -1 };
            g_rng = 0x9e3779b97f4a7c15ull;
            pair_t p = connect_pair(l_client[2], l_ec, "example.test", NULL, &count_cs, &count_sc);
            PROVEN_TEST_ASSERT(both_up(&p) && total_cs > 150 && total_sc > 400, "a clean TLS 1.0 handshake, to learn how many bytes each side sends", "");
            close_pair(&p);
            long survived = 0, tried = 0;
            for (int dir = 0; dir < 2; ++dir) {
                long total = dir ? total_sc : total_cs;
                for (long at = 0; at < total; at += 5) {
                    long n_cs = 0, n_sc = 0;
                    wire_t w_cs = { .counter = &n_cs, .flip_at = dir == 0 ? at : -1 }, w_sc = { .counter = &n_sc, .flip_at = dir == 1 ? at : -1 };
                    g_rng = 0x9e3779b97f4a7c15ull;
                    p = connect_pair(l_client[2], l_ec, "example.test", NULL, &w_cs, &w_sc);
                    tried++;
                    if (both_up(&p)) { survived++; fprintf(stderr, "[PROVEN][TEST][INFO] TLS 1.0: unnoticed at byte %ld of what the %s sends\n", at, dir ? "server" : "client"); }
                    close_pair(&p);
                }
            }
            fprintf(stderr, "[PROVEN][TEST][INFO] TLS 1.0: %ld single-bit changes tried, %ld left both sides established\n", tried, survived);
            PROVEN_TEST_ASSERT(tried > 120 && survived <= 6, "a changed bit in a TLS 1.0 handshake leaves at most the unauthenticated record-version bytes unnoticed", "");
        }
        proven_tls_config_destroy(plain_rsa); proven_tls_config_destroy(plain_ec); proven_tls_config_destroy(plain_client);
        proven_tls_config_destroy(l_rsa); proven_tls_config_destroy(l_ec); proven_tls_config_destroy(l_ed);
        for (int v = 0; v < 3; ++v) proven_tls_config_destroy(l_client[v]);
    }

    PROVEN_TEST_SECTION("resumption",
        "A ticket from one connection shortens the next: no certificates, the same identity. A ticket that is old, damaged or for another name falls back or fails as it should.",
        "Check proven_tls_ticket_seal/_open, client_session, and the PSK branch of server_client_hello.");
    {
        proven_tls_options_t so = base_options();
        so.ticket_lifetime_s = 600;
        proven_tls_config_t *cc = client_config(NULL), *sc = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &so);
        proven_tls_session_t session = { 0 }, saved;
        proven_byte_t first_key[32], again[32];
        pair_t p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c) && proven_tls_peer_key_sha256(p.c, first_key), "the first connection is a full handshake", "");
        bool empty = true;
        for (proven_size_t i = 0; i < sizeof session.opaque; ++i) empty = empty && session.opaque[i] == 0;
        PROVEN_TEST_ASSERT(!empty, "and leaves a ticket in the session", "");
        close_pair(&p);
        saved = session;

        proven_size_t live_before = g_count.live;
        p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.c) && proven_tls_resumed(p.s) && proven_tls_peer_key_sha256(p.c, again) && memcmp(first_key, again, 32) == 0 &&
                           transfer(p.c, p.s, 3000, 1) && transfer(p.s, p.c, 3000, 2),
            "the second resumes: both say so, the client still knows whose key it trusted, and data flows", "");
        close_pair(&p);
        PROVEN_TEST_ASSERT(g_count.live == live_before, "a closed pair has given back every byte it allocated", "");

        proven_tls_test_knobs(0, true);
        p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.c) && proven_tls_resumed(p.s), "resumption through a HelloRetryRequest", "");
        close_pair(&p);
        proven_tls_test_knobs(PROVEN_TLS_AES_256_GCM_SHA384, false);
        session = saved;
        p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c) && !proven_tls_resumed(p.s) && proven_tls_cipher_suite(p.c) == PROVEN_TLS_AES_256_GCM_SHA384,
            "a ticket made under SHA-256 is not used when the server picks a SHA-384 suite: a full handshake instead", "");
        close_pair(&p);
        proven_tls_test_knobs(0, false);

        session = saved;
        p = connect_pair(cc, sc, "localhost", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c), "a session is not offered to another server name", "");
        close_pair(&p);

        session = saved;
        ((proven_tls_session_data_t *)(void *)session.opaque)->ticket[20] ^= 1;
        p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c) && !proven_tls_resumed(p.s), "a damaged ticket is not an error: the server does not recognise it and the handshake is a full one", "");
        close_pair(&p);

        session = saved;
        ((proven_tls_session_data_t *)(void *)session.opaque)->psk[3] ^= 1;
        p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 51 && !proven_tls_is_established(p.c) && !proven_tls_is_established(p.s),
            "a good ticket with the wrong key behind it IS an error: the binder does not verify, and that ends the connection", "");
        close_pair(&p);

        /* Age. The client stops offering a ticket past its lifetime; a server refuses one that
         * is too old by its own clock even when the client still offers it. */
        session = saved;
        g_now = TP_NOW + 599;
        p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.s), "one second inside the lifetime the ticket still resumes", "");
        close_pair(&p);
        session = saved;
        g_now = TP_NOW + 601;
        p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c) && !proven_tls_resumed(p.s), "one second past it, a full handshake", "");
        close_pair(&p);
        g_now = TP_NOW + 100000;                               /* many lifetimes later: both ticket keys have gone */
        session = saved;
        ((proven_tls_session_data_t *)(void *)session.opaque)->received_at = g_now;     /* a client that thinks the ticket is fresh */
        p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.s), "a ticket sealed under a key the server has since replaced twice is not honoured", "");
        close_pair(&p);
        g_now = TP_NOW;
        proven_tls_config_destroy(sc);

        so.no_resumption = true;
        sc = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &so);
        memset(&session, 0, sizeof session);
        p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        empty = true;
        for (proven_size_t i = 0; i < sizeof session.opaque; ++i) empty = empty && session.opaque[i] == 0;
        PROVEN_TEST_ASSERT(both_up(&p) && empty, "a server set to issue no tickets issues none", "");
        close_pair(&p);
        proven_tls_config_destroy(sc); proven_tls_config_destroy(cc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("the exporter",
        "Keying material bound to one connection (RFC 8446 section 7.5): both ends get the same bytes; another label, context, length or connection gives others; what has no exporter says so.",
        "Check proven_tls_export and proven_tls13_export_ (net/src/tls_keys.c); test_unit_tls_keys holds its known answers.");
    {
        proven_tls_options_t so = base_options(), o12 = base_options();
        so.ticket_lifetime_s = 600;
        o12.max_version = PROVEN_TLS_VERSION_1_2;
        proven_tls_config_t *cc = client_config(NULL), *sc = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &so);
        proven_tls_session_t session = { 0 };
        const proven_u8str_view_t cb = sv("EXPORTER-Channel-Binding");
        const proven_mem_view_t none = { NULL, 0 }, empty = { (const proven_byte_t *)"", 0 }, ctx1 = { (const proven_byte_t *)"one", 3 };
        static proven_byte_t a[255 * 48 + 1], b[255 * 48 + 1];
        proven_byte_t first[32], x[32];
#define EXP_OUT(buf, n) ((proven_mem_mut_t){ .ptr = (buf), .size = (n) })

        proven_tls_conn_t *fresh = NULL;
        PROVEN_TEST_ASSERT(proven_tls_client_create(cc, sv("example.test"), NULL, &fresh) == PROVEN_OK &&
                           proven_tls_export(fresh, cb, none, EXP_OUT(a, 32)) == PROVEN_ERR_INVALID_STATE,
            "before the handshake there is nothing to export: PROVEN_ERR_INVALID_STATE", "");
        proven_tls_conn_destroy(fresh);
        PROVEN_TEST_ASSERT(proven_tls_export(NULL, cb, none, EXP_OUT(a, 32)) == PROVEN_ERR_INVALID_ARG, "no connection: PROVEN_ERR_INVALID_ARG", "");

        pair_t p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        bool ok = both_up(&p) && proven_tls_export(p.c, cb, none, EXP_OUT(a, 32)) == PROVEN_OK && proven_tls_export(p.s, cb, none, EXP_OUT(b, 32)) == PROVEN_OK;
        PROVEN_TEST_ASSERT(ok && memcmp(a, b, 32) == 0, "client and server export the same 32 bytes", "");
        memcpy(first, a, 32);
        PROVEN_TEST_ASSERT(proven_tls_export(p.c, cb, empty, EXP_OUT(x, 32)) == PROVEN_OK && memcmp(x, first, 32) == 0,
            "in TLS 1.3 an empty context and no context are the same", "");
        PROVEN_TEST_ASSERT(proven_tls_export(p.c, cb, ctx1, EXP_OUT(a, 32)) == PROVEN_OK && proven_tls_export(p.s, cb, ctx1, EXP_OUT(b, 32)) == PROVEN_OK &&
                           memcmp(a, b, 32) == 0 && memcmp(a, first, 32) != 0,
            "a context changes the bytes, the same way on both ends", "");
        PROVEN_TEST_ASSERT(proven_tls_export(p.c, sv("EXPERIMENTAL-other"), none, EXP_OUT(a, 32)) == PROVEN_OK && memcmp(a, first, 32) != 0,
            "another label gives other bytes", "");
        PROVEN_TEST_ASSERT(proven_tls_export(p.c, cb, none, EXP_OUT(a, 64)) == PROVEN_OK && proven_tls_export(p.s, cb, none, EXP_OUT(b, 64)) == PROVEN_OK &&
                           memcmp(a, b, 64) == 0 && memcmp(a, first, 32) != 0,
            "the length is part of the derivation: 64 bytes do not begin with the 32", "");
        PROVEN_TEST_ASSERT(proven_tls_key_update(p.c) == PROVEN_OK && transfer(p.c, p.s, 500, 1) && transfer(p.s, p.c, 500, 2) &&
                           proven_tls_export(p.c, cb, none, EXP_OUT(a, 32)) == PROVEN_OK && proven_tls_export(p.s, cb, none, EXP_OUT(b, 32)) == PROVEN_OK &&
                           memcmp(a, first, 32) == 0 && memcmp(b, first, 32) == 0,
            "a KeyUpdate changes the traffic keys, not the exporter", "");
        static char long_label[PROVEN_TLS_EXPORT_LABEL_MAX + 2];
        memset(long_label, 'L', sizeof long_label - 1);
        const proven_u8str_view_t at_max = { (const proven_byte_t *)long_label, PROVEN_TLS_EXPORT_LABEL_MAX },
                                  over = { (const proven_byte_t *)long_label, PROVEN_TLS_EXPORT_LABEL_MAX + 1 };
        PROVEN_TEST_ASSERT(proven_tls_export(p.c, at_max, none, EXP_OUT(a, 32)) == PROVEN_OK && proven_tls_export(p.s, at_max, none, EXP_OUT(b, 32)) == PROVEN_OK &&
                           memcmp(a, b, 32) == 0 && proven_tls_export(p.c, over, none, EXP_OUT(a, 32)) == PROVEN_ERR_INVALID_ARG,
            "a label of 249 bytes is taken and agreed on; 250 is PROVEN_ERR_INVALID_ARG", "");
        PROVEN_TEST_ASSERT(proven_tls_export(p.c, cb, none, EXP_OUT(a, 255 * 32)) == PROVEN_OK && proven_tls_export(p.s, cb, none, EXP_OUT(b, 255 * 32)) == PROVEN_OK &&
                           memcmp(a, b, 255 * 32) == 0 && proven_tls_export(p.c, cb, none, EXP_OUT(a, 255 * 32 + 1)) == PROVEN_ERR_INVALID_ARG &&
                           proven_tls_export(p.c, cb, none, EXP_OUT(NULL, 1)) == PROVEN_ERR_INVALID_ARG,
            "under SHA-256 up to 8,160 bytes; one more, or no buffer, is PROVEN_ERR_INVALID_ARG", "");
        close_pair(&p);

        p = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.c) && proven_tls_export(p.c, cb, none, EXP_OUT(a, 32)) == PROVEN_OK &&
                           proven_tls_export(p.s, cb, none, EXP_OUT(b, 32)) == PROVEN_OK && memcmp(a, b, 32) == 0 && memcmp(a, first, 32) != 0,
            "a resumed connection exports too, the same on both ends and not what the connection it resumed exported", "");
        close_pair(&p);

        proven_tls_test_knobs(PROVEN_TLS_AES_256_GCM_SHA384, false);
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_cipher_suite(p.c) == PROVEN_TLS_AES_256_GCM_SHA384 &&
                           proven_tls_export(p.c, cb, ctx1, EXP_OUT(a, 255 * 48)) == PROVEN_OK && proven_tls_export(p.s, cb, ctx1, EXP_OUT(b, 255 * 48)) == PROVEN_OK &&
                           memcmp(a, b, 255 * 48) == 0 && proven_tls_export(p.c, cb, ctx1, EXP_OUT(a, 255 * 48 + 1)) == PROVEN_ERR_INVALID_ARG,
            "under SHA-384 (AES-256-GCM) both ends agree on 12,240 bytes, the most there is", "");
        close_pair(&p);
        proven_tls_test_knobs(0, false);

        proven_tls_config_t *c12 = client_config(&o12);
        p = connect_pair(c12, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_version(p.c) == PROVEN_TLS_VERSION_1_2 &&
                           proven_tls_export(p.c, cb, none, EXP_OUT(a, 32)) == PROVEN_ERR_UNSUPPORTED && proven_tls_export(p.s, cb, none, EXP_OUT(a, 32)) == PROVEN_ERR_UNSUPPORTED,
            "a TLS 1.2 connection has no exporter here: PROVEN_ERR_UNSUPPORTED on both ends", "");
        close_pair(&p);
#undef EXP_OUT
        proven_tls_config_destroy(c12); proven_tls_config_destroy(sc); proven_tls_config_destroy(cc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a login tied to its connection",
        "OPAQUE with the exporter's bytes as context (RFC-0085 section 4.4): a login goes through on one connection and is refused, with the right password and no byte changed, when a relay passes it on over another.",
        "Check proven_tls_export first (the section above), then where opaque.c puts the context into the transcript.");
    {
        proven_tls_options_t so = base_options(), co = base_options();
        so.ticket_lifetime_s = 600;
        so.min_version = co.min_version = PROVEN_TLS_VERSION_1_3;
        proven_tls_config_t *cc = client_config(&co), *sc = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &so);
        proven_tls_session_t session = { 0 };
        opaque_site_setup();

        pair_t near = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        bool up = both_up(&near);
        pair_t far = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(up && both_up(&far), "two connections", "");
        login_t r = tls_login(&near, &near, true);
        PROVEN_TEST_ASSERT(r.client == PROVEN_OK && r.server == PROVEN_OK && r.same_key, "on one connection both sides accept, with one session key", "");
        r = tls_login(&near, &far, true);
        PROVEN_TEST_ASSERT(r.client == PROVEN_ERR_UNTRUSTED && r.server == PROVEN_ERR_UNTRUSTED,
            "relayed over another connection: the client refuses KE2, and the server what is left", "");
        r = tls_login(&near, &far, false);
        PROVEN_TEST_ASSERT(r.client == PROVEN_OK && r.server == PROVEN_OK && r.same_key,
            "the same relay, neither side giving a context, gets its login: the context is what stopped it", "");
        r = tls_login(&far, &far, true);
        PROVEN_TEST_ASSERT(r.client == PROVEN_OK && r.server == PROVEN_OK && r.same_key, "the other connection carries a login of its own", "");

        pair_t again = connect_pair(cc, sc, "example.test", &session, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&again) && proven_tls_resumed(again.c), "the first connection resumed", "");
        r = tls_login(&again, &again, true);
        PROVEN_TEST_ASSERT(r.client == PROVEN_OK && r.server == PROVEN_OK && r.same_key, "a login on the resumed connection", "");
        r = tls_login(&near, &again, true);
        PROVEN_TEST_ASSERT(r.client == PROVEN_ERR_UNTRUSTED && r.server == PROVEN_ERR_UNTRUSTED, "the resumption is another connection: a login across the two is refused", "");
        close_pair(&again); close_pair(&far); close_pair(&near);
        proven_tls_config_destroy(sc); proven_tls_config_destroy(cc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("early data over TCP, passed over",
        "A server that does not take early data passes over the records a client sends after a hello that offers it, up to 64 KiB, and the handshake goes on (RFC 8446 section 4.2.10): this library's server when its owner did not ask for early data, and any server for a ticket it cannot open.",
        "Check early_skipped and its two callers in record_process, and where h->early_skip is set in the ClientHello's extensions.");
    {
        proven_tls_options_t so = base_options(), co = base_options();
        so.ticket_lifetime_s = 600; so.early_data = true; co.early_data = true;
        proven_tls_config_t *cc = client_config(&co), *sc = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &so),
                            *other = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &so);
        proven_tls_session_t session = { 0 }, saved, foreign = { 0 };
        pair_t p = connect_take(cc, sc, &session);
        PROVEN_TEST_ASSERT(both_up(&p), "a first connection leaves a ticket that allows early data", "");
        close_pair(&p);
        saved = session;
        p = connect_take(cc, other, &foreign);
        PROVEN_TEST_ASSERT(both_up(&p), "and another server, with keys of its own, another", "");
        close_pair(&p);

        g_offer_early = true;
        p = early_pair(cc, sc, &session, 3, 300);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.s) && proven_tls_early_(p.c) == PROVEN_TLS_EARLY_REFUSED && transfer(p.c, p.s, 3000, 1) && transfer(p.s, p.c, 3000, 2),
            "three records of early data to a server whose owner takes none are passed over: refused, the handshake resumes and data flows", "");
        close_pair(&p);
        p = early_pair(cc, sc, &foreign, 3, 300);
        PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.s), "and with a ticket the server cannot open, a full handshake", "");
        close_pair(&p);
        session = saved;
        proven_tls_test_knobs(0, true);
        p = early_pair(cc, sc, &session, 3, 300);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.s), "and when the server asks for another hello, until that hello comes", "");
        close_pair(&p);
        session = saved;
        p = early_pair(cc, sc, &session, 4, PROVEN_TLS_MAX_CIPHERTEXT);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 10, "there, four full records are more than 64 KiB: unexpected_message", "");
        close_pair(&p);
        proven_tls_test_knobs(0, false);

        session = saved;
        p = early_pair(cc, sc, &session, 3, PROVEN_TLS_MAX_CIPHERTEXT);
        PROVEN_TEST_ASSERT(both_up(&p), "three full records are within 64 KiB", "");
        close_pair(&p);
        session = saved;
        p = early_pair(cc, sc, &session, 4, PROVEN_TLS_MAX_CIPHERTEXT);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 22 && !proven_tls_is_established(p.s),
            "four are not: the record past the bound is read, and one this long is over RFC 8446 5.4's inner limit (record_overflow; RFC-0068 A-3)", "");
        close_pair(&p);
        session = saved;
        p = early_pair(cc, sc, &session, 1000, 0);
        PROVEN_TEST_ASSERT(both_up(&p), "a thousand empty records are passed over", "");
        close_pair(&p);
        session = saved;
        p = early_pair(cc, sc, &session, 14000, 0);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 20, "but each is charged its header: fourteen thousand are past the bound", "");
        close_pair(&p);

        g_offer_early = false;
        session = saved;
        p = early_pair(cc, sc, &session, 1, 300);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 20, "after a hello that did not offer early data, such a record ends the connection", "");
        close_pair(&p);
        proven_tls_test_knobs(0, true);
        p = early_pair(cc, sc, NULL, 1, 300);
        PROVEN_TEST_ASSERT(g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.s) == 10, "and after a HelloRetryRequest too", "");
        close_pair(&p);
        proven_tls_test_knobs(0, false);
        proven_tls_config_destroy(other); proven_tls_config_destroy(sc); proven_tls_config_destroy(cc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("early data over TCP, taken",
        "0-RTT over TCP (RFC-0027): a ticket from a server that takes early data allows 16,384 bytes; the next connection's request goes with the ClientHello, is read by the server as early data before the handshake ends, and is answered before the client's Finished. Refused - and the handshake still completes - for a second use of the ticket, a server whose owner does not take it, a stale age, a retried hello; more than the ticket allows ends the connection.",
        "Check tcp_early in client_hello_send, the TCP branch where the server decides in server_client_hello, ST_S_WAIT_EOED and EndOfEarlyData in client_finished, may_write, and the early branch of record_process.");
    {
        proven_tls_options_t so = base_options(), co = base_options();
        so.ticket_lifetime_s = 600; so.early_data = true; co.early_data = true;
        proven_tls_config_t *cc = client_config(&co), *sc = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &so);
        proven_tls_session_t session = { 0 }, fresh;
        pair_t p = connect_take(cc, sc, &session);
        const proven_tls_session_data_t *sd = (const proven_tls_session_data_t *)(const void *)session.opaque;
        PROVEN_TEST_ASSERT(both_up(&p) && sd->early == 1 && sd->early_max == PROVEN_TLS_EARLY_TCP_MAX, "a server that takes early data issues a ticket that allows 16,384 bytes of it", "");
        close_pair(&p);
        fresh = session;

        static const char req[] = "GET / HTTP/1.1\r\nHost: example.test\r\n\r\n";
        static char back[256];
        zrtt(cc, sc, &session, true, pem(req), "HTTP/1.1 200 OK\r\n\r\nearly");
        PROVEN_TEST_ASSERT(g_err_c == PROVEN_OK && g_err_s == PROVEN_OK && g_zr.wrote == strlen(req) && g_zr.got_len == strlen(req) && memcmp(g_zr.got, req, strlen(req)) == 0,
            "a request written before the handshake is read by the server as early data, whole", "");
        PROVEN_TEST_ASSERT(g_zr.early_c == PROVEN_TLS_EARLY_ACCEPTED && g_zr.early_s == PROVEN_TLS_EARLY_ACCEPTED && g_zr.answered_early,
            "both sides say it was accepted, and the server answered before the client's Finished (0.5-RTT)", "");
        PROVEN_TEST_ASSERT(both_up(&g_zr.p) && proven_tls_resumed(g_zr.p.s) && read_all(g_zr.p.c, back, sizeof back) == 24 && memcmp(back + 19, "early", 5) == 0,
            "the handshake completes - EndOfEarlyData, then Finished - and the client reads the answer", "");
        pump(g_zr.p.c, g_zr.p.s, NULL, NULL);       /* what waited behind the answer: the new ticket */
        PROVEN_TEST_ASSERT(transfer(g_zr.p.c, g_zr.p.s, 30000, 3) && transfer(g_zr.p.s, g_zr.p.c, 30000, 4) && !proven_tls_pending_early_(g_zr.p.s),
            "and data flows both ways after it, none of it marked early", "");
        close_pair(&g_zr.p);

        session = fresh;
        zrtt(cc, sc, &session, true, pem(req), NULL);
        PROVEN_TEST_ASSERT(g_zr.early_c == PROVEN_TLS_EARLY_REFUSED && g_zr.got_len == 0 && both_up(&g_zr.p) && proven_tls_resumed(g_zr.p.s),
            "the same ticket again: refused by the register, nothing read early, the connection resumes", "");
        close_pair(&g_zr.p);

        session = fresh;
        p = connect_take(cc, sc, &session);
        close_pair(&p);
        fresh = session;
        zrtt(cc, sc, &session, false, pem(req), NULL);
        PROVEN_TEST_ASSERT(g_zr.early_c == PROVEN_TLS_EARLY_REFUSED && g_zr.got_len == 0 && both_up(&g_zr.p),
            "a server whose owner did not ask for early data refuses it, and the handshake completes", "");
        close_pair(&g_zr.p);

        session = fresh;
        p = connect_take(cc, sc, &session);
        close_pair(&p);
        fresh = session;
        g_zr_late = 12;
        zrtt(cc, sc, &session, true, pem(req), NULL);
        g_zr_late = 0;
        PROVEN_TEST_ASSERT(g_zr.early_c == PROVEN_TLS_EARLY_REFUSED && g_zr.got_len == 0 && both_up(&g_zr.p),
            "a hello read 12 s after it was made: its ticket's age is off by more than the 10 s window - refused", "");
        close_pair(&g_zr.p);

        session = fresh;
        p = connect_take(cc, sc, &session);
        close_pair(&p);
        fresh = session;
        proven_tls_test_knobs(0, true);
        zrtt(cc, sc, &session, true, pem(req), NULL);
        proven_tls_test_knobs(0, false);
        PROVEN_TEST_ASSERT(g_zr.early_c == PROVEN_TLS_EARLY_REFUSED && g_zr.got_len == 0 && both_up(&g_zr.p),
            "a server that asks for another hello: no early data after it, and the second hello goes in the clear", "");
        close_pair(&g_zr.p);

        session = fresh;
        p = connect_take(cc, sc, &session);
        close_pair(&p);
        {
            proven_tls_session_data_t *wd = (proven_tls_session_data_t *)(void *)session.opaque;
            wd->early_max = 65536;                   /* a client that believes it may send more */
            static proven_byte_t much[20000];
            memset(much, 'x', sizeof much);
            zrtt(cc, sc, &session, true, (proven_mem_view_t){ .ptr = much, .size = sizeof much }, NULL);
            PROVEN_TEST_ASSERT(g_zr.wrote == sizeof much && g_err_s == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(g_zr.p.s) == 10,
                "20,000 bytes of early data against a ticket of 16,384: unexpected_message (RFC 8446 section 4.2.10)", "");
            close_pair(&g_zr.p);
        }

        proven_tls_config_t *plain = client_config(NULL);
        session = fresh;
        p = connect_take(cc, sc, &session);
        close_pair(&p);
        PROVEN_TEST_ASSERT(proven_tls_client_create_early_(plain, sv("example.test"), &session, &p.c) == PROVEN_OK && proven_tls_early_(p.c) == PROVEN_TLS_EARLY_NONE &&
                           proven_tls_early_room_(p.c) == 0, "a client configuration without early_data offers none", "");
        proven_tls_conn_destroy(p.c); p.c = NULL;
        PROVEN_TEST_ASSERT(proven_tls_client_create(cc, sv("example.test"), &session, &p.c) == PROVEN_OK && proven_tls_early_(p.c) == PROVEN_TLS_EARLY_NONE,
            "nor a client made without asking for it", "");
        proven_tls_conn_destroy(p.c); p.c = NULL;
        PROVEN_TEST_ASSERT(proven_tls_client_create_early_(cc, sv("example.test"), &session, &p.c) == PROVEN_OK && proven_tls_early_(p.c) == PROVEN_TLS_EARLY_OFFERED &&
                           proven_tls_early_room_(p.c) == PROVEN_TLS_EARLY_TCP_MAX, "one that asks offers it, with the ticket's 16,384 bytes of room", "");
        proven_tls_conn_destroy(p.c); p.c = NULL;
        proven_tls_config_destroy(plain);

        proven_tls_config_t *quiet = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, &(proven_tls_options_t){ .alloc = g_alloc, .random = test_random, .now = test_now, .now_ctx = &g_now, .ticket_lifetime_s = 600 });
        memset(&session, 0, sizeof session);
        p = connect_take(cc, quiet, &session);
        sd = (const proven_tls_session_data_t *)(const void *)session.opaque;
        PROVEN_TEST_ASSERT(both_up(&p) && sd->early == 0 && sd->early_max == 0, "a server without early_data issues tickets that allow none, even when its owner would take it", "");
        close_pair(&p);
        proven_tls_config_destroy(quiet);
        proven_tls_config_destroy(sc); proven_tls_config_destroy(cc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a random source that fails at any draw",
        "Each side's source fails from its n-th draw on, for every n up to what a whole connection takes: a handshake and data both ways, in TLS 1.3 and 1.2 with ECDSA and RSA server keys, TLS 1.3 after a HelloRetryRequest to P-256 and with an RSA client certificate, and TLS 1.0 with DHE and a CBC suite (whose records draw their IVs). The side whose source failed ends with PROVEN_ERR_IO (at creation, in feed or in write); only the server goes on after a failed draw, and only for the draws of its ticket, its last, which is then left out (RFC 5077 3.3; D-58). Nothing panics. Not swept: RSA key exchange (the client's premaster and padding), which has no server here.",
        "Check tls_rand, make_p256_key, emit's IV and tls_nomem in net/src/tls13.c; proven_tls_config_random, cfg_rng and proven_tls_ticket_seal in net/src/tls_config.c.");
    {
        static nth_t nc, ns;
        /* ticket_draws: what the server draws for its one ticket after the handshake - in 1.3
         * age_add, a new ticket key and its id, the nonce; in 1.2 the last three; in 1.0 with a
         * CBC suite none can be failed and go on, as the records after it draw their IVs. */
        static const struct { const char *name, *cert, *key; proven_u16 min, max; proven_u32 legacy; proven_u16 only; int ticket_draws; bool hrr, client_rsa; } K[7] = {
            { "1.3, P-256", TP_SERVER_P256, TP_SERVER_P256_KEY, 0, 0, 0, 0, 4, false, false },
            { "1.3, RSA", TP_SERVER_RSA, TP_SERVER_RSA_KEY, 0, 0, 0, 0, 4, false, false },
            { "1.2, ECDHE-ECDSA", TP_SERVER_P256, TP_SERVER_P256_KEY, 0, PROVEN_TLS_VERSION_1_2, 0, 0, 3, false, false },
            { "1.2, ECDHE-RSA", TP_SERVER_RSA, TP_SERVER_RSA_KEY, 0, PROVEN_TLS_VERSION_1_2, 0, 0, 3, false, false },
            { "1.0, DHE-RSA, CBC", TP_SERVER_RSA, TP_SERVER_RSA_KEY, PROVEN_TLS_VERSION_1_0, PROVEN_TLS_VERSION_1_0, PROVEN_TLS_LEGACY_CBC | PROVEN_TLS_LEGACY_DHE, 0x0033, 0, false, false },
            /* A HelloRetryRequest to P-256: both sides make a P-256 key (make_p256_key). */
            { "1.3, P-256 after a HelloRetryRequest", TP_SERVER_P256, TP_SERVER_P256_KEY, 0, 0, 0, 0, 4, true, false },
            /* The client signs with an RSA key: its blinding and salt are drawn too. */
            { "1.3, an RSA client certificate", TP_SERVER_P256, TP_SERVER_P256_KEY, 0, 0, 0, 0, 4, false, true },
        };
        g_panics = 0;
        proven_set_panic_handler(count_panic);
        bool all = true;
        long runs = 0;
        proven_crypto_rsa_test_min_bits(1024);                  /* TP_CLIENT_RSA's key is 1024 bits */
        for (int k = 0; k < 7; ++k) {
            proven_tls_options_t co = base_options(), so = base_options();
            co.random = nth_random; co.random_ctx = &nc; so.random = nth_random; so.random_ctx = &ns;
            co.min_version = so.min_version = K[k].min ? K[k].min : PROVEN_TLS_VERSION_1_2;
            co.max_version = so.max_version = K[k].max ? K[k].max : PROVEN_TLS_VERSION_1_3;
            co.legacy = so.legacy = K[k].legacy;
            if (K[k].client_rsa) {
                co.certificate_pem = pem(TP_CLIENT_RSA); co.private_key_pem = pem(TP_CLIENT_RSA_KEY);
                so.anchors = g_anchors; so.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUIRE;
            }
            proven_tls_test_knobs(0, K[k].hrr);
            nc = (nth_t){ .left = -1 }; ns = (nth_t){ .left = -1 };
            proven_tls_config_t *cc = client_config(&co), *sc = server_config(K[k].cert, K[k].key, &so);
            proven_tls_test_only_suite12(K[k].only);
            /* side 0: the client's source fails; 1: the server's. limit: the draws of a whole run. */
            for (int side = 0; side < 2; ++side) {
                long limit = -1, lenient = 0, first_lenient = -1;
                bool suffix = true;
                for (long n = 0; limit < 0 || n <= limit; ++n) {
                    nc = (nth_t){ .left = -1 }; ns = (nth_t){ .left = -1 };
                    nth_t *bad = side ? &ns : &nc;
                    if (limit >= 0) bad->left = n;
                    g_err_c = PROVEN_OK; g_err_s = PROVEN_OK;
                    g_stash_len[0] = 0; g_stash_len[1] = 0;
                    pair_t p = { NULL, NULL };
                    const proven_err_t ec = proven_tls_client_create(cc, sv("example.test"), NULL, &p.c);
                    const proven_err_t es = proven_tls_server_create(sc, &p.s);
                    bool carried = false;
                    if (ec == PROVEN_OK && es == PROVEN_OK) {
                        pump(p.c, p.s, NULL, NULL);
                        carried = both_up(&p) && transfer(p.c, p.s, 3000, 1) && transfer(p.s, p.c, 3000, 2);
                    }
                    if (limit < 0) {                  /* the first run never fails: it counts */
                        close_pair(&p);
                        limit = bad->used;
                        if (!carried) { all = false; fprintf(stderr, "random sweep: %s does not connect at all\n", K[k].name); break; }
                        n = -1;
                        continue;
                    }
                    ++runs;
                    proven_tls_conn_t *me = side ? p.s : p.c, *other = side ? p.c : p.s;
                    const proven_err_t made = side ? es : ec;
                    const proven_err_t mine = made != PROVEN_OK ? made : proven_tls_test_error_(me);
                    const bool other_up = other && proven_tls_is_established(other) && proven_tls_test_error_(other) == PROVEN_OK;     /* for the report */
                    bool ok;
                    if (!bad->failed) ok = carried;                                     /* n past every draw */
                    else if (carried) {
                        /* Up although a draw failed: only a ticket left out may do that - on the
                         * server, in its last draws. Counted, and held to the ticket's draws below. */
                        ok = side == 1;
                        if (first_lenient < 0) first_lenient = n;
                        ++lenient;
                    } else {
                        ok = mine == PROVEN_ERR_IO;
                        if (first_lenient >= 0) suffix = false;
                    }
                    if (!ok) {
                        all = false;
                        fprintf(stderr, "random sweep: %s, the %s's draw %ld: carried %d, error %d, other up %d\n", K[k].name, side ? "server" : "client", n,
                                (int)carried, (int)mine, (int)other_up);
                    }
                    close_pair(&p);
                }
                /* The draws a server may fail and go on: those of its tickets, and only at the end. */
                if (side == 1 && (lenient != K[k].ticket_draws || !suffix || (lenient > 0 && first_lenient != limit - lenient))) {
                    all = false;
                    fprintf(stderr, "random sweep: %s: %ld draws of the server failed without ending it (from draw %ld of %ld), not the %d of its tickets\n",
                            K[k].name, lenient, first_lenient, limit, K[k].ticket_draws);
                }
            }
            proven_tls_test_only_suite12(0);
            proven_tls_test_knobs(0, false);
            proven_tls_config_destroy(cc); proven_tls_config_destroy(sc);
        }
        proven_crypto_rsa_test_min_bits(0);
        proven_set_panic_handler(NULL);
        PROVEN_TEST_INFO("random sweep: {} connections, each with one side's source failing from one draw on", PROVEN_ARG((proven_i64)runs));
        PROVEN_TEST_ASSERT(all && runs > 50, "every draw of every kind of connection, failing on either side: PROVEN_ERR_IO on that side and no connection, or a connection that carries the data", "");
        PROVEN_TEST_ASSERT(g_panics == 0, "and nothing panics", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("plaintext is not left in memory given back",
        "Records are opened in place in the input buffer. Application data is wiped when it has been read (proven_tls_read frees the buffer once drained), and a buffer that grows is wiped before its old block is freed (RFC-0068 A-7). The test allocator moves every block it reallocates and searches each block freed for the plaintext. It passes without A-7 too: what A-7 adds covers decrypted handshake and alert records, which carry nothing a test can mark.",
        "Check buf_reserve in net/src/tls13.c.");
    {
        proven_tls_config_t *cc = client_config(NULL), *sc = server_config(TP_SERVER_P256, TP_SERVER_P256_KEY, NULL);
        static char msg[16000];
        static const char mark[] = "A7-plaintext-mk!";
        for (proven_size_t i = 0; i < sizeof msg; ++i) msg[i] = mark[i % 16];
        static char got[20000];
        proven_size_t sizes[3] = { 100, 3000, 16000 }, total = 0, read_n = 0;
        pair_t p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        g_marker = mark; g_marker_freed = 0;
        for (int k = 0; k < 3; ++k) {
            (void)proven_tls_write(p.c, (proven_mem_view_t){ (const proven_byte_t *)msg, sizes[k] });
            total += sizes[k];
            pump(p.c, p.s, NULL, NULL);
            read_n += read_all(p.s, got + read_n, sizeof got - read_n);
            pump(p.c, p.s, NULL, NULL);
            read_n += read_all(p.s, got + read_n, sizeof got - read_n);
        }
        const bool all = both_up(&p) && read_n == total;
        close_pair(&p);
        const int freed = g_marker_freed;
        g_marker = NULL;
        PROVEN_TEST_ASSERT(all && freed == 0, "records of 100, 3,000 and 16,000 bytes, each fed whole after the one before was read: every byte read, and no block given back holds the plaintext", "");
        proven_tls_config_destroy(cc); proven_tls_config_destroy(sc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("what a connection holds",
        "An established connection with nothing in flight keeps its state struct and nothing else.",
        "Check which buffers are freed in proven_tls_feed, proven_tls_read and proven_tls_output_sent, and hs_free.");
    {
        proven_tls_config_t *cc = client_config(NULL), *sc = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, NULL);
        proven_size_t before = g_count.live;
        pair_t p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && transfer(p.c, p.s, 40000, 1) && transfer(p.s, p.c, 40000, 2), "a connection that has carried data", "");
        proven_size_t pair_idle = g_count.live - before;
        fprintf(stderr, "[PROVEN][TEST][INFO] an idle client and server connection together hold %u bytes\n", (unsigned)pair_idle);
        PROVEN_TEST_ASSERT(pair_idle <= 2 * 1350, "idle, the two together hold at most 2,700 bytes: no record buffer, no handshake state", "");
        close_pair(&p);
        PROVEN_TEST_ASSERT(g_count.live == before, "and nothing once destroyed", "");
        proven_tls_options_t o12 = base_options();
        o12.max_version = PROVEN_TLS_VERSION_1_2;
        proven_tls_config_t *c12 = client_config(&o12);
        before = g_count.live;
        p = connect_pair(c12, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_version(p.c) == PROVEN_TLS_VERSION_1_2 && transfer(p.c, p.s, 40000, 1) && transfer(p.s, p.c, 40000, 2), "a TLS 1.2 connection that has carried data", "");
        fprintf(stderr, "[PROVEN][TEST][INFO] an idle TLS 1.2 pair holds %u bytes\n", (unsigned)(g_count.live - before));
        PROVEN_TEST_ASSERT(g_count.live - before == pair_idle, "holds exactly what a 1.3 one does", "");
        close_pair(&p);
        PROVEN_TEST_ASSERT(g_count.live == before, "and frees it all", "");
        proven_tls_config_destroy(c12);
        proven_tls_config_destroy(sc); proven_tls_config_destroy(cc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a quiet connection gives its keys back",
        "RFC-0025 step 3: proven_tls_compact_ wipes and frees the expanded record keys and keeps what remakes them; the next call that needs them remakes them, for every AEAD suite of both versions.",
        "Check proven_tls_compact_, keys_live, seed_take and seed_give in net/src/tls13.c.");
    {
        proven_tls_options_t o12 = base_options(), o13 = base_options();
        o12.max_version = PROVEN_TLS_VERSION_1_2;
        o13.min_version = PROVEN_TLS_VERSION_1_3;
        proven_tls_config_t *c12 = client_config(&o12), *c13 = client_config(&o13), *sc = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, NULL);
        static const proven_u16 suites13[3] = { PROVEN_TLS_AES_128_GCM_SHA256, PROVEN_TLS_AES_256_GCM_SHA384, PROVEN_TLS_CHACHA20_POLY1305_SHA256 };
        static const proven_u16 suites12[3] = { 0xc02b, 0xc02c, 0xcca9 };
        bool all = true;
        proven_size_t freed_min = (proven_size_t)-1;
        for (int k = 0; k < 6; ++k) {
            const bool v13 = k < 3;
            const proven_size_t before = g_count.live;
            if (v13) proven_tls_test_knobs(suites13[k], false); else proven_tls_test_only_suite12(suites12[k - 3]);
            proven_tls_conn_t *fresh = NULL;
            PROVEN_TEST_ASSERT(proven_tls_server_create(sc, &fresh) == PROVEN_OK, "a server connection", "");
            all = all && !proven_tls_compact_(fresh);                     /* no keys yet: nothing to give back */
            proven_tls_conn_destroy(fresh);
            pair_t p = connect_pair(v13 ? c13 : c12, sc, "example.test", NULL, NULL, NULL);
            if (v13) proven_tls_test_knobs(0, false); else proven_tls_test_only_suite12(0);
            const proven_u16 want = v13 ? suites13[k] : suites12[k - 3];
            bool ok = both_up(&p) && proven_tls_cipher_suite(p.c) == want && transfer(p.c, p.s, 30000, 1) && transfer(p.s, p.c, 30000, 2);
            const proven_size_t live = g_count.live;
            ok = ok && proven_tls_compact_(p.c) && proven_tls_compact_(p.s) && proven_tls_is_compact_(p.c) && proven_tls_is_compact_(p.s);
            ok = ok && !proven_tls_compact_(p.c);                          /* compact already */
            if (live - g_count.live < freed_min) freed_min = live - g_count.live;
            /* Remade on use, both directions, and the sequence numbers carried on. */
            ok = ok && transfer(p.c, p.s, 20000, 3) && transfer(p.s, p.c, 20000, 4) && !proven_tls_is_compact_(p.c) && !proven_tls_is_compact_(p.s);
            ok = ok && g_count.live == live;
            /* Again, and a key update from the compact state (TLS 1.3). */
            ok = ok && proven_tls_compact_(p.c) && proven_tls_compact_(p.s);
            if (v13) ok = ok && proven_tls_key_update(p.c) == PROVEN_OK;
            ok = ok && transfer(p.c, p.s, 5000, 5) && transfer(p.s, p.c, 5000, 6);
            /* Destroyed while compact: nothing left behind. */
            ok = ok && proven_tls_compact_(p.c) && proven_tls_compact_(p.s);
            close_pair(&p);
            ok = ok && g_count.live == before;
            if (!ok) PROVEN_TEST_INFO("suite {} failed", PROVEN_ARG((int)want));
            all = all && ok;
        }
        fprintf(stderr, "[PROVEN][TEST][INFO] compacting a client and a server connection gives back at least %u bytes\n", (unsigned)freed_min);
        PROVEN_TEST_ASSERT(all, "for the three suites of TLS 1.3 and three of TLS 1.2: compacted, data both ways, a key update, and a destroy while compact, with nothing lost", "");
        const proven_size_t each = sizeof(proven_tls_live_keys_t) - 2 * sizeof(proven_tls_key_seed_t);
        PROVEN_TEST_ASSERT(freed_min == 2 * each && each >= 600, "each connection gives back its two expanded contexts less the seeds it keeps (over 600 bytes)", "");
        proven_tls_config_destroy(sc); proven_tls_config_destroy(c13); proven_tls_config_destroy(c12);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a wire that lies",
        "One changed bit anywhere in either direction never produces two established connections; input that is not TLS is refused at once.",
        "Check record_process, handshake_bytes and the transcript handling.");
    {
        proven_tls_config_t *cc = client_config(NULL), *sc = server_config(TP_SERVER_ED, TP_SERVER_ED_KEY, NULL);
        long total_cs = 0, total_sc = 0;
        wire_t count_cs = { .counter = &total_cs, .flip_at = -1 }, count_sc = { .counter = &total_sc, .flip_at = -1 };
        pair_t p = connect_pair(cc, sc, "example.test", NULL, &count_cs, &count_sc);
        PROVEN_TEST_ASSERT(both_up(&p) && total_cs > 200 && total_sc > 700, "a clean handshake, to learn how many bytes each side sends", "");
        close_pair(&p);
        long survived = 0, tried = 0;
        for (int dir = 0; dir < 2; ++dir) {
            long total = dir ? total_sc : total_cs;
            for (long at = 0; at < total; at += 7) {
                long n_cs = 0, n_sc = 0;
                wire_t w_cs = { .counter = &n_cs, .flip_at = dir == 0 ? at : -1 }, w_sc = { .counter = &n_sc, .flip_at = dir == 1 ? at : -1 };
                g_rng = 0x9e3779b97f4a7c15ull;                 /* the same handshake every time */
                p = connect_pair(cc, sc, "example.test", NULL, &w_cs, &w_sc);
                tried++;
                if (both_up(&p)) survived++;
                close_pair(&p);
            }
        }
        fprintf(stderr, "[PROVEN][TEST][INFO] %ld single-bit changes tried, %ld left both sides established\n", tried, survived);
        /* The only bytes whose change both sides can survive are ones neither authenticates:
         * the legacy record-version byte of a record in the clear, the ChangeCipherSpec. */
        PROVEN_TEST_ASSERT(tried > 120 && survived <= 4, "a changed bit in the handshake leaves at most the unauthenticated legacy bytes unnoticed", "");

        /* Not TLS at all. */
        proven_tls_conn_t *s = NULL;
        proven_size_t used = 0;
        static const char http[] = "GET / HTTP/1.1\r\nHost: example.test\r\n\r\n";
        PROVEN_TEST_ASSERT(proven_tls_server_create(sc, &s) == PROVEN_OK, "a server", "");
        PROVEN_TEST_ASSERT(proven_tls_feed(s, (proven_mem_view_t){ (const proven_byte_t *)http, sizeof http - 1 }, &used) == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(s) == 10,
            "an HTTP request sent to a TLS server is PROVEN_ERR_PROTOCOL after its first five bytes", "");
        proven_mem_view_t alert = proven_tls_pending_output(s);
        PROVEN_TEST_ASSERT(alert.size == 7 && alert.ptr[0] == 21 && alert.ptr[5] == 2 && alert.ptr[6] == 10, "and the alert that says so is waiting to be sent", "");
        proven_tls_conn_destroy(s);
        static const proven_byte_t huge[5] = { 22, 3, 3, 0xff, 0xff };
        PROVEN_TEST_ASSERT(proven_tls_server_create(sc, &s) == PROVEN_OK && proven_tls_feed(s, (proven_mem_view_t){ huge, 5 }, &used) == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(s) == 22,
            "a record that claims 65,535 bytes is refused on its header, before any of it is waited for", "");
        proven_tls_conn_destroy(s);
        static const proven_byte_t app_first[10] = { 23, 3, 3, 0, 5, 1, 2, 3, 4, 5 };
        PROVEN_TEST_ASSERT(proven_tls_server_create(sc, &s) == PROVEN_OK && proven_tls_feed(s, (proven_mem_view_t){ app_first, 10 }, &used) == PROVEN_ERR_PROTOCOL,
            "application data before any handshake is refused", "");
        proven_tls_conn_destroy(s);
        proven_tls_conn_t *c = NULL;
        static const proven_byte_t fatal[7] = { 21, 3, 3, 0, 2, 2, 40 };
        PROVEN_TEST_ASSERT(proven_tls_client_create(cc, sv("example.test"), NULL, &c) == PROVEN_OK && proven_tls_feed(c, (proven_mem_view_t){ fatal, 7 }, &used) == PROVEN_ERR_PROTOCOL &&
                           proven_tls_alert_received(c) == 40 && proven_tls_alert_sent(c) == -1,
            "a fatal alert from the peer ends the connection; none is sent in return", "");
        proven_tls_conn_destroy(c);
        /* A peer that sends ChangeCipherSpec without end is not making progress. */
        PROVEN_TEST_ASSERT(proven_tls_client_create(cc, sv("example.test"), NULL, &c) == PROVEN_OK, "a client", "");
        static const proven_byte_t ccs[6] = { 20, 3, 3, 0, 1, 1 };
        proven_err_t flood = PROVEN_OK;
        int taken = 0;
        while (flood == PROVEN_OK && taken < 100) { flood = proven_tls_feed(c, (proven_mem_view_t){ ccs, 6 }, &used); taken++; }
        PROVEN_TEST_ASSERT(flood == PROVEN_ERR_PROTOCOL && taken > 1 && taken <= 20, "a run of ChangeCipherSpec records is tolerated briefly and then refused", "");
        proven_tls_conn_destroy(c);
        /* A peer that asks for key updates and never reads the answers. */
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p), "a pair", "");
        {
            /* The client's own updates are KeyUpdate(not requested); to make a request the test
             * seals the message itself under the client's current sending key. */
            proven_err_t e = PROVEN_OK;
            int asked = 0;
            static proven_byte_t rec[64];
            static const proven_byte_t ask[5] = { 24, 0, 0, 1, 1 };
            proven_tls_keys_t k;
            proven_byte_t secret[48];
            proven_tls_test_peek_write(p.c, &k, secret);
            const proven_tls_suite_t *suite = proven_tls_suite_find(proven_tls_cipher_suite(p.c));
            while (e == PROVEN_OK && asked < 5000) {
                proven_size_t n = proven_tls13_seal(&k, PROVEN_TLS_CT_HANDSHAKE, (proven_mem_view_t){ ask, 5 }, rec);
                e = proven_tls_feed(p.s, (proven_mem_view_t){ rec, n }, &used);
                /* Having sent a KeyUpdate, the sender moves to its next key. */
                proven_byte_t next[48];
                proven_tls13_expand_label(suite->hash, secret, "traffic upd", (proven_mem_view_t){ next, 0 }, next, suite->hash_len);
                memcpy(secret, next, suite->hash_len);
                proven_tls13_set_keys(&k, suite, secret);
                asked++;
            }
            PROVEN_TEST_ASSERT(e == PROVEN_ERR_PROTOCOL && asked > 100 && asked < 5000 && proven_tls_pending_output(p.s).size < 200000,
                "key-update requests whose answers are never collected are refused once the unsent answers pass the output limit", "");
        }
        close_pair(&p);

        /* A second ClientHello where the server's answer was expected. */
        p = connect_pair(cc, sc, "example.test", NULL, NULL, NULL);
        PROVEN_TEST_ASSERT(both_up(&p), "a pair", "");
        proven_tls_conn_t *c2 = NULL;
        PROVEN_TEST_ASSERT(proven_tls_client_create(cc, sv("example.test"), NULL, &c2) == PROVEN_OK, "another client", "");
        proven_mem_view_t hello = proven_tls_pending_output(c2);
        PROVEN_TEST_ASSERT(proven_tls_feed(p.s, hello, &used) == PROVEN_ERR_PROTOCOL, "a handshake record in the clear on an established connection is refused", "");
        proven_tls_conn_destroy(c2);
        close_pair(&p);
        proven_tls_config_destroy(sc); proven_tls_config_destroy(cc);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("key-exchange groups",
        "RFC-0084: the list in the options is checked when the configuration is made; every pair of lists agrees on what the rule says, by a retry where it says so; TLS 1.2 passes over X25519MLKEM768; a side that takes only that group does not resume what another group made.",
        "Check proven_tls_config_create for the list, server_client_hello for the choice, client_hello_send for the shares, client_session and the ticket's acceptance for the last.");
    {
        proven_tls_config_t *c = NULL;
        proven_tls_options_t o = base_options();
        o.anchors = g_anchors;
        const proven_u16 unknown[2] = { GX, 0x001e }, twice[2] = { GX, GX }, only[1] = { GH }, four[4] = { GH, GX, GP, GX };
        o.groups = unknown; o.group_count = 2;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "a group not known (X448)", "");
        o.groups = twice;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "a group named twice", "");
        o.groups = four; o.group_count = 4;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "more groups than there are", "");
        o.groups = NULL; o.group_count = 1;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "a count and no list", "");
        o.groups = only;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_ERR_INVALID_ARG, "X25519MLKEM768 alone, with TLS 1.2 allowed: a promise a TLS 1.2 peer would walk around", "");
        o.min_version = PROVEN_TLS_VERSION_1_3;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &c) == PROVEN_OK, "and with TLS 1.3 as the least: taken", "");
        proven_tls_config_destroy(c);
        PROVEN_TEST_ASSERT(proven_tls_group(NULL) == 0, "the group of no connection is 0", "");

        /* Every list against every list. */
        static proven_tls_config_t *cc[15], *sc[15];
        int retries = 0, refusals = 0, bad = 0;
        for (int i = 0; i < 15; ++i) {
            cc[i] = groups_config(false, &GROUP_LISTS[i], PROVEN_TLS_VERSION_1_3, 0, false);
            sc[i] = groups_config(true, &GROUP_LISTS[i], PROVEN_TLS_VERSION_1_3, 0, false);
        }
        for (int i = 0; i < 15; ++i) for (int k = 0; k < 15; ++k) {
            bool retry = false;
            const proven_u16 want = groups_expect(&GROUP_LISTS[i], &GROUP_LISTS[k], &retry);
            pair_t p = { NULL, NULL };
            g_err_c = PROVEN_OK; g_err_s = PROVEN_OK; g_stash_len[0] = 0; g_stash_len[1] = 0;
            PROVEN_TEST_ASSERT(proven_tls_client_create(cc[i], sv("example.test"), NULL, &p.c) == PROVEN_OK && proven_tls_server_create(sc[k], &p.s) == PROVEN_OK && proven_tls_group(p.c) == 0, "a pair", "");
            (void)move(p.c, p.s, &g_err_s, NULL, 0);
            /* A HelloRetryRequest is a ServerHello with a fixed random: 0xcf21ad74... (RFC 8446 4.1.3). */
            const proven_mem_view_t out = proven_tls_pending_output(p.s);
            const bool retried = out.size > 15 && out.ptr[0] == 22 && out.ptr[11] == 0xcf && out.ptr[12] == 0x21 && out.ptr[13] == 0xad && out.ptr[14] == 0x74;
            pump(p.c, p.s, NULL, NULL);
            const bool ok = want ? both_up(&p) && proven_tls_group(p.c) == want && proven_tls_group(p.s) == want && retried == retry && transfer(p.c, p.s, 300, 1) && transfer(p.s, p.c, 300, 2)
                                 : !proven_tls_is_established(p.c) && !proven_tls_is_established(p.s) && proven_tls_alert_sent(p.s) == 40 && proven_tls_alert_received(p.c) == 40;
            if (!ok) { ++bad; fprintf(stderr, "  groups: client list %d, server list %d: wanted %04x retry %d, got %04x/%04x retry %d\n", i, k, want, retry, proven_tls_group(p.c), proven_tls_group(p.s), retried); }
            retries += retry; refusals += want == 0;
            close_pair(&p);
        }
        PROVEN_TEST_ASSERT(bad == 0 && retries > 0 && refusals > 0, "every pair of the fifteen lists agrees on the group the rule names, with a retry exactly where it says, or on nothing: handshake_failure", "");
        printf("  225 pairs of lists: %d by a retry, %d refused\n", retries, refusals);
        for (int i = 0; i < 15; ++i) { proven_tls_config_destroy(cc[i]); proven_tls_config_destroy(sc[i]); }

        /* TLS 1.2: the first classical group of the server's list that the client has. */
        bad = 0;
        for (int i = 1; i < 15; ++i) for (int k = 1; k < 15; ++k) {
            proven_tls_config_t *c12 = groups_config(false, &GROUP_LISTS[i], 0, i & 1 ? PROVEN_TLS_VERSION_1_2 : 0, false);
            proven_tls_config_t *s12 = groups_config(true, &GROUP_LISTS[k], 0, i & 1 ? 0 : PROVEN_TLS_VERSION_1_2, false);
            proven_u16 want = 0;
            for (int j = 0; j < GROUP_LISTS[k].n && !want; ++j) if (GROUP_LISTS[k].g[j] != GH && in_list(&GROUP_LISTS[i], GROUP_LISTS[k].g[j])) want = GROUP_LISTS[k].g[j];
            pair_t p = connect_pair(c12, s12, "example.test", NULL, NULL, NULL);
            const bool ok = want ? both_up(&p) && proven_tls_version(p.c) == PROVEN_TLS_VERSION_1_2 && proven_tls_group(p.c) == want && proven_tls_group(p.s) == want : !proven_tls_is_established(p.c);
            if (!ok) { ++bad; fprintf(stderr, "  groups, TLS 1.2: client list %d, server list %d\n", i, k); }
            close_pair(&p);
            proven_tls_config_destroy(c12); proven_tls_config_destroy(s12);
        }
        PROVEN_TEST_ASSERT(bad == 0, "TLS 1.2 passes over X25519MLKEM768 in either list, whichever side it is that has no TLS 1.3", "");

        /* A server that names a group this side's hello did not have. The server is an honest one,
         * told another list on the way: what TLS 1.2 signs is the randoms and its key, not the hello. */
        {
            const groups_t one = { { GX }, 1 }, both = { { GX, GP }, 2 };
            proven_tls_config_t *c12 = groups_config(false, &one, 0, PROVEN_TLS_VERSION_1_2, false), *s12 = groups_config(true, &both, 0, PROVEN_TLS_VERSION_1_2, false);
            pair_t p = { NULL, NULL };
            g_err_c = PROVEN_OK; g_err_s = PROVEN_OK; g_stash_len[0] = 0; g_stash_len[1] = 0;
            PROVEN_TEST_ASSERT(proven_tls_client_create(c12, sv("example.test"), NULL, &p.c) == PROVEN_OK && proven_tls_server_create(s12, &p.s) == PROVEN_OK, "a pair", "");
            static proven_byte_t hello[1024];
            const proven_mem_view_t out = proven_tls_pending_output(p.c);
            const proven_size_t n = out.size;
            PROVEN_TEST_ASSERT(n <= sizeof hello, "the hello fits", "");
            memcpy(hello, out.ptr, n);
            proven_tls_output_sent(p.c, n);
            static const proven_byte_t list[8] = { 0, 10, 0, 4, 0, 2, 0, 0x1d };
            int found = 0;
            for (proven_size_t i = 0; i + 8 <= n; ++i) if (memcmp(hello + i, list, 8) == 0) { hello[i + 7] = 0x17; ++found; }
            proven_size_t used = 0;
            PROVEN_TEST_ASSERT(found == 1 && proven_tls_feed(p.s, (proven_mem_view_t){ hello, n }, &used) == PROVEN_OK, "the server is told P-256 alone", "");
            pump(p.c, p.s, NULL, NULL);
            PROVEN_TEST_ASSERT(g_err_c == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(p.c) == 47 && !proven_tls_is_established(p.c), "a TLS 1.2 key exchange in a group this side did not list: illegal_parameter", "");
            close_pair(&p);
            proven_tls_config_destroy(c12); proven_tls_config_destroy(s12);
        }

        /* A session, and what may resume it. Rows: the client's list, then the server's, for the
         * first connection and for the second; whether the second resumes. */
        static const struct { groups_t c1, s1, c2, s2; bool resumed; const char *what; } R[] = {
            { { { GH, GX }, 2 }, { { GH, GX }, 2 }, { { GH, GX }, 2 }, { { GH, GX }, 2 }, true, "hybrid, then the same" },
            { { { GH, GX }, 2 }, { { GX }, 1 }, { { GH }, 1 }, { { GH, GX }, 2 }, false, "made under X25519: a client of the hybrid alone does not offer it" },
            { { { GX }, 1 }, { { GH, GX }, 2 }, { { GX, GH }, 2 }, { { GH }, 1 }, false, "made under X25519: a server of the hybrid alone does not take it" },
            { { { GH }, 1 }, { { GH, GX }, 2 }, { { GH }, 1 }, { { GH }, 1 }, true, "made under the hybrid: sides of the hybrid alone resume it" },
            { { { GX }, 1 }, { { GH, GX }, 2 }, { { GH, GX }, 2 }, { { GH, GX }, 2 }, true, "made under X25519, resumed with a hybrid exchange by sides that take both" },
            { { { GH, GX }, 2 }, { { GH, GX }, 2 }, { { GX }, 1 }, { { GH, GX }, 2 }, true, "made under the hybrid, resumed with X25519" },
        };
        for (proven_size_t r = 0; r < COUNT(R); ++r) {
            /* One server configuration makes the ticket and reads it: its list is changed in
             * between, as only a test can (a ticket's key does not leave its configuration). */
            proven_tls_config_t *c1 = groups_config(false, &R[r].c1, PROVEN_TLS_VERSION_1_3, 0, false), *c2 = groups_config(false, &R[r].c2, PROVEN_TLS_VERSION_1_3, 0, false);
            proven_tls_config_t *s = groups_config(true, &R[r].s1, PROVEN_TLS_VERSION_1_3, 0, false);
            proven_tls_session_t session = { 0 };
            pair_t p = connect_pair(c1, s, "example.test", &session, NULL, NULL);
            const bool first = both_up(&p) && !proven_tls_resumed(p.c);
            close_pair(&p);
            s->group_count = (proven_u8)R[r].s2.n;
            for (int i = 0; i < R[r].s2.n; ++i) s->groups[i] = R[r].s2.g[i];
            p = connect_pair(c2, s, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(first && both_up(&p) && proven_tls_resumed(p.c) == R[r].resumed && proven_tls_resumed(p.s) == R[r].resumed && proven_tls_group(p.c) == proven_tls_group(p.s) && proven_tls_group(p.c) != 0,
                R[r].what, "");
            close_pair(&p);
            proven_tls_config_destroy(c1); proven_tls_config_destroy(c2); proven_tls_config_destroy(s);
        }

        /* A record this version did not write has no group: as good as classical, where it matters. */
        {
            const groups_t both = { { GH, GX }, 2 }, hybrid = { { GH }, 1 };
            proven_tls_config_t *c1 = groups_config(false, &both, PROVEN_TLS_VERSION_1_3, 0, false), *c2 = groups_config(false, &hybrid, PROVEN_TLS_VERSION_1_3, 0, false);
            proven_tls_config_t *s = groups_config(true, &both, PROVEN_TLS_VERSION_1_3, 0, false);
            proven_tls_session_t session = { 0 };
            pair_t p = connect_pair(c1, s, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p), "a session under the hybrid", "");
            close_pair(&p);
            ((proven_tls_session_data_t *)(void *)session.opaque)->group = 0;
            const proven_tls_session_t old = session;
            p = connect_pair(c2, s, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && !proven_tls_resumed(p.c), "a record of an earlier version: not offered where only the hybrid will do", "");
            close_pair(&p);
            session = old;
            p = connect_pair(c1, s, "example.test", &session, NULL, NULL);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_resumed(p.c), "and resumed everywhere else", "");
            close_pair(&p);
            proven_tls_config_destroy(c1); proven_tls_config_destroy(c2); proven_tls_config_destroy(s);
        }

        /* 0-RTT with the default groups, the retry of a client that sends the wrong share first,
         * and every byte of a hybrid handshake arriving alone. */
        {
            proven_tls_config_t *c1 = groups_config(false, NULL, 0, 0, true), *s = groups_config(true, NULL, 0, 0, true);
            proven_tls_session_t session = { 0 };
            const wire_t slow = { .chunk = 1 };
            pair_t p = connect_take(c1, s, &session);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_group(p.c) == GH && proven_tls_group(p.s) == GH, "with nothing said about groups, X25519MLKEM768 is what two sides agree on", "");
            close_pair(&p);
            zrtt(c1, s, &session, true, pem("early words"), "an answer");
            PROVEN_TEST_ASSERT(both_up(&g_zr.p) && proven_tls_resumed(g_zr.p.c) && g_zr.got_len == 11 && memcmp(g_zr.got, "early words", 11) == 0 && g_zr.answered_early && proven_tls_group(g_zr.p.c) == GH,
                "early data over it, taken and answered before the handshake ends", "");
            close_pair(&g_zr.p);
            p = connect_pair(c1, s, "example.test", NULL, &slow, &slow);
            PROVEN_TEST_ASSERT(both_up(&p) && proven_tls_group(p.s) == GH, "and the handshake a byte at a time", "");
            close_pair(&p);
            proven_tls_config_destroy(c1); proven_tls_config_destroy(s);
        }
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("RFC 8448, through the client",
        "Two published handshakes replayed record for record: given the trace's ClientHello and key, the client must accept the server's records and send exactly the client's.",
        "Check the client path of net/src/tls13.c; the records are in tests/test_unit_tls_vectors.h.");
    {
        PROVEN_TEST_ASSERT(replay(TLSV_REPLAY_SIMPLE, COUNT(TLSV_REPLAY_SIMPLE)), "section 3: the simple 1-RTT handshake, its application data and both closes", "");
        PROVEN_TEST_ASSERT(replay(TLSV_REPLAY_COMPAT, COUNT(TLSV_REPLAY_COMPAT)), "section 7: compatibility mode, ChangeCipherSpec records included", "");
    }

    proven_cert_store_destroy(g_anchors);
    proven_cert_store_destroy(g_other_anchors);
    PROVEN_TEST_ASSERT(g_count.live == 0, "everything allocated in this test has been freed", "");
    PROVEN_TEST_PASS("the engine completes, refuses and resumes handshakes as it should, and reproduces RFC 8448.");
    return 0;
}
