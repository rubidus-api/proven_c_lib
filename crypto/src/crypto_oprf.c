/* SPDX-License-Identifier: MIT */
#include "proven_internal_crypto.h"
#include "proven/sha2.h"

/* The OPRF of RFC 9497, mode 0, for ristretto255-SHA512 (RFC-0085). Constant time in the input's
 * bytes, the blind, the seed and the key; the input's and the info's lengths show. */

/* "HashToGroup-" || contextString and "DeriveKeyPair" || contextString, contextString being
 * "OPRFV1-" || I2OSP(0, 1) || "-ristretto255-SHA512" (RFC 9497 sections 3.1, 3.2.1 and 4.1). */
static const char DST_GROUP[] = "HashToGroup-OPRFV1-\0-ristretto255-SHA512";
static const char DST_KEY[] = "DeriveKeyPairOPRFV1-\0-ristretto255-SHA512";

static proven_mem_view_t bytes(const void *p, proven_size_t n) { return (proven_mem_view_t){ .ptr = p, .size = n }; }

static void wipe(void *p, proven_size_t n) { proven_mem_wipe((proven_mem_mut_t){ .ptr = p, .size = n }); }

/* A string literal's bytes without its NUL. */
#define LITERAL(s) bytes((s), sizeof (s) - 1)

/* I2OSP(len(v), 2) || v; the caller has checked that the length fits. */
static void update_prefixed(proven_sha512_t *h, proven_mem_view_t v) {
    const proven_byte_t len[2] = { (proven_byte_t)(v.size >> 8), (proven_byte_t)v.size };
    proven_sha512_update(h, bytes(len, 2));
    proven_sha512_update(h, v);
}

/* RFC 9380 section 5.3.1, expand_message_xmd with SHA-512, for 64 bytes out - one block, all
 * that is asked here: b_1 = H(b_0 || 1 || DST'), b_0 = H(128 zeros || a || b || c || I2OSP(64, 2) || 0 || DST').
 * The message comes in three parts. */
static void expand64(proven_byte_t out[64], proven_mem_view_t a, proven_mem_view_t b, proven_mem_view_t c, proven_mem_view_t dst) {
    static const proven_byte_t zeros[128];
    static const proven_byte_t out_len[3] = { 0, 64, 0 }, one = 1;
    const proven_byte_t dst_len = (proven_byte_t)dst.size;
    proven_sha512_t h;
    proven_sha512_init(&h);
    proven_sha512_update(&h, bytes(zeros, sizeof zeros));
    proven_sha512_update(&h, a); proven_sha512_update(&h, b); proven_sha512_update(&h, c);
    proven_sha512_update(&h, bytes(out_len, sizeof out_len));
    proven_sha512_update(&h, dst); proven_sha512_update(&h, bytes(&dst_len, 1));
    proven_sha512_final(&h, out);
    proven_sha512_init(&h);
    proven_sha512_update(&h, bytes(out, 64));
    proven_sha512_update(&h, bytes(&one, 1));
    proven_sha512_update(&h, dst); proven_sha512_update(&h, bytes(&dst_len, 1));
    proven_sha512_final(&h, out);
}

bool proven_crypto_oprf_blind(proven_byte_t blinded[32], const proven_byte_t blind[32], proven_mem_view_t input) {
    const proven_mem_view_t none = { 0 };
    proven_byte_t wide[64] = { 0 }, element[32] = { 0 };
    if (input.size <= PROVEN_CRYPTO_OPRF_MAX) {
        expand64(wide, input, none, none, LITERAL(DST_GROUP));
        proven_crypto_ristretto255_from_uniform(element, wide);
    }                                            /* else the identity, which the product refuses */
    const bool ok = proven_crypto_ristretto255_mul(blinded, blind, element);
    wipe(wide, sizeof wide); wipe(element, sizeof element);
    return ok;
}

bool proven_crypto_oprf_finalize(proven_byte_t out[64], proven_mem_view_t input, const proven_byte_t blind[32],
                                 const proven_byte_t evaluated[32]) {
    proven_byte_t n[32];
    proven_crypto_ristretto255_scalar_invert(n, blind);
    const bool ok = proven_crypto_ristretto255_mul(n, n, evaluated) && input.size <= PROVEN_CRYPTO_OPRF_MAX;
    if (ok) {
        proven_sha512_t h;
        proven_sha512_init(&h);
        update_prefixed(&h, input);
        update_prefixed(&h, bytes(n, 32));
        proven_sha512_update(&h, LITERAL("Finalize"));
        proven_sha512_final(&h, out);
    } else {
        for (int i = 0; i < 64; ++i) out[i] = 0;
    }
    wipe(n, sizeof n);
    return ok;
}

bool proven_crypto_oprf_derive_key_pair(proven_byte_t sk[32], proven_byte_t pk[32], const proven_byte_t seed[32],
                                        proven_mem_view_t info) {
    proven_byte_t wide[64], k[32], p[32] = { 0 };
    bool ok = false;
    if (info.size <= PROVEN_CRYPTO_OPRF_MAX) {
        proven_byte_t head[34];                  /* seed || I2OSP(len(info), 2) */
        for (int i = 0; i < 32; ++i) head[i] = seed[i];
        head[32] = (proven_byte_t)(info.size >> 8); head[33] = (proven_byte_t)info.size;
        for (int counter = 0; counter < 256 && !ok; ++counter) {
            const proven_byte_t c = (proven_byte_t)counter;
            expand64(wide, bytes(head, sizeof head), info, bytes(&c, 1), LITERAL(DST_KEY));
            proven_crypto_ristretto255_scalar_reduce(k, wide);
            proven_byte_t acc = 0;
            for (int i = 0; i < 32; ++i) acc |= k[i];
            ok = acc != 0;
            PROVEN_CT_PUBLIC(&ok, sizeof ok);    /* a zero key, 1 in 2^252: another is made */
        }
        wipe(head, sizeof head); wipe(wide, sizeof wide);
    }
    if (ok) proven_crypto_ristretto255_mul_base(p, k);
    for (int i = 0; i < 32; ++i) { sk[i] = ok ? k[i] : 0; pk[i] = p[i]; }
    wipe(k, sizeof k);
    return ok;
}
