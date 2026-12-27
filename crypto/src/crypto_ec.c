/* SPDX-License-Identifier: MIT */
#include "proven_internal_crypto.h"
#include "crypto_ec_tables.h"
#include "../platform/proven_sys_field.h"
#include "../platform/proven_sys_mp.h"
#include "proven/hmac.h"

/* P-256 and P-384: ECDH, ECDSA signing and verification.
 *
 * Points are projective (X : Y : Z) with coordinates in Montgomery form, and are added and
 * doubled with the complete formulas of Renes, Costello and Batina (2016) for a curve whose
 * a is -3, as both of these are: algorithm 4 (addition), 5 (addition of a point given in
 * affine coordinates) and 6 (doubling). "Complete" is the property this unit is built on:
 * one formula is correct for every pair of points - equal, opposite, the point at infinity -
 * so there is no special case to branch into, and a scalar multiplication does the same
 * sequence of operations for every scalar.
 *
 * A multiple of the generator - a public key, the first half of a signature - is taken from
 * a table of fixed points (signed combs; crypto_ec_tables.h), which leaves few or none of the
 * doublings. A multiple of any other point walks a table made for that point, and it alone
 * doubles with the shorter Jacobian formula: its walk cannot reach the point at infinity
 * before the last addition (ec_mul says why).
 *
 * Signature verification is the exception to all of this, and only it: it has no secret, and
 * takes its two multiples in one variable-time pass with formulas that are not complete (the
 * section "Verification, in variable time" below). */

#define EC_LIMBS PROVEN_CRYPTO_MP_LIMBS(PROVEN_CRYPTO_EC_MAX_BYTES)   /* P-384 */

typedef struct {
    proven_size_t limbs;
    proven_size_t bytes;
    proven_crypto_mp_mod_t p;                     /* the field */
    proven_crypto_mp_mod_t n;                     /* the group order */
    const proven_crypto_limb_t *a, *b, *one, *gx, *gy;      /* Montgomery form; a = -3 is the curve check's alone */
    const proven_crypto_limb_t *gtab;                       /* the generator's table: x then y, Montgomery form */
    proven_size_t teeth, blocks, spacing;                   /* its shape (crypto_ec_tables.h) */
    bool p256;                                              /* the field code of P-256 alone may be used */
    bool p256_asm;                                          /* and is the processor's own (proven_sys_field.h) */
} proven_ec_curve_t;

typedef struct { proven_crypto_limb_t x[EC_LIMBS], y[EC_LIMBS], z[EC_LIMBS]; } proven_ec_point_t;

/* A Jacobian point (X : Y : Z), x = X / Z^2 and y = Y / Z^3: a type of its own, so that it
 * cannot be passed where the complete formulas expect theirs, x = X / Z and y = Y / Z. */
typedef struct { proven_crypto_limb_t x[EC_LIMBS], y[EC_LIMBS], z[EC_LIMBS]; } proven_ec_jac_t;

/* ---- The field of P-256 alone (RFC-0028 S-6, RFC-0014 C-7) ----
 *
 * p = 2^256 - 2^224 + 2^192 + 2^96 - 1 in four 64-bit limbs, Montgomery form with R = 2^256 -
 * the representation of the general code, so every value, table and result is the same and
 * either may be used on any value. What the prime's shape gives: -p^-1 mod 2^64 is 1, so the
 * multiple of p a reduction step adds is the lowest limb itself; that limb's product with p's
 * lowest limb (2^64 - 1) only carries the limb on, the next (2^32 - 1) is a shift, the third
 * is zero - one multiplication a step where the general code has four. Fixed sizes, no loops
 * the compiler must count: a product is sixteen multiplications and the reduction four, a
 * square ten and four. Branch-free throughout, as the general code. 64-bit limbs only.
 *
 * The carries are 128-bit sums, written out: branch-free at every optimisation level with every
 * compiler, and GCC 16 and Clang make good add-with-carry chains of them. (Tried and dropped,
 * RFC-0028 S-6: GCC's __builtin_addcll, which becomes conditional jumps on the values at -O0
 * and -Og - ct-poison found them; carries as comparisons, slower; helper functions for the
 * carries, and forcing the field functions inline, both slower with GCC 16.) The product, the
 * square and the reduction work on named words rather than arrays (v0.101.0): GCC 14 kept the
 * arrays in memory through their loops, 0.78-0.83 of the time with it, 0.87-0.93 with GCC 16,
 * the same with Clang. */

#if PROVEN_CRYPTO_MP_LIMB_BITS == 64 && defined(__SIZEOF_INT128__)
#define EC_P256_FIELD 1
#if PROVEN_SYS_FIELD
#define EC_P256_ASM 1
static_assert(EC_LIMBS * sizeof(proven_u64) == PROVEN_SYS_P256_STRIDE, "the assembly's points have the layout of proven_ec_point_t");
#endif
__extension__ typedef unsigned __int128 ec_u128;
#define P256_P3 0xffffffff00000001ull
static const proven_u64 P256_P[4] = { 0xffffffffffffffffull, 0x00000000ffffffffull, 0, P256_P3 };

#if defined(__clang__)
/* Every carry is the high half of a 128-bit sum - branch-free at every optimisation level. */
#define P256_MAC(t, x, y, c) do { const ec_u128 v_ = (ec_u128)(x) * (y) + (t) + (c); (t) = (proven_u64)v_; (c) = (proven_u64)(v_ >> 64); } while (0)
/* One step of the reduction: m = t0, the low word, cleared by adding m p, and what it carries
 * into the four words above it (m (2^64 - 1) only carries m on, m (2^32 - 1) plus that is m 2^32,
 * the third limb is zero, the fourth one multiplication). */
#define P256_RED(m, t1, t2, t3, t4, top) do {                                         \
        ec_u128 v_ = (ec_u128)(t1) + ((ec_u128)(m) << 32);                            \
        (t1) = (proven_u64)v_;                                                        \
        v_ = (ec_u128)(t2) + (proven_u64)(v_ >> 64);                                  \
        (t2) = (proven_u64)v_;                                                        \
        v_ = (ec_u128)(t3) + (ec_u128)(m) * P256_P3 + (proven_u64)(v_ >> 64);         \
        (t3) = (proven_u64)v_;                                                        \
        v_ = (ec_u128)(t4) + (proven_u64)(v_ >> 64) + (top);                          \
        (t4) = (proven_u64)v_;                                                        \
        (top) = (proven_u64)(v_ >> 64);                                               \
    } while (0)
#else
/* GCC: each 128-bit product split into its words and every carry a comparison of 64-bit words
 * (`lo < t` after `lo += t`), branch-free at every optimisation level too. With the high half of
 * a 128-bit sum as the carry, as above, GCC zeroed a register for each sum and spilled: the
 * reduction 191 instructions against Clang's 123. An ECDH 6 % (GCC 14) and 10-13 % (GCC 16)
 * fewer cycles this way; Clang 5 % more, so it keeps the form above (2026-11-10). */
#define P256_MAC(t, x, y, c) do {                                                     \
        const ec_u128 p_ = (ec_u128)(x) * (y);                                        \
        proven_u64 lo_ = (proven_u64)p_, hi_ = (proven_u64)(p_ >> 64);                \
        lo_ += (t); hi_ += lo_ < (t);                                                 \
        lo_ += (c); hi_ += lo_ < (c);                                                 \
        (t) = lo_; (c) = hi_;                                                         \
    } while (0)
/* One step of the reduction: m = t0, the low word, cleared by adding m p, and what it carries
 * into the four words above it (m (2^64 - 1) only carries m on, m (2^32 - 1) plus that is m 2^32,
 * the third limb is zero, the fourth one multiplication). */
#define P256_RED(m, t1, t2, t3, t4, top) do {                                         \
        const proven_u64 ml_ = (m) << 32, mh_ = (m) >> 32;                            \
        const ec_u128 p_ = (ec_u128)(m) * P256_P3;                                    \
        const proven_u64 pl_ = (proven_u64)p_, ph_ = (proven_u64)(p_ >> 64);          \
        proven_u64 c_, k_;                                                            \
        (t1) += ml_; c_ = (t1) < ml_;                                                 \
        (t2) += mh_; k_ = (t2) < mh_; (t2) += c_; k_ += (t2) < c_; c_ = k_;           \
        (t3) += pl_; k_ = (t3) < pl_; (t3) += c_; k_ += (t3) < c_; c_ = k_;           \
        (t4) += ph_; k_ = (t4) < ph_; (t4) += c_; k_ += (t4) < c_;                    \
        (t4) += (top); k_ += (t4) < (top); (top) = k_;                                \
    } while (0)
#endif

/* t0..t7, a value below p^2: t / 2^256 mod p into o, fully reduced. */
static inline void p256_reduce8(proven_u64 o[4], proven_u64 t0, proven_u64 t1, proven_u64 t2, proven_u64 t3,
                                proven_u64 t4, proven_u64 t5, proven_u64 t6, proven_u64 t7) {
    proven_u64 top = 0;
    P256_RED(t0, t1, t2, t3, t4, top);
    P256_RED(t1, t2, t3, t4, t5, top);
    P256_RED(t2, t3, t4, t5, t6, top);
    P256_RED(t3, t4, t5, t6, t7, top);
    /* t4..t7 and top: below 2p. One subtraction, chosen by mask. */
    ec_u128 v = (ec_u128)t4 - P256_P[0];
    const proven_u64 d0 = (proven_u64)v;
    v = (ec_u128)t5 - P256_P[1] - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 d1 = (proven_u64)v;
    v = (ec_u128)t6 - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 d2 = (proven_u64)v;
    v = (ec_u128)t7 - P256_P3 - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 d3 = (proven_u64)v, borrow = (proven_u64)(v >> 64) & 1u;
    const proven_u64 keep = PROVEN_CT_OPAQUE((proven_u64)0 - ((top | (borrow ^ 1u)) & 1u));       /* all ones: take d */
    o[0] = (d0 & keep) | (t4 & ~keep);
    o[1] = (d1 & keep) | (t5 & ~keep);
    o[2] = (d2 & keep) | (t6 & ~keep);
    o[3] = (d3 & keep) | (t7 & ~keep);
}

/* The product a b, and the square a^2, in eight words t0..t7 it declares: the field's and the
 * order's differ in the reduction alone. Macros and not functions, so that the words stay in
 * registers. */
#define P256_PRODUCT(a, b)                                                            \
    const proven_u64 a0 = (a)[0], a1 = (a)[1], a2 = (a)[2], a3 = (a)[3];              \
    proven_u64 t0 = 0, t1 = 0, t2 = 0, t3 = 0, t4, t5, t6, t7, c, bi;                 \
    bi = (b)[0]; c = 0;                                                               \
    P256_MAC(t0, a0, bi, c); P256_MAC(t1, a1, bi, c); P256_MAC(t2, a2, bi, c); P256_MAC(t3, a3, bi, c); t4 = c; \
    bi = (b)[1]; c = 0;                                                               \
    P256_MAC(t1, a0, bi, c); P256_MAC(t2, a1, bi, c); P256_MAC(t3, a2, bi, c); P256_MAC(t4, a3, bi, c); t5 = c; \
    bi = (b)[2]; c = 0;                                                               \
    P256_MAC(t2, a0, bi, c); P256_MAC(t3, a1, bi, c); P256_MAC(t4, a2, bi, c); P256_MAC(t5, a3, bi, c); t6 = c; \
    bi = (b)[3]; c = 0;                                                               \
    P256_MAC(t3, a0, bi, c); P256_MAC(t4, a1, bi, c); P256_MAC(t5, a2, bi, c); P256_MAC(t6, a3, bi, c); t7 = c

static void p256_mul(proven_u64 o[4], const proven_u64 a[4], const proven_u64 b[4]) {
    P256_PRODUCT(a, b);
    p256_reduce8(o, t0, t1, t2, t3, t4, t5, t6, t7);
}

