/* SPDX-License-Identifier: MIT */
#include "proven_asm_x86_64.h"

/* P-256 on x86-64 with MULX, ADCX and ADOX: the field's product and square, and the three point
 * operations a scalar multiplication is made of. What crypto_ec.c does in C, on the same numbers
 * in the same form (Montgomery, R = 2^256, four words, the lowest first, below p); the point
 * operations below follow its functions line by line. proven_sys_field.h declares them.
 *
 * Constant time: the only branches are on counts the caller gives, the only addresses those of
 * its pointers and of the frame. A choice between two values is made by a conditional move or by
 * a mask. ops/checks/ct/asm-only.py reads the object code for exactly that.
 *
 * Inside this file a number is named by its address. The routines take rdi = where the result
 * goes, rsi = a, rbx = b, and keep rbp and rsp alone; r14 = 2^32 - 1 and r15 = 2^64 - 2^32 + 1, the
 * second and the highest word of p, are held throughout. A result may be an operand. */

#if PROVEN_ASM_X86_64
.text

/* One step of the reduction (P256_RED in crypto_ec.c): m, the lowest word, is cleared by adding
 * m p; m 2^32 goes into the two words above and m p_3 into the next two. */
#define RED(m, t1, t2, t3, t4, top) \
    mov m, %rax; shl $32, %rax; mov m, %rcx; shr $32, %rcx; mov m, %rdx; \
    add %rax, t1; adc %rcx, t2; mulx %r15, %rax, %rcx; adc %rax, t3; adc %rcx, t4; adc $0, top

/* t0..t4 += a * the word of b at `at`; T, free until now, takes the carry. The low halves go up
 * one carry chain and the high halves up the other. */
#define ROW(at, t0, t1, t2, t3, t4, T, Td) \
    mov at(%rbx), %rdx; xor Td, Td; \
    mulx   (%rsi), %rax, %rcx; adcx %rax, t0; adox %rcx, t1; \
    mulx  8(%rsi), %rax, %rcx; adcx %rax, t1; adox %rcx, t2; \
    mulx 16(%rsi), %rax, %rcx; adcx %rax, t2; adox %rcx, t3; \
    mulx 24(%rsi), %rax, %rcx; adcx %rax, t3; adox %rcx, t4; \
    adcx T, t4; adox T, T; adc $0, T

/* v0..v3 and top, below 2p: less p unless that borrows, to rdi. `x` is free. */
#define LAST(v0, v1, v2, v3, top, x) \
    mov v0, %rax; mov v1, %rcx; mov v2, %rdx; mov v3, x; \
    sub $-1, %rax; sbb %r14, %rcx; sbb $0, %rdx; sbb %r15, x; sbb $0, top; \
    cmovc v0, %rax; cmovc v1, %rcx; cmovc v2, %rdx; cmovc v3, x; \
    mov %rax, (%rdi); mov %rcx, 8(%rdi); mov %rdx, 16(%rdi); mov x, 24(%rdi)

PROVEN_ASM_LOCAL(p256_mul)
    mov (%rbx), %rdx
    mulx   (%rsi), %r8, %r9
    mulx  8(%rsi), %rax, %r10; add %rax, %r9
    mulx 16(%rsi), %rax, %r11; adc %rax, %r10
    mulx 24(%rsi), %rax, %r12; adc %rax, %r11
    adc $0, %r12
    xor %r13d, %r13d
    RED(%r8, %r9, %r10, %r11, %r12, %r13)
    ROW(8, %r9, %r10, %r11, %r12, %r13, %r8, %r8d)
    RED(%r9, %r10, %r11, %r12, %r13, %r8)
    ROW(16, %r10, %r11, %r12, %r13, %r8, %r9, %r9d)
    RED(%r10, %r11, %r12, %r13, %r8, %r9)
    ROW(24, %r11, %r12, %r13, %r8, %r9, %r10, %r10d)
    RED(%r11, %r12, %r13, %r8, %r9, %r10)
    LAST(%r12, %r13, %r8, %r9, %r10, %r11)
PROVEN_ASM_LOCAL_END(p256_mul)

