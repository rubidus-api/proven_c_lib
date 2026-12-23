/* SPDX-License-Identifier: MIT */
#include "proven/mlkem.h"
#include "proven/sha3.h"
#include "proven_internal_crypto.h"

/* ML-KEM (FIPS 203); algorithm numbers below are that document's.
 *
 * Polynomials have 256 coefficients modulo q = 3329, kept as unsigned 16-bit values in 0 .. q-1
 * unless a comment says otherwise. All arithmetic is unsigned and at most 32 bits wide, but for
 * compression's one product. There is no division and no remainder by q anywhere: the divide
 * instruction's time depends on its operands (KyberSlash), so ops/checks/ct refuses one in the
 * object code too.
 *
 * SECRET: the seed, sigma, s, e, y, e1, e2, the message m, K, r, and what is computed from them
 * up to the encoded keys and ciphertext. PUBLIC: rho and the matrix made from it, the
 * encapsulation key and the ciphertext. */

#define N 256
#define Q 3329u
#define K_MAX 4
#define SYM 32                                          /* every hash output and seed here */
#define POLY12 384                                      /* a polynomial at 12 bits a coefficient */
#define CT_MAX 1568

typedef struct { proven_u16 c[N]; } poly_t;

typedef struct {
    unsigned k, eta1, du, dv;                           /* eta2 is 2 in all three */
    proven_size_t ek, dk, ct;
} params_t;

static const params_t *params(proven_mlkem_set_t set) {
    static const params_t P[3] = {
        { 2, 3, 10, 4, PROVEN_MLKEM_512_EK_SIZE, PROVEN_MLKEM_512_DK_SIZE, PROVEN_MLKEM_512_CT_SIZE },
        { 3, 2, 10, 4, PROVEN_MLKEM_768_EK_SIZE, PROVEN_MLKEM_768_DK_SIZE, PROVEN_MLKEM_768_CT_SIZE },
        { 4, 2, 11, 5, PROVEN_MLKEM_1024_EK_SIZE, PROVEN_MLKEM_1024_DK_SIZE, PROVEN_MLKEM_1024_CT_SIZE },
    };
    return set >= PROVEN_MLKEM_512 && set <= PROVEN_MLKEM_1024 ? &P[set - PROVEN_MLKEM_512] : NULL;
}

static void wipe(void *p, proven_size_t n) { proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)p, .size = n }); }

/* ---- Arithmetic modulo q ---- */

/* x < 2q to x mod q. */
static inline proven_u16 reduce_once(proven_u32 x) {
    const proven_u32 t = x - Q;
    return (proven_u16)(t + (Q & (0u - (t >> 31))));
}

/* Montgomery: x / 2^16 mod q, below x / 2^16 + q. The sum fits for x up to 2^32 - 2^28. */
static inline proven_u32 mont(proven_u32 x) {
    return (x + ((x * 3327u) & 0xffffu) * Q) >> 16;     /* 3327 is -1/q mod 2^16 */
}

#define TO_PLAIN 2285u                                  /* 2^16 mod q: mont(x * TO_PLAIN) is x */
#define TO_MONT  1353u                                  /* 2^32 mod q: mont(x * TO_MONT) is x * 2^16 */
#define INV128   512u                                   /* 2^16 / 128 mod q */

/* 17^BitRev7(i) * 2^16 mod q. */
static const proven_u16 zetas[128] = {
    2285, 2571, 2970, 1812, 1493, 1422,  287,  202, 3158,  622, 1577,  182,  962, 2127, 1855, 1468,
     573, 2004,  264,  383, 2500, 1458, 1727, 3199, 2648, 1017,  732,  608, 1787,  411, 3124, 1758,
    1223,  652, 2777, 1015, 2036, 1491, 3047, 1785,  516, 3321, 3009, 2663, 1711, 2167,  126, 1469,
    2476, 3239, 3058,  830,  107, 1908, 3082, 2378, 2931,  961, 1821, 2604,  448, 2264,  677, 2054,
    2226,  430,  555,  843, 2078,  871, 1550,  105,  422,  587,  177, 3094, 3038, 2869, 1574, 1653,
    3083,  778, 1159, 3182, 2552, 1483, 2727, 1119, 1739,  644, 2457,  349,  418,  329, 3173, 3254,
     817, 1097,  603,  610, 1322, 2044, 1864,  384, 2114, 3193, 1218, 1994, 2455,  220, 2142, 1670,
    2144, 1799, 2051,  794, 1819, 2475, 2459,  478, 3221, 3021,  996,  991,  958, 1869, 1522, 1628,
};

