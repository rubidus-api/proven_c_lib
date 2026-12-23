/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "test_unit_sha3_vectors.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* sha3.h (FIPS 202, RFC-0084) against NIST's ACVP vectors: see test_unit_sha3_vectors.h. */

#define SHAKE(fn) ((fn) > 1000)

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

static bool once(int fn, proven_mem_view_t m, proven_byte_t *out, proven_size_t n) {
    switch (fn) {
    case 224: proven_sha3_224(m, out); return n == 28;
    case 256: proven_sha3_256(m, out); return n == 32;
    case 384: proven_sha3_384(m, out); return n == 48;
    case 512: proven_sha3_512(m, out); return n == 64;
    case 1128: return proven_shake128(m, mm(out, n)) == PROVEN_OK;
    default: return proven_shake256(m, mm(out, n)) == PROVEN_OK;
    }
}

/* The message in two pieces cut at `cut`; SHAKE's output cut at `cut_out`, with an empty call between. */
static bool in_two(int fn, proven_mem_view_t m, proven_size_t cut, proven_byte_t *out, proven_size_t n, proven_size_t cut_out) {
    const proven_mem_view_t a = mv(m.ptr, cut), b = mv(m.ptr + cut, m.size - cut);
    if (!SHAKE(fn)) {
        proven_sha3_t st;
        if (proven_sha3_init(&st, n) != PROVEN_OK) return false;
        proven_sha3_update(&st, a);
        proven_sha3_update(&st, b);
        proven_sha3_final(&st, out);
        return all_are((const proven_byte_t *)&st, sizeof st, 0);
    }
    proven_shake_t st;
    if (fn == 1128) proven_shake128_init(&st); else proven_shake256_init(&st);
    return proven_shake_update(&st, a) == PROVEN_OK && proven_shake_update(&st, b) == PROVEN_OK &&
           proven_shake_squeeze(&st, mm(out, cut_out)) == PROVEN_OK && proven_shake_squeeze(&st, mm(NULL, 0)) == PROVEN_OK &&
           proven_shake_squeeze(&st, mm(out + cut_out, n - cut_out)) == PROVEN_OK;
}

