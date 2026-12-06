/* SPDX-License-Identifier: MIT */
#include "proven/float_math.h"
#include "proven/float_ops.h"
#include "proven/math_config.h"
#include "proven_internal_float_ops.h"
#include "proven_internal_float_math.h"
#include "float_math_consts.h"
#include "cm/cm_config.h"

/*
 * exp, log, pow, sin, cos, tan and atan2, correctly rounded to nearest even (RFC-0056 D-11).
 *
 * This file is the integer path: Ziv's method on multiple-precision numbers of 32-bit limbs.
 * Each function is evaluated at a precision of n limbs with a bound on its error; if every
 * value within the bound rounds to the same bits, those are the answer, and otherwise the
 * evaluation is made again at twice the precision. The results of these functions at a
 * representable argument other than the few exact ones (exp(0), log(1), ...) are
 * transcendental, so they are never a rounding boundary and the loop ends; pow's exact and
 * halfway results are found first, by integers. Every function is evaluated one limb beyond
 * the precision tested, so the error of its own arithmetic is far below the bound of 4 units
 * the test allows (see each function).
 *
 * Integer arithmetic only, so a core without an FPU computes the same bits as one with:
 * 32 x 32 -> 64 multiplies, and divisions by numbers below 2^16 (bit by bit where the core
 * has no divide instruction). The numbers live on the stack: about 140 bytes each.
 */

typedef proven_u32 u32;
typedef proven_u64 u64;

/* The 128-bit product, where it is the machine's own (wasm32's would be a runtime helper). */
#if defined(__SIZEOF_INT128__) && (defined(__x86_64__) || defined(__aarch64__))
#define FM_WIDE 1
__extension__ typedef unsigned __int128 fm_wide_t;
#endif

#define FM_G 4                         /* the error allowed by the rounding test, in units of the last place */

// -----------------------------------------------------------------------------
// Integer helpers
// -----------------------------------------------------------------------------

#if (defined(__arm__) && !defined(__ARM_FEATURE_IDIV)) || (defined(__riscv) && !defined(__riscv_div))
static u32 fm_udiv(u32 n, u32 d) {
    u32 q = 0, r = 0;
    for (int i = 31; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) { r -= d; q |= (u32)1 << i; }
    }
    return q;
}
#else
static u32 fm_udiv(u32 n, u32 d) { return n / d; }
#endif

#if defined(__x86_64__) || defined(__i386__) || defined(__aarch64__) || (defined(__arm__) && defined(__ARM_FEATURE_CLZ)) || defined(__wasm__)
#define FM_HAS_CLZ 1                   /* an instruction, never a helper */
#endif

/* x is not 0. */
static int fm_clz32(u32 x) {
#if defined(FM_HAS_CLZ)
    return __builtin_clz(x);
#endif
    int n = 0;
    if (!(x >> 16)) { n += 16; x <<= 16; }
    if (!(x >> 24)) { n += 8; x <<= 8; }
    if (!(x >> 28)) { n += 4; x <<= 4; }
    if (!(x >> 30)) { n += 2; x <<= 2; }
    if (!(x >> 31)) n += 1;
    return n;
}

/* Bits [pos, pos + 32) of a little-endian limb array, zero outside it. */
static u32 fm_get32(const u32 *d, int n, proven_i64 pos) {
    if (pos >= ((proven_i64)32) * n || pos <= -32) return 0;
    if (pos < 0) return d[0] << (-pos);
    const int li = (int)(pos >> 5), sh = (int)(pos & 31);
    u32 v = d[li] >> sh;
    if (sh && li + 1 < n) v |= d[li + 1] << (32 - sh);
    return v;
}

static int fm_getbit(const u32 *d, int n, proven_i64 pos) {
    if (pos < 0 || pos >= ((proven_i64)32) * n) return 0;
    return (int)((d[pos >> 5] >> (pos & 31)) & 1u);
}

// -----------------------------------------------------------------------------
// Multiple-precision numbers
// -----------------------------------------------------------------------------

#define MP_CAP 40                      /* limbs: the last Ziv level (24) with the extra limbs its functions take */

typedef struct {
    int n;                             /* limbs in use; 0 is the value zero */
    bool neg;
    proven_i64 e;                            /* the weight of d[0]'s lowest bit is 2^e */
    u32 d[MP_CAP];
} mp_t;

static void mp_zero(mp_t *r) { r->n = 0; r->neg = false; r->e = 0; }

/* dst[0..W) = the bits of src[0..sn) shifted left by `shift` (right when negative), truncated
 * below bit 0; nothing reaches above W limbs where it is used. */
static void fm_place(u32 *dst, int W, const u32 *src, int sn, proven_i64 shift) {
    /* One walk over dst, in three runs: zeros, the limbs src reaches, zeros. */
    const proven_i64 li = shift >= 0 ? shift >> 5 : -(-(shift + 1) >> 5) - 1;      /* floor(shift / 32) */
    const int bi = (int)(shift - li * 32);                                         /* 0 to 31 */
    if (li >= W || li + sn < 0) {
        for (int i = 0; i < W; i++) dst[i] = 0;
        return;
    }
    const int o = (int)li, lo = o > 0 ? o : 0;
    int i = 0;
    for (; i < lo; i++) dst[i] = 0;
    if (bi == 0) {
        const int end = o + sn < W ? o + sn : W;
        for (; i < end; i++) dst[i] = src[i - o];
    } else {
        const int rb = 32 - bi, end = o + sn < W ? o + sn : W;
        u32 below = i - o > 0 ? src[i - o - 1] : 0;
        for (; i < end; i++) {
            const u32 v = src[i - o];
            dst[i] = (v << bi) | (below >> rb);
            below = v;
        }
        if (i < W && i - o == sn) dst[i++] = below >> rb;
    }
    for (; i < W; i++) dst[i] = 0;
}

/* r = the top n limbs of the magnitude b[0..len) * 2^e, truncated, with the sign given. */
static void mp_set_buf(mp_t *r, const u32 *b, int len, proven_i64 e, bool neg, int n) {
    int top = len - 1;
    while (top >= 0 && b[top] == 0) top--;
    if (top < 0) { mp_zero(r); return; }
    const proven_i64 tb = ((proven_i64)32) * top + 31 - fm_clz32(b[top]);
    const proven_i64 lsb = tb - (((proven_i64)32) * n - 1);
    if (b != r->d) fm_place(r->d, n, b, top + 1, -lsb);
    else {
        u32 tmp[MP_CAP];
        fm_place(tmp, n, b, top + 1, -lsb);
        for (int i = 0; i < n; i++) r->d[i] = tmp[i];
    }
    r->n = n;
    r->e = e + lsb;
    r->neg = neg;
}

static void mp_set_u64(mp_t *r, bool neg, u64 m, proven_i64 e, int n) {
    const u32 b[2] = { (u32)m, (u32)(m >> 32) };
    mp_set_buf(r, b, 2, e, neg, n);
}

static void mp_copy(mp_t *r, const mp_t *a, int n) {
    if (!a->n) { mp_zero(r); return; }
    mp_set_buf(r, a->d, a->n, a->e, a->neg, n);
}

/* A constant's top n limbs (truncated: within one unit of the last place). */
static void mp_const(mp_t *r, const u32 *table, int tl, proven_i64 texp, int n) {
    if (n > tl) n = tl;
    for (int i = 0; i < n; i++) r->d[i] = table[tl - n + i];
    r->n = n;
    r->neg = false;
    r->e = texp + ((proven_i64)32) * (tl - n);
}

static proven_i64 mp_top(const mp_t *a) { return a->e + ((proven_i64)32) * a->n - 1; }

/* -1, 0 or 1 as |a| is below, equal to or above |b|. */
static int mp_cmp_abs(const mp_t *a, const mp_t *b) {
    if (!a->n || !b->n) return a->n ? 1 : b->n ? -1 : 0;
    const proven_i64 ta = mp_top(a), tb = mp_top(b);
    if (ta != tb) return ta > tb ? 1 : -1;
    for (proven_i64 pos = ta - 31; pos > ta - ((proven_i64)32) * MP_CAP - 64; pos -= 32) {
        const u32 x = fm_get32(a->d, a->n, pos - a->e), y = fm_get32(b->d, b->n, pos - b->e);
        if (x != y) return x > y ? 1 : -1;
        if (pos - a->e < -32 && pos - b->e < -32) break;
    }
    return 0;
}

static bool mp_cmp_abs_gt(const mp_t *a, const mp_t *b) { return mp_cmp_abs(a, b) > 0; }

/* r = a + b, or a - b when bsub. */
static void mp_addsub(mp_t *r, const mp_t *a, const mp_t *b, bool bsub, int n) {
    const bool bneg = b->neg != bsub;
    if (!a->n) {
        if (!b->n) { mp_zero(r); return; }
        mp_set_buf(r, b->d, b->n, b->e, bneg, n);
        return;
    }
    if (!b->n) { mp_copy(r, a, n); return; }
    const proven_i64 ta = mp_top(a), tb = mp_top(b);
    const proven_i64 T = (ta > tb ? ta : tb) + 1;
    const int W = n + 2;
    const proven_i64 base = T - ((proven_i64)32) * W;
    u32 A[MP_CAP + 3], B[MP_CAP + 3];
    fm_place(A, W, a->d, a->n, a->e - base);
    fm_place(B, W, b->d, b->n, b->e - base);
    A[W] = B[W] = 0;
    if (a->neg == bneg) {
        u64 c = 0;
        for (int i = 0; i <= W; i++) { c += (u64)A[i] + B[i]; A[i] = (u32)c; c >>= 32; }
        mp_set_buf(r, A, W + 1, base, a->neg, n);
        return;
    }
    int cmp = 0;
    for (int i = W - 1; i >= 0 && !cmp; i--) cmp = A[i] > B[i] ? 1 : A[i] < B[i] ? -1 : 0;
    if (cmp == 0) { mp_zero(r); return; }
    const u32 *X = cmp > 0 ? A : B, *Y = cmp > 0 ? B : A;
    u32 D[MP_CAP + 3];
    u64 br = 0;
    for (int i = 0; i < W; i++) {
        const u64 t = (u64)X[i] - Y[i] - br;
        D[i] = (u32)t;
        br = (t >> 63) & 1u;
    }
    mp_set_buf(r, D, W, base, cmp > 0 ? a->neg : bneg, n);
}

static void mp_add(mp_t *r, const mp_t *a, const mp_t *b, int n) { mp_addsub(r, a, b, false, n); }

static void mp_sub(mp_t *r, const mp_t *a, const mp_t *b, int n) { mp_addsub(r, a, b, true, n); }

/* P[0..na + nb) = da * db, exactly. */
static void fm_product(u32 *P, const u32 *da, int na, const u32 *db, int nb) {
#if defined(FM_WIDE)
    /* Two limbs at a time: the same product. An odd count has a zero above it. */
    const int wa = (na + 1) >> 1, wb = (nb + 1) >> 1;
    u64 A[(MP_CAP + 4) / 2], B[(MP_CAP + 4) / 2], T[MP_CAP + 4];
    for (int i = 0; i < wa; i++) A[i] = da[2 * i] | (u64)(2 * i + 1 < na ? da[2 * i + 1] : 0) << 32;
    for (int i = 0; i < wb; i++) B[i] = db[2 * i] | (u64)(2 * i + 1 < nb ? db[2 * i + 1] : 0) << 32;
    for (int j = 0; j < wb; j++) T[j] = 0;
    for (int i = 0; i < wa; i++) {
        u64 c = 0;
        for (int j = 0; j < wb; j++) {
            const fm_wide_t v = (fm_wide_t)A[i] * B[j] + T[i + j] + c;
            T[i + j] = (u64)v;
            c = (u64)(v >> 64);
        }
        T[i + wb] = c;
    }
    for (int i = 0; i < na + nb; i++) P[i] = (u32)(T[i >> 1] >> (i & 1 ? 32 : 0));
#else
    for (int i = 0; i < na + nb; i++) P[i] = 0;
    for (int i = 0; i < na; i++) {
        u64 c = 0;
        for (int j = 0; j < nb; j++) {
            c += (u64)da[i] * db[j] + P[i + j];
            P[i + j] = (u32)c;
            c >>= 32;
        }
        P[i + nb] = (u32)c;
    }
#endif
}

static void mp_mul(mp_t *r, const mp_t *a, const mp_t *b, int n) {
    if (!a->n || !b->n) { mp_zero(r); return; }
    /* Only the top n + 1 limbs of each take part: what is below is far under the result's last place. */
    const int na = a->n > n + 1 ? n + 1 : a->n, nb = b->n > n + 1 ? n + 1 : b->n;
    const u32 *da = a->d + (a->n - na), *db = b->d + (b->n - nb);
    const proven_i64 e = a->e + ((proven_i64)32) * (a->n - na) + b->e + ((proven_i64)32) * (b->n - nb);
    u32 P[2 * MP_CAP + 2];
    fm_product(P, da, na, db, nb);
    mp_set_buf(r, P, na + nb, e, a->neg != b->neg, n);
}

static void mp_mul_small(mp_t *r, const mp_t *a, u32 k, int n) {
    if (!a->n || !k) { mp_zero(r); return; }
    u32 P[MP_CAP + 1];
    u64 c = 0;
    for (int i = 0; i < a->n; i++) { c += (u64)a->d[i] * k; P[i] = (u32)c; c >>= 32; }
    P[a->n] = (u32)c;
    mp_set_buf(r, P, a->n + 1, a->e, a->neg, n);
}

/* r = a / k for 0 < k < 2^16, by 16-bit digits so that each division is 32 by 32 bits. */
static void mp_div_small(mp_t *r, const mp_t *a, u32 k, int n) {
    if (!a->n) { mp_zero(r); return; }
    const int L = n + 2, take = a->n < L ? a->n : L;
    u32 N[MP_CAP + 3];
    for (int i = 0; i < L; i++) N[i] = 0;
    for (int i = 0; i < take; i++) N[L - take + i] = a->d[a->n - take + i];
    const proven_i64 e = a->e + ((proven_i64)32) * (a->n - take) - ((proven_i64)32) * (L - take);
    /* Each digit by the inverse v = floor((2^32 - 1) / k): for x < 2^32, x v / 2^32 is above
     * x / k - 2, so the quotient is that floor plus 0, 1 or 2. */
    const u64 v = fm_udiv(0xffffffffu, k);
    u32 rem = 0;
    for (int i = L - 1; i >= 0; i--) {
        const u32 hi = (rem << 16) | (N[i] >> 16);
        u32 qh = (u32)((hi * v) >> 32);
        rem = hi - qh * k;
        if (rem >= k) { rem -= k; qh++; }
        if (rem >= k) { rem -= k; qh++; }
        const u32 lo = (rem << 16) | (N[i] & 0xffffu);
        u32 ql = (u32)((lo * v) >> 32);
        rem = lo - ql * k;
        if (rem >= k) { rem -= k; ql++; }
        if (rem >= k) { rem -= k; ql++; }
        N[i] = (qh << 16) | ql;
    }
    mp_set_buf(r, N, L, e, a->neg, n);
}

static void mp_one(mp_t *r, int n) { mp_set_u64(r, false, 1, 0, n); }

/* 1 / b by Newton's iteration x += x (1 - b x), from a 31-bit estimate, doubling the bits each
 * step: to 32(n + 1) - 8, 2^-24 of a unit at n limbs, with the steps' own error, a few units at
 * n + 2 limbs. */
static void mp_recip(mp_t *r, const mp_t *b, int n) {
    const u32 t = b->d[b->n - 1];
    const u64 num = 0x7fffffffffffffffu;
#if defined(FM_WIDE)
    const u64 q = num / t;                                  /* a 64-bit target's own instruction */
#else
    u64 q = 0, rem = 0;
    for (int i = 63; i >= 0; i--) {
        rem = (rem << 1) | ((num >> i) & 1u);
        if (rem >= t) { rem -= t; q |= (u64)1 << i; }
    }
#endif
    mp_t x, t1, t2, one;
    mp_set_u64(&x, b->neg, q, -63 - ((proven_i64)32) * (b->n - 1) - b->e, 2);
    int acc = 30, p = 2;
    const int target = n + 1;
    for (;;) {
        p = (2 * acc) / 32 + 2;
        if (p > target) p = target;
        mp_one(&one, p + 1);
        mp_mul(&t1, b, &x, p + 1);
        mp_sub(&t2, &one, &t1, p + 1);
        mp_mul(&t1, &x, &t2, p + 1);
        mp_add(&x, &x, &t1, p + 1);
        acc = 2 * acc;
        if (acc > 32 * p - 8) acc = 32 * p - 8;
        if (acc >= 32 * target - 8) break;
    }
    mp_copy(r, &x, n);
}

static void mp_div(mp_t *r, const mp_t *a, const mp_t *b, int n) {
    mp_t inv;
    mp_recip(&inv, b, n + 1);
    mp_mul(r, a, &inv, n);
}

/* The nearest integer to a, for |a| < 2^30. */
static proven_i64 mp_round_long(const mp_t *a) {
    if (!a->n || mp_top(a) < -1) return 0;
    const proven_i64 unit = -a->e;                                /* the mantissa bit of weight 1 */
    proven_i64 v = (proven_i64)(fm_get32(a->d, a->n, unit) & 0x7fffffffu);
    if (fm_getbit(a->d, a->n, unit - 1)) v++;
    return a->neg ? -v : v;
}

/* The magnitude b[0..len) * 2^e as its top 64 bits, the lowest one sticky, and their exponent. */
static void fm_to_m64(const u32 *b, int len, proven_i64 e, u64 *m, proven_i64 *me) {
    int top = len - 1;
    while (top >= 0 && b[top] == 0) top--;
    const proven_i64 tb = ((proven_i64)32) * top + 31 - fm_clz32(b[top]);
    const proven_i64 lsb = tb - 63;
    *m = ((u64)fm_get32(b, len, lsb + 32) << 32) | fm_get32(b, len, lsb);
    bool sticky = false;
    if (lsb > 0) {
        const proven_i64 full = lsb >> 5;                         /* limbs wholly below */
        for (proven_i64 j = 0; j < full && j < len && !sticky; j++) sticky = b[j] != 0;
        if (!sticky && (lsb & 31) && full < len) sticky = (b[full] & (((u32)1 << (lsb & 31)) - 1u)) != 0;
    }
    if (sticky) *m |= 1u;
    *me = e + lsb;
}

/* Whether every value within FM_G units of v's last place rounds to the same bits. */
static bool mp_round_test(const mp_t *v, bool b32, u64 *out) {
    u32 lo[MP_CAP + 1], hi[MP_CAP + 1];
    const int n = v->n;
    for (int i = 0; i < n; i++) lo[i] = hi[i] = v->d[i];
    lo[n] = hi[n] = 0;
    u64 c = FM_G;
    for (int i = 0; i <= n && c; i++) { c += hi[i]; hi[i] = (u32)c; c >>= 32; }
    u64 br = FM_G;
    for (int i = 0; i <= n && br; i++) {
        const u64 t = (u64)lo[i] - br;
        lo[i] = (u32)t;
        br = (t >> 63) & 1u;
    }
    u64 ml, mh;
    proven_i64 el, eh;
    fm_to_m64(lo, n + 1, v->e, &ml, &el);
    fm_to_m64(hi, n + 1, v->e, &mh, &eh);
    const u64 rl = proven_float_pack_(v->neg, el, ml, b32), rh = proven_float_pack_(v->neg, eh, mh, b32);
    if (rl != rh) return false;
    *out = rl;
    return true;
}

