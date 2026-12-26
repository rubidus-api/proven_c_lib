/* SPDX-License-Identifier: MIT */
#include "proven_asm_x86_64.h"

/* Curve25519's field on x86-64 with MULX, ADCX and ADOX, and X25519's ladder on it: what
 * proven_crypto_x25519 in crypto_25519.c does in C. proven_sys_field.h declares the functions.
 *
 * A number is four words, the lowest first, anywhere below 2^256 and not reduced further: what goes
 * past 2^256 comes back as 38 times itself, 2^256 being 38 modulo p = 2^255 - 19.
 *
 * Constant time: the only branches are on counts, the only addresses those of the pointers, of the
 * frame, and of the scalar's byte that a count names. Two points change places by a mask.
 * ops/checks/ct/asm-only.py reads the object code for exactly that.
 *
 * The routines take rdi = where the result goes, rsi = a, rbx = b, and keep rbp, rsp and the vector
 * registers alone. A result may be an operand. */

#if PROVEN_ASM_X86_64
.text

/* r8..r15 = a product: the upper half times 38 onto the lower, to rdi. What that carries out is at
 * most 38, so its own 38-fold is small, and once that has carried the lowest word is small as well. */
#define FOLD \
    mov $38, %edx; xor %ecx, %ecx; \
    mulx %r12, %rax, %rbx; adcx %rax, %r8; adox %rbx, %r9; \
    mulx %r13, %rax, %rbx; adcx %rax, %r9; adox %rbx, %r10; \
    mulx %r14, %rax, %rbx; adcx %rax, %r10; adox %rbx, %r11; \
    mulx %r15, %rax, %rbx; adcx %rax, %r11; adox %rcx, %rbx; adcx %rcx, %rbx; \
    FOLD_TOP(%rbx)

/* r8..r11 and `top`, at most a few thousand, above them. */
#define FOLD_TOP(top) \
    imul $38, top, top; \
    add top, %r8; adc $0, %r9; adc $0, %r10; adc $0, %r11; \
    sbb %rax, %rax; and $38, %eax; add %rax, %r8; \
    mov %r8, (%rdi); mov %r9, 8(%rdi); mov %r10, 16(%rdi); mov %r11, 24(%rdi)

/* t0..t4 += a * the word of b at `at`; t4 is new. */
#define ROW(at, t0, t1, t2, t3, t4) \
    mov at(%rbx), %rdx; xor %ecx, %ecx; \
    mulx   (%rsi), %rax, %r15; adcx %rax, t0; adox %r15, t1; \
    mulx  8(%rsi), %rax, %r15; adcx %rax, t1; adox %r15, t2; \
    mulx 16(%rsi), %rax, %r15; adcx %rax, t2; adox %r15, t3; \
    mulx 24(%rsi), %rax, t4; adcx %rax, t3; adox %rcx, t4; adcx %rcx, t4

PROVEN_ASM_LOCAL(f25519_mul)
    mov (%rbx), %rdx
    mulx   (%rsi), %r8, %r9
    mulx  8(%rsi), %rax, %r10; add %rax, %r9
    mulx 16(%rsi), %rax, %r11; adc %rax, %r10
    mulx 24(%rsi), %rax, %r12; adc %rax, %r11
    adc $0, %r12
    ROW(8, %r9, %r10, %r11, %r12, %r13)
    ROW(16, %r10, %r11, %r12, %r13, %r14)
    ROW(24, %r11, %r12, %r13, %r14, %r15)
    FOLD
PROVEN_ASM_LOCAL_END(f25519_mul)

PROVEN_ASM_LOCAL(f25519_sqr)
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
    FOLD
PROVEN_ASM_LOCAL_END(f25519_sqr)

/* rdi = rsi * 121665, the curve's (A - 2) / 4 */
PROVEN_ASM_LOCAL(f25519_mul_a24)
    mov $121665, %edx
    mulx   (%rsi), %r8, %r9
    mulx  8(%rsi), %rax, %r10; add %rax, %r9
    mulx 16(%rsi), %rax, %r11; adc %rax, %r10
    mulx 24(%rsi), %rax, %r12; adc %rax, %r11
    adc $0, %r12
    FOLD_TOP(%r12)
PROVEN_ASM_LOCAL_END(f25519_mul_a24)

/* A sum or a difference that leaves the four words does so by one; the 38 for it can do so once
 * more, and then the lowest word has room for the second 38. */
#define ADD(o, a, b) \
    mov a, %r8; mov 8 + a, %r9; mov 16 + a, %r10; mov 24 + a, %r11; \
    add b, %r8; adc 8 + b, %r9; adc 16 + b, %r10; adc 24 + b, %r11; sbb %rax, %rax; and $38, %eax; \
    add %rax, %r8; adc $0, %r9; adc $0, %r10; adc $0, %r11; sbb %rax, %rax; and $38, %eax; add %rax, %r8; \
    mov %r8, o; mov %r9, 8 + o; mov %r10, 16 + o; mov %r11, 24 + o
#define SUB(o, a, b) \
    mov a, %r8; mov 8 + a, %r9; mov 16 + a, %r10; mov 24 + a, %r11; \
    sub b, %r8; sbb 8 + b, %r9; sbb 16 + b, %r10; sbb 24 + b, %r11; sbb %rax, %rax; and $38, %eax; \
    sub %rax, %r8; sbb $0, %r9; sbb $0, %r10; sbb $0, %r11; sbb %rax, %rax; and $38, %eax; sub %rax, %r8; \
    mov %r8, o; mov %r9, 8 + o; mov %r10, 16 + o; mov %r11, 24 + o

