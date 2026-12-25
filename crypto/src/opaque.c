/* SPDX-License-Identifier: MIT */
#include "proven/opaque.h"
#include "proven/hmac.h"
#include "proven_internal_crypto.h"

/* OPAQUE-3DH (RFC 9807) with ristretto255-SHA512, HKDF-SHA-512, HMAC-SHA-512 and SHA-512. Section
 * numbers are the RFC's. What travels:
 *
 *   response  evaluated 32 | server public key 32
 *   record    client public key 32 | masking key 64 | envelope 96 (nonce 32, tag 64)
 *   KE1       blinded 32 | client nonce 32 | client key share 32
 *   KE2       evaluated 32 | masking nonce 32 | masked response 128 | server nonce 32 |
 *             server key share 32 | MAC 64 */
#define REC_MASKING 32
#define REC_ENVELOPE 96
#define KE1_SHARE 64
#define KE2_MASKING_NONCE 32
#define KE2_MASKED 64
#define KE2_NONCE 192
#define KE2_SHARE 224
#define KE2_MAC 256

enum { STAGE_NONE, STAGE_REGISTER, STAGE_LOGIN };

static proven_mem_view_t bytes(const void *p, proven_size_t n) { return (proven_mem_view_t){ .ptr = p, .size = n }; }
#define LITERAL(s) bytes((s), sizeof (s) - 1)
#define NOTHING bytes(NULL, 0)

static void copy(proven_byte_t *to, const proven_byte_t *from, proven_size_t n) { for (proven_size_t i = 0; i < n; ++i) to[i] = from[i]; }
static void zero(proven_byte_t *p, proven_size_t n) { if (p) for (proven_size_t i = 0; i < n; ++i) p[i] = 0; }
static void wipe(void *p, proven_size_t n) { if (p) proven_mem_wipe((proven_mem_mut_t){ .ptr = p, .size = n }); }

static bool view_ok(proven_mem_view_t v) { return v.ptr != NULL || v.size == 0; }
static bool input_ok(proven_mem_view_t v) { return view_ok(v) && v.size <= PROVEN_OPAQUE_INPUT_MAX; }
static bool ids_ok(const proven_opaque_ids_t *ids) { return ids && input_ok(ids->client_identity) && input_ok(ids->server_identity); }

/* HMAC-SHA-512 of a || b. The hash is known and the key never null: it cannot fail. */
static void mac2(proven_byte_t out[64], const proven_byte_t key[64], proven_mem_view_t a, proven_mem_view_t b) {
    proven_hmac_t h;
    (void)proven_hmac_init(&h, PROVEN_HMAC_SHA512, bytes(key, 64));
    proven_hmac_update(&h, a);
    proven_hmac_update(&h, b);
    proven_hmac_final(&h, out);
}

/* HKDF-Expand(prk, a || b, 64): one block. A shorter output is its beginning. */
static void expand(proven_byte_t out[64], const proven_byte_t prk[64], proven_mem_view_t a, proven_mem_view_t b) {
    static const proven_byte_t one = 1;
    proven_hmac_t h;
    (void)proven_hmac_init(&h, PROVEN_HMAC_SHA512, bytes(prk, 64));
    proven_hmac_update(&h, a);
    proven_hmac_update(&h, b);
    proven_hmac_update(&h, bytes(&one, 1));
    proven_hmac_final(&h, out);
}

/* Extract("", ikm) */
static void extract(proven_byte_t prk[64], proven_mem_view_t ikm) {
    (void)proven_hkdf_extract(PROVEN_HMAC_SHA512, NOTHING, ikm, prk);
}

static void random_scalar(proven_rng_t rng, proven_byte_t k[32]) {
    proven_byte_t wide[64];
    proven_rng_fill(rng, wide, sizeof wide);
    proven_crypto_ristretto255_scalar_reduce(k, wide);
    wipe(wide, sizeof wide);
}

