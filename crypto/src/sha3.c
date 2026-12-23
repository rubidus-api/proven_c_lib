/* SPDX-License-Identifier: MIT */
#include "proven/sha3.h"

/* SHA-3 and SHAKE (FIPS 202) over Keccak-f[1600]. Lane (x, y) of the standard is a[x + 5 * y],
 * and a lane's bytes are little-endian. Any input may be SECRET: the only branches and indices
 * are on lengths and positions. */

static const proven_u64 keccak_rc[24] = {
    0x0000000000000001ull, 0x0000000000008082ull, 0x800000000000808aull, 0x8000000080008000ull,
    0x000000000000808bull, 0x0000000080000001ull, 0x8000000080008081ull, 0x8000000000008009ull,
    0x000000000000008aull, 0x0000000000000088ull, 0x0000000080008009ull, 0x000000008000000aull,
    0x000000008000808bull, 0x800000000000008bull, 0x8000000000008089ull, 0x8000000000008003ull,
    0x8000000000008002ull, 0x8000000000000080ull, 0x000000000000800aull, 0x800000008000000aull,
    0x8000000080008081ull, 0x8000000000008080ull, 0x0000000080000001ull, 0x8000000080008008ull,
};

enum { SHAKE_ABSORBING = 1, SHAKE_SQUEEZING = 2 };
enum { DOMAIN_SHA3 = 0x06, DOMAIN_SHAKE = 0x1f };       /* FIPS 202 sections 6.1 and 6.2, with the padding's first bit */

static inline proven_u64 rotl(proven_u64 x, int n) { return (x << n) | (x >> (64 - n)); }

/* One output row: chi over five lanes that theta, rho and pi have already moved into place. */
#define KECCAK_ROW(y, l0, l1, l2, l3, l4)                          \
    do {                                                           \
        const proven_u64 b0 = (l0), b1 = (l1), b2 = (l2), b3 = (l3), b4 = (l4); \
        o[(y) + 0] = b0 ^ (~b1 & b2);                              \
        o[(y) + 1] = b1 ^ (~b2 & b3);                              \
        o[(y) + 2] = b2 ^ (~b3 & b4);                              \
        o[(y) + 3] = b3 ^ (~b4 & b0);                              \
        o[(y) + 4] = b4 ^ (~b0 & b1);                              \
    } while (0)

/* A round of all five steps, from `i` to `o`, which must not overlap. */
static inline void keccak_round(const proven_u64 *restrict i, proven_u64 *restrict o, proven_u64 rc) {
    const proven_u64 c0 = i[0] ^ i[5] ^ i[10] ^ i[15] ^ i[20];
    const proven_u64 c1 = i[1] ^ i[6] ^ i[11] ^ i[16] ^ i[21];
    const proven_u64 c2 = i[2] ^ i[7] ^ i[12] ^ i[17] ^ i[22];
    const proven_u64 c3 = i[3] ^ i[8] ^ i[13] ^ i[18] ^ i[23];
    const proven_u64 c4 = i[4] ^ i[9] ^ i[14] ^ i[19] ^ i[24];
    const proven_u64 d0 = c4 ^ rotl(c1, 1), d1 = c0 ^ rotl(c2, 1), d2 = c1 ^ rotl(c3, 1);
    const proven_u64 d3 = c2 ^ rotl(c4, 1), d4 = c3 ^ rotl(c0, 1);
    KECCAK_ROW(0,  i[0] ^ d0,            rotl(i[6] ^ d1, 44),  rotl(i[12] ^ d2, 43), rotl(i[18] ^ d3, 21), rotl(i[24] ^ d4, 14));
    KECCAK_ROW(5,  rotl(i[3] ^ d3, 28),  rotl(i[9] ^ d4, 20),  rotl(i[10] ^ d0, 3),  rotl(i[16] ^ d1, 45), rotl(i[22] ^ d2, 61));
    KECCAK_ROW(10, rotl(i[1] ^ d1, 1),   rotl(i[7] ^ d2, 6),   rotl(i[13] ^ d3, 25), rotl(i[19] ^ d4, 8),  rotl(i[20] ^ d0, 18));
    KECCAK_ROW(15, rotl(i[4] ^ d4, 27),  rotl(i[5] ^ d0, 36),  rotl(i[11] ^ d1, 10), rotl(i[17] ^ d2, 15), rotl(i[23] ^ d3, 56));
    KECCAK_ROW(20, rotl(i[2] ^ d2, 62),  rotl(i[8] ^ d3, 55),  rotl(i[14] ^ d4, 39), rotl(i[15] ^ d0, 41), rotl(i[21] ^ d1, 2));
    o[0] ^= rc;
}

static void keccak_f(proven_u64 a[25]) {
    proven_u64 b[25];
    for (int r = 0; r < 24; r += 2) {
        keccak_round(a, b, keccak_rc[r]);
        keccak_round(b, a, keccak_rc[r + 1]);
    }
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)b, .size = sizeof b });
}

static inline proven_u64 load64(const proven_byte_t *p) {
    return (proven_u64)p[0] | (proven_u64)p[1] << 8 | (proven_u64)p[2] << 16 | (proven_u64)p[3] << 24 |
           (proven_u64)p[4] << 32 | (proven_u64)p[5] << 40 | (proven_u64)p[6] << 48 | (proven_u64)p[7] << 56;
}

/* `pos` stays below `rate`: a full block is permuted at once. */
static void sponge_absorb(proven_u64 a[25], proven_size_t rate, proven_size_t *pos, const proven_byte_t *p, proven_size_t n) {
    proven_size_t at = *pos;
    while (n > 0) {
        if (at % 8 == 0 && n >= 8) {
            a[at / 8] ^= load64(p);
            at += 8; p += 8; n -= 8;
        } else {
            a[at / 8] ^= (proven_u64)*p << (8 * (at % 8));
            ++at; ++p; --n;
        }
        if (at == rate) { keccak_f(a); at = 0; }
    }
    *pos = at;
}