/* void proven_sys_25519_mul(uint64_t o[4], const uint64_t a[4], const uint64_t b[4]) */
PROVEN_ASM_FUNCTION(proven_sys_25519_mul, 8)
    mov %rdx, %rbx
    call f25519_mul
PROVEN_ASM_END(proven_sys_25519_mul, 8)

/* void proven_sys_25519_sqr_n(uint64_t o[4], const uint64_t a[4], size_t n), n at least 1 */
PROVEN_ASM_FUNCTION(proven_sys_25519_sqr_n, 8)
    mov %rdx, %rbp
1:  call f25519_sqr
    mov %rdi, %rsi
    dec %rbp
    jnz 1b
PROVEN_ASM_END(proven_sys_25519_sqr_n, 8)

#define AT(n) 32 * (n)(%rsp)
#define X1 AT(0)
#define X2 AT(1)
#define Z2 AT(2)
#define X3 AT(3)
#define Z3 AT(4)
#define A  AT(5)
#define B  AT(6)
#define C  AT(7)
#define D  AT(8)
#define AA AT(9)
#define BB AT(10)
#define E  AT(11)
#define T  AT(12)
#define NUMBERS 13
#define OUT    32 * NUMBERS(%rsp)
#define SCALAR 32 * NUMBERS + 8(%rsp)
#define SWAP   32 * NUMBERS + 16(%rsp)
#define FRAME (32 * NUMBERS + 24)

#define M(o, a, b) lea o, %rdi; lea a, %rsi; lea b, %rbx; call f25519_mul
#define Q(o, a) lea o, %rdi; lea a, %rsi; call f25519_sqr

/* p and q change places where the mask in xmm5 is all ones */
#define CSWAP(p, q) CSWAP_HALF(p, q); CSWAP_HALF(16 + p, 16 + q)
#define CSWAP_HALF(p, q) \
    movdqu p, %xmm0; movdqu q, %xmm1; movdqa %xmm0, %xmm2; pxor %xmm1, %xmm2; pand %xmm5, %xmm2; \
    pxor %xmm2, %xmm0; pxor %xmm2, %xmm1; movdqu %xmm0, p; movdqu %xmm1, q
#define MASK(from) \
    xor %edx, %edx; sub from, %rdx; movq %rdx, %xmm5; punpcklqdq %xmm5, %xmm5

/* void proven_sys_x25519_ladder(uint64_t xz[8], const uint8_t k[32], const uint64_t u[4])
 * k clamped, u below 2^255. xz is X, then Z, of k times the point: the answer is X / Z. */
PROVEN_ASM_FUNCTION(proven_sys_x25519_ladder, FRAME)
    mov %rdi, OUT
    mov %rsi, SCALAR
    movdqu (%rdx), %xmm0; movdqu 16(%rdx), %xmm1
    movdqu %xmm0, X1; movdqu %xmm1, 16 + X1
    movdqu %xmm0, X3; movdqu %xmm1, 16 + X3
    pxor %xmm0, %xmm0
    movdqu %xmm0, X2; movdqu %xmm0, 16 + X2
    movdqu %xmm0, Z2; movdqu %xmm0, 16 + Z2
    movdqu %xmm0, Z3; movdqu %xmm0, 16 + Z3
    movq $1, X2
    movq $1, Z3
    movq $0, SWAP
    mov $254, %ebp                                         /* the bit; bit 255 of k is not part of it */
1:  mov SCALAR, %rsi
    mov %ebp, %eax
    shr $3, %eax
    movzbl (%rsi, %rax), %eax
    mov %ebp, %ecx
    and $7, %ecx
    shr %cl, %eax
    and $1, %eax
    mov SWAP, %rcx
    mov %rax, SWAP
    xor %rax, %rcx
    MASK(%rcx)
    CSWAP(X2, X3)
    CSWAP(Z2, Z3)
    ADD(A, X2, Z2)
    SUB(B, X2, Z2)
    ADD(C, X3, Z3)
    SUB(D, X3, Z3)
    M(D, D, A)
    M(C, C, B)
    Q(AA, A)
    Q(BB, B)
    ADD(X3, D, C)
    SUB(Z3, D, C)
    Q(X3, X3)
    Q(Z3, Z3)
    M(Z3, Z3, X1)
    M(X2, AA, BB)
    SUB(E, AA, BB)
    lea T, %rdi; lea E, %rsi; call f25519_mul_a24
    ADD(T, T, AA)
    M(Z2, E, T)
    sub $1, %ebp
    jnc 1b
    MASK(SWAP)
    CSWAP(X2, X3)
    CSWAP(Z2, Z3)
    mov OUT, %rdi
    movdqu X2, %xmm0; movdqu 16 + X2, %xmm1; movdqu Z2, %xmm2; movdqu 16 + Z2, %xmm3
    movdqu %xmm0, (%rdi); movdqu %xmm1, 16(%rdi); movdqu %xmm2, 32(%rdi); movdqu %xmm3, 48(%rdi)
    /* nothing of the secret stays in the frame or in a vector register */
    pxor %xmm0, %xmm0; pxor %xmm1, %xmm1; pxor %xmm2, %xmm2; pxor %xmm3, %xmm3; pxor %xmm5, %xmm5
    mov $(FRAME / 8), %ecx
    mov %rsp, %rdi
    xor %eax, %eax
2:  mov %rax, (%rdi)
    add $8, %rdi
    dec %ecx
    jnz 2b
PROVEN_ASM_END(proven_sys_x25519_ladder, FRAME)

#endif
