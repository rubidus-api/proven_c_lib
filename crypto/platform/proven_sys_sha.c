/* SPDX-License-Identifier: MIT */
#include "proven_sys_sha.h"

/* Hardware SHA-256. Only the instruction sequences live here; padding, buffering and the choice
 * between this and the portable code are in crypto/src/sha2.c. */

#if (defined(__x86_64__) || defined(__i386__)) && (defined(__GNUC__) || defined(__clang__)) && !defined(PROVEN_SYS_SHA_DISABLE)

#include <cpuid.h>
#include <immintrin.h>

#if defined(__i386__)
#define SHA_ALIGN __attribute__((force_align_arg_pointer))
#else
#define SHA_ALIGN
#endif

/* The SHA extensions (CPUID leaf 7, EBX bit 29) have no name in every compiler's
 * __builtin_cpu_supports. They work on the SSE registers, which every system that runs SSE code saves. */
bool proven_sys_sha256_available(void) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("ssse3") || !__builtin_cpu_supports("sse4.1")) return false;
    if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return false;
    return (b >> 29 & 1u) != 0;
}

/* Four rounds with the schedule words `w`: SHA256RNDS2 does two, with the state as (A,B,E,F) and
 * (C,D,G,H), and leaves the new (A,B,E,F) where (C,D,G,H) was. */
#define SHA_ROUNDS(i, w) do { \
        const __m128i m_ = _mm_add_epi32(w, _mm_loadu_si128((const __m128i *)(k + 4 * (i)))); \
        cdgh = _mm_sha256rnds2_epu32(cdgh, abef, m_); \
        abef = _mm_sha256rnds2_epu32(abef, cdgh, _mm_shuffle_epi32(m_, 0x0e)); \
    } while (0)

/* The next four schedule words over the oldest: W[t-16] + s0(W[t-15]) + W[t-7] + s1(W[t-2]). */
#define SHA_NEXT(a, b, c, d) \
    a = _mm_sha256msg2_epu32(_mm_add_epi32(_mm_sha256msg1_epu32(a, b), _mm_alignr_epi8(d, c, 4)), d)

__attribute__((target("sha,sse4.1,ssse3"))) SHA_ALIGN
void proven_sys_sha256_blocks(uint32_t state[8], const uint8_t *data, size_t blocks, const uint32_t k[64]) {
    const __m128i swap = _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3);
    /* a b c d | e f g h in memory; lanes are named from the highest here. */
    const __m128i cdab = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i *)state), 0xb1);
    const __m128i efgh = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i *)(state + 4)), 0x1b);
    __m128i abef = _mm_alignr_epi8(cdab, efgh, 8), cdgh = _mm_blend_epi16(efgh, cdab, 0xf0);
    for (; blocks > 0; --blocks, data += 64) {
        const __m128i abef0 = abef, cdgh0 = cdgh;
        __m128i w0 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)data), swap);
        __m128i w1 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(data + 16)), swap);
        __m128i w2 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(data + 32)), swap);
        __m128i w3 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(data + 48)), swap);
        SHA_ROUNDS(0, w0); SHA_ROUNDS(1, w1); SHA_ROUNDS(2, w2); SHA_ROUNDS(3, w3);
        for (int i = 4; i < 16; i += 4) {
            SHA_NEXT(w0, w1, w2, w3); SHA_ROUNDS(i, w0);
            SHA_NEXT(w1, w2, w3, w0); SHA_ROUNDS(i + 1, w1);
            SHA_NEXT(w2, w3, w0, w1); SHA_ROUNDS(i + 2, w2);
            SHA_NEXT(w3, w0, w1, w2); SHA_ROUNDS(i + 3, w3);
        }
        abef = _mm_add_epi32(abef, abef0);
        cdgh = _mm_add_epi32(cdgh, cdgh0);
    }
    const __m128i feba = _mm_shuffle_epi32(abef, 0x1b), dchg = _mm_shuffle_epi32(cdgh, 0xb1);
    _mm_storeu_si128((__m128i *)state, _mm_blend_epi16(feba, dchg, 0xf0));
    _mm_storeu_si128((__m128i *)(state + 4), _mm_alignr_epi8(dchg, feba, 8));
}

#elif defined(__aarch64__) && !defined(__AARCH64EB__) && (defined(__GNUC__) || defined(__clang__)) && !defined(PROVEN_SYS_SHA_DISABLE)

#include <arm_neon.h>

#if defined(__linux__)
#include <sys/auxv.h>
bool proven_sys_sha256_available(void) { return (getauxval(AT_HWCAP) & (1ul << 6)) != 0; }     /* HWCAP_SHA2 */
#elif defined(__APPLE__)
bool proven_sys_sha256_available(void) { return true; }                /* every Apple AArch64 core has it */
#elif defined(_WIN32)
#include <windows.h>
bool proven_sys_sha256_available(void) { return IsProcessorFeaturePresent(PF_ARM_V8_CRYPTO_INSTRUCTIONS_AVAILABLE) != 0; }
#else
bool proven_sys_sha256_available(void) { return false; }
#endif

#if defined(__clang__)
#define SHA_TARGET __attribute__((target("sha2")))
#else
#define SHA_TARGET __attribute__((target("+sha2")))
#endif

#define SHA_ROUNDS(i, w) do { \
        const uint32x4_t m_ = vaddq_u32(w, vld1q_u32(k + 4 * (i))), was_ = abcd; \
        abcd = vsha256hq_u32(abcd, efgh, m_); \
        efgh = vsha256h2q_u32(efgh, was_, m_); \
    } while (0)
#define SHA_NEXT(a, b, c, d) a = vsha256su1q_u32(vsha256su0q_u32(a, b), c, d)

SHA_TARGET void proven_sys_sha256_blocks(uint32_t state[8], const uint8_t *data, size_t blocks, const uint32_t k[64]) {
    uint32x4_t abcd = vld1q_u32(state), efgh = vld1q_u32(state + 4);
    for (; blocks > 0; --blocks, data += 64) {
        const uint32x4_t abcd0 = abcd, efgh0 = efgh;
        uint32x4_t w0 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data)));
        uint32x4_t w1 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 16)));
        uint32x4_t w2 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 32)));
        uint32x4_t w3 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 48)));
        SHA_ROUNDS(0, w0); SHA_ROUNDS(1, w1); SHA_ROUNDS(2, w2); SHA_ROUNDS(3, w3);
        for (int i = 4; i < 16; i += 4) {
            SHA_NEXT(w0, w1, w2, w3); SHA_ROUNDS(i, w0);
            SHA_NEXT(w1, w2, w3, w0); SHA_ROUNDS(i + 1, w1);
            SHA_NEXT(w2, w3, w0, w1); SHA_ROUNDS(i + 2, w2);
            SHA_NEXT(w3, w0, w1, w2); SHA_ROUNDS(i + 3, w3);
        }
        abcd = vaddq_u32(abcd, abcd0);
        efgh = vaddq_u32(efgh, efgh0);
    }
    vst1q_u32(state, abcd);
    vst1q_u32(state + 4, efgh);
}

#else

bool proven_sys_sha256_available(void) { return false; }
void proven_sys_sha256_blocks(uint32_t state[8], const uint8_t *data, size_t blocks, const uint32_t k[64]) {
    (void)state; (void)data; (void)blocks; (void)k;
}

#endif