/* Section 6.4.1.1. False with negligible probability, as derive_key_pair. */
static bool dh_key_pair(proven_byte_t sk[32], proven_byte_t pk[32], const proven_byte_t seed[32]) {
    return proven_crypto_oprf_derive_key_pair(sk, pk, seed, LITERAL("OPAQUE-DeriveDiffieHellmanKeyPair"));
}
static bool new_key_pair(proven_rng_t rng, proven_byte_t sk[32], proven_byte_t pk[32]) {
    proven_byte_t seed[32];
    proven_rng_fill(rng, seed, sizeof seed);
    const bool ok = dh_key_pair(sk, pk, seed);
    wipe(seed, sizeof seed);
    return ok;
}

static bool is_element(const proven_byte_t p[32]) {
    static const proven_byte_t one[32] = { 1 };
    proven_byte_t q[32];
    return proven_crypto_ristretto255_mul(q, one, p);
}

/* The account's OPRF key, and the blinded element under it (section 5.2.2). False when `blinded` is no element. */
static bool evaluate(proven_byte_t out[32], const proven_opaque_server_t *server, proven_mem_view_t credential_id,
                     const proven_byte_t blinded[32]) {
    proven_byte_t seed[64], sk[32], pk[32];
    expand(seed, server->oprf_seed, credential_id, LITERAL("OprfKey"));
    bool ok = proven_crypto_oprf_derive_key_pair(sk, pk, seed, LITERAL("OPAQUE-DeriveKeyPair"));
    ok = proven_crypto_ristretto255_mul(out, sk, blinded) && ok;
    wipe(seed, sizeof seed); wipe(sk, sizeof sk);
    return ok;
}

/* The OPRF's output, stretched, as the randomized password (sections 5.2.3 and 6.3.2.3). */
static proven_err_t randomize(proven_byte_t out[64], proven_opaque_ksf_t ksf, proven_mem_view_t password,
                              const proven_byte_t blind[32], const proven_byte_t evaluated[32]) {
    proven_byte_t both[128] = { 0 };
    proven_err_t err = PROVEN_ERR_INVALID_FORMAT;
    if (proven_crypto_oprf_finalize(both, password, blind, evaluated)) {
        err = ksf.stretch(ksf.ctx, both, both + 64);
        if (err == PROVEN_OK) extract(out, bytes(both, sizeof both));
    }
    wipe(both, sizeof both);
    return err;
}

/* What an envelope's nonce and the randomized password give (section 4.1): the client's key pair,
 * the envelope's tag and the export key. */
static bool open_envelope(const proven_byte_t rwd[64], const proven_byte_t nonce[32], const proven_byte_t server_public[32],
                          const proven_opaque_ids_t *ids, proven_byte_t sk[32], proven_byte_t pk[32],
                          proven_byte_t tag[64], proven_byte_t export_key[64]) {
    const proven_mem_view_t n = bytes(nonce, 32);
    proven_byte_t key[64], seed[64], len[2];
    proven_hmac_t h;
    expand(export_key, rwd, n, LITERAL("ExportKey"));
    expand(seed, rwd, n, LITERAL("PrivateKey"));
    const bool ok = dh_key_pair(sk, pk, seed);
    expand(key, rwd, n, LITERAL("AuthKey"));
    const proven_mem_view_t s = ids->server_identity.size ? ids->server_identity : bytes(server_public, 32);
    const proven_mem_view_t c = ids->client_identity.size ? ids->client_identity : bytes(pk, 32);
    (void)proven_hmac_init(&h, PROVEN_HMAC_SHA512, bytes(key, 64));
    proven_hmac_update(&h, n);
    proven_hmac_update(&h, bytes(server_public, 32));
    len[0] = (proven_byte_t)(s.size >> 8); len[1] = (proven_byte_t)s.size;
    proven_hmac_update(&h, bytes(len, 2)); proven_hmac_update(&h, s);
    len[0] = (proven_byte_t)(c.size >> 8); len[1] = (proven_byte_t)c.size;
    proven_hmac_update(&h, bytes(len, 2)); proven_hmac_update(&h, c);
    proven_hmac_final(&h, tag);
    wipe(key, sizeof key); wipe(seed, sizeof seed);
    return ok;
}

