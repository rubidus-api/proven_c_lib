/* SPDX-License-Identifier: MIT */
#include "proven/blake2.h"

/* BLAKE2b (RFC 7693). The parameter block is the one of a sequential hash: digest length,
 * key length, fanout 1, depth 1, every other field zero. Argon2 (argon2.c) is built on it. */

static const proven_u64 b2b_iv[8] = {
    0x6A09E667F3BCC908ull, 0xBB67AE8584CAA73Bull, 0x3C6EF372FE94F82Bull, 0xA54FF53A5F1D36F1ull,
    0x510E527FADE682D1ull, 0x9B05688C2B3E6C1Full, 0x1F83D9ABFB41BD6Bull, 0x5BE0CD19137E2179ull,
};

/* Rounds 10 and 11 repeat rounds 0 and 1. */
static const proven_byte_t b2b_sigma[12][16] = {
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15 },
    { 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3 },
    { 11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4 },
    {  7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8 },
    {  9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13 },
    {  2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9 },
    { 12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11 },
    { 13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10 },
    {  6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5 },
    { 10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0 },
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15 },
    { 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3 },
};

static proven_u64 b2b_load64(const proven_byte_t *p) {
    proven_u64 x = 0;
    for (int i = 7; i >= 0; --i) x = (x << 8) | p[i];
    return x;
}

static proven_u64 b2b_rotr(proven_u64 x, int n) { return (x >> n) | (x << (64 - n)); }

#define B2B_G(a, b, c, d, x, y)                         \
    do {                                                \
        v[a] = v[a] + v[b] + (x); v[d] = b2b_rotr(v[d] ^ v[a], 32); \
        v[c] = v[c] + v[d];       v[b] = b2b_rotr(v[b] ^ v[c], 24); \
        v[a] = v[a] + v[b] + (y); v[d] = b2b_rotr(v[d] ^ v[a], 16); \
        v[c] = v[c] + v[d];       v[b] = b2b_rotr(v[b] ^ v[c], 63); \
    } while (0)

/* The sigma indices are public constants: the message words are read in a fixed order. */
static void b2b_compress(proven_blake2b_t *st, const proven_byte_t block[128], bool last) {
    proven_u64 m[16], v[16];
    for (int i = 0; i < 16; ++i) m[i] = b2b_load64(block + 8 * i);
    for (int i = 0; i < 8; ++i) { v[i] = st->h[i]; v[8 + i] = b2b_iv[i]; }
    v[12] ^= st->t[0];
    v[13] ^= st->t[1];
    if (last) v[14] = ~v[14];
    for (int r = 0; r < 12; ++r) {
        const proven_byte_t *s = b2b_sigma[r];
        B2B_G(0, 4,  8, 12, m[s[0]],  m[s[1]]);
        B2B_G(1, 5,  9, 13, m[s[2]],  m[s[3]]);
        B2B_G(2, 6, 10, 14, m[s[4]],  m[s[5]]);
        B2B_G(3, 7, 11, 15, m[s[6]],  m[s[7]]);
        B2B_G(0, 5, 10, 15, m[s[8]],  m[s[9]]);
        B2B_G(1, 6, 11, 12, m[s[10]], m[s[11]]);
        B2B_G(2, 7,  8, 13, m[s[12]], m[s[13]]);
        B2B_G(3, 4,  9, 14, m[s[14]], m[s[15]]);
    }
    for (int i = 0; i < 8; ++i) st->h[i] ^= v[i] ^ v[8 + i];
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)m, .size = sizeof m });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)v, .size = sizeof v });
}

static void b2b_count(proven_blake2b_t *st, proven_u64 n) {
    st->t[0] += n;
    st->t[1] += st->t[0] < n;        /* the carry into the high word */
}

proven_err_t proven_blake2b_init(proven_blake2b_t *st, proven_size_t out_len, proven_mem_view_t key) {
    if (st) st->ready = false;
    if (!st || out_len == 0 || out_len > PROVEN_BLAKE2B_SIZE || key.size > PROVEN_BLAKE2B_KEY_MAX || (key.size > 0 && !key.ptr))
        return PROVEN_ERR_INVALID_ARG;
    for (int i = 0; i < 8; ++i) st->h[i] = b2b_iv[i];
    st->h[0] ^= 0x01010000ull ^ ((proven_u64)key.size << 8) ^ (proven_u64)out_len;
    st->t[0] = st->t[1] = 0;
    st->out_len = out_len;
    for (proven_size_t i = 0; i < sizeof st->buf; ++i) st->buf[i] = 0;
    st->buf_len = 0;
    if (key.size > 0) {
        /* The key, zero-padded to a block, is the first block of the message. */
        for (proven_size_t i = 0; i < key.size; ++i) st->buf[i] = key.ptr[i];
        st->buf_len = sizeof st->buf;
    }
    st->ready = true;
    return PROVEN_OK;
}

void proven_blake2b_update(proven_blake2b_t *st, proven_mem_view_t data) {
    if (!st || !st->ready || data.size == 0 || !data.ptr) return;
    const proven_byte_t *p = data.ptr;
    proven_size_t n = data.size;
    /* A full buffer is compressed only once more input arrives: the last block of the message
     * is compressed by final, with the last-block flag. */
    while (n > 0) {
        if (st->buf_len == sizeof st->buf) {
            b2b_count(st, 128);
            b2b_compress(st, st->buf, false);
            st->buf_len = 0;
        }
        proven_size_t take = sizeof st->buf - st->buf_len;
        if (take > n) take = n;
        for (proven_size_t i = 0; i < take; ++i) st->buf[st->buf_len + i] = p[i];
        st->buf_len += take;
        p += take;
        n -= take;
    }
}

void proven_blake2b_final(proven_blake2b_t *st, proven_byte_t out[PROVEN_BLAKE2B_SIZE]) {
    if (!st || !st->ready || !out) return;
    b2b_count(st, (proven_u64)st->buf_len);
    for (proven_size_t i = st->buf_len; i < sizeof st->buf; ++i) st->buf[i] = 0;
    b2b_compress(st, st->buf, true);
    for (proven_size_t i = 0; i < st->out_len; ++i) out[i] = (proven_byte_t)(st->h[i / 8] >> (8 * (i % 8)));
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)st, .size = sizeof *st });
}

proven_err_t proven_blake2b(proven_mem_view_t key, proven_mem_view_t data, proven_mem_mut_t out) {
    if (!out.ptr || (data.size > 0 && !data.ptr)) return PROVEN_ERR_INVALID_ARG;
    proven_blake2b_t st;
    proven_err_t e = proven_blake2b_init(&st, out.size, key);
    if (e != PROVEN_OK) return e;
    proven_blake2b_update(&st, data);
    proven_byte_t full[PROVEN_BLAKE2B_SIZE];
    proven_blake2b_final(&st, full);
    for (proven_size_t i = 0; i < out.size; ++i) out.ptr[i] = full[i];
    proven_mem_wipe((proven_mem_mut_t){ .ptr = full, .size = sizeof full });
    return PROVEN_OK;
}