/* Algorithm 9. A layer adds less than 2q to the bound of its input (q at the start), so seven
 * leave every coefficient below 15q < 2^16, and mont's results stay below 2q: 15q * q / 2^16 + q.
 * The blocks are counted because a loop to N in steps of 2 * len has clang divide for the count;
 * that and the shifts here divide nothing secret, but leave ops/checks/ct/nodiv.sh nothing to excuse. */
static void ntt(poly_t *p) {
    for (unsigned blocks = 1, len = N / 2; len >= 2; blocks <<= 1, len >>= 1) {
        for (unsigned i = 0, start = 0; i < blocks; ++i, start += 2 * len) {
            const proven_u32 zeta = zetas[blocks + i];
            for (unsigned j = start; j < start + len; ++j) {
                const proven_u32 t = mont(zeta * p->c[j + len]), a = p->c[j];
                p->c[j] = (proven_u16)(a + t);
                p->c[j + len] = (proven_u16)(a + 2 * Q - t);
            }
        }
    }
    for (unsigned j = 0; j < N; ++j) p->c[j] = reduce_once(mont(p->c[j] * TO_PLAIN));
}

/* Algorithm 10. */
static void ntt_inverse(poly_t *p) {
    for (unsigned blocks = N / 4, len = 2; blocks >= 1; blocks >>= 1, len <<= 1) {
        for (unsigned i = 0, start = 0; i < blocks; ++i, start += 2 * len) {
            const proven_u32 zeta = zetas[2 * blocks - 1 - i];
            for (unsigned j = start; j < start + len; ++j) {
                const proven_u32 a = p->c[j], b = p->c[j + len];
                p->c[j] = reduce_once(a + b);
                p->c[j + len] = reduce_once(mont(zeta * (b + Q - a)));
            }
        }
    }
    for (unsigned j = 0; j < N; ++j) p->c[j] = reduce_once(mont(p->c[j] * INV128));
}

/* One factor of a product in the NTT domain, made ready: times 2^16, and its odd coefficients
 * also times the gamma of their pair (Algorithm 12), so that products only have to be summed. */
typedef struct { poly_t m; proven_u16 g[N / 2]; } factor_t;

static void factor(factor_t *f, const poly_t *p) {
    for (unsigned j = 0; j < N; ++j) f->m.c[j] = reduce_once(mont(p->c[j] * TO_MONT));
    for (unsigned i = 0; i < N / 4; ++i) {
        const proven_u32 gamma = zetas[64 + i];
        f->g[2 * i] = reduce_once(mont(gamma * f->m.c[4 * i + 1]));
        f->g[2 * i + 1] = reduce_once(mont((Q - gamma) * f->m.c[4 * i + 3]));
    }
}

/* sum += a * f, not reduced: up to four of these are 8 products below q^2, under 2^27. */
static void multiply_add(proven_u32 sum[N], const poly_t *a, const factor_t *f) {
    for (unsigned i = 0; i < N / 2; ++i) {
        const proven_u32 a0 = a->c[2 * i], a1 = a->c[2 * i + 1];
        sum[2 * i] += a0 * f->m.c[2 * i] + a1 * f->g[i];
        sum[2 * i + 1] += a0 * f->m.c[2 * i + 1] + a1 * f->m.c[2 * i];
    }
}

static void sum_reduce(poly_t *out, proven_u32 sum[N]) {
    for (unsigned j = 0; j < N; ++j) { out->c[j] = reduce_once(mont(sum[j])); sum[j] = 0; }
}

static void add(poly_t *a, const poly_t *b) {
    for (unsigned j = 0; j < N; ++j) a->c[j] = reduce_once((proven_u32)a->c[j] + b->c[j]);
}

