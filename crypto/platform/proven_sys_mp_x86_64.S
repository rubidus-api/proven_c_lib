/* SPDX-License-Identifier: MIT */
#include "proven_asm_x86_64.h"

/* Montgomery products and squares of long numbers on x86-64 with MULX, ADCX and ADOX: what
 * proven_crypto_mp_montmul and _montsqr do in C, for moduli of 16, 24, 32 ... words. RSA and
 * finite-field Diffie-Hellman are made of these. proven_sys_field.h declares them.
 *
 * Numbers are cut into blocks of eight words, the lowest first. mp_block multiplies two blocks and
 * adds two more numbers of eight words, which always fits in sixteen: one of the two is in memory,
 * where the low half of the result replaces it, and the other in registers, where the high half
 * replaces it and is ready for the next block to the left. Everything else is loops around that.
 *
 * Constant time: the only branches are on counts of blocks and of squarings, the only addresses
 * those of the caller's pointers. The result is chosen by conditional moves.
 *
 * In the routines: rdi = the place in the double-length number, rsi and rbx = the two factors,
 * r8 to r15 = the eight words carried to the left. rax, rcx, rdx and rbp are lost. */

#if PROVEN_ASM_X86_64
.text

/* r1..r7 += the rest of a row, word j of the block at rsi times rdx; the new highest word goes
 * into r0, whose old value is already stored. Low halves go up the CF chain, high halves up OF. */
#define REST(r0, r1, r2, r3, r4, r5, r6, r7) \
    adox %rcx, r1; mulx  8(%rsi), %rax, %rcx; adcx %rax, r1; \
    adox %rcx, r2; mulx 16(%rsi), %rax, %rcx; adcx %rax, r2; \
    adox %rcx, r3; mulx 24(%rsi), %rax, %rcx; adcx %rax, r3; \
    adox %rcx, r4; mulx 32(%rsi), %rax, %rcx; adcx %rax, r4; \
    adox %rcx, r5; mulx 40(%rsi), %rax, %rcx; adcx %rax, r5; \
    adox %rcx, r6; mulx 48(%rsi), %rax, %rcx; adcx %rax, r6; \
    adox %rcx, r7; mulx 56(%rsi), %rax, r0;   adcx %rax, r7; \
    adcx %rbp, r0; adox %rbp, r0

#define ROW(at, r0, r1, r2, r3, r4, r5, r6, r7) \
    mov at(%rbx), %rdx; xor %ebp, %ebp; \
    mulx (%rsi), %rax, %rcx; adcx %rax, r0; adox at(%rdi), r0; mov r0, at(%rdi); \
    REST(r0, r1, r2, r3, r4, r5, r6, r7)

/* rdi[0..8) + r8..r15 + rsi[0..8) * rbx[0..8): the low half to rdi[0..8), the high half to r8..r15. */
PROVEN_ASM_LOCAL(mp_block)
    ROW( 0, %r8, %r9, %r10, %r11, %r12, %r13, %r14, %r15)
    ROW( 8, %r9, %r10, %r11, %r12, %r13, %r14, %r15, %r8)
    ROW(16, %r10, %r11, %r12, %r13, %r14, %r15, %r8, %r9)
    ROW(24, %r11, %r12, %r13, %r14, %r15, %r8, %r9, %r10)
    ROW(32, %r12, %r13, %r14, %r15, %r8, %r9, %r10, %r11)
    ROW(40, %r13, %r14, %r15, %r8, %r9, %r10, %r11, %r12)
    ROW(48, %r14, %r15, %r8, %r9, %r10, %r11, %r12, %r13)
    ROW(56, %r15, %r8, %r9, %r10, %r11, %r12, %r13, %r14)
PROVEN_ASM_LOCAL_END(mp_block)

/* One step of the reduction: m makes the lowest word zero when m n is added; m is stored where
 * that word was, for the blocks of n above this one. */
#define STEP(at, r0, r1, r2, r3, r4, r5, r6, r7) \
    mov r0, %rdx; imul %rbx, %rdx; mov %rdx, at(%rdi); xor %ebp, %ebp; \
    mulx (%rsi), %rax, %rcx; adcx %rax, r0; \
    REST(r0, r1, r2, r3, r4, r5, r6, r7)

