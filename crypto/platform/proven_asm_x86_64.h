/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_ASM_X86_64_H
#define PROVEN_ASM_X86_64_H

/* What the .S files of this directory share: what differs between systems, and nothing else.
 *
 * PROVEN_ASM_X86_64 is 1 where their code is compiled: x86-64 with GCC's or Clang's assembler. On
 * every other target a .S file is empty, so a build may hand it to any compiler. The C side calls
 * these functions only where the build says it has them (PROVEN_CRYPTO_ASM, proven_sys_field.h).
 *
 * A function is
 *
 *     PROVEN_ASM_FUNCTION(name, frame)       up to four arguments, as with System V in rdi, rsi,
 *     ...                                    rdx, rcx on every system; rbx, rbp, r12-r15 are saved,
 *     PROVEN_ASM_END(name, frame)            `frame` bytes (8 more than a multiple of 16) at rsp
 *
 * and a routine that only these functions call, with registers of its own choosing, is
 * PROVEN_ASM_LOCAL(name) ... ret, PROVEN_ASM_LOCAL_END(name). */

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(__ILP32__)
#define PROVEN_ASM_X86_64 1
#else
#define PROVEN_ASM_X86_64 0
#endif

#if PROVEN_ASM_X86_64 && defined(__ASSEMBLER__)

#if defined(__CET__) && __has_include(<cet.h>)
#include <cet.h>                                   /* _CET_ENDBR, and the note that says it is used */
#endif
#ifndef _CET_ENDBR
#define _CET_ENDBR
#endif

#if defined(__APPLE__)
#define PROVEN_ASM_NAME(name) _##name
#define PROVEN_ASM_HIDDEN(name) .private_extern PROVEN_ASM_NAME(name)
#define PROVEN_ASM_TYPE(name)
#define PROVEN_ASM_SIZE(name)
#elif defined(_WIN32)
#define PROVEN_ASM_NAME(name) name
#define PROVEN_ASM_HIDDEN(name)
#define PROVEN_ASM_TYPE(name) .def name; .scl 2; .type 32; .endef
#define PROVEN_ASM_SIZE(name)
#else
#define PROVEN_ASM_NAME(name) name
#define PROVEN_ASM_HIDDEN(name) .hidden name
#define PROVEN_ASM_TYPE(name) .type name, @function
#define PROVEN_ASM_SIZE(name) .size name, . - name
#endif

#if defined(_WIN32)
/* Windows: arguments in rcx, rdx, r8, r9; rdi and rsi belong to the caller; the unwinder reads
 * .seh directives. */
#define PROVEN_ASM_PUSH(reg) push reg; .seh_pushreg reg
#define PROVEN_ASM_PROLOGUE(frame) \
    PROVEN_ASM_PUSH(%rdi); PROVEN_ASM_PUSH(%rsi); PROVEN_ASM_PUSH(%rbx); PROVEN_ASM_PUSH(%rbp); \
    PROVEN_ASM_PUSH(%r12); PROVEN_ASM_PUSH(%r13); PROVEN_ASM_PUSH(%r14); PROVEN_ASM_PUSH(%r15); \
    sub $(frame), %rsp; .seh_stackalloc (frame); .seh_endprologue; \
    mov %rcx, %rdi; mov %rdx, %rsi; mov %r8, %rdx; mov %r9, %rcx
#define PROVEN_ASM_EPILOGUE(frame) \
    add $(frame), %rsp; pop %r15; pop %r14; pop %r13; pop %r12; pop %rbp; pop %rbx; pop %rsi; pop %rdi; ret
#define PROVEN_ASM_START(name) .seh_proc name
#define PROVEN_ASM_STOP .seh_endproc
#define PROVEN_ASM_LOCAL_START
#define PROVEN_ASM_LOCAL_STOP
#else
#define PROVEN_ASM_PUSH(reg) push reg; .cfi_adjust_cfa_offset 8; .cfi_rel_offset reg, 0
#define PROVEN_ASM_POP(reg) pop reg; .cfi_adjust_cfa_offset -8; .cfi_restore reg
#define PROVEN_ASM_PROLOGUE(frame) \
    PROVEN_ASM_PUSH(%rbx); PROVEN_ASM_PUSH(%rbp); PROVEN_ASM_PUSH(%r12); PROVEN_ASM_PUSH(%r13); \
    PROVEN_ASM_PUSH(%r14); PROVEN_ASM_PUSH(%r15); sub $(frame), %rsp; .cfi_adjust_cfa_offset (frame)
#define PROVEN_ASM_EPILOGUE(frame) \
    add $(frame), %rsp; .cfi_adjust_cfa_offset -(frame); PROVEN_ASM_POP(%r15); PROVEN_ASM_POP(%r14); \
    PROVEN_ASM_POP(%r13); PROVEN_ASM_POP(%r12); PROVEN_ASM_POP(%rbp); PROVEN_ASM_POP(%rbx); ret
#define PROVEN_ASM_START(name) .cfi_startproc
#define PROVEN_ASM_STOP .cfi_endproc
#define PROVEN_ASM_LOCAL_START .cfi_startproc
#define PROVEN_ASM_LOCAL_STOP .cfi_endproc
#endif

#define PROVEN_ASM_FUNCTION(name, frame) \
    .p2align 5; .globl PROVEN_ASM_NAME(name); PROVEN_ASM_HIDDEN(name); PROVEN_ASM_TYPE(name); \
    PROVEN_ASM_NAME(name): PROVEN_ASM_START(name); _CET_ENDBR; PROVEN_ASM_PROLOGUE(frame)
#define PROVEN_ASM_END(name, frame) PROVEN_ASM_EPILOGUE(frame); PROVEN_ASM_STOP; PROVEN_ASM_SIZE(name)

#define PROVEN_ASM_LOCAL(name) .p2align 5; name: PROVEN_ASM_LOCAL_START
#define PROVEN_ASM_LOCAL_END(name) ret; PROVEN_ASM_LOCAL_STOP

#endif

/* ELF: the object needs no executable stack. In every .S file, code or none. */
#if defined(__ASSEMBLER__) && defined(__ELF__)
#if defined(__arm__)
.section .note.GNU-stack, "", %progbits
#else
.section .note.GNU-stack, "", @progbits
#endif
#endif

#endif