/* ---- Bytes and coefficients ---- */

/* Algorithm 5 for d = 12. */
static void encode12(proven_byte_t out[POLY12], const poly_t *p) {
    for (unsigned i = 0; i < N / 2; ++i) {
        const proven_u32 a = p->c[2 * i], b = p->c[2 * i + 1];
        out[3 * i] = (proven_byte_t)a;
        out[3 * i + 1] = (proven_byte_t)(a >> 8 | b << 4);
        out[3 * i + 2] = (proven_byte_t)(b >> 4);
    }
}

/* Algorithm 6 for d = 12: 12-bit values, taken modulo q. */
static void decode12(poly_t *p, const proven_byte_t in[POLY12]) {
    for (unsigned i = 0; i < N / 2; ++i) {
        const proven_u32 b0 = in[3 * i], b1 = in[3 * i + 1], b2 = in[3 * i + 2];
        p->c[2 * i] = reduce_once(b0 | (b1 & 15) << 8);
        p->c[2 * i + 1] = reduce_once(b1 >> 4 | b2 << 4);
    }
}

/* Compress_d, d at most 11: round(2^d x / q) mod 2^d. The quotient is by multiplication:
 * 20642679 is 2^36 / q rounded up, and for numerators below 2^23 the excess is below 2^-13,
 * less than the 1/q by which a fraction of q stays under the next whole number. */
static inline proven_u32 compress(proven_u32 x, unsigned d) {
    const proven_u64 n = (x << d) + (Q - 1) / 2;
    return (proven_u32)(n * 20642679u >> 36) & ((1u << d) - 1);
}

/* ByteEncode_d(Compress_d(p)); 32 * d bytes. */
static void compress_poly(proven_byte_t *out, const poly_t *p, unsigned d) {
    proven_u32 hold = 0;
    unsigned bits = 0;
    for (unsigned j = 0; j < N; ++j) {
        hold |= compress(p->c[j], d) << bits;
        for (bits += d; bits >= 8; bits -= 8) { *out++ = (proven_byte_t)hold; hold >>= 8; }
    }
}

/* Decompress_d(ByteDecode_d(in)). */
static void decompress_poly(poly_t *p, const proven_byte_t *in, unsigned d) {
    proven_u32 hold = 0;
    unsigned bits = 0;
    for (unsigned j = 0; j < N; ++j) {
        for (; bits < d; bits += 8) hold |= (proven_u32)*in++ << bits;
        p->c[j] = (proven_u16)(((hold & ((1u << d) - 1)) * Q + (1u << (d - 1))) >> d);
        hold >>= d;
        bits -= d;
    }
}

/* Decompress_1 of the message, added to p: a bit is worth (q + 1) / 2. The mask is opaque: clang
 * has turned this selection into a branch on the bit in other implementations. */
static void add_message(poly_t *p, const proven_byte_t m[SYM]) {
    for (unsigned j = 0; j < N; ++j) {
        const proven_u32 bit = (proven_u32)(m[j >> 3] >> (j & 7)) & 1u;
        p->c[j] = reduce_once(p->c[j] + (PROVEN_CT_OPAQUE(0u - bit) & ((Q + 1) / 2)));
    }
}

static void message_of(proven_byte_t m[SYM], const poly_t *p) {
    for (unsigned i = 0; i < SYM; ++i) {
        proven_u32 b = 0;
        for (unsigned j = 0; j < 8; ++j) b |= compress(p->c[8 * i + j], 1) << j;
        m[i] = (proven_byte_t)b;
    }
}

/* ---- Sampling ---- */

/* Every call below has arguments the SHAKE functions accept. */
static void must(proven_err_t e) { (void)e; }

