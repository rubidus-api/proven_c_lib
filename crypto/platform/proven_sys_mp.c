/* SPDX-License-Identifier: MIT */
#include "proven_sys_mp.h"

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(PROVEN_SYS_MP_DISABLE)

/* ADX (CPUID leaf 7, EBX bit 19) has no name in every compiler's __builtin_cpu_supports. */
#include <cpuid.h>

bool proven_sys_mp_available(void) {
#if defined(PROVEN_SYS_MP_ASSUME)
    return true;                                 /* ops/checks/ct: Valgrind runs these instructions and does not report them */
#endif
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return false;
    return (b >> 8 & 1u) != 0 && (b >> 19 & 1u) != 0;            /* BMI2, ADX */
}

#else

bool proven_sys_mp_available(void) { return false; }

#endif