int main(void) {
    PROVEN_TEST_SUITE("sha3.h: SHA-3 and SHAKE",
        "Run NIST's ACVP cases for the four SHA-3 digests and both SHAKE functions one-shot, with every two-piece split of the message and of the output, and as a chain of 1,000; then the misuse each call refuses.",
        "Inspect crypto/src/sha3.c.");
    static proven_byte_t msg[512], want[1024], got[1024];
    const proven_size_t vectors = sizeof SHA3_VECTORS / sizeof SHA3_VECTORS[0], chains = sizeof SHA3_MONTE / sizeof SHA3_MONTE[0];

    PROVEN_TEST_SECTION("published vectors", "every ACVP case matches one-shot and at every split; a chain of 1,000 hashes ends where NIST's does.",
        "One-shot wrong: the permutation, the rate or the domain byte. Only splits wrong: sponge_absorb and sponge_squeeze's positions.");
    {
        bool one = true, split = true, squeeze = true, tail = true;
        for (proven_size_t v = 0; v < vectors; ++v) {
            const int fn = SHA3_VECTORS[v].fn;
            const proven_size_t m = unhex(SHA3_VECTORS[v].msg, msg, sizeof msg), n = unhex(SHA3_VECTORS[v].out, want, sizeof want);
            memset(got, 0xa5, sizeof got);
            one = one && once(fn, mv(msg, m), got, n) && memcmp(got, want, n) == 0;
            tail = tail && all_are(got + n, sizeof got - n, 0xa5);
            for (proven_size_t cut = 0; cut <= m; ++cut) {
                memset(got, 0, n);
                split = split && in_two(fn, mv(msg, m), cut, got, n, cut % (n + 1)) && memcmp(got, want, n) == 0;
            }
            for (proven_size_t cut = 0; SHAKE(fn) && cut <= n; ++cut) {
                memset(got, 0, n);
                squeeze = squeeze && in_two(fn, mv(msg, m), m / 2, got, n, cut) && memcmp(got, want, n) == 0;
            }
        }
        PROVEN_TEST_ASSERT(one, "all the vectors, one-shot", "");
        PROVEN_TEST_ASSERT(tail, "nothing written past the output", "");
        PROVEN_TEST_ASSERT(split, "the message in two pieces, every cut; a finished SHA-3 state is wiped", "");
        PROVEN_TEST_ASSERT(squeeze, "SHAKE's output in two pieces, every cut", "");

        bool chain = true;
        for (proven_size_t c = 0; c < chains; ++c) {
            const int fn = SHA3_MONTE[c].fn;
            const proven_size_t n = unhex(SHA3_MONTE[c].first, want, sizeof want);
            proven_size_t out_len = SHAKE(fn) ? SHA3_MONTE[c].max_out : n, last = out_len;
            proven_size_t in_len = unhex(SHA3_MONTE[c].seed, msg, sizeof msg);
            for (int i = 0; i < 1000; ++i) {
                chain = chain && once(fn, mv(msg, in_len), got, out_len);
                last = out_len;
                if (SHAKE(fn)) {
                    /* The next input is the output's first 16 bytes; its last two choose the next length. */
                    in_len = 16;
                    out_len = SHA3_MONTE[c].min_out + (((proven_size_t)got[last - 2] << 8 | got[last - 1]) % (SHA3_MONTE[c].max_out - SHA3_MONTE[c].min_out + 1));
                } else in_len = n;
                memcpy(msg, got, in_len);
            }
            chain = chain && last == n && memcmp(got, want, n) == 0;
        }
        PROVEN_TEST_ASSERT(chain, "the Monte Carlo chains, 1,000 hashes each", "");
    }

    PROVEN_TEST_SECTION("SHAKE's output", "a shorter output begins a longer one, whatever the size of the pieces; input and output may share a buffer.",
        "Check proven_shake_squeeze: the padding once, the position kept between calls.");
    {
        proven_byte_t whole[700], piece[700];
        bool same = proven_shake128(mv("proven", 6), mm(whole, sizeof whole)) == PROVEN_OK;
        for (proven_size_t step = 1; step <= 340; ++step) {
            proven_shake_t st;
            proven_shake128_init(&st);
            same = same && proven_shake_update(&st, mv("proven", 6)) == PROVEN_OK;
            memset(piece, 0, sizeof piece);
            for (proven_size_t at = 0; at < sizeof piece; at += step)
                same = same && proven_shake_squeeze(&st, mm(piece + at, sizeof piece - at < step ? sizeof piece - at : step)) == PROVEN_OK;
            same = same && memcmp(piece, whole, sizeof whole) == 0;
        }
        PROVEN_TEST_ASSERT(same, "700 bytes in pieces of 1 to 340", "");
        bool prefix = true;
        for (proven_size_t n = 0; n <= 340; ++n) prefix = prefix && proven_shake128(mv("proven", 6), mm(piece, n)) == PROVEN_OK && memcmp(piece, whole, n) == 0;
        PROVEN_TEST_ASSERT(prefix, "one-shot outputs of 0 to 340 bytes are its beginnings", "");
        memcpy(piece, "proven", 6);
        PROVEN_TEST_ASSERT(proven_shake128(mv(piece, 6), mm(piece, sizeof piece)) == PROVEN_OK && memcmp(piece, whole, sizeof whole) == 0, "in place", "");
        PROVEN_TEST_ASSERT(proven_shake256(mv("proven", 6), mm(piece, sizeof piece)) == PROVEN_OK && memcmp(piece, whole, 32) != 0, "SHAKE256 is another function", "");
    }

    PROVEN_TEST_SECTION("misuse", "bad lengths and null pointers are INVALID_ARG; a message after output, or a state never begun, INVALID_STATE; the state is as it was.",
        "Check the first lines of each public function in crypto/src/sha3.c.");
    {
        proven_sha3_t h;
        bool refused = proven_sha3_init(NULL, 32) == PROVEN_ERR_INVALID_ARG;
        for (proven_size_t n = 0; n <= 100; ++n) {
            const bool real = n == 28 || n == 32 || n == 48 || n == 64;
            refused = refused && proven_sha3_init(&h, n) == (real ? PROVEN_OK : PROVEN_ERR_INVALID_ARG);
        }
        refused = refused && proven_sha3_init(&h, PROVEN_SIZE_MAX) == PROVEN_ERR_INVALID_ARG;
        PROVEN_TEST_ASSERT(refused, "a digest length other than 28, 32, 48 and 64", "");
        memset(got, 0xa5, 64);
        proven_sha3_update(&h, mv("x", 1));
        proven_sha3_final(&h, got);
        PROVEN_TEST_ASSERT(all_are(got, 64, 0xa5), "a SHA-3 state whose init was refused writes nothing", "");

        proven_shake_t s = { 0 };
        PROVEN_TEST_ASSERT(proven_shake_update(&s, mv("x", 1)) == PROVEN_ERR_INVALID_STATE && proven_shake_squeeze(&s, mm(got, 8)) == PROVEN_ERR_INVALID_STATE &&
                           all_are(got, 64, 0xa5), "a SHAKE state never begun", "");
        proven_byte_t whole[64], again[64];
        proven_shake256_init(&s);
        bool ok = proven_shake256(mv("ab", 2), mm(whole, 64)) == PROVEN_OK && proven_shake_update(&s, mv("ab", 2)) == PROVEN_OK;
        ok = ok && proven_shake_update(&s, mv(NULL, 3)) == PROVEN_ERR_INVALID_ARG && proven_shake_squeeze(&s, mm(NULL, 3)) == PROVEN_ERR_INVALID_ARG;
        ok = ok && proven_shake_update(&s, mv(NULL, 0)) == PROVEN_OK;                /* still taking the message */
        ok = ok && proven_shake_squeeze(&s, mm(again, 10)) == PROVEN_OK && proven_shake_update(&s, mv("c", 1)) == PROVEN_ERR_INVALID_STATE;
        ok = ok && proven_shake_squeeze(&s, mm(again + 10, 54)) == PROVEN_OK && memcmp(whole, again, 64) == 0;
        PROVEN_TEST_ASSERT(ok, "refused calls leave a SHAKE state as it was", "");
        PROVEN_TEST_ASSERT(proven_shake_update(NULL, mv("x", 1)) == PROVEN_ERR_INVALID_ARG && proven_shake_squeeze(NULL, mm(got, 1)) == PROVEN_ERR_INVALID_ARG &&
                           proven_shake128(mv(NULL, 1), mm(got, 8)) == PROVEN_ERR_INVALID_ARG && proven_shake256(mv("x", 1), mm(NULL, 8)) == PROVEN_ERR_INVALID_ARG &&
                           all_are(got, 64, 0xa5), "null pointers", "");
    }
    PROVEN_TEST_PASS("SHA-3 and SHAKE behave as documented.");
    return 0;
}
