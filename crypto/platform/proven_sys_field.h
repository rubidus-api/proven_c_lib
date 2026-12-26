/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_SYS_FIELD_H
#define PROVEN_SYS_FIELD_H

#include <stddef.h>
#include <stdint.h>
#include "proven_asm_x86_64.h"

/* The fields of P-256 and Curve25519, and the long products of RSA, in assembly: x86-64 with BMI2 and ADX, which
 * proven_sys_mp_available answers for. Constant time.
 *
 * They are in proven_sys_p256_x86_64.S, proven_sys_25519_x86_64.S and proven_sys_mp_x86_64.S. A
 * build that compiles these three defines PROVEN_CRYPTO_ASM as 1 for the C sources; without it the C code does all the work and
 * nothing here is referred to, so a build that knows only C files still links. */
#if defined(PROVEN_CRYPTO_ASM) && PROVEN_CRYPTO_ASM && PROVEN_ASM_X86_64 && !defined(PROVEN_FREESTANDING)
#define PROVEN_SYS_FIELD 1
#else
#define PROVEN_SYS_FIELD 0
#endif

#if PROVEN_SYS_FIELD
/* P-256: Montgomery form with R = 2^256, four words, the lowest first, below p. A result may be an
 * operand. A point is three coordinates PROVEN_SYS_P256_STRIDE bytes apart. */
#define PROVEN_SYS_P256_STRIDE 48
void proven_sys_p256_mul(uint64_t o[4], const uint64_t a[4], const uint64_t b[4]);
void proven_sys_p256_sqr_n(uint64_t o[4], const uint64_t a[4], size_t n);                        /* a^(2^n), n at least 1 */
/* Complete additions of projective points; `b` is the curve's. The second takes x and y alone. */
void proven_sys_p256_point_add(uint64_t *out, const uint64_t *p, const uint64_t *q, const uint64_t b[4]);
void proven_sys_p256_point_add_affine(uint64_t *out, const uint64_t *p, const uint64_t xy[8], const uint64_t b[4]);
/* A Jacobian point doubled n times in place, n at least 1. */
void proven_sys_p256_jacobian_double_n(uint64_t *p, size_t n);

/* Curve25519: four words, the lowest first, anywhere below 2^256. A result may be an operand. */
void proven_sys_25519_mul(uint64_t o[4], const uint64_t a[4], const uint64_t b[4]);
void proven_sys_25519_sqr_n(uint64_t o[4], const uint64_t a[4], size_t n);                       /* a^(2^n), n at least 1 */
/* X25519's ladder: X, then Z, of k times the point at u. k is clamped, u below 2^255. */
void proven_sys_x25519_ladder(uint64_t xz[8], const uint8_t k[32], const uint64_t u[4]);

/* Any odd modulus n of 8 `blocks` words, two blocks or more, the lowest word first, and numbers
 * below it: a b / 2^(512 blocks) mod n, and n squarings of that kind, n at least 1. A result may
 * be an operand. What `t` holds afterwards is for the caller to wipe. */
typedef struct {
    const uint64_t *n;
    uint64_t *t;                                 /* 16 blocks + 8 words to work in */
    uint64_t n0inv;                              /* -1/n mod 2^64 */
    size_t blocks;
} proven_sys_mp_args_t;
void proven_sys_mp_montmul(uint64_t *out, const uint64_t *a, const uint64_t *b, const proven_sys_mp_args_t *m);
void proven_sys_mp_montsqr_n(uint64_t *out, const uint64_t *a, size_t n, const proven_sys_mp_args_t *m);
#endif

#endif