/* A step of the reduction on the low four words alone: m's register takes the new highest one. */
#define RED4(m, t1, t2, t3) \
    mov m, %rax; shl $32, %rax; mov m, %rcx; shr $32, %rcx; mov m, %rdx; \
    add %rax, t1; adc %rcx, t2; mulx %rsi, %rax, m; adc %rax, t3; adc $0, m

/* rdi = rsi^2; rsi is lost. */
PROVEN_ASM_LOCAL(p256_sqr)
    /* the products of different words, each once */
    mov (%rsi), %rdx
    mulx  8(%rsi), %r9, %r10
    mulx 16(%rsi), %rax, %r11; add %rax, %r10
    mulx 24(%rsi), %rax, %r12; adc %rax, %r11
    adc $0, %r12
    mov 8(%rsi), %rdx
    xor %r13d, %r13d
    mulx 16(%rsi), %rax, %rcx; adcx %rax, %r11; adox %rcx, %r12
    mulx 24(%rsi), %rax, %rcx; adcx %rax, %r12; adox %rcx, %r13
    adc $0, %r13
    mov 16(%rsi), %rdx
    mulx 24(%rsi), %rax, %r14; add %rax, %r13
    adc $0, %r14
    /* doubled */
    xor %r15d, %r15d
    add %r9, %r9; adc %r10, %r10; adc %r11, %r11; adc %r12, %r12; adc %r13, %r13; adc %r14, %r14; adc %r15, %r15
    /* and the four squares */
    mov   (%rsi), %rdx; mulx %rdx, %r8, %rcx; add %rcx, %r9
    mov  8(%rsi), %rdx; mulx %rdx, %rax, %rcx; adc %rax, %r10; adc %rcx, %r11
    mov 16(%rsi), %rdx; mulx %rdx, %rax, %rcx; adc %rax, %r12; adc %rcx, %r13
    mov 24(%rsi), %rdx; mulx %rdx, %rax, %rcx; adc %rax, %r14; adc %rcx, %r15
    movabs $0xffffffff00000001, %rsi
    RED4(%r8, %r9, %r10, %r11)
    RED4(%r9, %r10, %r11, %r8)
    RED4(%r10, %r11, %r8, %r9)
    RED4(%r11, %r8, %r9, %r10)
    xor %ebx, %ebx
    add %r12, %r8; adc %r13, %r9; adc %r14, %r10; adc %r15, %r11; adc $0, %rbx
    mov $0xffffffff, %r14d
    mov %rsi, %r15
    LAST(%r8, %r9, %r10, %r11, %rbx, %r12)
PROVEN_ASM_LOCAL_END(p256_sqr)

PROVEN_ASM_LOCAL(p256_add)
    mov (%rsi), %r8; mov 8(%rsi), %r9; mov 16(%rsi), %r10; mov 24(%rsi), %r11
    xor %r12d, %r12d
    add (%rbx), %r8; adc 8(%rbx), %r9; adc 16(%rbx), %r10; adc 24(%rbx), %r11; adc $0, %r12
    LAST(%r8, %r9, %r10, %r11, %r12, %r13)
PROVEN_ASM_LOCAL_END(p256_add)

/* p, by mask, is added back when a - b borrows. */
PROVEN_ASM_LOCAL(p256_sub)
    mov (%rsi), %r8; mov 8(%rsi), %r9; mov 16(%rsi), %r10; mov 24(%rsi), %r11
    sub (%rbx), %r8; sbb 8(%rbx), %r9; sbb 16(%rbx), %r10; sbb 24(%rbx), %r11
    sbb %rax, %rax
    mov %r14, %rcx; and %rax, %rcx
    mov %r15, %rdx; and %rax, %rdx
    add %rax, %r8; adc %rcx, %r9; adc $0, %r10; adc %rdx, %r11
    mov %r8, (%rdi); mov %r9, 8(%rdi); mov %r10, 16(%rdi); mov %r11, 24(%rdi)
PROVEN_ASM_LOCAL_END(p256_sub)

