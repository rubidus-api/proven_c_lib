/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "test_unit_mlkem_vectors.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* mlkem.h (FIPS 203, RFC-0084) against published vectors: see test_unit_mlkem_vectors.h. */

static const struct { proven_size_t ek, dk, ct; } SIZE[4] = { { 0, 0, 0 },
    { PROVEN_MLKEM_512_EK_SIZE, PROVEN_MLKEM_512_DK_SIZE, PROVEN_MLKEM_512_CT_SIZE },
    { PROVEN_MLKEM_768_EK_SIZE, PROVEN_MLKEM_768_DK_SIZE, PROVEN_MLKEM_768_CT_SIZE },
    { PROVEN_MLKEM_1024_EK_SIZE, PROVEN_MLKEM_1024_DK_SIZE, PROVEN_MLKEM_1024_CT_SIZE } };

static proven_mem_view_t mv(const void *p, proven_size_t n) { return (proven_mem_view_t){ .ptr = (const proven_byte_t *)p, .size = n }; }
static proven_mem_mut_t mm(void *p, proven_size_t n) { return (proven_mem_mut_t){ .ptr = (proven_byte_t *)p, .size = n }; }

static proven_size_t unhex(const char *s, proven_byte_t *out, proven_size_t cap) {
    const proven_size_t n = strlen(s) / 2;
    if (n > cap) { fprintf(stderr, "vector longer than its buffer\n"); exit(2); }
    for (proven_size_t i = 0; i < n; ++i) {
        char c[3] = { s[2 * i], s[2 * i + 1], 0 };
        out[i] = (proven_byte_t)strtoul(c, NULL, 16);
    }
    return n;
}

static bool all_are(const proven_byte_t *p, proven_size_t n, proven_byte_t v) {
    for (proven_size_t i = 0; i < n; ++i) if (p[i] != v) return false;
    return true;
}

/* A generator that hands out SHAKE128 of nothing, and counts. */
typedef struct { proven_shake_t xof; proven_size_t drawn; } shake_rng_t;
static void shake_fill(void *ctx, void *buf, proven_size_t len) {
    shake_rng_t *r = ctx;
    if (proven_shake_squeeze(&r->xof, mm(buf, len)) != PROVEN_OK) exit(2);
    r->drawn += len;
}
static proven_u64 shake_u64(void *ctx) { proven_u64 v; shake_fill(ctx, &v, sizeof v); return v; }
static const proven_rng_vtable_t SHAKE_VT = { .next_u64 = shake_u64, .fill = shake_fill };
static proven_rng_t shake_rng(shake_rng_t *r) {
    proven_shake128_init(&r->xof);
    r->drawn = 0;
    return (proven_rng_t){ .vt = &SHAKE_VT, .ctx = r };
}

/* One that hands out the same byte: encapsulation with a message of our choosing. */
static void same_fill(void *ctx, void *buf, proven_size_t len) { memset(buf, *(const proven_byte_t *)ctx, len); }
static proven_u64 same_u64(void *ctx) { (void)ctx; return 0; }
static const proven_rng_vtable_t SAME_VT = { .next_u64 = same_u64, .fill = same_fill };

static proven_byte_t ek[4000], dk[4000], ct[4000], ek2[4000], dk2[5000], ct2[4000];

