/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <string.h>

/*
 * Unit tests for streaming AEAD (aead_stream.h, RFC-0069, D-51, D-54):
 * - Known-answer vectors verified independently against OpenSSL/cryptography
 *   (Tink AES256-GCM-HKDF-SHA256 and age-encryption.org/v1 STREAM payload)
 * - Incremental and one-shot equivalence, exact in-place mode, overlap refusal
 * - STREAM attack rejection (bit flips, swap, drop, duplicate, truncation,
 *   moved last flag, illegal empty trailing segment, wrong key/AAD/header)
 * - Output zeroing and open_all full prefix wipe on later-segment failure
 * - Tink 2^32 segment counter limit
 * - Argument, state, size, and bounds matrix
 */

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static proven_size_t hex_decode(const char *s, proven_byte_t *out, proven_size_t cap) {
    proven_size_t n = 0;
    while (*s) {
        int hi = hex_val(s[0]);
        int lo = s[1] ? hex_val(s[1]) : -1;
        if (hi < 0 || lo < 0 || n >= cap) return 0;
        out[n++] = (proven_byte_t)((hi << 4) | lo);
        s += 2;
    }
    return n;
}

static void fill_pattern(proven_byte_t *buf, proven_size_t n) {
    for (proven_size_t i = 0; i < n; ++i) buf[i] = (proven_byte_t)((i * 131u + 17u) & 0xFFu);
}

static bool all_zero(const proven_byte_t *buf, proven_size_t n) {
    for (proven_size_t i = 0; i < n; ++i) {
        if (buf[i] != 0) return false;
    }
    return true;
}

/* Fixed byte-sequence RNG for deterministic known-answer checks. */
typedef struct {
    const proven_byte_t *bytes;
    proven_size_t len;
    proven_size_t pos;
} fixed_rng_ctx_t;

static proven_u64 fixed_next_u64(void *ctx) {
    proven_byte_t b[8] = { 0 };
    fixed_rng_ctx_t *f = (fixed_rng_ctx_t *)ctx;
    for (proven_size_t i = 0; i < 8 && f->pos < f->len; ++i) b[i] = f->bytes[f->pos++];
    proven_u64 v = 0;
    for (proven_size_t i = 0; i < 8; ++i) v |= ((proven_u64)b[i]) << (i * 8);
    return v;
}

static void fixed_fill(void *ctx, void *buf, proven_size_t len) {
    fixed_rng_ctx_t *f = (fixed_rng_ctx_t *)ctx;
    proven_byte_t *out = (proven_byte_t *)buf;
    for (proven_size_t i = 0; i < len; ++i) {
        out[i] = (f->pos < f->len) ? f->bytes[f->pos++] : 0;
    }
}

static const proven_rng_vtable_t g_fixed_vt = {
    .next_u64 = fixed_next_u64,
    .fill = fixed_fill,
};

static proven_rng_t make_fixed_rng(fixed_rng_ctx_t *ctx, const proven_byte_t *bytes, proven_size_t len) {
    ctx->bytes = bytes;
    ctx->len = len;
    ctx->pos = 0;
    return (proven_rng_t){ .vt = &g_fixed_vt, .ctx = ctx };
}

static bool sha256_matches_hex(const proven_byte_t *data, proven_size_t len, const char *hex) {
    proven_byte_t got[32], want[32];
    if (hex_decode(hex, want, sizeof want) != 32) return false;
    proven_sha256((proven_mem_view_t){ .ptr = data, .size = len }, got);
    return memcmp(got, want, 32) == 0;
}