/* The server's public key and the envelope, XORed with the pad the masking key gives (section 6.3.2.2). */
static void mask(proven_byte_t out[128], const proven_byte_t in[128], const proven_byte_t masking_key[64], const proven_byte_t nonce[32]) {
    static const char label[] = "CredentialResponsePad";
    enum { LABEL = sizeof label - 1 };    /* without the terminator */
    proven_byte_t info[32 + LABEL], pad[128];
    copy(info, nonce, 32);
    copy(info + 32, (const proven_byte_t *)label, LABEL);
    (void)proven_hkdf_expand(PROVEN_HMAC_SHA512, bytes(masking_key, 64), bytes(info, sizeof info), (proven_mem_mut_t){ .ptr = pad, .size = sizeof pad });
    for (int i = 0; i < 128; ++i) out[i] = in[i] ^ pad[i];
    wipe(pad, sizeof pad);
}

/* Derive-Secret (section 6.4.2.1): Expand with the struct length | label | context as the info. */
static void derive_secret(proven_byte_t out[64], const proven_byte_t secret[64], proven_mem_view_t label, proven_mem_view_t transcript) {
    proven_byte_t info[3 + 32];                  /* the longest label is "OPAQUE-HandshakeSecret", 22 */
    proven_size_t n = 0;
    info[n++] = 0; info[n++] = 64;
    info[n++] = (proven_byte_t)label.size;
    copy(info + n, label.ptr, label.size); n += label.size;
    info[n++] = (proven_byte_t)transcript.size;
    expand(out, secret, bytes(info, n), transcript);
}

static void hash_prefixed(proven_sha512_t *h, proven_mem_view_t v) {
    const proven_byte_t len[2] = { (proven_byte_t)(v.size >> 8), (proven_byte_t)v.size };
    proven_sha512_update(h, bytes(len, 2));
    proven_sha512_update(h, v);
}

/* The end of the key exchange, the same on both sides (sections 6.4.2 to 6.4.4): from the three
 * Diffie-Hellman results and the transcript - `ke2` up to its MAC - the two MACs and the session key. */
static void key_schedule(const proven_byte_t ikm[96], const proven_opaque_ids_t *ids, const proven_byte_t client_public[32],
                         const proven_byte_t server_public[32], const proven_byte_t ke1[96], const proven_byte_t ke2[320],
                         proven_byte_t server_mac[64], proven_byte_t client_mac[64], proven_byte_t session_key[64]) {
    proven_sha512_t h, longer;
    proven_byte_t digest[64], prk[64], handshake[64], km[64];
    proven_sha512_init(&h);
    proven_sha512_update(&h, LITERAL("OPAQUEv1-"));
    hash_prefixed(&h, ids->context);
    hash_prefixed(&h, ids->client_identity.size ? ids->client_identity : bytes(client_public, 32));
    proven_sha512_update(&h, bytes(ke1, 96));
    hash_prefixed(&h, ids->server_identity.size ? ids->server_identity : bytes(server_public, 32));
    proven_sha512_update(&h, bytes(ke2, KE2_MAC));
    longer = h;
    proven_sha512_final(&h, digest);

    extract(prk, bytes(ikm, 96));
    derive_secret(handshake, prk, LITERAL("OPAQUE-HandshakeSecret"), bytes(digest, 64));
    derive_secret(session_key, prk, LITERAL("OPAQUE-SessionKey"), bytes(digest, 64));
    derive_secret(km, handshake, LITERAL("OPAQUE-ServerMAC"), NOTHING);
    mac2(server_mac, km, bytes(digest, 64), NOTHING);
    proven_sha512_update(&longer, bytes(server_mac, 64));
    proven_sha512_final(&longer, digest);
    derive_secret(km, handshake, LITERAL("OPAQUE-ClientMAC"), NOTHING);
    mac2(client_mac, km, bytes(digest, 64), NOTHING);
    wipe(digest, sizeof digest); wipe(prk, sizeof prk); wipe(handshake, sizeof handshake); wipe(km, sizeof km);
}

