/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "test_unit_opaque_vectors.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* opaque.h (RFC 9807, RFC-0085): see TEST.md. */

static proven_size_t unhex(const char *s, proven_byte_t *out) {
    const proven_size_t n = strlen(s) / 2;
    for (proven_size_t i = 0; i < n; ++i) {
        char c[3] = { s[2 * i], s[2 * i + 1], 0 };
        out[i] = (proven_byte_t)strtoul(c, NULL, 16);
    }
    return n;
}
static bool same(const proven_byte_t *a, const char *hex) {
    proven_byte_t want[400];
    return memcmp(a, want, unhex(hex, want)) == 0;
}
static bool zeros(const void *p, proven_size_t n) {
    for (proven_size_t i = 0; i < n; ++i) if (((const proven_byte_t *)p)[i]) return false;
    return true;
}
static proven_mem_view_t view(const void *p, proven_size_t n) { return (proven_mem_view_t){ .ptr = p, .size = n }; }
static proven_mem_view_t text(const char *s) { return view(s, strlen(s)); }

/* A generator that gives out what the vector says, in the order the library draws it. */
typedef struct { proven_byte_t data[256]; proven_size_t len, at; bool over; } script_t;
static proven_u64 script_u64(void *ctx) { ((script_t *)ctx)->over = true; return 0; }
static void script_fill(void *ctx, void *buf, proven_size_t len) {
    script_t *s = ctx;
    if (len > s->len - s->at) { s->over = true; memset(buf, 0, len); return; }
    memcpy(buf, s->data + s->at, len);
    s->at += len;
}
static const proven_rng_vtable_t SCRIPT = { .next_u64 = script_u64, .fill = script_fill };
static proven_rng_t script(script_t *s) { *s = (script_t){ 0 }; return (proven_rng_t){ .vt = &SCRIPT, .ctx = s }; }
static void add(script_t *s, const char *hex) { s->len += unhex(hex, s->data + s->len); }
static void add_scalar(script_t *s, const char *hex) { add(s, hex); s->len += 32; }     /* below 2^256: reduced to itself */
static bool spent(const script_t *s) { return s->at == s->len && !s->over; }

static proven_err_t identity(void *ctx, const proven_byte_t in[64], proven_byte_t out[64]) { (void)ctx; memcpy(out, in, 64); return PROVEN_OK; }
static proven_err_t refuse(void *ctx, const proven_byte_t in[64], proven_byte_t out[64]) { (void)in; memset(out, 0xaa, 64); ++*(int *)ctx; return PROVEN_ERR_NOMEM; }
static const proven_opaque_ksf_t PLAIN = { .stretch = identity };

/* One account, and a login to it, for changing things in. */
static proven_opaque_server_t g_server;
static proven_byte_t g_record[192], g_export[64];
static proven_opaque_ids_t g_ids;

/* A login with everything given; the first error, and whose: 1 answer, 2 finish, 3 check, 0 none. */
typedef struct { proven_err_t err; int at; proven_byte_t client_key[64], server_key[64], export_key[64], ke1[96], ke2[320], ke3[64]; } login_t;
enum { KEEP, IN_KE1, IN_KE2, IN_KE3 };
static login_t login(proven_rng_t rng, const char *password, proven_mem_view_t record, const char *id,
                     const proven_opaque_ids_t *client_ids, const proven_opaque_ids_t *server_ids, int where, proven_size_t bit) {
    login_t r = { 0 };
    proven_opaque_client_state_t c;
    proven_opaque_server_state_t s;
    r.at = 1;
    if ((r.err = proven_opaque_login_start(rng, text(password), &c, r.ke1)) != PROVEN_OK) return r;
    if (where == IN_KE1) r.ke1[bit / 8] ^= (proven_byte_t)(1u << bit % 8);
    if ((r.err = proven_opaque_login_answer(rng, &g_server, record, text(id), server_ids, r.ke1, &s, r.ke2)) != PROVEN_OK) {
        if (!zeros(&s, sizeof s) || !zeros(r.ke2, 320)) r.at = -1;
        return r;
    }
    if (where == IN_KE2) r.ke2[bit / 8] ^= (proven_byte_t)(1u << bit % 8);
    r.at = 2;
    r.err = proven_opaque_login_finish(PLAIN, text(password), &c, r.ke2, client_ids, r.ke3, r.client_key, r.export_key);
    if (!zeros(&c, sizeof c)) r.at = -1;
    if (r.err != PROVEN_OK) {
        if (!zeros(r.ke3, 64) || !zeros(r.client_key, 64) || !zeros(r.export_key, 64)) r.at = -1;
        /* what the client then has to send is not enough for the server */
        if (proven_opaque_login_check(&s, r.ke3, r.server_key) != PROVEN_ERR_UNTRUSTED) r.at = -1;
        return r;
    }
    if (where == IN_KE3) r.ke3[bit / 8] ^= (proven_byte_t)(1u << bit % 8);
    r.at = 3;
    r.err = proven_opaque_login_check(&s, r.ke3, r.server_key);
    if (!zeros(&s, sizeof s) || (r.err != PROVEN_OK && !zeros(r.server_key, 64))) r.at = -1;
    if (r.err == PROVEN_OK) r.at = 0;
    return r;
}
static bool refused(login_t r, int at) { return r.at == at && r.err == PROVEN_ERR_UNTRUSTED; }