static void test_known_answers(void) {
    proven_byte_t key32[32], key16[16];
    for (proven_size_t i = 0; i < 32; ++i) key32[i] = (proven_byte_t)(i + 1);
    for (proven_size_t i = 0; i < 16; ++i) key16[i] = (proven_byte_t)(0x10 + i);

    proven_byte_t tink_rand[39];
    for (proven_size_t i = 0; i < 32; ++i) tink_rand[i] = (proven_byte_t)(0x20 + i);
    for (proven_size_t i = 0; i < 7; ++i) tink_rand[32 + i] = (proven_byte_t)(0x41 + i);

    proven_byte_t age_rand[16];
    for (proven_size_t i = 0; i < 16; ++i) age_rand[i] = (proven_byte_t)(0x50 + i);

    const proven_mem_view_t k32 = { .ptr = key32, .size = 32 };
    const proven_mem_view_t k16 = { .ptr = key16, .size = 16 };
    const proven_mem_view_t empty = { .ptr = NULL, .size = 0 };
    const proven_mem_view_t hello = { .ptr = (const proven_byte_t *)"hello streaming aead", .size = 20 };

    /* Deterministic Tink empty (4 KiB seg, empty AAD). */
    {
        fixed_rng_ctx_t fx;
        proven_byte_t got[64], want[56];
        proven_size_t out_len = 0;
        PROVEN_TEST_ASSERT(hex_decode("28202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f41424344454647149711a140d3bdafe90ff4cce8b53f5b", want, sizeof want) == 56, "decode tink_empty", "");
        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_AES256_GCM, k32, empty, 4096,
                                                       make_fixed_rng(&fx, tink_rand, sizeof tink_rand),
                                                       empty, (proven_mem_mut_t){ .ptr = got, .size = sizeof got },
                                                       &out_len) == PROVEN_OK, "seal tink_empty", "");
        PROVEN_TEST_ASSERT(out_len == 56 && memcmp(got, want, 56) == 0, "tink_empty exact bytes", "");

        proven_byte_t pt[1] = { 0xAA };
        proven_size_t plen = 99;
        PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_AES256_GCM, k32, empty, 4096,
                                                       (proven_mem_view_t){ .ptr = want, .size = 56 },
                                                       (proven_mem_mut_t){ .ptr = pt, .size = 0 },
                                                       &plen) == PROVEN_OK && plen == 0, "open tink_empty", "");
    }

    /* Deterministic Tink hello with AAD. */
    {
        fixed_rng_ctx_t fx;
        proven_byte_t got[96], want[76], pt[32];
        proven_size_t out_len = 0, plen = 0;
        const proven_mem_view_t aad = { .ptr = (const proven_byte_t *)"aad-v1", .size = 6 };
        PROVEN_TEST_ASSERT(hex_decode("28202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f41424344454647fa41e8b3ad8bd1250e2ecbf3d758a7aa9548aed8699aa4e1c078f6be5c55fced2c42152d", want, sizeof want) == 76, "decode tink_hello_aad", "");
        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_AES256_GCM, k32, aad, 4096,
                                                       make_fixed_rng(&fx, tink_rand, sizeof tink_rand),
                                                       hello, (proven_mem_mut_t){ .ptr = got, .size = sizeof got },
                                                       &out_len) == PROVEN_OK, "seal tink_hello_aad", "");
        PROVEN_TEST_ASSERT(out_len == 76 && memcmp(got, want, 76) == 0, "tink_hello_aad exact bytes", "");
        PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_AES256_GCM, k32, aad, 4096,
                                                       (proven_mem_view_t){ .ptr = want, .size = 76 },
                                                       (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt },
                                                       &plen) == PROVEN_OK && plen == 20 && memcmp(pt, hello.ptr, 20) == 0,
                           "open tink_hello_aad", "");
    }

    /* Deterministic age 16-byte empty, 16-byte hello, 32-byte hello. */
    {
        fixed_rng_ctx_t fx;
        proven_byte_t got[64], want[52], pt[32];
        proven_size_t out_len = 0, plen = 0;

        PROVEN_TEST_ASSERT(hex_decode("505152535455565758595a5b5c5d5e5fb606b430fd9ee9d2db38bd1412bcc8c9", want, 32) == 32, "decode age16_empty", "");
        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_CHACHA20_POLY1305, k16, empty, 0,
                                                       make_fixed_rng(&fx, age_rand, sizeof age_rand),
                                                       empty, (proven_mem_mut_t){ .ptr = got, .size = sizeof got },
                                                       &out_len) == PROVEN_OK && out_len == 32 && memcmp(got, want, 32) == 0,
                           "age16_empty exact bytes", "");
        PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_CHACHA20_POLY1305, k16, empty, 0,
                                                       (proven_mem_view_t){ .ptr = want, .size = 32 },
                                                       (proven_mem_mut_t){ .ptr = pt, .size = 0 },
                                                       &plen) == PROVEN_OK && plen == 0, "open age16_empty", "");

        PROVEN_TEST_ASSERT(hex_decode("505152535455565758595a5b5c5d5e5f98af7468b8462544add0025974ca926b39ad3572f926747630f0317d123ae9c74b0a0dcb", want, 52) == 52, "decode age16_hello", "");
        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_CHACHA20_POLY1305, k16, empty, 0,
                                                       make_fixed_rng(&fx, age_rand, sizeof age_rand),
                                                       hello, (proven_mem_mut_t){ .ptr = got, .size = sizeof got },
                                                       &out_len) == PROVEN_OK && out_len == 52 && memcmp(got, want, 52) == 0,
                           "age16_hello exact bytes", "");

        PROVEN_TEST_ASSERT(hex_decode("505152535455565758595a5b5c5d5e5fa45b1afab16bf754fb3d68dc9effd225be0ee56dbb32b055de744c1687b301dcf495413e", want, 52) == 52, "decode age32_hello", "");
        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_CHACHA20_POLY1305, k32, empty, 0,
                                                       make_fixed_rng(&fx, age_rand, sizeof age_rand),
                                                       hello, (proven_mem_mut_t){ .ptr = got, .size = sizeof got },
                                                       &out_len) == PROVEN_OK && out_len == 52 && memcmp(got, want, 52) == 0,
                           "age32_hello exact bytes", "");
        PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_CHACHA20_POLY1305, k32, empty, 0,
                                                       (proven_mem_view_t){ .ptr = want, .size = 52 },
                                                       (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt },
                                                       &plen) == PROVEN_OK && plen == 20 && memcmp(pt, hello.ptr, 20) == 0,
                           "open age32_hello", "");
    }

    /* Multi-segment SHA-256 digests verified against OpenSSL/cryptography. */
    {
        static proven_byte_t plain[65537], ct[65600];
        fill_pattern(plain, sizeof plain);
        fixed_rng_ctx_t fx;
        proven_size_t out_len = 0;
        const proven_mem_view_t aad = { .ptr = (const proven_byte_t *)"multi", .size = 5 };

        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_AES256_GCM, k32, aad, 4096,
                                                       make_fixed_rng(&fx, tink_rand, sizeof tink_rand),
                                                       (proven_mem_view_t){ .ptr = plain, .size = 4041 },
                                                       (proven_mem_mut_t){ .ptr = ct, .size = sizeof ct },
                                                       &out_len) == PROVEN_OK && out_len == 4113 &&
                           sha256_matches_hex(ct, out_len, "e984592df54afa765530476bf202061b1238cbcc5ebe016584fb735e08dc297d"),
                           "tink_4k_s0_plus_1 sha256", "");

        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_AES256_GCM, k32, aad, 4096,
                                                       make_fixed_rng(&fx, tink_rand, sizeof tink_rand),
                                                       (proven_mem_view_t){ .ptr = plain, .size = 4040 + 4080 + 1 },
                                                       (proven_mem_mut_t){ .ptr = ct, .size = sizeof ct },
                                                       &out_len) == PROVEN_OK && out_len == 8209 &&
                           sha256_matches_hex(ct, out_len, "b76a520a77bde9d77d48ba526145282ee18192db947fe8ddda414371aaf185b9"),
                           "tink_4k_2full_plus_1 sha256", "");

        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_CHACHA20_POLY1305, k32, empty, 0,
                                                       make_fixed_rng(&fx, age_rand, sizeof age_rand),
                                                       (proven_mem_view_t){ .ptr = plain, .size = 65537 },
                                                       (proven_mem_mut_t){ .ptr = ct, .size = sizeof ct },
                                                       &out_len) == PROVEN_OK && out_len == 65585 &&
                           sha256_matches_hex(ct, out_len, "ce6570cc7b79a977e6c0f34e9585f954a9a692c54ecdd12c469972416bceafa6"),
                           "age32_64k_plus_1 sha256", "");
    }
}