/* v rounded to nearest, without a test: the last resort after the largest precision. */
static u64 mp_round_nearest(const mp_t *v, bool b32) {
    u64 m;
    proven_i64 e;
    fm_to_m64(v->d, v->n, v->e, &m, &e);
    return proven_float_pack_(v->neg, e, m, b32);
}

// -----------------------------------------------------------------------------
// The functions on multiple-precision arguments
// -----------------------------------------------------------------------------

static void mp_exp_fast(mp_t *r, const mp_t *x, int m);
static void mp_log_fast(mp_t *r, const mp_t *x, int m);
static void mp_sincos_fast(mp_t *S, mp_t *C, const mp_t *r, int m);
static void mp_atan_fast(mp_t *out, const mp_t *a, const mp_t *b, int m);
#define FM_FAST(m) ((m) + 1 <= FM_TAB_LIMBS)    /* whether a precision of m limbs is the tables' */

/*
 * exp(x) for |x| < 2^11, at n limbs.
 * x = k ln2 + t: k from x / ln2 to the nearest, t by ln2 at n + 3 limbs (|t| <= ln2 / 2, its
 * absolute error under 2^-(32n + 80), which is what exp's relative error is). Then exp(t) =
 * exp(t / 2^S)^(2^S): a Taylor sum of the small argument at n + 1 limbs, its terms below
 * 2^-(32(n + 1) + 2) left out (the rest of the series is smaller than the last term kept), then
 * S squarings, each doubling the relative error and adding two units. Below 2^(S + 10) units of
 * the (n + 1)-limb result in all, which is under 2^-16 of a unit at n limbs.
 */
static void mp_exp(mp_t *r, const mp_t *x, int n) {
    if (FM_FAST(n)) { mp_exp_fast(r, x, n); return; }
    if (!x->n) { mp_one(r, n); return; }
    mp_t c, t, kk, sum, term;
    mp_const(&c, FM_INV_LN2, 2, FM_INV_LN2_EXP, 2);
    mp_mul(&t, x, &c, 3);
    const proven_i64 k = mp_round_long(&t);
    mp_const(&c, FM_LN2, FM_CONST_LIMBS, FM_LN2_EXP, n + 3);
    mp_set_u64(&kk, k < 0, (u64)(k < 0 ? -k : k), 0, 2);
    mp_mul(&kk, &c, &kk, n + 3);
    mp_sub(&t, x, &kk, n + 3);
    const int S = n <= 4 ? 6 : 10;
    const int m = n + 1;
    if (t.n) t.e -= S;
    mp_one(&sum, m);
    mp_copy(&term, &t, m);
    mp_add(&sum, &sum, &term, m);
    for (u32 j = 2; term.n; j++) {
        mp_mul(&term, &term, &t, m);
        mp_div_small(&term, &term, j, m);
        if (!term.n || mp_top(&term) < -(((proven_i64)32) * m + 2)) break;
        mp_add(&sum, &sum, &term, m);
    }
    for (int i = 0; i < S; i++) mp_mul(&sum, &sum, &sum, m);
    mp_copy(r, &sum, n);
    r->e += k;
}

/*
 * log(x) for an exact positive x of at most two limbs (a binary64 or binary32 value), at n
 * limbs. x = m 2^E with m in [sqrt(1/2), sqrt(2)), log x = E ln2 + log m, and the two do not
 * cancel (|E ln2| >= 0.69 > 0.35 >= |log m|). log m by Newton's iteration on exp,
 * y += m exp(-y) - 1, from a 19-bit series, doubling the bits each step, the last one twice.
 * The correction m exp(-y) - 1 has an absolute error of a few units at the step's precision,
 * which is relative to 1, not to log m: when E is 0 and m is near 1 the precision is raised by
 * the bits of |m - 1| below 1, so that the error stays relative to the result.
 */
static void mp_log(mp_t *r, const mp_t *x, int n) {
    if (FM_FAST(n)) { mp_log_fast(r, x, n); return; }
    proven_i64 E = mp_top(x);
    mp_t m = *x;
    m.e -= E;                                               /* [1, 2) */
    if (m.d[m.n - 1] > 0xb504f333u) { m.e -= 1; E += 1; }    /* above sqrt(2): halve */
    mp_t one, t, two, d, u, u2, a, b, y, ny, ey, c;
    mp_one(&one, 4);
    mp_sub(&t, &m, &one, 4);                                /* exact */
    if (!t.n) {
        if (!E) { mp_zero(r); return; }
        mp_zero(&y);
    } else {
        int extra = 0;
        if (!E && mp_top(&t) < 0) extra = (int)(-mp_top(&t));
        const int xl = (extra + 31) / 32;
        const int n2 = n + 1 + xl;
        /* u = t / (2 + t), y0 = 2u (1 + u^2/3 + u^4/5): |u| <= 0.172, within 2u^7/7 < 2^-19 |y|. */
        const int p0 = 2 + xl;
        mp_set_u64(&two, false, 2, 0, 2);
        mp_add(&d, &two, &t, p0);
        mp_div(&u, &t, &d, p0);
        mp_mul(&u2, &u, &u, p0);
        mp_div_small(&a, &u2, 5, p0);
        mp_mul(&a, &a, &u2, p0);
        mp_div_small(&b, &u2, 3, p0);
        mp_one(&y, p0);
        mp_add(&y, &y, &a, p0);
        mp_add(&y, &y, &b, p0);
        mp_mul(&y, &y, &u, p0);
        y.e += 1;
        int acc = 19;
        bool last = false;
        for (;;) {
            int p = xl + (2 * acc) / 32 + 2;
            if (p > n2) p = n2;
            ny = y;
            ny.neg = !ny.neg;
            mp_exp(&ey, &ny, p);
            mp_mul(&ey, &ey, &m, p);
            mp_one(&one, p);
            mp_sub(&ey, &ey, &one, p);
            mp_add(&y, &y, &ey, p);
            acc = 2 * acc;
            if (acc > 32 * (p - xl) - 8) acc = 32 * (p - xl) - 8;
            if (p == n2) {
                if (last) break;
                last = acc >= 32 * (n2 - xl) - 8;
            }
        }
    }
    if (E) {
        mp_const(&c, FM_LN2, FM_CONST_LIMBS, FM_LN2_EXP, n + 2);
        mp_mul_small(&c, &c, (u32)(E < 0 ? -E : E), n + 2);
        c.neg = E < 0;
        mp_add(&y, &y, &c, n + 2);
    }
    mp_copy(r, &y, n);
}

/*
 * sin and cos of |r| <= pi/4 + a little, at n limbs, by their Taylor series: alternating,
 * terms decreasing from the second, stopped below 2^-(32n + 2) of the sum, so the series' rest
 * is under one unit. Each term is the last times r^2 / (k (k + 1)), three operations; the sums
 * do not cancel (cos r >= 0.7, sin r / r >= 0.9). A few units per term at n limbs in all.
 */
static void mp_sincos(mp_t *S, mp_t *C, const mp_t *r, int n) {
    mp_t r2, term;
    if (!r->n) {
        if (S) mp_zero(S);
        if (C) mp_one(C, n);
        return;
    }
    mp_mul(&r2, r, r, n);
    r2.neg = true;                                          /* -r^2 */
    if (S) {
        mp_copy(S, r, n);
        mp_copy(&term, r, n);
        const proven_i64 stop = mp_top(r) - (((proven_i64)32) * n + 2);
        for (u32 k = 2; ; k += 2) {
            mp_mul(&term, &term, &r2, n);
            mp_div_small(&term, &term, k * (k + 1), n);
            if (!term.n || mp_top(&term) < stop) break;
            mp_add(S, S, &term, n);
        }
    }
    if (C) {
        mp_one(C, n);
        mp_one(&term, n);
        const proven_i64 stop = -(((proven_i64)32) * n + 2);
        for (u32 k = 1; ; k += 2) {
            mp_mul(&term, &term, &r2, n);
            mp_div_small(&term, &term, k * (k + 1), n);
            if (!term.n || mp_top(&term) < stop) break;
            mp_add(C, C, &term, n);
        }
    }
}

/*
 * Reduction for sin, cos and tan: x = (q + f) pi/2 with q an integer (only q mod 4 kept) and
 * |f| <= 1/2, so r = f pi/2 is in [-pi/4, pi/4]. Payne and Hanek's way: only the bits of 2/pi
 * that reach the fraction or the two bits of q mod 4 are multiplied, from the table of 2,304
 * fraction bits (enough for any binary64 exponent and the largest precision). The window is
 * widened until the fraction, however much it cancels, keeps 32(n + 1) + 40 bits above the
 * window's error. Below pi/4 nothing is reduced.
 */
static int mp_reduce(mp_t *r, u64 mant, int ex, bool neg, int n) {
    /* x = mant 2^ex, mant < 2^53 */
    {
        mp_t xa, q4;
        mp_set_u64(&xa, false, mant, ex, 2);
        mp_const(&q4, FM_PI_2, FM_CONST_LIMBS, FM_PI_2_EXP, 3);
        q4.e -= 1;                                          /* pi/4, truncated: an x at it is reduced, harmlessly */
        if (mp_cmp_abs(&xa, &q4) < 0) {
            mp_set_u64(r, neg, mant, ex, n);
            return 0;
        }
    }
    const proven_i64 i0 = ex - 1 > 1 ? ex - 1 : 1;               /* bits i < ex - 1 of 2/pi only add multiples of 4 */
    int wl = n + 7;                                         /* window limbs */
    for (;;) {
        if (wl > 40) wl = 40;
        proven_i64 avail = ((proven_i64)32) * FM_TWO_OVER_PI_LIMBS - (i0 - 1);
        if (((proven_i64)32) * wl > avail) wl = (int)(avail / 32);
        /* window bit k (from its LSB) is 2/pi's fraction bit i0 + 32 wl - 1 - k */
        u32 Wn[42], P[45];
        for (int j = 0; j < wl; j++) {
            /* limb j holds fraction bits [i0 + 32(wl - 1 - j), +32), the first of them its MSB */
            const proven_i64 first = i0 + ((proven_i64)32) * (wl - 1 - j);     /* 1-based fraction bit index */
            const proven_i64 off = first - 1;                     /* 0-based from the table's MSB */
            const proven_i64 li = off >> 5, bsh = off & 31;
            u32 v = li < FM_TWO_OVER_PI_LIMBS ? FM_TWO_OVER_PI[li] << bsh : 0;
            if (bsh && li + 1 < FM_TWO_OVER_PI_LIMBS) v |= FM_TWO_OVER_PI[li + 1] >> (32 - bsh);
            Wn[j] = v;
        }
        const u32 mm[2] = { (u32)mant, (u32)(mant >> 32) };
        for (int j = 0; j < wl + 2; j++) P[j] = 0;
        for (int a = 0; a < 2; a++) {
            u64 c = 0;
            for (int j = 0; j < wl; j++) { c += (u64)mm[a] * Wn[j] + P[a + j]; P[a + j] = (u32)c; c >>= 32; }
            P[a + wl] = (u32)c;
        }
        const int pl = wl + 2;
        /* P * 2^(ex - i0 - 32 wl + 1): the binary point is at bit sh of P */
        const proven_i64 sh = i0 + ((proven_i64)32) * wl - 1 - ex;
        int q = fm_getbit(P, pl, sh) | (fm_getbit(P, pl, sh + 1) << 1);
        const bool up = fm_getbit(P, pl, sh - 1) != 0;
        /* the fraction: bits below sh; if its top bit is set, f = frac - 1 (and q + 1) */
        u32 F[45];
        for (int j = 0; j < pl; j++) F[j] = 0;
        for (proven_i64 b = 0; b < sh; b += 32) {
            u32 v = fm_get32(P, pl, b);
            if (b + 32 > sh) v &= ((u32)1 << (sh - b)) - 1u;
            F[b >> 5] = v;
        }
        bool fneg = false;
        if (up) {
            /* 2^sh - frac */
            u64 br = 0;
            for (int j = 0; j < pl; j++) { const u64 tv = (u64)0 - F[j] - br; F[j] = (u32)tv; br = (tv >> 63) & 1u; }
            for (proven_i64 b = sh; b < ((proven_i64)32) * pl; b++) F[b >> 5] &= ~((u32)1 << (b & 31));
            fneg = true;
            q = (q + 1) & 3;
        }
        mp_t f;
        mp_set_buf(&f, F, pl, -sh, fneg, n + 2);
        /* the window's error is under 2^54 units of P's last bit (mant times the bits left out) */
        if (f.n && mp_top(&f) + sh >= 54 + ((proven_i64)32) * (n + 1) + 40) {
            mp_t c;
            mp_const(&c, FM_PI_2, FM_CONST_LIMBS, FM_PI_2_EXP, n + 2);
            mp_mul(r, &f, &c, n);
            if (neg) { r->neg = !r->neg; q = (4 - q) & 3; }
            return q;
        }
        if (wl == 40 || ((proven_i64)32) * wl >= avail) {
            /* cannot happen for binary64 arguments (the closest to a multiple of pi/2 cancels about 62 bits) */
            mp_t c;
            mp_const(&c, FM_PI_2, FM_CONST_LIMBS, FM_PI_2_EXP, n + 2);
            mp_mul(r, &f, &c, n);
            if (neg) { r->neg = !r->neg; q = (4 - q) & 3; }
            return q;
        }
        wl += 4;
    }
}

enum { FM_SIN, FM_COS, FM_TAN };

/* sin, cos or tan of x = mant 2^ex (with its sign), at n limbs. */
static void mp_trig(mp_t *out, int which, u64 mant, int ex, bool neg, int n) {
    mp_t r, S, C;
    const int m = n + 1;
    const int q = mp_reduce(&r, mant, ex, neg, m);
    if (which == FM_TAN) {
        mp_t t;
        if (FM_FAST(m)) mp_sincos_fast(&S, &C, &r, m); else mp_sincos(&S, &C, &r, m);
        if (q & 1) { mp_div(&t, &C, &S, m); t.neg = !t.neg; }
        else mp_div(&t, &S, &C, m);
        mp_copy(out, &t, n);
        return;
    }
    const bool use_cos = (which == FM_COS) != ((q & 1) != 0);
    if (FM_FAST(m)) mp_sincos_fast(use_cos ? (mp_t *)0 : &S, use_cos ? &C : (mp_t *)0, &r, m);
    else mp_sincos(use_cos ? (mp_t *)0 : &S, use_cos ? &C : (mp_t *)0, &r, m);
    mp_t *v = use_cos ? &C : &S;
    bool flip;
    if (which == FM_SIN) flip = q >= 2;
    else flip = q == 1 || q == 2;
    mp_copy(out, v, n);
    if (flip && out->n) out->neg = !out->neg;
}

/*
 * atan2(y, x) for finite nonzero x and y: a = |y|, b = |x|, swapped so that a <= b, then
 * t = atan(a / b) in [0, pi/4] by Newton's iteration on a cos t - b sin t = 0,
 * t += (a cos t - b sin t) / (b cos t + a sin t), from t0 = z / (1 + 0.28 z^2) (z = a / b,
 * within 0.005), doubling the bits each step, the last one twice. The numerator cancels, but
 * its error is relative to a and so to t: the iteration keeps t's relative error at a few
 * units. Then pi/2 - t if swapped, pi - that if x < 0 (neither cancels: t <= pi/4), and y's sign.
 */
static void mp_atan2(mp_t *out, const mp_t *yv, const mp_t *xv, int n) {
    mp_t a = *yv, b = *xv, z, t, num, den, S, C, s1, s2, c;
    a.neg = false;
    b.neg = false;
    const bool swap = mp_cmp_abs_gt(&a, &b);
    if (swap) { const mp_t tmp = a; a = b; b = tmp; }
    const int m = n + 2;
    if (FM_FAST(m)) {
        mp_atan_fast(&t, &a, &b, m);
        goto adjust;
    }
    mp_div(&z, &a, &b, 2);
    mp_mul(&t, &z, &z, 2);
    mp_mul_small(&t, &t, 9, 2);
    t.e -= 5;                                               /* 0.28125 z^2 */
    mp_one(&c, 2);
    mp_add(&t, &t, &c, 2);
    mp_div(&t, &z, &t, 2);
    int acc = 7;
    bool last = false;
    for (;;) {
        int p = (2 * acc) / 32 + 2;
        if (p > m) p = m;
        mp_sincos(&S, &C, &t, p);
        mp_mul(&s1, &a, &C, p);
        mp_mul(&s2, &b, &S, p);
        mp_sub(&num, &s1, &s2, p);
        mp_mul(&s1, &b, &C, p);
        mp_mul(&s2, &a, &S, p);
        mp_add(&den, &s1, &s2, p);
        mp_div(&num, &num, &den, p);
        mp_add(&t, &t, &num, p);
        acc = 2 * acc;
        if (acc > 32 * p - 8) acc = 32 * p - 8;
        if (p == m) {
            if (last) break;
            last = acc >= 32 * m - 8;
        }
    }
adjust:
    if (swap) {
        mp_const(&c, FM_PI_2, FM_CONST_LIMBS, FM_PI_2_EXP, m);
        mp_sub(&t, &c, &t, m);
    }
    if (xv->neg) {
        mp_const(&c, FM_PI_2, FM_CONST_LIMBS, FM_PI_2_EXP, m);
        c.e += 1;                                           /* pi */
        mp_sub(&t, &c, &t, m);
    }
    mp_copy(out, &t, n);
    if (yv->neg && out->n) out->neg = true;
}

/* |x|^y = exp(y log |x|) for exact finite nonzero x and y, |y log x| < 2^11, at n limbs. log at
 * n + 2 limbs makes y log x's absolute error under 2^-(32n + 49), which is exp's relative one. */
static void mp_pow_core(mp_t *out, const mp_t *x, const mp_t *y, int n) {
    mp_t L, z, ax = *x;
    ax.neg = false;
    mp_log(&L, &ax, n + 2);
    mp_mul(&z, &L, y, n + 2);
    mp_exp(out, &z, n);
}

// -----------------------------------------------------------------------------
// The first Ziv level: 192-bit tables and short series (at most FM_TAB_LIMBS limbs inside)
// -----------------------------------------------------------------------------

/*
 * At the first level each function reduces its argument by a table entry to below 2^-7 and
 * sums a short series by Horner's rule from tabulated coefficients: one multiplication and
 * one addition a term, a few units of error in all, inside FM_TAB_LIMBS limbs. Above it the
 * functions above take over, without tables, at any precision.
 */

static void mp_tab(mp_t *r, const fm_tab_t *t, int m) {
    if (t->d[FM_TAB_LIMBS - 1] == 0) { mp_zero(r); return; }
    mp_const(r, t->d, FM_TAB_LIMBS, t->e, m);
    r->neg = t->neg != 0;
}

