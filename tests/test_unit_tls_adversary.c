/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "../net/src/proven_internal_tls.h"
#include "../crypto/src/proven_internal_cert_issue.h"
#include "test_unit_tls_pki.h"
#include <stdio.h>
#include <string.h>

/*
 * RFC-0068 M5: the TLS engine against a peer that misbehaves on purpose.
 *
 * A client and a server connection back to back in memory, their records handed across one at a
 * time, so that either side can be stopped in each state its handshake passes through. There
 * the record the peer would have sent next is replaced by one the test makes - under the keys
 * the stopped side reads with (proven_tls_test_forge_in_), so it passes the record layer - and
 * the side must refuse it: the error, the alert RFC 8446 (or RFC 5246) names, that alert as the
 * only record it writes, and every later call refused.
 *
 * Then hellos changed in the clear - taken from one side's output, changed, given to a fresh
 * peer - which must be refused at the hello, not later at Finished.
 *
 * The clock and the random source are the test's, so every run is the same run.
 */

static proven_u64 g_rng = 0x2545f4914f6cdd1dull;
static bool test_random(void *ctx, proven_byte_t *out, proven_size_t len) {
    (void)ctx;
    for (proven_size_t i = 0; i < len; ++i) {
        g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
        out[i] = (proven_byte_t)(g_rng >> 24);
    }
    return true;
}
static proven_i64 g_now = TP_NOW;
static proven_i64 test_now(void *ctx) { return *(proven_i64 *)ctx; }
static proven_mem_view_t pem(const char *s) { return (proven_mem_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }

static proven_allocator_t g_alloc;
static proven_cert_store_t *g_anchors;

static proven_tls_options_t base_options(void) {
    proven_tls_options_t o = { .alloc = g_alloc, .random = test_random, .now = test_now, .now_ctx = &g_now };
    return o;
}

#define AL_UNEXPECTED 10
#define AL_RECORD_OVERFLOW 22
#define AL_HANDSHAKE_FAILURE 40
#define AL_ILLEGAL 47
#define AL_DECODE 50
#define AL_DECRYPT 51
#define AL_PROTOCOL_VERSION 70
#define AL_UNSUPPORTED_EXTENSION 110

// -----------------------------------------------------------------------------
// Two connections, records handed across one at a time
// -----------------------------------------------------------------------------

/* q[0]: what the client wrote, for the server; q[1]: what the server wrote, for the client. */
typedef struct {
    proven_tls_conn_t *c, *s;
    proven_byte_t q[2][1 << 17];
    proven_size_t n[2];
    proven_err_t err[2];                                  /* the feed that failed, by receiver: 0 client, 1 server */
} duo_t;
static duo_t g_d;

static proven_tls_conn_t *side_conn(int side) { return side ? g_d.s : g_d.c; }

static proven_size_t rec_len(const proven_byte_t *p, proven_size_t n) {
    if (n < 5) return 0;
    proven_size_t l = 5 + (((proven_size_t)p[3] << 8) | p[4]);
    return l <= n ? l : 0;
}

/* Everything `side` has written goes to the queue toward the other. */
static void take(int side) {
    proven_tls_conn_t *from = side_conn(side);
    proven_mem_view_t out = proven_tls_pending_output(from);
    if (out.size == 0) return;
    PROVEN_TEST_ASSERT(g_d.n[side] + out.size <= sizeof g_d.q[side], "the queue holds a flight", "");
    memcpy(g_d.q[side] + g_d.n[side], out.ptr, out.size);
    g_d.n[side] += out.size;
    proven_tls_output_sent(from, out.size);
}

/* One record from `side`'s queue to the other side. */
static bool deliver(int side) {
    proven_size_t l = rec_len(g_d.q[side], g_d.n[side]), used = 0;
    if (l == 0) return false;
    const int to = !side;
    proven_err_t e = proven_tls_feed(side_conn(to), (proven_mem_view_t){ g_d.q[side], l }, &used);
    if (e != PROVEN_OK) g_d.err[to] = e;
    memmove(g_d.q[side], g_d.q[side] + l, g_d.n[side] - l);
    g_d.n[side] -= l;
    return true;
}

static void duo_free(void) {
    proven_tls_conn_destroy(g_d.c); proven_tls_conn_destroy(g_d.s);
    g_d.c = NULL; g_d.s = NULL;
}

/* A fresh pair, run until `side` (0 client, 1 server) is about to read its record number
 * `target` (from 0), or the handshake has no record left to hand on - then `target` must equal
 * the count it read. False when `target` is past the end. The client's records go first. */
static bool advance(const proven_tls_config_t *cc, const proven_tls_config_t *sc, proven_tls_session_t *session, int side, int target) {
    memset(g_d.n, 0, sizeof g_d.n);
    g_d.err[0] = g_d.err[1] = PROVEN_OK;
    PROVEN_TEST_ASSERT(proven_tls_client_create(cc, sv("example.test"), session, &g_d.c) == PROVEN_OK, "a client connection", "");
    PROVEN_TEST_ASSERT(proven_tls_server_create(sc, &g_d.s) == PROVEN_OK, "a server connection", "");
    int read = 0;
    for (;;) {
        take(0); take(1);
        const int from = rec_len(g_d.q[0], g_d.n[0]) ? 0 : rec_len(g_d.q[1], g_d.n[1]) ? 1 : -1;
        if (from < 0) break;
        if ((from == 0 ? 1 : 0) == side) {
            if (read == target) return true;
            ++read;
        }
        (void)deliver(from);
        PROVEN_TEST_ASSERT(g_d.err[0] == PROVEN_OK && g_d.err[1] == PROVEN_OK, "the handshake, record by record, is a good one", "");
    }
    return read == target;
}

/* A fresh pair stopped where `side` is first in state `name`. */
static bool stop_at(const proven_tls_config_t *cc, const proven_tls_config_t *sc, int side, const char *name) {
    for (int at = 0; advance(cc, sc, NULL, side, at); ++at) {
        if (strcmp(proven_tls_test_state_name_(proven_tls_test_state_(side_conn(side))), name) == 0) return true;
        duo_free();
    }
    duo_free();
    return false;
}

/* What a refusal is: `got` from the feed is PROVEN_ERR_PROTOCOL, `alert` was sent and is the
 * only record written, the connection is not up, and every call after it is refused. */
static bool refused(proven_tls_conn_t *r, proven_err_t got, int alert) {
    proven_mem_view_t out = proven_tls_pending_output(r);
    proven_size_t used = 0;
    const proven_byte_t junk[5] = { 23, 3, 3, 0, 0 };
    const bool ok = got == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(r) == alert && proven_tls_test_error_(r) == PROVEN_ERR_PROTOCOL &&
                    out.size > 0 && rec_len(out.ptr, out.size) == out.size && !proven_tls_is_established(r) &&
                    proven_tls_feed(r, (proven_mem_view_t){ junk, sizeof junk }, &used) == PROVEN_ERR_INVALID_STATE &&
                    proven_tls_write(r, (proven_mem_view_t){ junk, 1 }).err == PROVEN_ERR_INVALID_STATE;
    if (!ok) fprintf(stderr, "  refused? feed %d, alert sent %d (wanted %d), output %u bytes\n", (int)got, proven_tls_alert_sent(r), alert, (unsigned)out.size);
    return ok;
}

/* Give `side` the record the peer would send next, carrying `content` as `type`. g_clear: it
 * went in the clear (the side reads no keys yet). */
static bool g_clear;
static proven_err_t forge(int side, proven_byte_t type, const proven_byte_t *content, proven_size_t len) {
    static proven_byte_t rec[512];
    proven_tls_conn_t *r = side_conn(side);
    const proven_size_t n = proven_tls_test_forge_in_(r, type, (proven_mem_view_t){ content, len }, rec);
    PROVEN_TEST_ASSERT(n >= 5 + len, "the record is made", "");
    g_clear = n == 5 + len;
    proven_size_t used = 0;
    return proven_tls_feed(r, (proven_mem_view_t){ rec, n }, &used);
}

// -----------------------------------------------------------------------------
// The state matrix
// -----------------------------------------------------------------------------

/* The handshake types tried in every state: all of RFC 8446's and RFC 5246's, and one of neither. */
static const proven_byte_t TYPES[] = { 0, 1, 2, 4, 5, 8, 11, 12, 13, 14, 15, 16, 20, 24, 254, 99 };

/* What RFC 8446 Appendix A (and RFC 5246 section 7.3) let a side read in a state; every other
 * type is unexpected_message. In ESTABLISHED it depends on the version and the side: TLS 1.3
 * lets a client read NewSessionTicket and either side KeyUpdate; TLS 1.2 answers a HelloRequest
 * (client) or a ClientHello (server) with a no_renegotiation warning. The test's own types for
 * these are not judged here: test_unit_tls shows what each does with a real body. */
static bool allowed(const char *state, int side, bool v12, proven_byte_t t) {
    static const struct { const char *state; proven_byte_t types[2]; int count; } A[] = {
        { "C_WAIT_SH", { 2 }, 1 }, { "C_WAIT_EE", { 8 }, 1 }, { "C_WAIT_CERT_CR", { 11, 13 }, 2 }, { "C_WAIT_CERT", { 11 }, 1 },
        { "C_WAIT_CV", { 15 }, 1 }, { "C_WAIT_FINISHED", { 20 }, 1 },
        { "S_WAIT_CH", { 1 }, 1 }, { "S_WAIT_EOED", { 5 }, 1 }, { "S_WAIT_CERT", { 11 }, 1 }, { "S_WAIT_CV", { 15 }, 1 }, { "S_WAIT_FINISHED", { 20 }, 1 },
        { "12_C_WAIT_CERT", { 11 }, 1 }, { "12_C_WAIT_SKE", { 12 }, 1 }, { "12_C_WAIT_DONE", { 13, 14 }, 2 },
        { "12_C_WAIT_CCS", { 4 }, 1 },                    /* RFC 5077 3.3: NewSessionTicket comes before the server's ChangeCipherSpec */
        { "12_C_WAIT_FINISHED", { 20 }, 1 },
        { "12_S_WAIT_CERT", { 11 }, 1 }, { "12_S_WAIT_CKE", { 16 }, 1 }, { "12_S_WAIT_CV", { 15 }, 1 }, { "12_S_WAIT_CCS", { 0 }, 0 },
        { "12_S_WAIT_FINISHED", { 20 }, 1 },
    };
    if (strcmp(state, "ESTABLISHED") == 0) {
        if (v12) return side == 0 ? t == 0 : t == 1;
        return t == 24 || (side == 0 && t == 4);
    }
    for (proven_size_t i = 0; i < sizeof A / sizeof A[0]; ++i)
        if (strcmp(A[i].state, state) == 0) {
            for (int k = 0; k < A[i].count; ++k) if (A[i].types[k] == t) return true;
            return false;
        }
    PROVEN_TEST_ASSERT(false, "every state the test reaches is in its table", state);
    return false;
}

static bool g_seen[64];
static int g_cells, g_bad;

/* One scenario: for each point where `side` is about to read a record, each type of handshake
 * message the RFC does not allow there, an application_data record before the handshake ends,
 * an empty handshake record, and a fatal alert. Each on a fresh pair stopped at that point. */
static void matrix(const char *name, const proven_tls_config_t *cc, const proven_tls_config_t *sc, bool v12) {
    for (int side = 0; side < 2; ++side) {
        for (int at = 0;; ++at) {
            if (!advance(cc, sc, NULL, side, at)) { duo_free(); break; }
            const int st = proven_tls_test_state_(side_conn(side));
            const char *sname = proven_tls_test_state_name_(st);
            const bool up = proven_tls_is_established(side_conn(side));
            duo_free();
            if (st > 0 && st < 64) g_seen[st] = true;
            const proven_size_t kinds = sizeof TYPES / sizeof TYPES[0];
            for (proven_size_t k = 0; k < kinds + 3; ++k) {
                if (k < kinds && allowed(sname, side, v12, TYPES[k])) continue;
                if (k >= kinds && up) continue;                    /* data, empty records and alerts after the handshake: test_unit_tls */
                (void)advance(cc, sc, NULL, side, at);
                bool ok;
                const char *what;
                char label[32];
                if (k < kinds) {
                    const proven_byte_t msg[4] = { TYPES[k], 0, 0, 0 };
                    ok = refused(side_conn(side), forge(side, PROVEN_TLS_CT_HANDSHAKE, msg, 4), AL_UNEXPECTED);
                    snprintf(label, sizeof label, "handshake type %u", (unsigned)TYPES[k]);
                    what = label;
                } else if (k == kinds) {
                    const proven_byte_t data[3] = { 'G', 'E', 'T' };
                    ok = refused(side_conn(side), forge(side, PROVEN_TLS_CT_APPLICATION, data, 3), AL_UNEXPECTED);
                    what = "application data before the handshake ends";
                } else if (k == kinds + 1) {
                    /* Under keys the record is not empty (it carries its type and tag) and its
                     * content is: unexpected_message. In the clear its header says length 0,
                     * which the engine refuses before the type with record_overflow - its choice;
                     * RFC 8446 5.1 and RFC 5246 6.2.1 forbid sending one and name no alert. */
                    const proven_err_t e = forge(side, PROVEN_TLS_CT_HANDSHAKE, NULL, 0);
                    ok = refused(side_conn(side), e, g_clear ? AL_RECORD_OVERFLOW : AL_UNEXPECTED);
                    what = "an empty handshake record";
                } else {
                    /* A fatal alert from the peer: the connection ends with nothing written back. */
                    const proven_byte_t al[2] = { 2, AL_HANDSHAKE_FAILURE };
                    proven_tls_conn_t *r = side_conn(side);
                    const proven_err_t e = forge(side, PROVEN_TLS_CT_ALERT, al, 2);
                    proven_size_t used = 0;
                    ok = e == PROVEN_ERR_PROTOCOL && proven_tls_alert_received(r) == AL_HANDSHAKE_FAILURE && proven_tls_alert_sent(r) == -1 &&
                         proven_tls_pending_output(r).size == 0 && !proven_tls_is_established(r) &&
                         proven_tls_feed(r, (proven_mem_view_t){ al, 2 }, &used) == PROVEN_ERR_INVALID_STATE;
                    what = "a fatal alert";
                }
                ++g_cells;
                if (!ok) {
                    ++g_bad;
                    fprintf(stderr, "state matrix: %s, the %s in %s (record %d): %s not refused as it should be\n", name, side ? "server" : "client", sname, at, what);
                }
                duo_free();
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Hellos changed in the clear
// -----------------------------------------------------------------------------

/* One plaintext record holding one hello. ext: the offset of the extensions' two-byte length. */
typedef struct { proven_byte_t b[4096]; proven_size_t n, ext; } hello_t;

static proven_u32 be(const proven_byte_t *p, int n) { proven_u32 v = 0; for (int i = 0; i < n; ++i) v = (v << 8) | p[i]; return v; }
static void put(proven_byte_t *p, int n, proven_u32 v) { for (int i = n - 1; i >= 0; --i) { p[i] = (proven_byte_t)v; v >>= 8; } }

static bool hello_take(hello_t *h, const proven_byte_t *rec, bool client) {
    const proven_size_t l = rec_len(rec, 4096);
    if (l == 0 || l > sizeof h->b || rec[0] != PROVEN_TLS_CT_HANDSHAKE || rec[5] != (client ? 1 : 2)) return false;
    memcpy(h->b, rec, l); h->n = l;
    proven_size_t at = 9 + 2 + 32;
    at += 1 + h->b[at];                                                   /* session id */
    if (client) { at += 2 + be(h->b + at, 2); at += 1 + h->b[at]; }       /* suites, compression */
    else at += 3;                                                         /* suite, compression */
    h->ext = at;
    return at + 2 + be(h->b + at, 2) == h->n;
}

/* The offset of extension `type`'s header (its `nth` occurrence), or 0. */
static proven_size_t ext_at(const hello_t *h, proven_u16 type, int nth) {
    for (proven_size_t at = h->ext + 2; at + 4 <= h->n; at += 4 + be(h->b + at + 2, 2))
        if (be(h->b + at, 2) == type && nth-- == 0) return at;
    return 0;
}

/* Replace `del` bytes at `at` with `ins`, and fix the three lengths above them. */
static void splice(hello_t *h, proven_size_t at, proven_size_t del, const proven_byte_t *ins, proven_size_t ins_n) {
    memmove(h->b + at + ins_n, h->b + at + del, h->n - at - del);
    if (ins_n) memcpy(h->b + at, ins, ins_n);
    h->n = h->n - del + ins_n;
    put(h->b + 3, 2, (proven_u32)(h->n - 5));
    put(h->b + 6, 3, (proven_u32)(h->n - 9));
    put(h->b + h->ext, 2, (proven_u32)(h->n - h->ext - 2));
}

static proven_tls_config_t *g_cc, *g_sc;

/* A client's first ClientHello. */
static void client_hello(hello_t *h, proven_tls_session_t *session, proven_tls_conn_t **client) {
    PROVEN_TEST_ASSERT(proven_tls_client_create(g_cc, sv("example.test"), session, client) == PROVEN_OK, "a client", "");
    proven_mem_view_t out = proven_tls_pending_output(*client);
    PROVEN_TEST_ASSERT(hello_take(h, out.ptr, true), "its ClientHello is read", "");
    proven_tls_output_sent(*client, out.size);
}

/* A fresh server given `h`; refused there, with `alert`. */
static bool server_refuses(const hello_t *h, int alert) {
    proven_tls_conn_t *s = NULL;
    PROVEN_TEST_ASSERT(proven_tls_server_create(g_sc, &s) == PROVEN_OK, "a server", "");
    proven_size_t used = 0;
    const bool ok = refused(s, proven_tls_feed(s, (proven_mem_view_t){ h->b, h->n }, &used), alert);
    proven_tls_conn_destroy(s);
    return ok;
}

/* A client whose ClientHello went to a server, and the server's first record (its hello). */
static proven_tls_conn_t *g_client, *g_server;
static void server_hello(hello_t *h, const proven_tls_config_t *sc) {
    hello_t ch;
    client_hello(&ch, NULL, &g_client);
    PROVEN_TEST_ASSERT(proven_tls_server_create(sc, &g_server) == PROVEN_OK, "a server", "");
    proven_size_t used = 0;
    PROVEN_TEST_ASSERT(proven_tls_feed(g_server, (proven_mem_view_t){ ch.b, ch.n }, &used) == PROVEN_OK, "the server reads it", "");
    PROVEN_TEST_ASSERT(hello_take(h, proven_tls_pending_output(g_server).ptr, false), "and answers with a ServerHello in one record", "");
}
static bool client_refuses(const hello_t *h, int alert) {
    proven_size_t used = 0;
    const bool ok = refused(g_client, proven_tls_feed(g_client, (proven_mem_view_t){ h->b, h->n }, &used), alert);
    proven_tls_conn_destroy(g_client); proven_tls_conn_destroy(g_server);
    g_client = g_server = NULL;
    return ok;
}

/* A fresh server given `h`: 1 when its ServerHello takes the ticket (pre_shared_key in it, and
 * the connection says it resumes), 0 when it answers without it or refuses, -1 when it is unclear. */
static int server_takes_ticket(const hello_t *h) {
    proven_tls_conn_t *s = NULL;
    PROVEN_TEST_ASSERT(proven_tls_server_create(g_sc, &s) == PROVEN_OK, "a server", "");
    proven_size_t used = 0;
    const proven_err_t e = proven_tls_feed(s, (proven_mem_view_t){ h->b, h->n }, &used);
    int r = 0;
    hello_t sh;
    const proven_mem_view_t out = proven_tls_pending_output(s);
    if (e == PROVEN_OK && out.size > 0 && hello_take(&sh, out.ptr, false)) {
        const bool psk = ext_at(&sh, 41, 0) != 0;
        r = psk && proven_tls_resumed(s) ? 1 : !psk && !proven_tls_resumed(s) ? 0 : -1;
    }
    proven_tls_conn_destroy(s);
    return r;
}

/* The key_share extension's first entry: its group's offset (the key follows two bytes later). */
static proven_size_t first_share(const hello_t *h, bool client) {
    const proven_size_t at = ext_at(h, 51, 0);
    return at == 0 ? 0 : at + 4 + (client ? 2 : 0);
}

/* A key share entry at `at` made `by` bytes longer (or, negative, shorter) at its end, with the
 * lengths above it: the entry's, a client's list's, the extension's, and splice's three. */
static void share_resize(hello_t *h, proven_size_t at, int by, bool client) {
    const proven_size_t ks = ext_at(h, 51, 0), len = be(h->b + at + 2, 2);
    const proven_byte_t more[1] = { 0x55 };
    put(h->b + ks + 2, 2, (proven_u32)((int)be(h->b + ks + 2, 2) + by));
    if (client) put(h->b + ks + 4, 2, (proven_u32)((int)be(h->b + ks + 4, 2) + by));
    put(h->b + at + 2, 2, (proven_u32)((int)len + by));
    if (by > 0) splice(h, at + 4 + len, 0, more, 1);
    else splice(h, at + 4 + len - 1, 1, NULL, 0);
}

int main(void) {
    PROVEN_TEST_SUITE("the TLS engine against a peer that misbehaves",
        "RFC-0068 M5: every handshake message in every state of both sides, in TLS 1.3 and 1.2, and hellos changed in the clear; each refused at once with the alert the RFC names.",
        "Inspect client_message, server_message, client12_message, server12_message and the hello parsers of net/src/tls13.c.");

    g_alloc = proven_heap_allocator();
    PROVEN_TEST_ASSERT(tp_build(), "the test's certificates and keys are issued", "Check crypto/src/cert_issue.c.");
    PROVEN_TEST_ASSERT(proven_cert_store_create(g_alloc, &g_anchors) == PROVEN_OK && proven_cert_store_add_pem(g_anchors, pem(TP_CA), NULL) == PROVEN_OK, "trust anchors", "");

    proven_tls_options_t co = base_options(), so = base_options();
    co.anchors = g_anchors;
    /* The classical groups: one share in a hello, whose place the sections below know. The hybrid
     * has a section of its own. */
    static const proven_u16 CLASSICAL[2] = { PROVEN_TLS_GROUP_X25519, PROVEN_TLS_GROUP_P256 };
    co.groups = so.groups = CLASSICAL; co.group_count = so.group_count = 2;
    g_cc = NULL; g_sc = NULL;
    PROVEN_TEST_ASSERT(proven_tls_config_create(&co, &g_cc) == PROVEN_OK, "a client config", "");
    so.certificate_pem = pem(TP_SERVER_P256); so.private_key_pem = pem(TP_SERVER_P256_KEY);
    PROVEN_TEST_ASSERT(proven_tls_config_create(&so, &g_sc) == PROVEN_OK, "a server config", "");

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("the state matrix",
        "Both sides stopped before each record they read, in TLS 1.3 and 1.2, with and without a client certificate: every handshake type the RFC does not allow in that state, application data before the handshake ends, and an empty handshake record are refused with unexpected_message as the one record written; a fatal alert ends the connection with nothing written back. Every state of the engine is reached, or named here as not.",
        "The failing line names the scenario, the side, the state and the message. Check the state's case in client_message, server_message, client12_message or server12_message, and handshake_bytes.");
    {
        proven_tls_options_t cco = co, sso = so, c12 = co, s12 = so, cc12 = co, ss12 = so;
        cco.certificate_pem = pem(TP_CLIENT); cco.private_key_pem = pem(TP_CLIENT_KEY);
        sso.anchors = g_anchors; sso.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUIRE;
        c12.max_version = PROVEN_TLS_VERSION_1_2; s12.max_version = PROVEN_TLS_VERSION_1_2;
        cc12 = cco; cc12.max_version = PROVEN_TLS_VERSION_1_2; ss12 = sso; ss12.max_version = PROVEN_TLS_VERSION_1_2;
        proven_tls_config_t *c_auth = NULL, *s_auth = NULL, *c_12 = NULL, *s_12 = NULL, *c_auth12 = NULL, *s_auth12 = NULL;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&cco, &c_auth) == PROVEN_OK && proven_tls_config_create(&sso, &s_auth) == PROVEN_OK &&
                           proven_tls_config_create(&c12, &c_12) == PROVEN_OK && proven_tls_config_create(&s12, &s_12) == PROVEN_OK &&
                           proven_tls_config_create(&cc12, &c_auth12) == PROVEN_OK && proven_tls_config_create(&ss12, &s_auth12) == PROVEN_OK,
            "the configurations of the scenarios", "");

        matrix("TLS 1.3", g_cc, g_sc, false);
        matrix("TLS 1.3, a client certificate", c_auth, s_auth, false);
        matrix("TLS 1.2", c_12, s_12, true);
        matrix("TLS 1.2, a client certificate", c_auth12, s_auth12, true);

        /* Every state the engine has, reached above - but one, which needs early data. */
        bool every = true;
        for (int st = 1; st < proven_tls_test_state_count_(); ++st) {
            const char *n = proven_tls_test_state_name_(st);
            if (strcmp(n, "S_WAIT_EOED") == 0) continue;
            if (!g_seen[st]) { every = false; fprintf(stderr, "state matrix: %s was never reached\n", n); }
        }
        PROVEN_TEST_INFO("state matrix: {} cells", PROVEN_ARG((proven_i64)g_cells));
        PROVEN_TEST_ASSERT(every, "every state of the engine is reached but S_WAIT_EOED (it needs early data, refused there by test_unit_tls's 0-RTT cases)", "");
        PROVEN_TEST_ASSERT(g_bad == 0 && g_cells > 300, "in each, each message out of place is refused with unexpected_message, and a fatal alert ends the connection", "");
        proven_tls_config_destroy(c_auth); proven_tls_config_destroy(s_auth); proven_tls_config_destroy(c_12); proven_tls_config_destroy(s_12);
        proven_tls_config_destroy(c_auth12); proven_tls_config_destroy(s_auth12);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a ClientHello changed",
        "A server is given a ClientHello changed in the clear and must refuse it at once - with the alert RFC 8446 names, or, where it names none, the one this engine sends (said so).",
        "Check server_client_hello in net/src/tls13.c.");
    {
        hello_t h, base;
        proven_tls_conn_t *c = NULL;
        client_hello(&base, NULL, &c);
        proven_tls_conn_destroy(c);

        /* RFC 8446 4.2: no more than one extension of a type. It names no alert; this engine sends illegal_parameter. */
        h = base;
        proven_size_t at = ext_at(&h, 10, 0);
        PROVEN_TEST_ASSERT(at > 0, "the ClientHello has supported_groups", "");
        proven_byte_t copy[64];
        const proven_size_t len = 4 + be(h.b + at + 2, 2);
        PROVEN_TEST_ASSERT(len <= sizeof copy, "", "");
        memcpy(copy, h.b + at, len);
        splice(&h, at, 0, copy, len);
        PROVEN_TEST_ASSERT(server_refuses(&h, AL_ILLEGAL), "supported_groups twice: illegal_parameter (the engine's choice; RFC 8446 4.2 names none)", "");

        /* An X25519 share of zeros: the shared secret is zero (RFC 8446 7.4.2, RFC 7748 6.1). */
        h = base;
        at = first_share(&h, true);
        PROVEN_TEST_ASSERT(at > 0 && be(h.b + at, 2) == 0x001d && be(h.b + at + 2, 2) == 32, "the first key share is X25519", "");
        memset(h.b + at + 4, 0, 32);
        PROVEN_TEST_ASSERT(server_refuses(&h, AL_ILLEGAL), "an X25519 share of zeros (low order): illegal_parameter (the engine's choice; RFC 8446 7.4.2 names none)", "");

        /* A P-256 share that is not on the curve, in place of the X25519 one. */
        h = base;
        at = first_share(&h, true);
        proven_byte_t p256[4 + 65];
        put(p256, 2, 0x0017); put(p256 + 2, 2, 65); p256[4] = 4;
        for (int i = 0; i < 64; ++i) p256[5 + i] = (proven_byte_t)(i + 1);
        {
            const proven_size_t ks = ext_at(&h, 51, 0), grow = sizeof p256 - (4 + 32);
            const proven_u32 ext_len = be(h.b + ks + 2, 2), list_len = be(h.b + ks + 4, 2);
            splice(&h, at, 4 + 32, p256, sizeof p256);
            put(h.b + ks + 2, 2, ext_len + (proven_u32)grow);
            put(h.b + ks + 4, 2, list_len + (proven_u32)grow);
        }
        PROVEN_TEST_ASSERT(server_refuses(&h, AL_ILLEGAL), "a P-256 share off the curve: illegal_parameter (the engine's choice)", "");

        /* supported_versions with no version the server speaks (RFC 8446 4.2.1: protocol_version). */
        h = base;
        at = ext_at(&h, 43, 0);
        PROVEN_TEST_ASSERT(at > 0, "the ClientHello has supported_versions", "");
        const proven_byte_t odd[7] = { 0, 43, 0, 3, 2, 0x7f, 0x1c };
        splice(&h, at, 4 + be(h.b + at + 2, 2), odd, sizeof odd);
        PROVEN_TEST_ASSERT(server_refuses(&h, AL_PROTOCOL_VERSION), "supported_versions naming only a draft version: protocol_version", "");

        /* No cipher suite the server has. */
        h = base;
        at = 9 + 2 + 32;
        at += 1 + h.b[at];
        const proven_size_t suites = be(h.b + at, 2);
        for (proven_size_t i = 0; i < suites; i += 2) put(h.b + at + 2 + i, 2, 0x1304);    /* TLS_AES_128_CCM_SHA256 */
        PROVEN_TEST_ASSERT(server_refuses(&h, AL_HANDSHAKE_FAILURE), "only a suite the server does not have: handshake_failure (RFC 8446 4.1.1)", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a ServerHello changed",
        "A client is given the server's answer changed in the clear and must refuse it at once, with the alert RFC 8446 names.",
        "Check client_server_hello in net/src/tls13.c.");
    {
        hello_t h;
        server_hello(&h, g_sc);
        proven_size_t suite_at = h.ext - 3;
        put(h.b + suite_at, 2, 0x1304);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a suite the client did not offer: illegal_parameter (RFC 8446 4.1.3)", "");

        server_hello(&h, g_sc);
        proven_size_t at = ext_at(&h, 43, 0);
        PROVEN_TEST_ASSERT(at > 0 && be(h.b + at + 4, 2) == 0x0304, "the ServerHello selects TLS 1.3", "");
        put(h.b + at + 4, 2, 0x0305);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a version the client did not offer: illegal_parameter (RFC 8446 4.2.1; RFC-0068 A-12)", "");

        server_hello(&h, g_sc);
        at = ext_at(&h, 43, 0);
        put(h.b + at + 4, 2, 0x0303);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "supported_versions naming TLS 1.2: illegal_parameter (RFC 8446 4.2.1)", "");

        /* A value of three bytes: malformed, not a version. */
        server_hello(&h, g_sc);
        at = ext_at(&h, 43, 0);
        {
            const proven_byte_t three[7] = { 0, 43, 0, 3, 3, 4, 0 };
            splice(&h, at, 4 + be(h.b + at + 2, 2), three, sizeof three);
        }
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_DECODE), "supported_versions of three bytes: decode_error", "");

        server_hello(&h, g_sc);
        at = first_share(&h, false);
        PROVEN_TEST_ASSERT(at > 0 && be(h.b + at, 2) == 0x001d, "the ServerHello's share is X25519", "");
        put(h.b + at, 2, 0x0017);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a group the client offered but sent no share for: illegal_parameter (RFC 8446 4.2.8)", "");

        server_hello(&h, g_sc);
        at = first_share(&h, false);
        memset(h.b + at + 4, 0, 32);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "an X25519 share of zeros: illegal_parameter (the engine's choice; RFC 8446 7.4.2 names none)", "");

        server_hello(&h, g_sc);
        at = ext_at(&h, 51, 0);
        proven_byte_t copy[64];
        proven_size_t len = 4 + be(h.b + at + 2, 2);
        memcpy(copy, h.b + at, len);
        splice(&h, at, 0, copy, len);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "key_share twice: illegal_parameter (the engine's choice; RFC 8446 4.2 names none)", "");

        /* server_name belongs in EncryptedExtensions (RFC 8446 4.2's table): in a ServerHello it
         * is an extension recognised and out of place - illegal_parameter. */
        server_hello(&h, g_sc);
        const proven_byte_t sni[4] = { 0, 0, 0, 0 };
        splice(&h, h.n, 0, sni, sizeof sni);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "server_name in the ServerHello: illegal_parameter (RFC 8446 4.2; RFC-0068 A-12)", "");

        /* A cookie belongs in a HelloRetryRequest only: recognised and out of place. */
        server_hello(&h, g_sc);
        const proven_byte_t cookie[7] = { 0, 44, 0, 3, 0, 1, 7 };
        splice(&h, h.n, 0, cookie, sizeof cookie);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a cookie in a ServerHello that is not a retry: illegal_parameter (RFC 8446 4.2)", "");

        /* The client offers 1.2 too, so its hello carries 1.2's extensions: known, and not for a
         * 1.3 ServerHello. */
        {
            static const proven_byte_t ext12[5][5] = { { 0, 23, 0, 0 }, { 0xff, 0x01, 0, 1, 0 }, { 0, 11, 0, 0 }, { 0, 35, 0, 0 }, { 0, 22, 0, 0 } };
            static const proven_size_t ext12_n[5] = { 4, 5, 4, 4, 4 };
            bool all12 = true;
            for (int k = 0; k < 5; ++k) {
                server_hello(&h, g_sc);
                splice(&h, h.n, 0, ext12[k], ext12_n[k]);
                if (!client_refuses(&h, AL_ILLEGAL)) { all12 = false; fprintf(stderr, "  extension %u\n", (unsigned)be(ext12[k], 2)); }
            }
            PROVEN_TEST_ASSERT(all12, "extended_master_secret, renegotiation_info, ec_point_formats, session_ticket or encrypt_then_mac in a TLS 1.3 ServerHello: illegal_parameter (RFC 8446 4.2)", "");
        }

        /* The other side of the rule: a type this side does not know was never asked for. */
        server_hello(&h, g_sc);
        const proven_byte_t unknown[4] = { 0x7a, 0x7a, 0, 0 };
        splice(&h, h.n, 0, unknown, sizeof unknown);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_UNSUPPORTED_EXTENSION), "an extension of a type the client does not know: unsupported_extension (RFC 8446 4.2)", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("an EncryptedExtensions out of place",
        "TLS 1.3. The client stopped where it reads EncryptedExtensions is given one holding an extension of the ServerHello's (key_share, supported_versions) or of TLS 1.2's (extended_master_secret, session_ticket): recognised and out of place, illegal_parameter; and one of a type it does not know: unsupported_extension (RFC 8446 4.2). The control: an empty one is taken.",
        "Check client_encrypted_extensions in net/src/tls13.c.");
    {
        static const proven_u16 types[5] = { 51, 43, 23, 35, 0x7a7a };
        static const int alerts[5] = { AL_ILLEGAL, AL_ILLEGAL, AL_ILLEGAL, AL_ILLEGAL, AL_UNSUPPORTED_EXTENSION };
        bool all = true;
        for (int k = 0; k < 5; ++k) {
            PROVEN_TEST_ASSERT(stop_at(g_cc, g_sc, 0, "C_WAIT_EE"), "the client stops where EncryptedExtensions comes", "");
            proven_byte_t ee[4 + 2 + 4];
            ee[0] = 8; put(ee + 1, 3, 6); put(ee + 4, 2, 4); put(ee + 6, 2, types[k]); put(ee + 8, 2, 0);
            const bool ok = refused(g_d.c, forge(0, PROVEN_TLS_CT_HANDSHAKE, ee, sizeof ee), alerts[k]);
            if (!ok) { all = false; fprintf(stderr, "  extension %04x\n", (unsigned)types[k]); }
            duo_free();
        }
        PROVEN_TEST_ASSERT(all, "key_share, supported_versions, extended_master_secret or session_ticket in EncryptedExtensions: illegal_parameter; an unknown type: unsupported_extension", "");
        PROVEN_TEST_ASSERT(stop_at(g_cc, g_sc, 0, "C_WAIT_EE"), "", "");
        const proven_byte_t empty[6] = { 8, 0, 0, 2, 0, 0 };
        PROVEN_TEST_ASSERT(forge(0, PROVEN_TLS_CT_HANDSHAKE, empty, sizeof empty) == PROVEN_OK &&
                           strcmp(proven_tls_test_state_name_(proven_tls_test_state_(g_d.c)), "C_WAIT_CERT_CR") == 0,
                           "the control: an empty EncryptedExtensions is taken", "");
        duo_free();
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a HelloRetryRequest changed, or sent twice",
        "The server is made to ask for P-256. The client must refuse a retry for a group it already sent a share for, for one it never offered, and a second retry.",
        "Check client_server_hello's retry branch in net/src/tls13.c.");
    {
        proven_tls_test_knobs(0, true);                    /* the server will not take X25519: it asks for P-256 */
        hello_t h;
        server_hello(&h, g_sc);
        proven_size_t at = ext_at(&h, 51, 0);
        PROVEN_TEST_ASSERT(at > 0 && be(h.b + at + 2, 2) == 2 && be(h.b + at + 4, 2) == 0x0017, "a HelloRetryRequest for P-256", "");
        put(h.b + at + 4, 2, 0x001d);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a retry for X25519, whose share was sent: illegal_parameter (RFC 8446 4.2.8)", "");

        server_hello(&h, g_sc);
        put(h.b + at + 4, 2, 0x001e);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a retry for X448, never offered: illegal_parameter (RFC 8446 4.2.8)", "");

        /* The real retry, answered; then the same retry again (RFC 8446 4.1.4). */
        server_hello(&h, g_sc);
        const hello_t hrr = h;                             /* it echoes this client's session id */
        proven_size_t used = 0;
        PROVEN_TEST_ASSERT(proven_tls_feed(g_client, (proven_mem_view_t){ hrr.b, hrr.n }, &used) == PROVEN_OK && proven_tls_pending_output(g_client).size > 0,
            "the client answers the retry with a second ClientHello", "");
        proven_tls_output_sent(g_client, proven_tls_pending_output(g_client).size);
        PROVEN_TEST_ASSERT(client_refuses(&hrr, AL_UNEXPECTED), "a second HelloRetryRequest: unexpected_message (RFC 8446 4.1.4)", "");
        proven_tls_test_knobs(0, false);
        /* The server sends no cookie (it keeps its state), so a changed cookie has nothing to change here. */
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("the hybrid group X25519MLKEM768",
        "RFC 10024 section 4 and RFC-0084 4.4: each way a hybrid share can be wrong, in both directions, and retries about it, ends the connection with the alert named. A changed ciphertext has none of its own: the first protected record does not open.",
        "Check hybrid_answer, hybrid_finish, client_server_hello and server_client_hello in net/src/tls13.c.");
    {
        proven_tls_config_t *const cc0 = g_cc, *const sc0 = g_sc;
        static const proven_u16 LATE[3] = { PROVEN_TLS_GROUP_X25519, PROVEN_TLS_GROUP_X25519MLKEM768, PROVEN_TLS_GROUP_P256 };
        static const proven_u16 NO_P256[2] = { PROVEN_TLS_GROUP_X25519MLKEM768, PROVEN_TLS_GROUP_X25519 };
        proven_tls_config_t *cc_all = NULL, *cc_late = NULL, *cc_nop = NULL, *sc_all = NULL;
        proven_tls_options_t o = co;
        o.groups = NULL; o.group_count = 0;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &cc_all) == PROVEN_OK, "a client with the default groups", "");
        o.groups = LATE; o.group_count = 3;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &cc_late) == PROVEN_OK, "a client that sends only an X25519 share, and has the hybrid", "");
        o.groups = NO_P256; o.group_count = 2;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &cc_nop) == PROVEN_OK, "a client without P-256", "");
        o = so; o.groups = NULL; o.group_count = 0;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&o, &sc_all) == PROVEN_OK, "a server with the default groups", "");
        g_cc = cc_all; g_sc = sc_all;

        hello_t h, base;
        proven_tls_conn_t *c = NULL;
        client_hello(&base, NULL, &c);
        proven_tls_conn_destroy(c);
        const proven_size_t at = first_share(&base, true), x = at + 4 + 1216;
        PROVEN_TEST_ASSERT(at > 0 && be(base.b + at, 2) == 0x11ec && be(base.b + at + 2, 2) == 1216 && be(base.b + x, 2) == 0x001d && be(base.b + x + 2, 2) == 32,
            "a default ClientHello: a share of 1,216 bytes for the hybrid, then one for X25519", "");
        PROVEN_TEST_ASSERT(memcmp(base.b + at + 4 + 1184, base.b + x + 4, 32) == 0, "the X25519 value is the same in both (RFC 9954 section 3.2)", "");

        h = base; share_resize(&h, at, -1, true);
        PROVEN_TEST_ASSERT(server_refuses(&h, AL_ILLEGAL), "a client's share a byte short: illegal_parameter", "");
        h = base; share_resize(&h, at, 1, true);
        PROVEN_TEST_ASSERT(server_refuses(&h, AL_ILLEGAL), "a byte long: illegal_parameter", "");
        h = base; h.b[at + 4] = 0x01; h.b[at + 5] = (proven_byte_t)((h.b[at + 5] & 0xf0) | 0x0d);
        PROVEN_TEST_ASSERT(server_refuses(&h, AL_ILLEGAL), "the encapsulation key's first value 3329, one past the largest: illegal_parameter (FIPS 203 section 7.2)", "");
        h = base; memset(h.b + at + 4 + 1184, 0, 32);
        PROVEN_TEST_ASSERT(server_refuses(&h, AL_ILLEGAL), "its X25519 part zeros: illegal_parameter", "");
        h = base; memcpy(h.b + at + 4, base.b + at + 4 + 1184, 32); memcpy(h.b + at + 4 + 32, base.b + at + 4, 1184);
        PROVEN_TEST_ASSERT(server_refuses(&h, AL_ILLEGAL), "its parts in the wrong order (X25519 first): illegal_parameter, by the key's own check", "");

        /* The same group twice: RFC 8446 4.2.8 lets a server check; this one takes the first. */
        h = base;
        {
            static proven_byte_t twice[4 + 1216];
            memcpy(twice, base.b + at, sizeof twice);
            memset(twice + 4, 0xff, 1216);
            const proven_size_t ks = ext_at(&h, 51, 0);
            put(h.b + ks + 2, 2, be(h.b + ks + 2, 2) + (proven_u32)sizeof twice);
            put(h.b + ks + 4, 2, be(h.b + ks + 4, 2) + (proven_u32)sizeof twice);
            splice(&h, x, 0, twice, sizeof twice);
            proven_tls_conn_t *s = NULL;
            proven_size_t used = 0;
            PROVEN_TEST_ASSERT(proven_tls_server_create(g_sc, &s) == PROVEN_OK && proven_tls_feed(s, (proven_mem_view_t){ h.b, h.n }, &used) == PROVEN_OK &&
                               proven_tls_group(s) == PROVEN_TLS_GROUP_X25519MLKEM768, "a second, bad share for the hybrid after the good one: the first is what counts", "");
            proven_tls_conn_destroy(s);
        }

        server_hello(&base, g_sc);
        const proven_size_t sat = first_share(&base, false);
        PROVEN_TEST_ASSERT(sat > 0 && be(base.b + sat, 2) == 0x11ec && be(base.b + sat + 2, 2) == 1120, "the server's share: 1,120 bytes", "");
        h = base; share_resize(&h, sat, -1, false);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a server's share a byte short: illegal_parameter", "");
        server_hello(&h, g_sc); share_resize(&h, sat, 1, false);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a byte long: illegal_parameter", "");
        server_hello(&h, g_sc); memset(h.b + sat + 4 + 1088, 0, 32);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "its X25519 part zeros: illegal_parameter", "");
        server_hello(&h, g_sc); put(h.b + sat, 2, 0x0017);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a ServerHello for P-256, listed but without a share: illegal_parameter", "");

        /* One bit of the ciphertext, first and last byte: ML-KEM gives another secret and says
         * nothing, so the hello is taken and the next protected record is not. */
        for (int k = 0; k < 2; ++k) {
            server_hello(&h, g_sc);
            h.b[sat + 4 + (k ? 1087 : 0)] ^= 1;
            proven_size_t used = 0;
            PROVEN_TEST_ASSERT(proven_tls_feed(g_client, (proven_mem_view_t){ h.b, h.n }, &used) == PROVEN_OK && proven_tls_alert_sent(g_client) == -1,
                "a ServerHello with its ciphertext changed is no error by itself", "");
            const proven_mem_view_t out = proven_tls_pending_output(g_server);
            const proven_err_t e = proven_tls_feed(g_client, (proven_mem_view_t){ out.ptr + h.n, out.size - h.n }, &used);
            PROVEN_TEST_ASSERT(e == PROVEN_ERR_PROTOCOL && proven_tls_alert_sent(g_client) == 20 && !proven_tls_is_established(g_client),
                "and the record after it does not open: bad_record_mac", "");
            proven_tls_conn_destroy(g_client); proven_tls_conn_destroy(g_server);
            g_client = g_server = NULL;
        }

        /* Retries. P-256 is what this client has no share for; a retry's group is changed from it. */
        proven_tls_test_knobs(0, true);
        server_hello(&h, g_sc);
        const proven_size_t rat = ext_at(&h, 51, 0);
        PROVEN_TEST_ASSERT(rat > 0 && be(h.b + rat + 2, 2) == 2 && be(h.b + rat + 4, 2) == 0x0017, "a HelloRetryRequest for P-256", "");
        put(h.b + rat + 4, 2, 0x11ec);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a retry for the hybrid, whose share was sent: illegal_parameter", "");
        server_hello(&h, g_sc); put(h.b + rat + 4, 2, 0x001d);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a retry for X25519, whose share was sent beside it: illegal_parameter", "");
        server_hello(&h, g_sc);
        const hello_t for_p256 = h;
        proven_tls_conn_destroy(g_client); proven_tls_conn_destroy(g_server); g_client = g_server = NULL;
        proven_tls_test_knobs(0, false);
        /* The same retry to a client that has no P-256: it needs that client's session id. */
        g_cc = cc_nop;
        server_hello(&base, g_sc);
        h = for_p256;
        PROVEN_TEST_ASSERT(h.b[43] == base.b[43], "", "");
        memcpy(h.b + 44, base.b + 44, base.b[43]);
        PROVEN_TEST_ASSERT(client_refuses(&h, AL_ILLEGAL), "a retry for P-256 to a client that does not list it: illegal_parameter", "");

        /* A retry to the hybrid, and what may follow it: only the hybrid, from either side. */
        g_cc = cc_late;
        client_hello(&base, NULL, &g_client);
        proven_size_t used = 0;
        PROVEN_TEST_ASSERT(proven_tls_server_create(g_sc, &g_server) == PROVEN_OK && proven_tls_feed(g_server, (proven_mem_view_t){ base.b, base.n }, &used) == PROVEN_OK &&
                           hello_take(&h, proven_tls_pending_output(g_server).ptr, false), "an X25519 share alone, to a server that prefers the hybrid", "");
        const proven_size_t hat = ext_at(&h, 51, 0);
        PROVEN_TEST_ASSERT(hat > 0 && be(h.b + hat + 2, 2) == 2 && be(h.b + hat + 4, 2) == 0x11ec, "a HelloRetryRequest for the hybrid", "");
        proven_tls_output_sent(g_server, proven_tls_pending_output(g_server).size);
        PROVEN_TEST_ASSERT(refused(g_server, proven_tls_feed(g_server, (proven_mem_view_t){ base.b, base.n }, &used), AL_ILLEGAL), "the first hello again, still without that share: illegal_parameter (RFC 8446 4.1.2)", "");
        PROVEN_TEST_ASSERT(proven_tls_feed(g_client, (proven_mem_view_t){ h.b, h.n }, &used) == PROVEN_OK, "the client takes the retry", "");
        proven_tls_output_sent(g_client, proven_tls_pending_output(g_client).size);
        const hello_t retry = h;
        {
            /* A classical ServerHello, from a server with only those groups. */
            proven_tls_conn_t *c2 = NULL, *s2 = NULL;
            hello_t ch, sh;
            client_hello(&ch, NULL, &c2);
            PROVEN_TEST_ASSERT(proven_tls_server_create(sc0, &s2) == PROVEN_OK && proven_tls_feed(s2, (proven_mem_view_t){ ch.b, ch.n }, &used) == PROVEN_OK &&
                               hello_take(&sh, proven_tls_pending_output(s2).ptr, false), "a ServerHello for X25519", "");
            memcpy(sh.b + 44, retry.b + 44, retry.b[43]);
            memcpy(sh.b + 44 + sh.b[43], retry.b + 44 + retry.b[43], 2);          /* and the suite */
            PROVEN_TEST_ASSERT(client_refuses(&sh, AL_ILLEGAL), "a ServerHello for X25519 after a retry for the hybrid: illegal_parameter (RFC 8446 4.2.8)", "");
            proven_tls_conn_destroy(c2); proven_tls_conn_destroy(s2);
        }
        g_cc = cc0; g_sc = sc0;
        proven_tls_config_destroy(cc_all); proven_tls_config_destroy(cc_late); proven_tls_config_destroy(cc_nop); proven_tls_config_destroy(sc_all);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a resumption's binder and ticket changed",
        "A session is taken; its ClientHello is changed byte by byte. Each binder byte changed is refused with decrypt_error; each ticket byte changed is never a resumption.",
        "Check the pre_shared_key branch of server_client_hello and proven_tls_ticket_open.");
    {
        proven_tls_session_t session;
        memset(&session, 0, sizeof session);
        PROVEN_TEST_ASSERT(advance(g_cc, g_sc, &session, 0, 99) == false, "a full handshake, its ticket delivered", "");
        duo_free();

        hello_t base;
        proven_tls_conn_t *c = NULL;
        proven_tls_session_t s = session;
        client_hello(&base, &s, &c);
        proven_tls_conn_destroy(c);
        const proven_size_t psk = ext_at(&base, 41, 0);
        PROVEN_TEST_ASSERT(psk > 0 && psk + 4 + be(base.b + psk + 2, 2) == base.n, "pre_shared_key is the last extension", "");
        const proven_size_t ids = psk + 4, id_len = be(base.b + ids + 2, 2), binder_len = base.b[base.n - 33] == 32 ? 32 : 0;
        PROVEN_TEST_ASSERT(binder_len == 32 && id_len > 16, "one identity, one SHA-256 binder", "");

        bool all = true;
        for (proven_size_t i = 0; i < 32; ++i) {
            hello_t h = base;
            h.b[h.n - 32 + i] ^= 0x01;
            all = server_refuses(&h, AL_DECRYPT) && all;
        }
        PROVEN_TEST_ASSERT(all, "each of the binder's 32 bytes changed: decrypt_error", "");

        /* Whether a server took the ticket shows in its ServerHello: pre_shared_key (41) is there. */
        PROVEN_TEST_ASSERT(server_takes_ticket(&base) == 1, "the ClientHello unchanged: the server takes its ticket (its ServerHello carries pre_shared_key)", "");
        all = true;
        for (proven_size_t i = 0; i < id_len; ++i) {
            hello_t h = base;
            h.b[ids + 4 + i] ^= 0x01;
            if (server_takes_ticket(&h) != 0) { all = false; fprintf(stderr, "  ticket byte %u changed: taken\n", (unsigned)i); }
        }
        PROVEN_TEST_ASSERT(all, "each byte of the ticket changed: never a resumption", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a CertificateVerify under a scheme not offered",
        "TLS 1.3. Each side stopped where it reads the peer's CertificateVerify, which names a scheme its P-256 key cannot sign with (rsa_pkcs1_sha512) or one never offered (ecdsa_secp521r1_sha512); and a client whose server holds an RSA key, given rsa_pkcs1_sha512 - a scheme for that key, but for certificates only (RFC 8446 4.2.3). Each refused before any signature is checked.",
        "Check cv_verify and sig_check in net/src/tls13.c.");
    {
        proven_tls_options_t cco = co, sso = so;
        cco.certificate_pem = pem(TP_CLIENT); cco.private_key_pem = pem(TP_CLIENT_KEY);
        sso.anchors = g_anchors; sso.client_auth = PROVEN_TLS_CLIENT_AUTH_REQUIRE;
        proven_tls_config_t *c_auth = NULL, *s_auth = NULL;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&cco, &c_auth) == PROVEN_OK && proven_tls_config_create(&sso, &s_auth) == PROVEN_OK, "configurations", "");
        static const proven_u16 schemes[2] = { 0x0601, 0x0603 };
        bool all = true;
        for (int side = 0; side < 2; ++side)
            for (int k = 0; k < 2; ++k) {
                PROVEN_TEST_ASSERT(stop_at(c_auth, s_auth, side, side ? "S_WAIT_CV" : "C_WAIT_CV"), "the side stops where the CertificateVerify comes", "");
                proven_byte_t cv[4 + 4 + 64];
                cv[0] = 15; put(cv + 1, 3, 4 + 64); put(cv + 4, 2, schemes[k]); put(cv + 6, 2, 64);
                memset(cv + 8, 0x11, 64);
                const bool ok = refused(side_conn(side), forge(side, PROVEN_TLS_CT_HANDSHAKE, cv, sizeof cv), AL_ILLEGAL);
                if (!ok) { all = false; fprintf(stderr, "  the %s, scheme %04x\n", side ? "server" : "client", (unsigned)schemes[k]); }
                duo_free();
            }
        PROVEN_TEST_ASSERT(all, "a scheme for certificates only, or one never offered, on either side: illegal_parameter (the engine's choice; RFC 8446 4.4.3 names none)", "");
        /* The control: the scheme of the peer's P-256 key with a wrong signature goes past the
         * scheme check and fails the signature - another alert, so the one above is the scheme's. */
        for (int side = 0; side < 2; ++side) {
            PROVEN_TEST_ASSERT(stop_at(c_auth, s_auth, side, side ? "S_WAIT_CV" : "C_WAIT_CV"), "", "");
            proven_byte_t cv[4 + 4 + 64];
            cv[0] = 15; put(cv + 1, 3, 4 + 64); put(cv + 4, 2, 0x0403); put(cv + 6, 2, 64);
            memset(cv + 8, 0x11, 64);
            PROVEN_TEST_ASSERT(refused(side_conn(side), forge(side, PROVEN_TLS_CT_HANDSHAKE, cv, sizeof cv), AL_DECRYPT), "the control: ecdsa_secp256r1_sha256 with a wrong signature is decrypt_error", "");
            duo_free();
        }
        proven_tls_config_destroy(c_auth); proven_tls_config_destroy(s_auth);

        /* The PKCS #1 rule alone: the server's key is RSA, so rsa_pkcs1_sha512 fits its kind. */
        PROVEN_TEST_ASSERT(tp_build_rsa(), "the RSA identities are issued", "");
        proven_tls_options_t rso = so;
        rso.certificate_pem = pem(TP_SERVER_RSA); rso.private_key_pem = pem(TP_SERVER_RSA_KEY);
        proven_tls_config_t *s_rsa = NULL;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&rso, &s_rsa) == PROVEN_OK, "a server with an RSA key", "");
        static proven_byte_t rcv[4 + 4 + 256];
        rcv[0] = 15; put(rcv + 1, 3, 4 + 256); put(rcv + 6, 2, 256); memset(rcv + 8, 0x11, 256);
        put(rcv + 4, 2, 0x0601);
        PROVEN_TEST_ASSERT(stop_at(g_cc, s_rsa, 0, "C_WAIT_CV"), "the client stops where the server's CertificateVerify comes", "");
        PROVEN_TEST_ASSERT(refused(g_d.c, forge(0, PROVEN_TLS_CT_HANDSHAKE, rcv, sizeof rcv), AL_ILLEGAL), "rsa_pkcs1_sha512 from a server with an RSA key: illegal_parameter (the engine's choice)", "");
        duo_free();
        put(rcv + 4, 2, 0x0804);
        PROVEN_TEST_ASSERT(stop_at(g_cc, s_rsa, 0, "C_WAIT_CV"), "", "");
        PROVEN_TEST_ASSERT(refused(g_d.c, forge(0, PROVEN_TLS_CT_HANDSHAKE, rcv, sizeof rcv), AL_DECRYPT), "the control: rsa_pss_rsae_sha256 with a wrong signature is decrypt_error", "");
        duo_free();
        proven_tls_config_destroy(s_rsa);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a TLS 1.2 ClientKeyExchange with a bad point",
        "The server stopped where it reads the ClientKeyExchange of an ECDHE suite: an X25519 key of zeros (low order), one a byte short, and - with the group P-256 - a point off the curve, each refused there. The client's side is not shown: the ServerKeyExchange is signed, so a changed point fails its signature first.",
        "Check the ClientKeyExchange branch of server12_message in net/src/tls13.c.");
    {
        proven_tls_options_t c12 = co, s12 = so;
        c12.max_version = PROVEN_TLS_VERSION_1_2; s12.max_version = PROVEN_TLS_VERSION_1_2;
        proven_tls_config_t *c_12 = NULL, *s_12 = NULL;
        PROVEN_TEST_ASSERT(proven_tls_config_create(&c12, &c_12) == PROVEN_OK && proven_tls_config_create(&s12, &s_12) == PROVEN_OK, "configurations", "");
        proven_byte_t cke[4 + 1 + 65];
        /* The controls: a good key in each group is taken, and the server goes on to wait for
         * ChangeCipherSpec - so a refusal below is the key's, and the group is the one named. */
        cke[0] = 16; put(cke + 1, 3, 1 + 32); cke[4] = 32; memset(cke + 5, 0, 32); cke[5] = 9;      /* the X25519 base point */
        PROVEN_TEST_ASSERT(stop_at(c_12, s_12, 1, "12_S_WAIT_CKE"), "", "");
        PROVEN_TEST_ASSERT(forge(1, PROVEN_TLS_CT_HANDSHAKE, cke, 4 + 1 + 32) == PROVEN_OK && strcmp(proven_tls_test_state_name_(proven_tls_test_state_(g_d.s)), "12_S_WAIT_CCS") == 0,
                           "the control: the X25519 base point is taken", "");
        duo_free();
        static const proven_byte_t P256_G[65] = { 4,
            0x6B,0x17,0xD1,0xF2,0xE1,0x2C,0x42,0x47,0xF8,0xBC,0xE6,0xE5,0x63,0xA4,0x40,0xF2,0x77,0x03,0x7D,0x81,0x2D,0xEB,0x33,0xA0,0xF4,0xA1,0x39,0x45,0xD8,0x98,0xC2,0x96,
            0x4F,0xE3,0x42,0xE2,0xFE,0x1A,0x7F,0x9B,0x8E,0xE7,0xEB,0x4A,0x7C,0x0F,0x9E,0x16,0x2B,0xCE,0x33,0x57,0x6B,0x31,0x5E,0xCE,0xCB,0xB6,0x40,0x68,0x37,0xBF,0x51,0xF5 };
        proven_tls_test_knobs(0, true);
        PROVEN_TEST_ASSERT(stop_at(c_12, s_12, 1, "12_S_WAIT_CKE"), "", "");
        put(cke + 1, 3, 1 + 65); cke[4] = 65; memcpy(cke + 5, P256_G, 65);
        PROVEN_TEST_ASSERT(forge(1, PROVEN_TLS_CT_HANDSHAKE, cke, sizeof cke) == PROVEN_OK && strcmp(proven_tls_test_state_name_(proven_tls_test_state_(g_d.s)), "12_S_WAIT_CCS") == 0,
                           "the control: with the server refusing X25519, the P-256 generator is taken", "");
        duo_free();
        proven_tls_test_knobs(0, false);
        put(cke + 1, 3, 1 + 32); cke[4] = 32; memset(cke + 5, 0, 32);
        PROVEN_TEST_ASSERT(stop_at(c_12, s_12, 1, "12_S_WAIT_CKE"), "the server stops where the ClientKeyExchange comes", "");
        PROVEN_TEST_ASSERT(refused(g_d.s, forge(1, PROVEN_TLS_CT_HANDSHAKE, cke, 4 + 1 + 32), AL_ILLEGAL), "an X25519 key of zeros: illegal_parameter (the engine's choice; RFC 8422 5.11 names none)", "");
        duo_free();
        put(cke + 1, 3, 1 + 31); cke[4] = 31;
        PROVEN_TEST_ASSERT(stop_at(c_12, s_12, 1, "12_S_WAIT_CKE"), "", "");
        PROVEN_TEST_ASSERT(refused(g_d.s, forge(1, PROVEN_TLS_CT_HANDSHAKE, cke, 4 + 1 + 31), AL_ILLEGAL), "an X25519 key of 31 bytes: illegal_parameter (the engine's choice)", "");
        duo_free();
        proven_tls_test_knobs(0, true);                    /* the server will not take X25519: P-256 */
        PROVEN_TEST_ASSERT(stop_at(c_12, s_12, 1, "12_S_WAIT_CKE"), "", "");
        put(cke + 1, 3, 1 + 65); cke[4] = 65; cke[5] = 4;
        for (int i = 0; i < 64; ++i) cke[6 + i] = (proven_byte_t)(i + 1);
        PROVEN_TEST_ASSERT(refused(g_d.s, forge(1, PROVEN_TLS_CT_HANDSHAKE, cke, sizeof cke), AL_ILLEGAL), "a P-256 point off the curve: illegal_parameter (RFC 8422 5.11 names none; the engine's choice)", "");
        duo_free();
        proven_tls_test_knobs(0, false);
        proven_tls_config_destroy(c_12); proven_tls_config_destroy(s_12);
    }

    proven_tls_config_destroy(g_cc); proven_tls_config_destroy(g_sc);
    proven_cert_store_destroy(g_anchors);
    PROVEN_TEST_PASS("the engine refuses each message out of place and each changed hello at once, with the RFC's alert.");
    return 0;
}