/* Whether two MACs are the same: the one thing about them that shows. */
static bool same_mac(const proven_byte_t a[64], const proven_byte_t b[64]) {
    bool same = proven_mem_equal_ct(bytes(a, 64), bytes(b, 64));
    PROVEN_CT_PUBLIC(&same, sizeof same);
    return same;
}

/* ---- the stretching function ---- */

static proven_err_t stretch_argon2id(void *ctx, const proven_byte_t in[64], proven_byte_t out[64]) {
    static const proven_byte_t salt[16];
    const proven_opaque_argon2id_t *a = ctx;
    return proven_argon2id(a->alloc, bytes(in, 64), bytes(salt, sizeof salt), NOTHING, NOTHING, a->params,
                           (proven_mem_mut_t){ .ptr = out, .size = 64 });
}

proven_opaque_ksf_t proven_opaque_ksf_argon2id(proven_opaque_argon2id_t *argon2id) {
    return (proven_opaque_ksf_t){ .stretch = argon2id ? stretch_argon2id : NULL, .ctx = argon2id };
}

/* ---- the server's secrets ---- */

proven_err_t proven_opaque_server_create(proven_rng_t rng, proven_opaque_server_t *server) {
    proven_byte_t unused[32];
    if (!server) return PROVEN_ERR_INVALID_ARG;
    wipe(server, sizeof *server);
    if (!proven_rng_is_valid(rng)) return PROVEN_ERR_INVALID_ARG;
    proven_rng_fill(rng, server->oprf_seed, 64);
    bool ok = new_key_pair(rng, server->private_key, server->public_key);
    ok = new_key_pair(rng, unused, server->fake_public_key) && ok;
    proven_rng_fill(rng, server->fake_masking_key, 64);
    wipe(unused, sizeof unused);
    if (!ok) wipe(server, sizeof *server);
    return ok ? PROVEN_OK : PROVEN_ERR_INVALID_ARG;
}

void proven_opaque_server_encode(const proven_opaque_server_t *server, proven_byte_t out[PROVEN_OPAQUE_SERVER_SIZE]) {
    if (!server || !out) return;
    copy(out, server->oprf_seed, 64);
    copy(out + 64, server->private_key, 32);
    copy(out + 96, server->public_key, 32);
    copy(out + 128, server->fake_public_key, 32);
    copy(out + 160, server->fake_masking_key, 64);
}

proven_err_t proven_opaque_server_decode(proven_mem_view_t in, proven_opaque_server_t *server) {
    if (!server) return PROVEN_ERR_INVALID_ARG;
    if (!view_ok(in)) { wipe(server, sizeof *server); return PROVEN_ERR_INVALID_ARG; }
    if (in.size != PROVEN_OPAQUE_SERVER_SIZE) { wipe(server, sizeof *server); return PROVEN_ERR_INVALID_FORMAT; }
    proven_opaque_server_t s;
    proven_byte_t pk[32];
    copy(s.oprf_seed, in.ptr, 64);
    copy(s.private_key, in.ptr + 64, 32);
    copy(s.public_key, in.ptr + 96, 32);
    copy(s.fake_public_key, in.ptr + 128, 32);
    copy(s.fake_masking_key, in.ptr + 160, 64);
    proven_crypto_ristretto255_mul_base(pk, s.private_key);
    bool ok = proven_mem_equal_ct(bytes(pk, 32), bytes(s.public_key, 32));
    PROVEN_CT_PUBLIC(&ok, sizeof ok);
    ok = ok && is_element(s.public_key) && is_element(s.fake_public_key);     /* the first: not the identity */
    if (ok) *server = s;
    else wipe(server, sizeof *server);
    wipe(&s, sizeof s);
    return ok ? PROVEN_OK : PROVEN_ERR_INVALID_FORMAT;
}

/* ---- registration ---- */