/* The floor of a nonnegative a < 2^30. */
static proven_i64 mp_floor_long(const mp_t *a) {
    if (!a->n || mp_top(a) < 0) return 0;
    return (proven_i64)(fm_get32(a->d, a->n, -a->e) & 0x7fffffffu);
}

/* The terms a series on t needs at m limbs: the first left out, |t|^count |c_count|, under
 * 2^-(32m + 4) (c_count <= 1, the coefficients falling). */
static int fm_terms(const mp_t *t, int m) {
    if (!t->n) return 1;
    const proven_i64 tb = -(mp_top(t) + 1);                       /* |t| < 2^-tb */
    if (tb <= 0) return 64;
    int c = 1;                                              /* by addition: no division helper on small cores */
    for (proven_i64 bits = tb; bits < ((proven_i64)32) * m + 4 && c < 64; bits += tb) c++;
    return c + 1;
}

/* Fixed point for the series: a sign and a magnitude of W limbs, value = M / 2^(32W - 8).
 * The series' values are near 1 and their variables small, so an absolute error at that scale
 * is a relative one, and nothing is normalized or aligned. */
typedef struct { bool neg; u32 d[FM_TAB_LIMBS]; } fx_t;

static proven_i64 fx_frac(int W) { return ((proven_i64)32) * W - 8; }

static void fx_mul(fx_t *r, const fx_t *a, const fx_t *b, int W) {
    u32 P[2 * FM_TAB_LIMBS];
    fm_product(P, a->d, W, b->d, W);
    fm_place(r->d, W, P, 2 * W, -fx_frac(W));
    r->neg = a->neg != b->neg;
}

static void fx_add(fx_t *r, const fx_t *a, const fx_t *b, int W) {
    if (a->neg == b->neg) {
        u64 c = 0;
        for (int i = 0; i < W; i++) { c += (u64)a->d[i] + b->d[i]; r->d[i] = (u32)c; c >>= 32; }
        r->neg = a->neg;
        return;
    }
    int cmp = 0;
    for (int i = W - 1; i >= 0 && !cmp; i--) cmp = a->d[i] > b->d[i] ? 1 : a->d[i] < b->d[i] ? -1 : 0;
    const fx_t *x = cmp >= 0 ? a : b, *y = cmp >= 0 ? b : a;
    u64 br = 0;
    for (int i = 0; i < W; i++) { const u64 t = (u64)x->d[i] - y->d[i] - br; r->d[i] = (u32)t; br = (t >> 63) & 1u; }
    r->neg = x->neg;
}

/* acc = sum over q < count of (+-) cf[k0 + step q] t^q, by Horner's rule, the coefficients
 * from a fixed-point table (FM_TAB_LIMBS limbs, of which the top W are taken), at W limbs. */
static void mp_horner(mp_t *acc, const mp_t *t, const u32 (*cf)[FM_TAB_LIMBS], int k0, int step, int count, bool alt, int m) {
    const int W = m;
    fx_t x, a, c;
    x.neg = t->neg;
    if (t->n) fm_place(x.d, W, t->d, t->n, t->e + fx_frac(W)); else for (int i = 0; i < W; i++) x.d[i] = 0;
    int q = count - 1;
    for (int i = 0; i < W; i++) a.d[i] = cf[k0 + step * q][FM_TAB_LIMBS - W + i];
    a.neg = alt && (q & 1);
    for (q = count - 2; q >= 0; q--) {
        fx_mul(&a, &a, &x, W);
        for (int i = 0; i < W; i++) c.d[i] = cf[k0 + step * q][FM_TAB_LIMBS - W + i];
        c.neg = alt && (q & 1);
        fx_add(&a, &a, &c, W);
    }
    mp_set_buf(acc, a.d, W, -fx_frac(W), a.neg, m);
}

/* exp(x) for |x| < 2^11 at m <= FM_TAB_LIMBS - 1 limbs: x = (64k + j) ln2/64 + t, |t| <= ln2/128,
 * exp(x) = 2^k 2^(j/64) exp(t), exp(t) by its Taylor series. */
static void mp_exp_fast(mp_t *r, const mp_t *x, int m) {
    mp_t c, t, kk, p;
    if (!x->n) { mp_one(r, m); return; }
    mp_const(&c, FM_INV_LN2, 2, FM_INV_LN2_EXP, 2);
    mp_mul(&t, x, &c, 3);
    t.e += 6;
    const proven_i64 k64 = mp_round_long(&t);
    mp_const(&c, FM_LN2, FM_CONST_LIMBS, FM_LN2_EXP, m + 3);
    mp_set_u64(&kk, k64 < 0, (u64)(k64 < 0 ? -k64 : k64), -6, 2);
    mp_mul(&kk, &c, &kk, m + 3);
    mp_sub(&t, x, &kk, m + 3);
    const int mi = m + 1;
    int cnt = fm_terms(&t, mi);
    if (cnt > 31) cnt = 31;
    mp_horner(&p, &t, FM_INV_FACT_FX, 0, 1, cnt, false, mi);
    const int j = (int)(k64 & 63);
    const proven_i64 k = (k64 - j) / 64;
    mp_tab(&c, &FM_EXP2_64[j], mi);
    mp_mul(&p, &p, &c, mi);
    mp_copy(r, &p, m);
    r->e += k;
}

/* log(x) for an exact positive x of at most two limbs, at m <= FM_TAB_LIMBS - 1 limbs:
 * x = mm 2^E with mm in [0.75, 1.5); near 1 log1p(mm - 1) directly, else
 * log1p(mm R_j / 2^16 - 1) - log(R_j / 2^16), the argument below 2^-8 either way. The products
 * and differences before the series are exact. */
static void mp_log_fast(mp_t *r, const mp_t *x, int m) {
    proven_i64 E = mp_top(x);
    mp_t mm = *x, one, t, L0, c, p;
    mm.e -= E;                                              /* [1, 2) */
    if (mm.d[mm.n - 1] >= 0xc0000000u) { mm.e -= 1; E += 1; }  /* [0.75, 1.5) */
    const int mi = m + 1;
    mp_one(&one, 4);
    mp_sub(&t, &mm, &one, 4);
    bool tab = false;
    if (t.n && mp_top(&t) >= -8) {
        mp_t q;
        mp_set_u64(&q, false, 3, -2, 2);                    /* 0.75 */
        mp_sub(&q, &mm, &q, 4);
        q.e += 8;
        const proven_i64 j = mp_floor_long(&q);                  /* (mm - 0.75) 256, 0 .. 191 */
        mp_mul_small(&t, &mm, FM_LOG_R[j], 4);
        t.e -= 16;
        mp_sub(&t, &t, &one, 4);
        mp_tab(&L0, &FM_LOG_RL[j], mi);
        tab = true;
    }
    if (t.n) {
        int cnt = fm_terms(&t, mi) + 1;
        if (cnt > 46) cnt = 46;
        mp_horner(&p, &t, FM_INV_K_FX, 1, 1, cnt, true, mi);  /* 1 - t/2 + t^2/3 - ... */
        mp_mul(&p, &p, &t, mi);
    } else {
        mp_zero(&p);
    }
    if (tab) mp_add(&p, &p, &L0, mi);
    if (E) {
        mp_const(&c, FM_LN2, FM_CONST_LIMBS, FM_LN2_EXP, mi + 1);
        mp_mul_small(&c, &c, (u32)(E < 0 ? -E : E), mi + 1);
        c.neg = E < 0;
        mp_add(&p, &p, &c, mi);
    }
    mp_copy(r, &p, m);
}

/* sin and cos of |r| <= pi/4 + a little at m <= FM_TAB_LIMBS - 1 limbs: r = j/64 + d, |d| <= 1/128,
 * from sin(j/64), cos(j/64) and the series of sin d and cos d in d^2. */
static void mp_sincos_fast(mp_t *S, mp_t *C, const mp_t *r, int m) {
    const int mi = m + 1;
    if (!r->n) { if (S) mp_zero(S); if (C) mp_one(C, m); return; }
    mp_t q = *r, jj, d, d2, sd, cd, Sj, Cj, t1, t2;
    q.e += 6;
    const proven_i64 j = mp_round_long(&q);
    mp_set_u64(&jj, j < 0, (u64)(j < 0 ? -j : j), -6, 1);
    mp_sub(&d, r, &jj, mi);
    mp_mul(&d2, &d, &d, mi);
    int cnt = fm_terms(&d2, mi);
    if (cnt > 15) cnt = 15;
    mp_horner(&sd, &d2, FM_INV_FACT_FX, 1, 2, cnt, true, mi);
    mp_mul(&sd, &sd, &d, mi);
    mp_horner(&cd, &d2, FM_INV_FACT_FX, 0, 2, cnt, true, mi);
    if (j == 0) {
        if (S) mp_copy(S, &sd, m);
        if (C) mp_copy(C, &cd, m);
        return;
    }
    const proven_i64 aj = j < 0 ? -j : j;
    mp_tab(&Sj, &FM_SIN_64[aj], mi);
    if (j < 0) Sj.neg = true;
    mp_tab(&Cj, &FM_COS_64[aj], mi);
    if (S) {
        mp_mul(&t1, &Sj, &cd, mi);
        mp_mul(&t2, &Cj, &sd, mi);
        mp_add(&t1, &t1, &t2, mi);
        mp_copy(S, &t1, m);
    }
    if (C) {
        mp_mul(&t1, &Cj, &cd, mi);
        mp_mul(&t2, &Sj, &sd, mi);
        mp_sub(&t1, &t1, &t2, mi);
        mp_copy(C, &t1, m);
    }
}

/* atan(a / b) for 0 < a <= b at m <= FM_TAB_LIMBS - 1 limbs: z = a / b, j = round(64 z),
 * atan z = atan(j/64) + atan w, w = (z - j/64) / (1 + z j/64), |w| <= 2^-7. */
static void mp_atan_fast(mp_t *out, const mp_t *a, const mp_t *b, int m) {
    const int mi = m + 1;
    mp_t z, q, c, w, num, den, w2, p, A, one;
    mp_div(&z, a, b, mi);
    q = z;
    q.e += 6;
    const proven_i64 j = mp_round_long(&q);
    if (j == 0) {
        w = z;
    } else {
        mp_set_u64(&c, false, (u64)j, -6, 1);
        mp_sub(&num, &z, &c, mi);
        mp_mul(&den, &z, &c, mi);
        mp_one(&one, 1);
        mp_add(&den, &den, &one, mi);
        mp_div(&w, &num, &den, mi);
    }
    if (w.n) {
        mp_mul(&w2, &w, &w, mi);
        int cnt = fm_terms(&w2, mi) + 1;
        if (cnt > 23) cnt = 23;
        mp_horner(&p, &w2, FM_INV_K_FX, 1, 2, cnt, true, mi);   /* 1 - w^2/3 + w^4/5 - ... */
        mp_mul(&p, &p, &w, mi);
    } else {
        mp_zero(&p);
    }
    if (j) {
        mp_tab(&A, &FM_ATAN_64[j], mi);
        mp_add(&p, &p, &A, mi);
    }
    mp_copy(out, &p, m);
}

// -----------------------------------------------------------------------------
// Values of the formats
// -----------------------------------------------------------------------------

#define FMT_MANT(s) ((s) ? 23 : 52)
#define FMT_SIGNB(s) ((s) ? (u64)0x80000000u : (u64)0x8000000000000000u)
#define FMT_INFB(s) ((s) ? (u64)0x7f800000u : (u64)0x7ff0000000000000u)
#define FMT_QUIETB(s) ((s) ? (u64)0x00400000u : (u64)0x0008000000000000u)
#define FMT_NANB(s) ((s) ? (u64)0x7fc00000u : (u64)0x7ff8000000000000u)
#define FMT_ONEB(s) ((s) ? (u64)0x3f800000u : (u64)0x3ff0000000000000u)
#define FMT_TWOB(s) ((s) ? (u64)0x40000000u : (u64)0x4000000000000000u)

enum { FC_ZERO, FC_FIN, FC_INF, FC_NAN };

typedef struct {
    int cls;
    bool neg;
    u64 mant;                          /* with the hidden bit; value = mant * 2^ex */
    int ex;
} fm_val;

static fm_val fm_dec(u64 u, bool s) {
    const int mb = FMT_MANT(s), emax = s ? 255 : 2047, bias = s ? 127 : 1023;
    fm_val v = { FC_FIN, (u & FMT_SIGNB(s)) != 0, 0, 0 };
    const u64 frac = u & (((u64)1 << mb) - 1);
    int be = (int)((u >> mb) & (u64)emax);
    if (be == emax) { v.cls = frac ? FC_NAN : FC_INF; return v; }
    if (be == 0) {
        if (!frac) { v.cls = FC_ZERO; return v; }
        be = 1;
        v.mant = frac;
    } else {
        v.mant = frac | ((u64)1 << mb);
    }
    v.ex = be - bias - mb;
    return v;
}

static void fm_mp_of(mp_t *r, const fm_val *v, int n) { mp_set_u64(r, v->neg, v->mant, v->ex, n); }

/* The Ziv levels: limbs tried in turn. */
static int fm_level(bool s, int i) {
    static const int b64[4] = { 3, 6, 12, 24 }, b32[4] = { 2, 4, 8, 12 };
    return s ? b32[i] : b64[i];
}
#define FM_LEVELS 4

// -----------------------------------------------------------------------------
// The functions on the bits of either format
// -----------------------------------------------------------------------------

static u64 fm_exp(u64 u, bool s) {
    const fm_val v = fm_dec(u, s);
    if (v.cls == FC_NAN) return u | FMT_QUIETB(s);
    if (v.cls == FC_INF) return v.neg ? 0 : u;
    if (v.cls == FC_ZERO) return FMT_ONEB(s);
    /* beyond 2^11 the result is surely infinite or below half the smallest subnormal */
    {
        mp_t t;
        fm_mp_of(&t, &v, 2);
        if (mp_top(&t) >= 11) return v.neg ? 0 : FMT_INFB(s);
    }
    mp_t x, r;
    u64 out = 0;
    for (int i = 0; i < FM_LEVELS; i++) {
        const int n = fm_level(s, i);
        fm_mp_of(&x, &v, 2);
        mp_exp(&r, &x, n);
        if (mp_round_test(&r, s, &out)) return out;
    }
    return mp_round_nearest(&r, s);
}

static u64 fm_log(u64 u, bool s) {
    const fm_val v = fm_dec(u, s);
    if (v.cls == FC_NAN) return u | FMT_QUIETB(s);
    if (v.cls == FC_ZERO) return FMT_SIGNB(s) | FMT_INFB(s);
    if (v.neg) return FMT_NANB(s);
    if (v.cls == FC_INF) return u;
    if (u == FMT_ONEB(s)) return 0;
    mp_t x, r;
    u64 out = 0;
    for (int i = 0; i < FM_LEVELS; i++) {
        const int n = fm_level(s, i);
        fm_mp_of(&x, &v, 2);
        mp_log(&r, &x, n);
        if (mp_round_test(&r, s, &out)) return out;
    }
    return mp_round_nearest(&r, s);
}

static u64 fm_trig(u64 u, bool s, int which) {
    const fm_val v = fm_dec(u, s);
    if (v.cls == FC_NAN) return u | FMT_QUIETB(s);
    if (v.cls == FC_INF) return FMT_NANB(s);
    if (v.cls == FC_ZERO) return which == FM_COS ? FMT_ONEB(s) : u;
    mp_t r;
    u64 out = 0;
    for (int i = 0; i < FM_LEVELS; i++) {
        const int n = fm_level(s, i);
        mp_trig(&r, which, v.mant, v.ex, v.neg, n);
        if (mp_round_test(&r, s, &out)) return out;
    }
    return mp_round_nearest(&r, s);
}

/* k * pi/4 (k = 1, 2, 3, 4) rounded, with a sign. */
static u64 fm_pi_mult(int k, bool neg, bool s) {
    mp_t c, r;
    mp_const(&c, FM_PI_2, FM_CONST_LIMBS, FM_PI_2_EXP, 8);
    mp_mul_small(&r, &c, (u32)k, 8);
    r.e -= 1;
    r.neg = neg;
    u64 out = 0;
    if (mp_round_test(&r, s, &out)) return out;
    return mp_round_nearest(&r, s);
}

static u64 fm_atan2(u64 yb, u64 xb, bool s) {
    const fm_val y = fm_dec(yb, s), x = fm_dec(xb, s);
    if (y.cls == FC_NAN) return yb | FMT_QUIETB(s);
    if (x.cls == FC_NAN) return xb | FMT_QUIETB(s);
    if (y.cls == FC_ZERO) {
        if (!x.neg) return yb;                              /* +-0 for x = +0 or x > 0 */
        return fm_pi_mult(4, y.neg, s);                     /* +-pi for x = -0 or x < 0 */
    }
    if (y.cls == FC_INF) {
        if (x.cls == FC_INF) return fm_pi_mult(x.neg ? 3 : 1, y.neg, s);
        return fm_pi_mult(2, y.neg, s);
    }
    if (x.cls == FC_ZERO) return fm_pi_mult(2, y.neg, s);
    if (x.cls == FC_INF) return x.neg ? fm_pi_mult(4, y.neg, s) : (y.neg ? FMT_SIGNB(s) : 0);
    /*
     * x > 0 and |y/x| below 2^-100: atan2 is q (1 - q^2/3 + ...), q = y/x, below q by less
     * than 2^-200 of it - for a subnormal result less than the largest Ziv level resolves. When q is exactly halfway between two
     * values (it can be: y/x is rational, and a subnormal result has few bits), the loop never
     * decides and its last rounding may go up (pinax_lang's report: y = 0x0.000000ec6656bp-1022,
     * x = 10, q exactly 24788311.5 units of 2^-1074). Decided with integers instead: q rounded
     * once is the answer, except when q is the midpoint just below that rounding - ties to even
     * went up - and the answer is the value below. q cannot lie nearer a midpoint than about
     * 2^-106 of itself without being on it (its denominator is below 2^53), far above
     * q^2/3.
     */
    if (!x.neg) {
        mp_t yv, xv;
        mp_set_u64(&yv, false, y.mant, y.ex, 2);
        mp_set_u64(&xv, false, x.mant, x.ex, 2);
        const proven_i64 ty = mp_top(&yv), tx = mp_top(&xv);
        if (ty - tx < -101) {
            const u64 sb = FMT_SIGNB(s);
            u64 d = s ? proven_float32_to_bits(proven_float32_div(proven_float32_from_bits((proven_u32)(yb & ~sb)), proven_float32_from_bits((proven_u32)(xb & ~sb))))
                      : proven_float_to_bits(proven_float_div(proven_float_from_bits(yb & ~sb), proven_float_from_bits(xb & ~sb)));
            if (d) {
                /* the midpoint of d - 1 and d, times |x|, against |y|, exactly */
                const fm_val lo = fm_dec(d - 1, s), hi = fm_dec(d, s);
                mp_t a1, a2, m, prod, ay;
                if (lo.cls == FC_ZERO) mp_zero(&a1); else mp_set_u64(&a1, false, lo.mant, lo.ex, 2);
                mp_set_u64(&a2, false, hi.mant, hi.ex, 2);
                mp_add(&m, &a1, &a2, 3);
                if (m.n) m.e -= 1;
                mp_set_u64(&prod, false, x.mant, x.ex, 2);
                mp_mul(&prod, &m, &prod, 6);
                mp_set_u64(&ay, false, y.mant, y.ex, 2);
                if (mp_cmp_abs(&prod, &ay) == 0) d -= 1;
            }
            return (y.neg ? sb : 0) | d;
        }
    }
    mp_t ym, xm, r;
    u64 out = 0;
    for (int i = 0; i < FM_LEVELS; i++) {
        const int n = fm_level(s, i);
        fm_mp_of(&ym, &y, 2);
        fm_mp_of(&xm, &x, 2);
        mp_atan2(&r, &ym, &xm, n);
        if (mp_round_test(&r, s, &out)) return out;
    }
    return mp_round_nearest(&r, s);
}