/* The lowest block of the reduction: rdi[0..8) in r8..r15, rsi = n, rbx = -1/n mod 2^64. */
PROVEN_ASM_LOCAL(mp_reduce)
    STEP( 0, %r8, %r9, %r10, %r11, %r12, %r13, %r14, %r15)
    STEP( 8, %r9, %r10, %r11, %r12, %r13, %r14, %r15, %r8)
    STEP(16, %r10, %r11, %r12, %r13, %r14, %r15, %r8, %r9)
    STEP(24, %r11, %r12, %r13, %r14, %r15, %r8, %r9, %r10)
    STEP(32, %r12, %r13, %r14, %r15, %r8, %r9, %r10, %r11)
    STEP(40, %r13, %r14, %r15, %r8, %r9, %r10, %r11, %r12)
    STEP(48, %r14, %r15, %r8, %r9, %r10, %r11, %r12, %r13)
    STEP(56, %r15, %r8, %r9, %r10, %r11, %r12, %r13, %r14)
PROVEN_ASM_LOCAL_END(mp_reduce)

/* rdi[0..8) + the products of different words of rsi[0..8), each once: the low half to rdi[0..8),
 * the high half to r8..r15. rbx[1..8) is free. Word k of the sum is in r(k) from 8 up and, before
 * that, word 1 to 7 in r9 to r15. */
PROVEN_ASM_LOCAL(mp_triangle)
    mov (%rsi), %rdx
    mulx  8(%rsi), %r9, %r10
    mulx 16(%rsi), %rax, %r11; add %rax, %r10
    mulx 24(%rsi), %rax, %r12; adc %rax, %r11
    mulx 32(%rsi), %rax, %r13; adc %rax, %r12
    mulx 40(%rsi), %rax, %r14; adc %rax, %r13
    mulx 48(%rsi), %rax, %r15; adc %rax, %r14
    mulx 56(%rsi), %rax, %r8;  adc %rax, %r15
    adc $0, %r8
    mov %r9, 8(%rbx); mov %r10, 16(%rbx)
    mov 8(%rsi), %rdx; xor %ebp, %ebp
    mulx 16(%rsi), %rax, %rcx; adcx %rax, %r11; adox %rcx, %r12
    mulx 24(%rsi), %rax, %rcx; adcx %rax, %r12; adox %rcx, %r13
    mulx 32(%rsi), %rax, %rcx; adcx %rax, %r13; adox %rcx, %r14
    mulx 40(%rsi), %rax, %rcx; adcx %rax, %r14; adox %rcx, %r15
    mulx 48(%rsi), %rax, %rcx; adcx %rax, %r15; adox %rcx, %r8
    mulx 56(%rsi), %rax, %r9;  adcx %rax, %r8;  adcx %rbp, %r9; adox %rbp, %r9
    mov %r11, 24(%rbx); mov %r12, 32(%rbx)
    mov 16(%rsi), %rdx; xor %ebp, %ebp
    mulx 24(%rsi), %rax, %rcx; adcx %rax, %r13; adox %rcx, %r14
    mulx 32(%rsi), %rax, %rcx; adcx %rax, %r14; adox %rcx, %r15
    mulx 40(%rsi), %rax, %rcx; adcx %rax, %r15; adox %rcx, %r8
    mulx 48(%rsi), %rax, %rcx; adcx %rax, %r8;  adox %rcx, %r9
    mulx 56(%rsi), %rax, %r10; adcx %rax, %r9;  adcx %rbp, %r10; adox %rbp, %r10
    mov %r13, 40(%rbx); mov %r14, 48(%rbx)
    mov 24(%rsi), %rdx; xor %ebp, %ebp
    mulx 32(%rsi), %rax, %rcx; adcx %rax, %r15; adox %rcx, %r8
    mulx 40(%rsi), %rax, %rcx; adcx %rax, %r8;  adox %rcx, %r9
    mulx 48(%rsi), %rax, %rcx; adcx %rax, %r9;  adox %rcx, %r10
    mulx 56(%rsi), %rax, %r11; adcx %rax, %r10; adcx %rbp, %r11; adox %rbp, %r11
    mov %r15, 56(%rbx)
    mov 32(%rsi), %rdx; xor %ebp, %ebp
    mulx 40(%rsi), %rax, %rcx; adcx %rax, %r9;  adox %rcx, %r10
    mulx 48(%rsi), %rax, %rcx; adcx %rax, %r10; adox %rcx, %r11
    mulx 56(%rsi), %rax, %r12; adcx %rax, %r11; adcx %rbp, %r12; adox %rbp, %r12
    mov 40(%rsi), %rdx; xor %ebp, %ebp
    mulx 48(%rsi), %rax, %rcx; adcx %rax, %r11; adox %rcx, %r12
    mulx 56(%rsi), %rax, %r13; adcx %rax, %r12; adcx %rbp, %r13; adox %rbp, %r13
    mov 48(%rsi), %rdx
    mulx 56(%rsi), %rax, %r14; add %rax, %r13; adc $0, %r14
    xor %r15d, %r15d
    mov  8(%rbx), %rax; add %rax,  8(%rdi)
    mov 16(%rbx), %rax; adc %rax, 16(%rdi)
    mov 24(%rbx), %rax; adc %rax, 24(%rdi)
    mov 32(%rbx), %rax; adc %rax, 32(%rdi)
    mov 40(%rbx), %rax; adc %rax, 40(%rdi)
    mov 48(%rbx), %rax; adc %rax, 48(%rdi)
    mov 56(%rbx), %rax; adc %rax, 56(%rdi)
    adc $0, %r8; adc $0, %r9; adc $0, %r10; adc $0, %r11; adc $0, %r12; adc $0, %r13; adc $0, %r14; adc $0, %r15
