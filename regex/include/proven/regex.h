/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_REGEX_H
#define PROVEN_REGEX_H

/**
 * @file regex.h
 * @brief Regular expressions over UTF-8 text in linear time (RFC-0075).
 *
 * A pattern is compiled once into a program that never changes afterwards; any number of threads
 * may run one program at the same time, each with a scratch area of its own. Patterns without
 * back references run on a Pike VM (a Thompson NFA that keeps capture groups): every way of
 * matching moves along the text together, one character at a time, so a search takes time
 * bounded by the text's length times the program's size - no pattern makes it explode. Patterns
 * with back references (`\1`..`\9`) run on a bounded backtracking executor with an explicit
 * stack, guarded by `max_steps` and the scratch area's byte limit.
 *
 * Meaning, by default (the design of the text editor prov, RFC-0075 section 3):
 *
 * - **Leftmost-first**, as Perl, RE2 and Java: alternatives are tried left to right, a greedy
 *   repetition as many times as it can first, a lazy one as few. `a|ab` on "ab" matches "a".
 * - `.` is one character other than `\n` (any character under PROVEN_REGEX_DOTALL); `^` and `$`
 *   are the text's start and end, and under PROVEN_REGEX_MULTILINE also the places after and
 *   before each `\n`. CR is an ordinary character. Under PROVEN_REGEX_UNICODE_LINES, `.`, `^`,
 *   `$` treat LF (`\n`), CR (`\r`), CRLF (`\r\n`), U+0085, U+2028 and U+2029 as line endings:
 *   plain `$` also matches before one trailing line end; under MULTILINE `^` does not match at
 *   the end of the text, and neither `^` nor `$` splits `\r\n`.
 * - `\d \w \s` and `\b` are ASCII (`\s` is space, `\t \n \v \f \r`); case is ignored for ASCII
 *   letters only. A class `[...]` holds code points: `[a-z\x{AC00}-\x{D7A3}]` is ASCII letters
 *   and the Hangul syllables.
 * - `\zs` and `\ze` set where the reported match starts and ends (span 0 only), as in Vim.
 * - Look-around of one character: `(?=x) (?!x) (?<=x) (?<!x)`, `x` a single character, escape
 *   or class.
 * - Back references `\1`..`\9`: match the exact text captured by group k (with ASCII case
 *   folding when `ICASE` / `(?i)` is active at the reference). Referencing a group not in the
 *   pattern is PROVEN_ERR_INVALID_FORMAT; an uncaptured group fails to match. While a group is
 *   open, a self-reference sees its previous closed capture (or unset on first entry).
 * - Empty loops: no way of matching passes the same point of the pattern twice at one position
 *   of the text, as in prov. `(|a)*` on "aa" matches "aa", group 1 the second "a" (Java and
 *   Python match ""). The points are those of prov's program: `x*` tests before its body, `x+`
 *   after it (its first round is outside the loop), `x{n,}` is n copies and then `x*`. So where
 *   x can match empty, `x*` and `x+` can differ: `(|a)+` on "aa" matches "" (RFC-0075 3.5).
 *   Patterns with back references enforce the same rule along the active path (restored when
 *   backtracking), so earlier captures can still change later choices.
 *
 * Text is UTF-8. A match starts and ends between characters; every position is a byte offset.
 * A malformed sequence - one maximal subpart, as proven_utf8_decode_next steps over it - counts
 * as one character, U+FFFD: `.`, `[^a]` and a U+FFFD written in the pattern match it, no other
 * literal does. The pattern itself must be well-formed UTF-8.
 *
 * Not here: named groups, possessive and atomic forms, Unicode properties, replacement and
 * splitting.
 *
 * Pure computation, freestanding-available. Allocates only through the allocator given to
 * proven_regex_compile and proven_regex_scratch_create.
 */

#include "proven/types.h"
#include "proven/allocator.h"
#include "proven/u8str.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A compiled pattern. Read-only after compiling: share it between threads freely. */
typedef struct proven_regex proven_regex_t;

/** @brief One caller's working memory for running patterns. One per thread at a time. */
typedef struct proven_regex_scratch proven_regex_scratch_t;

/** @brief Flags for proven_regex_compile; `(?i)`, `(?m)`, `(?s)` in the pattern set them too. */
enum {
    PROVEN_REGEX_ICASE         = 1u << 0, /**< ignore the case of ASCII letters */
    PROVEN_REGEX_MULTILINE     = 1u << 1, /**< `^` and `$` also at line ends */
    PROVEN_REGEX_DOTALL        = 1u << 2, /**< `.` also matches line ends */
    PROVEN_REGEX_UNICODE_LINES = 1u << 3  /**< `.`, `^`, `$` use LF, CR, CRLF, U+0085, U+2028, U+2029 */
};

/** @brief The start and end of a group that took no part in the match. */
#define PROVEN_REGEX_UNSET ((proven_size_t)-1)

/** @brief max_steps value: a bound the pattern cannot reach on this text (see proven_regex_find). */
#define PROVEN_REGEX_STEPS_AUTO ((proven_u64)0)

/** @brief Room for a pattern: longer is PROVEN_ERR_LIMIT. */
#define PROVEN_REGEX_PATTERN_MAX ((proven_size_t)65536)
/** @brief Most capture groups in one pattern. */
#define PROVEN_REGEX_GROUPS_MAX 255u
/** @brief Largest count in `{n,m}`. */
#define PROVEN_REGEX_COUNT_MAX 1000u

/** @brief A part of the text: [start, end) in bytes, or both PROVEN_REGEX_UNSET. */
typedef struct {
    proven_size_t start;
    proven_size_t end;
} proven_regex_span_t;