/* mant made odd: value = m * 2^e. */
static void fm_odd(u64 mant, int ex, u64 *m, int *e) {
    while (!(mant & 1u)) { mant >>= 1; ex++; }
    *m = mant;
    *e = ex;
}

/* m^k * 2^e exactly (m < 2^53, k <= 64), rounded once into the format. */
static u64 fm_exact_power(bool neg, u64 m, unsigned k, proven_i64 e, bool s) {
    u32 acc[120];
    int len = 1;
    acc[0] = 1;
    const u32 m0 = (u32)m, m1 = (u32)(m >> 32);
    for (unsigned i = 0; i < k; i++) {
        u32 nxt[121];
        for (int j = 0; j <= len + 1; j++) nxt[j] = 0;
        for (int j = 0; j < len; j++) {
            u64 c = (u64)acc[j] * m0 + nxt[j];
            nxt[j] = (u32)c;
            u64 c2 = (u64)acc[j] * m1 + nxt[j + 1] + (c >> 32);
            nxt[j + 1] = (u32)c2;
            u64 c3 = nxt[j + 2] + (c2 >> 32);
            nxt[j + 2] = (u32)c3;
        }
        len += 2;
        while (len > 1 && nxt[len - 1] == 0) len--;
        for (int j = 0; j < len; j++) acc[j] = nxt[j];
    }
    u64 mm;
    proven_i64 me;
    fm_to_m64(acc, len, e, &mm, &me);
    return proven_float_pack_(neg, me, mm, s);
}

/* The integer 2^k-th root of v if v is a perfect 2^k-th power, else 0. */
static u64 fm_root2k(u64 v, int k) {
    for (int i = 0; i < k; i++) {
        u64 lo = 0, hi = (u64)1 << 32;
        while (hi - lo > 1) {
            const u64 mid = (lo + hi) >> 1;
            if (mid * mid <= v) lo = mid; else hi = mid;
        }
        if (lo * lo != v) return 0;
        v = lo;
    }
    return v;
}

static u64 fm_pow(u64 xb, u64 yb, bool s) {
    const fm_val x = fm_dec(xb, s), y = fm_dec(yb, s);
    const u64 one = FMT_ONEB(s), sb = FMT_SIGNB(s), inf = FMT_INFB(s);
    /* pow(x, +-0) = 1 and pow(+1, y) = 1 even for a quiet NaN; a signalling NaN gives itself,
     * quieted (IEEE 754-2019 9.2.1), as the FPU path does */
    const bool xsig = x.cls == FC_NAN && !(xb & FMT_QUIETB(s)), ysig = y.cls == FC_NAN && !(yb & FMT_QUIETB(s));
    if (y.cls == FC_ZERO && !xsig) return one;
    if (xb == one && !ysig) return one;
    if (x.cls == FC_NAN) return xb | FMT_QUIETB(s);
    if (y.cls == FC_NAN) return yb | FMT_QUIETB(s);
    /* y's integer class: y = ym 2^ye with ym odd */
    bool yint = false, yodd = false;
    u64 ym = 0;
    int ye = 0;
    if (y.cls == FC_FIN) {
        fm_odd(y.mant, y.ex, &ym, &ye);
        yint = ye >= 0;
        yodd = ye == 0;
    }
    if (y.cls == FC_INF) {
        if (xb == (one | sb)) return one;
        const bool below1 = x.cls == FC_ZERO || (x.cls == FC_FIN && (xb & ~sb) < one);
        if (below1) return y.neg ? inf : 0;
        return y.neg ? 0 : inf;
    }
    if (x.cls == FC_ZERO) {
        if (yodd) return y.neg ? (xb & sb) | inf : xb;
        return y.neg ? inf : 0;
    }
    if (x.cls == FC_INF) {
        const u64 sign = (x.neg && yodd) ? sb : 0;
        return sign | (y.neg ? 0 : inf);
    }
    if (x.neg && !yint) return FMT_NANB(s);
    const bool rneg = x.neg && yodd;
    /* Exact and halfway results, found by integers. */
    u64 xm;
    int xe;
    fm_odd(x.mant, x.ex, &xm, &xe);
    if (xm == 1) {
        /* x = 2^xe: 2^(xe y), exact when xe y is an integer */
        const proven_i64 double_lim = 4000;
        if (ye >= 0) {
            if (ye > 20 || (u64)(xe < 0 ? -xe : xe) * ym > (u64)double_lim) {
                if (xe == 0) return rneg ? sb | one : one;
                const bool big = (xe > 0) != y.neg;
                return (rneg ? sb : 0) | (big ? inf : 0);
            }
            const proven_i64 N = (proven_i64)xe * (proven_i64)ym * (((proven_i64)1) << ye) * (y.neg ? -1 : 1);
            if (N > double_lim || N < -double_lim) return (rneg ? sb : 0) | (N > 0 ? inf : 0);
            return proven_float_pack_(rneg, N, 1, s);
        }
        const int k = -ye;
        /* divisibility and quotient by masks and shifts: no division helper on small cores */
        if (k <= 20 && ym <= 1000000 && ((proven_i64)xe & ((((proven_i64)1) << k) - 1)) == 0) {
            const proven_i64 N = ((proven_i64)xe >> k) * (proven_i64)ym * (y.neg ? -1 : 1);   /* |N| < 2^31 */
            if (N <= double_lim && N >= -double_lim) return proven_float_pack_(rneg, N, 1, s);
        }
    } else if (!y.neg && ym <= 64) {
        if (ye >= 0 && ye <= 6 && (ym << ye) <= 64)
            return fm_exact_power(rneg, xm, (unsigned)(ym << ye), (proven_i64)xe * (proven_i64)(ym << ye), s);
        if (ye < 0 && ye >= -5 && ((proven_i64)xe & ((((proven_i64)1) << -ye) - 1)) == 0) {
            const u64 w = fm_root2k(xm, -ye);
            if (w) return fm_exact_power(rneg, w, (unsigned)ym, ((proven_i64)xe >> -ye) * (proven_i64)ym, s);
        }
    }
    mp_t xv, yv, L, z, r;
    /* the size of y log x, to two limbs: beyond 2^11 the result is surely infinite or zero */
    fm_mp_of(&xv, &x, 2);
    fm_mp_of(&yv, &y, 2);
    xv.neg = false;
    mp_log(&L, &xv, 2);
    mp_mul(&z, &L, &yv, 2);
    if (z.n && mp_top(&z) >= 11) return (rneg ? sb : 0) | (z.neg ? 0 : inf);
    u64 out = 0;
    for (int i = 0; i < FM_LEVELS; i++) {
        const int n = fm_level(s, i);
        mp_pow_core(&r, &xv, &yv, n);
        r.neg = rneg;
        if (mp_round_test(&r, s, &out)) return out;
    }
    return mp_round_nearest(&r, s);
}

// -----------------------------------------------------------------------------
// RFC-0058: exp2, exp10, expm1, log2, log10, log1p, cbrt, hypot, asin, acos, atan and the
// hyperbolic functions and their inverses, on the functions above
// -----------------------------------------------------------------------------

/*
 * a^(1/k) for a > 0 and k = 2 or 3, at n limbs. y = a^(-1/k) by Newton's iteration
 * y += y (1 - a y^k) / k, which needs no division, from a start of 20 bits or more (the integer
 * root of a's top bits), doubling the bits each step, less two, to 32(n + 1) - 8; then
 * a^(1/k) = a y^(k - 1). Each step corrects the errors of the one before, so what is left is a
 * few units of the last step's arithmetic, at n + 1 limbs.
 */
static void mp_root(mp_t *r, const mp_t *a, int k, int n) {
    const proven_i64 E = mp_top(a), B = 12288;              /* B: a multiple of 2 and 3 above any |E| here */
    const proven_i64 Q = (proven_i64)fm_udiv((u32)(E + B), (u32)k);
    const proven_i64 Ek = Q * k - B;                        /* a = M 2^Ek, M in [1, 2^k) */
    const proven_i64 pos = Ek - 60 - a->e;                  /* N = floor(M 2^60) < 2^63 */
    const u64 N = ((u64)fm_get32(a->d, a->n, pos + 32) << 32) | fm_get32(a->d, a->n, pos);
    u64 lo = 1, hi = k == 2 ? (u64)1 << 32 : (u64)1 << 21;  /* q = floor(N^(1/k)), 30 or 20 bits */
    while (hi - lo > 1) {
        const u64 mid = (lo + hi) >> 1;
        const u64 p = k == 2 ? mid * mid : mid * mid * mid;
        if (p <= N) lo = mid; else hi = mid;
    }
    mp_t g, y, t, one;
    mp_set_u64(&g, false, lo, (k == 2 ? -30 : -20) + Q - B / k, 2);    /* a^(1/k), within 2^-19 */
    mp_recip(&y, &g, 2);
    int acc = 18;
    const int target = n + 1;
    for (;;) {
        int p = (2 * acc) / 32 + 2;
        if (p > target) p = target;
        mp_mul(&t, &y, &y, p + 1);
        if (k == 3) mp_mul(&t, &t, &y, p + 1);
        mp_mul(&t, &t, a, p + 1);
        mp_one(&one, 1);
        mp_sub(&t, &one, &t, p + 1);
        mp_mul(&t, &t, &y, p + 1);
        if (k == 2) { if (t.n) t.e -= 1; }
        else mp_div_small(&t, &t, 3, p + 1);
        mp_add(&y, &y, &t, p + 1);
        acc = 2 * acc - 2;
        if (acc > 32 * p - 8) acc = 32 * p - 8;
        if (acc >= 32 * target - 8) break;
    }
    mp_mul(&t, a, &y, target);
    if (k == 3) mp_mul(&t, &t, &y, target);
    mp_copy(r, &t, n);
}

/*
 * atanh(u) = u + u^3/3 + u^5/5 + ... for |u| <= 1/3, at n limbs: every term of u's sign, so the
 * sum does not cancel; stopped when u^(2j+1) falls below 2^-(32(n + 1) + 4) of u, the rest being
 * under 9/8 of that. Each term a few units at n + 1 limbs.
 */
static void mp_atanh_series(mp_t *r, const mp_t *u, int n) {
    if (!u->n) { mp_zero(r); return; }
    const int m = n + 1;
    mp_t u2, pw, term, sum;
    mp_mul(&u2, u, u, m);
    mp_copy(&pw, u, m);
    mp_copy(&sum, u, m);
    const proven_i64 stop = mp_top(u) - (((proven_i64)32) * m + 4);
    for (u32 j = 3; ; j += 2) {
        mp_mul(&pw, &pw, &u2, m);
        if (!pw.n || mp_top(&pw) < stop) break;
        mp_div_small(&term, &pw, j, m);
        mp_add(&sum, &sum, &term, m);
    }
    mp_copy(r, &sum, n);
}

static void mp_log_any(mp_t *r, const mp_t *x, int n);

/*
 * log(1 + t) for t > -1, at n limbs, its error relative to the result's for t >= -1/2 (the
 * functions below give t no closer to -1 than that unless it is exact). |t| < 1/2:
 * 2 atanh(t / (2 + t)), |t / (2 + t)| <= 1/3; else log(1 + t), which is at least 0.4 in
 * magnitude, 1 + t to n + 3 limbs.
 */
static void mp_log1p(mp_t *r, const mp_t *t, int n) {
    if (!t->n) { mp_zero(r); return; }
    mp_t a, b;
    if (mp_top(t) < -1) {
        mp_set_u64(&a, false, 2, 0, 1);
        mp_add(&b, &a, t, n + 2);
        mp_div(&a, t, &b, n + 2);
        mp_atanh_series(&b, &a, n + 1);
        if (b.n) b.e += 1;
        mp_copy(r, &b, n);
        return;
    }
    mp_one(&a, 1);
    mp_add(&b, &a, t, n + 3);
    mp_log_any(r, &b, n);
}

/*
 * log(x) for any positive x whose log is at least 0.3 in magnitude, at n limbs: x = h + d with
 * h its top two limbs (exact, for mp_log) and 0 <= d < 2^-63 h; log x = log h + log1p(d / h).
 * The error is then relative to the result.
 */
static void mp_log_any(mp_t *r, const mp_t *x, int n) {
    if (x->n <= 2) { mp_log(r, x, n); return; }
    mp_t h, d, q, L, s;
    mp_copy(&h, x, 2);
    mp_sub(&d, x, &h, n + 2);
    mp_log(&L, &h, n + 1);
    if (d.n) {
        mp_div(&q, &d, &h, n + 1);
        mp_log1p(&s, &q, n + 1);
        mp_add(&L, &L, &s, n + 1);
    }
    mp_copy(r, &L, n);
}

/*
 * exp(x) - 1 for |x| < 2^11, at n limbs, its error relative to the result's. |x| >= 1/2:
 * exp(x) at n + 1 limbs less 1, which is at least 0.39 in magnitude. |x| < 1/2: t = x / 2^S
 * below 2^-8, the series t + t^2/2! + ... (no cancellation: |t| is small), then S times
 * u = u (u + 2), expm1(2t) from expm1(t): each multiplies the relative error by
 * (2u + 2) / (u + 2) <= 4/3 and adds two units, at n + 1 limbs.
 */
static void mp_expm1(mp_t *r, const mp_t *x, int n) {
    if (!x->n) { mp_zero(r); return; }
    mp_t u, t, term, w;
    if (mp_top(x) >= -1) {
        mp_exp(&u, x, n + 1);
        mp_one(&w, 1);
        mp_sub(&u, &u, &w, n + 1);
        mp_copy(r, &u, n);
        return;
    }
    const int m = n + 1;
    int S = (int)(mp_top(x) + 9);
    if (S < 0) S = 0;
    mp_copy(&t, x, m);
    t.e -= S;
    mp_copy(&u, &t, m);
    mp_copy(&term, &t, m);
    const proven_i64 stop = mp_top(&t) - (((proven_i64)32) * m + 4);
    for (u32 j = 2; ; j++) {
        mp_mul(&term, &term, &t, m);
        mp_div_small(&term, &term, j, m);
        if (!term.n || mp_top(&term) < stop) break;
        mp_add(&u, &u, &term, m);
    }
    mp_set_u64(&t, false, 2, 0, 1);
    for (int i = 0; i < S; i++) {
        mp_add(&w, &u, &t, m);
        mp_mul(&u, &u, &w, m);
    }
    mp_copy(r, &u, n);
}

/*
 * erf(x) for an exact x > 0 of at most two limbs, at n limbs:
 * (2 / sqrt(pi)) x exp(-x^2) sum_k (2x^2)^k / (1 3 5 ... (2k + 1)). Every term is positive, so
 * the sum does not cancel and its error is relative; the terms grow while 2k + 3 < 2x^2 and
 * then fall, and once 2k + 3 >= 4x^2 each is below half the one before, so the rest is below
 * the last term added: it stops when a term is below 2^-(32(n + 1) + 4) of the sum, past that
 * point. x^2 is exact (four limbs), each step a few units at n + 1 limbs (the terms
 * add a unit each: a few hundred at most, still far below one unit at n limbs).
 */
static void mp_erf_pos(mp_t *r, const mp_t *x, int n) {
    const int m = n + 1;
    mp_t q, term, sum, t, c;
    mp_mul(&q, x, x, 4);
    q.e += 1;                                               /* 2x^2, exact */
    const proven_i64 room = ((proven_i64)32) * m + 4;
    mp_one(&sum, m);
    mp_one(&term, m);
    for (u32 j = 3; j < 65535; j += 2) {                    /* j = 2k + 3 */
        mp_mul(&term, &term, &q, m);
        mp_div_small(&term, &term, j, m);
        if (!term.n) break;
        mp_add(&sum, &sum, &term, m);
        /* past the largest term: j >= 2 (2x^2), i.e. j / 2 >= q */
        if (mp_top(&term) < mp_top(&sum) - room) {
            mp_set_u64(&t, false, j, -1, 2);
            if (mp_cmp_abs(&t, &q) >= 0) break;
        }
    }
    mp_copy(&t, &q, 4);
    t.e -= 1;
    t.neg = true;                                           /* -x^2 */
    mp_exp(&c, &t, m);
    mp_mul(&sum, &sum, &c, m);
    mp_mul(&sum, &sum, x, m);
    mp_const(&c, FM_2_SQRTPI, FM_CONST_LIMBS, FM_2_SQRTPI_EXP, m);
    mp_mul(&sum, &sum, &c, m);
    mp_copy(r, &sum, n);
}

/*
 * erfc(x) for an exact x >= 4 of at most two limbs, at n limbs: exp(-x^2) / (sqrt(pi) T), T the
 * continued fraction x + (1/2) / (x + 1 / (x + (3/2) / (x + ...))), its partial numerators k/2.
 * Its convergents A_k / B_k come from A_k = x A_(k-1) + (k/2) A_(k-2) and the same for B (A_-1 = 1,
 * A_0 = x, B_-1 = 0, B_0 = 1): sums of positive terms, so they do not cancel either, and each
 * step adds a few units of relative error at m = n + 1 limbs. All its terms being positive, T lies
 * between any two successive convergents, so it is within
 * |A_k / B_k - A_(k-1) / B_(k-1)| = (1/2 ... k/2) / (B_k B_(k-1)) of A_k / B_k; it stops when
 * that is below 2^-(32m + 4) of x <= T.
 */