#define CONSTANTS mov $0xffffffff, %r14d; movabs $0xffffffff00000001, %r15
#define M(o, a, b) lea o, %rdi; lea a, %rsi; lea b, %rbx; call p256_mul
#define Q(o, a) lea o, %rdi; lea a, %rsi; call p256_sqr
#define A(o, a, b) lea o, %rdi; lea a, %rsi; lea b, %rbx; call p256_add
#define S(o, a, b) lea o, %rdi; lea a, %rsi; lea b, %rbx; call p256_sub

/* void proven_sys_p256_mul(uint64_t o[4], const uint64_t a[4], const uint64_t b[4]) */
PROVEN_ASM_FUNCTION(proven_sys_p256_mul, 8)
    mov %rdx, %rbx
    CONSTANTS
    call p256_mul
PROVEN_ASM_END(proven_sys_p256_mul, 8)

/* void proven_sys_p256_sqr_n(uint64_t o[4], const uint64_t a[4], size_t n), n at least 1 */
PROVEN_ASM_FUNCTION(proven_sys_p256_sqr_n, 8)
    mov %rdx, %rbp
1:  call p256_sqr
    mov %rdi, %rsi
    dec %rbp
    jnz 1b
PROVEN_ASM_END(proven_sys_p256_sqr_n, 8)

/* A point's coordinates are PROVEN_SYS_P256_STRIDE bytes apart (crypto_ec.c's have room for P-384). */
#define STRIDE 48
#define AT(n) (32 * (n))(%rsp)
#define COPY(from, to) \
    movdqu from, %xmm0; movdqu 16 + from, %xmm1; movdqu %xmm0, to; movdqu %xmm1, 16 + to

#define T0 AT(0)
#define T1 AT(1)
#define T2 AT(2)
#define T3 AT(3)
#define T4 AT(4)
#define X3 AT(5)
#define Y3 AT(6)
#define Z3 AT(7)
#define PX AT(8)
#define PY AT(9)
#define PZ AT(10)
#define QX AT(11)
#define QY AT(12)
#define QZ AT(13)
#define B  AT(14)
#define FRAME (32 * 15 + 8)
#define OUT (32 * 15)(%rsp)

/* void proven_sys_p256_point_add(uint64_t *out, const uint64_t *p, const uint64_t *q, const uint64_t b[4])
 * ec_add: the complete addition, projective. */
PROVEN_ASM_FUNCTION(proven_sys_p256_point_add, FRAME)
    mov %rdi, OUT
    COPY(0(%rsi), PX); COPY(STRIDE(%rsi), PY); COPY(2 * STRIDE(%rsi), PZ)
    COPY(0(%rdx), QX); COPY(STRIDE(%rdx), QY); COPY(2 * STRIDE(%rdx), QZ)
    COPY(0(%rcx), B)
    CONSTANTS
    M(T0, PX, QX); M(T1, PY, QY); M(T2, PZ, QZ)
    A(T3, PX, PY); A(T4, QX, QY); M(T3, T3, T4)
    A(T4, T0, T1); S(T3, T3, T4); A(T4, PY, PZ)
    A(X3, QY, QZ); M(T4, T4, X3); A(X3, T1, T2)
    S(T4, T4, X3); A(X3, PX, PZ); A(Y3, QX, QZ)
    M(X3, X3, Y3); A(Y3, T0, T2); S(Y3, X3, Y3)
    M(Z3, B, T2); S(X3, Y3, Z3); A(Z3, X3, X3)
    A(X3, X3, Z3); S(Z3, T1, X3); A(X3, T1, X3)
    M(Y3, B, Y3); A(T1, T2, T2); A(T2, T1, T2)
    S(Y3, Y3, T2); S(Y3, Y3, T0); A(T1, Y3, Y3)
    A(Y3, T1, Y3); A(T1, T0, T0); A(T0, T1, T0)
    S(T0, T0, T2); M(T1, T4, Y3); M(T2, T0, Y3)
    M(Y3, X3, Z3); A(Y3, Y3, T2); M(X3, T3, X3)
    S(X3, X3, T1); M(Z3, T4, Z3); M(T1, T3, T0)
    A(Z3, Z3, T1)
    mov OUT, %rdi
    COPY(X3, 0(%rdi)); COPY(Y3, STRIDE(%rdi)); COPY(Z3, 2 * STRIDE(%rdi))