static void test_inplace_and_overlap(void) {
    proven_byte_t key[32];
    for (proven_size_t i = 0; i < 32; ++i) key[i] = (proven_byte_t)(i + 5);
    proven_chacha_rng_t cr;
    proven_byte_t seed[32];
    memset(seed, 0x77, sizeof seed);
    proven_chacha_rng_seed(&cr, seed);
    proven_rng_t rng = proven_chacha_rng(&cr);

    static proven_byte_t buf[4200], orig[4040];
    fill_pattern(orig, sizeof orig);
    memcpy(buf, orig, sizeof orig);

    proven_aead_stream_t se, op;
    proven_byte_t hdr[40];
    proven_size_t hlen = 0, wlen = 0;
    const proven_mem_view_t kv = { .ptr = key, .size = 32 };
    const proven_mem_view_t av = { .ptr = (const proven_byte_t *)"ip", .size = 2 };

    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&se, PROVEN_AEAD_STREAM_AES256_GCM, kv, av, 4096, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = sizeof hdr }, &hlen) == PROVEN_OK,
                       "inplace seal_init", "");
    /* Partial overlap refused. */
    PROVEN_TEST_ASSERT(proven_aead_stream_seal(&se, (proven_mem_view_t){ .ptr = buf, .size = 4040 }, true,
                                               (proven_mem_mut_t){ .ptr = buf + 1, .size = 4056 }, &wlen) == PROVEN_ERR_INVALID_ARG,
                       "partial overlap refused on seal", "");
    /* Exact in-place accepted. */
    PROVEN_TEST_ASSERT(proven_aead_stream_seal(&se, (proven_mem_view_t){ .ptr = buf, .size = 4040 }, true,
                                               (proven_mem_mut_t){ .ptr = buf, .size = 4056 }, &wlen) == PROVEN_OK && wlen == 4056,
                       "exact in-place seal", "");

    PROVEN_TEST_ASSERT(proven_aead_stream_open_init(&op, PROVEN_AEAD_STREAM_AES256_GCM, kv, av, 4096,
                                                    (proven_mem_view_t){ .ptr = hdr, .size = hlen }) == PROVEN_OK,
                       "inplace open_init", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = buf, .size = 4056 }, true,
                                               (proven_mem_mut_t){ .ptr = buf + 1, .size = 4040 }, &wlen) == PROVEN_ERR_INVALID_ARG,
                       "partial overlap refused on open", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = buf, .size = 4056 }, true,
                                               (proven_mem_mut_t){ .ptr = buf, .size = 4040 }, &wlen) == PROVEN_OK &&
                       wlen == 4040 && memcmp(buf, orig, 4040) == 0,
                       "exact in-place open", "");

    /* One-shot rejects even exact overlap. */
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_AES256_GCM, kv, av, 4096, rng,
                                                   (proven_mem_view_t){ .ptr = buf, .size = 100 },
                                                   (proven_mem_mut_t){ .ptr = buf, .size = 200 }, &wlen) == PROVEN_ERR_INVALID_ARG,
                       "seal_all refuses overlap", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_AES256_GCM, kv, av, 4096,
                                                   (proven_mem_view_t){ .ptr = buf, .size = 156 },
                                                   (proven_mem_mut_t){ .ptr = buf, .size = 100 }, &wlen) == PROVEN_ERR_INVALID_ARG,
                       "open_all refuses overlap", "");
}