static void mp_erfc_cf(mp_t *r, const mp_t *x, int n) {
    const int m = n + 1;
    mp_t a0, a1, b0, b1, ta, tb, P, t, c;
    mp_one(&a0, m);                                         /* A_(k-2), A_(k-1) */
    mp_copy(&a1, x, m);
    mp_zero(&b0);
    mp_one(&b1, m);
    mp_one(&P, m);
    const proven_i64 stop = mp_top(x) - (((proven_i64)32) * m + 4);
    for (u32 k = 1; k < 1000000; k++) {
        mp_mul(&ta, &a1, x, m);
        mp_mul_small(&t, &a0, k, m);
        if (t.n) t.e -= 1;
        mp_add(&ta, &ta, &t, m);
        mp_mul(&tb, &b1, x, m);
        mp_mul_small(&t, &b0, k, m);
        if (t.n) t.e -= 1;
        mp_add(&tb, &tb, &t, m);
        mp_mul_small(&P, &P, k, m);
        if (P.n) P.e -= 1;
        /* P / (B_k B_(k-1)) < 2^(top P + 1 - top B_k - top B_(k-1)) */
        const bool done = mp_top(&P) + 1 - mp_top(&tb) - mp_top(&b1) < stop;
        a0 = a1; a1 = ta; b0 = b1; b1 = tb;
        if (done) break;
    }
    mp_mul(&t, x, x, 4);
    t.neg = true;
    mp_exp(&c, &t, m);                                      /* exp(-x^2) */
    mp_mul(&c, &c, &b1, m);
    mp_div(&c, &c, &a1, m);
    mp_const(&t, FM_2_SQRTPI, FM_CONST_LIMBS, FM_2_SQRTPI_EXP, m);
    mp_mul(&c, &c, &t, m);
    if (c.n) c.e -= 1;                                      /* 1 / sqrt(pi) = (2 / sqrt(pi)) / 2 */
    mp_copy(r, &c, n);
}

/* erf(x) for an exact x > 0 of at most two limbs, at n limbs: the series below 4; from 4 on,
 * 1 - erfc(x) by the continued fraction, which takes fewer terms there (erfc(4) < 2^-25, so the
 * result is above 1/2 and the subtraction does not cancel). */
static void mp_erf(mp_t *r, const mp_t *x, int n) {
    mp_t t, one;
    mp_set_u64(&t, false, 4, 0, 1);
    if (mp_cmp_abs(x, &t) < 0) { mp_erf_pos(r, x, n); return; }
    mp_erfc_cf(&t, x, n);
    mp_one(&one, 1);
    mp_sub(r, &one, &t, n);
}

/* erfc(x) for an exact finite x other than 0, at n limbs: 1 + erf|x| below 0 (at least 1, no
 * cancellation), 1 - erf x up to 4 (at least erfc(4) > 2^-26: one limb more covers what the
 * subtraction cancels), the continued fraction above. */
static void mp_erfc(mp_t *r, const mp_t *x, int n) {
    mp_t ax = *x, t, one;
    ax.neg = false;
    mp_set_u64(&t, false, 4, 0, 1);
    if (!x->neg && mp_cmp_abs(&ax, &t) >= 0) { mp_erfc_cf(r, &ax, n); return; }
    mp_erf_pos(&t, &ax, n + 1);
    mp_one(&one, 1);
    if (x->neg) mp_add(r, &one, &t, n);
    else mp_sub(r, &one, &t, n);
}

/*
 * log Gamma(z) for an exact or rounded z >= X0 (FM_STIRLING_X0_LOG2 for m), at m limbs, by
 * Stirling's series: (z - 1/2) log z - z + log(2 pi) / 2 + sum_j c_j z^-(2j - 1), c_j =
 * B_2j / (2j (2j - 1)). For real z > 0 the rest of the series is below its first term left out;
 * the table is made so that a term falls below 2^-(32m + 8) within FM_STIRLING_J of them while
 * the terms still fall (j < pi z), and the sum stops at the first below 2^-(32m + 6). The sum is
 * above 2^6 (z >= 32), so that is under 2^-(32m + 12) of it; the rest is a few units a term at m
 * limbs (log z of a z of at least 32 is relative): under 2^7 units, the callers working at a
 * limb or more past their result's.
 */
static void mp_stirling(mp_t *r, const mp_t *z, int m) {
    const int w = m;
    mp_t L, t, p, q, c, sum;
    mp_log_any(&L, z, w);
    mp_set_u64(&t, false, 1, -1, 1);
    mp_sub(&t, z, &t, w + 1);                               /* z - 1/2 */
    mp_mul(&sum, &t, &L, w);
    mp_sub(&sum, &sum, z, w);
    mp_const(&c, FM_HALF_LN_2PI, FM_CONST_LIMBS, FM_HALF_LN_2PI_EXP, w);
    mp_add(&sum, &sum, &c, w);
    mp_recip(&p, z, w);                                     /* z^-1, then z^-3, ... */
    mp_mul(&q, &p, &p, w);
    const proven_i64 stop = -(((proven_i64)32) * m + 6);
    for (int j = 0; j < FM_STIRLING_J; j++) {
        mp_const(&c, FM_STIRLING[j].d, FM_CONST_LIMBS, FM_STIRLING[j].e, w);
        c.neg = FM_STIRLING[j].neg != 0;
        mp_mul(&t, &c, &p, w);
        mp_add(&sum, &sum, &t, w);
        if (!t.n || mp_top(&t) < stop) break;
        mp_mul(&p, &p, &q, w);
    }
    mp_copy(r, &sum, m);
}

/*
 * For a z > 0 (exact, or rounded at m + 2 limbs): A = log Gamma(z + k) by Stirling's series and
 * B = log(z (z + 1) ... (z + k - 1)), k the shift that takes z to X0 (none, and B = 0, from X0
 * on), so log Gamma(z) = A - B. Each is within a few units at m limbs; their difference may
 * cancel (near 1 and 2), which the callers measure. The factors are rounded at m + 2 limbs, which
 * is relative: they are at least z.
 */
static void mp_lgamma_parts(mp_t *A, mp_t *B, const mp_t *z, int m) {
    const int lg = FM_STIRLING_X0_LOG2[m > 40 ? 40 : m];
    mp_t X0, y, P, t;
    mp_set_u64(&X0, false, 1, lg, 1);
    if (mp_cmp_abs(z, &X0) >= 0) { mp_stirling(A, z, m); mp_zero(B); return; }
    const u32 k = ((u32)1 << lg) - (u32)mp_floor_long(z);  /* z + k >= X0 */
    mp_set_u64(&t, false, k, 0, 1);
    mp_add(&y, z, &t, m + 2);
    mp_stirling(A, &y, m);
    mp_copy(&P, z, m + 1);
    for (u32 i = 1; i < k; i++) {
        mp_set_u64(&t, false, i, 0, 1);
        mp_add(&y, z, &t, m + 2);
        mp_mul(&P, &P, &y, m + 1);
    }
    mp_log_any(B, &P, m);
}

/* The bits a difference a - b lost: how far its top is below the larger operand's. */
static proven_i64 fm_lost(const mp_t *d, const mp_t *a, const mp_t *b) {
    proven_i64 big = a->n ? mp_top(a) : -((proven_i64)1 << 62);
    if (b->n && mp_top(b) > big) big = mp_top(b);
    if (!d->n) return ((proven_i64)32) * MP_CAP;
    return big - mp_top(d);
}

/* sin(pi f) for an exact 0 < f <= 1/2 of at most two limbs, at n limbs, relative: sin(pi f) up
 * to 1/4, cos(pi (1/2 - f)) above, 1/2 - f exact; the argument of each at most pi/4. */
static void mp_sinpi(mp_t *r, const mp_t *f, int n) {
    const int m = n + 1;
    mp_t a = *f, q, t, c;
    a.neg = false;
    mp_set_u64(&q, false, 1, -2, 1);
    const bool use_cos = mp_cmp_abs(&a, &q) > 0;
    if (use_cos) { mp_set_u64(&q, false, 1, -1, 1); mp_sub(&a, &q, &a, 4); }
    mp_const(&c, FM_PI_2, FM_CONST_LIMBS, FM_PI_2_EXP, m + 1);
    c.e += 1;                                               /* pi */
    mp_mul(&t, &c, &a, m);
    if (FM_FAST(m)) mp_sincos_fast(use_cos ? (mp_t *)0 : r, use_cos ? r : (mp_t *)0, &t, m);
    else mp_sincos(use_cos ? (mp_t *)0 : r, use_cos ? r : (mp_t *)0, &t, m);
    mp_copy(r, r, n);
}

/* Not inlined where that keeps a frame off the deepest chain of calls (the stack on a
 * microcontroller): what it holds is dead before the deep calls that follow it. */
#if defined(__GNUC__)
#define FM_NOINLINE __attribute__((noinline))
#else
#define FM_NOINLINE
#endif

/*
 * The reflection's first part for an exact negative non-integer x of at most two limbs:
 * log Gamma(x) = log pi - log|sin(pi x)| - log Gamma(1 - x), |sin(pi x)| = sin(pi f) with f the
 * distance from |x| to its nearest integer (exact). *odd: whether the integer below |x| is odd,
 * the sign of sin(pi x) being (-1)^(I + 1) and Gamma(x)'s with it. C = log pi - log sin(pi f),
 * at least log pi > 1; the callers take log Gamma(1 - x) (mp_reflect_parts).
 */
FM_NOINLINE static void mp_reflect_c(mp_t *C, const mp_t *x, bool *odd, int m) {
    mp_t ax = *x, f, one, t, s;
    ax.neg = false;
    mp_one(&one, 1);
    u64 I = 0;
    if (mp_cmp_abs(&ax, &one) < 0) {
        f = ax;
    } else {
        /* |x| = M 2^e with 1 <= |x| < 2^52 and not an integer: 0 < -e <= 63 */
        const u64 M = ax.n >= 2 ? ((u64)ax.d[ax.n - 1] << 32) | ax.d[ax.n - 2] : ax.d[0];
        const proven_i64 e = ax.e + ((proven_i64)32) * (ax.n >= 2 ? ax.n - 2 : 0);
        const int sh = (int)-e;
        I = M >> sh;
        mp_set_u64(&f, false, M & (((u64)1 << sh) - 1u), e, 2);
    }
    *odd = (I & 1u) != 0;
    mp_set_u64(&t, false, 1, -1, 1);
    if (mp_cmp_abs(&f, &t) > 0) mp_sub(&f, &one, &f, 3);    /* the nearer integer, exactly */
    mp_sinpi(&s, &f, m);
    mp_log_any(&t, &s, m);                                  /* log of a value in (0, 1] */
    mp_const(C, FM_LN_PI, FM_CONST_LIMBS, FM_LN_PI_EXP, m);
    mp_sub(C, C, &t, m);
}

/* C as above, and A and B of log Gamma(1 - x) (mp_lgamma_parts), 1 - x rounded at m + 2 limbs. */
static void mp_reflect_parts(mp_t *C, mp_t *A, mp_t *B, const mp_t *x, bool *odd, int m) {
    mp_t t, one;
    mp_reflect_c(C, x, odd, m);
    mp_one(&one, 1);
    mp_sub(&t, &one, x, m + 2);                             /* 1 - x = 1 + |x| */
    mp_lgamma_parts(A, B, &t, m);
}

/* Whether |x| is below 2^-(32(n + 1) + 10), where Gamma(x) is 1/x and log Gamma(x) is -log|x|
 * within 2^-(32(n + 1) + 9) of themselves (Gamma(x) = (1 - gamma x + ...) / x). */
static bool fm_gamma_tiny(const mp_t *x, int n) {
    return mp_top(x) < -(((proven_i64)32) * (n + 1) + 10);
}

/*
 * log|Gamma(x)| for an exact finite x of at most two limbs, not 1 or 2, not 0 or a negative
 * integer, at n limbs, relative to the result. Its parts, a few units (under 2^7) at m limbs,
 * are measured: when their difference lost more than 32(m - n) - 16 bits, so that its error
 * could pass 2^-9 units at n limbs, they are made again with the bits it lost and 40 more
 * (twice at most). The inputs
 * where it cancels are the floats next to the zeros of log Gamma (1, 2, and two between each
 * pair of negative integers down to about -20), and a binary64 or binary32 value is never
 * closer to those than a few units of its own last place.
 */
static void mp_lgamma(mp_t *r, const mp_t *x, int n) {
    mp_t ax = *x;
    ax.neg = false;
    if (fm_gamma_tiny(x, n)) { mp_log(r, &ax, n); r->neg = !r->neg; return; }
    int m = n + 1;
    for (int tries = 0; ; tries++) {
        mp_t A, B, C;
        const mp_t *big = &A;                               /* the larger operand, for the loss */
        if (!x->neg) {
            mp_lgamma_parts(&A, &B, x, m);
            mp_sub(r, &A, &B, m);
        } else {
            bool odd;
            mp_reflect_parts(&C, &A, &B, x, &odd, m);
            if (mp_cmp_abs(&C, &A) > 0) big = &C;
            mp_sub(r, &B, &A, m);                           /* B - A + C */
            mp_add(r, r, &C, m);
        }
        const proven_i64 lost = fm_lost(r, big, &B);
        if (lost <= ((proven_i64)32) * (m - n) - 16 || tries == 2 || m >= MP_CAP - 6) {
            mp_copy(r, r, n);
            return;
        }
        m = n + 2 + (int)((lost + 40) / 32);
        if (m > MP_CAP - 6) m = MP_CAP - 6;
    }
}

/*
 * Gamma(x) for an exact finite x of at most two limbs, not 0 or an integer below 1 (and not a
 * positive integer: those are exact, fm_x_special), at n limbs: 1/x for a tiny x; else
 * exp(log Gamma(x)), whose error is that exponent's absolute error: its parts, under 2^7 units
 * at m limbs of Stirling's sum, are made at n + 1 limbs while X0 is at most 64 (the sum below
 * 2^9: 2^-(32n + 16) in all) and at n + 2 above (below 2^17); for x < 0 the
 * reflection, exp(log pi - log|sin(pi x)| - log Gamma(1 - x)) with Gamma(x)'s sign. The
 * exponent is below 710 in magnitude wherever the result is in range (fm_x_special takes the
 * rest).
 */
static void mp_tgamma(mp_t *r, const mp_t *x, int n) {
    if (fm_gamma_tiny(x, n)) { mp_recip(r, x, n); return; }
    const int m = n + 1 + (FM_STIRLING_X0_LOG2[n + 1 > 40 ? 40 : n + 1] > 6 ? 1 : 0);
    mp_t A, B, T;
    bool neg = false;
    if (!x->neg) {
        mp_lgamma_parts(&A, &B, x, m);
        mp_sub(&T, &A, &B, m);
    } else {
        bool odd;
        mp_reflect_parts(&T, &A, &B, x, &odd, m);
        mp_sub(&T, &T, &A, m);                              /* C - A + B */
        mp_add(&T, &T, &B, m);
        neg = !odd;
    }
    mp_exp(r, &T, n);
    if (r->n) r->neg = neg;
}

/*
 * |x| = I + f for a finite x: *odd the parity of the integer I (even once |x| >= 2^54), f's
 * numerator and its weight (f = num 2^fex, exact), and where f stands against 1/4, 1/2 and 3/4
 * (-1 below, 0 at, 1 above; *q4 = 4f when f is a multiple of 1/4, else -1).
 */
typedef struct { bool odd; u64 num; int fex; int vs_half; int q4; } fm_unit_t;

static fm_unit_t fm_unit(const fm_val *v) {
    fm_unit_t u = { false, 0, 0, -1, -1 };
    if (v->ex >= 0) { u.odd = v->ex == 0 && (v->mant & 1u); u.q4 = 0; return u; }   /* an integer */
    const int sh = -v->ex;
    u.fex = v->ex;
    if (sh >= 64) { u.num = v->mant; return u; }            /* below 2^-11: f = |x| < 1/4 */
    u.odd = sh < 64 && ((v->mant >> sh) & 1u);
    u.num = v->mant & (((u64)1 << sh) - 1u);
    const u64 half = (u64)1 << (sh - 1);
    u.vs_half = u.num < half ? -1 : u.num > half ? 1 : 0;
    if (!u.num) u.q4 = 0;
    else if (sh >= 2 && !(u.num & ((half >> 1) - 1u))) u.q4 = (int)(u.num >> (sh - 2));
    else if (sh == 1) u.q4 = 2;
    return u;
}

/* sin(pi a) and cos(pi a) (either may be NULL) for an exact 0 <= a <= 1/4, at n limbs, relative:
 * pi a at most pi/4, mp_sincos's range. */
static void mp_sincospi(mp_t *S, mp_t *C, const mp_t *a, int n) {
    const int m = n + 1;
    mp_t c, t;
    mp_const(&c, FM_PI_2, FM_CONST_LIMBS, FM_PI_2_EXP, m + 1);
    c.e += 1;
    mp_mul(&t, &c, a, m);
    if (FM_FAST(m)) mp_sincos_fast(S, C, &t, m); else mp_sincos(S, C, &t, m);
    if (S) mp_copy(S, S, n);
    if (C) mp_copy(C, C, n);
}

/*
 * sin, cos or tan of pi x for a finite x that is not a multiple of 1/4 (sin, cos: of 1/2), at n
 * limbs, relative, its sign set: |x| = I + f (fm_unit), each argument passed on exact - an f of
 * more than 64 fraction bits (|x| < 2^-11) is below 1/4 and taken as it is, and from 1/4 on f
 * has at most 64, so 1/2 - f and 1 - f are exact in three limbs.
 */
static void mp_trigpi(mp_t *r, int fn, const fm_val *v, int n) {
    const fm_unit_t u = fm_unit(v);
    mp_t f, g, h, q, S, C;
    mp_set_u64(&f, false, u.num, u.fex, 2);
    mp_set_u64(&q, false, 1, -2, 1);                        /* 1/4 */
    mp_one(&h, 1);
    if (u.vs_half > 0) mp_sub(&g, &h, &f, 3); else g = f;  /* g = min(f, 1 - f), exact */
    const bool low = mp_cmp_abs(&g, &q) <= 0;               /* g <= 1/4 */
    if (!low) { mp_set_u64(&h, false, 1, -1, 1); mp_sub(&h, &h, &g, 3); }   /* 1/2 - g, exact */
    bool neg;
    if (fn == PROVEN_FLOAT_FN_SINPI_) {
        /* sin(pi f) = sin(pi g) = cos(pi (1/2 - g)) */
        if (low) mp_sincospi(r, (mp_t *)0, &g, n); else mp_sincospi((mp_t *)0, r, &h, n);
        neg = v->neg != u.odd;
    } else if (fn == PROVEN_FLOAT_FN_COSPI_) {
        /* cos(pi f) = +-cos(pi g) (- when f > 1/2) = +-sin(pi (1/2 - g)) */
        if (low) mp_sincospi((mp_t *)0, r, &g, n); else mp_sincospi(r, (mp_t *)0, &h, n);
        neg = (u.vs_half > 0) != u.odd;
    } else {
        /* tan(pi f) = +-tan(pi g) (- when f > 1/2): sin / cos of pi g, or cos / sin of pi (1/2 - g) */
        if (low) { mp_sincospi(&S, &C, &g, n + 1); mp_div(r, &S, &C, n); }
        else { mp_sincospi(&S, &C, &h, n + 1); mp_div(r, &C, &S, n); }
        neg = v->neg != (u.vs_half > 0);
    }
    if (r->n) r->neg = neg;
}

/* The magnitude of an i64 as a u64, INT64_MIN included. */
static u64 fm_uabs(proven_i64 k) { return k < 0 ? (u64)0 - (u64)k : (u64)k; }

