/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "../crypto/src/proven_internal_crypto.h"
#include "proven_test.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* The internal OPRF (RFC 9497 mode 0, RFC-0085): see TEST.md. */

static void unhex(const char *s, proven_byte_t *out, proven_size_t n) {
    if (strlen(s) != 2 * n) { fprintf(stderr, "a vector of another length\n"); exit(2); }
    for (proven_size_t i = 0; i < n; ++i) {
        char c[3] = { s[2 * i], s[2 * i + 1], 0 };
        out[i] = (proven_byte_t)strtoul(c, NULL, 16);
    }
}
static bool same(const proven_byte_t *a, const char *hex, proven_size_t n) {
    proven_byte_t want[64];
    unhex(hex, want, n);
    return memcmp(a, want, n) == 0;
}
static proven_mem_view_t view(const proven_byte_t *p, proven_size_t n) { return (proven_mem_view_t){ .ptr = p, .size = n }; }

/* RFC 9497 A.1.1 */
static const struct { proven_byte_t byte; proven_size_t len; const char *blinded, *evaluated, *output; } VECTORS[2] = {
    { 0x00, 1, "609a0ae68c15a3cf6903766461307e5c8bb2f95e7e6550e1ffa2dc99e412803c",
      "7ec6578ae5120958eb2db1745758ff379e77cb64fe77b0b2d8cc917ea0869c7e",
      "527759c3d9366f277d8c6020418d96bb393ba2afb20ff90df23fb7708264e2f3ab9135e3bd69955851de4b1f9fe8a0973396719b7912ba9ee8aa7d0b5e24bcf6" },
    { 0x5a, 17, "da27ef466870f5f15296299850aa088629945a17d1f5b7f5ff043f76b3c06418",
      "b4cbf5a4f1eeda5a63ce7b77c7d23f461db3fcab0dd28e4e17cecb5c90d02c25",
      "f4a74c9c592497375e796aa837e907b1a045d34306a749db9f34221f7e750cb4f2a6413a6bf6fa5e19ba6348eb673934a722a7ede2e7621306d18951e7cf2c73" },
};

static proven_byte_t big[65536];