static void sponge_pad(proven_u64 a[25], proven_size_t rate, proven_size_t pos, proven_byte_t domain) {
    a[pos / 8] ^= (proven_u64)domain << (8 * (pos % 8));
    a[rate / 8 - 1] ^= 0x8000000000000000ull;
    keccak_f(a);
}

/* `pos` may equal `rate` here: the next block is made only when a byte of it is asked for. */
static void sponge_squeeze(proven_u64 a[25], proven_size_t rate, proven_size_t *pos, proven_byte_t *out, proven_size_t n) {
    proven_size_t at = *pos;
    for (proven_size_t i = 0; i < n; ++i) {
        if (at == rate) { keccak_f(a); at = 0; }
        out[i] = (proven_byte_t)(a[at / 8] >> (8 * (at % 8)));
        ++at;
    }
    *pos = at;
}

proven_err_t proven_sha3_init(proven_sha3_t *st, proven_size_t out_len) {
    if (!st) return PROVEN_ERR_INVALID_ARG;
    *st = (proven_sha3_t){ 0 };
    if (out_len != PROVEN_SHA3_224_SIZE && out_len != PROVEN_SHA3_256_SIZE && out_len != PROVEN_SHA3_384_SIZE &&
        out_len != PROVEN_SHA3_512_SIZE) return PROVEN_ERR_INVALID_ARG;
    st->rate = 200 - 2 * out_len;
    st->out_len = out_len;
    st->ready = true;
    return PROVEN_OK;
}

void proven_sha3_update(proven_sha3_t *st, proven_mem_view_t data) {
    if (!st || !st->ready || data.size == 0 || !data.ptr) return;
    sponge_absorb(st->a, st->rate, &st->pos, data.ptr, data.size);
}

void proven_sha3_final(proven_sha3_t *st, proven_byte_t *out) {
    if (!st || !st->ready || !out) return;
    sponge_pad(st->a, st->rate, st->pos, DOMAIN_SHA3);
    proven_size_t at = 0;
    sponge_squeeze(st->a, st->rate, &at, out, st->out_len);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)st, .size = sizeof *st });
}

static void sha3_once(proven_size_t out_len, proven_mem_view_t data, proven_byte_t *out) {
    proven_sha3_t st;
    if (proven_sha3_init(&st, out_len) != PROVEN_OK) return;    /* only the four lengths come here */
    proven_sha3_update(&st, data);
    proven_sha3_final(&st, out);
}

void proven_sha3_224(proven_mem_view_t data, proven_byte_t out[PROVEN_SHA3_224_SIZE]) { sha3_once(PROVEN_SHA3_224_SIZE, data, out); }
void proven_sha3_256(proven_mem_view_t data, proven_byte_t out[PROVEN_SHA3_256_SIZE]) { sha3_once(PROVEN_SHA3_256_SIZE, data, out); }
void proven_sha3_384(proven_mem_view_t data, proven_byte_t out[PROVEN_SHA3_384_SIZE]) { sha3_once(PROVEN_SHA3_384_SIZE, data, out); }
void proven_sha3_512(proven_mem_view_t data, proven_byte_t out[PROVEN_SHA3_512_SIZE]) { sha3_once(PROVEN_SHA3_512_SIZE, data, out); }

static void shake_init(proven_shake_t *st, proven_size_t rate) {
    if (!st) return;
    *st = (proven_shake_t){ .rate = rate, .phase = SHAKE_ABSORBING };
}

void proven_shake128_init(proven_shake_t *st) { shake_init(st, 168); }
void proven_shake256_init(proven_shake_t *st) { shake_init(st, 136); }

proven_err_t proven_shake_update(proven_shake_t *st, proven_mem_view_t data) {
    if (!st || (data.size > 0 && !data.ptr)) return PROVEN_ERR_INVALID_ARG;
    if (st->phase != SHAKE_ABSORBING) return PROVEN_ERR_INVALID_STATE;
    sponge_absorb(st->a, st->rate, &st->pos, data.ptr, data.size);
    return PROVEN_OK;
}

proven_err_t proven_shake_squeeze(proven_shake_t *st, proven_mem_mut_t out) {
    if (!st || (out.size > 0 && !out.ptr)) return PROVEN_ERR_INVALID_ARG;
    if (st->phase != SHAKE_ABSORBING && st->phase != SHAKE_SQUEEZING) return PROVEN_ERR_INVALID_STATE;
    if (st->phase == SHAKE_ABSORBING) {
        sponge_pad(st->a, st->rate, st->pos, DOMAIN_SHAKE);
        st->pos = 0;
        st->phase = SHAKE_SQUEEZING;
    }
    sponge_squeeze(st->a, st->rate, &st->pos, out.ptr, out.size);
    return PROVEN_OK;
}

static proven_err_t shake_once(proven_size_t rate, proven_mem_view_t data, proven_mem_mut_t out) {
    if ((data.size > 0 && !data.ptr) || (out.size > 0 && !out.ptr)) return PROVEN_ERR_INVALID_ARG;
    proven_shake_t st;
    shake_init(&st, rate);
    proven_err_t e = proven_shake_update(&st, data);
    if (e == PROVEN_OK) e = proven_shake_squeeze(&st, out);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&st, .size = sizeof st });
    return e;
}

proven_err_t proven_shake128(proven_mem_view_t data, proven_mem_mut_t out) { return shake_once(168, data, out); }
proven_err_t proven_shake256(proven_mem_view_t data, proven_mem_mut_t out) { return shake_once(136, data, out); }