/* The bit index of a's lowest set bit (a nonzero). */
static proven_i64 mp_low_bit(const mp_t *a) {
    for (int i = 0; i < a->n; i++)
        if (a->d[i]) { u32 v = a->d[i]; int b = 0; while (!(v & 1u)) { v >>= 1; b++; } return a->e + ((proven_i64)32) * i + b; }
    return 0;
}

/*
 * b^k for an exact b > 0 of at most four limbs and k != 0, when that can be found with integers:
 * b a power of 2 (2^(t k): out of range past 2^4000), or k > 0 and b's odd part times itself k
 * times within 1,000 bits (computed exactly, then rounded once: this is where a result is exact
 * or halfway). Otherwise b^k is neither, and false.
 */
static bool fm_exact_pow_mp(const mp_t *b, proven_i64 k, bool neg, bool s, u64 *out) {
    const proven_i64 top = mp_top(b), low = mp_low_bit(b);
    const u64 sb = FMT_SIGNB(s), inf = FMT_INFB(s);
    if (top == low) {
        const u64 ak = fm_uabs(k);
        const u64 at = fm_uabs(top);
        if (top && (ak > 4000 || at * ak > 4000)) { *out = (neg ? sb : 0) | (((top > 0) == (k > 0)) ? inf : 0); return true; }
        const proven_i64 N = top * k;
        *out = proven_float_pack_(neg, N, 1, s);
        return true;
    }
    if (k < 0 || (u64)(top - low + 1) * (u64)k > 1000) return false;
    mp_t r, base;
    mp_copy(&base, b, 34);
    mp_copy(&r, b, 34);
    for (proven_i64 i = 1; i < k; i++) mp_mul(&r, &r, &base, 34);
    r.neg = neg;
    *out = mp_round_nearest(&r, s);
    return true;
}

/* An integer k as an exact value of two limbs. */
static void mp_of_i64(mp_t *r, proven_i64 k) { mp_set_u64(r, k < 0, fm_uabs(k), 0, 2); }

/* q = floor(sqrt(N)) for N = nh 2^64 + nl, digit by digit; *inexact when N is not q^2. */
static u64 fm_isqrt128(u64 nh, u64 nl, bool *inexact) {
    u64 rh = 0, rl = 0, q = 0;
    for (int i = 63; i >= 0; i--) {
        const u64 two = i >= 32 ? (nh >> (2 * i - 64)) & 3u : (nl >> (2 * i)) & 3u;
        rh = (rh << 2) | (rl >> 62);
        rl = (rl << 2) | two;
        const u64 th = q >> 62, tl = (q << 2) | 1u;         /* 4q + 1 */
        if (rh > th || (rh == th && rl >= tl)) {
            const u64 br = rl < tl;
            rl -= tl;
            rh -= th + br;
            q = (q << 1) | 1u;
        } else {
            q <<= 1;
        }
    }
    *inexact = rh || rl;
    return q;
}

/*
 * hypot of finite x and y, wholly by integers (its results can be exact or halfway: 3, 4, 5).
 * With |x| = MX 2^EX >= |y| = MY 2^EY, MX and MY normalized to 64 bits: when EX - EY > 70,
 * y changes |x| by under 2^-139 of it and the result is |x|. Otherwise S = MX^2 4^D + MY^2
 * (D = EX - EY, at most 269 bits) exactly, its top 127 or 128 bits' integer root q (64 bits)
 * with every bit below as sticky, and sqrt(S) 2^EY = q 2^(k + EY) rounded once.
 */
static u64 fm_hypot_fin(const fm_val *x, const fm_val *y, bool s) {
    if (x->cls == FC_ZERO) return y->cls == FC_ZERO ? 0 : proven_float_pack_(false, y->ex, y->mant, s);
    if (y->cls == FC_ZERO) return proven_float_pack_(false, x->ex, x->mant, s);
    u64 MX = x->mant, MY = y->mant;
    proven_i64 EX = x->ex, EY = y->ex;
    while (!(MX >> 63)) { MX <<= 1; EX--; }
    while (!(MY >> 63)) { MY <<= 1; EY--; }
    if (EX < EY || (EX == EY && MX < MY)) { u64 t = MX; MX = MY; MY = t; proven_i64 te = EX; EX = EY; EY = te; }
    const proven_i64 D = EX - EY;
    if (D > 70) return proven_float_pack_(false, EX, MX, s);
    u32 S[10] = { 0 }, P[4];
    const u32 a[2] = { (u32)MX, (u32)(MX >> 32) }, b[2] = { (u32)MY, (u32)(MY >> 32) };
    for (int pass = 0; pass < 2; pass++) {
        const u32 *v = pass ? b : a;
        for (int i = 0; i < 4; i++) P[i] = 0;
        for (int i = 0; i < 2; i++) {
            u64 c = 0;
            for (int j = 0; j < 2; j++) { c += (u64)v[i] * v[j] + P[i + j]; P[i + j] = (u32)c; c >>= 32; }
            P[i + 2] = (u32)c;
        }
        u32 T[10];
        fm_place(T, 10, P, 4, pass ? 0 : 2 * D);
        u64 c = 0;
        for (int i = 0; i < 10; i++) { c += (u64)S[i] + T[i]; S[i] = (u32)c; c >>= 32; }
    }
    int top = 9;
    while (!S[top]) top--;
    const proven_i64 L = ((proven_i64)32) * top + 32 - fm_clz32(S[top]);     /* bits of S, >= 127 */
    const proven_i64 k = (L - 127) >> 1;
    const u64 nl = ((u64)fm_get32(S, 10, 2 * k + 32) << 32) | fm_get32(S, 10, 2 * k);
    const u64 nh = ((u64)fm_get32(S, 10, 2 * k + 96) << 32) | fm_get32(S, 10, 2 * k + 64);
    bool inexact = false;
    for (proven_i64 i = 0; i < 2 * k && !inexact; i++) inexact = fm_getbit(S, 10, i) != 0;
    bool rem = false;
    const u64 q = fm_isqrt128(nh, nl, &rem);
    return proven_float_pack_(false, k + EY, q | (u64)(inexact || rem), s);
}

static u64 fm_hypot(u64 a, u64 b, bool s) {
    const fm_val x = fm_dec(a, s), y = fm_dec(b, s);
    const bool asig = x.cls == FC_NAN && !(a & FMT_QUIETB(s)), bsig = y.cls == FC_NAN && !(b & FMT_QUIETB(s));
    /* hypot(+-inf, quiet NaN) = +inf (IEEE 754-2019 9.2.1); a signalling NaN gives a NaN */
    if (!asig && !bsig && (x.cls == FC_INF || y.cls == FC_INF)) return FMT_INFB(s);
    if (x.cls == FC_NAN) return a | FMT_QUIETB(s);
    if (y.cls == FC_NAN) return b | FMT_QUIETB(s);
    return fm_hypot_fin(&x, &y, s);
}

/* 5^k for k <= 27 (below 2^63). */
static u64 fm_pow5(proven_i64 k) {
    u64 p = 1;
    for (proven_i64 i = 0; i < k; i++) p *= 5;
    return p;
}

/* Whether e is a multiple of 3 (|e| < 3000), and e / 3 then. */
static bool fm_div3(proven_i64 e, proven_i64 *q) {
    const u32 v = (u32)(e + 3000), d = fm_udiv(v, 3);
    if (d * 3 != v) return false;
    *q = (proven_i64)d - 1000;
    return true;
}

/*
 * The results these functions take without Ziv's loop: special values, the exact ones, and those
 * surely beyond the format's range. Returns true with *out set; false for the general case,
 * which fm_x_eval computes. The exact results are those at which the function is rational:
 * exp2 of an integer, exp10 of an integer (10^23 rounds a tie; above 27, 10^k is neither a
 * value nor a midpoint, and the loop ends), log2 of a power of 2, log10 of a power of 10, cbrt
 * of a cube, the zeros and acos(1), acosh(1); every other result at a finite argument is
 * irrational, so never a rounding boundary.
 */
static bool fm_x_special(int fn, bool s, u64 a, u64 b, u64 *out) {
    if (fn == PROVEN_FLOAT_FN_HYPOT_) { *out = fm_hypot(a, b, s); return true; }
    const fm_val x = fm_dec(a, s);
    const u64 sb = FMT_SIGNB(s), inf = FMT_INFB(s), one = FMT_ONEB(s), nan = FMT_NANB(s);
    const proven_i64 k = (proven_i64)b;                     /* pown, rootn, compoundn: the integer */
    /* pown(x, 0) = 1 even for a quiet NaN, as pow's; a signalling one gives itself, quieted */
    const bool xsig = x.cls == FC_NAN && !(a & FMT_QUIETB(s));
    if (fn == PROVEN_FLOAT_FN_POWN_ && k == 0 && !xsig) { *out = one; return true; }
    if (fn == PROVEN_FLOAT_FN_COMPOUNDN_ && k == 0 && !xsig) {  /* 1 for x >= -1 and a NaN; below -1 invalid */
        const bool below = x.neg && x.cls != FC_NAN && x.cls != FC_ZERO
                        && (x.cls == FC_INF || (a & ~sb) > one);
        *out = below ? nan : one;
        return true;
    }
    if (x.cls == FC_NAN) { *out = a | FMT_QUIETB(s); return true; }
    mp_t t;
    proven_i64 top = 0;
    if (x.cls == FC_FIN) { fm_mp_of(&t, &x, 2); top = mp_top(&t); }
    u64 om = 0;
    int oe = 0;
    if (x.cls == FC_FIN) fm_odd(x.mant, x.ex, &om, &oe);
    const bool below1 = x.cls == FC_ZERO || (x.cls == FC_FIN && top < 0);     /* |x| < 1 */
    switch (fn) {
    case PROVEN_FLOAT_FN_EXP2_: case PROVEN_FLOAT_FN_EXP10_:
        if (x.cls == FC_INF) { *out = x.neg ? 0 : a; return true; }
        if (x.cls == FC_ZERO) { *out = one; return true; }
        if (top >= (fn == PROVEN_FLOAT_FN_EXP2_ ? 11 : 9)) { *out = x.neg ? 0 : inf; return true; }
        if (oe >= 0) {                                      /* an integer, below 2^11 */
            const proven_i64 N = (proven_i64)(om << oe);
            if (fn == PROVEN_FLOAT_FN_EXP2_) { *out = proven_float_pack_(false, x.neg ? -N : N, 1, s); return true; }
            if (!x.neg && N <= 27) { *out = proven_float_pack_(false, N, fm_pow5(N), s); return true; }
        }
        return false;
    case PROVEN_FLOAT_FN_EXPM1_:
        if (x.cls == FC_INF) { *out = x.neg ? sb | one : a; return true; }
        if (x.cls == FC_ZERO) { *out = a; return true; }
        if (x.neg && top >= 6) { *out = sb | one; return true; }          /* -1 + below 2^-92 */
        if (!x.neg && top >= 11) { *out = inf; return true; }
        return false;
    case PROVEN_FLOAT_FN_LOG2_: case PROVEN_FLOAT_FN_LOG10_:
        if (x.cls == FC_ZERO) { *out = sb | inf; return true; }
        if (x.neg) { *out = nan; return true; }
        if (x.cls == FC_INF) { *out = a; return true; }
        if (fn == PROVEN_FLOAT_FN_LOG2_ && om == 1) { *out = oe ? proven_float_pack_(oe < 0, 0, (u64)(oe < 0 ? -oe : oe), s) : 0; return true; }
        if (fn == PROVEN_FLOAT_FN_LOG10_ && oe >= 0 && oe <= 27 && om == fm_pow5(oe)) { *out = oe ? proven_float_pack_(false, 0, (u64)oe, s) : 0; return true; }
        return false;
    case PROVEN_FLOAT_FN_LOG1P_:
        if (x.cls == FC_ZERO) { *out = a; return true; }
        if (x.cls == FC_INF) { *out = x.neg ? nan : a; return true; }
        if (x.neg && top >= 0) { *out = top == 0 && x.mant == ((u64)1 << FMT_MANT(s)) ? sb | inf : nan; return true; }   /* -1, below */
        return false;
    case PROVEN_FLOAT_FN_CBRT_:
        if (x.cls != FC_FIN) { *out = a; return true; }
        {
            u64 lo = 0, hi = (u64)1 << 18;
            while (hi - lo > 1) { const u64 mid = (lo + hi) >> 1; if (mid * mid * mid <= om) lo = mid; else hi = mid; }
            proven_i64 q3;
            if (lo * lo * lo == om && fm_div3(oe, &q3)) { *out = proven_float_pack_(x.neg, q3, lo, s); return true; }
        }
        return false;
    case PROVEN_FLOAT_FN_ASIN_: case PROVEN_FLOAT_FN_ACOS_:
        if (x.cls == FC_INF || (x.cls == FC_FIN && !below1 && !(top == 0 && x.mant == ((u64)1 << FMT_MANT(s))))) { *out = nan; return true; }
        if (x.cls == FC_ZERO) { *out = fn == PROVEN_FLOAT_FN_ASIN_ ? a : fm_pi_mult(2, false, s); return true; }
        if (!below1) {                                      /* +-1 */
            if (fn == PROVEN_FLOAT_FN_ASIN_) *out = fm_pi_mult(2, x.neg, s);
            else *out = x.neg ? fm_pi_mult(4, false, s) : 0;
            return true;
        }
        return false;
    case PROVEN_FLOAT_FN_ATAN_:
        if (x.cls == FC_INF) { *out = fm_pi_mult(2, x.neg, s); return true; }
        if (x.cls == FC_ZERO) { *out = a; return true; }
        return false;
    case PROVEN_FLOAT_FN_SINH_: case PROVEN_FLOAT_FN_COSH_:
        if (x.cls == FC_INF) { *out = fn == PROVEN_FLOAT_FN_SINH_ ? a : inf; return true; }
        if (x.cls == FC_ZERO) { *out = fn == PROVEN_FLOAT_FN_SINH_ ? a : one; return true; }
        if (top >= 11) { *out = fn == PROVEN_FLOAT_FN_SINH_ ? (a & sb) | inf : inf; return true; }
        return false;
    case PROVEN_FLOAT_FN_TANH_:
        if (x.cls == FC_ZERO) { *out = a; return true; }
        if (x.cls == FC_INF || top >= 5) { *out = (a & sb) | one; return true; }   /* |x| >= 32: 1 - below 2^-90 */
        return false;
    case PROVEN_FLOAT_FN_ASINH_:
        if (x.cls != FC_FIN) { *out = a; return true; }
        return false;
    case PROVEN_FLOAT_FN_ACOSH_:
        if (x.cls == FC_ZERO || x.neg || (x.cls == FC_FIN && below1)) { *out = nan; return true; }
        if (x.cls == FC_INF) { *out = a; return true; }
        if (a == one) { *out = 0; return true; }
        return false;
    case PROVEN_FLOAT_FN_ATANH_:
        if (x.cls == FC_ZERO) { *out = a; return true; }
        if (x.cls == FC_INF || !below1) {
            *out = x.cls == FC_FIN && top == 0 && x.mant == ((u64)1 << FMT_MANT(s)) ? (a & sb) | inf : nan;
            return true;
        }
        return false;
    case PROVEN_FLOAT_FN_ERF_:
        /* |x| >= 8 (binary32 4): 1 less erfc(8) < 2^-95 (erfc(4) < 2^-25.9), so +-1 */
        if (x.cls == FC_ZERO) { *out = a; return true; }
        if (x.cls == FC_INF || top >= (s ? 2 : 3)) { *out = (a & sb) | one; return true; }
        return false;
    case PROVEN_FLOAT_FN_ERFC_:
        if (x.cls == FC_ZERO) { *out = one; return true; }
        if (x.neg && (x.cls == FC_INF || top >= (s ? 2 : 3))) { *out = FMT_TWOB(s); return true; }  /* 2 less below 2^-25.9 */
        if (x.cls == FC_INF || top >= (s ? 4 : 5)) { *out = 0; return true; }   /* x >= 16 (32): below 2^-370 */
        return false;
    case PROVEN_FLOAT_FN_SINPI_: case PROVEN_FLOAT_FN_COSPI_: case PROVEN_FLOAT_FN_TANPI_: {
        if (x.cls == FC_INF) { *out = nan; return true; }
        if (x.cls == FC_ZERO) { *out = fn == PROVEN_FLOAT_FN_COSPI_ ? one : a; return true; }
        const fm_unit_t u = fm_unit(&x);
        const u64 xs = a & sb;
        if (fn == PROVEN_FLOAT_FN_SINPI_) {
            if (u.q4 == 0) { *out = xs; return true; }                 /* sinpi(+-n) = +-0 */
            if (u.q4 == 2) { *out = (u.odd ? xs ^ sb : xs) | one; return true; }
        } else if (fn == PROVEN_FLOAT_FN_COSPI_) {
            if (u.q4 == 0) { *out = u.odd ? sb | one : one; return true; }
            if (u.q4 == 2) { *out = 0; return true; }                  /* cospi(n + 1/2) = +0 */
        } else {
            if (u.q4 == 0) { *out = u.odd ? xs ^ sb : xs; return true; }  /* +-0, -+0 for odd n */
            if (u.q4 == 2) { *out = (u.odd != (xs != 0)) ? sb | inf : inf; return true; }   /* the poles */
            if (u.q4 == 1 || u.q4 == 3) { *out = (u.q4 == 3 ? xs ^ sb : xs) | one; return true; }
        }
        return false;
    }
    case PROVEN_FLOAT_FN_POWN_: {
        /* within the format's integers, pow with that y: the same function, correctly rounded */
        const u64 lim = s ? (u64)1 << 24 : (u64)1 << 53;
        if (fm_uabs(k) <= lim) {
            const u64 yb = s ? (u64)proven_float32_to_bits(proven_float32_from_i32((proven_i32)k)) : proven_float_to_bits(proven_float_from_i64(k));
            *out = fm_pow(a, yb, s);
            return true;
        }
        const bool odd = (k & 1) != 0, rneg = x.neg && odd;
        if (x.cls == FC_ZERO) { *out = (odd ? a & sb : 0) | (k < 0 ? inf : 0); return true; }
        if (x.cls == FC_INF) { *out = (rneg ? sb : 0) | (k < 0 ? 0 : inf); return true; }
        if ((a & ~sb) == one) { *out = (rneg ? sb : 0) | one; return true; }
        mp_t L, kv, z;
        t.neg = false;
        mp_log(&L, &t, 2);
        mp_of_i64(&kv, k);
        mp_mul(&z, &L, &kv, 2);
        if (z.n && mp_top(&z) >= 11) { *out = (rneg ? sb : 0) | (z.neg ? 0 : inf); return true; }   /* |k log|x|| >= 2^11 */
        return false;
    }
    case PROVEN_FLOAT_FN_ROOTN_: {
        const bool odd = (k & 1) != 0;
        if (k == 0) { *out = nan; return true; }
        if (x.cls == FC_ZERO) { *out = (odd ? a & sb : 0) | (k < 0 ? inf : 0); return true; }
        if (x.cls == FC_INF) { *out = x.neg && !odd ? nan : (a & sb) | (k < 0 ? 0 : inf); return true; }
        if (x.neg && !odd) { *out = nan; return true; }
        if (k == 1) { *out = a; return true; }
        if (k == -1) { *out = s ? proven_float32_to_bits(proven_float32_div(1.0f, proven_float32_from_bits((proven_u32)a))) : proven_float_to_bits(proven_float_div(1.0, proven_float_from_bits(a))); return true; }
        if (k == 2) { *out = s ? proven_float32_to_bits(proven_float32_sqrt(proven_float32_from_bits((proven_u32)a))) : proven_float_to_bits(proven_float_sqrt(proven_float_from_bits(a))); return true; }
        /* exact: |x| = om 2^oe with om = w^|k| and k dividing oe (w = 1 for k < 0) */
        const u64 ak = fm_uabs(k);
        if (ak <= 4000) {
            const u32 q = fm_udiv((u32)(oe < 0 ? -oe : oe), (u32)ak);
            if ((u64)q * ak == (u64)(oe < 0 ? -oe : oe)) {
                const proven_i64 e1 = oe < 0 ? -(proven_i64)q : (proven_i64)q;
                if (om == 1) { *out = proven_float_pack_(x.neg, k < 0 ? -e1 : e1, 1, s); return true; }
                if (k > 0 && ak <= 53) {
                    u64 lo = 1, hi = (u64)1 << (54 / ak + 1);
                    while (hi - lo > 1) {
                        const u64 mid = (lo + hi) >> 1;
                        u64 p = 1;
                        bool big = false;
                        for (u64 i = 0; i < ak && !big; i++) { if (p > (((u64)1 << 54) / mid)) big = true; else p *= mid; }
                        if (!big && p <= om) lo = mid; else hi = mid;
                    }
                    u64 p = 1;
                    for (u64 i = 0; i < ak; i++) p *= lo;
                    if (p == om) { *out = proven_float_pack_(x.neg, e1, lo, s); return true; }
                }
            }
        }
        return false;
    }
    case PROVEN_FLOAT_FN_COMPOUNDN_: {
        if (x.cls == FC_INF) { *out = x.neg ? nan : (k < 0 ? 0 : inf); return true; }
        if (x.cls == FC_ZERO) { *out = one; return true; }
        if (x.neg && top >= 0) {                            /* x <= -1 */
            if (top == 0 && x.mant == ((u64)1 << FMT_MANT(s))) { *out = k < 0 ? inf : 0; return true; }
            *out = nan;
            return true;
        }
        /* 1 + x exactly, when it spans at most 120 bits: then the exact and halfway powers */
        mp_t bv, onev, L, kv, z;
        mp_one(&onev, 1);
        const proven_i64 hi = top > 0 ? top + 1 : 1;
        if (hi - oe <= 120) {
            mp_add(&bv, &onev, &t, 4);
            if (fm_exact_pow_mp(&bv, k, false, s, out)) return true;
        }
        mp_log1p(&L, &t, 2);
        mp_of_i64(&kv, k);
        mp_mul(&z, &L, &kv, 2);
        if (z.n && mp_top(&z) >= 11) { *out = z.neg ? 0 : inf; return true; }
        return false;
    }
    case PROVEN_FLOAT_FN_RSQRT_:
        if (x.cls == FC_ZERO) { *out = (a & sb) | inf; return true; }
        if (x.neg) { *out = nan; return true; }
        if (x.cls == FC_INF) { *out = 0; return true; }
        if (om == 1 && !(oe & 1)) { *out = proven_float_pack_(false, -oe / 2, 1, s); return true; }   /* 4^k */
        return false;
    case PROVEN_FLOAT_FN_TGAMMA_: case PROVEN_FLOAT_FN_LGAMMA_: {
        const bool tg = fn == PROVEN_FLOAT_FN_TGAMMA_;
        if (x.cls == FC_INF) { *out = tg && x.neg ? nan : inf; return true; }
        if (x.cls == FC_ZERO) { *out = tg ? (a & sb) | inf : inf; return true; }
        if (oe >= 0) {                                      /* an integer */
            if (x.neg) { *out = tg ? nan : inf; return true; }   /* the poles */
            if (!tg) { if (om == 1 && oe <= 1) { *out = 0; return true; } return false; }   /* log Gamma(1) = log Gamma(2) = 0 */
            if (top >= 8 || (om << oe) >= (s ? 36u : 172u)) { *out = inf; return true; }
            /* Gamma(N) = (N - 1)!, exactly (170! has 1,024 bits), rounded once */
            const u64 N = om << oe;
            mp_t f;
            mp_one(&f, 34);
            for (u32 i = 2; i < (u32)N; i++) mp_mul_small(&f, &f, i, 34);
            *out = mp_round_nearest(&f, s);
            return true;
        }
        if (tg) {
            mp_t lim;
            mp_set_u64(&lim, false, s ? 36 : 172, 0, 1);
            if (!x.neg && mp_cmp_abs(&t, &lim) >= 0) { *out = inf; return true; }       /* Gamma(171.62...) is the largest double */
            mp_set_u64(&lim, false, s ? 50 : 200, 0, 1);
            if (x.neg && mp_cmp_abs(&t, &lim) >= 0) {
                /* |Gamma(x)| < 1 / (200! ulp(200)) < 2^-1200 (binary32: 50, 2^-196); the sign is
                 * negative when the integer below |x| is even */
                const u64 I = x.ex >= 0 ? 0 : (x.ex <= -64 ? 0 : x.mant >> -x.ex);
                *out = (I & 1u) ? 0 : sb;
                return true;
            }
        }
        return false;
    }
    default:
        *out = 0;
        return true;
    }
}