proven_err_t proven_opaque_register_start(proven_rng_t rng, proven_mem_view_t password, proven_opaque_client_state_t *state,
                                          proven_byte_t request[PROVEN_OPAQUE_REQUEST_SIZE]) {
    wipe(state, sizeof *state);
    zero(request, PROVEN_OPAQUE_REQUEST_SIZE);
    if (!state || !request || !proven_rng_is_valid(rng) || !input_ok(password)) return PROVEN_ERR_INVALID_ARG;
    random_scalar(rng, state->blind);
    if (!proven_crypto_oprf_blind(request, state->blind, password)) {     /* a generator that gives zeros */
        wipe(state, sizeof *state);
        return PROVEN_ERR_INVALID_ARG;
    }
    state->stage = STAGE_REGISTER;
    return PROVEN_OK;
}

proven_err_t proven_opaque_register_answer(const proven_opaque_server_t *server, proven_mem_view_t credential_id,
                                           const proven_byte_t request[PROVEN_OPAQUE_REQUEST_SIZE],
                                           proven_byte_t response[PROVEN_OPAQUE_RESPONSE_SIZE]) {
    proven_err_t err = PROVEN_ERR_INVALID_ARG;
    proven_byte_t evaluated[32];
    if (server && request && response && credential_id.ptr && credential_id.size)
        err = evaluate(evaluated, server, credential_id, request) ? PROVEN_OK : PROVEN_ERR_INVALID_FORMAT;
    if (err == PROVEN_OK) {
        copy(response, evaluated, 32);
        copy(response + 32, server->public_key, 32);
    } else {
        zero(response, PROVEN_OPAQUE_RESPONSE_SIZE);
    }
    return err;
}

proven_err_t proven_opaque_register_finish(proven_opaque_ksf_t ksf, proven_rng_t rng, proven_mem_view_t password,
                                           proven_opaque_client_state_t *state,
                                           const proven_byte_t response[PROVEN_OPAQUE_RESPONSE_SIZE],
                                           const proven_opaque_ids_t *ids,
                                           proven_byte_t record[PROVEN_OPAQUE_RECORD_SIZE],
                                           proven_byte_t export_key[PROVEN_OPAQUE_KEY_SIZE]) {
    proven_err_t err = PROVEN_ERR_INVALID_ARG;
    proven_byte_t rwd[64], sk[32], rec[PROVEN_OPAQUE_RECORD_SIZE], exported[64];
    if (state && response && record && export_key && ksf.stretch && proven_rng_is_valid(rng) && input_ok(password) && ids_ok(ids)) {
        if (state->stage != STAGE_REGISTER) err = PROVEN_ERR_INVALID_STATE;
        else if (!is_element(response + 32)) err = PROVEN_ERR_INVALID_FORMAT;
        else err = randomize(rwd, ksf, password, state->blind, response);
    }
    if (err == PROVEN_OK) {
        proven_rng_fill(rng, rec + REC_ENVELOPE, 32);
        if (!open_envelope(rwd, rec + REC_ENVELOPE, response + 32, ids, sk, rec, rec + REC_ENVELOPE + 32, exported)) err = PROVEN_ERR_INVALID_ARG;
        expand(rec + REC_MASKING, rwd, LITERAL("MaskingKey"), NOTHING);
    }
    if (err == PROVEN_OK) {
        copy(record, rec, sizeof rec);
        copy(export_key, exported, 64);
    } else {
        zero(record, PROVEN_OPAQUE_RECORD_SIZE);
        zero(export_key, PROVEN_OPAQUE_KEY_SIZE);
    }
    wipe(rwd, sizeof rwd); wipe(sk, sizeof sk); wipe(rec, sizeof rec); wipe(exported, sizeof exported);
    wipe(state, sizeof *state);
    return err;
}

/* ---- login ---- */