#define P256_SQUARE(a) \
    const proven_u64 a0 = (a)[0], a1 = (a)[1], a2 = (a)[2], a3 = (a)[3]; \
    /* the six products of different limbs once, doubled, then the four squares */ \
    proven_u64 t1 = 0, t2 = 0, t3 = 0, t4, t5, t6, t7, c; \
    c = 0; P256_MAC(t1, a0, a1, c); P256_MAC(t2, a0, a2, c); P256_MAC(t3, a0, a3, c); t4 = c; \
    c = 0; P256_MAC(t3, a1, a2, c); P256_MAC(t4, a1, a3, c); t5 = c; \
    c = 0; P256_MAC(t5, a2, a3, c); t6 = c; \
    t7 = t6 >> 63; \
    t6 = (t6 << 1) | (t5 >> 63); t5 = (t5 << 1) | (t4 >> 63); t4 = (t4 << 1) | (t3 >> 63); \
    t3 = (t3 << 1) | (t2 >> 63); t2 = (t2 << 1) | (t1 >> 63); t1 <<= 1; \
    proven_u64 t0; \
    ec_u128 sq, v; \
    sq = (ec_u128)a0 * a0; t0 = (proven_u64)sq; \
    v = (ec_u128)t1 + (proven_u64)(sq >> 64); t1 = (proven_u64)v; \
    sq = (ec_u128)a1 * a1; \
    v = (ec_u128)t2 + (proven_u64)sq + (proven_u64)(v >> 64); t2 = (proven_u64)v; \
    v = (ec_u128)t3 + (proven_u64)(sq >> 64) + (proven_u64)(v >> 64); t3 = (proven_u64)v; \
    sq = (ec_u128)a2 * a2; \
    v = (ec_u128)t4 + (proven_u64)sq + (proven_u64)(v >> 64); t4 = (proven_u64)v; \
    v = (ec_u128)t5 + (proven_u64)(sq >> 64) + (proven_u64)(v >> 64); t5 = (proven_u64)v; \
    sq = (ec_u128)a3 * a3; \
    v = (ec_u128)t6 + (proven_u64)sq + (proven_u64)(v >> 64); t6 = (proven_u64)v; \
    v = (ec_u128)t7 + (proven_u64)(sq >> 64) + (proven_u64)(v >> 64); t7 = (proven_u64)v

static void p256_sqr(proven_u64 o[4], const proven_u64 a[4]) {
    P256_SQUARE(a);
    p256_reduce8(o, t0, t1, t2, t3, t4, t5, t6, t7);
}

/* The sum and the difference on named words, each carry the high half of a 128-bit sum, as in
 * p256_reduce8: GCC made 114-119 instructions of the loops over arrays these replace, with a
 * vector select, and kept the function out of line - a quarter to a third of an ECDH's
 * instructions (2026-11-10, hardware counters). (`__builtin_addcll` and `__builtin_subcll` were
 * shorter still, but GCC 14 compiles them to conditional jumps at -O0 and -Og.) */
static void p256_add(proven_u64 o[4], const proven_u64 a[4], const proven_u64 b[4]) {
    ec_u128 v = (ec_u128)a[0] + b[0];
    const proven_u64 r0 = (proven_u64)v;
    v = (ec_u128)a[1] + b[1] + (proven_u64)(v >> 64);
    const proven_u64 r1 = (proven_u64)v;
    v = (ec_u128)a[2] + b[2] + (proven_u64)(v >> 64);
    const proven_u64 r2 = (proven_u64)v;
    v = (ec_u128)a[3] + b[3] + (proven_u64)(v >> 64);
    const proven_u64 r3 = (proven_u64)v, carry = (proven_u64)(v >> 64);
    v = (ec_u128)r0 - P256_P[0];
    const proven_u64 d0 = (proven_u64)v;
    v = (ec_u128)r1 - P256_P[1] - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 d1 = (proven_u64)v;
    v = (ec_u128)r2 - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 d2 = (proven_u64)v;
    v = (ec_u128)r3 - P256_P3 - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 d3 = (proven_u64)v, borrow = (proven_u64)(v >> 64) & 1u;
    const proven_u64 keep = PROVEN_CT_OPAQUE((proven_u64)0 - ((carry | (borrow ^ 1u)) & 1u));    /* all ones: take d */
    o[0] = (d0 & keep) | (r0 & ~keep);
    o[1] = (d1 & keep) | (r1 & ~keep);
    o[2] = (d2 & keep) | (r2 & ~keep);
    o[3] = (d3 & keep) | (r3 & ~keep);
}

static void p256_sub(proven_u64 o[4], const proven_u64 a[4], const proven_u64 b[4]) {
    ec_u128 v = (ec_u128)a[0] - b[0];
    const proven_u64 r0 = (proven_u64)v;
    v = (ec_u128)a[1] - b[1] - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 r1 = (proven_u64)v;
    v = (ec_u128)a[2] - b[2] - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 r2 = (proven_u64)v;
    v = (ec_u128)a[3] - b[3] - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 r3 = (proven_u64)v, mask = PROVEN_CT_OPAQUE((proven_u64)0 - ((proven_u64)(v >> 64) & 1u));  /* add p back when it borrowed */
    v = (ec_u128)r0 + (P256_P[0] & mask);
    o[0] = (proven_u64)v;
    v = (ec_u128)r1 + (P256_P[1] & mask) + (proven_u64)(v >> 64);
    o[1] = (proven_u64)v;
    v = (ec_u128)r2 + (proven_u64)(v >> 64);
    o[2] = (proven_u64)v;
    o[3] = r3 + (P256_P3 & mask) + (proven_u64)(v >> 64);
}

static void p256_sqr_n(proven_u64 o[4], const proven_u64 a[4], int n) {
    p256_sqr(o, a);
    while (--n > 0) p256_sqr(o, o);
}

/* A square and a product by the assembly where `hw` says so. */
#if defined(EC_P256_ASM)
#define P256_SQN(o, a, n) do { if (hw) proven_sys_p256_sqr_n(o, a, n); else p256_sqr_n(o, a, n); } while (0)
#define P256_MU(o, a, b) do { if (hw) proven_sys_p256_mul(o, a, b); else p256_mul(o, a, b); } while (0)
#else
#define P256_SQN(o, a, n) p256_sqr_n(o, a, n)
#define P256_MU(o, a, b) p256_mul(o, a, b)
#endif
/* x^(p - 2) = 1 / x (0 for 0): 255 squarings and 12 multiplications over the fixed chain of
 * p - 2's bits (its 32-bit words from the top: FFFFFFFF 00000001 0 0 0 FFFFFFFF FFFFFFFF
 * FFFFFFFD). The exponent is public; the chain is the same for every x. */
static void p256_inv(proven_u64 o[4], const proven_u64 x[4], bool hw) {
    (void)hw;                                              /* used only where there is assembly */
    proven_u64 x2[4], x3[4], x6[4], x12[4], x15[4], x30[4], x32[4], t[4];
    P256_SQN(t, x, 1); P256_MU(x2, t, x);                  /* 2^2 - 1 */
    P256_SQN(t, x2, 1); P256_MU(x3, t, x);                 /* 2^3 - 1 */
    P256_SQN(t, x3, 3); P256_MU(x6, t, x3);                /* 2^6 - 1 */
    P256_SQN(t, x6, 6); P256_MU(x12, t, x6);               /* 2^12 - 1 */
    P256_SQN(t, x12, 3); P256_MU(x15, t, x3);              /* 2^15 - 1 */
    P256_SQN(t, x15, 15); P256_MU(x30, t, x15);            /* 2^30 - 1 */
    P256_SQN(t, x30, 2); P256_MU(x32, t, x2);              /* 2^32 - 1: FFFFFFFF */
    P256_SQN(t, x32, 32); P256_MU(t, t, x);                /* 00000001 */
    P256_SQN(t, t, 96 + 32); P256_MU(t, t, x32);           /* 0 0 0, FFFFFFFF */
    P256_SQN(t, t, 32); P256_MU(t, t, x32);                /* FFFFFFFF */
    P256_SQN(t, t, 30); P256_MU(t, t, x30);                /* FFFFFFFD: 2^30 - 1, then */
    P256_SQN(t, t, 2); P256_MU(o, t, x);                   /* times 4, plus 1 */
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)x2, .size = sizeof x2 });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)x3, .size = sizeof x3 });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)x6, .size = sizeof x6 });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)x12, .size = sizeof x12 });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)x15, .size = sizeof x15 });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)x30, .size = sizeof x30 });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)x32, .size = sizeof x32 });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)t, .size = sizeof t });
}

/* ---- The order of P-256, for the inverse of a nonce and of s ----
 *
 * The same product and square, Montgomery form with R = 2^256 as the general code's. The
 * order has no shape to use, so a step of the reduction is four multiplications. */

/* t0..t7, a value below n 2^256: t / 2^256 mod n into o, fully reduced. */
static inline void p256n_reduce8(proven_u64 o[4], proven_u64 t0, proven_u64 t1, proven_u64 t2, proven_u64 t3,
                                 proven_u64 t4, proven_u64 t5, proven_u64 t6, proven_u64 t7) {
    proven_u64 top = 0, c, m;
    ec_u128 v;
#define P256N_RED(t0, t1, t2, t3, t4) do {                                            \
        m = (t0) * EC_P256_N_N0INV; c = 0;                                            \
        P256_MAC(t0, m, EC_P256_N[0], c); P256_MAC(t1, m, EC_P256_N[1], c);           \
        P256_MAC(t2, m, EC_P256_N[2], c); P256_MAC(t3, m, EC_P256_N[3], c);           \
        v = (ec_u128)(t4) + c + top; (t4) = (proven_u64)v; top = (proven_u64)(v >> 64); \
    } while (0)
    P256N_RED(t0, t1, t2, t3, t4);
    P256N_RED(t1, t2, t3, t4, t5);
    P256N_RED(t2, t3, t4, t5, t6);
    P256N_RED(t3, t4, t5, t6, t7);
#undef P256N_RED
    /* t4..t7 and top: below 2n. One subtraction, chosen by mask. */
    v = (ec_u128)t4 - EC_P256_N[0];
    const proven_u64 d0 = (proven_u64)v;
    v = (ec_u128)t5 - EC_P256_N[1] - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 d1 = (proven_u64)v;
    v = (ec_u128)t6 - EC_P256_N[2] - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 d2 = (proven_u64)v;
    v = (ec_u128)t7 - EC_P256_N[3] - ((proven_u64)(v >> 64) & 1u);
    const proven_u64 d3 = (proven_u64)v, borrow = (proven_u64)(v >> 64) & 1u;
    const proven_u64 keep = PROVEN_CT_OPAQUE((proven_u64)0 - ((top | (borrow ^ 1u)) & 1u));       /* all ones: take d */
    o[0] = (d0 & keep) | (t4 & ~keep);
    o[1] = (d1 & keep) | (t5 & ~keep);
    o[2] = (d2 & keep) | (t6 & ~keep);
    o[3] = (d3 & keep) | (t7 & ~keep);
}

static void p256n_mul(proven_u64 o[4], const proven_u64 a[4], const proven_u64 b[4]) {
    P256_PRODUCT(a, b);
    p256n_reduce8(o, t0, t1, t2, t3, t4, t5, t6, t7);
}

static void p256n_sqr_n(proven_u64 o[4], const proven_u64 x[4], int n) {
    proven_u64 r[4] = { x[0], x[1], x[2], x[3] };
    while (n-- > 0) {
        P256_SQUARE(r);
        p256n_reduce8(r, t0, t1, t2, t3, t4, t5, t6, t7);
    }
    for (int i = 0; i < 4; ++i) o[i] = r[i];
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)r, .size = sizeof r });
}

/* x^(n - 2) = 1 / x mod n (0 for 0), Montgomery form in and out. The exponent is public and so
 * is the chain: its upper half, FFFFFFFF 00000000 FFFFFFFF FFFFFFFF, from x^(2^32 - 1); its
 * lower half, BCE6FAAD A7179E84 F3B9CAC2 FC63254F, in steps of {squarings, odd digit}. */