int main(void) {
    PROVEN_TEST_SUITE("OPRF (internal)",
        "Run RFC 9497's mode 0 vectors for ristretto255-SHA512 whole; 200 exchanges with inputs of 0 to 199 bytes and one of 65,535 bytes, whose hash is libsodium's; another blind, the same output; zero blinds, bad elements and lengths past 65,535 refused with zeros; outputs written over inputs.",
        "Inspect crypto/src/crypto_oprf.c.");
    static const proven_byte_t zero[64];
    proven_byte_t sk[32], pk[32], seed[32], blind[32], blinded[32], evaluated[32], out[64], again[64], in[200];
    bool ok;

    memset(seed, 0xa3, 32);
    ok = proven_crypto_oprf_derive_key_pair(sk, pk, seed, view((const proven_byte_t *)"test key", 8));
    ok = ok && same(sk, "5ebcea5ee37023ccb9fc2d2019f9d7737be85591ae8652ffa9ef0f4d37063b0e", 32);
    proven_crypto_ristretto255_mul_base(out, sk);
    PROVEN_TEST_ASSERT(ok && memcmp(out, pk, 32) == 0, "RFC 9497 A.1.1: the key made from the seed and the info", "");

    unhex("64d37aed22a27f5191de1c1d69fadb899d8862b58eb4220029e036ec4c1f6706", blind, 32);
    for (int i = 0; i < 2; ++i) {
        memset(in, VECTORS[i].byte, VECTORS[i].len);
        const proven_mem_view_t input = view(in, VECTORS[i].len);
        ok = ok && proven_crypto_oprf_blind(blinded, blind, input) && same(blinded, VECTORS[i].blinded, 32);
        ok = ok && proven_crypto_ristretto255_mul(evaluated, sk, blinded) && same(evaluated, VECTORS[i].evaluated, 32);
        ok = ok && proven_crypto_oprf_finalize(out, input, blind, evaluated) && same(out, VECTORS[i].output, 64);
    }
    PROVEN_TEST_ASSERT(ok, "RFC 9497 A.1.1: both exchanges, each message and the output", "");

    /* The chain of ops/checks/ristretto255/libsodium.c; its hash was made by libsodium 1.0.18. */
    proven_byte_t x[64], y[64], digest[64];
    bool blindless = true;
    proven_sha512_t h;
    proven_sha512_init(&h);
    proven_sha512(view((const proven_byte_t *)"oprf", 4), x);
    for (proven_size_t n = 0; n <= 200; ++n) {
        const proven_size_t len = n < 200 ? n : 65535;
        for (proven_size_t i = 0; i < len; ++i) big[i] = x[i % 64];
        proven_sha512(view(x, 64), y);
        proven_crypto_ristretto255_scalar_reduce(blind, y);
        ok = ok && proven_crypto_oprf_derive_key_pair(sk, pk, x, view(big, len));
        ok = ok && proven_crypto_oprf_blind(blinded, blind, view(big, len));
        ok = ok && proven_crypto_ristretto255_mul(evaluated, sk, blinded);
        ok = ok && proven_crypto_oprf_finalize(out, view(big, len), blind, evaluated);
        proven_sha512_update(&h, view(sk, 32)); proven_sha512_update(&h, view(pk, 32));
        proven_sha512_update(&h, view(blinded, 32)); proven_sha512_update(&h, view(evaluated, 32));
        proven_sha512_update(&h, view(out, 64));
        blind[0] ^= 1;
        blindless = blindless && proven_crypto_oprf_blind(blinded, blind, view(big, len)) &&
                    proven_crypto_ristretto255_mul(evaluated, sk, blinded) &&
                    proven_crypto_oprf_finalize(again, view(big, len), blind, evaluated) && memcmp(again, out, 64) == 0;
        memcpy(x, out, 64);
    }
    proven_sha512_final(&h, digest);
    PROVEN_TEST_ASSERT(ok && same(digest, "a3c1a786972984920e278c606537058781b47792a380a0d72ce3f2fd5e9343c8", 32),
                       "201 exchanges, inputs and infos of 0 to 199 bytes and of 65,535, hash to what libsodium computes", "");
    PROVEN_TEST_ASSERT(blindless, "another blind gives the same output, 201 times", "");

    /* Refusals: false, and zeros. `sk`, `blind` and `evaluated` are the last exchange's and good. */
    memset(in, 0x5a, sizeof in);
    const proven_mem_view_t input = view(in, 17), too_long = view(big, sizeof big);
    memset(blinded, 0xaa, 32);
    PROVEN_TEST_ASSERT(!proven_crypto_oprf_blind(blinded, zero, input) && memcmp(blinded, zero, 32) == 0, "a blind of zero refused", "");
    memset(blinded, 0xaa, 32);
    PROVEN_TEST_ASSERT(!proven_crypto_oprf_blind(blinded, blind, too_long) && memcmp(blinded, zero, 32) == 0, "an input of 65,536 bytes refused", "");
    memset(sk, 0xaa, 32); memset(pk, 0xaa, 32);
    PROVEN_TEST_ASSERT(!proven_crypto_oprf_derive_key_pair(sk, pk, seed, too_long) && memcmp(sk, zero, 32) == 0 && memcmp(pk, zero, 32) == 0,
                       "an info of 65,536 bytes refused", "");
    memset(out, 0xaa, 64);
    PROVEN_TEST_ASSERT(!proven_crypto_oprf_finalize(out, too_long, blind, evaluated) && memcmp(out, zero, 64) == 0, "finalize: a long input refused", "");
    memset(out, 0xaa, 64);
    PROVEN_TEST_ASSERT(!proven_crypto_oprf_finalize(out, input, zero, evaluated) && memcmp(out, zero, 64) == 0, "finalize: a blind of zero refused", "");
    memset(out, 0xaa, 64);
    PROVEN_TEST_ASSERT(!proven_crypto_oprf_finalize(out, input, blind, zero) && memcmp(out, zero, 64) == 0, "finalize: the identity refused", "");
    evaluated[31] |= 0x80;
    memset(out, 0xaa, 64);
    PROVEN_TEST_ASSERT(!proven_crypto_oprf_finalize(out, input, blind, evaluated) && memcmp(out, zero, 64) == 0, "finalize: bytes that are no element refused", "");
    evaluated[31] &= 0x7f;

    /* Outputs over inputs. */
    proven_byte_t b[64], k[32];
    ok = proven_crypto_oprf_blind(blinded, blind, input) && proven_crypto_oprf_finalize(out, input, blind, evaluated);
    memcpy(b, in, 32);
    ok = ok && proven_crypto_oprf_blind(b, blind, view(b, 17)) && memcmp(b, blinded, 32) == 0;
    memcpy(b, blind, 32);
    ok = ok && proven_crypto_oprf_blind(b, b, input) && memcmp(b, blinded, 32) == 0;
    memcpy(b, blind, 32); memcpy(b + 32, evaluated, 32);
    ok = ok && proven_crypto_oprf_finalize(b, input, b, b + 32) && memcmp(b, out, 64) == 0;
    memcpy(b, in, 64);
    ok = ok && proven_crypto_oprf_finalize(b, view(b, 17), blind, evaluated) && memcmp(b, out, 64) == 0;
    ok = ok && proven_crypto_oprf_derive_key_pair(sk, pk, seed, input);
    memcpy(k, seed, 32); memcpy(b, in, 32);
    ok = ok && proven_crypto_oprf_derive_key_pair(k, b, k, view(b, 17)) && memcmp(k, sk, 32) == 0 && memcmp(b, pk, 32) == 0;
    PROVEN_TEST_ASSERT(ok, "outputs may be written over inputs", "");
    PROVEN_TEST_PASS("The OPRF behaves as RFC 9497 has it.");
    return 0;
}