/* Algorithm 7: the matrix entry from rho and two indices, PUBLIC, by rejection. */
static void sample_uniform(poly_t *a, const proven_byte_t rho[SYM], unsigned first, unsigned second) {
    const proven_byte_t index[2] = { (proven_byte_t)first, (proven_byte_t)second };
    proven_byte_t block[168];                           /* SHAKE128's rate, a multiple of 3 */
    proven_shake_t xof;
    proven_shake128_init(&xof);
    must(proven_shake_update(&xof, (proven_mem_view_t){ .ptr = rho, .size = SYM }));
    must(proven_shake_update(&xof, (proven_mem_view_t){ .ptr = index, .size = 2 }));
    for (unsigned n = 0; n < N; ) {
        must(proven_shake_squeeze(&xof, (proven_mem_mut_t){ .ptr = block, .size = sizeof block }));
        for (unsigned i = 0; i < sizeof block && n < N; i += 3) {
            const proven_u32 d1 = block[i] | (proven_u32)(block[i + 1] & 15) << 8;
            const proven_u32 d2 = (proven_u32)block[i + 1] >> 4 | (proven_u32)block[i + 2] << 4;
            if (d1 < Q) a->c[n++] = (proven_u16)d1;
            if (d2 < Q && n < N) a->c[n++] = (proven_u16)d2;
        }
    }
}

/* Algorithm 8 over PRF_eta(s, nonce): each coefficient a sum of eta bits less another. */
static void sample_noise(poly_t *p, const proven_byte_t s[SYM], unsigned nonce, unsigned eta) {
    proven_byte_t in[SYM + 1], buf[64 * 3];
    for (unsigned i = 0; i < SYM; ++i) in[i] = s[i];
    in[SYM] = (proven_byte_t)nonce;
    must(proven_shake256((proven_mem_view_t){ .ptr = in, .size = sizeof in }, (proven_mem_mut_t){ .ptr = buf, .size = 64 * eta }));
    if (eta == 2) {
        for (unsigned i = 0; i < N / 2; ++i) {
            const proven_u32 t = buf[i], d = (t & 0x55) + (t >> 1 & 0x55);
            p->c[2 * i] = reduce_once((d & 3) + Q - (d >> 2 & 3));
            p->c[2 * i + 1] = reduce_once((d >> 4 & 3) + Q - (d >> 6 & 3));
        }
    } else {
        for (unsigned i = 0; i < N / 4; ++i) {
            const proven_u32 t = buf[3 * i] | (proven_u32)buf[3 * i + 1] << 8 | (proven_u32)buf[3 * i + 2] << 16;
            const proven_u32 d = (t & 0x249249) + (t >> 1 & 0x249249) + (t >> 2 & 0x249249);
            for (unsigned j = 0; j < 4; ++j) p->c[4 * i + j] = reduce_once((d >> (6 * j) & 7) + Q - (d >> (6 * j + 3) & 7));
        }
    }
    wipe(in, sizeof in);
    wipe(buf, sizeof buf);
}

/* ---- K-PKE (section 5) ---- */

/* Algorithm 13: ek, and the secret vector at the head of dk. */
static void pke_keygen(const params_t *P, const proven_byte_t d[SYM], proven_byte_t *ek, proven_byte_t *dk) {
    struct {
        factor_t s[K_MAX];
        poly_t t;
        proven_u32 sum[N];
        proven_byte_t in[SYM + 1], seeds[2 * SYM];
    } w;
    poly_t a;
    const proven_byte_t *const rho = w.seeds, *const sigma = w.seeds + SYM;
    for (unsigned i = 0; i < SYM; ++i) w.in[i] = d[i];
    w.in[SYM] = (proven_byte_t)P->k;
    proven_sha3_512((proven_mem_view_t){ .ptr = w.in, .size = sizeof w.in }, w.seeds);
    PROVEN_CT_PUBLIC(rho, SYM);                         /* it is the end of the encapsulation key */
    for (unsigned j = 0; j < P->k; ++j) {
        sample_noise(&w.t, sigma, j, P->eta1);
        ntt(&w.t);
        encode12(dk + POLY12 * j, &w.t);
        factor(&w.s[j], &w.t);
    }
    for (unsigned j = 0; j < N; ++j) w.sum[j] = 0;
    for (unsigned i = 0; i < P->k; ++i) {
        for (unsigned j = 0; j < P->k; ++j) {
            sample_uniform(&a, rho, j, i);
            multiply_add(w.sum, &a, &w.s[j]);
        }
        sum_reduce(&a, w.sum);
        sample_noise(&w.t, sigma, P->k + i, P->eta1);
        ntt(&w.t);
        add(&a, &w.t);
        encode12(ek + POLY12 * i, &a);
    }
    for (unsigned i = 0; i < SYM; ++i) ek[POLY12 * P->k + i] = rho[i];
    wipe(&w, sizeof w);
    wipe(&a, sizeof a);
}

