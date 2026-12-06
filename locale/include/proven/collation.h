/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_COLLATION_H
#define PROVEN_COLLATION_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"
#include "proven/u8str.h"
#include "proven/locale.h"

/**
 * @file collation.h
 * @brief Text in a language's order (RFC-0067): the Unicode Collation Algorithm (UTS #10) over CLDR's root
 *        collation, and each language's changes to it.
 *
 * `strcmp` puts "Zebra" before "apple"; `strcoll` follows a process-wide `setlocale` and the C library's
 * tables. A collator compares as a person of a language reads a sorted list: letters first, then accents, then
 * case ("role" < "Role" < "role-with-accent" < "roles"), and each language's own letters where it puts them
 * (Swedish a-ring after z, Spanish n-tilde after n, Korean hanja by their reading).
 *
 * - **The root order** is CLDR's (the version is PROVEN_LOCALE_CLDR_VERSION): every script, in every
 *   program that collates. A language whose order is the root's (English, French, ...) needs nothing more.
 * - **A language's tailoring** is a constant of its own (collation_ready.h: `proven_collation_sv`,
 *   `proven_collation_ko`, ...), named in the options and linked only when named. The library holds no list
 *   of them: a program that names Korean's carries the root and Korean's.
 * - **No allocation, no state.** A collator is a value made once; threads share it.
 * - Text is UTF-8. A malformed sequence counts as U+FFFD (one per maximal subpart), so the order is total.
 *   Text need not be normalized: canonically equivalent strings compare equal. A run of more than 30
 *   combining marks is ordered in pieces of 30 (UAX #15's stream-safe bound).
 *
 * The order changes with CLDR: a key made by one release may not compare with one from another. Keys kept
 * past an upgrade are to be made again.
 */

/** @brief What differences count. Intl.Collator's `sensitivity`. */
typedef enum {
    PROVEN_COLLATE_VARIANT = 0,  /**< everything: a != A != a-acute (the default) */
    PROVEN_COLLATE_CASE,         /**< letters and case: a != A, a = a-acute */
    PROVEN_COLLATE_ACCENT,       /**< letters and accents: a = A, a != a-acute */
    PROVEN_COLLATE_BASE          /**< letters only: a = A = a-acute */
} proven_collate_strength_t;

/** @brief Spaces and punctuation: compared, or passed over ("a-b" = "ab"). Intl.Collator's `ignorePunctuation`. */
typedef enum {
    PROVEN_COLLATE_PUNCTUATION_LANGUAGE = 0,  /**< as the language does: compared, except in Thai */
    PROVEN_COLLATE_PUNCTUATION_COMPARE,
    PROVEN_COLLATE_PUNCTUATION_IGNORE
} proven_collate_punctuation_t;

/** @brief Which case comes first when only case differs. Intl.Collator's `caseFirst`. */
typedef enum {
    PROVEN_COLLATE_CASE_FIRST_LANGUAGE = 0,   /**< as the language does: upper first in Danish and Maltese */
    PROVEN_COLLATE_CASE_FIRST_OFF,            /**< lower first, by the tertiary weights alone */
    PROVEN_COLLATE_UPPER_FIRST,
    PROVEN_COLLATE_LOWER_FIRST
} proven_collate_case_first_t;

/** @brief One language's changes to the root order: generated from CLDR, constant (collation_ready.h). */
typedef struct proven_collation proven_collation_t;

/** @brief How a collator compares. Zero is the language's own way: VARIANT, digits as text. */
typedef struct {
    proven_collate_strength_t strength;
    proven_collate_punctuation_t punctuation;
    bool numeric;                              /**< runs of digits by their value: "file9" < "file10" */
    proven_collate_case_first_t case_first;
    /** The tailorings the program carries; the locale's tag picks one ("de-AT" takes "de"'s). */
    const proven_collation_t *const *tailorings;
    proven_size_t tailoring_count;
} proven_collator_options_t;

/** @brief A collator: the tailoring it uses and its settings. Private; made by proven_collator_init. */
typedef struct {
    const proven_collation_t *tailoring_;
    proven_u32 settings_;
} proven_collator_t;

/**
 * @brief Make a collator for a locale.
 *
 * The locale's tag is looked up as CLDR does, from the full tag down ("zh-Hant-TW", "zh-Hant", ...; "nb" and
 * "nn" take "no"'s). The first tag of that chain that CLDR tailors must be among `options->tailorings`: a
 * Swedish list is not sorted as English's without a word. A language CLDR does not tailor takes the root
 * order. A NULL locale is the root order; NULL options are all zero.
 * @return PROVEN_ERR_NOT_FOUND when the locale's tailoring is not among those given; PROVEN_ERR_INVALID_ARG
 *         for a NULL `c`, an option out of range, or tailorings NULL with a count.
 */
proven_err_t proven_collator_init(proven_collator_t *c, const proven_locale_t *l, const proven_collator_options_t *options);

/** @brief -1, 0 or 1 as `a` sorts before, with or after `b`. */
int proven_collate(const proven_collator_t *c, proven_u8str_view_t a, proven_u8str_view_t b);

/**
 * @brief A sort key for `s`: two keys compare with `memcmp` (over the shorter length) as their strings do
 *        with proven_collate. Its last byte is 0.
 *
 * For a database column, or many comparisons of one list: each string is walked once. About 7 to 10 bytes a
 * letter (Latin, Greek, Han), 20 a Hangul syllable (its two or three jamo). A key holds for this collator and
 * this release's CLDR only.
 * @return PROVEN_ERR_OUT_OF_BOUNDS when `out` is too small (then `*written` is the size needed and `out`
 *         holds nothing to use); PROVEN_ERR_INVALID_ARG for a NULL `c` or `written`, or `out` NULL with a size.
 */
proven_err_t proven_collate_key(const proven_collator_t *c, proven_u8str_view_t s, proven_mem_mut_t out, proven_size_t *written);

#endif /* PROVEN_COLLATION_H */