static void p256n_inv(proven_u64 o[4], const proven_u64 x[4]) {
    static const proven_byte_t STEP[][2] = {
        { 4, 11 }, { 2, 3 }, { 5, 7 }, { 6, 13 }, { 4, 15 }, { 4, 5 }, { 5, 11 }, { 5, 13 }, { 5, 7 },
        { 7, 11 }, { 2, 3 }, { 6, 15 }, { 2, 1 }, { 8, 9 }, { 3, 7 }, { 5, 7 }, { 4, 7 }, { 5, 7 },
        { 5, 5 }, { 3, 3 }, { 8, 11 }, { 4, 15 }, { 5, 3 }, { 5, 3 }, { 6, 9 }, { 4, 5 }, { 6, 15 }
    };
    proven_u64 odd[8][4], t[4], x32[4];                    /* odd[i] = x^(2i + 1) */
    for (int i = 0; i < 4; ++i) odd[0][i] = x[i];
    p256n_sqr_n(t, x, 1);
    for (int i = 1; i < 8; ++i) p256n_mul(odd[i], odd[i - 1], t);
    p256n_sqr_n(t, odd[7], 4); p256n_mul(x32, t, odd[7]);            /* 2^8 - 1 */
    p256n_sqr_n(t, x32, 8); p256n_mul(x32, t, x32);                  /* 2^16 - 1 */
    p256n_sqr_n(t, x32, 16); p256n_mul(x32, t, x32);                 /* 2^32 - 1: FFFFFFFF */
    p256n_sqr_n(t, x32, 64); p256n_mul(t, t, x32);                   /* 00000000 FFFFFFFF */
    p256n_sqr_n(t, t, 32); p256n_mul(t, t, x32);                     /* FFFFFFFF */
    for (proven_size_t i = 0; i < sizeof STEP / sizeof STEP[0]; ++i) {
        p256n_sqr_n(t, t, STEP[i][0]);
        p256n_mul(t, t, odd[STEP[i][1] / 2]);
    }
    for (int i = 0; i < 4; ++i) o[i] = t[i];
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)odd, .size = sizeof odd });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)t, .size = sizeof t });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)x32, .size = sizeof x32 });
}
#else
#define EC_P256_FIELD 0
#endif

proven_size_t proven_crypto_ec_size(proven_crypto_ec_curve_t curve) {
    return curve == PROVEN_CRYPTO_EC_P256 ? 32 : curve == PROVEN_CRYPTO_EC_P384 ? 48 : 0;
}

/* The curve's field operations: P-256's own where the build has them, the general code
 * otherwise. `f` is the curve's field for the general code. A product of a value with itself
 * is taken as a square. */
static bool g_ec_general;                        /* tests: the general code for P-256 too */

void proven_crypto_ec_force_general_(bool on) { g_ec_general = on; }

#if defined(EC_P256_ASM)
static bool g_ec_no_asm;                         /* tests: the C code where the assembly would be used */
bool proven_crypto_ec_force_c_(bool on) { g_ec_no_asm = on; return proven_sys_mp_available(); }
#else
bool proven_crypto_ec_force_c_(bool on) { (void)on; return false; }
#endif

static inline void ec_fmul(const proven_ec_curve_t *c, const proven_crypto_mp_mod_t *f, proven_crypto_limb_t *o, const proven_crypto_limb_t *a, const proven_crypto_limb_t *b) {
#if EC_P256_FIELD
#if defined(EC_P256_ASM)
    if (c->p256_asm) { if (a == b) proven_sys_p256_sqr_n(o, a, 1); else proven_sys_p256_mul(o, a, b); return; }
#endif
    if (c->p256) { if (a == b) p256_sqr(o, a); else p256_mul(o, a, b); return; }
#endif
    (void)c;
    if (a == b) proven_crypto_mp_montsqr(f, o, a); else proven_crypto_mp_montmul(f, o, a, b);
}

static inline void ec_fadd(const proven_ec_curve_t *c, const proven_crypto_mp_mod_t *f, proven_crypto_limb_t *o, const proven_crypto_limb_t *a, const proven_crypto_limb_t *b) {
#if EC_P256_FIELD
    if (c->p256) { p256_add(o, a, b); return; }
#endif
    (void)c;
    proven_crypto_mp_add(f, o, a, b);
}

static inline void ec_fsub(const proven_ec_curve_t *c, const proven_crypto_mp_mod_t *f, proven_crypto_limb_t *o, const proven_crypto_limb_t *a, const proven_crypto_limb_t *b) {
#if EC_P256_FIELD
    if (c->p256) { p256_sub(o, a, b); return; }
#endif
    (void)c;
    proven_crypto_mp_sub(f, o, a, b);
}

/* 1 / a in the field (0 for 0), Montgomery form in and out. */
static inline void ec_finv(const proven_ec_curve_t *c, proven_crypto_limb_t *o, const proven_crypto_limb_t *a) {
#if EC_P256_FIELD
    if (c->p256) { p256_inv(o, a, c->p256_asm); return; }
#endif
    proven_crypto_mp_inv_prime(&c->p, o, a);
}

/* 1 / a modulo the order (0 for 0), Montgomery form in and out. */
static inline void ec_ninv(const proven_ec_curve_t *c, proven_crypto_limb_t *o, const proven_crypto_limb_t *a) {
#if EC_P256_FIELD
    if (c->p256) { p256n_inv(o, a); return; }
#endif
    proven_crypto_mp_inv_prime(&c->n, o, a);
}

static void ec_copy(proven_crypto_limb_t *out, const proven_crypto_limb_t *a, proven_size_t limbs) {
    for (proven_size_t i = 0; i < limbs; ++i) out[i] = a[i];
}

static void ec_modulus(proven_crypto_mp_mod_t *m, proven_size_t bytes, const proven_crypto_limb_t *n, const proven_crypto_limb_t *rr, proven_u64 n0inv) {
    m->limbs = PROVEN_CRYPTO_MP_LIMBS(bytes);
    m->bits = bytes * 8;
    m->n0inv = (proven_crypto_limb_t)n0inv;
    ec_copy(m->n, n, m->limbs);
    ec_copy(m->rr, rr, m->limbs);
}

/* Nothing here is computed: every constant is in crypto_ec_tables.h. */
static bool ec_curve_init(proven_ec_curve_t *c, proven_crypto_ec_curve_t id) {
#define EC_CURVE(name, size) do {                                                     \
        c->bytes = (size);                                                            \
        c->a = EC_##name##_A; c->b = EC_##name##_B; c->one = EC_##name##_ONE; c->gx = EC_##name##_GX; c->gy = EC_##name##_GY; \
        c->gtab = &EC_##name##_GTAB[0][0];                                            \
        c->teeth = EC_##name##_TEETH; c->blocks = EC_##name##_BLOCKS; c->spacing = EC_##name##_SPACING; \
        ec_modulus(&c->p, (size), EC_##name##_P, EC_##name##_P_RR, EC_##name##_P_N0INV); \
        ec_modulus(&c->n, (size), EC_##name##_N, EC_##name##_N_RR, EC_##name##_N_N0INV); \
    } while (0)
    if (id == PROVEN_CRYPTO_EC_P256) EC_CURVE(P256, 32);
    else if (id == PROVEN_CRYPTO_EC_P384) EC_CURVE(P384, 48);
    else return false;
#undef EC_CURVE
    c->limbs = PROVEN_CRYPTO_MP_LIMBS(c->bytes);
    c->p256 = EC_P256_FIELD && id == PROVEN_CRYPTO_EC_P256 && !g_ec_general;
#if defined(EC_P256_ASM)
    c->p256_asm = c->p256 && !g_ec_no_asm && proven_sys_mp_available();
#else
    c->p256_asm = false;
#endif
    return true;
}

static void ec_set_infinity(const proven_ec_curve_t *c, proven_ec_point_t *p) {
    for (proven_size_t i = 0; i < EC_LIMBS; ++i) { p->x[i] = 0; p->y[i] = 0; p->z[i] = 0; }
    ec_copy(p->y, c->one, c->limbs);
}

#define M(o, a, b) ec_fmul(c, f, o, a, b)
#define A(o, a, b) ec_fadd(c, f, o, a, b)
#define S(o, a, b) ec_fsub(c, f, o, a, b)

/* Algorithm 4 of Renes-Costello-Batina: complete addition for y^2 = x^3 - 3x + b. Twelve
 * multiplications and two by b. `out` may be either input. */
static void ec_add(const proven_ec_curve_t *c, proven_ec_point_t *out, const proven_ec_point_t *p, const proven_ec_point_t *q) {
#if defined(EC_P256_ASM)
    if (c->p256_asm) { proven_sys_p256_point_add(out->x, p->x, q->x, c->b); return; }
#endif
    const proven_crypto_mp_mod_t *f = &c->p;
    proven_crypto_limb_t t0[EC_LIMBS], t1[EC_LIMBS], t2[EC_LIMBS], t3[EC_LIMBS], t4[EC_LIMBS];
    proven_crypto_limb_t x3[EC_LIMBS], y3[EC_LIMBS], z3[EC_LIMBS];
    M(t0, p->x, q->x); M(t1, p->y, q->y); M(t2, p->z, q->z);
    A(t3, p->x, p->y); A(t4, q->x, q->y); M(t3, t3, t4);
    A(t4, t0, t1); S(t3, t3, t4); A(t4, p->y, p->z);
    A(x3, q->y, q->z); M(t4, t4, x3); A(x3, t1, t2);
    S(t4, t4, x3); A(x3, p->x, p->z); A(y3, q->x, q->z);
    M(x3, x3, y3); A(y3, t0, t2); S(y3, x3, y3);
    M(z3, c->b, t2); S(x3, y3, z3); A(z3, x3, x3);
    A(x3, x3, z3); S(z3, t1, x3); A(x3, t1, x3);
    M(y3, c->b, y3); A(t1, t2, t2); A(t2, t1, t2);
    S(y3, y3, t2); S(y3, y3, t0); A(t1, y3, y3);
    A(y3, t1, y3); A(t1, t0, t0); A(t0, t1, t0);
    S(t0, t0, t2); M(t1, t4, y3); M(t2, t0, y3);
    M(y3, x3, z3); A(y3, y3, t2); M(x3, t3, x3);
    S(x3, x3, t1); M(z3, t4, z3); M(t1, t3, t0);
    A(z3, z3, t1);
    ec_copy(out->x, x3, c->limbs); ec_copy(out->y, y3, c->limbs); ec_copy(out->z, z3, c->limbs);
}

/* Algorithm 5: the same sum when the second point is given by affine coordinates, x then y,
 * which cannot be the point at infinity. Eleven multiplications and two by b. */
static void ec_add_affine(const proven_ec_curve_t *c, proven_ec_point_t *out, const proven_ec_point_t *p, const proven_crypto_limb_t *xy) {
#if defined(EC_P256_ASM)
    if (c->p256_asm) { proven_sys_p256_point_add_affine(out->x, p->x, xy, c->b); return; }
#endif
    const proven_crypto_mp_mod_t *f = &c->p;
    const proven_crypto_limb_t *qx = xy, *qy = xy + c->limbs;
    proven_crypto_limb_t t0[EC_LIMBS], t1[EC_LIMBS], t2[EC_LIMBS], t3[EC_LIMBS], t4[EC_LIMBS];
    proven_crypto_limb_t x3[EC_LIMBS], y3[EC_LIMBS], z3[EC_LIMBS];
    M(t0, p->x, qx); M(t1, p->y, qy); A(t3, qx, qy);
    A(t4, p->x, p->y); M(t3, t3, t4); A(t4, t0, t1);
    S(t3, t3, t4); M(t4, qy, p->z); A(t4, t4, p->y);
    M(y3, qx, p->z); A(y3, y3, p->x); M(z3, c->b, p->z);
    S(x3, y3, z3); A(z3, x3, x3); A(x3, x3, z3);
    S(z3, t1, x3); A(x3, t1, x3); M(y3, c->b, y3);
    A(t1, p->z, p->z); A(t2, t1, p->z); S(y3, y3, t2);
    S(y3, y3, t0); A(t1, y3, y3); A(y3, t1, y3);
    A(t1, t0, t0); A(t0, t1, t0); S(t0, t0, t2);
    M(t1, t4, y3); M(t2, t0, y3); M(y3, x3, z3);
    A(y3, y3, t2); M(x3, t3, x3); S(x3, x3, t1);
    M(z3, t4, z3); M(t1, t3, t0); A(z3, z3, t1);
    ec_copy(out->x, x3, c->limbs); ec_copy(out->y, y3, c->limbs); ec_copy(out->z, z3, c->limbs);
}

/* Algorithm 6: complete doubling. Eight multiplications, three squarings and two by b. */
static void ec_double(const proven_ec_curve_t *c, proven_ec_point_t *out, const proven_ec_point_t *p) {
    const proven_crypto_mp_mod_t *f = &c->p;
    proven_crypto_limb_t t0[EC_LIMBS], t1[EC_LIMBS], t2[EC_LIMBS], t3[EC_LIMBS];
    proven_crypto_limb_t x3[EC_LIMBS], y3[EC_LIMBS], z3[EC_LIMBS];
    M(t0, p->x, p->x); M(t1, p->y, p->y); M(t2, p->z, p->z);
    M(t3, p->x, p->y); A(t3, t3, t3); M(z3, p->x, p->z);
    A(z3, z3, z3); M(y3, c->b, t2); S(y3, y3, z3);
    A(x3, y3, y3); A(y3, x3, y3); S(x3, t1, y3);
    A(y3, t1, y3); M(y3, x3, y3); M(x3, x3, t3);
    A(t3, t2, t2); A(t2, t2, t3); M(z3, c->b, z3);
    S(z3, z3, t2); S(z3, z3, t0); A(t3, z3, z3);
    A(z3, z3, t3); A(t3, t0, t0); A(t0, t3, t0);
    S(t0, t0, t2); M(t0, t0, z3); A(y3, y3, t0);
    M(t0, p->y, p->z); A(t0, t0, t0); M(z3, t0, z3);
    S(x3, x3, z3); M(z3, t0, t1); A(z3, z3, z3);
    A(z3, z3, z3);
    ec_copy(out->x, x3, c->limbs); ec_copy(out->y, y3, c->limbs); ec_copy(out->z, z3, c->limbs);
}
/* Doubling in Jacobian coordinates, dbl-2001-b of the Explicit-Formulas Database for a = -3:
 * three multiplications and five squarings, the same steps for every point. Right for the point
 * at infinity too (Z stays zero). `out` may be `p`. */
static void ec_jac_double(const proven_ec_curve_t *c, proven_ec_jac_t *out, const proven_ec_jac_t *p) {
#if defined(EC_P256_ASM)
    if (c->p256_asm) { if (out != p) *out = *p; proven_sys_p256_jacobian_double_n(out->x, 1); return; }
#endif
    const proven_crypto_mp_mod_t *f = &c->p;
    proven_crypto_limb_t delta[EC_LIMBS], gamma[EC_LIMBS], beta[EC_LIMBS], alpha[EC_LIMBS], t[EC_LIMBS];
    proven_crypto_limb_t x3[EC_LIMBS], y3[EC_LIMBS], z3[EC_LIMBS];
    M(delta, p->z, p->z); M(gamma, p->y, p->y); M(beta, p->x, gamma);
    S(t, p->x, delta); A(alpha, p->x, delta); M(alpha, alpha, t);
    A(t, alpha, alpha); A(alpha, t, alpha);                     /* 3 (X - delta)(X + delta) */
    A(beta, beta, beta); A(beta, beta, beta);                   /* 4 beta */
    M(x3, alpha, alpha); S(x3, x3, beta); S(x3, x3, beta);      /* alpha^2 - 8 beta */
    A(z3, p->y, p->z); M(z3, z3, z3); S(z3, z3, gamma); S(z3, z3, delta);
    S(t, beta, x3); M(y3, alpha, t);
    M(gamma, gamma, gamma); A(gamma, gamma, gamma); A(gamma, gamma, gamma); A(gamma, gamma, gamma);
    S(y3, y3, gamma);                                           /* alpha (4 beta - X3) - 8 gamma^2 */
    ec_copy(out->x, x3, c->limbs); ec_copy(out->y, y3, c->limbs); ec_copy(out->z, z3, c->limbs);
}

/* n doublings of a projective point, through Jacobian coordinates: x = X / Z = XZ / Z^2 and
 * y = Y / Z = YZ^2 / Z^3 on the way in, XZ / Z^3 and Y / Z^3 on the way out - six
 * multiplications, where each doubling saves a third of a complete one. The point must not be
 * the point at infinity, whose Jacobian form this does not make. */
static void ec_double_n(const proven_ec_curve_t *c, proven_ec_point_t *p, unsigned n) {
    const proven_crypto_mp_mod_t *f = &c->p;
    proven_ec_jac_t j;
    M(j.x, p->x, p->z); M(j.y, p->z, p->z); M(j.y, p->y, j.y); ec_copy(j.z, p->z, c->limbs);
#if defined(EC_P256_ASM)
    if (c->p256_asm) proven_sys_p256_jacobian_double_n(j.x, n);
    else
#endif
    while (n-- > 0) ec_jac_double(c, &j, &j);
    M(p->x, j.x, j.z); ec_copy(p->y, j.y, c->limbs); M(p->z, j.z, j.z); M(p->z, p->z, j.z);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&j, .size = sizeof j });
}
#undef M
#undef A
#undef S