int main(void) {
    PROVEN_TEST_SUITE("mlkem.h: ML-KEM",
        "Make keys from published seeds and decapsulate published ciphertexts for all three sets; run 100 exchanges a set whose keys, ciphertexts and secrets hash to what OpenSSL computes; change ciphertexts and keys; then the misuse each call refuses.",
        "Inspect crypto/src/mlkem.c.");
    proven_byte_t seed[64], m = 0x5a, want[64], a[32], b[32], md[32];

    const proven_rng_t same = { .vt = &SAME_VT, .ctx = &m };

    PROVEN_TEST_SECTION("published vectors", "keys and secrets match NIST's and Wycheproof's.",
        "Keys wrong: sampling, the NTT or the 12-bit encoding. Only one 'kind' of ciphertext wrong: the comparison or the rejection secret in proven_mlkem_decaps.");
    {
        bool keys = true, tail = true;
        for (proven_size_t v = 0; v < sizeof MLKEM_KEYS / sizeof MLKEM_KEYS[0]; ++v) {
            const proven_mlkem_set_t set = (proven_mlkem_set_t)MLKEM_KEYS[v].set;
            const proven_size_t E = SIZE[set].ek, D = SIZE[set].dk;
            unhex(MLKEM_KEYS[v].seed, seed, sizeof seed); unhex(MLKEM_KEYS[v].keys, want, sizeof want);
            memset(ek, 0xa5, sizeof ek); memset(dk, 0xa5, sizeof dk);
            keys = keys && proven_mlkem_keygen_from_seed(set, seed, mm(ek, sizeof ek), mm(dk, sizeof dk)) == PROVEN_OK;
            tail = tail && all_are(ek + E, sizeof ek - E, 0xa5) && all_are(dk + D, sizeof dk - D, 0xa5);
            proven_sha3_t h;
            keys = keys && proven_sha3_init(&h, 32) == PROVEN_OK;
            proven_sha3_update(&h, mv(ek, E)); proven_sha3_update(&h, mv(dk, D)); proven_sha3_final(&h, md);
            keys = keys && memcmp(md, want, 32) == 0;
        }
        PROVEN_TEST_ASSERT(keys, "every key pair from its seed", "");
        PROVEN_TEST_ASSERT(tail, "nothing written past a key", "");
        for (proven_size_t v = 0; v < sizeof MLKEM_DECAPS / sizeof MLKEM_DECAPS[0]; ++v) {
            const mlkem_decaps_t *t = &MLKEM_DECAPS[v];
            const proven_mlkem_set_t set = (proven_mlkem_set_t)t->set;
            unhex(t->seed, seed, sizeof seed); unhex(t->secret, want, sizeof want);
            const proven_size_t n = unhex(t->ct, ct, sizeof ct);
            const bool ok = proven_mlkem_keygen_from_seed(set, seed, mm(ek, SIZE[set].ek), mm(dk, SIZE[set].dk)) == PROVEN_OK &&
                            proven_mlkem_decaps(set, mv(dk, SIZE[set].dk), mv(ct, n), a) == PROVEN_OK && memcmp(a, want, 32) == 0;
            PROVEN_TEST_ASSERT(ok, t->kind, "a published secret");
        }
    }

    PROVEN_TEST_SECTION("100 exchanges a set", "the hash of every key, ciphertext and secret is OpenSSL 3.5's; both sides agree each time.",
        "Published keys right and this wrong: encapsulation, compression, or a value only some inputs reach.");
    {
        /* Seeds, messages and random ciphertexts from SHAKE128 of nothing, in the order of C2SP's CCTV. */
        static const char *const HASH[4] = { "",
            "449120c6e320ef3e9fbfa2316e5f2d2e1e6dd37d8ff5d086d5d2db7d42aff0a1",
            "8d65b902f28edc683cebee2872962fd165a4d197c9e24ec74caa4470270df0b7",
            "c3ffe9ebecfa479c142656cbfbc6417efa05b77e994fe538eef4daed166363df" };
        for (int s = 1; s <= 3; ++s) {
            const proven_mlkem_set_t set = (proven_mlkem_set_t)s;
            const proven_size_t E = SIZE[s].ek, D = SIZE[s].dk, C = SIZE[s].ct;
            shake_rng_t src;
            const proven_rng_t rng = shake_rng(&src);
            proven_shake_t all;
            proven_shake128_init(&all);
            bool ok = true, agree = true;
            for (int i = 0; i < 100; ++i) {
                ok = ok && proven_mlkem_keygen(set, rng, mm(ek, E), mm(dk, D)) == PROVEN_OK;
                ok = ok && proven_mlkem_encaps(set, rng, mv(ek, E), mm(ct, C), a) == PROVEN_OK;
                agree = agree && proven_mlkem_decaps(set, mv(dk, D), mv(ct, C), b) == PROVEN_OK && memcmp(a, b, 32) == 0;
                proven_rng_fill(rng, ct2, C);
                ok = ok && proven_mlkem_decaps(set, mv(dk, D), mv(ct2, C), b) == PROVEN_OK;
                ok = ok && proven_shake_update(&all, mv(ek, E)) == PROVEN_OK && proven_shake_update(&all, mv(dk, D)) == PROVEN_OK &&
                     proven_shake_update(&all, mv(ct, C)) == PROVEN_OK && proven_shake_update(&all, mv(a, 32)) == PROVEN_OK && proven_shake_update(&all, mv(b, 32)) == PROVEN_OK;
            }
            ok = ok && proven_shake_squeeze(&all, mm(md, 32)) == PROVEN_OK;
            unhex(HASH[s], want, sizeof want);
            PROVEN_TEST_ASSERT(agree, "both sides have the same secret", "");
            PROVEN_TEST_ASSERT(ok && memcmp(md, want, 32) == 0, "all of it hashes to OpenSSL's", "");
            PROVEN_TEST_ASSERT(src.drawn == 100 * (96 + C), "64 random bytes a key pair, 32 an encapsulation", "");
        }
    }

    PROVEN_TEST_SECTION("changed ciphertexts and keys", "a changed ciphertext gives another secret and PROVEN_OK; a damaged key is refused.",
        "Inspect proven_mlkem_decaps's comparison and ek_valid.");
    for (int s = 1; s <= 3; ++s) {
        const proven_mlkem_set_t set = (proven_mlkem_set_t)s;
        const proven_size_t E = SIZE[s].ek, D = SIZE[s].dk, C = SIZE[s].ct;
        for (int i = 0; i < 64; ++i) seed[i] = (proven_byte_t)(i * 3 + s);
        PROVEN_TEST_ASSERT(proven_mlkem_keygen_from_seed(set, seed, mm(ek, E), mm(dk, D)) == PROVEN_OK &&
                           proven_mlkem_encaps(set, same, mv(ek, E), mm(ct, C), a) == PROVEN_OK, "a key pair and a ciphertext", "");
        bool other = true, repeat = true;
        for (proven_size_t i = 0; i < C; i += 13) {
            ct[i] ^= (proven_byte_t)(1u << (i % 8));
            other = other && proven_mlkem_decaps(set, mv(dk, D), mv(ct, C), b) == PROVEN_OK && memcmp(a, b, 32) != 0;
            repeat = repeat && proven_mlkem_decaps(set, mv(dk, D), mv(ct, C), md) == PROVEN_OK && memcmp(md, b, 32) == 0;
            ct[i] ^= (proven_byte_t)(1u << (i % 8));
        }
        ct[C - 1] ^= 0x80;
        other = other && proven_mlkem_decaps(set, mv(dk, D), mv(ct, C), b) == PROVEN_OK && memcmp(a, b, 32) != 0;
        /* the rejection secret is SHAKE256(z || ciphertext) */
        proven_shake_t j;
        proven_shake256_init(&j);
        const bool z = proven_shake_update(&j, mv(seed + 32, 32)) == PROVEN_OK && proven_shake_update(&j, mv(ct, C)) == PROVEN_OK &&
                       proven_shake_squeeze(&j, mm(md, 32)) == PROVEN_OK && memcmp(md, b, 32) == 0;
        ct[C - 1] ^= 0x80;
        PROVEN_TEST_ASSERT(other, "one bit of the ciphertext changed: another secret, no error", "");
        PROVEN_TEST_ASSERT(repeat, "the same one each time", "");
        PROVEN_TEST_ASSERT(z, "and it is the one FIPS 203 defines", "");

        /* The key dk carries, and its hash: any change is refused. The secret vector before them has no check. */
        bool refused = true;
        for (proven_size_t i = D - 64 - E; i < D - 32; i += 11) {
            dk[i] ^= 0x10;
            memset(b, 0xa5, sizeof b);
            refused = refused && proven_mlkem_decaps(set, mv(dk, D), mv(ct, C), b) == PROVEN_ERR_INVALID_FORMAT && all_are(b, 32, 0);
            dk[i] ^= 0x10;
        }
        PROVEN_TEST_ASSERT(refused, "a decapsulation key with its public part or hash changed", "");

        /* Each coefficient of ek in turn set to q - 1, q and 4095. */
        bool below = true, at = true, top = true, clean = true;
        for (proven_size_t i = 0; i < (E - 32) / 3 * 2; ++i) {
            static const unsigned X[3] = { 3328, 3329, 4095 };
            proven_byte_t *p = ek + i / 2 * 3, keep[3];
            memcpy(keep, p, 3);
            for (int x = 0; x < 3; ++x) {
                if (i % 2 == 0) { p[0] = (proven_byte_t)X[x]; p[1] = (proven_byte_t)((p[1] & 0xf0) | X[x] >> 8); }
                else { p[1] = (proven_byte_t)((p[1] & 0x0f) | (X[x] << 4 & 0xf0)); p[2] = (proven_byte_t)(X[x] >> 4); }
                if (x == 0 && i % 37 != 0) continue;
                memset(ct2, 0xa5, C); memset(b, 0xa5, sizeof b);
                const proven_err_t e = proven_mlkem_encaps(set, same, mv(ek, E), mm(ct2, C), b);
                if (x == 0) below = below && e == PROVEN_OK;
                else {
                    if (x == 1) at = at && e == PROVEN_ERR_INVALID_FORMAT; else top = top && e == PROVEN_ERR_INVALID_FORMAT;
                    clean = clean && all_are(ct2, C, 0xa5) && all_are(b, 32, 0);
                }
            }
            memcpy(p, keep, 3);
        }
        PROVEN_TEST_ASSERT(below, "an encapsulation key with a value of q - 1 is taken", "");
        PROVEN_TEST_ASSERT(at && top, "one with q or 4095, at every position, is not", "");
        PROVEN_TEST_ASSERT(clean, "a refusal zeroes the secret and leaves the ciphertext alone", "");
    }

    PROVEN_TEST_SECTION("misuse", "each refused call returns the documented error and writes nothing but a zeroed secret.",
        "Inspect keygen_check, encaps_check and the head of proven_mlkem_decaps.");
    for (int s = 1; s <= 3; ++s) {
        const proven_mlkem_set_t set = (proven_mlkem_set_t)s;
        const proven_size_t E = SIZE[s].ek, D = SIZE[s].dk, C = SIZE[s].ct;
        const proven_err_t arg = PROVEN_ERR_INVALID_ARG, small = PROVEN_ERR_OUT_OF_BOUNDS, bad = PROVEN_ERR_INVALID_FORMAT;
        shake_rng_t src;
        const proven_rng_t rng = shake_rng(&src), none = { 0 };
        memset(ek2, 0xa5, sizeof ek2); memset(dk2, 0xa5, sizeof dk2);
        PROVEN_TEST_ASSERT(proven_mlkem_keygen(set, rng, mm(ek2, E - 1), mm(dk2, D)) == small && proven_mlkem_keygen(set, rng, mm(ek2, E), mm(dk2, D - 1)) == small, "a key buffer a byte short", "");
        PROVEN_TEST_ASSERT(proven_mlkem_keygen(set, rng, mm(NULL, E), mm(dk2, D)) == arg && proven_mlkem_keygen(set, rng, mm(ek2, E), mm(NULL, D)) == arg &&
                           proven_mlkem_keygen(set, none, mm(ek2, E), mm(dk2, D)) == arg && proven_mlkem_keygen_from_seed(set, NULL, mm(ek2, E), mm(dk2, D)) == arg, "null pointers and an unset generator", "");
        PROVEN_TEST_ASSERT(proven_mlkem_keygen(set, rng, mm(dk2 + D - 1, E), mm(dk2, D)) == arg && proven_mlkem_keygen(set, rng, mm(dk2, E), mm(dk2 + E - 1, D)) == arg, "keys a byte into each other", "");
        for (int x = -1; x <= 4; x += 5)
            PROVEN_TEST_ASSERT(proven_mlkem_keygen((proven_mlkem_set_t)x, rng, mm(ek2, 4000), mm(dk2, 4000)) == arg, "an unknown set", "");
        PROVEN_TEST_ASSERT(proven_mlkem_keygen((proven_mlkem_set_t)0, rng, mm(ek2, 4000), mm(dk2, 4000)) == arg, "set zero", "");
        PROVEN_TEST_ASSERT(all_are(ek2, sizeof ek2, 0xa5) && all_are(dk2, sizeof dk2, 0xa5) && src.drawn == 0, "nothing written, nothing drawn", "");
        PROVEN_TEST_ASSERT(proven_mlkem_keygen(set, rng, mm(dk2 + D, E), mm(dk2, D)) == PROVEN_OK, "keys side by side", "");

        PROVEN_TEST_ASSERT(proven_mlkem_keygen(set, rng, mm(ek, E), mm(dk, D)) == PROVEN_OK, "a key pair", "");
        src.drawn = 0;
        memset(ct2, 0xa5, sizeof ct2);
#define REFUSED(call, err) (memset(b, 0xa5, sizeof b), (call) == (err) && all_are(b, 32, 0))
        PROVEN_TEST_ASSERT(REFUSED(proven_mlkem_encaps(set, rng, mv(ek, E - 1), mm(ct2, C), b), bad) && REFUSED(proven_mlkem_encaps(set, rng, mv(ek, E + 1), mm(ct2, C), b), bad) &&
                           REFUSED(proven_mlkem_encaps(set, rng, mv(ek, 0), mm(ct2, C), b), bad), "an encapsulation key of another length", "");
        PROVEN_TEST_ASSERT(REFUSED(proven_mlkem_encaps(set, rng, mv(ek, E), mm(ct2, C - 1), b), small), "a ciphertext buffer a byte short", "");
        PROVEN_TEST_ASSERT(REFUSED(proven_mlkem_encaps(set, rng, mv(NULL, E), mm(ct2, C), b), arg) && REFUSED(proven_mlkem_encaps(set, rng, mv(ek, E), mm(NULL, C), b), arg) &&
                           REFUSED(proven_mlkem_encaps(set, none, mv(ek, E), mm(ct2, C), b), arg) && REFUSED(proven_mlkem_encaps((proven_mlkem_set_t)4, rng, mv(ek, E), mm(ct2, C), b), arg) &&
                           proven_mlkem_encaps(set, rng, mv(ek, E), mm(ct2, C), NULL) == arg, "null pointers, an unset generator, an unknown set", "");
        PROVEN_TEST_ASSERT(REFUSED(proven_mlkem_encaps(set, rng, mv(ek, E), mm(ek + E - 1, C), b), arg), "a ciphertext over its key", "");
        PROVEN_TEST_ASSERT(all_are(ct2, sizeof ct2, 0xa5) && src.drawn == 0, "nothing written, nothing drawn", "");

        PROVEN_TEST_ASSERT(proven_mlkem_encaps(set, rng, mv(ek, E), mm(ct2, sizeof ct2), a) == PROVEN_OK && all_are(ct2 + C, sizeof ct2 - C, 0xa5), "a larger buffer: only the ciphertext written", "");
        PROVEN_TEST_ASSERT(REFUSED(proven_mlkem_decaps(set, mv(dk, D), mv(ct2, C - 1), b), bad) && REFUSED(proven_mlkem_decaps(set, mv(dk, D), mv(ct2, C + 1), b), bad) &&
                           REFUSED(proven_mlkem_decaps(set, mv(dk, D - 1), mv(ct2, C), b), bad) && REFUSED(proven_mlkem_decaps(set, mv(dk, D + 1), mv(ct2, C), b), bad), "a key or ciphertext of another length", "");
        PROVEN_TEST_ASSERT(REFUSED(proven_mlkem_decaps(set, mv(NULL, D), mv(ct2, C), b), arg) && REFUSED(proven_mlkem_decaps(set, mv(dk, D), mv(NULL, C), b), arg) &&
                           REFUSED(proven_mlkem_decaps((proven_mlkem_set_t)0, mv(dk, D), mv(ct2, C), b), arg) && proven_mlkem_decaps(set, mv(dk, D), mv(ct2, C), NULL) == arg, "null pointers and an unknown set", "");
        PROVEN_TEST_ASSERT(proven_mlkem_decaps(set, mv(dk, D), mv(ct2, C), b) == PROVEN_OK && memcmp(a, b, 32) == 0, "after all that the exchange still works", "");
    }

    PROVEN_TEST_PASS("ML-KEM behaves as documented.");
    return 0;
}