proven_err_t proven_opaque_login_start(proven_rng_t rng, proven_mem_view_t password, proven_opaque_client_state_t *state,
                                       proven_byte_t ke1[PROVEN_OPAQUE_KE1_SIZE]) {
    wipe(state, sizeof *state);
    zero(ke1, PROVEN_OPAQUE_KE1_SIZE);
    if (!state || !ke1 || !proven_rng_is_valid(rng) || !input_ok(password)) return PROVEN_ERR_INVALID_ARG;
    random_scalar(rng, state->blind);
    bool ok = proven_crypto_oprf_blind(state->ke1, state->blind, password);
    proven_rng_fill(rng, state->ke1 + 32, 32);
    ok = new_key_pair(rng, state->secret, state->ke1 + KE1_SHARE) && ok;
    if (!ok) {                                   /* a generator that gives zeros */
        wipe(state, sizeof *state);
        return PROVEN_ERR_INVALID_ARG;
    }
    copy(ke1, state->ke1, 96);
    state->stage = STAGE_LOGIN;
    return PROVEN_OK;
}

proven_err_t proven_opaque_login_answer(proven_rng_t rng, const proven_opaque_server_t *server, proven_mem_view_t record,
                                        proven_mem_view_t credential_id, const proven_opaque_ids_t *ids,
                                        const proven_byte_t ke1[PROVEN_OPAQUE_KE1_SIZE], proven_opaque_server_state_t *state,
                                        proven_byte_t ke2[PROVEN_OPAQUE_KE2_SIZE]) {
    wipe(state, sizeof *state);
    zero(ke2, PROVEN_OPAQUE_KE2_SIZE);
    if (!server || !ke1 || !state || !ke2 || !proven_rng_is_valid(rng) || !view_ok(record) ||
        (record.size != 0 && record.size != PROVEN_OPAQUE_RECORD_SIZE) || !credential_id.ptr || !credential_id.size ||
        !ids_ok(ids) || !input_ok(ids->context))
        return PROVEN_ERR_INVALID_ARG;

    /* The fake record is laid out for every login, and the same steps follow for either. */
    proven_byte_t fake[PROVEN_OPAQUE_RECORD_SIZE] = { 0 }, plain[128], out[PROVEN_OPAQUE_KE2_SIZE];
    copy(fake, server->fake_public_key, 32);
    copy(fake + REC_MASKING, server->fake_masking_key, 64);
    const proven_byte_t *const rec = record.size ? record.ptr : fake;

    proven_byte_t share[32], ikm[96], server_mac[64];
    proven_err_t err = PROVEN_OK;
    if (!evaluate(out, server, credential_id, ke1)) err = PROVEN_ERR_INVALID_FORMAT;
    proven_rng_fill(rng, out + KE2_MASKING_NONCE, 32);
    copy(plain, server->public_key, 32);
    copy(plain + 32, rec + REC_ENVELOPE, 96);
    mask(out + KE2_MASKED, plain, rec + REC_MASKING, out + KE2_MASKING_NONCE);
    proven_rng_fill(rng, out + KE2_NONCE, 32);
    const bool made = new_key_pair(rng, share, out + KE2_SHARE);
    if (!proven_crypto_ristretto255_mul(ikm, share, ke1 + KE1_SHARE) ||
        !proven_crypto_ristretto255_mul(ikm + 32, server->private_key, ke1 + KE1_SHARE)) err = PROVEN_ERR_INVALID_FORMAT;
    if ((!proven_crypto_ristretto255_mul(ikm + 64, share, rec) || !made) && err == PROVEN_OK) err = PROVEN_ERR_INVALID_ARG;
    if (err == PROVEN_OK) {
        key_schedule(ikm, ids, rec, server->public_key, ke1, out, server_mac, state->expected_ke3, state->session_key);
        copy(out + KE2_MAC, server_mac, 64);
        copy(ke2, out, sizeof out);
        state->stage = STAGE_LOGIN;
    }
    wipe(fake, sizeof fake); wipe(plain, sizeof plain); wipe(share, sizeof share); wipe(ikm, sizeof ikm);
    return err;
}