/* The general case at n limbs, within a few units of the last place (see each function above).
 * x is exact, of two limbs; the odd functions are evaluated at |x| and given x's sign. */
static void fm_x_eval(mp_t *r, int fn, bool s, u64 a, u64 b, int n) {
    const fm_val v = fm_dec(a, s);
    mp_t x, ax, c, t, w, z;
    fm_mp_of(&x, &v, 2);
    ax = x;
    ax.neg = false;
    switch (fn) {
    case PROVEN_FLOAT_FN_EXP2_:
        mp_const(&c, FM_LN2, FM_CONST_LIMBS, FM_LN2_EXP, n + 3);
        mp_mul(&t, &x, &c, n + 3);                          /* |x ln2| < 2^11, its error 2^-(32n + 85) */
        mp_exp(r, &t, n);
        return;
    case PROVEN_FLOAT_FN_EXP10_:
        mp_const(&c, FM_LN10, FM_CONST_LIMBS, FM_LN10_EXP, n + 3);
        mp_mul(&t, &x, &c, n + 3);
        mp_exp(r, &t, n);
        return;
    case PROVEN_FLOAT_FN_EXPM1_:
        mp_expm1(r, &x, n);
        return;
    case PROVEN_FLOAT_FN_LOG2_: case PROVEN_FLOAT_FN_LOG10_:
        mp_log(&t, &x, n + 1);                              /* relative even near 1 */
        if (fn == PROVEN_FLOAT_FN_LOG2_) mp_const(&c, FM_LOG2_E, FM_CONST_LIMBS, FM_LOG2_E_EXP, n + 1);
        else mp_const(&c, FM_LOG10_E, FM_CONST_LIMBS, FM_LOG10_E_EXP, n + 1);
        mp_mul(r, &t, &c, n);
        return;
    case PROVEN_FLOAT_FN_LOG1P_:
        mp_log1p(r, &x, n);
        return;
    case PROVEN_FLOAT_FN_CBRT_:
        mp_root(r, &ax, 3, n);
        break;
    case PROVEN_FLOAT_FN_ASIN_: case PROVEN_FLOAT_FN_ACOS_:
        /* sqrt((1 - |x|)(1 + |x|)), the factors exact, then atan2 */
        mp_one(&c, 1);
        mp_sub(&t, &c, &ax, n + 3);
        mp_add(&w, &c, &ax, n + 3);
        mp_mul(&t, &t, &w, n + 2);
        mp_root(&z, &t, 2, n + 2);
        if (fn == PROVEN_FLOAT_FN_ASIN_) mp_atan2(r, &x, &z, n);
        else mp_atan2(r, &z, &x, n);
        return;
    case PROVEN_FLOAT_FN_ATAN_:
        mp_one(&c, 1);
        mp_atan2(r, &x, &c, n);
        return;
    case PROVEN_FLOAT_FN_SINH_:
        /* (E + E / (E + 1)) / 2, E = expm1|x|: no cancellation */
        mp_expm1(&t, &ax, n + 2);
        mp_one(&c, 1);
        mp_add(&w, &t, &c, n + 2);
        mp_div(&w, &t, &w, n + 2);
        mp_add(r, &t, &w, n + 1);
        break;
    case PROVEN_FLOAT_FN_COSH_:
        mp_exp(&t, &ax, n + 2);
        mp_recip(&w, &t, n + 2);
        mp_add(r, &t, &w, n + 1);
        break;
    case PROVEN_FLOAT_FN_TANH_:
        /* E / (E + 2), E = expm1(2|x|) */
        ax.e += 1;
        mp_expm1(&t, &ax, n + 2);
        mp_set_u64(&c, false, 2, 0, 1);
        mp_add(&w, &t, &c, n + 2);
        mp_div(r, &t, &w, n + 1);
        break;
    case PROVEN_FLOAT_FN_ASINH_:
        /* log1p(|x| + x^2 / (1 + sqrt(1 + x^2))): no cancellation */
        mp_mul(&t, &ax, &ax, n + 3);
        mp_one(&c, 1);
        mp_add(&w, &t, &c, n + 3);
        mp_root(&z, &w, 2, n + 2);
        mp_add(&z, &z, &c, n + 2);
        mp_div(&t, &t, &z, n + 2);
        mp_add(&t, &t, &ax, n + 2);
        mp_log1p(r, &t, n + 1);
        break;
    case PROVEN_FLOAT_FN_ACOSH_:
        /* log1p((x - 1) + sqrt((x - 1)(x + 1))), x - 1 exact */
        mp_one(&c, 1);
        mp_sub(&t, &x, &c, n + 3);
        mp_add(&w, &x, &c, n + 3);
        mp_mul(&w, &w, &t, n + 2);
        mp_root(&z, &w, 2, n + 2);
        mp_add(&t, &t, &z, n + 2);
        mp_log1p(r, &t, n);
        return;
    case PROVEN_FLOAT_FN_ATANH_:
        if (mp_top(&ax) < -2) {
            mp_atanh_series(r, &ax, n + 1);                 /* |x| < 1/4 */
        } else {
            /* log((1 + |x|) / (1 - |x|)) / 2, the quotient at least 5/3 */
            mp_one(&c, 1);
            mp_add(&t, &c, &ax, n + 3);
            mp_sub(&w, &c, &ax, n + 3);
            mp_div(&t, &t, &w, n + 2);
            mp_log_any(r, &t, n + 1);
            if (r->n) r->e -= 1;
        }
        break;
    case PROVEN_FLOAT_FN_ERF_:
        mp_erf(r, &ax, n);
        break;
    case PROVEN_FLOAT_FN_ERFC_:
        mp_erfc(r, &x, n);
        return;
    case PROVEN_FLOAT_FN_SINPI_: case PROVEN_FLOAT_FN_COSPI_: case PROVEN_FLOAT_FN_TANPI_:
        mp_trigpi(r, fn, &v, n);
        return;
    case PROVEN_FLOAT_FN_RSQRT_:
        mp_root(&t, &x, 2, n + 1);
        mp_recip(r, &t, n);
        return;
    case PROVEN_FLOAT_FN_POWN_: case PROVEN_FLOAT_FN_ROOTN_: case PROVEN_FLOAT_FN_COMPOUNDN_: {
        /* exp(y log|x|), y = k or 1/k, or exp(k log1p(x)); |y log| below 2^11 here */
        const proven_i64 k = (proven_i64)b;
        mp_of_i64(&c, k);
        if (fn == PROVEN_FLOAT_FN_COMPOUNDN_) {
            mp_log1p(&t, &x, n + 2);
            mp_mul(&w, &t, &c, n + 2);
            mp_exp(r, &w, n);
            return;
        }
        if (fn == PROVEN_FLOAT_FN_ROOTN_) mp_recip(&w, &c, n + 2); else w = c;
        mp_pow_core(r, &ax, &w, n);
        if (r->n) r->neg = v.neg && (k & 1);
        return;
    }
    case PROVEN_FLOAT_FN_TGAMMA_:
        mp_tgamma(r, &x, n);
        return;
    case PROVEN_FLOAT_FN_LGAMMA_:
        mp_lgamma(r, &x, n);
        return;
    default:
        mp_zero(r);
        return;
    }
    mp_copy(r, r, n);
    if (fn == PROVEN_FLOAT_FN_SINH_ || fn == PROVEN_FLOAT_FN_COSH_) { if (r->n) r->e -= 1; }
    if (v.neg && fn != PROVEN_FLOAT_FN_COSH_ && r->n) r->neg = true;
}

static u64 fm_x(int fn, u64 a, u64 b, bool s) {
    u64 out = 0;
    if (fm_x_special(fn, s, a, b, &out)) return out;
    mp_t r;
    for (int i = 0; i < FM_LEVELS; i++) {
        fm_x_eval(&r, fn, s, a, b, fm_level(s, i));
        if (mp_round_test(&r, s, &out)) return out;
    }
    return mp_round_nearest(&r, s);
}

/* The bits of a value and back, inline: these sit on the FPU path's every call, and a call to
 * float_ops.c's functions there cost more than CORE-MATH's own work in log. */
static inline u64 fm_d2b(double x) { union { double d; u64 u; } v = { .d = x }; return v.u; }
static inline double fm_b2d(u64 u) { union { u64 u; double d; } v = { .u = u }; return v.d; }
static inline u64 fm_f2b(float x) { union { float f; proven_u32 u; } v = { .f = x }; return v.u; }
static inline float fm_b2f(u64 u) { union { proven_u32 u; float f; } v = { .u = (proven_u32)u }; return v.f; }
#define F64B(x) fm_d2b(x)
#define F64D(u) fm_b2d(u)
#define F32B(x) fm_f2b(x)
#define F32D(u) fm_b2f(u)

// -----------------------------------------------------------------------------
// The FPU path (math/src/cm, CORE-MATH): where it is compiled and the processor has what it needs
// -----------------------------------------------------------------------------

#if PROVEN_CM
double proven_cm_exp_(double x);
double proven_cm_log_(double x);
double proven_cm_sin_(double x);
double proven_cm_cos_(double x);
double proven_cm_tan_(double x);
double proven_cm_atan2_(double y, double x);
double proven_cm_pow_(double x, double y);
float proven_cm_expf_(float x);
float proven_cm_logf_(float x);
float proven_cm_sinf_(float x);
float proven_cm_cosf_(float x);
float proven_cm_tanf_(float x);
float proven_cm_atan2f_(float y, float x);
float proven_cm_powf_(float x, float y);
double proven_cm_exp2_(double x);
float proven_cm_exp2f_(float x);
double proven_cm_exp10_(double x);
float proven_cm_exp10f_(float x);
double proven_cm_expm1_(double x);
float proven_cm_expm1f_(float x);
double proven_cm_log2_(double x);
float proven_cm_log2f_(float x);
double proven_cm_log10_(double x);
float proven_cm_log10f_(float x);
double proven_cm_log1p_(double x);
float proven_cm_log1pf_(float x);
double proven_cm_cbrt_(double x);
float proven_cm_cbrtf_(float x);
double proven_cm_hypot_(double x, double y);
float proven_cm_hypotf_(float x, float y);
double proven_cm_asin_(double x);
float proven_cm_asinf_(float x);
double proven_cm_acos_(double x);
float proven_cm_acosf_(float x);
double proven_cm_atan_(double x);
float proven_cm_atanf_(float x);
double proven_cm_sinh_(double x);
float proven_cm_sinhf_(float x);
double proven_cm_cosh_(double x);
float proven_cm_coshf_(float x);
double proven_cm_tanh_(double x);
float proven_cm_tanhf_(float x);
double proven_cm_asinh_(double x);
float proven_cm_asinhf_(float x);
double proven_cm_acosh_(double x);
float proven_cm_acoshf_(float x);
double proven_cm_atanh_(double x);
float proven_cm_atanhf_(float x);
double proven_cm_erf_(double x);
float proven_cm_erff_(float x);
double proven_cm_erfc_(double x);
float proven_cm_erfcf_(float x);
double proven_cm_tgamma_(double x);
float proven_cm_tgammaf_(float x);
double proven_cm_lgamma_(double x);
float proven_cm_lgammaf_(float x);
double proven_cm_sinpi_(double x);
float proven_cm_sinpif_(float x);
double proven_cm_cospi_(double x);
float proven_cm_cospif_(float x);
double proven_cm_tanpi_(double x);
float proven_cm_tanpif_(float x);
double proven_cm_rsqrt_(double x);
float proven_cm_rsqrtf_(float x);
float proven_cm_compoundf_(float x, float y);

double proven_cm_pow_fallback_(double x, double y) { return proven_float_from_bits(fm_pow(proven_float_to_bits(x), proven_float_to_bits(y), false)); }
double proven_cm_compoundf_fallback_(float x, float y) { return (double)F32D(fm_x(PROVEN_FLOAT_FN_COMPOUNDN_, F32B(x), (u64)(proven_i64)y, true)); }
double proven_cm_atan2_fallback_(double y, double x) { return proven_float_from_bits(fm_atan2(proven_float_to_bits(y), proven_float_to_bits(x), false)); }

#if defined(__x86_64__) && !(defined(__FMA__) && defined(__AVX2__))
static bool fm_cm_ready(void) { return __builtin_cpu_supports("fma") && __builtin_cpu_supports("avx2"); }
#else
static bool fm_cm_ready(void) { return true; }
#endif

static bool fm_isnan(u64 u, bool s) { return (u & ~FMT_SIGNB(s)) > FMT_INFB(s); }

/* RFC-0055 D-6 on the FPU path's result: a NaN operand comes back quieted, the first; a NaN
 * made is the format's own. */
static u64 fm_fix(u64 r, u64 a, u64 b, int args, bool s) {
    if (!fm_isnan(r, s)) return r;
    if (fm_isnan(a, s)) return a | FMT_QUIETB(s);
    if (args > 1 && fm_isnan(b, s)) return b | FMT_QUIETB(s);
    return FMT_NANB(s);
}
#define FM_CM1(fn, x) if (fm_cm_ready()) return F64D(fm_fix(F64B(proven_cm_##fn##_(x)), F64B(x), 0, 1, false))
#define FM_CM2(fn, x, y) if (fm_cm_ready()) return F64D(fm_fix(F64B(proven_cm_##fn##_(x, y)), F64B(x), F64B(y), 2, false))
#define FM_CM1F(fn, x) if (fm_cm_ready()) return F32D(fm_fix(F32B(proven_cm_##fn##f_(x)), F32B(x), 0, 1, true))
#define FM_CM2F(fn, x, y) if (fm_cm_ready()) return F32D(fm_fix(F32B(proven_cm_##fn##f_(x, y)), F32B(x), F32B(y), 2, true))
#else
#define FM_CM1(fn, x) ((void)0)
#define FM_CM2(fn, x, y) ((void)0)
#define FM_CM1F(fn, x) ((void)0)
#define FM_CM2F(fn, x, y) ((void)0)
static bool fm_cm_ready(void) { return false; }
#endif