/* All ones when a == b, zero otherwise. */
static inline proven_crypto_limb_t ec_mask_eq(proven_crypto_limb_t a, proven_crypto_limb_t b) {
    const proven_crypto_limb_t x = a ^ b;
    return (proven_crypto_limb_t)PROVEN_CT_OPAQUE((proven_crypto_limb_t)(((x | ((proven_crypto_limb_t)0 - x)) >> (PROVEN_CRYPTO_MP_LIMB_BITS - 1)) - 1u));
}

#if defined(__GNUC__)
/* Four words at a time: the compilers' own vectors, whatever the processor has for them. */
typedef proven_u32 ec_vec_t __attribute__((vector_size(16), may_alias, aligned(4)));

/* The entry `want` (SECRET) of P-256's affine points, 64 bytes each. The comparison, the mask
 * and the choice stay in vectors (GCC 14's own reading of the loop below took twice the time,
 * a third of a key pair). */
static void ec_pick64(proven_crypto_limb_t *out, const proven_crypto_limb_t *table, proven_size_t entries, proven_crypto_limb_t want) {
    const proven_u32 w = (proven_u32)want;
    const ec_vec_t wanted = { w, w, w, w }, *from = (const ec_vec_t *)table;
    ec_vec_t at = { 0 }, o0 = { 0 }, o1 = { 0 }, o2 = { 0 }, o3 = { 0 };
    for (proven_size_t e = 0; e < entries; ++e, from += 4, at += 1u) {
        const ec_vec_t mask = (ec_vec_t)(at == wanted);
        o0 |= from[0] & mask; o1 |= from[1] & mask; o2 |= from[2] & mask; o3 |= from[3] & mask;
    }
    ec_vec_t *to = (ec_vec_t *)out;
    to[0] = o0; to[1] = o1; to[2] = o2; to[3] = o3;
}
#endif

/* The table's entry `want` (SECRET), of `entries` entries of `width` limbs: every one is read
 * and one kept by mask. */
static void ec_pick(proven_crypto_limb_t *out, const proven_crypto_limb_t *table, proven_size_t entries, proven_size_t width, proven_crypto_limb_t want) {
#if defined(__GNUC__)
    if (width == 64 / PROVEN_CRYPTO_MP_LIMB_BYTES) { ec_pick64(out, table, entries, want); return; }
#endif
    for (proven_size_t i = 0; i < width; ++i) out[i] = 0;
    for (proven_size_t e = 0; e < entries; ++e) {
        const proven_crypto_limb_t mask = ec_mask_eq((proven_crypto_limb_t)e, want);
        for (proven_size_t i = 0; i < width; ++i) out[i] |= table[e * width + i] & mask;
    }
}

/* k (below n, plain limbs, SECRET) as signed bits, for the walks below.
 *
 * An odd k below 2^L is the sum of s_i 2^i, i < L, with every digit s_i +1 or -1: the bits t_i of
 * t = (k + 2^L - 1) / 2 = (k - 1) / 2 + 2^(L - 1) give s_i = 2 t_i - 1. An even k is replaced by
 * n - k, which is odd; the caller then negates its result. t, in limbs + 1 limbs; returns all
 * ones when k was even. L, public, is at least the order's bits. */
static proven_crypto_limb_t ec_signed_bits(const proven_ec_curve_t *c, proven_crypto_limb_t *t, const proven_crypto_limb_t *k, proven_size_t len) {
    const proven_size_t s = c->limbs;
    const unsigned w = PROVEN_CRYPTO_MP_LIMB_BITS;
    const proven_crypto_limb_t even = (proven_crypto_limb_t)PROVEN_CT_OPAQUE((proven_crypto_limb_t)((proven_crypto_limb_t)0 - ((k[0] & 1u) ^ 1u)));
    (void)proven_crypto_mp_sub_raw(t, c->n.n, k, s);
    proven_crypto_mp_select(t, t, k, even, s);
    for (proven_size_t i = 0; i < s; ++i) t[i] = (t[i] >> 1) | (i + 1 < s ? t[i + 1] << (w - 1) : 0u);
    t[s] = 0;
    t[(len - 1) / w] |= (proven_crypto_limb_t)1 << ((len - 1) % w);
    return even;
}

/* `teeth` of those signed bits, `spacing` apart from bit `at` on, read as one number: it is
 * plus or minus an odd multiple of the lowest, the sign being the top digit's. Returns the index
 * of its size among the table's 2^(teeth - 1), and in *plus all ones when it is positive: with
 * the top digit +1 the lower ones name the entry, with -1 their complement does. */
static inline proven_crypto_limb_t ec_signed_digit(const proven_crypto_limb_t *t, proven_size_t at, proven_size_t teeth, proven_size_t spacing, proven_crypto_limb_t *plus) {
    const unsigned w = PROVEN_CRYPTO_MP_LIMB_BITS;
    proven_crypto_limb_t low = 0;
    for (proven_size_t b = 0; b + 1 < teeth; ++b) {
        const proven_size_t pos = at + b * spacing;
        low |= ((t[pos / w] >> (pos % w)) & 1u) << b;
    }
    const proven_size_t pos = at + (teeth - 1) * spacing;
    *plus = (proven_crypto_limb_t)PROVEN_CT_OPAQUE((proven_crypto_limb_t)((proven_crypto_limb_t)0 - ((t[pos / w] >> (pos % w)) & 1u)));
    return low ^ (~*plus & (((proven_crypto_limb_t)1 << (teeth - 1)) - 1u));
}

/* y, or p - y (zero stays zero) where `plus` is zero. */
static inline void ec_negate_unless(const proven_ec_curve_t *c, proven_crypto_limb_t *y, proven_crypto_limb_t plus) {
    static const proven_crypto_limb_t zero[EC_LIMBS] = { 0 };
    proven_crypto_limb_t ny[EC_LIMBS];
    ec_fsub(c, &c->p, ny, zero, y);
    proven_crypto_mp_select(y, y, ny, plus, c->limbs);
}

#define EC_WINDOW 5                                         /* bits, signed: sixteen odd multiples */

/* k * p, k a reduced scalar in plain limbs (SECRET) and p not the point at infinity, by signed
 * windows of five bits: each is an odd number from -31 to 31, never zero, so every window adds
 * one of P, 3P, ..., 31P or its negative. Every entry is read on every lookup and one kept by
 * mask; the signs are masks too.
 *
 * Why the walk may double with a formula that does not make the point at infinity. After i
 * windows from the top it holds m_i P, with m_1 the top digit, positive because the top signed
 * bit is, and m_(i+1) = 32 m_i + d for a digit |d| <= 31. So every m_i is at least 1, and odd;
 * and since the walk ends at m = k (or n - k, or n for k = 0), at most n, and each step makes it
 * at least 32 m_i - 31 >= m_i, every m_i before the last is below n: 1 <= 2^j m_i < 32 n, not a
 * multiple of the prime n for any j. What is doubled is never the point at infinity. The
 * additions are complete ones, and must be: the last adds a point to itself for one odd scalar,
 * n - 2 (n mod 32) - n - 34 on P-256, n - 38 on P-384 - and so for 34 and 38 too, and a point
 * to its negative for k = 0. */
static void ec_mul(const proven_ec_curve_t *c, proven_ec_point_t *out, const proven_crypto_limb_t *k, const proven_ec_point_t *p) {
    proven_ec_point_t table[1 << (EC_WINDOW - 1)], acc, pick;
    proven_crypto_limb_t t[EC_LIMBS + 1], plus;
    const proven_size_t windows = (c->bytes * 8 + EC_WINDOW - 1) / EC_WINDOW, entries = sizeof table / sizeof table[0];
    table[0] = *p;
    ec_double(c, &acc, p);
    for (proven_size_t i = 1; i < entries; ++i) ec_add(c, &table[i], &table[i - 1], &acc);
    const proven_crypto_limb_t even = ec_signed_bits(c, t, k, windows * EC_WINDOW);
    for (proven_size_t i = windows; i-- > 0;) {
        const proven_crypto_limb_t want = ec_signed_digit(t, i * EC_WINDOW, EC_WINDOW, 1, &plus);
        for (proven_size_t j = 0; j < EC_LIMBS; ++j) { pick.x[j] = 0; pick.y[j] = 0; pick.z[j] = 0; }
        for (proven_size_t e = 0; e < entries; ++e) {
            const proven_crypto_limb_t mask = ec_mask_eq((proven_crypto_limb_t)e, want);
            for (proven_size_t j = 0; j < c->limbs; ++j) {
                pick.x[j] |= table[e].x[j] & mask;
                pick.y[j] |= table[e].y[j] & mask;
                pick.z[j] |= table[e].z[j] & mask;
            }
        }
        ec_negate_unless(c, pick.y, plus);
        if (i + 1 == windows) { acc = pick; continue; }
        ec_double_n(c, &acc, EC_WINDOW);
        ec_add(c, &acc, &acc, &pick);
    }
    ec_negate_unless(c, acc.y, ~even);
    *out = acc;
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)t, .size = sizeof t });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)table, .size = sizeof table });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&pick, .size = sizeof pick });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&acc, .size = sizeof acc });
}