PROVEN_ASM_LOCAL_END(mp_triangle)

/* The frame. OUT, A, B: the caller's. N, T, INV, BLOCKS: from proven_sys_mp_args_t. */
#define OUT 0(%rsp)
#define A 8(%rsp)
#define B 16(%rsp)                              /* or how many squares are left */
#define N 24(%rsp)
#define T 32(%rsp)
#define INV 40(%rsp)
#define BLOCKS 48(%rsp)
#define OUTER 56(%rsp)
#define INNER 64(%rsp)
#define TOP 72(%rsp)
#define FRAME 88

#define ENTER \
    mov %rdi, OUT; mov %rsi, A; mov %rdx, B; \
    mov (%rcx), %rax; mov %rax, N; mov 8(%rcx), %rax; mov %rax, T; \
    mov 16(%rcx), %rax; mov %rax, INV; mov 24(%rcx), %rax; mov %rax, BLOCKS

#define STORE(p) \
    mov %r8, (p); mov %r9, 8(p); mov %r10, 16(p); mov %r11, 24(p); \
    mov %r12, 32(p); mov %r13, 40(p); mov %r14, 48(p); mov %r15, 56(p)
#define LOAD(p) \
    mov (p), %r8; mov 8(p), %r9; mov 16(p), %r10; mov 24(p), %r11; \
    mov 32(p), %r12; mov 40(p), %r13; mov 48(p), %r14; mov 56(p), %r15
#define ZERO \
    xor %r8d, %r8d; xor %r9d, %r9d; xor %r10d, %r10d; xor %r11d, %r11d; \
    xor %r12d, %r12d; xor %r13d, %r13d; xor %r14d, %r14d; xor %r15d, %r15d
/* The low half of T to zero, rdi = T; the products add to it. */
#define CLEAR \
    ZERO; mov T, %rdi; mov BLOCKS, %rcx; mov %rdi, %rax; \
8:  STORE(%rax); add $64, %rax; dec %rcx; jnz 8b

/* OUT = T / 2^(512 blocks) mod n, for T below n 2^(512 blocks). */
#define REDUCE \
    mov T, %rdi; mov BLOCKS, %rax; mov %rax, OUTER; movq $0, TOP; \
3:  LOAD(%rdi); mov N, %rsi; mov INV, %rbx; \
    call mp_reduce; \
    mov %rdi, %rbx; add $64, %rdi; mov BLOCKS, %rax; dec %rax; mov %rax, INNER; \
4:  add $64, %rsi; call mp_block; add $64, %rdi; decq INNER; jnz 4b; \
    /* what is left of the row, and the carry of the row before */ \
    xor %eax, %eax; sub TOP, %rax; \
    adc (%rdi), %r8; adc 8(%rdi), %r9; adc 16(%rdi), %r10; adc 24(%rdi), %r11; \
    adc 32(%rdi), %r12; adc 40(%rdi), %r13; adc 48(%rdi), %r14; adc 56(%rdi), %r15; \
    mov $0, %eax; adc $0, %rax; mov %rax, TOP; \
    STORE(%rdi); \
    lea 64(%rbx), %rdi; decq OUTER; jnz 3b; \
    /* rdi = the high half, below 2n with TOP: less n unless that borrows */ \
    mov OUT, %rbx; mov N, %rsi; mov BLOCKS, %rcx; xor %ebp, %ebp; \