// -----------------------------------------------------------------------------
// Public functions
// -----------------------------------------------------------------------------

double proven_float_exp(double x) { FM_CM1(exp, x); return F64D(fm_exp(F64B(x), false)); }
double proven_float_log(double x) { FM_CM1(log, x); return F64D(fm_log(F64B(x), false)); }
double proven_float_sin(double x) { FM_CM1(sin, x); return F64D(fm_trig(F64B(x), false, FM_SIN)); }
double proven_float_cos(double x) { FM_CM1(cos, x); return F64D(fm_trig(F64B(x), false, FM_COS)); }
double proven_float_tan(double x) { FM_CM1(tan, x); return F64D(fm_trig(F64B(x), false, FM_TAN)); }
double proven_float_atan2(double y, double x) { FM_CM2(atan2, y, x); return F64D(fm_atan2(F64B(y), F64B(x), false)); }
double proven_float_pow(double x, double y) { FM_CM2(pow, x, y); return F64D(fm_pow(F64B(x), F64B(y), false)); }

float proven_float32_exp(float x) { FM_CM1F(exp, x); return F32D(fm_exp(F32B(x), true)); }
float proven_float32_log(float x) { FM_CM1F(log, x); return F32D(fm_log(F32B(x), true)); }
float proven_float32_sin(float x) { FM_CM1F(sin, x); return F32D(fm_trig(F32B(x), true, FM_SIN)); }
float proven_float32_cos(float x) { FM_CM1F(cos, x); return F32D(fm_trig(F32B(x), true, FM_COS)); }
float proven_float32_tan(float x) { FM_CM1F(tan, x); return F32D(fm_trig(F32B(x), true, FM_TAN)); }
float proven_float32_atan2(float y, float x) { FM_CM2F(atan2, y, x); return F32D(fm_atan2(F32B(y), F32B(x), true)); }
float proven_float32_pow(float x, float y) { FM_CM2F(pow, x, y); return F32D(fm_pow(F32B(x), F32B(y), true)); }

double proven_float_exp2(double x) { FM_CM1(exp2, x); return F64D(fm_x(PROVEN_FLOAT_FN_EXP2_, F64B(x), 0, false)); }
double proven_float_exp10(double x) { FM_CM1(exp10, x); return F64D(fm_x(PROVEN_FLOAT_FN_EXP10_, F64B(x), 0, false)); }
double proven_float_expm1(double x) { FM_CM1(expm1, x); return F64D(fm_x(PROVEN_FLOAT_FN_EXPM1_, F64B(x), 0, false)); }
double proven_float_log2(double x) { FM_CM1(log2, x); return F64D(fm_x(PROVEN_FLOAT_FN_LOG2_, F64B(x), 0, false)); }
double proven_float_log10(double x) { FM_CM1(log10, x); return F64D(fm_x(PROVEN_FLOAT_FN_LOG10_, F64B(x), 0, false)); }
double proven_float_log1p(double x) { FM_CM1(log1p, x); return F64D(fm_x(PROVEN_FLOAT_FN_LOG1P_, F64B(x), 0, false)); }
double proven_float_cbrt(double x) { FM_CM1(cbrt, x); return F64D(fm_x(PROVEN_FLOAT_FN_CBRT_, F64B(x), 0, false)); }
double proven_float_hypot(double x, double y) { FM_CM2(hypot, x, y); return F64D(fm_hypot(F64B(x), F64B(y), false)); }
double proven_float_asin(double x) { FM_CM1(asin, x); return F64D(fm_x(PROVEN_FLOAT_FN_ASIN_, F64B(x), 0, false)); }
double proven_float_acos(double x) { FM_CM1(acos, x); return F64D(fm_x(PROVEN_FLOAT_FN_ACOS_, F64B(x), 0, false)); }
double proven_float_atan(double x) { FM_CM1(atan, x); return F64D(fm_x(PROVEN_FLOAT_FN_ATAN_, F64B(x), 0, false)); }
double proven_float_sinh(double x) { FM_CM1(sinh, x); return F64D(fm_x(PROVEN_FLOAT_FN_SINH_, F64B(x), 0, false)); }
double proven_float_cosh(double x) { FM_CM1(cosh, x); return F64D(fm_x(PROVEN_FLOAT_FN_COSH_, F64B(x), 0, false)); }
double proven_float_tanh(double x) { FM_CM1(tanh, x); return F64D(fm_x(PROVEN_FLOAT_FN_TANH_, F64B(x), 0, false)); }
double proven_float_asinh(double x) { FM_CM1(asinh, x); return F64D(fm_x(PROVEN_FLOAT_FN_ASINH_, F64B(x), 0, false)); }
double proven_float_acosh(double x) { FM_CM1(acosh, x); return F64D(fm_x(PROVEN_FLOAT_FN_ACOSH_, F64B(x), 0, false)); }
double proven_float_atanh(double x) { FM_CM1(atanh, x); return F64D(fm_x(PROVEN_FLOAT_FN_ATANH_, F64B(x), 0, false)); }
double proven_float_erf(double x) { FM_CM1(erf, x); return F64D(fm_x(PROVEN_FLOAT_FN_ERF_, F64B(x), 0, false)); }
double proven_float_erfc(double x) { FM_CM1(erfc, x); return F64D(fm_x(PROVEN_FLOAT_FN_ERFC_, F64B(x), 0, false)); }
double proven_float_tgamma(double x) { FM_CM1(tgamma, x); return F64D(fm_x(PROVEN_FLOAT_FN_TGAMMA_, F64B(x), 0, false)); }
/* Gamma's sign from x's bits, with `mb` mantissa bits and an exponent biased by `bias`: negative
 * for -0, and for x < 0 not an integer whose |x| has an even whole part. */
static int fm_gamma_sign(u64 b, int mb, int bias) {
    const u64 top = (u64)1 << mb;
    const int e = (int)(b >> mb & (2u * (unsigned)bias + 1u)) - bias;
    const u64 m = (b & (top - 1)) | top;
    if (!(b >> (mb == 52 ? 63 : 31) & 1)) return 1;
    if (e < 0) return -1;                                   /* -0 and (-1, 0) */
    if (e >= mb || (m & ((top >> e) - 1)) == 0) return 1;     /* an integer, an infinity or a NaN */
    return m >> (mb - e) & 1 ? 1 : -1;
}

double proven_float_lgamma(double x) { FM_CM1(lgamma, x); return F64D(fm_x(PROVEN_FLOAT_FN_LGAMMA_, F64B(x), 0, false)); }
proven_float_lgamma_t proven_float_lgamma_sign(double x) { return (proven_float_lgamma_t){ proven_float_lgamma(x), fm_gamma_sign(F64B(x), 52, 1023) }; }
double proven_float_sinpi(double x) { FM_CM1(sinpi, x); return F64D(fm_x(PROVEN_FLOAT_FN_SINPI_, F64B(x), 0, false)); }
double proven_float_cospi(double x) { FM_CM1(cospi, x); return F64D(fm_x(PROVEN_FLOAT_FN_COSPI_, F64B(x), 0, false)); }
double proven_float_tanpi(double x) { FM_CM1(tanpi, x); return F64D(fm_x(PROVEN_FLOAT_FN_TANPI_, F64B(x), 0, false)); }
double proven_float_rsqrt(double x) { FM_CM1(rsqrt, x); return F64D(fm_x(PROVEN_FLOAT_FN_RSQRT_, F64B(x), 0, false)); }
double proven_float_pown(double x, proven_i64 n) {
#if PROVEN_CM
    if (fm_cm_ready() && fm_uabs(n) <= ((u64)1 << 53)) return F64D(fm_fix(F64B(proven_cm_pow_(x, (double)n)), F64B(x), 0, 1, false));
#endif
    return F64D(fm_x(PROVEN_FLOAT_FN_POWN_, F64B(x), (u64)n, false));
}
double proven_float_rootn(double x, proven_i64 n) { return F64D(fm_x(PROVEN_FLOAT_FN_ROOTN_, F64B(x), (u64)n, false)); }
double proven_float_compoundn(double x, proven_i64 n) { return F64D(fm_x(PROVEN_FLOAT_FN_COMPOUNDN_, F64B(x), (u64)n, false)); }

float proven_float32_exp2(float x) { FM_CM1F(exp2, x); return F32D(fm_x(PROVEN_FLOAT_FN_EXP2_, F32B(x), 0, true)); }
float proven_float32_exp10(float x) { FM_CM1F(exp10, x); return F32D(fm_x(PROVEN_FLOAT_FN_EXP10_, F32B(x), 0, true)); }
float proven_float32_expm1(float x) { FM_CM1F(expm1, x); return F32D(fm_x(PROVEN_FLOAT_FN_EXPM1_, F32B(x), 0, true)); }
float proven_float32_log2(float x) { FM_CM1F(log2, x); return F32D(fm_x(PROVEN_FLOAT_FN_LOG2_, F32B(x), 0, true)); }
float proven_float32_log10(float x) { FM_CM1F(log10, x); return F32D(fm_x(PROVEN_FLOAT_FN_LOG10_, F32B(x), 0, true)); }
float proven_float32_log1p(float x) { FM_CM1F(log1p, x); return F32D(fm_x(PROVEN_FLOAT_FN_LOG1P_, F32B(x), 0, true)); }
float proven_float32_cbrt(float x) { FM_CM1F(cbrt, x); return F32D(fm_x(PROVEN_FLOAT_FN_CBRT_, F32B(x), 0, true)); }
float proven_float32_hypot(float x, float y) { FM_CM2F(hypot, x, y); return F32D(fm_hypot(F32B(x), F32B(y), true)); }
float proven_float32_asin(float x) { FM_CM1F(asin, x); return F32D(fm_x(PROVEN_FLOAT_FN_ASIN_, F32B(x), 0, true)); }
float proven_float32_acos(float x) { FM_CM1F(acos, x); return F32D(fm_x(PROVEN_FLOAT_FN_ACOS_, F32B(x), 0, true)); }
float proven_float32_atan(float x) { FM_CM1F(atan, x); return F32D(fm_x(PROVEN_FLOAT_FN_ATAN_, F32B(x), 0, true)); }
float proven_float32_sinh(float x) { FM_CM1F(sinh, x); return F32D(fm_x(PROVEN_FLOAT_FN_SINH_, F32B(x), 0, true)); }
float proven_float32_cosh(float x) { FM_CM1F(cosh, x); return F32D(fm_x(PROVEN_FLOAT_FN_COSH_, F32B(x), 0, true)); }
float proven_float32_tanh(float x) { FM_CM1F(tanh, x); return F32D(fm_x(PROVEN_FLOAT_FN_TANH_, F32B(x), 0, true)); }
float proven_float32_asinh(float x) { FM_CM1F(asinh, x); return F32D(fm_x(PROVEN_FLOAT_FN_ASINH_, F32B(x), 0, true)); }
float proven_float32_acosh(float x) { FM_CM1F(acosh, x); return F32D(fm_x(PROVEN_FLOAT_FN_ACOSH_, F32B(x), 0, true)); }
float proven_float32_atanh(float x) { FM_CM1F(atanh, x); return F32D(fm_x(PROVEN_FLOAT_FN_ATANH_, F32B(x), 0, true)); }
float proven_float32_erf(float x) { FM_CM1F(erf, x); return F32D(fm_x(PROVEN_FLOAT_FN_ERF_, F32B(x), 0, true)); }
float proven_float32_erfc(float x) { FM_CM1F(erfc, x); return F32D(fm_x(PROVEN_FLOAT_FN_ERFC_, F32B(x), 0, true)); }
float proven_float32_tgamma(float x) { FM_CM1F(tgamma, x); return F32D(fm_x(PROVEN_FLOAT_FN_TGAMMA_, F32B(x), 0, true)); }
float proven_float32_lgamma(float x) { FM_CM1F(lgamma, x); return F32D(fm_x(PROVEN_FLOAT_FN_LGAMMA_, F32B(x), 0, true)); }
proven_float32_lgamma_t proven_float32_lgamma_sign(float x) { return (proven_float32_lgamma_t){ proven_float32_lgamma(x), fm_gamma_sign(F32B(x), 23, 127) }; }
float proven_float32_sinpi(float x) { FM_CM1F(sinpi, x); return F32D(fm_x(PROVEN_FLOAT_FN_SINPI_, F32B(x), 0, true)); }
float proven_float32_cospi(float x) { FM_CM1F(cospi, x); return F32D(fm_x(PROVEN_FLOAT_FN_COSPI_, F32B(x), 0, true)); }
float proven_float32_tanpi(float x) { FM_CM1F(tanpi, x); return F32D(fm_x(PROVEN_FLOAT_FN_TANPI_, F32B(x), 0, true)); }
float proven_float32_rsqrt(float x) { FM_CM1F(rsqrt, x); return F32D(fm_x(PROVEN_FLOAT_FN_RSQRT_, F32B(x), 0, true)); }
float proven_float32_pown(float x, proven_i64 n) {
#if PROVEN_CM
    if (fm_cm_ready() && fm_uabs(n) <= ((u64)1 << 24)) return F32D(fm_fix(F32B(proven_cm_powf_(x, (float)n)), F32B(x), 0, 1, true));
#endif
    return F32D(fm_x(PROVEN_FLOAT_FN_POWN_, F32B(x), (u64)n, true));
}
float proven_float32_rootn(float x, proven_i64 n) { return F32D(fm_x(PROVEN_FLOAT_FN_ROOTN_, F32B(x), (u64)n, true)); }
float proven_float32_compoundn(float x, proven_i64 n) {
#if PROVEN_CM
    if (fm_cm_ready() && fm_uabs(n) <= ((u64)1 << 24)) return F32D(fm_fix(F32B(proven_cm_compoundf_(x, (float)n)), F32B(x), 0, 1, true));
#endif
    return F32D(fm_x(PROVEN_FLOAT_FN_COMPOUNDN_, F32B(x), (u64)n, true));
}

bool proven_float_math_is_fpu_(void) { return fm_cm_ready(); }

// -----------------------------------------------------------------------------
// For tests: the integer path on the bits, whatever path the public functions take
// -----------------------------------------------------------------------------

proven_u64 proven_float_math_int_(int fn, bool b32, proven_u64 a, proven_u64 b) {
    switch (fn) {
    case PROVEN_FLOAT_FN_EXP_: return fm_exp(a, b32);
    case PROVEN_FLOAT_FN_LOG_: return fm_log(a, b32);
    case PROVEN_FLOAT_FN_SIN_: return fm_trig(a, b32, FM_SIN);
    case PROVEN_FLOAT_FN_COS_: return fm_trig(a, b32, FM_COS);
    case PROVEN_FLOAT_FN_TAN_: return fm_trig(a, b32, FM_TAN);
    case PROVEN_FLOAT_FN_ATAN2_: return fm_atan2(a, b, b32);
    case PROVEN_FLOAT_FN_POW_: return fm_pow(a, b, b32);
    default: return fn < PROVEN_FLOAT_FN_COUNT_ ? fm_x(fn, a, b, b32) : 0;
    }
}

/* For tests: the integer path's value at Ziv level k (0 .. FM_LEVELS - 1) against a more
 * precise evaluation (the next level, or 4 limbs more past the last), in 1/1024 units of level
 * k's last place, for an input the general code takes (finite, not an exact case); -1 when the
 * input is not one. This measures the bound the rounding test assumes (FM_G units). */
static bool fm_eval(mp_t *r, int fn, bool s, u64 a, u64 b, int n) {
    const fm_val x = fm_dec(a, s), y = fm_dec(b, s);
    mp_t xv, yv;
    if (fn > PROVEN_FLOAT_FN_POW_) {
        u64 out;
        if (fn >= PROVEN_FLOAT_FN_COUNT_ || fm_x_special(fn, s, a, b, &out)) return false;
        fm_x_eval(r, fn, s, a, b, n);
        return true;
    }
    switch (fn) {
    case PROVEN_FLOAT_FN_EXP_:
        if (x.cls != FC_FIN) return false;
        fm_mp_of(&xv, &x, 2);
        if (mp_top(&xv) >= 11) return false;
        mp_exp(r, &xv, n);
        return true;
    case PROVEN_FLOAT_FN_LOG_:
        if (x.cls != FC_FIN || x.neg || a == FMT_ONEB(s)) return false;
        fm_mp_of(&xv, &x, 2);
        mp_log(r, &xv, n);
        return true;
    case PROVEN_FLOAT_FN_SIN_: case PROVEN_FLOAT_FN_COS_: case PROVEN_FLOAT_FN_TAN_:
        if (x.cls != FC_FIN) return false;
        mp_trig(r, fn == PROVEN_FLOAT_FN_SIN_ ? FM_SIN : fn == PROVEN_FLOAT_FN_COS_ ? FM_COS : FM_TAN, x.mant, x.ex, x.neg, n);
        return true;
    case PROVEN_FLOAT_FN_ATAN2_:
        if (x.cls != FC_FIN || y.cls != FC_FIN) return false;
        fm_mp_of(&xv, &x, 2);
        fm_mp_of(&yv, &y, 2);
        mp_atan2(r, &xv, &yv, n);
        return true;
    default: {
        if (x.cls != FC_FIN || y.cls != FC_FIN || x.neg || a == FMT_ONEB(s)) return false;
        mp_t L, z;
        fm_mp_of(&xv, &x, 2);
        fm_mp_of(&yv, &y, 2);
        mp_log(&L, &xv, 2);
        mp_mul(&z, &L, &yv, 2);
        if (z.n && mp_top(&z) >= 11) return false;
        mp_pow_core(r, &xv, &yv, n);
        return true;
    }
    }
}

proven_i64 proven_float_math_level_gap_(int fn, bool b32, proven_u64 a, proven_u64 b, int k) {
    if (k < 0 || k >= FM_LEVELS) return -1;
    const int n1 = fm_level(b32, k), n2 = k + 1 < FM_LEVELS ? fm_level(b32, k + 1) : n1 + 4;
    mp_t r1, r2, d;
    if (!fm_eval(&r1, fn, b32, a, b, n1) || !fm_eval(&r2, fn, b32, a, b, n2)) return -1;
    if (!r1.n) return r2.n ? ((proven_i64)1 << 40) : 0;
    mp_sub(&d, &r2, &r1, n2);
    if (!d.n) return 0;
    const proven_i64 t = mp_top(&d) - r1.e;                 /* |d| in [2^t, 2^(t+1)) units */
    if (t >= 30) return (proven_i64)1 << 40;
    if (t < -12) return 0;
    /* the top 32 bits of d as a number of 1/1024 units */
    const u32 top = d.d[d.n - 1];
    const proven_i64 sh = t - 31 + 10;
    if (sh <= -32) return 0;
    return sh >= 0 ? (proven_i64)top << sh : (proven_i64)(top >> (-sh));
}