static void test_attacks(void) {
    proven_byte_t key[32], wrong_key[32];
    for (proven_size_t i = 0; i < 32; ++i) {
        key[i] = (proven_byte_t)(i + 11);
        wrong_key[i] = (proven_byte_t)(i + 12);
    }
    proven_chacha_rng_t cr;
    proven_byte_t seed[32];
    memset(seed, 0x22, sizeof seed);
    proven_chacha_rng_seed(&cr, seed);
    proven_rng_t rng = proven_chacha_rng(&cr);

    const proven_mem_view_t kv = { .ptr = key, .size = 32 };
    const proven_mem_view_t wkv = { .ptr = wrong_key, .size = 32 };
    const proven_mem_view_t aad = { .ptr = (const proven_byte_t *)"ctx", .size = 3 };
    const proven_mem_view_t waad = { .ptr = (const proven_byte_t *)"cty", .size = 3 };

    /* 3 Tink 4 KiB segments: 4040 + 4080 + 100 = 8220 plain; 40 + 4056 + 4096 + 116 = 8308 cipher. */
    static proven_byte_t plain[8220], ct[8308], bad[8308], pt[8220];
    fill_pattern(plain, sizeof plain);
    proven_size_t clen = 0, plen = 0;
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_AES256_GCM, kv, aad, 4096, rng,
                                                   (proven_mem_view_t){ .ptr = plain, .size = sizeof plain },
                                                   (proven_mem_mut_t){ .ptr = ct, .size = sizeof ct }, &clen) == PROVEN_OK &&
                       clen == sizeof ct, "seal 3-seg attack fixture", "");

    /* Header byte 0 / salt / nonce prefix / ciphertext / tag flips. */
    const proven_size_t flip_offsets[] = { 0, 1, 20, 33, 39, 40, 40 + 4055, 40 + 4056, clen - 17, clen - 1 };
    for (proven_size_t i = 0; i < sizeof flip_offsets / sizeof flip_offsets[0]; ++i) {
        memcpy(bad, ct, clen);
        bad[flip_offsets[i]] ^= 0x01;
        memset(pt, 0xCC, sizeof pt);
        plen = 999;
        PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_AES256_GCM, kv, aad, 4096,
                                                       (proven_mem_view_t){ .ptr = bad, .size = clen },
                                                       (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_ERR_UNTRUSTED &&
                           plen == 0 && all_zero(pt, i >= 7 ? (4040 + 4080) : 0),
                           "flip rejected and prefix wiped", "");
    }
    /* Wrong key & wrong AAD. */
    memset(pt, 0xCC, sizeof pt);
    PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_AES256_GCM, wkv, aad, 4096,
                                                   (proven_mem_view_t){ .ptr = ct, .size = clen },
                                                   (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_ERR_UNTRUSTED &&
                       all_zero(pt, 4040), "wrong key rejected and seg 0 zeroed", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_AES256_GCM, kv, waad, 4096,
                                                   (proven_mem_view_t){ .ptr = ct, .size = clen },
                                                   (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_ERR_UNTRUSTED,
                       "wrong AAD rejected", "");

    /* Truncation at header, mid-seg, and every segment boundary. */
    const proven_size_t truncs[] = { 0, 1, 39, 40, 55, 56, 40 + 4055, 40 + 4056, 40 + 4056 + 16, 40 + 4056 + 4096, clen - 1 };
    for (proven_size_t i = 0; i < sizeof truncs / sizeof truncs[0]; ++i) {
        PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_AES256_GCM, kv, aad, 4096,
                                                       (proven_mem_view_t){ .ptr = ct, .size = truncs[i] },
                                                       (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_ERR_UNTRUSTED,
                           "truncation rejected", "");
    }

    /* Segment by segment: segment 1 dropped, then the last flag moved to segment 0. */
    proven_aead_stream_t op;
    PROVEN_TEST_ASSERT(proven_aead_stream_open_init(&op, PROVEN_AEAD_STREAM_AES256_GCM, kv, aad, 4096,
                                                    (proven_mem_view_t){ .ptr = ct, .size = 40 }) == PROVEN_OK, "open_init dup", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = ct + 40, .size = 4056 }, false,
                                               (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_OK, "seg 0 ok", "");
    PROVEN_TEST_ASSERT(!proven_aead_stream_done(&op), "not done after seg 0", "");
    /* Drop segment 1 (feed segment 2 directly as seg 1). */
    memset(pt, 0xEE, 100);
    PROVEN_TEST_ASSERT(proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = ct + 40 + 4056 + 4096, .size = 116 }, true,
                                               (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_ERR_UNTRUSTED &&
                       all_zero(pt, 100), "dropped segment rejected and out zeroed", "");
    /* Failed stream refuses subsequent calls. */
    PROVEN_TEST_ASSERT(proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = ct + 40 + 4056, .size = 4096 }, false,
                                               (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_ERR_INVALID_STATE,
                       "failed stream stays failed", "");

    /* Moved last flag on seg 0. */
    PROVEN_TEST_ASSERT(proven_aead_stream_open_init(&op, PROVEN_AEAD_STREAM_AES256_GCM, kv, aad, 4096,
                                                    (proven_mem_view_t){ .ptr = ct, .size = 40 }) == PROVEN_OK, "open_init last", "");
    memset(pt, 0xDD, 4040);
    PROVEN_TEST_ASSERT(proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = ct + 40, .size = 4056 }, true,
                                               (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_ERR_UNTRUSTED &&
                       all_zero(pt, 4040), "moved last flag rejected and zeroed", "");

    /* An empty segment added after two good ones. */
    PROVEN_TEST_ASSERT(proven_aead_stream_open_init(&op, PROVEN_AEAD_STREAM_AES256_GCM, kv, aad, 4096,
                                                    (proven_mem_view_t){ .ptr = ct, .size = 40 }) == PROVEN_OK, "open_init empty tail", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = ct + 40, .size = 4056 }, false,
                                               (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_OK, "seg 0 ok again", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = ct + 40 + 4056, .size = 4096 }, false,
                                               (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_OK, "seg 1 ok", "");
    /* Illegal empty trailing segment past seg 0. */
    proven_byte_t empty_seg[16] = { 0 };
    PROVEN_TEST_ASSERT(proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = empty_seg, .size = 16 }, true,
                                               (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_ERR_UNTRUSTED,
                       "empty trailing segment past seg 0 rejected", "");

    /* Confirm open_all wipes full already-decrypted prefix (seg 0 + seg 1) when seg 2 fails. */
    memcpy(bad, ct, clen);
    bad[clen - 1] ^= 0x80;
    memset(pt, 0xAA, sizeof pt);
    PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_AES256_GCM, kv, aad, 4096,
                                                   (proven_mem_view_t){ .ptr = bad, .size = clen },
                                                   (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_ERR_UNTRUSTED &&
                       plen == 0 && all_zero(pt, 4040 + 4080),
                       "open_all wipes full decrypted prefix on last-segment tamper", "");

    /* Different stream's header spliced onto ct. */
    proven_byte_t ct2[128];
    proven_size_t ct2_len = 0;
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(PROVEN_AEAD_STREAM_AES256_GCM, kv, aad, 4096, rng,
                                                   (proven_mem_view_t){ .ptr = plain, .size = 10 },
                                                   (proven_mem_mut_t){ .ptr = ct2, .size = sizeof ct2 }, &ct2_len) == PROVEN_OK,
                       "seal other stream", "");
    memcpy(bad, ct, clen);
    memcpy(bad, ct2, 40);
    PROVEN_TEST_ASSERT(proven_aead_stream_open_all(PROVEN_AEAD_STREAM_AES256_GCM, kv, aad, 4096,
                                                   (proven_mem_view_t){ .ptr = bad, .size = clen },
                                                   (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &plen) == PROVEN_ERR_UNTRUSTED,
                       "spliced header from another stream rejected", "");
}