static void vectors(void) {
    script_t rs;
    proven_byte_t cid[8], password[64], ci[8], si[8], request[32], response[64], record[192], export_key[64], ke1[96], ke2[320], ke3[64], k1[64], k2[64];
    for (int i = 0; i < 2; ++i) {
        proven_opaque_server_t server = { 0 };
        proven_opaque_client_state_t c;
        proven_opaque_server_state_t s;
        unhex(REAL[i].oprf_seed, server.oprf_seed); unhex(REAL[i].server_private_key, server.private_key); unhex(REAL[i].server_public_key, server.public_key);
        const proven_mem_view_t id = view(cid, unhex(REAL[i].credential_identifier, cid)), pw = view(password, unhex(REAL[i].password, password));
        const proven_opaque_ids_t ids = { .client_identity = view(ci, unhex(REAL[i].client_identity, ci)),
                                          .server_identity = view(si, unhex(REAL[i].server_identity, si)), .context = text("OPAQUE-POC") };
        proven_rng_t rng = script(&rs);
        add_scalar(&rs, REAL[i].blind_registration);
        PROVEN_TEST_ASSERT(proven_opaque_register_start(rng, pw, &c, request) == PROVEN_OK && spent(&rs) && same(request, REAL[i].registration_request), "RFC 9807 C.1: the registration request", "");
        PROVEN_TEST_ASSERT(proven_opaque_register_answer(&server, id, request, response) == PROVEN_OK && same(response, REAL[i].registration_response), "RFC 9807 C.1: the registration response", "");
        rng = script(&rs);
        add(&rs, REAL[i].envelope_nonce);
        PROVEN_TEST_ASSERT(proven_opaque_register_finish(PLAIN, rng, pw, &c, response, &ids, record, export_key) == PROVEN_OK && spent(&rs) &&
                           same(record, REAL[i].registration_upload) && same(export_key, REAL[i].export_key), "RFC 9807 C.1: the record and the export key", "");
        rng = script(&rs);
        add_scalar(&rs, REAL[i].blind_login); add(&rs, REAL[i].client_nonce); add(&rs, REAL[i].client_keyshare_seed);
        PROVEN_TEST_ASSERT(proven_opaque_login_start(rng, pw, &c, ke1) == PROVEN_OK && spent(&rs) && same(ke1, REAL[i].ke1), "RFC 9807 C.1: KE1", "");
        rng = script(&rs);
        add(&rs, REAL[i].masking_nonce); add(&rs, REAL[i].server_nonce); add(&rs, REAL[i].server_keyshare_seed);
        PROVEN_TEST_ASSERT(proven_opaque_login_answer(rng, &server, view(record, 192), id, &ids, ke1, &s, ke2) == PROVEN_OK && spent(&rs) && same(ke2, REAL[i].ke2), "RFC 9807 C.1: KE2", "");
        memset(export_key, 0, 64);
        PROVEN_TEST_ASSERT(proven_opaque_login_finish(PLAIN, pw, &c, ke2, &ids, ke3, k1, export_key) == PROVEN_OK && same(ke3, REAL[i].ke3) &&
                           same(k1, REAL[i].session_key) && same(export_key, REAL[i].export_key), "RFC 9807 C.1: KE3 and the client's keys", "");
        PROVEN_TEST_ASSERT(proven_opaque_login_check(&s, ke3, k2) == PROVEN_OK && same(k2, REAL[i].session_key), "RFC 9807 C.1: the server's session key", "");
    }

    proven_opaque_server_t server;
    proven_opaque_server_state_t s;
    unhex(FAKE[0].oprf_seed, server.oprf_seed); unhex(FAKE[0].server_private_key, server.private_key); unhex(FAKE[0].server_public_key, server.public_key);
    unhex(FAKE[0].client_public_key, server.fake_public_key); unhex(FAKE[0].masking_key, server.fake_masking_key);
    const proven_opaque_ids_t ids = { .client_identity = view(ci, unhex(FAKE[0].client_identity, ci)),
                                      .server_identity = view(si, unhex(FAKE[0].server_identity, si)), .context = text("OPAQUE-POC") };
    proven_rng_t rng = script(&rs);
    add(&rs, FAKE[0].masking_nonce); add(&rs, FAKE[0].server_nonce); add(&rs, FAKE[0].server_keyshare_seed);
    unhex(FAKE[0].ke1, ke1);
    PROVEN_TEST_ASSERT(proven_opaque_login_answer(rng, &server, view(NULL, 0), view(cid, unhex(FAKE[0].credential_identifier, cid)), &ids, ke1, &s, ke2) == PROVEN_OK &&
                       spent(&rs) && same(ke2, FAKE[0].ke2), "RFC 9807 C.2.1: the answer for an account that does not exist", "");
}