/* k * G for a reduced scalar k in plain limbs (SECRET), by signed combs.
 *
 * Column j of block b's comb is the signed bits j, j + D, ..., j + (T - 1) D from bit D T b on
 * (T teeth, D apart): one entry of the block's table or its negative, never nothing. So the walk
 * is D - 1 doublings and D additions for each block; with D = 1, additions alone. Doubling and
 * addition are the complete ones: sums of columns have no order that keeps them from the
 * exceptions. */
static void ec_mul_base(const proven_ec_curve_t *c, proven_ec_point_t *out, const proven_crypto_limb_t *k) {
    proven_crypto_limb_t t[EC_LIMBS + 1], xy[2 * EC_LIMBS], plus;
    proven_ec_point_t acc;
    const proven_size_t s = c->limbs, entries = (proven_size_t)1 << (c->teeth - 1);
    const proven_crypto_limb_t even = ec_signed_bits(c, t, k, c->teeth * c->blocks * c->spacing);
    ec_set_infinity(c, &acc);
    for (proven_size_t j = c->spacing; j-- > 0;) {
        if (j + 1 < c->spacing) ec_double(c, &acc, &acc);
        for (proven_size_t b = 0; b < c->blocks; ++b) {
            const proven_crypto_limb_t want = ec_signed_digit(t, j + b * c->teeth * c->spacing, c->teeth, c->spacing, &plus);
            ec_pick(xy, c->gtab + b * entries * 2 * s, entries, 2 * s, want);
            ec_negate_unless(c, xy + s, plus);
            ec_add_affine(c, &acc, &acc, xy);
        }
    }
    ec_negate_unless(c, acc.y, ~even);
    *out = acc;
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)t, .size = sizeof t });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)xy, .size = sizeof xy });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&acc, .size = sizeof acc });
}

/* Affine coordinates in plain limbs. Returns all-ones when the point is at infinity (the
 * outputs are then zero). */
static proven_crypto_limb_t ec_affine(const proven_ec_curve_t *c, proven_crypto_limb_t *x, proven_crypto_limb_t *y, const proven_ec_point_t *p) {
    proven_crypto_limb_t zi[EC_LIMBS];
    ec_finv(c, zi, p->z);
    ec_fmul(c, &c->p, x, p->x, zi);
    ec_fmul(c, &c->p, y, p->y, zi);
    proven_crypto_mp_from_mont(&c->p, x, x);
    proven_crypto_mp_from_mont(&c->p, y, y);
    proven_crypto_limb_t inf = proven_crypto_mp_is_zero(p->z, c->limbs);
    PROVEN_CT_PUBLIC(&inf, sizeof inf);          /* a result at infinity is refused, which is seen */
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)zi, .size = sizeof zi });
    return inf;
}

/* An uncompressed point from the wire. Everything about it is public. */
static bool ec_decode(const proven_ec_curve_t *c, proven_ec_point_t *out, proven_mem_view_t pub) {
    if (!pub.ptr || pub.size != 1 + 2 * c->bytes || pub.ptr[0] != 0x04) return false;
    proven_crypto_limb_t x[EC_LIMBS], y[EC_LIMBS], lhs[EC_LIMBS], rhs[EC_LIMBS];
    if (!proven_crypto_mp_load_be(x, c->limbs, pub.ptr + 1, c->bytes)) return false;
    if (!proven_crypto_mp_load_be(y, c->limbs, pub.ptr + 1 + c->bytes, c->bytes)) return false;
    if (!proven_crypto_mp_lt(x, c->p.n, c->limbs) || !proven_crypto_mp_lt(y, c->p.n, c->limbs)) return false;
    proven_crypto_mp_to_mont(&c->p, x, x);
    proven_crypto_mp_to_mont(&c->p, y, y);
    /* y^2 == x^3 + ax + b */
    ec_fmul(c, &c->p, lhs, y, y);
    ec_fmul(c, &c->p, rhs, x, x);
    ec_fadd(c, &c->p, rhs, rhs, c->a);
    ec_fmul(c, &c->p, rhs, rhs, x);
    ec_fadd(c, &c->p, rhs, rhs, c->b);
    if (!proven_crypto_mp_eq(lhs, rhs, c->limbs)) return false;
    for (proven_size_t i = 0; i < EC_LIMBS; ++i) { out->x[i] = 0; out->y[i] = 0; out->z[i] = 0; }
    ec_copy(out->x, x, c->limbs); ec_copy(out->y, y, c->limbs); ec_copy(out->z, c->one, c->limbs);
    return true;
}

/* A private scalar from bytes: in [1, n-1], or refused. The comparison's result is public (a
 * key out of range is not a key), the value is not. */
static bool ec_load_scalar(const proven_ec_curve_t *c, proven_crypto_limb_t *k, const proven_byte_t *priv) {
    if (!proven_crypto_mp_load_be(k, c->limbs, priv, c->bytes)) return false;
    proven_crypto_limb_t ok = proven_crypto_mp_lt(k, c->n.n, c->limbs) & ~proven_crypto_mp_is_zero(k, c->limbs);
    PROVEN_CT_PUBLIC(&ok, sizeof ok);
    if (ok == 0) proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)k, .size = c->limbs * sizeof *k });
    return ok != 0;
}

static void ec_base(const proven_ec_curve_t *c, proven_ec_point_t *g) {
    for (proven_size_t i = 0; i < EC_LIMBS; ++i) { g->x[i] = 0; g->y[i] = 0; g->z[i] = 0; }
    ec_copy(g->x, c->gx, c->limbs); ec_copy(g->y, c->gy, c->limbs); ec_copy(g->z, c->one, c->limbs);
}

bool proven_crypto_ec_public(proven_crypto_ec_curve_t curve, const proven_byte_t *priv, proven_byte_t *pub_out) {
    proven_ec_curve_t c;
    proven_crypto_limb_t k[EC_LIMBS], x[EC_LIMBS], y[EC_LIMBS];
    proven_ec_point_t r;
    if (!ec_curve_init(&c, curve) || !ec_load_scalar(&c, k, priv)) return false;
    ec_mul_base(&c, &r, k);
    proven_crypto_limb_t inf = ec_affine(&c, x, y, &r);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)k, .size = sizeof k });
    if (inf) return false;
    pub_out[0] = 0x04;
    proven_crypto_mp_store_be(pub_out + 1, c.bytes, x, c.limbs);
    proven_crypto_mp_store_be(pub_out + 1 + c.bytes, c.bytes, y, c.limbs);
    PROVEN_CT_PUBLIC(pub_out, 1 + 2 * c.bytes);
    return true;
}

bool proven_crypto_ecdh(proven_crypto_ec_curve_t curve, const proven_byte_t *priv, proven_mem_view_t peer, proven_byte_t *shared_out) {
    proven_ec_curve_t c;
    proven_crypto_limb_t k[EC_LIMBS], x[EC_LIMBS], y[EC_LIMBS];
    proven_ec_point_t q, r;
    if (!ec_curve_init(&c, curve) || !ec_decode(&c, &q, peer) || !ec_load_scalar(&c, k, priv)) return false;
    ec_mul(&c, &r, k, &q);
    /* The curves have prime order, so a valid point times a scalar in [1, n-1] is never the
     * point at infinity; the check costs nothing and is kept. */
    proven_crypto_limb_t inf = ec_affine(&c, x, y, &r);
    proven_crypto_mp_store_be(shared_out, c.bytes, x, c.limbs);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)k, .size = sizeof k });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)x, .size = sizeof x });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)y, .size = sizeof y });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&r, .size = sizeof r });
    return inf == 0;
}

/* The digest as an integer mod n: its leftmost bytes, as many as the order has. */
static void ec_digest_scalar(const proven_ec_curve_t *c, proven_crypto_limb_t *z, proven_mem_view_t digest) {
    proven_size_t n = digest.size < c->bytes ? digest.size : c->bytes;
    proven_crypto_mp_reduce_be(&c->n, z, digest.ptr, n);
}

/* ---- Verification, in variable time ----
 *
 * A verification has no secret: the key, the digest and the signature are all public. The
 * functions named `_vartime` below branch and index on the values they are given, and are
 * correct only for that reason. They are for verification alone - `proven_crypto_ecdsa_verify`
 * and the suite's hooks are their only callers, and scripts/check-vartime.py fails the build
 * when anything else calls them.
 *
 * Points here are Jacobian, Z = 0 the point at infinity. The formulas are the usual incomplete ones (dbl-2001-b; add-2007-bl and
 * madd-2007-bl of the Explicit-Formulas Database), and the cases they get wrong - a point at
 * infinity, P + P, P + (-P) - are branched to. */

#define EC_WNAF_WIDTH 5                     /* digits odd in [-15, 15]: eight multiples of Q */
#define EC_WNAF_POINTS (1 << (EC_WNAF_WIDTH - 2))

#define M(o, a, b) ec_fmul(c, f, o, a, b)
#define A(o, a, b) ec_fadd(c, f, o, a, b)
#define S(o, a, b) ec_fsub(c, f, o, a, b)

static void ec_jac_set_infinity_vartime(const proven_ec_curve_t *c, proven_ec_jac_t *p) {
    for (proven_size_t i = 0; i < EC_LIMBS; ++i) { p->x[i] = 0; p->y[i] = 0; p->z[i] = 0; }
    ec_copy(p->x, c->one, c->limbs);
    ec_copy(p->y, c->one, c->limbs);
}

/* The sum's last step, from H = U2 - U1 and R = S2 - S1 (both nonzero H), U1 and S1, and the
 * new Z's factor. Shared by both additions. */
static void ec_jac_finish_vartime(const proven_ec_curve_t *c, proven_ec_jac_t *out, const proven_crypto_limb_t *h, const proven_crypto_limb_t *r_half,
                                  const proven_crypto_limb_t *u1, const proven_crypto_limb_t *s1, const proven_crypto_limb_t *z3) {
    const proven_crypto_mp_mod_t *f = &c->p;
    proven_crypto_limb_t i[EC_LIMBS], j[EC_LIMBS], r[EC_LIMBS], v[EC_LIMBS], x3[EC_LIMBS], y3[EC_LIMBS];
    A(i, h, h); M(i, i, i); M(j, h, i);                         /* I = (2H)^2, J = H I */
    A(r, r_half, r_half); M(v, u1, i);
    M(x3, r, r); S(x3, x3, j); S(x3, x3, v); S(x3, x3, v);       /* R^2 - J - 2V */
    S(v, v, x3); M(y3, r, v);
    M(j, s1, j); A(j, j, j); S(y3, y3, j);                       /* R (V - X3) - 2 S1 J */
    ec_copy(out->x, x3, c->limbs); ec_copy(out->y, y3, c->limbs); ec_copy(out->z, z3, c->limbs);
}

/* p + q. `out` may be either input. */
static void ec_jac_add_vartime(const proven_ec_curve_t *c, proven_ec_jac_t *out, const proven_ec_jac_t *p, const proven_ec_jac_t *q) {
    const proven_crypto_mp_mod_t *f = &c->p;
    if (proven_crypto_mp_is_zero(p->z, c->limbs)) { *out = *q; return; }
    if (proven_crypto_mp_is_zero(q->z, c->limbs)) { *out = *p; return; }
    proven_crypto_limb_t z1z1[EC_LIMBS], z2z2[EC_LIMBS], u1[EC_LIMBS], u2[EC_LIMBS], s1[EC_LIMBS], s2[EC_LIMBS], z3[EC_LIMBS];
    M(z1z1, p->z, p->z); M(z2z2, q->z, q->z);
    M(u1, p->x, z2z2); M(u2, q->x, z1z1);
    M(s1, p->y, q->z); M(s1, s1, z2z2); M(s2, q->y, p->z); M(s2, s2, z1z1);
    S(u2, u2, u1); S(s2, s2, s1);                               /* H, and R / 2 */
    if (proven_crypto_mp_is_zero(u2, c->limbs)) {
        if (proven_crypto_mp_is_zero(s2, c->limbs)) ec_jac_double(c, out, p);
        else ec_jac_set_infinity_vartime(c, out);
        return;
    }
    A(z3, p->z, q->z); M(z3, z3, z3); S(z3, z3, z1z1); S(z3, z3, z2z2); M(z3, z3, u2);
    ec_jac_finish_vartime(c, out, u2, s2, u1, s1, z3);
}