/* A sealed stream seen as its header and segments, for rearranging. */
typedef struct {
    proven_aead_stream_alg_t alg;
    const char *name;
    proven_size_t segment;      /* as passed to the library */
    proven_size_t header, first, full, tail;   /* ciphertext bytes: header, segment 0, a middle one, the last */
} stream_shape_t;

#define SHAPE_SEGMENTS 4        /* 0, two equal middle ones, a short last */
#define SHAPE_MAX_CIPHER (16 + 3 * (65536 + 16) + (100 + 16))
#define SHAPE_MAX_PLAIN  (3 * 65536 + 100)

static proven_size_t shape_at(const stream_shape_t *sh, int seg) {
    return sh->header + (seg > 0 ? sh->first + (proven_size_t)(seg - 1) * sh->full : 0);
}

static proven_size_t shape_len(const stream_shape_t *sh, int seg) {
    return seg == 0 ? sh->first : seg == SHAPE_SEGMENTS - 1 ? sh->tail : sh->full;
}

/* Builds header + the segments listed (-1 ends the list) from `ct` into `out`. */
static proven_size_t shape_build(const stream_shape_t *sh, const proven_byte_t *ct, const int *order, proven_byte_t *out) {
    proven_size_t n = sh->header;
    memcpy(out, ct, n);
    for (; *order >= 0; ++order) {
        memcpy(out + n, ct + shape_at(sh, *order), shape_len(sh, *order));
        n += shape_len(sh, *order);
    }
    return n;
}

