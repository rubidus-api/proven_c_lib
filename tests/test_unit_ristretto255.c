/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "../crypto/src/proven_internal_crypto.h"
#include "proven_test.h"
#include "test_unit_ristretto255_vectors.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* The internal ristretto255 (RFC 9496, RFC-0085): see TEST.md. */

static void unhex(const char *s, proven_byte_t *out, proven_size_t n) {
    if (strlen(s) != 2 * n) { fprintf(stderr, "a vector of another length\n"); exit(2); }
    for (proven_size_t i = 0; i < n; ++i) {
        char c[3] = { s[2 * i], s[2 * i + 1], 0 };
        out[i] = (proven_byte_t)strtoul(c, NULL, 16);
    }
}
static bool same(const proven_byte_t *a, const proven_byte_t *b) { return memcmp(a, b, 32) == 0; }

/* L, little-endian. */
static const proven_byte_t ELL[32] = { 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
                                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10 };
static const proven_byte_t ZERO[32];

int main(void) {
    PROVEN_TEST_SUITE("ristretto255 (internal)",
        "Run RFC 9496's appendix A whole; a chain of 200 derivations, multiplications and scalar inversions whose hash is libsodium's; every point of an element encodes alike; the identity, multiples of the order and bad encodings refused.",
        "Inspect the ristretto255 part of crypto/src/crypto_25519.c.");
    proven_byte_t gen[32], a[32], b[32], k[32], wide[64], u[32], v[32], want[32];
    unhex(MULTIPLES[1], gen, 32);
    bool ok = true;

    PROVEN_TEST_ASSERT(proven_crypto_ristretto255_test_constants(), "the four constants are what RFC 9496 defines them to be", "");

    for (int i = 0; i < 6; ++i) {
        unhex(RATIOS[i].u, u, 32); unhex(RATIOS[i].v, v, 32); unhex(RATIOS[i].r, want, 32);
        ok = ok && proven_crypto_ristretto255_test_sqrt_ratio(a, u, v) == RATIOS[i].square && same(a, want);
    }
    PROVEN_TEST_ASSERT(ok, "RFC 9496 A.4: the six square roots of a ratio, zeros and a non-square among them", "");

    for (proven_byte_t i = 0; i < 16; ++i) {
        unhex(MULTIPLES[i], want, 32);
        memset(k, 0, 32); k[0] = i;
        proven_crypto_ristretto255_mul_base(a, k);
        memset(b, 0xaa, 32);
        const bool taken = proven_crypto_ristretto255_mul(b, k, gen);
        ok = ok && same(a, want) && same(b, want) && taken == (i != 0);
        /* the encoding read and written again; the identity is no element to multiply */
        k[0] = 1; memcpy(b, want, 32);
        ok = ok && proven_crypto_ristretto255_mul(b, k, b) == (i != 0) && same(b, want);
    }
    PROVEN_TEST_ASSERT(ok, "RFC 9496 A.1: 0 to 15 times the generator, by the table and by the general walk; read and written back", "");

    for (int i = 0; i < 29; ++i) {
        unhex(REFUSED[i], u, 32);
        memset(k, 0, 32); k[0] = 1; memset(a, 0xaa, 32);
        ok = ok && !proven_crypto_ristretto255_mul(a, k, u) && same(a, ZERO);
    }
    PROVEN_TEST_ASSERT(ok, "RFC 9496 A.2: all 29 bad encodings refused, the output zeros", "");
    for (int i = 1; i < 16; ++i) {
        unhex(MULTIPLES[i], u, 32); u[31] |= 0x80;
        ok = ok && !proven_crypto_ristretto255_mul(a, k, u);
    }
    PROVEN_TEST_ASSERT(ok, "an element's encoding with the 256th bit set is refused", "");

    for (int i = 0; i < 11; ++i) {
        unhex(DERIVED[i].in, wide, 64); unhex(DERIVED[i].out, want, 32);
        proven_crypto_ristretto255_from_uniform(a, wide);
        ok = ok && same(a, want);
    }
    PROVEN_TEST_ASSERT(ok, "RFC 9496 A.3: eleven elements from 64 bytes, unreduced numbers among them", "");

    /* Multiples of L: the scalar functions and both multiplications. */
    memcpy(k, ELL, 32);
    memset(wide, 0, 64); memcpy(wide, ELL, 32);
    proven_crypto_ristretto255_scalar_reduce(a, wide); ok = ok && same(a, ZERO);
    proven_crypto_ristretto255_scalar_invert(a, k); ok = ok && same(a, ZERO);
    proven_crypto_ristretto255_mul_base(a, k); ok = ok && same(a, ZERO);
    ok = ok && !proven_crypto_ristretto255_mul(a, k, gen) && same(a, ZERO);
    k[0] += 1;                                                                    /* L + 1 */
    proven_crypto_ristretto255_mul_base(a, k); ok = ok && same(a, gen);
    ok = ok && proven_crypto_ristretto255_mul(a, k, gen) && same(a, gen);
    memset(k, 0xff, 32); memset(wide, 0, 64); memcpy(wide, k, 32);                /* 2^256 - 1 */
    proven_crypto_ristretto255_scalar_reduce(v, wide);
    proven_crypto_ristretto255_mul_base(a, k); proven_crypto_ristretto255_mul_base(b, v);
    ok = ok && same(a, b) && proven_crypto_ristretto255_mul(b, k, gen) && same(a, b);
    PROVEN_TEST_ASSERT(ok, "a scalar counts modulo L: L gives the identity, L + 1 the generator, 2^256 - 1 what its remainder gives", "");

    /* The chain of ops/checks/ristretto255/libsodium.c; its hash was made by libsodium 1.0.18. */
    proven_byte_t x[64], y[64], p[32], q[32], r[32], ki[32], digest[64];
    bool back = true, coset = true;
    proven_sha512_t h;
    proven_sha512_init(&h);
    proven_sha512((proven_mem_view_t){ .ptr = (const proven_byte_t *)"ristretto255", .size = 12 }, x);
    for (int n = 0; n < 200; ++n) {
        proven_sha512((proven_mem_view_t){ .ptr = x, .size = 64 }, y);
        proven_crypto_ristretto255_from_uniform(p, x);
        proven_crypto_ristretto255_scalar_reduce(k, y);
        proven_crypto_ristretto255_scalar_invert(ki, k);
        ok = ok && proven_crypto_ristretto255_mul(q, k, p);
        proven_crypto_ristretto255_mul_base(r, k);
        const proven_byte_t *const parts[5] = { p, k, ki, q, r };
        for (int i = 0; i < 5; ++i) proven_sha512_update(&h, (proven_mem_view_t){ .ptr = parts[i], .size = 32 });
        back = back && proven_crypto_ristretto255_mul(a, ki, q) && same(a, p);
        y[31] &= 0x7f; y[0] |= 1;                                                 /* any z but 0 */
        coset = coset && proven_crypto_ristretto255_test_coset(q, y);
        proven_sha512((proven_mem_view_t){ .ptr = q, .size = 32 }, x);
    }
    proven_sha512_final(&h, digest);
    unhex("c5944e90310109f061225d031bc1d139f4234b8530a0db66ed44b9155b11a261", want, 32);
    PROVEN_TEST_ASSERT(ok && same(digest, want), "200 elements, scalars, inverses and products hash to what libsodium computes", "");
    PROVEN_TEST_ASSERT(back, "1 / k undoes k, 200 times: what the OPRF's blinding rests on", "");
    PROVEN_TEST_ASSERT(coset, "the four points of an element, scaled or not, have one encoding", "");
    PROVEN_TEST_PASS("ristretto255 behaves as RFC 9496 has it.");
    return 0;
}