/* Algorithm 14. */
static void pke_encrypt(const params_t *P, const proven_byte_t *ek, const proven_byte_t m[SYM], const proven_byte_t r[SYM], proven_byte_t *ct) {
    struct {
        factor_t y[K_MAX];
        poly_t t, e;
        proven_u32 sum[N];
    } w;
    proven_byte_t rho[SYM];
    for (unsigned i = 0; i < SYM; ++i) rho[i] = ek[POLY12 * P->k + i];
    PROVEN_CT_PUBLIC(rho, SYM);                         /* from the encapsulation key, which may lie inside a secret dk */
    for (unsigned j = 0; j < P->k; ++j) {
        sample_noise(&w.t, r, j, P->eta1);
        ntt(&w.t);
        factor(&w.y[j], &w.t);
    }
    for (unsigned j = 0; j < N; ++j) w.sum[j] = 0;
    for (unsigned i = 0; i < P->k; ++i) {               /* u: the transposed matrix */
        for (unsigned j = 0; j < P->k; ++j) {
            sample_uniform(&w.t, rho, i, j);
            multiply_add(w.sum, &w.t, &w.y[j]);
        }
        sum_reduce(&w.t, w.sum);
        ntt_inverse(&w.t);
        sample_noise(&w.e, r, P->k + i, 2);
        add(&w.t, &w.e);
        compress_poly(ct + 32 * P->du * i, &w.t, P->du);
    }
    for (unsigned j = 0; j < P->k; ++j) {               /* v */
        decode12(&w.t, ek + POLY12 * j);
        multiply_add(w.sum, &w.t, &w.y[j]);
    }
    sum_reduce(&w.t, w.sum);
    ntt_inverse(&w.t);
    sample_noise(&w.e, r, 2 * P->k, 2);
    add(&w.t, &w.e);
    add_message(&w.t, m);
    compress_poly(ct + 32 * P->du * P->k, &w.t, P->dv);
    wipe(&w, sizeof w);
}

/* Algorithm 15. */
static void pke_decrypt(const params_t *P, const proven_byte_t *dk, const proven_byte_t *ct, proven_byte_t m[SYM]) {
    struct {
        factor_t f;
        poly_t t, v;
        proven_u32 sum[N];
    } w;
    for (unsigned j = 0; j < N; ++j) w.sum[j] = 0;
    for (unsigned j = 0; j < P->k; ++j) {
        decompress_poly(&w.t, ct + 32 * P->du * j, P->du);
        ntt(&w.t);
        factor(&w.f, &w.t);
        decode12(&w.t, dk + POLY12 * j);
        multiply_add(w.sum, &w.t, &w.f);
    }
    sum_reduce(&w.t, w.sum);
    ntt_inverse(&w.t);
    decompress_poly(&w.v, ct + 32 * P->du * P->k, P->dv);
    for (unsigned j = 0; j < N; ++j) w.v.c[j] = reduce_once(w.v.c[j] + Q - w.t.c[j]);
    message_of(m, &w.v);
    wipe(&w, sizeof w);
}

/* ---- ML-KEM (sections 6 and 7) ---- */

static bool overlap(const proven_byte_t *a, proven_size_t an, const proven_byte_t *b, proven_size_t bn) {
    const uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return x < y ? y - x < an : x - y < bn;
}

/* (K, r) = G(m || H(ek)). */
static void hash_g(proven_byte_t kr[2 * SYM], const proven_byte_t m[SYM], const proven_byte_t h[SYM]) {
    proven_byte_t in[2 * SYM];
    for (unsigned i = 0; i < SYM; ++i) { in[i] = m[i]; in[SYM + i] = h[i]; }
    proven_sha3_512((proven_mem_view_t){ .ptr = in, .size = sizeof in }, kr);
    wipe(in, sizeof in);
}