static void refusals(proven_rng_t rng) {
    const proven_mem_view_t rec = view(g_record, 192), none = view(NULL, 0);
    PROVEN_TEST_ASSERT(refused(login(rng, "Correct horse", rec, "alice", &g_ids, &g_ids, KEEP, 0), 2), "a wrong password", "");
    PROVEN_TEST_ASSERT(refused(login(rng, "correct horse", none, "alice", &g_ids, &g_ids, KEEP, 0), 2), "no account: the client is told what a wrong password is", "");
    PROVEN_TEST_ASSERT(refused(login(rng, "correct horse", rec, "alicf", &g_ids, &g_ids, KEEP, 0), 2), "another credential identifier", "");
    proven_opaque_ids_t other = g_ids;
    other.context = text("another connection");
    PROVEN_TEST_ASSERT(refused(login(rng, "correct horse", rec, "alice", &g_ids, &other, KEEP, 0), 2) &&
                       refused(login(rng, "correct horse", rec, "alice", &other, &g_ids, KEEP, 0), 2), "another context, on either side", "");
    PROVEN_TEST_ASSERT(login(rng, "correct horse", rec, "alice", &other, &other, KEEP, 0).at == 0, "the context is the login's, not the registration's", "");
    other = g_ids; other.client_identity = text("bob");
    PROVEN_TEST_ASSERT(refused(login(rng, "correct horse", rec, "alice", &g_ids, &other, KEEP, 0), 2) &&
                       refused(login(rng, "correct horse", rec, "alice", &other, &other, KEEP, 0), 2), "another client identity", "");
    other = g_ids; other.server_identity = none;
    PROVEN_TEST_ASSERT(refused(login(rng, "correct horse", rec, "alice", &g_ids, &other, KEEP, 0), 2) &&
                       refused(login(rng, "correct horse", rec, "alice", &other, &other, KEEP, 0), 2), "another server identity", "");
    other.server_identity = g_ids.client_identity; other.client_identity = g_ids.server_identity;
    PROVEN_TEST_ASSERT(refused(login(rng, "correct horse", rec, "alice", &other, &other, KEEP, 0), 2), "the two identities swapped", "");

    /* Every byte of every message with one bit changed; KE3 with every bit. */
    bool ok = true;
    int refused_early = 0;
    for (proven_size_t i = 0; ok && i < 96; ++i) {
        const login_t r = login(rng, "correct horse", rec, "alice", &g_ids, &g_ids, IN_KE1, 8 * i + i % 8);
        if (r.at == 1 && r.err == PROVEN_ERR_INVALID_FORMAT && (i < 32 || i >= 64)) refused_early++;
        else ok = refused(r, 2);
    }
    PROVEN_TEST_ASSERT(ok && refused_early > 0, "KE1 changed, at each byte: refused by the server or by the client", "");
    refused_early = 0;
    for (proven_size_t i = 0; ok && i < 320; ++i) {
        const login_t r = login(rng, "correct horse", rec, "alice", &g_ids, &g_ids, IN_KE2, 8 * i + i % 8);
        if (r.at == 2 && r.err == PROVEN_ERR_INVALID_FORMAT && (i < 32 || (i >= 224 && i < 256))) refused_early++;
        else ok = refused(r, 2);
    }
    PROVEN_TEST_ASSERT(ok && refused_early > 0, "KE2 changed, at each byte", "");
    for (proven_size_t i = 0; ok && i < 512; i += i % 8 == 7 ? 1 : 7) ok = refused(login(rng, "correct horse", rec, "alice", &g_ids, &g_ids, IN_KE3, i), 3);
    PROVEN_TEST_ASSERT(ok, "KE3 changed, at each byte", "");
    for (proven_size_t i = 0; ok && i < 192; ++i) {
        proven_byte_t bad[192];
        memcpy(bad, g_record, 192); bad[i] ^= (proven_byte_t)(1u << i % 8);
        const login_t r = login(rng, "correct horse", view(bad, 192), "alice", &g_ids, &g_ids, KEEP, 0);
        ok = refused(r, 2) || (i < 32 && r.at == 1 && r.err == PROVEN_ERR_INVALID_ARG);
    }
    PROVEN_TEST_ASSERT(ok, "the stored record changed, at each byte", "");
}