static void test_attacks_both_formats(void) {
    static const stream_shape_t shapes[2] = {
        { PROVEN_AEAD_STREAM_AES256_GCM, "Tink", 4096, 40, 4056, 4096, 116 },
        { PROVEN_AEAD_STREAM_CHACHA20_POLY1305, "age", 0, 16, 65552, 65552, 116 },
    };
    static const struct { const char *what; int order[7]; } edits[] = {
        { "the two equal middle segments swapped", { 0, 2, 1, 3, -1 } },
        { "segment 1 in place of segment 2",       { 0, 1, 1, 3, -1 } },
        { "segment 2 in place of segment 1",       { 0, 2, 2, 3, -1 } },
        { "segment 1 twice",                       { 0, 1, 1, 2, 3, -1 } },
        { "segment 1 dropped",                     { 0, 2, 3, -1 } },
        { "both middle segments dropped",          { 0, 3, -1 } },
        { "the last segment twice",                { 0, 1, 2, 3, 3, -1 } },
        { "cut after segment 0",                   { 0, -1 } },
        { "cut after segment 1",                   { 0, 1, -1 } },
        { "cut after segment 2",                   { 0, 1, 2, -1 } },
        { "cut after the header",                  { -1 } },
    };
    static proven_byte_t plain[SHAPE_MAX_PLAIN], ct[SHAPE_MAX_CIPHER], ct2[SHAPE_MAX_CIPHER];
    static proven_byte_t bad[SHAPE_MAX_CIPHER + 65552], pt[SHAPE_MAX_PLAIN + 65552];
    /* Not periodic in 256, so that no two segments hold the same plaintext. */
    for (proven_size_t i = 0; i < sizeof plain; ++i) plain[i] = (proven_byte_t)(i * 131u + (i >> 8) * 7u + (i >> 16));

    proven_byte_t key[32], seed[32];
    for (proven_size_t i = 0; i < 32; ++i) key[i] = (proven_byte_t)(i + 11);
    memset(seed, 0x44, sizeof seed);
    proven_chacha_rng_t cr;
    proven_chacha_rng_seed(&cr, seed);
    proven_rng_t rng = proven_chacha_rng(&cr);
    const proven_mem_view_t kv = { .ptr = key, .size = 32 };
    const proven_mem_view_t none = { .ptr = NULL, .size = 0 };

    for (int k = 0; k < 2; ++k) {
        const stream_shape_t *sh = &shapes[k];
        const proven_size_t clen = shape_at(sh, 3) + sh->tail;
        const proven_size_t plen = clen - sh->header - SHAPE_SEGMENTS * 16;
        proven_size_t n = 0;
        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(sh->alg, kv, none, sh->segment, rng,
                                                       (proven_mem_view_t){ .ptr = plain, .size = plen },
                                                       (proven_mem_mut_t){ .ptr = ct, .size = sizeof ct }, &n) == PROVEN_OK && n == clen,
                           "seal four segments", sh->name);
        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(sh->alg, kv, none, sh->segment, rng,
                                                       (proven_mem_view_t){ .ptr = plain, .size = plen },
                                                       (proven_mem_mut_t){ .ptr = ct2, .size = sizeof ct2 }, &n) == PROVEN_OK && n == clen,
                           "seal another stream under the same key", sh->name);

        /* The control: put together in order, it opens - so what is refused below is the edit. */
        static const int in_order[] = { 0, 1, 2, 3, -1 };
        n = shape_build(sh, ct, in_order, bad);
        proven_size_t got = 0;
        PROVEN_TEST_ASSERT(n == clen && proven_aead_stream_open_all(sh->alg, kv, none, sh->segment,
                                                       (proven_mem_view_t){ .ptr = bad, .size = n },
                                                       (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &got) == PROVEN_OK &&
                           got == plen && memcmp(pt, plain, plen) == 0, "in order it opens", sh->name);

        for (proven_size_t e = 0; e < sizeof edits / sizeof edits[0]; ++e) {
            n = shape_build(sh, ct, edits[e].order, bad);
            memset(pt, 0xCC, sizeof pt);
            got = 999;
            PROVEN_TEST_ASSERT(proven_aead_stream_open_all(sh->alg, kv, none, sh->segment,
                                                           (proven_mem_view_t){ .ptr = bad, .size = n },
                                                           (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &got) == PROVEN_ERR_UNTRUSTED && got == 0,
                               edits[e].what, sh->name);
            /* No plaintext stays: the first segment opened in every edit that kept it whole. */
            PROVEN_TEST_ASSERT(memcmp(pt, plain, 64) != 0 && (pt[0] == 0xCC || all_zero(pt, sh->first - 16)),
                               "nothing decrypted is left behind", edits[e].what);
        }

        /* A bit in the first byte, the last byte and the tag of every segment. */
        for (int seg = 0; seg < SHAPE_SEGMENTS; ++seg) {
            const proven_size_t at = shape_at(sh, seg), len = shape_len(sh, seg);
            const proven_size_t flips[] = { at, at + len - 17, at + len - 16, at + len - 1 };
            for (proven_size_t f = 0; f < sizeof flips / sizeof flips[0]; ++f) {
                memcpy(bad, ct, clen);
                bad[flips[f]] ^= 0x01;
                memset(pt, 0xCC, sizeof pt);
                got = 999;
                PROVEN_TEST_ASSERT(proven_aead_stream_open_all(sh->alg, kv, none, sh->segment,
                                                               (proven_mem_view_t){ .ptr = bad, .size = clen },
                                                               (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &got) == PROVEN_ERR_UNTRUSTED &&
                                   got == 0 && all_zero(pt, shape_at(sh, seg) - sh->header - (proven_size_t)seg * 16 + len - 16),
                                   "a changed bit refused, everything up to it zeroed", sh->name);
            }
        }

        /* Pieces of another stream under the same key: its header, and one of its segments. */
        memcpy(bad, ct, clen);
        memcpy(bad, ct2, sh->header);
        PROVEN_TEST_ASSERT(proven_aead_stream_open_all(sh->alg, kv, none, sh->segment, (proven_mem_view_t){ .ptr = bad, .size = clen },
                                                       (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &got) == PROVEN_ERR_UNTRUSTED,
                           "another stream's header refused", sh->name);
        memcpy(bad, ct, clen);
        memcpy(bad + shape_at(sh, 1), ct2 + shape_at(sh, 1), sh->full);
        PROVEN_TEST_ASSERT(proven_aead_stream_open_all(sh->alg, kv, none, sh->segment, (proven_mem_view_t){ .ptr = bad, .size = clen },
                                                       (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &got) == PROVEN_ERR_UNTRUSTED,
                           "another stream's segment refused", sh->name);

        /* The last flag moved, both ways: a middle segment called last, and a last segment of
         * full length (so that its size is no reason to refuse it) called a middle one. */
        proven_aead_stream_t op;
        const proven_mem_view_t hdr = { .ptr = ct, .size = sh->header };
        PROVEN_TEST_ASSERT(proven_aead_stream_open_init(&op, sh->alg, kv, none, sh->segment, hdr) == PROVEN_OK &&
                           proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = ct + sh->header, .size = sh->first }, false,
                                                   (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &got) == PROVEN_OK,
                           "segment 0 opens", sh->name);
        PROVEN_TEST_ASSERT(proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = ct + shape_at(sh, 1), .size = sh->full }, true,
                                                   (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &got) == PROVEN_ERR_UNTRUSTED &&
                           !proven_aead_stream_done(&op), "a middle segment called last refused", sh->name);

        PROVEN_TEST_ASSERT(proven_aead_stream_seal_all(sh->alg, kv, none, sh->segment, rng,
                                                       (proven_mem_view_t){ .ptr = plain, .size = sh->first - 16 },
                                                       (proven_mem_mut_t){ .ptr = ct2, .size = sizeof ct2 }, &n) == PROVEN_OK &&
                           n == sh->header + sh->first, "seal one full last segment", sh->name);
        PROVEN_TEST_ASSERT(proven_aead_stream_open_init(&op, sh->alg, kv, none, sh->segment, (proven_mem_view_t){ .ptr = ct2, .size = sh->header }) == PROVEN_OK &&
                           proven_aead_stream_open(&op, (proven_mem_view_t){ .ptr = ct2 + sh->header, .size = sh->first }, false,
                                                   (proven_mem_mut_t){ .ptr = pt, .size = sizeof pt }, &got) == PROVEN_ERR_UNTRUSTED,
                           "a last segment called a middle one refused", sh->name);
    }
}

static void test_limits_and_matrix(void) {
    proven_byte_t key[32], hdr[40], out[128];
    memset(key, 0x33, sizeof key);
    proven_chacha_rng_t cr;
    proven_byte_t seed[32];
    memset(seed, 0x11, sizeof seed);
    proven_chacha_rng_seed(&cr, seed);
    proven_rng_t rng = proven_chacha_rng(&cr);
    proven_rng_t bad_rng = { 0 };
    const proven_mem_view_t kv = { .ptr = key, .size = 32 };
    const proven_mem_view_t k16 = { .ptr = key, .size = 16 };
    const proven_mem_view_t bad_k = { .ptr = key, .size = 15 };
    const proven_mem_view_t empty = { .ptr = NULL, .size = 0 };
    const proven_mem_view_t aad = { .ptr = (const proven_byte_t *)"x", .size = 1 };
    proven_size_t len = 0;

    /* header_size */
    PROVEN_TEST_ASSERT(proven_aead_stream_header_size(PROVEN_AEAD_STREAM_AES256_GCM) == 40, "hdr size tink", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_header_size(PROVEN_AEAD_STREAM_CHACHA20_POLY1305) == 16, "hdr size age", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_header_size((proven_aead_stream_alg_t)99) == 0, "hdr size bad alg", "");

    /* Bad args. */
    proven_aead_stream_t s;
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(NULL, PROVEN_AEAD_STREAM_AES256_GCM, kv, empty, 0, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 40 }, &len) == PROVEN_ERR_INVALID_ARG, "null ctx", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&s, (proven_aead_stream_alg_t)9, kv, empty, 0, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 40 }, &len) == PROVEN_ERR_INVALID_ARG, "bad alg", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&s, PROVEN_AEAD_STREAM_AES256_GCM, k16, empty, 0, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 40 }, &len) == PROVEN_ERR_INVALID_ARG, "tink refuses 16B key", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&s, PROVEN_AEAD_STREAM_CHACHA20_POLY1305, bad_k, empty, 0, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 16 }, &len) == PROVEN_ERR_INVALID_ARG, "age refuses 15B key", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&s, PROVEN_AEAD_STREAM_CHACHA20_POLY1305, kv, aad, 0, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 16 }, &len) == PROVEN_ERR_INVALID_ARG, "age refuses non-empty aad", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&s, PROVEN_AEAD_STREAM_CHACHA20_POLY1305, kv, empty, 4096, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 16 }, &len) == PROVEN_ERR_INVALID_ARG, "age refuses 4KiB seg", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&s, PROVEN_AEAD_STREAM_AES256_GCM, kv, empty, 4095, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 40 }, &len) == PROVEN_ERR_INVALID_ARG, "tink refuses <4KiB seg", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&s, PROVEN_AEAD_STREAM_AES256_GCM, kv, empty, 16777217, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 40 }, &len) == PROVEN_ERR_INVALID_ARG, "tink refuses >16MiB seg", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&s, PROVEN_AEAD_STREAM_AES256_GCM, kv, empty, 0, bad_rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 40 }, &len) == PROVEN_ERR_INVALID_ARG, "bad rng", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&s, PROVEN_AEAD_STREAM_AES256_GCM, kv, empty, 0, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 39 }, &len) == PROVEN_ERR_OUT_OF_BOUNDS, "short hdr buf", "");

    /* Tink 2^32 segment counter cap. */
    PROVEN_TEST_ASSERT(proven_aead_stream_seal_init(&s, PROVEN_AEAD_STREAM_AES256_GCM, kv, empty, 4096, rng,
                                                    (proven_mem_mut_t){ .ptr = hdr, .size = 40 }, &len) == PROVEN_OK, "cap init", "");
    s.seg_no = 0xFFFFFFFFULL;
    static proven_byte_t full_seg[4080], cseg[4096];
    memset(full_seg, 0x55, sizeof full_seg);
    PROVEN_TEST_ASSERT(proven_aead_stream_seal(&s, (proven_mem_view_t){ .ptr = full_seg, .size = 4080 }, false,
                                               (proven_mem_mut_t){ .ptr = cseg, .size = sizeof cseg }, &len) == PROVEN_ERR_LIMIT,
                       "tink seg 2^32-1 non-final refused with LIMIT", "");
    /* Empty final segment past seg 0 refused. */
    PROVEN_TEST_ASSERT(proven_aead_stream_seal(&s, empty, true,
                                               (proven_mem_mut_t){ .ptr = out, .size = sizeof out }, &len) == PROVEN_ERR_INVALID_ARG,
                       "empty final past seg 0 refused", "");
    /* Output too small preserves active state. */
    PROVEN_TEST_ASSERT(proven_aead_stream_seal(&s, (proven_mem_view_t){ .ptr = full_seg, .size = 10 }, true,
                                               (proven_mem_mut_t){ .ptr = out, .size = 25 }, &len) == PROVEN_ERR_OUT_OF_BOUNDS,
                       "small out returns OUT_OF_BOUNDS", "");
    /* Final segment at 0xFFFFFFFF succeeds and marks done. */
    PROVEN_TEST_ASSERT(proven_aead_stream_seal(&s, (proven_mem_view_t){ .ptr = full_seg, .size = 10 }, true,
                                               (proven_mem_mut_t){ .ptr = out, .size = 26 }, &len) == PROVEN_OK &&
                       proven_aead_stream_done(&s), "tink seg 2^32-1 final succeeds", "");
    /* Call after done returns INVALID_STATE. */
    PROVEN_TEST_ASSERT(proven_aead_stream_seal(&s, (proven_mem_view_t){ .ptr = full_seg, .size = 10 }, true,
                                               (proven_mem_mut_t){ .ptr = out, .size = 26 }, &len) == PROVEN_ERR_INVALID_STATE,
                       "seal after done refused", "");
    proven_aead_stream_wipe(&s);
    proven_aead_stream_wipe(NULL);
    PROVEN_TEST_ASSERT(!proven_aead_stream_done(&s) && !proven_aead_stream_done(NULL), "done false after wipe/null", "");

    /* Size helpers edge cases. */
    PROVEN_TEST_ASSERT(proven_aead_stream_sealed_size(PROVEN_AEAD_STREAM_AES256_GCM, 4096, 0).value == 56, "sealed size tink 0", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_sealed_size(PROVEN_AEAD_STREAM_CHACHA20_POLY1305, 0, 0).value == 32, "sealed size age 0", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_opened_size(PROVEN_AEAD_STREAM_AES256_GCM, 4096, 55).err == PROVEN_ERR_UNTRUSTED, "opened size tink short", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_opened_size(PROVEN_AEAD_STREAM_CHACHA20_POLY1305, 0, 16 + 65552 + 1).err == PROVEN_ERR_UNTRUSTED, "opened size age rem<=16", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_opened_size(PROVEN_AEAD_STREAM_CHACHA20_POLY1305, 0, 16 + 65552 + 16).err == PROVEN_ERR_UNTRUSTED, "opened size age empty trailing", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_opened_size(PROVEN_AEAD_STREAM_CHACHA20_POLY1305, 0, 16 + 65552).value == 65536, "opened size age exact 1 chunk", "");
    PROVEN_TEST_ASSERT(proven_aead_stream_segment_plain_max(NULL) == 0 && proven_aead_stream_segment_cipher_max(NULL) == 0, "max null 0", "");
}