/* p + (qx, qy), the second point affine (and so not at infinity). `out` may be `p`. */
static void ec_jac_add_affine_vartime(const proven_ec_curve_t *c, proven_ec_jac_t *out, const proven_ec_jac_t *p, const proven_crypto_limb_t *qx, const proven_crypto_limb_t *qy) {
    const proven_crypto_mp_mod_t *f = &c->p;
    if (proven_crypto_mp_is_zero(p->z, c->limbs)) {
        ec_copy(out->x, qx, c->limbs); ec_copy(out->y, qy, c->limbs); ec_copy(out->z, c->one, c->limbs);
        return;
    }
    proven_crypto_limb_t z1z1[EC_LIMBS], u2[EC_LIMBS], s2[EC_LIMBS], z3[EC_LIMBS], x1[EC_LIMBS], y1[EC_LIMBS];
    M(z1z1, p->z, p->z); M(u2, qx, z1z1);
    M(s2, qy, p->z); M(s2, s2, z1z1);
    S(u2, u2, p->x); S(s2, s2, p->y);                           /* H, and R / 2 */
    if (proven_crypto_mp_is_zero(u2, c->limbs)) {
        if (proven_crypto_mp_is_zero(s2, c->limbs)) ec_jac_double(c, out, p);
        else ec_jac_set_infinity_vartime(c, out);
        return;
    }
    A(z3, p->z, u2); M(z3, z3, z3); S(z3, z3, z1z1);
    M(x1, u2, u2); S(z3, z3, x1);                               /* (Z1 + H)^2 - Z1Z1 - H^2 = 2 Z1 H */
    ec_copy(x1, p->x, c->limbs); ec_copy(y1, p->y, c->limbs);
    ec_jac_finish_vartime(c, out, u2, s2, x1, y1, z3);
}
#undef M
#undef A
#undef S

/* The width-5 NAF of k (plain limbs, below 2^bits): digit i odd in [-15, 15] or zero, any
 * two nonzero digits at least five apart. bits + 1 digits; returns the number used (one past
 * the highest nonzero digit, 0 for k = 0). */
static proven_size_t ec_wnaf_vartime(signed char *digits, const proven_crypto_limb_t *k, proven_size_t limbs, proven_size_t bits) {
    const unsigned w = PROVEN_CRYPTO_MP_LIMB_BITS;
    proven_size_t used = 0;
    unsigned carry = 0;
    for (proven_size_t i = 0; i <= bits; ++i) digits[i] = 0;
    for (proven_size_t bit = 0; bit <= bits;) {
        unsigned b = bit / w < limbs ? (unsigned)(k[bit / w] >> (bit % w)) & 1u : 0u;
        if (b == carry) { ++bit; continue; }
        unsigned word = 0;
        for (unsigned j = 0; j < EC_WNAF_WIDTH; ++j) {
            const proven_size_t at = bit + j;
            if (at / w < limbs) word |= (unsigned)((k[at / w] >> (at % w)) & 1u) << j;
        }
        word += carry;                                          /* the window's value, odd */
        carry = (word >> (EC_WNAF_WIDTH - 1)) & 1u;
        digits[bit] = (signed char)((int)word - (int)(carry << EC_WNAF_WIDTH));
        used = bit + 1;
        bit += EC_WNAF_WIDTH;
    }
    return used;
}

/* u1 G + u2 Q for public u1, u2 below the order and a public Q (affine, from ec_decode): one
 * walk of the doublings for both. Q's part reads its width-5 NAF against eight odd multiples
 * of Q; G's part is the signed combs of ec_mul_base, whose columns j are added when the walk is
 * at j. */
static void ec_mul2_vartime(const proven_ec_curve_t *c, proven_ec_jac_t *out, const proven_crypto_limb_t *u1, const proven_crypto_limb_t *u2, const proven_ec_point_t *q) {
    const proven_size_t s = c->limbs, bits = c->bytes * 8, d = c->spacing;
    proven_ec_jac_t table[EC_WNAF_POINTS], q2, acc;
    signed char naf[PROVEN_CRYPTO_EC_MAX_BYTES * 8 + 1];
    proven_crypto_limb_t t[EC_LIMBS + 1], plus;

    /* Q, 3Q, ..., 15Q */
    const proven_size_t qtop = ec_wnaf_vartime(naf, u2, s, bits);
    if (qtop > 0) {
        for (proven_size_t i = 0; i < EC_LIMBS; ++i) { table[0].x[i] = q->x[i]; table[0].y[i] = q->y[i]; table[0].z[i] = q->z[i]; }
        ec_jac_double(c, &q2, &table[0]);
        for (proven_size_t i = 1; i < EC_WNAF_POINTS; ++i) ec_jac_add_vartime(c, &table[i], &table[i - 1], &q2);
    }
    /* G: u1's signed bits, or n - u1's when u1 is even (and the combs' points negated). u1 = 0
     * leaves G out. */
    const bool gpart = !proven_crypto_mp_is_zero(u1, s);
    const bool negate = ec_signed_bits(c, t, u1, c->teeth * c->blocks * d) != 0;

    ec_jac_set_infinity_vartime(c, &acc);
    const proven_size_t start = qtop > (gpart ? d : 0) ? qtop : (gpart ? d : 0);
    for (proven_size_t i = start; i-- > 0;) {
        if (!proven_crypto_mp_is_zero(acc.z, s)) ec_jac_double(c, &acc, &acc);
        for (proven_size_t b = 0; gpart && i < d && b < c->blocks; ++b) {
            const proven_crypto_limb_t want = ec_signed_digit(t, i + b * c->teeth * d, c->teeth, d, &plus);
            const proven_crypto_limb_t *e = c->gtab + ((b << (c->teeth - 1)) + (proven_size_t)want) * 2 * s;
            proven_crypto_limb_t py[EC_LIMBS];
            ec_copy(py, e + s, s);
            if ((plus != 0) == negate) ec_negate_unless(c, py, 0);
            ec_jac_add_affine_vartime(c, &acc, &acc, e, py);
        }
        if (i < qtop && naf[i] != 0) {
            const int dg = naf[i];
            if (dg > 0) ec_jac_add_vartime(c, &acc, &acc, &table[dg / 2]);
            else {
                proven_ec_jac_t neg = table[-dg / 2];
                ec_negate_unless(c, neg.y, 0);
                ec_jac_add_vartime(c, &acc, &acc, &neg);
            }
        }
    }
    *out = acc;
}

/* Whether the x of a Jacobian point, reduced mod n, is r (plain, in [1, n-1]): X = r' Z^2 for
 * r' = r or, when it is below p, r + n. No inversion. False for the point at infinity. */
static bool ec_jac_x_is_vartime(const proven_ec_curve_t *c, const proven_ec_jac_t *p, const proven_crypto_limb_t *r) {
    const proven_crypto_mp_mod_t *f = &c->p;
    proven_crypto_limb_t zz[EC_LIMBS], rm[EC_LIMBS], t[EC_LIMBS];
    if (proven_crypto_mp_is_zero(p->z, c->limbs)) return false;
    proven_crypto_mp_montmul(f, zz, p->z, p->z);
    proven_crypto_mp_to_mont(f, rm, r);
    proven_crypto_mp_montmul(f, t, rm, zz);
    if (proven_crypto_mp_eq(t, p->x, c->limbs)) return true;
    if (proven_crypto_mp_add_raw(rm, r, c->n.n, c->limbs) != 0 || !proven_crypto_mp_lt(rm, f->n, c->limbs)) return false;
    proven_crypto_mp_to_mont(f, rm, rm);
    proven_crypto_mp_montmul(f, t, rm, zz);
    return proven_crypto_mp_eq(t, p->x, c->limbs) != 0;
}

bool proven_crypto_ecdsa_verify(proven_crypto_ec_curve_t curve, proven_mem_view_t pub, proven_mem_view_t digest,
                                proven_mem_view_t r_in, proven_mem_view_t s_in) {
    proven_ec_curve_t c;
    proven_ec_point_t q;
    proven_ec_jac_t p;
    proven_crypto_limb_t r[EC_LIMBS], s[EC_LIMBS], z[EC_LIMBS], w[EC_LIMBS], u1[EC_LIMBS], u2[EC_LIMBS];
    if (!ec_curve_init(&c, curve) || !ec_decode(&c, &q, pub)) return false;
    if (!digest.ptr || digest.size == 0 || !r_in.ptr || !s_in.ptr) return false;
    if (!proven_crypto_mp_load_be(r, c.limbs, r_in.ptr, r_in.size) || !proven_crypto_mp_load_be(s, c.limbs, s_in.ptr, s_in.size)) return false;
    if (proven_crypto_mp_is_zero(r, c.limbs) || proven_crypto_mp_is_zero(s, c.limbs)) return false;
    if (!proven_crypto_mp_lt(r, c.n.n, c.limbs) || !proven_crypto_mp_lt(s, c.n.n, c.limbs)) return false;
    ec_digest_scalar(&c, z, digest);
    /* w = s^-1; u1 = z w; u2 = r w (all mod n). */
    proven_crypto_mp_to_mont(&c.n, w, s);
    ec_ninv(&c, w, w);
    proven_crypto_mp_montmul(&c.n, u1, z, w);
    proven_crypto_mp_montmul(&c.n, u2, r, w);
    ec_mul2_vartime(&c, &p, u1, u2, &q);
    return ec_jac_x_is_vartime(&c, &p, r);
}

/* One DER INTEGER of fewer than 128 content bytes: non-negative and minimal. */
static bool ec_der_int(const proven_byte_t **p, const proven_byte_t *end, proven_mem_view_t *out) {
    if (end - *p < 2 || (*p)[0] != 0x02) return false;
    proven_size_t len = (*p)[1];
    if (len == 0 || len > 127 || (proven_size_t)(end - *p - 2) < len) return false;
    const proven_byte_t *v = *p + 2;
    if (v[0] & 0x80) return false;
    if (len > 1 && v[0] == 0 && (v[1] & 0x80) == 0) return false;
    out->ptr = v; out->size = len;
    *p = v + len;
    return true;
}

bool proven_crypto_ecdsa_verify_der(proven_crypto_ec_curve_t curve, proven_mem_view_t pub, proven_mem_view_t digest,
                                    proven_mem_view_t sig) {
    if (!sig.ptr || sig.size < 8 || sig.ptr[0] != 0x30) return false;
    const proven_byte_t *p = sig.ptr + 2, *end = sig.ptr + sig.size;
    proven_size_t len = sig.ptr[1];
    if (len == 0x81) {
        /* The long form is right only for 128 bytes and more. */
        if (sig.size < 3 || sig.ptr[2] < 0x80) return false;
        len = sig.ptr[2];
        p = sig.ptr + 3;
    } else if (len >= 0x80) {
        return false;
    }
    if ((proven_size_t)(end - p) != len) return false;
    proven_mem_view_t r, s;
    if (!ec_der_int(&p, end, &r) || !ec_der_int(&p, end, &s) || p != end) return false;
    return proven_crypto_ecdsa_verify(curve, pub, digest, r, s);
}

/* RFC 6979 section 3.2: the nonce from the key and the digest. */
typedef struct {
    proven_hmac_hash_t hash;
    proven_size_t hlen;
    proven_byte_t k[PROVEN_HMAC_MAX_SIZE];
    proven_byte_t v[PROVEN_HMAC_MAX_SIZE];
} proven_ec_drbg_t;