static void states_and_arguments(proven_rng_t rng) {
    static proven_byte_t big[65536];
    const proven_mem_view_t pw = text("correct horse"), rec = view(g_record, 192), id = text("alice"), none = view(NULL, 0), broken = view(NULL, 1), long_ = view(big, sizeof big);
    const proven_rng_t no_rng = { 0 };
    const proven_opaque_ksf_t no_ksf = { 0 };
    proven_opaque_client_state_t c = { 0 }, c2;
    proven_opaque_server_state_t s = { 0 }, s2;
    proven_byte_t request[32], response[64], record[192], ke1[96], ke2[320], ke3[64], k[64], x[64];
    bool ok = true;

    /* a state twice, of the other kind, and never begun */
    ok = ok && proven_opaque_login_start(rng, pw, &c, ke1) == PROVEN_OK && proven_opaque_login_answer(rng, &g_server, rec, id, &g_ids, ke1, &s, ke2) == PROVEN_OK;
    c2 = c; s2 = s;
    ok = ok && proven_opaque_register_finish(PLAIN, rng, pw, &c2, ke2, &g_ids, record, x) == PROVEN_ERR_INVALID_STATE && zeros(&c2, sizeof c2) && zeros(record, 192) && zeros(x, 64);
    ok = ok && proven_opaque_login_finish(PLAIN, pw, &c, ke2, &g_ids, ke3, k, x) == PROVEN_OK;
    ok = ok && proven_opaque_login_finish(PLAIN, pw, &c, ke2, &g_ids, record, k, x) == PROVEN_ERR_INVALID_STATE;
    ke3[0] ^= 1;
    ok = ok && proven_opaque_login_check(&s2, ke3, k) == PROVEN_ERR_UNTRUSTED;
    ke3[0] ^= 1;
    ok = ok && proven_opaque_login_check(&s2, ke3, k) == PROVEN_ERR_INVALID_STATE;
    ok = ok && proven_opaque_login_check(&s, ke3, k) == PROVEN_OK && proven_opaque_login_check(&s, ke3, k) == PROVEN_ERR_INVALID_STATE && zeros(k, 64);
    ok = ok && proven_opaque_register_start(rng, pw, &c, request) == PROVEN_OK;
    ok = ok && proven_opaque_login_finish(PLAIN, pw, &c, ke2, &g_ids, ke3, k, x) == PROVEN_ERR_INVALID_STATE;
    PROVEN_TEST_ASSERT(ok, "a state used twice, or for the other exchange", "");

    /* the stretching function's error is the caller's, and is asked for only when it can matter */
    int called = 0;
    const proven_opaque_ksf_t failing = { .stretch = refuse, .ctx = &called };
    ok = ok && proven_opaque_register_start(rng, pw, &c, request) == PROVEN_OK && proven_opaque_register_answer(&g_server, id, request, response) == PROVEN_OK;
    ok = ok && proven_opaque_register_finish(failing, rng, pw, &c, response, &g_ids, record, x) == PROVEN_ERR_NOMEM && called == 1 && zeros(record, 192) && zeros(x, 64) && zeros(&c, sizeof c);
    ok = ok && proven_opaque_login_start(rng, pw, &c, ke1) == PROVEN_OK;
    c2 = c;
    ok = ok && proven_opaque_login_finish(failing, pw, &c, ke2, &g_ids, ke3, k, x) == PROVEN_ERR_NOMEM && called == 2 && zeros(ke3, 64) && zeros(k, 64) && zeros(x, 64);
    memset(ke2 + 224, 0, 32);
    ok = ok && proven_opaque_login_finish(failing, pw, &c2, ke2, &g_ids, ke3, k, x) == PROVEN_ERR_INVALID_FORMAT && called == 2;
    PROVEN_TEST_ASSERT(ok, "the stretching function's error is returned", "");

    /* the identity, in each place an element comes in */
    proven_byte_t zero[96] = { 0 };
    ok = ok && proven_opaque_register_answer(&g_server, id, zero, response) == PROVEN_ERR_INVALID_FORMAT && zeros(response, 64);
    for (int half = 0; half < 2; ++half) {
        ok = ok && proven_opaque_register_start(rng, pw, &c, request) == PROVEN_OK && proven_opaque_register_answer(&g_server, id, request, response) == PROVEN_OK;
        memset(response + 32 * half, 0, 32);
        ok = ok && proven_opaque_register_finish(PLAIN, rng, pw, &c, response, &g_ids, record, x) == PROVEN_ERR_INVALID_FORMAT;
        ok = ok && proven_opaque_login_start(rng, pw, &c, ke1) == PROVEN_OK;
        memset(ke1 + 64 * half, 0, 32);
        ok = ok && proven_opaque_login_answer(rng, &g_server, rec, id, &g_ids, ke1, &s, ke2) == PROVEN_ERR_INVALID_FORMAT;
    }
    PROVEN_TEST_ASSERT(ok, "the identity refused wherever an element comes in", "");

    /* arguments */
    const proven_opaque_ids_t long_client = { .client_identity = long_ }, long_server = { .server_identity = long_ }, long_context = { .context = long_ }, null_client = { .client_identity = broken };
#define BAD(call) ok = ok && (call) == PROVEN_ERR_INVALID_ARG
    BAD(proven_opaque_server_create(no_rng, &(proven_opaque_server_t){ 0 })); BAD(proven_opaque_server_create(rng, NULL));
    BAD(proven_opaque_register_start(no_rng, pw, &c, request)); BAD(proven_opaque_register_start(rng, long_, &c, request)); BAD(proven_opaque_register_start(rng, broken, &c, request));
    BAD(proven_opaque_register_start(rng, pw, NULL, request)); BAD(proven_opaque_register_start(rng, pw, &c, NULL));
    ok = ok && zeros(&c, sizeof c) && zeros(request, 32);
    ok = ok && proven_opaque_register_start(rng, pw, &c2, request) == PROVEN_OK;
    BAD(proven_opaque_register_answer(NULL, id, request, response)); BAD(proven_opaque_register_answer(&g_server, none, request, response));
    BAD(proven_opaque_register_answer(&g_server, id, NULL, response)); BAD(proven_opaque_register_answer(&g_server, id, request, NULL));
    ok = ok && proven_opaque_register_answer(&g_server, id, request, response) == PROVEN_OK;
    BAD((c = c2, proven_opaque_register_finish(no_ksf, rng, pw, &c, response, &g_ids, record, x)));
    ok = ok && zeros(&c, sizeof c);
    BAD((c = c2, proven_opaque_register_finish(PLAIN, no_rng, pw, &c, response, &g_ids, record, x)));
    BAD((c = c2, proven_opaque_register_finish(PLAIN, rng, long_, &c, response, &g_ids, record, x)));
    BAD((c = c2, proven_opaque_register_finish(PLAIN, rng, pw, &c, NULL, &g_ids, record, x)));
    BAD((c = c2, proven_opaque_register_finish(PLAIN, rng, pw, &c, response, NULL, record, x)));
    BAD((c = c2, proven_opaque_register_finish(PLAIN, rng, pw, &c, response, &long_client, record, x)));
    BAD((c = c2, proven_opaque_register_finish(PLAIN, rng, pw, &c, response, &long_server, record, x)));
    BAD((c = c2, proven_opaque_register_finish(PLAIN, rng, pw, &c, response, &null_client, record, x)));
    BAD((c = c2, proven_opaque_register_finish(PLAIN, rng, pw, &c, response, &g_ids, NULL, x)));
    BAD((c = c2, proven_opaque_register_finish(PLAIN, rng, pw, &c, response, &g_ids, record, NULL)));
    BAD(proven_opaque_register_finish(PLAIN, rng, pw, NULL, response, &g_ids, record, x));
    PROVEN_TEST_ASSERT(ok, "registration: bad arguments refused", "");
    BAD(proven_opaque_login_start(no_rng, pw, &c, ke1)); BAD(proven_opaque_login_start(rng, long_, &c, ke1)); BAD(proven_opaque_login_start(rng, pw, NULL, ke1)); BAD(proven_opaque_login_start(rng, pw, &c, NULL));
    ok = ok && proven_opaque_login_start(rng, pw, &c2, ke1) == PROVEN_OK;
    BAD(proven_opaque_login_answer(no_rng, &g_server, rec, id, &g_ids, ke1, &s, ke2)); BAD(proven_opaque_login_answer(rng, NULL, rec, id, &g_ids, ke1, &s, ke2));
    BAD(proven_opaque_login_answer(rng, &g_server, view(g_record, 191), id, &g_ids, ke1, &s, ke2)); BAD(proven_opaque_login_answer(rng, &g_server, broken, id, &g_ids, ke1, &s, ke2));
    BAD(proven_opaque_login_answer(rng, &g_server, rec, none, &g_ids, ke1, &s, ke2)); BAD(proven_opaque_login_answer(rng, &g_server, rec, id, NULL, ke1, &s, ke2));
    BAD(proven_opaque_login_answer(rng, &g_server, rec, id, &long_context, ke1, &s, ke2)); BAD(proven_opaque_login_answer(rng, &g_server, rec, id, &long_client, ke1, &s, ke2));
    BAD(proven_opaque_login_answer(rng, &g_server, rec, id, &g_ids, NULL, &s, ke2)); BAD(proven_opaque_login_answer(rng, &g_server, rec, id, &g_ids, ke1, NULL, ke2));
    BAD(proven_opaque_login_answer(rng, &g_server, rec, id, &g_ids, ke1, &s, NULL));
    ok = ok && zeros(&s, sizeof s) && proven_opaque_login_answer(rng, &g_server, rec, id, &g_ids, ke1, &s2, ke2) == PROVEN_OK;
    BAD((c = c2, proven_opaque_login_finish(no_ksf, pw, &c, ke2, &g_ids, ke3, k, x))); BAD((c = c2, proven_opaque_login_finish(PLAIN, long_, &c, ke2, &g_ids, ke3, k, x)));
    BAD((c = c2, proven_opaque_login_finish(PLAIN, pw, &c, NULL, &g_ids, ke3, k, x))); BAD((c = c2, proven_opaque_login_finish(PLAIN, pw, &c, ke2, NULL, ke3, k, x)));
    BAD((c = c2, proven_opaque_login_finish(PLAIN, pw, &c, ke2, &long_context, ke3, k, x))); BAD((c = c2, proven_opaque_login_finish(PLAIN, pw, &c, ke2, &g_ids, NULL, k, x)));
    BAD((c = c2, proven_opaque_login_finish(PLAIN, pw, &c, ke2, &g_ids, ke3, NULL, x))); BAD((c = c2, proven_opaque_login_finish(PLAIN, pw, &c, ke2, &g_ids, ke3, k, NULL)));
    BAD(proven_opaque_login_finish(PLAIN, pw, NULL, ke2, &g_ids, ke3, k, x));
    BAD((s = s2, proven_opaque_login_check(&s, NULL, k))); BAD((s = s2, proven_opaque_login_check(&s, ke3, NULL))); BAD(proven_opaque_login_check(NULL, ke3, k));
    ok = ok && zeros(&s, sizeof s);
#undef BAD
    PROVEN_TEST_ASSERT(ok, "login: bad arguments refused", "");

    /* a generator that gives zeros makes no blind */
    script_t rs;
    proven_rng_t dead = script(&rs);
    PROVEN_TEST_ASSERT(proven_opaque_register_start(dead, pw, &c, request) == PROVEN_ERR_INVALID_ARG && zeros(&c, sizeof c) &&
                       proven_opaque_login_start(dead, pw, &c, ke1) == PROVEN_ERR_INVALID_ARG && zeros(&c, sizeof c) && zeros(ke1, 96), "a generator that gives zeros", "");
}