PROVEN_ASM_END(proven_sys_p256_point_add, FRAME)

/* void proven_sys_p256_point_add_affine(uint64_t *out, const uint64_t *p, const uint64_t xy[8], const uint64_t b[4])
 * ec_add_affine: the same with the second point affine, x and y side by side. */
PROVEN_ASM_FUNCTION(proven_sys_p256_point_add_affine, FRAME)
    mov %rdi, OUT
    COPY(0(%rsi), PX); COPY(STRIDE(%rsi), PY); COPY(2 * STRIDE(%rsi), PZ)
    COPY(0(%rdx), QX); COPY(32(%rdx), QY)
    COPY(0(%rcx), B)
    CONSTANTS
    M(T0, PX, QX); M(T1, PY, QY); A(T3, QX, QY)
    A(T4, PX, PY); M(T3, T3, T4); A(T4, T0, T1)
    S(T3, T3, T4); M(T4, QY, PZ); A(T4, T4, PY)
    M(Y3, QX, PZ); A(Y3, Y3, PX); M(Z3, B, PZ)
    S(X3, Y3, Z3); A(Z3, X3, X3); A(X3, X3, Z3)
    S(Z3, T1, X3); A(X3, T1, X3); M(Y3, B, Y3)
    A(T1, PZ, PZ); A(T2, T1, PZ); S(Y3, Y3, T2)
    S(Y3, Y3, T0); A(T1, Y3, Y3); A(Y3, T1, Y3)
    A(T1, T0, T0); A(T0, T1, T0); S(T0, T0, T2)
    M(T1, T4, Y3); M(T2, T0, Y3); M(Y3, X3, Z3)
    A(Y3, Y3, T2); M(X3, T3, X3); S(X3, X3, T1)
    M(Z3, T4, Z3); M(T1, T3, T0); A(Z3, Z3, T1)
    mov OUT, %rdi
    COPY(X3, 0(%rdi)); COPY(Y3, STRIDE(%rdi)); COPY(Z3, 2 * STRIDE(%rdi))
PROVEN_ASM_END(proven_sys_p256_point_add_affine, FRAME)

/* ec_jac_double's names, in the same frame */
#define DELTA T0
#define GAMMA T1
#define BETA T2
#define ALPHA T3
#define T T4

/* void proven_sys_p256_jacobian_double_n(uint64_t *p, size_t n), n at least 1
 * ec_jac_double, n times in place. */
PROVEN_ASM_FUNCTION(proven_sys_p256_jacobian_double_n, FRAME)
    mov %rdi, OUT
    mov %rsi, %rbp
    COPY(0(%rdi), PX); COPY(STRIDE(%rdi), PY); COPY(2 * STRIDE(%rdi), PZ)
    CONSTANTS
1:  Q(DELTA, PZ); Q(GAMMA, PY); M(BETA, PX, GAMMA)
    S(T, PX, DELTA); A(ALPHA, PX, DELTA); M(ALPHA, ALPHA, T)
    A(T, ALPHA, ALPHA); A(ALPHA, T, ALPHA)
    A(BETA, BETA, BETA); A(BETA, BETA, BETA)
    Q(PX, ALPHA); S(PX, PX, BETA); S(PX, PX, BETA)
    A(PZ, PY, PZ); Q(PZ, PZ); S(PZ, PZ, GAMMA); S(PZ, PZ, DELTA)
    S(T, BETA, PX); M(PY, ALPHA, T)
    Q(GAMMA, GAMMA); A(GAMMA, GAMMA, GAMMA); A(GAMMA, GAMMA, GAMMA); A(GAMMA, GAMMA, GAMMA)
    S(PY, PY, GAMMA)
    dec %rbp
    jnz 1b
    mov OUT, %rdi
    COPY(PX, 0(%rdi)); COPY(PY, STRIDE(%rdi)); COPY(PZ, 2 * STRIDE(%rdi))
PROVEN_ASM_END(proven_sys_p256_jacobian_double_n, FRAME)

#endif