proven_err_t proven_opaque_login_finish(proven_opaque_ksf_t ksf, proven_mem_view_t password, proven_opaque_client_state_t *state,
                                        const proven_byte_t ke2[PROVEN_OPAQUE_KE2_SIZE], const proven_opaque_ids_t *ids,
                                        proven_byte_t ke3[PROVEN_OPAQUE_KE3_SIZE],
                                        proven_byte_t session_key[PROVEN_OPAQUE_KEY_SIZE],
                                        proven_byte_t export_key[PROVEN_OPAQUE_KEY_SIZE]) {
    proven_err_t err = PROVEN_ERR_INVALID_ARG;
    proven_byte_t rwd[64], ikm[96], masking_key[64], plain[128], sk[32], pk[32], tag[64], exported[64];
    proven_byte_t server_mac[64], client_mac[64], session[64];
    if (state && ke2 && ke3 && session_key && export_key && ksf.stretch && input_ok(password) && ids_ok(ids) && input_ok(ids->context)) {
        if (state->stage != STAGE_LOGIN) err = PROVEN_ERR_INVALID_STATE;
        /* first what needs no stretching: is the server's share an element? */
        else if (!proven_crypto_ristretto255_mul(ikm, state->secret, ke2 + KE2_SHARE)) err = PROVEN_ERR_INVALID_FORMAT;
        else err = randomize(rwd, ksf, password, state->blind, ke2);
    }
    if (err == PROVEN_OK) {
        expand(masking_key, rwd, LITERAL("MaskingKey"), NOTHING);
        mask(plain, ke2 + KE2_MASKED, masking_key, ke2 + KE2_MASKING_NONCE);
        /* Until the tag matches, `plain` may be noise, and is only hashed. */
        bool ok = open_envelope(rwd, plain + 32, plain, ids, sk, pk, tag, exported) && same_mac(tag, plain + 64);
        ok = ok && proven_crypto_ristretto255_mul(ikm + 32, state->secret, plain) &&
             proven_crypto_ristretto255_mul(ikm + 64, sk, ke2 + KE2_SHARE);
        if (ok) {
            key_schedule(ikm, ids, pk, plain, state->ke1, ke2, server_mac, client_mac, session);
            ok = same_mac(server_mac, ke2 + KE2_MAC);
        }
        if (!ok) err = PROVEN_ERR_UNTRUSTED;
    }
    if (err == PROVEN_OK) {
        copy(ke3, client_mac, 64);
        copy(session_key, session, 64);
        copy(export_key, exported, 64);
    } else {
        zero(ke3, PROVEN_OPAQUE_KE3_SIZE);
        zero(session_key, PROVEN_OPAQUE_KEY_SIZE);
        zero(export_key, PROVEN_OPAQUE_KEY_SIZE);
    }
    wipe(rwd, sizeof rwd); wipe(ikm, sizeof ikm); wipe(masking_key, sizeof masking_key); wipe(plain, sizeof plain);
    wipe(sk, sizeof sk); wipe(tag, sizeof tag); wipe(exported, sizeof exported);
    wipe(server_mac, sizeof server_mac); wipe(client_mac, sizeof client_mac); wipe(session, sizeof session);
    wipe(state, sizeof *state);
    return err;
}

proven_err_t proven_opaque_login_check(proven_opaque_server_state_t *state, const proven_byte_t ke3[PROVEN_OPAQUE_KE3_SIZE],
                                       proven_byte_t session_key[PROVEN_OPAQUE_KEY_SIZE]) {
    proven_err_t err = PROVEN_ERR_INVALID_ARG;
    if (state && ke3 && session_key) {
        if (state->stage != STAGE_LOGIN) err = PROVEN_ERR_INVALID_STATE;
        else err = same_mac(state->expected_ke3, ke3) ? PROVEN_OK : PROVEN_ERR_UNTRUSTED;
    }
    if (err == PROVEN_OK) copy(session_key, state->session_key, 64);
    else zero(session_key, PROVEN_OPAQUE_KEY_SIZE);
    wipe(state, sizeof *state);
    return err;
}