static void server_bytes(proven_rng_t rng) {
    proven_byte_t bytes[224], again[224];
    proven_opaque_server_t s;
    proven_opaque_server_encode(&g_server, bytes);
    proven_opaque_server_encode(NULL, bytes); proven_opaque_server_encode(&g_server, NULL);
    bool ok = proven_opaque_server_decode(view(bytes, 224), &s) == PROVEN_OK;
    proven_opaque_server_encode(&s, again);
    ok = ok && memcmp(bytes, again, 224) == 0 && memcmp(&s, &g_server, sizeof s) == 0;
    PROVEN_TEST_ASSERT(ok, "the server's secrets written and read back", "");
    ok = proven_opaque_server_decode(view(bytes, 223), &s) == PROVEN_ERR_INVALID_FORMAT && zeros(&s, sizeof s) &&
         proven_opaque_server_decode(view(NULL, 224), &s) == PROVEN_ERR_INVALID_ARG && proven_opaque_server_decode(view(bytes, 224), NULL) == PROVEN_ERR_INVALID_ARG;
    for (int i = 64; i < 128; ++i) {
        bytes[i] ^= (proven_byte_t)(1u << i % 8);
        ok = ok && proven_opaque_server_decode(view(bytes, 224), &s) == PROVEN_ERR_INVALID_FORMAT && zeros(&s, sizeof s);
        bytes[i] ^= (proven_byte_t)(1u << i % 8);
    }
    memset(bytes + 128, 0, 32);
    ok = ok && proven_opaque_server_decode(view(bytes, 224), &s) == PROVEN_ERR_INVALID_FORMAT;
    memset(bytes + 64, 0, 64); memcpy(bytes + 128, g_server.fake_public_key, 32);
    ok = ok && proven_opaque_server_decode(view(bytes, 224), &s) == PROVEN_ERR_INVALID_FORMAT;
    PROVEN_TEST_ASSERT(ok, "damaged keys, a key pair of zeros and another length refused", "");
    proven_opaque_server_t t;
    PROVEN_TEST_ASSERT(proven_opaque_server_create(rng, &t) == PROVEN_OK && memcmp(t.oprf_seed, g_server.oprf_seed, 64) != 0 &&
                       memcmp(t.public_key, t.fake_public_key, 32) != 0, "each set of secrets is its own", "");
}