static proven_err_t keygen_check(const params_t *P, proven_mem_mut_t ek, proven_mem_mut_t dk) {
    if (!P || !ek.ptr || !dk.ptr) return PROVEN_ERR_INVALID_ARG;
    if (ek.size < P->ek || dk.size < P->dk) return PROVEN_ERR_OUT_OF_BOUNDS;
    return overlap(ek.ptr, P->ek, dk.ptr, P->dk) ? PROVEN_ERR_INVALID_ARG : PROVEN_OK;
}

proven_err_t proven_mlkem_keygen_from_seed(proven_mlkem_set_t set, const proven_byte_t seed[PROVEN_MLKEM_SEED_SIZE],
                                           proven_mem_mut_t ek, proven_mem_mut_t dk) {
    const params_t *P = params(set);
    const proven_err_t e = keygen_check(P, ek, dk);
    if (e != PROVEN_OK || !seed) return e != PROVEN_OK ? e : PROVEN_ERR_INVALID_ARG;
    proven_byte_t s[PROVEN_MLKEM_SEED_SIZE];            /* a copy: the seed may lie in an output */
    for (unsigned i = 0; i < sizeof s; ++i) s[i] = seed[i];
    pke_keygen(P, s, ek.ptr, dk.ptr);
    proven_byte_t *at = dk.ptr + POLY12 * P->k;
    for (proven_size_t i = 0; i < P->ek; ++i) at[i] = ek.ptr[i];
    at += P->ek;
    proven_sha3_256((proven_mem_view_t){ .ptr = ek.ptr, .size = P->ek }, at);
    for (unsigned i = 0; i < SYM; ++i) at[SYM + i] = s[SYM + i];
    wipe(s, sizeof s);
    return PROVEN_OK;
}

proven_err_t proven_mlkem_keygen(proven_mlkem_set_t set, proven_rng_t rng, proven_mem_mut_t ek, proven_mem_mut_t dk) {
    const proven_err_t e = keygen_check(params(set), ek, dk);
    if (e != PROVEN_OK || !proven_rng_is_valid(rng)) return e != PROVEN_OK ? e : PROVEN_ERR_INVALID_ARG;
    proven_byte_t seed[PROVEN_MLKEM_SEED_SIZE];
    proven_rng_fill(rng, seed, sizeof seed);
    const proven_err_t made = proven_mlkem_keygen_from_seed(set, seed, ek, dk);
    wipe(seed, sizeof seed);
    return made;
}

/* Section 7.2: the length, and every 12-bit value below q. PUBLIC. */
static bool ek_valid(const params_t *P, proven_mem_view_t ek) {
    if (ek.size != P->ek) return false;
    proven_u32 over = 0;
    for (unsigned i = 0; i < N / 2 * P->k; ++i) {
        const proven_byte_t *const p = ek.ptr + 3 * i;
        const proven_u32 a = p[0] | (proven_u32)(p[1] & 15) << 8, b = (proven_u32)p[1] >> 4 | (proven_u32)p[2] << 4;
        over |= (Q - 1 - a) | (Q - 1 - b);              /* the top bit is set when one is q or more */
    }
    return over >> 31 == 0;
}

static proven_err_t encaps_check(const params_t *P, proven_mem_view_t ek, proven_mem_mut_t ct, proven_byte_t *secret) {
    if (secret) for (unsigned i = 0; i < SYM; ++i) secret[i] = 0;
    if (!P || !secret || !ek.ptr || !ct.ptr) return PROVEN_ERR_INVALID_ARG;
    if (ct.size < P->ct) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (overlap(ek.ptr, ek.size, ct.ptr, P->ct)) return PROVEN_ERR_INVALID_ARG;
    return ek_valid(P, ek) ? PROVEN_OK : PROVEN_ERR_INVALID_FORMAT;
}