static bool ec_drbg_step(proven_ec_drbg_t *d, int sep, const proven_byte_t *x, const proven_byte_t *h, proven_size_t n) {
    proven_hmac_t m;
    if (proven_hmac_init(&m, d->hash, (proven_mem_view_t){ .ptr = d->k, .size = d->hlen }) != PROVEN_OK) return false;
    proven_hmac_update(&m, (proven_mem_view_t){ .ptr = d->v, .size = d->hlen });
    if (sep >= 0) {
        proven_byte_t b = (proven_byte_t)sep;
        proven_hmac_update(&m, (proven_mem_view_t){ .ptr = &b, .size = 1 });
        if (x) {
            proven_hmac_update(&m, (proven_mem_view_t){ .ptr = x, .size = n });
            proven_hmac_update(&m, (proven_mem_view_t){ .ptr = h, .size = n });
        }
        proven_hmac_final(&m, d->k);
        if (proven_hmac(d->hash, (proven_mem_view_t){ .ptr = d->k, .size = d->hlen }, (proven_mem_view_t){ .ptr = d->v, .size = d->hlen }, d->v) != PROVEN_OK) return false;
    } else {
        proven_hmac_final(&m, d->v);
    }
    return true;
}

bool proven_crypto_ecdsa_sign(proven_crypto_ec_curve_t curve, int hmac_hash, const proven_byte_t *priv,
                              proven_mem_view_t digest, proven_byte_t *sig_out) {
    proven_ec_curve_t c;
    proven_ec_drbg_t d;
    proven_ec_point_t rp;
    proven_crypto_limb_t key[EC_LIMBS], z[EC_LIMBS], k[EC_LIMBS], r[EC_LIMBS], s[EC_LIMBS], t[EC_LIMBS], x[EC_LIMBS], y[EC_LIMBS];
    proven_byte_t zb[PROVEN_CRYPTO_EC_MAX_BYTES], kb[PROVEN_CRYPTO_EC_MAX_BYTES + PROVEN_HMAC_MAX_SIZE], xb[PROVEN_CRYPTO_EC_MAX_BYTES];
    bool ok = false;
    d.hash = (proven_hmac_hash_t)hmac_hash;
    d.hlen = proven_hmac_size(d.hash);
    if (d.hlen == 0 || !digest.ptr || digest.size == 0) return false;
    if (!ec_curve_init(&c, curve) || !ec_load_scalar(&c, key, priv)) return false;
    ec_digest_scalar(&c, z, digest);
    proven_crypto_mp_store_be(zb, c.bytes, z, c.limbs);
    for (proven_size_t i = 0; i < d.hlen; ++i) { d.v[i] = 0x01; d.k[i] = 0x00; }
    if (!ec_drbg_step(&d, 0x00, priv, zb, c.bytes) || !ec_drbg_step(&d, 0x01, priv, zb, c.bytes)) goto done;
    for (int tries = 0; tries < 64 && !ok; ++tries) {
        proven_size_t have = 0;
        while (have < c.bytes) {
            if (!ec_drbg_step(&d, -1, NULL, NULL, 0)) goto done;
            for (proven_size_t i = 0; i < d.hlen; ++i) kb[have + i] = d.v[i];
            have += d.hlen;
        }
        /* Whether a candidate is in range is not a secret: a refused one is thrown away. */
        if (ec_load_scalar(&c, k, kb)) {
            ec_mul_base(&c, &rp, k);
            if (!ec_affine(&c, x, y, &rp)) {
                proven_crypto_mp_store_be(xb, c.bytes, x, c.limbs);
                proven_crypto_mp_reduce_be(&c.n, r, xb, c.bytes);
                PROVEN_CT_PUBLIC(r, sizeof r);    /* r is half of the signature */
                /* s = k^-1 (z + r d) mod n */
                proven_crypto_mp_to_mont(&c.n, t, key);
                proven_crypto_mp_montmul(&c.n, t, t, r);                 /* r d */
                proven_crypto_mp_add(&c.n, t, t, z);
                proven_crypto_mp_to_mont(&c.n, k, k);
                ec_ninv(&c, k, k);                                        /* k^-1, Montgomery form */
                proven_crypto_mp_montmul(&c.n, s, t, k);
                PROVEN_CT_PUBLIC(s, sizeof s);
                if (!proven_crypto_mp_is_zero(r, c.limbs) && !proven_crypto_mp_is_zero(s, c.limbs)) {
                    proven_crypto_mp_store_be(sig_out, c.bytes, r, c.limbs);
                    proven_crypto_mp_store_be(sig_out + c.bytes, c.bytes, s, c.limbs);
                    ok = true;
                }
            }
        }
        if (!ok && !ec_drbg_step(&d, 0x00, NULL, NULL, 0)) goto done;
    }
done:
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&d, .size = sizeof d });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)key, .size = sizeof key });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)k, .size = sizeof k });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)t, .size = sizeof t });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = kb, .size = sizeof kb });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&rp, .size = sizeof rp });
    return ok;
}

/* ---- for the suite ---- */

/* k * p a bit at a time from the top, with the complete formulas alone: what the walks above are
 * compared with. */
static void ec_mul_plain_vartime(const proven_ec_curve_t *c, proven_ec_point_t *out, const proven_crypto_limb_t *k, const proven_ec_point_t *p) {
    proven_ec_point_t acc;
    ec_set_infinity(c, &acc);
    for (proven_size_t i = c->bytes * 8; i-- > 0;) {
        ec_double(c, &acc, &acc);
        if ((k[i / PROVEN_CRYPTO_MP_LIMB_BITS] >> (i % PROVEN_CRYPTO_MP_LIMB_BITS)) & 1u) ec_add(c, &acc, &acc, p);
    }
    *out = acc;
}

/* Every entry of the generator's table against the complete formulas: with P_t = 2^(D t) times
 * the block's 2^(D T b) G, by doublings alone, entry i of the block is P_(T-1) plus or minus each
 * lower P_t by the bits of i. Compared without an inversion: X = x Z and Y = y Z, Z not zero. */
bool proven_crypto_ec_test_generator_table(proven_crypto_ec_curve_t curve) {
    proven_ec_curve_t c;
    proven_ec_point_t at, tooth[2][8], sum;
    proven_crypto_limb_t v[EC_LIMBS];
    if (!ec_curve_init(&c, curve) || c.teeth > 8 || c.teeth * c.blocks * c.spacing < c.bytes * 8) return false;
    const proven_size_t s = c.limbs;
    const proven_crypto_limb_t *e = c.gtab;
    ec_base(&c, &at);
    for (proven_size_t b = 0; b < c.blocks; ++b) {
        for (proven_size_t t = 0; t < c.teeth; ++t) {
            tooth[1][t] = at;
            tooth[0][t] = at;
            ec_negate_unless(&c, tooth[0][t].y, 0);
            for (proven_size_t i = 0; i < c.spacing; ++i) ec_double(&c, &at, &at);
        }
        for (proven_size_t i = 0; i >> (c.teeth - 1) == 0; ++i, e += 2 * s) {
            sum = tooth[1][c.teeth - 1];
            for (proven_size_t t = 0; t + 1 < c.teeth; ++t) ec_add(&c, &sum, &sum, &tooth[(i >> t) & 1u][t]);
            if (proven_crypto_mp_is_zero(sum.z, s) || !proven_crypto_mp_lt(e, c.p.n, s) || !proven_crypto_mp_lt(e + s, c.p.n, s)) return false;
            ec_fmul(&c, &c.p, v, e, sum.z);
            if (!proven_crypto_mp_eq(v, sum.x, s)) return false;
            ec_fmul(&c, &c.p, v, e + s, sum.z);
            if (!proven_crypto_mp_eq(v, sum.y, s)) return false;
        }
    }
    return true;
}

/* The curve's constants against the general code, from the two moduli alone: what it computes
 * for each; 1 and -3 in Montgomery form; and the generator on the curve, of order n - which
 * holds for no other b with this generator. (That the moduli and the generator are the curve's
 * is what the suite's vectors from elsewhere show.) */
bool proven_crypto_ec_test_constants(proven_crypto_ec_curve_t curve) {
    proven_ec_curve_t c;
    proven_ec_point_t g, r;
    proven_crypto_limb_t one[EC_LIMBS] = { 1 }, t[EC_LIMBS], u[EC_LIMBS];
    proven_crypto_mp_mod_t m;
    proven_byte_t be[PROVEN_CRYPTO_EC_MAX_BYTES];
    if (!ec_curve_init(&c, curve)) return false;
    const proven_size_t s = c.limbs;
    for (int i = 0; i < 2; ++i) {
        const proven_crypto_mp_mod_t *have = i == 0 ? &c.p : &c.n;
        proven_crypto_mp_store_be(be, c.bytes, have->n, s);
        if (!proven_crypto_mp_mod_init_secret(&m, be, c.bytes)) return false;
        if (m.limbs != have->limbs || m.bits != have->bits || m.n0inv != have->n0inv ||
            !proven_crypto_mp_eq(m.n, have->n, s) || !proven_crypto_mp_eq(m.rr, have->rr, s)) return false;
    }
    proven_crypto_mp_to_mont(&c.p, t, one);
    if (!proven_crypto_mp_eq(t, c.one, s)) return false;
    proven_crypto_mp_add(&c.p, u, t, t); proven_crypto_mp_add(&c.p, u, u, t); proven_crypto_mp_add(&c.p, u, u, c.a);
    if (!proven_crypto_mp_is_zero(u, s)) return false;
    ec_fmul(&c, &c.p, t, c.gx, c.gx); ec_fadd(&c, &c.p, t, t, c.a); ec_fmul(&c, &c.p, t, t, c.gx); ec_fadd(&c, &c.p, t, t, c.b);
    ec_fmul(&c, &c.p, u, c.gy, c.gy);
    if (!proven_crypto_mp_eq(t, u, s)) return false;
    ec_base(&c, &g);
    ec_mul_plain_vartime(&c, &r, c.n.n, &g);
    return proven_crypto_mp_is_zero(r.z, s) != 0;
}

/* k * P by ec_mul's windows and a bit at a time, for any k below the order - zero too - and an
 * encoded P. True when the two agree: both the point at infinity, or the same point. */
bool proven_crypto_ec_test_mul(proven_crypto_ec_curve_t curve, const proven_byte_t *k_be, proven_mem_view_t pub) {
    proven_ec_curve_t c;
    proven_ec_point_t q, a, b;
    proven_crypto_limb_t k[EC_LIMBS], ax[EC_LIMBS], ay[EC_LIMBS], bx[EC_LIMBS], by[EC_LIMBS];
    if (!ec_curve_init(&c, curve) || !ec_decode(&c, &q, pub) || !proven_crypto_mp_load_be(k, c.limbs, k_be, c.bytes) || !proven_crypto_mp_lt(k, c.n.n, c.limbs)) return false;
    ec_mul(&c, &a, k, &q);
    ec_mul_plain_vartime(&c, &b, k, &q);
    const bool ainf = ec_affine(&c, ax, ay, &a) != 0, binf = ec_affine(&c, bx, by, &b) != 0;
    if (ainf || binf) return ainf && binf;
    return proven_crypto_mp_eq(ax, bx, c.limbs) != 0 && proven_crypto_mp_eq(ay, by, c.limbs) != 0;
}

/* The order's own product, square and inverse against the general code, for a and b below n.
 * 1 when they agree, 0 when not, -1 where the build has none or a value is not below n. */
int proven_crypto_ec_test_p256_order(const proven_u64 a[4], const proven_u64 b[4]) {
#if EC_P256_FIELD
    proven_ec_curve_t c;
    if (!ec_curve_init(&c, PROVEN_CRYPTO_EC_P256)) return -1;
    proven_crypto_limb_t x[4], y[4], want[4], got[4];
    for (int i = 0; i < 4; ++i) { x[i] = a[i]; y[i] = b[i]; }
    if (!proven_crypto_mp_lt(x, c.n.n, 4) || !proven_crypto_mp_lt(y, c.n.n, 4)) return -1;
    proven_crypto_mp_montmul(&c.n, want, x, y);
    p256n_mul(got, x, y);
    if (!proven_crypto_mp_eq(got, want, 4)) return 0;
    proven_crypto_mp_montmul(&c.n, want, x, x);
    p256n_sqr_n(got, x, 1);
    if (!proven_crypto_mp_eq(got, want, 4)) return 0;
    proven_crypto_mp_inv_prime(&c.n, want, x);
    p256n_inv(got, x);
    return proven_crypto_mp_eq(got, want, 4) != 0;
#else
    (void)a; (void)b;
    return -1;
#endif
}