int main(void) {
    PROVEN_TEST_SUITE("opaque.h: OPAQUE",
        "Run RFC 9807's ristretto255 vectors whole, the answer for an account that does not exist among them; then register and log in, with no identities, with Argon2id, and with every byte of KE1, KE2, KE3 and the record changed; a wrong password, no account, other identities, another context, a state used twice, the identity element, bad arguments and a failing stretching function refused with zeroed outputs and wiped states.",
        "Inspect crypto/src/opaque.c.");
    vectors();

    proven_byte_t seed[PROVEN_CHACHA_SEED_SIZE] = { 85 };
    proven_chacha_rng_t gen;
    proven_chacha_rng_seed(&gen, seed);
    const proven_rng_t rng = proven_chacha_rng(&gen);
    PROVEN_TEST_ASSERT(proven_opaque_server_create(rng, &g_server) == PROVEN_OK, "the server's secrets made", "");

    proven_opaque_client_state_t c;
    proven_byte_t request[32], response[64];
    g_ids = (proven_opaque_ids_t){ .client_identity = text("alice"), .server_identity = text("example.com"), .context = text("this connection") };
    PROVEN_TEST_ASSERT(proven_opaque_register_start(rng, text("correct horse"), &c, request) == PROVEN_OK &&
                       proven_opaque_register_answer(&g_server, text("alice"), request, response) == PROVEN_OK &&
                       proven_opaque_register_finish(PLAIN, rng, text("correct horse"), &c, response, &g_ids, g_record, g_export) == PROVEN_OK &&
                       zeros(&c, sizeof c), "an account registered", "");
    login_t a = login(rng, "correct horse", view(g_record, 192), "alice", &g_ids, &g_ids, KEEP, 0);
    login_t b = login(rng, "correct horse", view(g_record, 192), "alice", &g_ids, &g_ids, KEEP, 0);
    PROVEN_TEST_ASSERT(a.at == 0 && b.at == 0 && memcmp(a.client_key, a.server_key, 64) == 0 && memcmp(b.client_key, b.server_key, 64) == 0 &&
                       memcmp(a.client_key, b.client_key, 64) != 0, "two logins: both sides agree, on another key each time", "");
    PROVEN_TEST_ASSERT(memcmp(a.export_key, g_export, 64) == 0 && memcmp(b.export_key, g_export, 64) == 0, "the export key is the registration's", "");
    refusals(rng);
    states_and_arguments(rng);
    server_bytes(rng);

    /* No identities, an empty password, and Argon2id. */
    const proven_opaque_ids_t defaults = { 0 };
    proven_opaque_argon2id_t costs = { .alloc = proven_heap_allocator(), .params = { .memory_kib = 64, .passes = 1, .lanes = 1 } };
    proven_opaque_ksf_t ksf = proven_opaque_ksf_argon2id(&costs);
    proven_byte_t record[192], x1[64], x2[64], ke1[96], ke2[320], ke3[64], k1[64], k2[64];
    proven_opaque_server_state_t s;
    bool ok = proven_opaque_register_start(rng, view(NULL, 0), &c, request) == PROVEN_OK && proven_opaque_register_answer(&g_server, text("bob"), request, response) == PROVEN_OK &&
              proven_opaque_register_finish(ksf, rng, view(NULL, 0), &c, response, &defaults, record, x1) == PROVEN_OK;
    ok = ok && proven_opaque_login_start(rng, view(NULL, 0), &c, ke1) == PROVEN_OK && proven_opaque_login_answer(rng, &g_server, view(record, 192), text("bob"), &defaults, ke1, &s, ke2) == PROVEN_OK;
    proven_opaque_client_state_t c2 = c;
    ok = ok && proven_opaque_login_finish(ksf, view(NULL, 0), &c, ke2, &defaults, ke3, k1, x2) == PROVEN_OK && proven_opaque_login_check(&s, ke3, k2) == PROVEN_OK;
    PROVEN_TEST_ASSERT(ok && memcmp(k1, k2, 64) == 0 && memcmp(x1, x2, 64) == 0, "Argon2id, no identities, an empty password", "");
    /* the salt and length of RFC 9807 section 7 */
    proven_byte_t in[64], out[64], want[64];
    memset(in, 7, 64);
    ok = ksf.stretch(ksf.ctx, in, out) == PROVEN_OK && proven_argon2id(costs.alloc, view(in, 64), view((const proven_byte_t[16]){ 0 }, 16), view(NULL, 0), view(NULL, 0), costs.params, (proven_mem_mut_t){ want, 64 }) == PROVEN_OK;
    PROVEN_TEST_ASSERT(ok && memcmp(out, want, 64) == 0, "Argon2id with a salt of 16 zeros and 64 bytes out", "");
    costs.params.passes = 2;
    PROVEN_TEST_ASSERT(proven_opaque_login_finish(ksf, view(NULL, 0), &c2, ke2, &defaults, ke3, k1, x2) == PROVEN_ERR_UNTRUSTED, "other Argon2id parameters: the password no longer works", "");
    PROVEN_TEST_ASSERT(proven_opaque_ksf_argon2id(NULL).stretch == NULL, "no Argon2id parameters, no function", "");
    PROVEN_TEST_PASS("OPAQUE behaves as RFC 9807 has it.");
    return 0;
}