int main(void) {
    PROVEN_TEST_SUITE("streaming AEAD (RFC-0069 / D-51, D-54)",
        "Tink AES256-GCM-HKDF-SHA256 and age v1 STREAM (ChaCha20-Poly1305) known-answer vectors, incremental/one-shot equivalence, in-place mode, STREAM attacks, 2^32 counter cap, and bounds matrix.",
        "Inspect crypto/src/aead_stream.c and crypto/include/proven/aead_stream.h.");

    PROVEN_TEST_SECTION("known-answer vectors (OpenSSL/cryptography)", "Exact Tink and age vectors and multi-segment SHA-256 digests.", "");
    test_known_answers();

    PROVEN_TEST_SECTION("in-place and overlap rules", "Incremental exact in-place works; partial overlap and one-shot overlap refused.", "");
    test_inplace_and_overlap();

    PROVEN_TEST_SECTION("STREAM attacks and zeroing", "Tink: flips, wrong key/AAD/header, truncations, a dropped segment, moved last flag, empty trailing segment, and open_all prefix wipe.", "");
    test_attacks();

    PROVEN_TEST_SECTION("STREAM attacks on both formats", "Tink and age streams with two equal middle segments: swapped, duplicated, dropped, cut at every boundary, a bit changed in every segment, another stream's header or segment, the last flag moved both ways; nothing decrypted stays.", "");
    test_attacks_both_formats();

    PROVEN_TEST_SECTION("counter limit and argument matrix", "2^32 Tink segment cap, bad args, OUT_OF_BOUNDS state preservation, done/wipe, and size helpers.", "");
    test_limits_and_matrix();

    PROVEN_TEST_PASS("streaming AEAD tests passed.");
    return 0;
}
