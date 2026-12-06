/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_INTERNAL_COLLATION_H
#define PROVEN_INTERNAL_COLLATION_H

#include "proven/collation.h"

/* A collation element, wide: primary 32 bits, secondary 16, case 2, tertiary 13. A root weight w is primary
 * w << 16, secondary w << 7, tertiary w << 6 (scripts/generate_collation_data.py): a tailoring's own weights lie
 * between. Case: 0 lower, 1 mixed, 2 upper. */
typedef proven_u64 coll_ce_t;

#define COLL_CE(p, s, t, c) (((coll_ce_t)(p) << 32) | ((coll_ce_t)(s) << 16) | ((coll_ce_t)(c) << 13) | (coll_ce_t)(t))
#define COLL_P(ce) ((proven_u32)((ce) >> 32))
#define COLL_S(ce) ((proven_u32)((ce) >> 16) & 0xFFFFu)
#define COLL_CASE(ce) ((proven_u32)((ce) >> 13) & 3u)
#define COLL_T(ce) ((proven_u32)(ce) & 0x1FFFu)
#define COLL_SEC_SHIFT 7
#define COLL_TER_SHIFT 6
#define COLL_COMMON_SEC (0x20u << COLL_SEC_SHIFT)
#define COLL_COMMON_TER (0x02u << COLL_TER_SHIFT)

/* A table's value for a code point. Bit 31 clear: one root CE, primary 16 bits (14..29), secondary 9 (5..13),
 * tertiary 5 (0..4); in a pool, bit 30 says the next word's primary is this one's low 16 bits (an implicit
 * weight). Bit 31 set: a kind (27..30) and a payload. */
#define COLL_SPECIAL 0x80000000u
#define COLL_KIND(v) (((v) >> 27) & 15u)
#define COLL_PAYLOAD(v) ((v) & 0x07FFFFFFu)
enum {
    COLL_K_EXP_COMPACT,   /* offset << 8 | count, in the compact pool */
    COLL_K_EXP_WIDE,      /* offset << 8 | count, in the wide pool */
    COLL_K_CONTRACT,      /* at: default, n, then n of (suffix length, suffix, value) */
    COLL_K_PREFIX,        /* at: default, n, then n of (length, the preceding code points nearest first, value) */
    COLL_K_IMPLICIT,      /* computed from the code point (UCA 10.1.3) */
    COLL_K_PRIMARY,       /* one CE: primary_base + payload, common secondary and tertiary */
    COLL_K_HANGUL2        /* syllable << 7 | k: the syllable's jamo, the last one's secondary common + k */
};

/* Settings of a tailoring, and of a collator (proven_collator_t.settings_). */
enum {
    COLL_SET_BACKWARDS = 1u << 0,     /* secondaries compared from the end (French in Canada) */
    COLL_SET_CASE_LEVEL = 1u << 1,    /* a case level after the primary one */
    COLL_SET_SHIFTED = 1u << 2,       /* spaces and punctuation passed over */
    COLL_SET_CASE_FIRST = 3u << 3,    /* 0 off, 1 lower first, 2 upper first */
    COLL_SET_NUMERIC = 1u << 5,
    COLL_SET_STRENGTH = 3u << 6,      /* proven_collate_strength_t */
};

struct proven_collation {
    const char *tag;                  /* CLDR's: "sv", "zh_Hant" */
    proven_u32 settings;
    proven_u32 count;                 /* keys and values */
    const proven_u32 *keys;           /* code points, ascending */
    const proven_u32 *values;
    const proven_u32 *compact;
    const coll_ce_t *wide;
    const proven_u32 *data;           /* contraction and prefix blocks */
    proven_u32 primary_base;
    proven_u32 reorder_count;
    const proven_u32 *reorder;        /* reorder_count of (old first, old last, new first) primaries */
    proven_u32 unsafe_count;
    const proven_u32 *unsafe;         /* unsafe_count ranges of code points (first, last) */
    proven_u32 max_suffix, max_expansion;
};

#endif