6:  LOAD(%rdi); xor %eax, %eax; sub %rbp, %rax; \
    sbb (%rsi), %r8; sbb 8(%rsi), %r9; sbb 16(%rsi), %r10; sbb 24(%rsi), %r11; \
    sbb 32(%rsi), %r12; sbb 40(%rsi), %r13; sbb 48(%rsi), %r14; sbb 56(%rsi), %r15; \
    mov $0, %ebp; adc $0, %rbp; \
    STORE(%rbx); add $64, %rdi; add $64, %rsi; add $64, %rbx; dec %rcx; jnz 6b; \
    mov TOP, %rdx; sub %rbp, %rdx; sbb %rdx, %rdx;            /* all ones: keep T */ \
    mov BLOCKS, %rcx; \
7:  sub $64, %rdi; sub $64, %rbx; LOAD(%rbx); test %rdx, %rdx; \
    cmovnz (%rdi), %r8; cmovnz 8(%rdi), %r9; cmovnz 16(%rdi), %r10; cmovnz 24(%rdi), %r11; \
    cmovnz 32(%rdi), %r12; cmovnz 40(%rdi), %r13; cmovnz 48(%rdi), %r14; cmovnz 56(%rdi), %r15; \
    STORE(%rbx); dec %rcx; jnz 7b

/* void proven_sys_mp_montmul(uint64_t *out, const uint64_t *a, const uint64_t *b, const proven_sys_mp_args_t *m) */
PROVEN_ASM_FUNCTION(proven_sys_mp_montmul, FRAME)
    ENTER
    CLEAR
    mov BLOCKS, %rax; mov %rax, OUTER
    mov B, %rbx
1:  ZERO
    mov A, %rsi
    mov BLOCKS, %rax; mov %rax, INNER
2:  call mp_block
    add $64, %rdi; add $64, %rsi
    decq INNER; jnz 2b
    STORE(%rdi)
    add $64, %rbx
    mov BLOCKS, %rax; dec %rax; shl $6, %rax; sub %rax, %rdi
    decq OUTER; jnz 1b
    REDUCE
    movq $0, INV                                              /* it says something of a secret modulus */
PROVEN_ASM_END(proven_sys_mp_montmul, FRAME)

/* Words 2i and 2i+1 of rdi doubled (the CF chain), and the square of word i of rsi added (OF). */
#define DIAGONAL(i) \
    mov 8*i(%rsi), %rdx; mulx %rdx, %rax, %rbx; \
    mov 16*i(%rdi), %r8; mov 16*i+8(%rdi), %r9; \
    adcx %r8, %r8; adox %rax, %r8; adcx %r9, %r9; adox %rbx, %r9; \
    mov %r8, 16*i(%rdi); mov %r9, 16*i+8(%rdi)

/* void proven_sys_mp_montsqr_n(uint64_t *out, const uint64_t *a, size_t n, const proven_sys_mp_args_t *m) */
PROVEN_ASM_FUNCTION(proven_sys_mp_montsqr_n, FRAME)
    ENTER
9:  CLEAR
    mov BLOCKS, %rax; dec %rax; mov %rax, OUTER
    mov A, %rsi
    /* block i with itself, then with those above it */
1:  mov BLOCKS, %rbx; shl $7, %rbx; add T, %rbx             /* T's last eight words, past the number */
    call mp_triangle
    mov %rsi, %rbx
    add $64, %rdi
    mov OUTER, %rax; mov %rax, INNER
2:  add $64, %rsi; call mp_block; add $64, %rdi; decq INNER; jnz 2b
    STORE(%rdi)
    lea 64(%rbx), %rsi
    mov OUTER, %rax; dec %rax; shl $6, %rax; sub %rax, %rdi
    decq OUTER; jnz 1b
    mov BLOCKS, %rbx; shl $7, %rbx; add T, %rbx
    call mp_triangle                                          /* the last has none above */
    add $64, %rdi
    STORE(%rdi)
    mov A, %rsi; mov T, %rdi; mov BLOCKS, %rcx
    xor %r10d, %r10d; xor %r11d, %r11d                        /* the carries of the two chains */
1:  xor %eax, %eax; mov $-1, %rax; adcx %rax, %r10; adox %rax, %r11
    DIAGONAL(0); DIAGONAL(1); DIAGONAL(2); DIAGONAL(3); DIAGONAL(4); DIAGONAL(5); DIAGONAL(6); DIAGONAL(7)
    mov $0, %r10d; mov $0, %r11d; adcx %r10, %r10; adox %r11, %r11
    add $64, %rsi; add $128, %rdi; dec %rcx; jnz 1b
    REDUCE
    mov OUT, %rax; mov %rax, A
    decq B; jnz 9b
    movq $0, INV                                              /* it says something of a secret modulus */
PROVEN_ASM_END(proven_sys_mp_montsqr_n, FRAME)
#endif