int proven_crypto_ec_test_p256_reduce(const proven_u64 t[8]) {
#if EC_P256_FIELD
    proven_ec_curve_t c;
    if (!ec_curve_init(&c, PROVEN_CRYPTO_EC_P256)) return -1;
    proven_crypto_limb_t lo[4], hi[4], one[4] = { 1, 0, 0, 0 }, x[4], want[4], got[4];
    for (int i = 0; i < 4; ++i) { lo[i] = t[i]; hi[i] = t[4 + i]; }
    if (!proven_crypto_mp_lt(hi, c.p.n, 4)) return -1;
    /* t / R = hi + lo / R (mod p): lo brought below p (it is below 2p), then lo R^-1 by the
     * general Montgomery product with 1, then the general modular addition. */
    if (!proven_crypto_mp_lt(lo, c.p.n, 4)) {
        proven_u64 borrow = 0;
        for (int i = 0; i < 4; ++i) {
            const ec_u128 v = (ec_u128)lo[i] - P256_P[i] - borrow;
            lo[i] = (proven_u64)v;
            borrow = (proven_u64)(v >> 64) & 1u;
        }
    }
    proven_crypto_mp_montmul(&c.p, x, lo, one);
    proven_crypto_mp_add(&c.p, want, hi, x);
    p256_reduce8(got, t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7]);
    return proven_crypto_mp_eq(got, want, 4) != 0;
#else
    (void)t;
    return -1;
#endif
}

int proven_crypto_ec_test_p256_asm(const proven_u64 v[6][4]) {
#if defined(EC_P256_ASM)
    proven_ec_curve_t hw, c;
    if (!ec_curve_init(&hw, PROVEN_CRYPTO_EC_P256) || !hw.p256_asm) return -1;
    c = hw;
    c.p256_asm = false;
    for (int i = 0; i < 6; ++i) if (!proven_crypto_mp_lt(v[i], c.p.n, 4)) return -1;
    bool same = true;
    proven_u64 a[4], b[4], xy[8];
    proven_sys_p256_mul(a, v[0], v[1]); p256_mul(b, v[0], v[1]);
    same = same && proven_crypto_mp_eq(a, b, 4);
    for (unsigned n = 1; n < 4; ++n) {
        proven_sys_p256_sqr_n(a, v[0], n); p256_sqr_n(b, v[0], n);
        same = same && proven_crypto_mp_eq(a, b, 4);
    }
    proven_ec_point_t p[2], got, want;
    for (int i = 0; i < 2; ++i) { ec_copy(p[i].x, v[3 * i], 4); ec_copy(p[i].y, v[3 * i + 1], 4); ec_copy(p[i].z, v[3 * i + 2], 4); }
    ec_copy(xy, v[3], 4); ec_copy(xy + 4, v[4], 4);
#define SAME() (proven_crypto_mp_eq(got.x, want.x, 4) && proven_crypto_mp_eq(got.y, want.y, 4) && proven_crypto_mp_eq(got.z, want.z, 4))
    ec_add(&hw, &got, &p[0], &p[1]); ec_add(&c, &want, &p[0], &p[1]);
    same = same && SAME();
    ec_add_affine(&hw, &got, &p[0], xy); ec_add_affine(&c, &want, &p[0], xy);
    same = same && SAME();
    got = want = p[0];
    ec_double_n(&hw, &got, 3); ec_double_n(&c, &want, 3);
    same = same && SAME();
#undef SAME
    return same;
#else
    (void)v;
    return -1;
#endif
}

int proven_crypto_ec_test_p256_addsub(const proven_u64 a[4], const proven_u64 b[4]) {
#if EC_P256_FIELD
    proven_ec_curve_t c;
    if (!ec_curve_init(&c, PROVEN_CRYPTO_EC_P256)) return -1;
    proven_crypto_limb_t x[4], y[4], want[4], got[4];
    for (int i = 0; i < 4; ++i) { x[i] = a[i]; y[i] = b[i]; }
    if (!proven_crypto_mp_lt(x, c.p.n, 4) || !proven_crypto_mp_lt(y, c.p.n, 4)) return -1;
    proven_crypto_mp_add(&c.p, want, x, y);
    p256_add(got, x, y);
    if (!proven_crypto_mp_eq(got, want, 4)) return 0;
    proven_crypto_mp_sub(&c.p, want, x, y);
    p256_sub(got, x, y);
    return proven_crypto_mp_eq(got, want, 4) != 0;
#else
    (void)a; (void)b;
    return -1;
#endif
}

/* k * G by the table and by the general walk, for any k below the order - zero too, which no
 * key or nonce is. True when the two agree: both the point at infinity, or the same point. */
bool proven_crypto_ec_test_base_mul(proven_crypto_ec_curve_t curve, const proven_byte_t *k_be) {
    proven_ec_curve_t c;
    proven_ec_point_t g, a, b;
    proven_crypto_limb_t k[EC_LIMBS], ax[EC_LIMBS], ay[EC_LIMBS], bx[EC_LIMBS], by[EC_LIMBS];
    if (!ec_curve_init(&c, curve) || !proven_crypto_mp_load_be(k, c.limbs, k_be, c.bytes) || !proven_crypto_mp_lt(k, c.n.n, c.limbs)) return false;
    ec_base(&c, &g);
    ec_mul(&c, &a, k, &g);
    ec_mul_base(&c, &b, k);
    const bool ainf = ec_affine(&c, ax, ay, &a) != 0, binf = ec_affine(&c, bx, by, &b) != 0;
    if (ainf || binf) return ainf && binf;
    return proven_crypto_mp_eq(ax, bx, c.limbs) != 0 && proven_crypto_mp_eq(ay, by, c.limbs) != 0;
}

/* Whether a Jacobian point and a projective one are the same point (both at infinity, or
 * equal affine coordinates). */
static bool ec_test_same_vartime(const proven_ec_curve_t *c, const proven_ec_jac_t *j, const proven_ec_point_t *p) {
    proven_crypto_limb_t zi[EC_LIMBS], z2[EC_LIMBS], jx[EC_LIMBS], jy[EC_LIMBS], px[EC_LIMBS], py[EC_LIMBS];
    const bool pinf = ec_affine(c, px, py, p) != 0, jinf = proven_crypto_mp_is_zero(j->z, c->limbs) != 0;
    if (pinf || jinf) return pinf && jinf;
    proven_crypto_mp_inv_prime(&c->p, zi, j->z);
    proven_crypto_mp_montmul(&c->p, z2, zi, zi);
    proven_crypto_mp_montmul(&c->p, jx, j->x, z2);
    proven_crypto_mp_montmul(&c->p, z2, z2, zi);
    proven_crypto_mp_montmul(&c->p, jy, j->y, z2);
    proven_crypto_mp_from_mont(&c->p, jx, jx);
    proven_crypto_mp_from_mont(&c->p, jy, jy);
    return proven_crypto_mp_eq(jx, px, c->limbs) != 0 && proven_crypto_mp_eq(jy, py, c->limbs) != 0;
}

/* A projective point as a Jacobian one with Z = 1, by way of its affine coordinates. */
static void ec_test_to_jac_vartime(const proven_ec_curve_t *c, proven_ec_jac_t *j, const proven_ec_point_t *p) {
    proven_crypto_limb_t x[EC_LIMBS], y[EC_LIMBS];
    ec_jac_set_infinity_vartime(c, j);
    if (ec_affine(c, x, y, p)) return;
    proven_crypto_mp_to_mont(&c->p, j->x, x);
    proven_crypto_mp_to_mont(&c->p, j->y, y);
    ec_copy(j->z, c->one, c->limbs);
}

/* k1 G + k2 Q by verification's walk and by the constant-time code (the comb, the window, the
 * complete addition), for k1, k2 below the order and Q an encoded point. True when the two
 * agree. */
bool proven_crypto_ec_test_mul2(proven_crypto_ec_curve_t curve, const proven_byte_t *k1_be, const proven_byte_t *k2_be, proven_mem_view_t pub) {
    proven_ec_curve_t c;
    proven_ec_point_t q, a, b;
    proven_ec_jac_t v;
    proven_crypto_limb_t k1[EC_LIMBS], k2[EC_LIMBS];
    if (!ec_curve_init(&c, curve) || !ec_decode(&c, &q, pub)) return false;
    if (!proven_crypto_mp_load_be(k1, c.limbs, k1_be, c.bytes) || !proven_crypto_mp_lt(k1, c.n.n, c.limbs)) return false;
    if (!proven_crypto_mp_load_be(k2, c.limbs, k2_be, c.bytes) || !proven_crypto_mp_lt(k2, c.n.n, c.limbs)) return false;
    ec_mul_base(&c, &a, k1);
    ec_mul(&c, &b, k2, &q);
    ec_add(&c, &a, &a, &b);
    ec_mul2_vartime(&c, &v, k1, k2, &q);
    return ec_test_same_vartime(&c, &v, &a);
}

/* The cases the Jacobian formulas get wrong and branch to, against the complete formulas, for
 * P = k G (k in [1, n-1]): P + P, P + (-P), P + infinity, infinity + P, P + 2P, and twice
 * infinity - each by the projective-input addition and by the affine-input one. */
bool proven_crypto_ec_test_vartime_add(proven_crypto_ec_curve_t curve, const proven_byte_t *k_be) {
    proven_ec_curve_t c;
    proven_ec_point_t g, p, np, p2, inf, want;
    proven_ec_jac_t jp, jnp, jp2, jinf, got;
    proven_crypto_limb_t k[EC_LIMBS], zero[EC_LIMBS], px[EC_LIMBS], py[EC_LIMBS], nx[EC_LIMBS], ny[EC_LIMBS];
    if (!ec_curve_init(&c, curve) || !ec_load_scalar(&c, k, k_be)) return false;
    for (proven_size_t i = 0; i < EC_LIMBS; ++i) zero[i] = 0;
    ec_base(&c, &g);
    ec_mul(&c, &p, k, &g);
    ec_double(&c, &p2, &p);
    np = p;
    proven_crypto_mp_sub(&c.p, np.y, zero, np.y);
    ec_set_infinity(&c, &inf);
    ec_test_to_jac_vartime(&c, &jp, &p); ec_test_to_jac_vartime(&c, &jnp, &np); ec_test_to_jac_vartime(&c, &jp2, &p2);
    ec_jac_set_infinity_vartime(&c, &jinf);
    /* Affine forms of P and -P, Montgomery, for the affine-input addition. */
    if (ec_affine(&c, px, py, &p)) return false;
    proven_crypto_mp_to_mont(&c.p, px, px); proven_crypto_mp_to_mont(&c.p, py, py);
    ec_copy(nx, px, c.limbs);
    proven_crypto_mp_sub(&c.p, ny, zero, py);

    ec_add(&c, &want, &p, &p);
    ec_jac_add_vartime(&c, &got, &jp, &jp);          if (!ec_test_same_vartime(&c, &got, &want)) return false;
    ec_jac_add_affine_vartime(&c, &got, &jp, px, py); if (!ec_test_same_vartime(&c, &got, &want)) return false;
    ec_jac_double(&c, &got, &jp);             if (!ec_test_same_vartime(&c, &got, &want)) return false;
    ec_add(&c, &want, &p, &np);
    ec_jac_add_vartime(&c, &got, &jp, &jnp);          if (!ec_test_same_vartime(&c, &got, &want)) return false;
    ec_jac_add_affine_vartime(&c, &got, &jp, nx, ny); if (!ec_test_same_vartime(&c, &got, &want)) return false;
    ec_jac_add_vartime(&c, &got, &jp, &jinf);         if (!ec_test_same_vartime(&c, &got, &p)) return false;
    ec_jac_add_vartime(&c, &got, &jinf, &jp);         if (!ec_test_same_vartime(&c, &got, &p)) return false;
    ec_jac_add_affine_vartime(&c, &got, &jinf, px, py); if (!ec_test_same_vartime(&c, &got, &p)) return false;
    ec_jac_double(&c, &got, &jinf);           if (!ec_test_same_vartime(&c, &got, &inf)) return false;
    ec_add(&c, &want, &p, &p2);
    ec_jac_add_vartime(&c, &got, &jp2, &jp);          if (!ec_test_same_vartime(&c, &got, &want)) return false;
    ec_jac_add_affine_vartime(&c, &got, &jp2, px, py); if (!ec_test_same_vartime(&c, &got, &want)) return false;
    /* And a sum whose inputs are not affine: 2P + (2P + P) = 5P against the complete formulas. */
    proven_ec_jac_t j3;
    ec_jac_add_affine_vartime(&c, &j3, &jp2, px, py);
    ec_jac_double(&c, &jp2, &jp);             /* 2P with a Z that is not one */
    ec_jac_add_vartime(&c, &got, &jp2, &j3);
    ec_add(&c, &want, &want, &p2);
    return ec_test_same_vartime(&c, &got, &want);
}