/** @brief Why a pattern was refused. */
typedef struct {
    proven_size_t offset; /**< byte offset in the pattern where the trouble was found */
    const char   *why;    /**< a static English sentence */
} proven_regex_diag_t;

/** @brief What a compiled pattern is. */
typedef struct {
    proven_size_t groups;        /**< capture groups (span 0, the whole match, is not counted) */
    proven_size_t insts;         /**< instructions in the program */
    proven_size_t scratch_bytes; /**< initial scratch size (fixed for Pike VM; grows on demand for backtracker) */
    bool          linear;        /**< true for Pike VM (no back references), false for backtracker */
} proven_regex_info_t;

/**
 * @brief Compile a pattern.
 *
 * @param flags  PROVEN_REGEX_ICASE, _MULTILINE, _DOTALL, _UNICODE_LINES, or 0.
 * @param out    Receives the program; free it with proven_regex_destroy.
 * @param diag   May be NULL. On a refused pattern: where and why.
 * @return PROVEN_OK; PROVEN_ERR_INVALID_FORMAT for a pattern that is not one (an unclosed group,
 *         a range that goes downwards, an escape not defined here, a back reference past the
 *         pattern's groups, a form not supported); PROVEN_ERR_INVALID_ENCODING for malformed UTF-8
 *         in it; PROVEN_ERR_LIMIT for one past a limit (PROVEN_REGEX_PATTERN_MAX bytes,
 *         PROVEN_REGEX_GROUPS_MAX groups, counts above PROVEN_REGEX_COUNT_MAX, 65,535
 *         instructions, groups nested 250 deep, or a scratch area above 16 MiB); PROVEN_ERR_NOMEM;
 *         PROVEN_ERR_INVALID_ARG for a NULL `out`, an allocator without its functions, or flags
 *         not defined here.
 */
[[nodiscard]]
proven_err_t proven_regex_compile(proven_allocator_t alloc, proven_u8str_view_t pattern, unsigned flags,
                                  proven_regex_t **out, proven_regex_diag_t *diag);

/** @brief Free a program. NULL is allowed. */
void proven_regex_destroy(proven_regex_t *re);

/** @brief What `re` is; all zero for NULL. */
[[nodiscard]]
proven_regex_info_t proven_regex_info(const proven_regex_t *re);

/**
 * @brief Make a scratch area.
 *
 * It starts empty and grows, through `alloc`, to what the largest pattern run with it needs
 * (proven_regex_info's scratch_bytes); after that a run allocates nothing.
 *
 * @param max_bytes  The most it may grow to; 0 means 64 MiB. A run that needs more fails with
 *                   PROVEN_ERR_LIMIT.
 */
[[nodiscard]]
proven_err_t proven_regex_scratch_create(proven_allocator_t alloc, proven_size_t max_bytes,
                                         proven_regex_scratch_t **out);

/** @brief Free a scratch area. NULL is allowed. */
void proven_regex_scratch_destroy(proven_regex_scratch_t *s);

/**
 * @brief The leftmost match that starts at or after `from`.
 *
 * `hay` is the whole text and `from` only where the search starts: `^`, `\b` and look-behind see
 * what lies before `from`, and `^` does not match at `from` > 0 unless after a `\n` under
 * MULTILINE. To search only a part of a text, pass a view of that part.
 *
 * @param max_steps  The work allowed, in steps (one thread/attempt at one instruction is a step);
 *                   PROVEN_REGEX_STEPS_AUTO allows the Pike VM's worst case (so it never stops a
 *                   linear pattern), or `(hay.size + 1) * 1000` for the backtracking executor.
 * @param found      Out: whether there was a match.
 * @param spans      Out, may be NULL when nspans is 0: span 0 is the match (as \zs \ze set it),
 *                   span k group k. Only the first `nspans` are written. Untouched without a match.
 * @return PROVEN_OK (then see `found`); PROVEN_ERR_LIMIT when the steps ran out or the scratch
 *         area would have to pass its limit - never a "no match" that might be wrong;
 *         PROVEN_ERR_NOMEM when the scratch area could not grow; PROVEN_ERR_OUT_OF_BOUNDS when
 *         `from` > hay.size; PROVEN_ERR_INVALID_ARG for NULL arguments or a `from` inside a
 *         well-formed UTF-8 character.
 */
[[nodiscard]]
proven_err_t proven_regex_find(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                               proven_size_t from, proven_u64 max_steps, bool *found,
                               proven_regex_span_t *spans, proven_size_t nspans);

/** @brief As proven_regex_find, but only a match that starts exactly at `from`. */
[[nodiscard]]
proven_err_t proven_regex_at(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                             proven_size_t from, proven_u64 max_steps, bool *found,
                             proven_regex_span_t *spans, proven_size_t nspans);

/**
 * @brief Whether the whole of `hay` matches: a match from its start to its end.
 *
 * Not "the match found reaches the end": `a|ab` matches all of "ab" here, though the leftmost-first
 * match from 0 is "a".
 */
[[nodiscard]]
proven_err_t proven_regex_matches(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                                  proven_u64 max_steps, bool *found, proven_regex_span_t *spans,
                                  proven_size_t nspans);

/**
 * @brief The next match at or after `*pos`, then `*pos` moved past it, for walking every match.
 *
 * Start with `*pos` 0. After a match `*pos` is where the matched text ended (\zs \ze aside), one
 * character further when it was empty, so the walk always moves on: "a*" over "baa" gives
 * [0,0], [1,3], [3,3]. Without a match `*pos` stays.
 */
[[nodiscard]]
proven_err_t proven_regex_next(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                               proven_size_t *pos, proven_u64 max_steps, bool *found,
                               proven_regex_span_t *spans, proven_size_t nspans);

#ifdef __cplusplus
}
#endif

#endif /* PROVEN_REGEX_H */