proven_err_t proven_mlkem_encaps_derand_(proven_mlkem_set_t set, const proven_byte_t m[32], proven_mem_view_t ek,
                                         proven_mem_mut_t ct, proven_byte_t secret[32]) {
    const params_t *P = params(set);
    const proven_err_t e = encaps_check(P, ek, ct, secret);
    if (e != PROVEN_OK || !m) return e != PROVEN_OK ? e : PROVEN_ERR_INVALID_ARG;
    proven_byte_t h[SYM], kr[2 * SYM];
    proven_sha3_256(ek, h);
    hash_g(kr, m, h);
    pke_encrypt(P, ek.ptr, m, kr + SYM, ct.ptr);
    for (unsigned i = 0; i < SYM; ++i) secret[i] = kr[i];
    wipe(kr, sizeof kr);
    return PROVEN_OK;
}

proven_err_t proven_mlkem_encaps(proven_mlkem_set_t set, proven_rng_t rng, proven_mem_view_t ek, proven_mem_mut_t ct,
                                 proven_byte_t secret[PROVEN_MLKEM_SECRET_SIZE]) {
    const proven_err_t e = encaps_check(params(set), ek, ct, secret);
    if (e != PROVEN_OK || !proven_rng_is_valid(rng)) return e != PROVEN_OK ? e : PROVEN_ERR_INVALID_ARG;
    proven_byte_t m[SYM];
    proven_rng_fill(rng, m, sizeof m);
    const proven_err_t made = proven_mlkem_encaps_derand_(set, m, ek, ct, secret);
    wipe(m, sizeof m);
    return made;
}

proven_err_t proven_mlkem_decaps(proven_mlkem_set_t set, proven_mem_view_t dk, proven_mem_view_t ct,
                                 proven_byte_t secret[PROVEN_MLKEM_SECRET_SIZE]) {
    const params_t *P = params(set);
    if (!P || !secret || !dk.ptr || !ct.ptr) {
        if (secret) for (unsigned i = 0; i < SYM; ++i) secret[i] = 0;
        return PROVEN_ERR_INVALID_ARG;
    }
    struct {
        proven_byte_t m[SYM], h[SYM], kr[2 * SYM], reject[SYM], again[CT_MAX];
        proven_shake_t j;
    } w;
    bool good = dk.size == P->dk && ct.size == P->ct;
    const proven_byte_t *const ek = dk.ptr + POLY12 * P->k;
    if (good) {
        /* Section 7.3: the hash dk carries is that of the ek it carries. Whether it is, is public. */
        proven_sha3_256((proven_mem_view_t){ .ptr = ek, .size = P->ek }, w.h);
        good = proven_mem_equal_ct((proven_mem_view_t){ .ptr = w.h, .size = SYM }, (proven_mem_view_t){ .ptr = ek + P->ek, .size = SYM });
        PROVEN_CT_PUBLIC(&good, sizeof good);
    }
    if (!good) {
        for (unsigned i = 0; i < SYM; ++i) secret[i] = 0;
        return PROVEN_ERR_INVALID_FORMAT;
    }
    /* Algorithm 18. */
    const proven_byte_t *const z = ek + P->ek + SYM;
    pke_decrypt(P, dk.ptr, ct.ptr, w.m);
    hash_g(w.kr, w.m, w.h);
    proven_shake256_init(&w.j);
    must(proven_shake_update(&w.j, (proven_mem_view_t){ .ptr = z, .size = SYM }));
    must(proven_shake_update(&w.j, ct));
    must(proven_shake_squeeze(&w.j, (proven_mem_mut_t){ .ptr = w.reject, .size = SYM }));
    pke_encrypt(P, ek, w.m, w.kr + SYM, w.again);
    /* Whether the two ciphertexts are the same stays SECRET: a mask, never a branch. */
    proven_u32 diff = 0;
    for (proven_size_t i = 0; i < P->ct; ++i) diff |= (proven_u32)(w.again[i] ^ ct.ptr[i]);
    const proven_u32 keep = PROVEN_CT_OPAQUE(0u - ((diff - 1) >> 31));        /* all ones when equal */
    for (unsigned i = 0; i < SYM; ++i) secret[i] = (proven_byte_t)((w.kr[i] & keep) | (w.reject[i] & ~keep));
    wipe(&w, sizeof w);
    return PROVEN_OK;
}
