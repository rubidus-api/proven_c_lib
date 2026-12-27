/* SPDX-License-Identifier: MIT */
/* test_unit_regex.c - the regular-expression library, proven_regex (RFC-0075 phases 1 and 2).
 *
 * Five kinds of evidence. Spec vectors written by hand from the meaning RFC-0075 gives (the
 * text editor prov's, with the additions, back references, and PROVEN_REGEX_UNICODE_LINES).
 * Two reference matchers written here and nowhere else, plus direct cross-checking between the
 * Pike VM and the bounded backtracking executor on random syntax trees (with and without
 * PROVEN_REGEX_UNICODE_LINES), agreeing on every span of every group. Properties of the
 * character rules on random bytes, malformed ones included. And the edges: limits, ReDoS bounds,
 * steps, scratch stack growth, failing allocations, threads sharing one compiled pattern. */

#include "proven.h"
#include "proven/regex.h"
#include "proven/thread.h"
#include "../regex/src/proven_internal_regex.h"
#include "proven_test.h"
#include <stdio.h>
#include <string.h>

#define UNSET PROVEN_REGEX_UNSET

static proven_allocator_t g_heap;

static proven_u8str_view_t v(const char *s) { return (proven_u8str_view_t){ (const proven_byte_t *)s, strlen(s) }; }

/* "s,e s,e -" for the spans; "!" for no match. */
static void spans_text(bool found, const proven_regex_span_t *sp, proven_size_t n, char *out, size_t cap) {
    if (!found) {
        snprintf(out, cap, "!");
        return;
    }
    size_t at = 0;
    out[0] = 0;
    for (proven_size_t k = 0; k < n && at < cap; ++k) {
        if (sp[k].start == UNSET) at += (size_t)snprintf(out + at, cap - at, "%s-", k ? " " : "");
        else at += (size_t)snprintf(out + at, cap - at, "%s%zu,%zu", k ? " " : "", (size_t)sp[k].start, (size_t)sp[k].end);
    }
}

/* ---- spec vectors ---------------------------------------------------------------------------- */

enum { M_FIND, M_AT, M_WHOLE };

typedef struct {
    const char *pat;
    unsigned    flags;
    const char *text;
    size_t      from;
    int         mode;
    const char *want; /* every group's span, or "!" */
} vec_t;

#define I PROVEN_REGEX_ICASE
#define ML PROVEN_REGEX_MULTILINE
#define DA PROVEN_REGEX_DOTALL
#define UL PROVEN_REGEX_UNICODE_LINES

static const vec_t VECS[] = {
    /* literals, leftmost-first alternation, repetition */
    { "abc", 0, "xabcx", 0, M_FIND, "1,4" },
    { "abc", 0, "xabx", 0, M_FIND, "!" },
    { "", 0, "abc", 0, M_FIND, "0,0" },
    { "", 0, "abc", 2, M_FIND, "2,2" },
    { "a|ab", 0, "ab", 0, M_FIND, "0,1" },
    { "ab|a", 0, "ab", 0, M_FIND, "0,2" },
    { "(a|ab)(c|bcd)", 0, "abcd", 0, M_FIND, "0,4 0,1 1,4" },
    { "a*", 0, "aaa", 0, M_FIND, "0,3" },
    { "a*?", 0, "aaa", 0, M_FIND, "0,0" },
    { "a+?", 0, "aaa", 0, M_FIND, "0,1" },
    { "a??b", 0, "ab", 0, M_FIND, "0,2" },
    { "a*", 0, "baa", 0, M_FIND, "0,0" },
    { "a+", 0, "baa", 0, M_FIND, "1,3" },
    { "x*y", 0, "xxxz xy", 0, M_FIND, "5,7" },
    { "(a|b)*c", 0, "abac", 0, M_FIND, "0,4 2,3" },
    { "(?:(a)|b)*", 0, "ab", 0, M_FIND, "0,2 0,1" },
    { "(a)|b", 0, "b", 0, M_FIND, "0,1 -" },
    /* empty loops: no path passes the same point of the pattern twice at one position of the text
     * (RFC-0075 3.5, as prov; Java and Python differ). So `(|a)*` goes on past its empty branch,
     * while in `(|a)+` the first copy is not part of the loop and its empty branch ends the match;
     * in `(a*?)*` the second round meets the inner loop where the first left it, and stops. */
    { "(|a)*", 0, "aa", 0, M_FIND, "0,2 1,2" },
    { "(a*)*", 0, "aa", 0, M_FIND, "0,2 0,2" },
    { "(a*)+", 0, "aa", 0, M_FIND, "0,2 0,2" },
    { "(a*)+", 0, "b", 0, M_FIND, "0,0 0,0" },
    { "(a?)*b", 0, "aab", 0, M_FIND, "0,3 1,2" },
    { "(?:a|())*", 0, "a", 0, M_FIND, "0,1 -" },
    { "(a*?)*", 0, "aa", 0, M_FIND, "0,1 0,1" },
    { "(a*?)+", 0, "aa", 0, M_FIND, "0,0 0,0" },
    { "(|a)+", 0, "aa", 0, M_FIND, "0,0 0,0" },
    { "(a|)+", 0, "aa", 0, M_FIND, "0,2 1,2" },
    { "(a?" "?)*", 0, "aa", 0, M_FIND, "0,2 1,2" },
    { "(a?){2,}", 0, "aa", 0, M_FIND, "0,2 1,2" },
    { "(|a){2,}", 0, "aa", 0, M_FIND, "0,2 1,2" },
    { "(|a){1,}", 0, "aa", 0, M_FIND, "0,0 0,0" },
    /* counted repetition */
    { "a{2,3}", 0, "aaaa", 0, M_FIND, "0,3" },
    { "a{2,3}?", 0, "aaaa", 0, M_FIND, "0,2" },
    { "a{2}", 0, "a aa", 0, M_FIND, "2,4" },
    { "a{2,}", 0, "aaaaa", 0, M_FIND, "0,5" },
    { "a{0}b", 0, "ab", 0, M_FIND, "1,2" },
    { "a{0,2}", 0, "aaa", 0, M_FIND, "0,2" },
    { "(ab){1,2}?", 0, "abab", 0, M_FIND, "0,2 0,2" },
    { "(ab){1,2}", 0, "abab", 0, M_FIND, "0,4 2,4" },
    { "(a|){2,3}", 0, "a", 0, M_FIND, "0,1 1,1" },
    { "a{,2}", 0, "a{,2}", 0, M_FIND, "0,5" },
    { "a{", 0, "a{", 0, M_FIND, "0,2" },
    { "a{2x}", 0, "a{2x}", 0, M_FIND, "0,5" },
    { "{", 0, "{", 0, M_FIND, "0,1" },
    /* classes */
    { "[a-c]+", 0, "xxbcay", 0, M_FIND, "2,5" },
    { "[^a]", 0, "aab", 0, M_FIND, "2,3" },
    { "[^a]", 0, "a\n", 0, M_FIND, "1,2" },
    { "[]a]+", 0, "x]a]", 0, M_FIND, "1,4" },
    { "[a-]+", 0, "x-a", 0, M_FIND, "1,3" },
    { "[\\d.]+", 0, "v1.25", 0, M_FIND, "1,5" },
    { "[\\]]", 0, "a]", 0, M_FIND, "1,2" },
    { "[\xea\xb0\x80-\xed\x9e\xa3]+", 0, "abc\xed\x95\x9c\xea\xb8\x80x", 0, M_FIND, "3,9" },
    { "[^\xea\xb0\x80-\xed\x9e\xa3]", 0, "\xed\x95\x9c\xc3\xa9", 0, M_FIND, "3,5" },
    { "\\d+", 0, "ab123c", 0, M_FIND, "2,5" },
    { "\\D+", 0, "12ab3", 0, M_FIND, "2,4" },
    { "\\w+", 0, "--a_1--", 0, M_FIND, "2,5" },
    { "\\W", 0, "a\xc3\xa9", 0, M_FIND, "1,3" },
    { "\\s+", 0, "a \t\v\f\r\nb", 0, M_FIND, "1,7" },
    { "\\S", 0, "  x", 0, M_FIND, "2,3" },
    /* the dot, lines, anchors */
    { "a.c", 0, "a\nc abc", 0, M_FIND, "4,7" },
    { "a.c", DA, "a\nc", 0, M_FIND, "0,3" },
    { "(?s)a.c", 0, "a\nc", 0, M_FIND, "0,3" },
    { "a.c", 0, "a\rc", 0, M_FIND, "0,3" },
    { "^a", 0, "ba", 0, M_FIND, "!" },
    { "^a", 0, "b\na", 0, M_FIND, "!" },
    { "^a", ML, "b\na", 0, M_FIND, "2,3" },
    { "(?m)^a", 0, "b\na", 0, M_FIND, "2,3" },
    { "a$", 0, "a\n", 0, M_FIND, "!" },
    { "a$", 0, "ba", 0, M_FIND, "1,2" },
    { "a$", ML, "a\nb", 0, M_FIND, "0,1" },
    { "^$", ML, "a\n", 0, M_FIND, "2,2" },
    { "^", ML, "a\n", 1, M_FIND, "2,2" },
    { "^b", 0, "ab", 1, M_FIND, "!" },
    { "\\bab\\b", 0, "xab ab", 0, M_FIND, "4,6" },
    { "\\Bb", 0, "b ab", 0, M_FIND, "3,4" },
    { "\\b", 0, "", 0, M_FIND, "!" },
    { "\\B", 0, "", 0, M_FIND, "0,0" },
    { "a\\b", 0, "a\xc3\xa9", 0, M_FIND, "0,1" },
    /* case */
    { "ABC", I, "xabc", 0, M_FIND, "1,4" },
    { "[a-c]+", I, "xBCa", 0, M_FIND, "1,4" },
    { "[^a]", I, "Ab", 0, M_FIND, "1,2" },
    { "(?i)a", 0, "A", 0, M_FIND, "0,1" },
    { "(?i:a)b", 0, "AB", 0, M_FIND, "!" },
    { "(?i:a)b", 0, "Ab", 0, M_FIND, "0,2" },
    { "a(?i)b", 0, "aB", 0, M_FIND, "0,2" },
    { "(?:(?i)a)b", 0, "AB", 0, M_FIND, "!" },
    { "(?i)a(?-i)b", 0, "Ab AB", 0, M_FIND, "0,2" },
    { "\xc3\xa9", I, "\xc3\x89", 0, M_FIND, "!" },
    /* escapes, quoting */
    { "\\x41\\u0042\\x{43}", 0, "ABC", 0, M_FIND, "0,3" },
    { "\\x{AC00}", 0, "a\xea\xb0\x80", 0, M_FIND, "1,4" },
    { "\\t\\n", 0, "a\t\n", 0, M_FIND, "1,3" },
    { "\\.\\*\\\\", 0, "a.*\\", 0, M_FIND, "1,4" },
    { "\\Qa.b\\E.", 0, "axb a.bc", 0, M_FIND, "4,8" },
    { "\\Q(*\\E+", 0, "(**", 0, M_FIND, "0,3" },
    { "\\Qab", 0, "ab", 0, M_FIND, "0,2" },
    { "\\\xc3\xa9", 0, "\xc3\xa9", 0, M_FIND, "0,2" },
    /* one-character look-around */
    { "a(?=b)", 0, "ac ab", 0, M_FIND, "3,4" },
    { "a(?!b)", 0, "ab ac", 0, M_FIND, "3,4" },
    { "a(?!b)", 0, "a", 0, M_FIND, "0,1" },
    { "(?<=a)b", 0, "cb ab", 0, M_FIND, "4,5" },
    { "(?<!a)b", 0, "ab cb", 0, M_FIND, "4,5" },
    { "(?<!a)b", 0, "b", 0, M_FIND, "0,1" },
    { "(?<=\xea\xb0\x80)b", 0, "ab\xea\xb0\x80" "b", 0, M_FIND, "5,6" },
    { "(?<=[\\d])x", 0, "ax3x", 0, M_FIND, "3,4" },
    { "(?<!\\\\)\\|", 0, "a\\|b|", 0, M_FIND, "4,5" },
    { "(?=.)", 0, "\n", 0, M_FIND, "!" },
    /* \zs and \ze */
    { "foo\\zsbar", 0, "foobar", 0, M_FIND, "3,6" },
    { "foo\\zebar", 0, "foobar foo", 0, M_FIND, "0,3" },
    { "a\\zeb\\zsc", 0, "abc", 0, M_FIND, "2,2" },
    { "(a)\\zs(b)", 0, "ab", 0, M_FIND, "1,2 0,1 1,2" },
    /* malformed text: each maximal subpart is one U+FFFD */
    { ".", 0, "\xff", 0, M_FIND, "0,1" },
    { "a.b", 0, "a\xe2\x82" "b", 0, M_FIND, "0,4" },
    { "a..b", 0, "a\xe2\x82" "b", 0, M_FIND, "!" },
    { "\\x{FFFD}", 0, "a\xff", 0, M_FIND, "1,2" },
    { "\xef\xbf\xbd+", 0, "\xff\xfe", 0, M_FIND, "0,2" },
    { "[^a]+", 0, "\xc3\xa9\xed\xa0\x80", 0, M_FIND, "0,5" },
    { "x\\b", 0, "x\xff", 0, M_FIND, "0,1" },
    { ".$", 0, "a\xf0\x9f\x98", 0, M_FIND, "1,4" },
    /* anchored forms */
    { "b", 0, "ab", 0, M_AT, "!" },
    { "b", 0, "ab", 1, M_AT, "1,2" },
    { "a*", 0, "baa", 1, M_AT, "1,3" },
    { "a+", 0, "aaa", 0, M_WHOLE, "0,3" },
    { "a+", 0, "aab", 0, M_WHOLE, "!" },
    { "a|ab", 0, "ab", 0, M_WHOLE, "0,2" },
    { "(a|ab)(b?)", 0, "ab", 0, M_WHOLE, "0,2 0,1 1,2" },
    { "", 0, "", 0, M_WHOLE, "0,0" },
    { "a\\zeb", 0, "ab", 0, M_WHOLE, "0,1" },
    /* back references (RFC-0075 phase 2) */
    { "(a)\\1", 0, "baa", 0, M_FIND, "1,3 1,2" },
    { "(ab+)c\\1", 0, "abbcabb", 0, M_FIND, "0,7 0,3" },
    { "(\\w+)\\s+\\1", 0, "hello hello", 0, M_FIND, "0,11 0,5" },
    { "(a)(b)\\2\\1", 0, "abba", 0, M_FIND, "0,4 0,1 1,2" },
    { "([a-z])\\1{2}", 0, "aabbb", 0, M_FIND, "2,5 2,3" },
    { "(a)\\10", 0, "aa0", 0, M_FIND, "0,3 0,1" },
    { "(?i)(a)\\1", 0, "aA", 0, M_FIND, "0,2 0,1" },
    { "(a)(?i)\\1", 0, "aA", 0, M_FIND, "0,2 0,1" },
    { "((?i:a))\\1", 0, "aA", 0, M_FIND, "!" },
    { "((?i:a))\\1", 0, "Aa", 0, M_FIND, "!" },
    { "((?i:a))\\1", 0, "AA", 0, M_FIND, "0,2 0,1" },
    { "(?is)<(script|style)\\b.*?</\\1>", 0, "<SCRIPT>x\ny</script>", 0, M_FIND, "0,20 1,7" },
    { "(\xc3\xa9)\\1", I, "\xc3\xa9\xc3\x89", 0, M_FIND, "!" },
    { "(a)?\\1", 0, "", 0, M_FIND, "!" },
    { "(?:(a)|b)\\1", 0, "b", 0, M_FIND, "!" },
    { "(?:a(b)|(a)b)\\2", 0, "aba", 0, M_FIND, "0,3 - 0,1" },
    { "(\\1b|a)+", 0, "aab", 0, M_FIND, "0,3 1,3" },
    { "(a|b\\1)+", 0, "aba", 0, M_FIND, "0,3 1,3" },
    { "(a\\1)+", 0, "aa", 0, M_FIND, "!" },
    { "(a)\\1{0}", 0, "a", 0, M_FIND, "0,1 0,1" },
    { "(a?)\\1*", 0, "b", 0, M_FIND, "0,0 0,0" },
    { "(a?)\\1+", 0, "b", 0, M_FIND, "0,0 0,0" },
    { "(|(a))*\\1", 0, "aa", 0, M_FIND, "0,2 0,1 0,1" },
    { "((a*?)*)\\1", 0, "aa", 0, M_FIND, "0,2 0,1 0,1" },
    { "(?:\\1a|())+", 0, "a", 0, M_FIND, "0,0 0,0" },
    { "(a|)*\\1", 0, "a", 0, M_FIND, "!" },
    { "([\xea\xb0\x80-\xed\x9e\xa3]+)-\\1", 0, "\xed\x95\x9c\xea\xb8\x80-\xed\x95\x9c\xea\xb8\x80", 0, M_FIND, "0,13 0,6" },
    { "(.)\\1", 0, "\xff\xfe", 0, M_FIND, "0,2 0,1" },
    { "(.)\\1", 0, "\xe2\x82\xe2\x82\xac", 0, M_FIND, "!" },
    { "(a)\\1", 0, "aa", 0, M_WHOLE, "0,2 0,1" },
    { "(a)\\1", 0, "aab", 0, M_WHOLE, "!" },
    { "(a)\\1", 0, "xaa", 1, M_AT, "1,3 1,2" },
    { "(a)\\zs\\1", 0, "aa", 0, M_FIND, "1,2 0,1" },
    { "(a)\\ze\\1", 0, "aa", 0, M_FIND, "0,1 0,1" },
    /* PROVEN_REGEX_UNICODE_LINES (D-91) */
    { "a.b", UL, "a\rb a\nb axb", 0, M_FIND, "8,11" },
    { "a.b", UL, "a\xc2\x85" "b a\xe2\x80\xa8" "b a\xe2\x80\xa9" "b axb", 0, M_FIND, "17,20" },
    { "a.b", UL | DA, "a\rb", 0, M_FIND, "0,3" },
    { "(?s)a.b", UL, "a\xe2\x80\xa8" "b", 0, M_FIND, "0,5" },
    { "(?-s)a.b", UL | DA, "a\rb", 0, M_FIND, "!" },
    { "a(?=.)b", UL, "a\rb", 0, M_FIND, "!" },
    { "(?<=.)b", UL, "\xe2\x80\xa8" "b", 0, M_FIND, "!" },
    { "a$", UL, "a\n", 0, M_FIND, "0,1" },
    { "a$", UL, "a\r", 0, M_FIND, "0,1" },
    { "a$", UL, "a\r\n", 0, M_FIND, "0,1" },
    { "a$", UL, "a\xc2\x85", 0, M_FIND, "0,1" },
    { "a$", UL, "a\xe2\x80\xa8", 0, M_FIND, "0,1" },
    { "a$", UL, "a\xe2\x80\xa9", 0, M_FIND, "0,1" },
    { "a$", UL, "a\r\n\r\n", 0, M_FIND, "!" },
    { "\\r$", UL, "a\r\n", 0, M_FIND, "!" },
    { "a$", UL, "a\n", 0, M_WHOLE, "!" },
    { "^b", ML | UL, "a\r\nb", 0, M_FIND, "3,4" },
    { "^b", ML | UL, "a\rb", 0, M_FIND, "2,3" },
    { "^b", ML | UL, "a\xc2\x85" "b", 0, M_FIND, "3,4" },
    { "^b", ML | UL, "a\xe2\x80\xa8" "b", 0, M_FIND, "4,5" },
    { "^b", ML | UL, "a\xe2\x80\xa9" "b", 0, M_FIND, "4,5" },
    { "^", ML | UL, "", 0, M_FIND, "!" },
    { "^", ML | UL, "a\n", 2, M_FIND, "!" },
    { "\\r^", ML | UL, "a\r\nb", 0, M_FIND, "!" },
    { "\\r$", ML | UL, "a\r\nb", 0, M_FIND, "!" },
    { "a$", ML | UL, "a\r\nb", 0, M_FIND, "0,1" },
    { "a$", ML | UL, "a\xe2\x80\xa8" "b", 0, M_FIND, "0,1" },
    { "(?m)^b", UL, "a\r\nb", 0, M_FIND, "3,4" },
    { "(?-m)^b", ML | UL, "a\r\nb", 0, M_FIND, "!" },
    { "(a).\\1", UL, "a\ra\na\naxa", 0, M_FIND, "6,9 6,7" },
    { "^(a).*\\1$", ML | UL, "aba\r\n", 0, M_FIND, "0,3 0,1" },
};

static proven_err_t run_mode(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t t, size_t from, int mode,
                             proven_u64 steps, bool *found, proven_regex_span_t *sp, proven_size_t n) {
    if (mode == M_AT) return proven_regex_at(re, s, t, from, steps, found, sp, n);
    if (mode == M_WHOLE) return proven_regex_matches(re, s, t, steps, found, sp, n);
    return proven_regex_find(re, s, t, from, steps, found, sp, n);
}

static void spec_vectors(proven_regex_scratch_t *s) {
    int wrong = 0;
    for (size_t k = 0; k < sizeof VECS / sizeof VECS[0]; ++k) {
        const vec_t        *t = &VECS[k];
        proven_regex_t     *re = NULL;
        proven_regex_diag_t d;
        proven_err_t        e = proven_regex_compile(g_heap, v(t->pat), t->flags, &re, &d);
        if (!PROVEN_IS_OK(e)) printf("[PROVEN][TEST][INFO] /%s/: %s at %zu (%s)\n", t->pat, proven_err_name(e), (size_t)d.offset, d.why ? d.why : "");
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(e), "every spec pattern compiles", t->pat);
        proven_regex_span_t sp[8];
        bool                found = false;
        proven_size_t       ng    = proven_regex_info(re).groups + 1;
        e = run_mode(re, s, v(t->text), t->from, t->mode, PROVEN_REGEX_STEPS_AUTO, &found, sp, ng);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(e), "every spec vector runs", t->pat);
        char got[128];
        spans_text(found, sp, ng, got, sizeof got);
        if (strcmp(got, t->want) != 0) {
            printf("[PROVEN][TEST][INFO] vector %zu /%s/ on \"%s\": got %s, want %s\n", k, t->pat, t->text, got, t->want);
            ++wrong;
        }
        proven_regex_destroy(re);
    }
    PROVEN_TEST_ASSERT(wrong == 0, "every spec vector gives the spans RFC-0075 defines", "Each vector that does not is printed above with both results.");
    printf("[PROVEN][TEST][INFO] %zu spec vectors\n", sizeof VECS / sizeof VECS[0]);
}

/* ---- errors and limits ------------------------------------------------------------------------- */

typedef struct {
    const char  *pat;
    proven_err_t err;
    size_t       at; /* (size_t)-1: not checked */
} bad_t;

#define ANY_AT ((size_t)-1)

static const bad_t BAD[] = {
    { "(", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "a)", PROVEN_ERR_INVALID_FORMAT, 1 },
    { "(a", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "[a", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "[]", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "[b-a]", PROVEN_ERR_INVALID_FORMAT, 2 },
    { "*a", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "a**", PROVEN_ERR_INVALID_FORMAT, 2 },
    { "a{2}*", PROVEN_ERR_INVALID_FORMAT, 4 },
    { "a|*", PROVEN_ERR_INVALID_FORMAT, 2 },
    { "a{3,1}", PROVEN_ERR_INVALID_FORMAT, 1 },
    { "a{1001}", PROVEN_ERR_LIMIT, 1 },
    { "a{0,1001}", PROVEN_ERR_LIMIT, 1 },
    { "a\\", PROVEN_ERR_INVALID_FORMAT, 1 },
    { "\\1", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "(a)\\2", PROVEN_ERR_INVALID_FORMAT, 3 },
    { "[\\1]", PROVEN_ERR_INVALID_FORMAT, 1 },
    { "(?=\\1)", PROVEN_ERR_INVALID_FORMAT, 3 },
    { "\\k", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "\\z", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "\\x4", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "\\x{}", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "\\x{110000}", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "\\uD800", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "\\x{1234567}", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "(?<name>x)", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "(?P<n>x)", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "(?)", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "(?-)", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "(?x)", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "(?=ab)", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "(?=a*)", PROVEN_ERR_INVALID_FORMAT, 0 },
    { "(?<=)", PROVEN_ERR_INVALID_FORMAT, ANY_AT },
    { "(?=\\b)", PROVEN_ERR_INVALID_FORMAT, 3 },
    { "[\\b]", PROVEN_ERR_INVALID_FORMAT, 1 },
    { "[a-\\d]", PROVEN_ERR_INVALID_FORMAT, 3 },
    { "\xff", PROVEN_ERR_INVALID_ENCODING, 0 },
    { "a\xc3", PROVEN_ERR_INVALID_ENCODING, 1 },
    { "[\xed\xa0\x80]", PROVEN_ERR_INVALID_ENCODING, 1 },
};

static void errors_and_limits(proven_regex_scratch_t *s) {
    for (size_t k = 0; k < sizeof BAD / sizeof BAD[0]; ++k) {
        proven_regex_t     *re = (proven_regex_t *)(void *)&re;
        proven_regex_diag_t d;
        proven_err_t        e = proven_regex_compile(g_heap, v(BAD[k].pat), 0, &re, &d);
        if (e != BAD[k].err || (BAD[k].at != ANY_AT && d.offset != BAD[k].at))
            printf("[PROVEN][TEST][INFO] /%s/: %s at %zu (%s)\n", BAD[k].pat, proven_err_name(e), (size_t)d.offset, d.why ? d.why : "");
        PROVEN_TEST_ASSERT(e == BAD[k].err, "a malformed pattern is refused with the documented error", BAD[k].pat);
        PROVEN_TEST_ASSERT(BAD[k].at == ANY_AT || d.offset == BAD[k].at, "the diagnosis names where", BAD[k].pat);
        PROVEN_TEST_ASSERT(re == NULL && d.why != NULL && d.why[0], "a refusal leaves NULL and says why", BAD[k].pat);
        proven_regex_destroy(re);
    }

    static char big[70000];
    proven_regex_t     *re;
    proven_regex_diag_t d;
    /* 255 groups, then one more */
    size_t at = 0;
    for (int g = 0; g < 255; ++g) at += (size_t)snprintf(big + at, sizeof big - at, "(a)");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v(big), 0, &re, &d)), "255 groups are allowed", "");
    PROVEN_TEST_ASSERT(proven_regex_info(re).groups == 255, "and counted", "");
    proven_regex_destroy(re);
    snprintf(big + at, sizeof big - at, "(a)");
    PROVEN_TEST_ASSERT(proven_regex_compile(g_heap, v(big), 0, &re, &d) == PROVEN_ERR_LIMIT && d.offset == at, "the 256th group is a limit", "");
    /* nesting 250 deep, then 251 */
    for (int depth = 250; depth <= 251; ++depth) {
        at = 0;
        for (int k = 0; k < depth; ++k) big[at++] = '(';
        big[at++] = 'a';
        for (int k = 0; k < depth; ++k) big[at++] = ')';
        big[at] = 0;
        proven_err_t e = proven_regex_compile(g_heap, v(big), 0, &re, &d);
        PROVEN_TEST_ASSERT(depth == 250 ? PROVEN_IS_OK(e) : e == PROVEN_ERR_LIMIT, "groups nest 250 deep, no deeper", "");
        if (PROVEN_IS_OK(e)) proven_regex_destroy(re);
    }
    /* thousands of branches: the alternation is a loop, not recursion */
    at = 0;
    for (int k = 0; k < 20000; ++k) at += (size_t)snprintf(big + at, sizeof big - at, "%sa", k ? "|" : "");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v(big), 0, &re, &d)), "20,000 branches compile", "");
    {
        bool found;
        proven_regex_span_t sp[1];
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, v("xa"), 0, 0, &found, sp, 1)) && found && sp[0].start == 1, "and run", "");
    }
    proven_regex_destroy(re);
    /* the pattern's length, its instructions, the scratch it needs */
    memset(big, 'a', 65537);
    big[65537] = 0;
    PROVEN_TEST_ASSERT(proven_regex_compile(g_heap, (proven_u8str_view_t){ (const proven_byte_t *)big, 65536 }, 0, &re, &d) == PROVEN_ERR_LIMIT,
                       "64 KiB of pattern makes more than 65,535 instructions", "");
    PROVEN_TEST_ASSERT(proven_regex_compile(g_heap, v(big), 0, &re, &d) == PROVEN_ERR_LIMIT, "a pattern over 64 KiB is a limit", "");
    PROVEN_TEST_ASSERT(proven_regex_compile(g_heap, v("(?:a{1000}){100}"), 0, &re, &d) == PROVEN_ERR_LIMIT, "100,000 instructions are a limit", "");
    at = 0;
    for (int g = 0; g < 255; ++g) at += (size_t)snprintf(big + at, sizeof big - at, "(a)");
    snprintf(big + at, sizeof big - at, ".{1000}.{1000}.{1000}.{1000}");
    PROVEN_TEST_ASSERT(proven_regex_compile(g_heap, v(big), 0, &re, &d) == PROVEN_ERR_LIMIT, "a pattern needing over 16 MiB to run is a limit", "");
    /* arguments */
    PROVEN_TEST_ASSERT(proven_regex_compile(g_heap, v("a"), 0x100, &re, &d) == PROVEN_ERR_INVALID_ARG && re == NULL, "an unknown flag", "");
    PROVEN_TEST_ASSERT(proven_regex_compile(g_heap, v("a"), 0, NULL, &d) == PROVEN_ERR_INVALID_ARG, "no out", "");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("a"), 0, &re, NULL)), "no diag is fine", "");
    {
        bool                found;
        proven_regex_span_t sp[3];
        /* steps */
        PROVEN_TEST_ASSERT(proven_regex_find(re, s, v("bbbbba"), 0, 3, &found, sp, 1) == PROVEN_ERR_LIMIT, "too few steps", "");
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, v("bbbbba"), 0, 0, &found, sp, 1)) && found, "automatic steps suffice", "");
        /* positions */
        PROVEN_TEST_ASSERT(proven_regex_find(re, s, v("ab"), 3, 0, &found, sp, 1) == PROVEN_ERR_OUT_OF_BOUNDS, "from past the end", "");
        PROVEN_TEST_ASSERT(proven_regex_find(re, s, v("\xea\xb0\x80" "a"), 1, 0, &found, sp, 1) == PROVEN_ERR_INVALID_ARG, "from inside a character", "");
        PROVEN_TEST_ASSERT(proven_regex_find(re, s, v("\xea\xb0\x80" "a"), 2, 0, &found, sp, 1) == PROVEN_ERR_INVALID_ARG, "from inside a character", "");
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, v("\xea\xb0\x80" "a"), 3, 0, &found, sp, 1)) && found && sp[0].start == 3, "from after one", "");
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, v("\x80\x80" "a"), 1, 0, &found, sp, 1)) && found, "a stray continuation byte is a character", "");
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, v("ab"), 2, 0, &found, sp, 1)) && !found, "from the end", "");
        /* spans: fewer than groups, more than groups, none */
        sp[1] = sp[2] = (proven_regex_span_t){ 7, 7 };
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, v("ba"), 0, 0, &found, sp, 3)) && sp[0].start == 1 && sp[1].start == UNSET && sp[2].end == UNSET,
                           "spans past the groups are unset", "");
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, v("ba"), 0, 0, &found, NULL, 0)) && found, "no spans wanted", "");
        PROVEN_TEST_ASSERT(proven_regex_find(re, s, v("ba"), 0, 0, &found, NULL, 1) == PROVEN_ERR_INVALID_ARG, "spans wanted, none given", "");
        PROVEN_TEST_ASSERT(proven_regex_find(NULL, s, v("ba"), 0, 0, &found, sp, 1) == PROVEN_ERR_INVALID_ARG, "no regex", "");
        PROVEN_TEST_ASSERT(proven_regex_find(re, NULL, v("ba"), 0, 0, &found, sp, 1) == PROVEN_ERR_INVALID_ARG, "no scratch", "");
        PROVEN_TEST_ASSERT(proven_regex_find(re, s, (proven_u8str_view_t){ NULL, 1 }, 0, 0, &found, sp, 1) == PROVEN_ERR_INVALID_ARG, "no text", "");
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, (proven_u8str_view_t){ NULL, 0 }, 0, 0, &found, sp, 1)) && !found, "empty text", "");
        /* a scratch area too small for the pattern */
        proven_regex_scratch_t *tiny;
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_scratch_create(g_heap, 64, &tiny)), "a small scratch area", "");
        PROVEN_TEST_ASSERT(proven_regex_find(re, tiny, v("a"), 0, 0, &found, sp, 1) == PROVEN_ERR_LIMIT, "is a limit, not a failure", "");
        proven_regex_scratch_destroy(tiny);
        PROVEN_TEST_ASSERT(proven_regex_info(re).scratch_bytes > 0 && proven_regex_info(re).linear, "info", "");
    }
    proven_regex_destroy(re);
    proven_regex_destroy(NULL);
    proven_regex_scratch_destroy(NULL);
}

/* ---- next ------------------------------------------------------------------------------------- */

static void iteration(proven_regex_scratch_t *s) {
    static const struct {
        const char *pat, *text, *want;
    } T[] = {
        { "a*", "baa", "0,0 1,3 3,3" },
        { "a", "aaa", "0,1 1,2 2,3" },
        { "", "\xea\xb0\x80" "a", "0,0 3,3 4,4" },
        { "", "\xff\xc3", "0,0 1,1 2,2" },
        { "x*", "\xea\xb0\x80", "0,0 3,3" },
        { "b|", "ab", "0,0 1,2 2,2" },
        { "a\\zsb", "abab", "1,2 3,4" },
        { "a\\zeb", "abab", "0,1 2,3" },
        { "a\\ze", "aa", "0,1 1,2" },
        { "\\zsa", "aa", "0,1 1,2" },
        { "(\\w)\\1", "aabbcc", "0,2 2,4 4,6" },
    };
    for (size_t k = 0; k < sizeof T / sizeof T[0]; ++k) {
        proven_regex_t *re;
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v(T[k].pat), 0, &re, NULL)), "compiles", T[k].pat);
        char          got[128] = "";
        size_t        at = 0;
        proven_size_t pos = 0;
        for (int guard = 0; guard < 20; ++guard) {
            bool                found;
            proven_regex_span_t sp[1];
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_next(re, s, v(T[k].text), &pos, 0, &found, sp, 1)), "next runs", T[k].pat);
            if (!found) break;
            at += (size_t)snprintf(got + at, sizeof got - at, "%s%zu,%zu", at ? " " : "", (size_t)sp[0].start, (size_t)sp[0].end);
        }
        if (strcmp(got, T[k].want) != 0) printf("[PROVEN][TEST][INFO] next /%s/ on \"%s\": got %s, want %s\n", T[k].pat, T[k].text, got, T[k].want);
        PROVEN_TEST_ASSERT(strcmp(got, T[k].want) == 0, "next walks every match once and ends", "");
        bool found = true;
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_next(re, s, v(T[k].text), &pos, 0, &found, NULL, 0)) && !found, "and stays ended", "");
        proven_regex_destroy(re);
    }

    /* Unicode lines ^$ over CRLF pairs */
    {
        proven_regex_t *re;
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("^$"), ML | UL, &re, NULL)), "", "");
        char          got[64] = "";
        size_t        at      = 0;
        proven_size_t pos     = 0;
        for (int guard = 0; guard < 10; ++guard) {
            bool                found;
            proven_regex_span_t sp[1];
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_next(re, s, v("\r\n\r\n"), &pos, 0, &found, sp, 1)), "", "");
            if (!found) break;
            at += (size_t)snprintf(got + at, sizeof got - at, "%s%zu,%zu", at ? " " : "", (size_t)sp[0].start, (size_t)sp[0].end);
        }
        PROVEN_TEST_ASSERT(strcmp(got, "0,0 2,2") == 0, "next with ML|UL ^$ steps past CRLF cleanly", got);
        proven_regex_destroy(re);
    }
}

/* ---- the reference matcher ------------------------------------------------------------------- */

enum { N_CHAR, N_ANY, N_CLASS, N_CAT, N_ALT, N_GROUP, N_NCG, N_REP, N_BOL, N_EOL, N_WB, N_NWB };

typedef struct {
    int  k;
    char c;       /* N_CHAR */
    int  set;     /* N_CLASS: bits for 'a' 'b' 'c' ' ' */
    bool neg;     /* N_CLASS */
    int  kid[3];  /* N_CAT, N_ALT: up to three; N_GROUP, N_NCG, N_REP: one */
    int  nkid;
    int  g;       /* N_GROUP: its number, given when written out */
    int  lo, hi;  /* N_REP: hi -1 for no bound */
    bool lazy;    /* N_REP */
} node_t;

#define MAXN 64
#define MAXG 16

static node_t        N[MAXN];
static int           nn;
static proven_u64    rng_state = 0x9E3779B97F4A7C15ull;
static const char   *TX;
static size_t        TL;
static size_t        caps[2 * MAXG + 2];
static size_t        endpos;
static long          budget;
static bool          whole;

static unsigned rnd(unsigned n) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (unsigned)(rng_state % n);
}

static int gen(int depth) {
    if (nn >= MAXN - 4) return -1;
    int id = nn++;
    node_t *n = &N[id];
    memset(n, 0, sizeof *n);
    unsigned r = depth <= 0 ? rnd(10) : rnd(22);
    if (r < 4) { n->k = N_CHAR; n->c = "abc"[rnd(3)]; }
    else if (r < 5) n->k = N_ANY;
    else if (r < 7) { n->k = N_CLASS; n->set = 1 + (int)rnd(15); n->neg = rnd(3) == 0; }
    else if (r < 10) n->k = (int[]){ N_BOL, N_EOL, N_WB, N_NWB }[rnd(4)];
    else if (r < 13) { n->k = N_CAT; n->nkid = (int)rnd(4); }
    else if (r < 15) { n->k = N_ALT; n->nkid = 2 + (int)rnd(2); }
    else if (r < 17) { n->k = N_GROUP; n->nkid = 1; }
    else if (r < 18) { n->k = N_NCG; n->nkid = 1; }
    else {
        n->k = N_REP; n->nkid = 1; n->lazy = rnd(3) == 0;
        switch (rnd(6)) {
        case 0: n->lo = 0; n->hi = -1; break;
        case 1: n->lo = 1; n->hi = -1; break;
        case 2: n->lo = 0; n->hi = 1; break;
        case 3: n->lo = n->hi = (int)rnd(3); break;
        case 4: n->lo = (int)rnd(3); n->hi = -1; break;
        default: n->lo = (int)rnd(3); n->hi = n->lo + (int)rnd(3); break;
        }
    }
    for (int k = 0; k < n->nkid; ++k) {
        int c = gen(depth - 1);
        if (c < 0) { /* out of nodes: an empty sequence */
            c = nn++;
            memset(&N[c], 0, sizeof N[c]);
            N[c].k = N_CAT;
        }
        N[id].kid[k] = c;
    }
    return id;
}

static int ngroups;

static size_t put(char *o, size_t at, size_t cap, const char *s) {
    size_t l = strlen(s);
    if (at + l < cap) memcpy(o + at, s, l + 1);
    return at + l;
}

static size_t render(int id, char *o, size_t at, size_t cap);

static bool needs_wrap_for_rep(const node_t *n) {
    return n->k == N_CAT || n->k == N_ALT || n->k == N_REP;
}

static size_t render(int id, char *o, size_t at, size_t cap) {
    node_t *n = &N[id];
    char    b[32];
    switch (n->k) {
    case N_CHAR: b[0] = n->c; b[1] = 0; return put(o, at, cap, b);
    case N_ANY: return put(o, at, cap, ".");
    case N_CLASS: {
        size_t k = 0;
        b[k++] = '[';
        if (n->neg) b[k++] = '^';
        for (int j = 0; j < 4; ++j)
            if (n->set & (1 << j)) b[k++] = "abc "[j];
        b[k++] = ']';
        b[k] = 0;
        return put(o, at, cap, b);
    }
    case N_BOL: return put(o, at, cap, "^");
    case N_EOL: return put(o, at, cap, "$");
    case N_WB: return put(o, at, cap, "\\b");
    case N_NWB: return put(o, at, cap, "\\B");
    case N_CAT:
        for (int k = 0; k < n->nkid; ++k) {
            bool wrap = N[n->kid[k]].k == N_ALT;
            if (wrap) at = put(o, at, cap, "(?:");
            at = render(n->kid[k], o, at, cap);
            if (wrap) at = put(o, at, cap, ")");
        }
        return at;
    case N_ALT:
        for (int k = 0; k < n->nkid; ++k) {
            if (k) at = put(o, at, cap, "|");
            bool wrap = N[n->kid[k]].k == N_ALT;
            if (wrap) at = put(o, at, cap, "(?:");
            at = render(n->kid[k], o, at, cap);
            if (wrap) at = put(o, at, cap, ")");
        }
        return at;
    case N_GROUP:
        n->g = ++ngroups;
        at = put(o, at, cap, "(");
        at = render(n->kid[0], o, at, cap);
        return put(o, at, cap, ")");
    case N_NCG:
        at = put(o, at, cap, "(?:");
        at = render(n->kid[0], o, at, cap);
        return put(o, at, cap, ")");
    default: { /* N_REP */
        bool wrap = needs_wrap_for_rep(&N[n->kid[0]]);
        if (wrap) at = put(o, at, cap, "(?:");
        at = render(n->kid[0], o, at, cap);
        if (wrap) at = put(o, at, cap, ")");
        if (n->lo == 0 && n->hi == -1) at = put(o, at, cap, "*");
        else if (n->lo == 1 && n->hi == -1) at = put(o, at, cap, "+");
        else if (n->lo == 0 && n->hi == 1) at = put(o, at, cap, "?");
        else if (n->hi == -1) { snprintf(b, sizeof b, "{%d,}", n->lo); at = put(o, at, cap, b); }
        else if (n->hi == n->lo) { snprintf(b, sizeof b, "{%d}", n->lo); at = put(o, at, cap, b); }
        else { snprintf(b, sizeof b, "{%d,%d}", n->lo, n->hi); at = put(o, at, cap, b); }
        return n->lazy ? put(o, at, cap, "?") : at;
    }
    }
}

/* What is left to match: a node, a group's close, or the rest of a repetition. */
enum { K_DONE, K_NODE, K_CLOSE, K_REP };

typedef struct K {
    int              kind;
    int              node;  /* K_NODE, K_REP: the node; K_CLOSE: the group number */
    int              done;  /* K_REP: copies matched, this one included */
    size_t           start; /* K_REP: where this copy began */
    const struct K  *next;
} K;

static bool m(int id, size_t pos, const K *k);

static bool word_at(size_t p) {
    char c = TX[p];
    return (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c == '_';
}

static bool rep(int id, int done, size_t start, size_t pos, const K *k);

static bool cont(const K *k, size_t pos) {
    if (--budget < 0) return false;
    switch (k->kind) {
    case K_DONE:
        if (whole && pos != TL) return false;
        endpos = pos;
        return true;
    case K_NODE: return m(k->node, pos, k->next);
    case K_CLOSE: {
        size_t old = caps[2 * k->node + 1];
        caps[2 * k->node + 1] = pos;
        if (cont(k->next, pos)) return true;
        caps[2 * k->node + 1] = old;
        return false;
    }
    default: return rep(k->node, k->done, k->start, pos, k->next);
    }
}

/* After `done` copies of repetition `id`, now at pos. Used only for patterns where no unbounded
 * repetition can match empty, so a loop always moves on and needs no rule for empty rounds. */
static bool rep(int id, int done, size_t start, size_t pos, const K *k) {
    const node_t *n = &N[id];
    (void)start;
    K more = { K_REP, id, done + 1, pos, k };
    if (done < n->lo) return m(n->kid[0], pos, &more);
    if (n->hi != -1 && done >= n->hi) return cont(k, pos);
    if (n->lazy) return cont(k, pos) || m(n->kid[0], pos, &more);
    return m(n->kid[0], pos, &more) || cont(k, pos);
}

static bool m(int id, size_t pos, const K *k) {
    if (--budget < 0) return false;
    const node_t *n = &N[id];
    switch (n->k) {
    case N_CHAR: return pos < TL && TX[pos] == n->c && cont(k, pos + 1);
    case N_ANY: return pos < TL && TX[pos] != '\n' && cont(k, pos + 1);
    case N_CLASS: {
        if (pos >= TL) return false;
        bool in = false;
        for (int j = 0; j < 4; ++j)
            if ((n->set & (1 << j)) && TX[pos] == "abc "[j]) in = true;
        return in != n->neg && cont(k, pos + 1);
    }
    case N_BOL: return pos == 0 && cont(k, pos);
    case N_EOL: return pos == TL && cont(k, pos);
    case N_WB:
    case N_NWB: {
        bool b = (pos > 0 && word_at(pos - 1)) != (pos < TL && word_at(pos));
        return b == (n->k == N_WB) && cont(k, pos);
    }
    case N_CAT: {
        if (n->nkid == 0) return cont(k, pos);
        K ks[3];
        for (int j = n->nkid - 1; j >= 1; --j) ks[j] = (K){ K_NODE, n->kid[j], 0, 0, j + 1 < n->nkid ? &ks[j + 1] : k };
        return m(n->kid[0], pos, n->nkid > 1 ? &ks[1] : k);
    }
    case N_ALT:
        for (int j = 0; j < n->nkid; ++j)
            if (m(n->kid[j], pos, k)) return true;
        return false;
    case N_GROUP: {
        size_t old = caps[2 * n->g];
        caps[2 * n->g] = pos;
        K close = { K_CLOSE, n->g, 0, 0, k };
        if (m(n->kid[0], pos, &close)) return true;
        caps[2 * n->g] = old;
        return false;
    }
    case N_NCG: return m(n->kid[0], pos, k);
    default: return rep(id, 0, pos, pos, k);
    }
}

/* The reference's answer: found, and every group's span. false in *ok when it gave up. */
static bool ref_search(int root, const char *t, size_t from, int mode, size_t *out, bool *ok) {
    TX = t;
    TL = strlen(t);
    whole = mode == M_WHOLE;
    budget = 400000;
    K done = { K_DONE, 0, 0, 0, NULL };
    size_t last = mode == M_FIND ? TL : from;
    for (size_t s = from; s <= last; ++s) {
        for (size_t j = 0; j < 2 * MAXG + 2; ++j) caps[j] = UNSET;
        if (m(root, s, &done)) {
            out[0] = s;
            out[1] = endpos;
            for (int g = 1; g <= ngroups; ++g) {
                bool set = caps[2 * g] != UNSET && caps[2 * g + 1] != UNSET;
                out[2 * g] = set ? caps[2 * g] : UNSET;
                out[2 * g + 1] = set ? caps[2 * g + 1] : UNSET;
            }
            *ok = budget >= 0;
            return true;
        }
    }
    *ok = budget >= 0;
    return false;
}

/* Whether the node can match the empty string. */
static bool nullable(int id) {
    const node_t *n = &N[id];
    switch (n->k) {
    case N_CHAR: case N_ANY: case N_CLASS: return false;
    case N_CAT:
        for (int j = 0; j < n->nkid; ++j)
            if (!nullable(n->kid[j])) return false;
        return true;
    case N_ALT:
        for (int j = 0; j < n->nkid; ++j)
            if (nullable(n->kid[j])) return true;
        return false;
    case N_GROUP: case N_NCG: return nullable(n->kid[0]);
    case N_REP: return n->lo == 0 || nullable(n->kid[0]);
    default: return true; /* assertions */
    }
}

/* Whether some unbounded repetition has a body that can match empty: only then can a path come
 * back to the same point at the same position, and the empty-loop rule decide anything. */
static bool empty_cycle_possible(int id) {
    const node_t *n = &N[id];
    if (n->k == N_REP && n->hi == -1 && nullable(n->kid[0])) return true;
    for (int j = 0; j < n->nkid; ++j)
        if (empty_cycle_possible(n->kid[j])) return true;
    return false;
}

/* The second reference: the tree compiled here, again, to a program of the shape RFC-0075 3.5
 * gives, prov's (a loop's test before its body for `*`, after it for `+`; {n,} as n copies and a
 * `*`; optional copies that each skip to the end), run depth-first in priority order where each (instruction, position)
 * is visited once per search - RE2's bit-state rule, which gives the Pike VM's answers. It
 * checks the executor on every pattern, empty loops included; the meaning of empty loops rests
 * on the spec vectors and on agreement with prov. */
enum { P_CHAR, P_ANY, P_CLASS, P_SPLIT, P_JMP, P_SAVE, P_ASSERT, P_MATCH };

typedef struct {
    int op, x, y; /* P_SPLIT: x preferred, y other (absolute); P_CHAR, P_SAVE, P_ASSERT: x; P_CLASS: node */
} pinst_t;

#define MAXP 4096
static pinst_t P[MAXP];
static int     np;
static bool    p_over;

static int pemit(int op, int x, int y) {
    if (np >= MAXP) {
        p_over = true;
        return MAXP - 1;
    }
    P[np] = (pinst_t){ op, x, y };
    return np++;
}

static void pcomp(int id) {
    const node_t *n = &N[id];
    switch (n->k) {
    case N_CHAR: pemit(P_CHAR, n->c, 0); return;
    case N_ANY: pemit(P_ANY, 0, 0); return;
    case N_CLASS: pemit(P_CLASS, id, 0); return;
    case N_BOL: case N_EOL: case N_WB: case N_NWB: pemit(P_ASSERT, n->k, 0); return;
    case N_CAT:
        for (int j = 0; j < n->nkid; ++j) pcomp(n->kid[j]);
        return;
    case N_ALT: {
        int jmps[3], nj = 0;
        for (int j = 0; j < n->nkid; ++j) {
            if (j + 1 < n->nkid) {
                int sp = pemit(P_SPLIT, 0, 0);
                P[sp].x = np;
                pcomp(n->kid[j]);
                jmps[nj++] = pemit(P_JMP, 0, 0);
                P[sp].y = np;
            } else {
                pcomp(n->kid[j]);
            }
        }
        for (int j = 0; j < nj; ++j) P[jmps[j]].x = np;
        return;
    }
    case N_GROUP:
        pemit(P_SAVE, 2 * n->g, 0);
        pcomp(n->kid[0]);
        pemit(P_SAVE, 2 * n->g + 1, 0);
        return;
    case N_NCG: pcomp(n->kid[0]); return;
    default: break;
    }
    /* N_REP */
    if (n->hi == 0) return;
    if (n->lo == 0 && n->hi == -1) {
        int sp = pemit(P_SPLIT, 0, 0);
        pcomp(n->kid[0]);
        pemit(P_JMP, sp, 0);
        P[sp].x = n->lazy ? np : sp + 1;
        P[sp].y = n->lazy ? sp + 1 : np;
        return;
    }
    if (n->lo == 1 && n->hi == -1) { /* x+: the body, then the test that loops */
        int body = np;
        pcomp(n->kid[0]);
        int sp = pemit(P_SPLIT, 0, 0);
        P[sp].x = n->lazy ? np : body;
        P[sp].y = n->lazy ? body : np;
        return;
    }
    for (int c = 0; c < n->lo; ++c) pcomp(n->kid[0]);
    if (n->hi == -1) { /* x{n,}, n >= 2: n copies, then x* */
        int sp = pemit(P_SPLIT, 0, 0);
        pcomp(n->kid[0]);
        pemit(P_JMP, sp, 0);
        P[sp].x = n->lazy ? np : sp + 1;
        P[sp].y = n->lazy ? sp + 1 : np;
        return;
    }
    int splits[4], ns = 0;
    for (int c = n->lo; c < n->hi; ++c) {
        splits[ns++] = pemit(P_SPLIT, np + 1, 0);
        pcomp(n->kid[0]);
    }
    for (int j = 0; j < ns; ++j) {
        int body = splits[j] + 1;
        P[splits[j]].x = n->lazy ? np : body;
        P[splits[j]].y = n->lazy ? body : np;
    }
}

static unsigned char visited[MAXP][16];

static bool prun(int pc, size_t pos) {
    if (--budget < 0) return false;
    if (visited[pc][pos]) return false;
    visited[pc][pos] = 1;
    const pinst_t *in = &P[pc];
    switch (in->op) {
    case P_CHAR: return pos < TL && TX[pos] == in->x && prun(pc + 1, pos + 1);
    case P_ANY: return pos < TL && TX[pos] != '\n' && prun(pc + 1, pos + 1);
    case P_CLASS: {
        const node_t *n = &N[in->x];
        if (pos >= TL) return false;
        bool inset = false;
        for (int j = 0; j < 4; ++j)
            if ((n->set & (1 << j)) && TX[pos] == "abc "[j]) inset = true;
        return inset != n->neg && prun(pc + 1, pos + 1);
    }
    case P_SPLIT: return prun(in->x, pos) || prun(in->y, pos);
    case P_JMP: return prun(in->x, pos);
    case P_SAVE: {
        size_t old = caps[in->x];
        caps[in->x] = pos;
        if (prun(pc + 1, pos)) return true;
        caps[in->x] = old;
        return false;
    }
    case P_ASSERT: {
        bool ok;
        if (in->x == N_BOL) ok = pos == 0;
        else if (in->x == N_EOL) ok = pos == TL;
        else ok = ((pos > 0 && word_at(pos - 1)) != (pos < TL && word_at(pos))) == (in->x == N_WB);
        return ok && prun(pc + 1, pos);
    }
    default:
        if (whole && pos != TL) return false;
        endpos = pos;
        return true;
    }
}

static bool prog_search(const char *t, size_t from, int mode, size_t *out, bool *ok) {
    TX = t;
    TL = strlen(t);
    whole = mode == M_WHOLE;
    budget = 400000;
    for (int pc = 0; pc < np; ++pc) memset(visited[pc], 0, sizeof visited[pc]);
    size_t last = mode == M_FIND ? TL : from;
    for (size_t s = from; s <= last; ++s) { /* the visited set is kept across starts, as the VM's marks */
        for (size_t j = 0; j < 2 * MAXG + 2; ++j) caps[j] = UNSET;
        if (prun(0, s)) {
            out[0] = s;
            out[1] = endpos;
            for (int g = 1; g <= ngroups; ++g) {
                bool set = caps[2 * g] != UNSET && caps[2 * g + 1] != UNSET;
                out[2 * g] = set ? caps[2 * g] : UNSET;
                out[2 * g + 1] = set ? caps[2 * g + 1] : UNSET;
            }
            *ok = budget >= 0;
            return true;
        }
    }
    *ok = budget >= 0;
    return false;
}

static bool agree(const char *pat, const char *text, size_t from, int mode, const char *who, bool found, const proven_regex_span_t *sp,
                  bool rf, const size_t *want) {
    bool same = found == rf;
    for (int g = 0; same && found && g <= ngroups; ++g) same = sp[g].start == want[2 * g] && sp[g].end == want[2 * g + 1];
    if (!same) {
        char                got[256], exp[256];
        proven_regex_span_t ws[MAXG + 1];
        for (int g = 0; g <= ngroups; ++g) ws[g] = (proven_regex_span_t){ want[2 * g], want[2 * g + 1] };
        spans_text(found, sp, (proven_size_t)ngroups + 1, got, sizeof got);
        spans_text(rf, ws, (proven_size_t)ngroups + 1, exp, sizeof exp);
        printf("[PROVEN][TEST][INFO] /%s/ on \"%s\" from %zu mode %d: library %s, %s %s\n", pat, text, from, mode, got, who, exp);
    }
    return same;
}

static void against_reference(proven_regex_scratch_t *s) {
    static const char *const texts[] = { "", "a", "ab", "aab", "abc", "ba", "aaaa", "abab", "c a", "a\nb", "bca ab", "cc", "abcabc", "aa ba" };
    char     pat[512];
    unsigned tree_cases = 0, prog_cases = 0, back_cases = 0, back_limit = 0, gave_up = 0, cyclic = 0, wrong = 0;
    for (int round = 0; round < 6000 && wrong < 10; ++round) {
        nn = 0;
        ngroups = 0;
        int    root = gen(4);
        pat[0]      = 0;
        size_t len  = render(root, pat, 0, sizeof pat);
        if (len >= sizeof pat || ngroups > MAXG) continue;
        np     = 0;
        p_over = false;
        pemit(P_SAVE, 0, 0);
        pcomp(root);
        pemit(P_SAVE, 1, 0);
        pemit(P_MATCH, 0, 0);
        if (p_over) continue;
        bool cycle = empty_cycle_possible(root);
        cyclic += cycle;
        proven_regex_t     *re;
        proven_regex_diag_t d;
        proven_err_t        e = proven_regex_compile(g_heap, v(pat), 0, &re, &d);
        if (!PROVEN_IS_OK(e)) printf("[PROVEN][TEST][INFO] /%s/: %s at %zu (%s)\n", pat, proven_err_name(e), (size_t)d.offset, d.why ? d.why : "");
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(e), "every generated pattern compiles", pat);
        for (size_t t = 0; t < sizeof texts / sizeof texts[0]; ++t) {
            size_t tl = strlen(texts[t]);
            for (int mode = M_FIND; mode <= M_WHOLE; ++mode) {
                for (size_t from = 0; from <= (mode == M_WHOLE ? 0 : tl); ++from) {
                    proven_regex_span_t sp[MAXG + 1];
                    bool                found;
                    e = run_mode(re, s, v(texts[t]), from, mode, 0, &found, sp, (proven_size_t)ngroups + 1);
                    PROVEN_TEST_ASSERT(PROVEN_IS_OK(e), "a generated pattern runs within its automatic steps", pat);
                    /* Cross-check Pike VM against bounded backtracking executor on every backref-free program */
                    {
                        bool          bf = false;
                        proven_size_t *bbest = NULL, bend = 0;
                        rx_run_mode_t  rm = mode == M_AT ? RX_RUN_AT : (mode == M_WHOLE ? RX_RUN_WHOLE : RX_RUN_FIND);
                        proven_err_t   be = proven_internal_regex_run_back(re, s, v(texts[t]), from, rm, 400000u, &bf, &bbest, &bend);
                        if (PROVEN_IS_OK(be)) {
                            size_t bwant[2 * MAXG + 2];
                            if (bf) {
                                bwant[0] = bbest[0];
                                bwant[1] = bbest[1] == UNSET ? bend : bbest[1];
                                for (int g = 1; g <= ngroups; ++g) {
                                    bool set = bbest[2 * g] != UNSET && bbest[2 * g + 1] != UNSET;
                                    bwant[2 * g]     = set ? bbest[2 * g] : UNSET;
                                    bwant[2 * g + 1] = set ? bbest[2 * g + 1] : UNSET;
                                }
                            }
                            wrong += !agree(pat, texts[t], from, mode, "backtrack executor", found, sp, bf, bwant);
                            ++back_cases;
                        } else {
                            PROVEN_TEST_ASSERT(be == PROVEN_ERR_LIMIT, "backtracker only stops at step limit", pat);
                            ++back_limit;
                        }
                    }
                    size_t want[2 * MAXG + 2];
                    bool   ok;
                    bool   rf = prog_search(texts[t], from, mode, want, &ok);
                    if (ok) {
                        wrong += !agree(pat, texts[t], from, mode, "program reference", found, sp, rf, want);
                        ++prog_cases;
                    } else {
                        ++gave_up;
                    }
                    if (cycle) continue;
                    rf = ref_search(root, texts[t], from, mode, want, &ok);
                    if (ok) {
                        wrong += !agree(pat, texts[t], from, mode, "tree reference", found, sp, rf, want);
                        ++tree_cases;
                    } else {
                        ++gave_up;
                    }
                }
            }
        }
        proven_regex_destroy(re);
    }
    printf("[PROVEN][TEST][INFO] %u tree, %u program, %u backtracker cross-check (%u cycles, %u ref gave up, %u back limit)\n",
           tree_cases, prog_cases, back_cases, cyclic, gave_up, back_limit);
    PROVEN_TEST_ASSERT(wrong == 0, "the library agrees with both references and both executors agree on every group", "The cases are printed above (at most ten).");
    PROVEN_TEST_ASSERT(tree_cases > 50000 && prog_cases > 100000 && back_cases > 100000 && cyclic > 300 &&
                       gave_up * 100 < prog_cases && back_limit * 100 < back_cases,
                       "the comparison covers enough", "");
}

/* Cross-check Pike VM and backtracker under PROVEN_REGEX_UNICODE_LINES across all 6 line endings. */
static void unicode_lines_cross(proven_regex_scratch_t *s) {
    static const char *const utexts[] = {
        "", "\n", "\r", "\r\n", "\r\n\r\n", "a\r\nb\nc\r", "a\xc2\x85" "b", "a\xe2\x80\xa8" "b\xe2\x80\xa9", "ab\n\r"
    };
    static const unsigned uflags[] = { UL, UL | ML, UL | DA, UL | ML | DA };
    unsigned checked = 0, wrong = 0;
    for (int round = 0; round < 600 && wrong < 10; ++round) {
        nn = 0;
        ngroups = 0;
        int    root = gen(3);
        char   pat[512];
        pat[0] = 0;
        size_t len = render(root, pat, 0, sizeof pat);
        if (len >= sizeof pat || ngroups > MAXG) continue;
        unsigned fl = uflags[round & 3];
        proven_regex_t *re;
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v(pat), fl, &re, NULL)), "unicode-lines pattern compiles", pat);
        for (size_t t = 0; t < sizeof utexts / sizeof utexts[0]; ++t) {
            size_t tl = strlen(utexts[t]);
            for (int mode = M_FIND; mode <= M_WHOLE; ++mode) {
                for (size_t from = 0; from <= (mode == M_WHOLE ? 0 : tl); ++from) {
                    if (!proven_internal_regex_is_boundary((const proven_byte_t *)utexts[t], tl, from)) continue;
                    proven_regex_span_t sp[MAXG + 1];
                    bool                found = false;
                    PROVEN_TEST_ASSERT(PROVEN_IS_OK(run_mode(re, s, v(utexts[t]), from, mode, 0, &found, sp, (proven_size_t)ngroups + 1)),
                                       "Pike VM runs under UL", pat);
                    bool           bf = false;
                    proven_size_t *bbest = NULL, bend = 0;
                    rx_run_mode_t  rm = mode == M_AT ? RX_RUN_AT : (mode == M_WHOLE ? RX_RUN_WHOLE : RX_RUN_FIND);
                    proven_err_t   be = proven_internal_regex_run_back(re, s, v(utexts[t]), from, rm, 400000u, &bf, &bbest, &bend);
                    if (PROVEN_IS_OK(be)) {
                        size_t bwant[2 * MAXG + 2];
                        if (bf) {
                            bwant[0] = bbest[0];
                            bwant[1] = bbest[1] == UNSET ? bend : bbest[1];
                            for (int g = 1; g <= ngroups; ++g) {
                                bool set = bbest[2 * g] != UNSET && bbest[2 * g + 1] != UNSET;
                                bwant[2 * g]     = set ? bbest[2 * g] : UNSET;
                                bwant[2 * g + 1] = set ? bbest[2 * g + 1] : UNSET;
                            }
                        }
                        wrong += !agree(pat, utexts[t], from, mode, "backtrack UL", found, sp, bf, bwant);
                        ++checked;
                    }
                }
            }
        }
        proven_regex_destroy(re);
    }
    printf("[PROVEN][TEST][INFO] %u unicode-lines cross-check cases\n", checked);
    PROVEN_TEST_ASSERT(wrong == 0 && checked > 20000, "both executors agree under PROVEN_REGEX_UNICODE_LINES", "");
}

/* ReDoS, info.linear, backtracker step limits and stack max_bytes limit. */
static void redos_and_backtracker_limits(proven_regex_scratch_t *s) {
    proven_regex_t *re;
    bool            found;
    proven_regex_span_t sp[2];

    /* linear flag */
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("(a)"), 0, &re, NULL)), "", "");
    PROVEN_TEST_ASSERT(proven_regex_info(re).linear == true, "no backref -> linear", "");
    proven_regex_destroy(re);
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("(a)\\1{0}"), 0, &re, NULL)), "", "");
    PROVEN_TEST_ASSERT(proven_regex_info(re).linear == true, "deleted backref {0} -> linear", "");
    proven_regex_destroy(re);
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("(a)\\1"), 0, &re, NULL)), "", "");
    PROVEN_TEST_ASSERT(proven_regex_info(re).linear == false, "with backref -> not linear", "");
    proven_regex_destroy(re);

    /* Pike VM handles classic ReDoS in linear time without hitting limit */
    char evil_text[64];
    memset(evil_text, 'a', 60);
    evil_text[60] = 'b';
    evil_text[61] = 0;
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("(a+)+$"), 0, &re, NULL)), "", "");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, v(evil_text), 0, 0, &found, sp, 1)) && !found, "Pike VM resists (a+)+$", "");
    proven_regex_destroy(re);
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("(a|aa)*c"), 0, &re, NULL)), "", "");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, v(evil_text), 0, 0, &found, sp, 1)) && !found, "Pike VM resists (a|aa)*c", "");
    proven_regex_destroy(re);

    /* Backtracker hits PROVEN_ERR_LIMIT on exponential backref pattern, never false no-match */
    char a40[41];
    memset(a40, 'a', 40);
    a40[40] = 0;
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("((a+)+)\\1c"), 0, &re, NULL)), "", "");
    PROVEN_TEST_ASSERT(proven_regex_find(re, s, v(a40), 0, PROVEN_REGEX_STEPS_AUTO, &found, sp, 2) == PROVEN_ERR_LIMIT,
                       "backtracker ReDoS returns PROVEN_ERR_LIMIT under AUTO", "");
    PROVEN_TEST_ASSERT(proven_regex_find(re, s, v(a40), 0, 50, &found, sp, 2) == PROVEN_ERR_LIMIT,
                       "backtracker respects explicit max_steps", "");
    proven_regex_destroy(re);

    /* Adversarial long capture repeated in backref is step-budgeted */
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("(a+)\\1+b"), 0, &re, NULL)), "", "");
    PROVEN_TEST_ASSERT(proven_regex_find(re, s, v(a40), 0, 200, &found, sp, 2) == PROVEN_ERR_LIMIT,
                       "long capture backref checks step budget inside match", "");
    proven_regex_destroy(re);

    /* Backtracking stack growth bounded by scratch max_bytes (300 deep -> >4 KiB on first descent) */
    proven_regex_scratch_t *bounded = NULL;
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_scratch_create(g_heap, 4096, &bounded)), "", "");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("(a)(?:a|a)*\\1b"), 0, &re, NULL)), "", "");
    char deep_pat_text[320];
    memset(deep_pat_text, 'a', 300);
    deep_pat_text[300] = 0;
    PROVEN_TEST_ASSERT(proven_regex_find(re, bounded, v(deep_pat_text), 0, UINT64_MAX, &found, sp, 2) == PROVEN_ERR_LIMIT,
                       "backtracker stack stops at scratch max_bytes with PROVEN_ERR_LIMIT", "");
    proven_regex_scratch_destroy(bounded);
    proven_regex_destroy(re);
}

/* ---- the character rules on random bytes ------------------------------------------------------ */

static void character_rules(proven_regex_scratch_t *s) {
    static const proven_byte_t pool[] = { 'a', '\n', 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80, 0xFF, 0xED, 0xA0, 0xC0, 0xBF };
    proven_regex_t *dot, *empty;
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v("."), PROVEN_REGEX_DOTALL, &dot, NULL)), "", "");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v(""), 0, &empty, NULL)), "", "");
    unsigned checked = 0;
    for (int round = 0; round < 3000; ++round) {
        proven_byte_t t[12];
        size_t        n = rnd(12);
        for (size_t k = 0; k < n; ++k) t[k] = pool[rnd(sizeof pool)];
        proven_u8str_view_t tv = { t, n };
        /* forward segmentation, as the decoder steps */
        size_t     bound[13], nb = 0;
        proven_u32 unit[12];
        for (size_t p = 0; p < n;) {
            proven_utf8_char_t c = proven_utf8_decode_next(tv, p);
            bound[nb] = p;
            unit[nb++] = PROVEN_IS_OK(c.err) ? c.cp : 0xFFFD;
            p += c.len;
        }
        bound[nb] = n;
        /* every position: a start where segmentation puts one, INVALID_ARG elsewhere */
        for (size_t p = 0, b = 0; p <= n; ++p) {
            bool is = b <= nb && bound[b] == p;
            if (is) ++b;
            bool found;
            proven_regex_span_t sp[1];
            proven_err_t e = proven_regex_at(empty, s, tv, p, 0, &found, sp, 1);
            PROVEN_TEST_ASSERT(is ? PROVEN_IS_OK(e) && found : e == PROVEN_ERR_INVALID_ARG, "positions inside a character are refused, others taken", "");
        }
        /* `.` steps exactly one unit; the look-behind sees the unit before; next walks the units */
        proven_size_t pos = 0;
        for (size_t u = 0; u < nb; ++u) {
            bool found;
            proven_regex_span_t sp[1];
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_at(dot, s, tv, bound[u], 0, &found, sp, 1)) && found && sp[0].end == bound[u + 1],
                               "a dot covers one unit as the decoder divides the text", "");
            char pat[32];
            snprintf(pat, sizeof pat, "(?<=\\x{%X})", (unsigned)unit[u]);
            proven_regex_t *lb;
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v(pat), 0, &lb, NULL)), "", pat);
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_at(lb, s, tv, bound[u + 1], 0, &found, sp, 1)) && found,
                               "the character before a position is the unit forward decoding ends there", pat);
            proven_regex_destroy(lb);
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_next(empty, s, tv, &pos, 0, &found, sp, 1)) && found && sp[0].start == bound[u],
                               "an empty match steps one unit", "");
            ++checked;
        }
    }
    proven_regex_destroy(dot);
    proven_regex_destroy(empty);
    printf("[PROVEN][TEST][INFO] %u units on random bytes\n", checked);
}

/* ---- failing allocations --------------------------------------------------------------------- */

static long g_fail_after = -1;
static long g_live;

static proven_result_mem_mut_t f_alloc(void *ctx, proven_size_t size, proven_size_t align) {
    (void)ctx;
    if (g_fail_after == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (g_fail_after > 0) --g_fail_after;
    proven_result_mem_mut_t r = g_heap.alloc_fn(g_heap.ctx, size, align);
    if (PROVEN_IS_OK(r.err)) ++g_live;
    return r;
}
static proven_result_mem_mut_t f_realloc(void *ctx, void *old, proven_size_t os, proven_size_t ns, proven_size_t align) {
    (void)ctx;
    if (g_fail_after == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (g_fail_after > 0) --g_fail_after;
    return g_heap.realloc_fn(g_heap.ctx, old, os, ns, align);
}
static void f_free(void *ctx, void *p) {
    (void)ctx;
    if (p) --g_live;
    g_heap.free_fn(g_heap.ctx, p);
}

static void failing_allocations(void) {
    proven_allocator_t fa = { .ctx = NULL, .alloc_fn = f_alloc, .realloc_fn = f_realloc, .free_fn = f_free };
    static const char *const pats[] = {
        "(a|b)*[\xea\xb0\x80-\xed\x9e\xa3]{2,3}(?i)x[^\\d\\s]+(?<=y)",
        "(a)(?:a|a|a|a|a|a|a|a|a|a)*\\1b"
    };
    static const char *const haystacks[] = {
        "ab\xea\xb0\x80\xea\xb0\x80Xzzy",
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaab"
    };
    for (size_t p = 0; p < 2; ++p) {
        int nomem = 0;
        for (long k = 0;; ++k) {
            g_fail_after = k;
            g_live = 0;
            proven_regex_t *re = NULL;
            proven_err_t    e = proven_regex_compile(fa, v(pats[p]), 0, &re, NULL);
            if (PROVEN_IS_OK(e)) {
                proven_regex_scratch_t *s = NULL;
                e = proven_regex_scratch_create(fa, 0, &s);
                if (PROVEN_IS_OK(e)) {
                    bool found;
                    proven_regex_span_t sp[2];
                    e = proven_regex_find(re, s, v(haystacks[p]), 0, p == 1 ? 500000u : 0u, &found, sp, 2);
                    PROVEN_TEST_ASSERT(!PROVEN_IS_OK(e) || (found && sp[0].start == 0), "with memory, it matches", "");
                    proven_regex_scratch_destroy(s);
                }
                proven_regex_destroy(re);
                g_fail_after = -1;
                PROVEN_TEST_ASSERT(g_live == 0, "nothing is left allocated", "");
                if (PROVEN_IS_OK(e)) break;
            } else {
                PROVEN_TEST_ASSERT(re == NULL, "a failed compile leaves NULL", "");
            }
            PROVEN_TEST_ASSERT(e == PROVEN_ERR_NOMEM, "a failing allocation is NOMEM, nothing else", "");
            PROVEN_TEST_ASSERT(g_live == 0, "and leaves nothing allocated", "");
            ++nomem;
            PROVEN_TEST_ASSERT(k < 200, "the allocations end", "");
        }
        g_fail_after = -1;
        printf("[PROVEN][TEST][INFO] %d failing allocations (case %zu)\n", nomem, p);
        PROVEN_TEST_ASSERT(nomem >= 5, "several allocations were made to fail", "");
    }
}

/* ---- one compiled pattern, several threads ---------------------------------------------------- */

typedef struct {
    const proven_regex_t *re;
    const char           *text;
    int                   hits;
    proven_err_t          err;
} worker_t;

static void worker(void *ctx) {
    worker_t               *w = ctx;
    proven_regex_scratch_t *s;
    w->err = proven_regex_scratch_create(g_heap, 0, &s);
    if (!PROVEN_IS_OK(w->err)) return;
    for (int k = 0; k < 2000 && PROVEN_IS_OK(w->err); ++k) {
        proven_size_t pos = 0;
        bool          found = true;
        while (PROVEN_IS_OK(w->err) && found) {
            proven_regex_span_t sp[3];
            w->err = proven_regex_next(w->re, s, v(w->text), &pos, 0, &found, sp, 3);
            if (found) w->hits += (int)(sp[proven_regex_info(w->re).groups].end - sp[1].start);
        }
    }
    proven_regex_scratch_destroy(s);
}

static void threads(void) {
    static const char *const pats[] = { "(\\d+)-(\\d+)", "(\\d+)-\\1" };
    static const char *const txts[] = { "x 12-34 y 5-6 \xea\xb0\x80 7-8", "x 12-12 y 5-6 7-7" };
    const int                want[] = { 2000 * (5 + 3 + 3), 2000 * (2 + 1) };
    for (size_t p = 0; p < 2; ++p) {
        proven_regex_t *re;
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, v(pats[p]), 0, &re, NULL)), "", "");
        worker_t        w[4] = { 0 };
        proven_thread_t t[4] = { 0 };
        for (int k = 0; k < 4; ++k) {
            w[k].re   = re;
            w[k].text = txts[p];
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_thread_create(&t[k], NULL, worker, &w[k])), "a thread starts", "");
        }
        for (int k = 0; k < 4; ++k) PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_thread_join(&t[k])), "and ends", "");
        for (int k = 0; k < 4; ++k)
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(w[k].err) && w[k].hits == want[p], "each thread with its scratch gets the same answers", "");
        proven_regex_destroy(re);
    }
}

/* A class of many single characters, every other one from U+AC00, written in three orders: what is in
 * it does not depend on the order (cb_end sorts them). */
static void long_classes(proven_regex_scratch_t *s) {
    enum { N = 1500 };
    static char pat[N * 3 + 3];
    for (int order = 0; order < 3; ++order) {
        size_t n = 0;
        pat[n++] = '[';
        for (unsigned i = 0; i < N; ++i) {
            const unsigned k = order == 0 ? i : order == 1 ? N - 1 - i : (i * 7u) % N;
            const unsigned cp = 0xAC00u + 2u * k;
            pat[n++] = (char)(0xE0u | (cp >> 12));
            pat[n++] = (char)(0x80u | ((cp >> 6) & 63u));
            pat[n++] = (char)(0x80u | (cp & 63u));
        }
        pat[n++] = ']';
        proven_regex_t *re = NULL;
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_compile(g_heap, (proven_u8str_view_t){ (const proven_byte_t *)pat, n }, 0, &re, NULL)), "it compiles", "");
        for (unsigned k = 0; k < 2u * N; ++k) {
            const unsigned cp = 0xAC00u + k;
            const proven_byte_t t[3] = { (proven_byte_t)(0xE0u | (cp >> 12)), (proven_byte_t)(0x80u | ((cp >> 6) & 63u)), (proven_byte_t)(0x80u | (cp & 63u)) };
            bool found = false;
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_find(re, s, (proven_u8str_view_t){ t, 3 }, 0, 0, &found, NULL, 0)) && found == (k % 2 == 0), "every other one is in it", "");
        }
        proven_regex_destroy(re);
    }
}

int main(void) {
    PROVEN_TEST_SUITE("regex", "RFC-0075 phases 1 and 2: the Pike VM and bounded backtracker against spec vectors, reference matchers, character rules and edges.",
                      "Inspect regex/src/regex_compile.c, regex/src/regex_pike.c and regex/src/regex_back.c.");
    g_heap = proven_heap_allocator();
    proven_regex_scratch_t *s;
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_regex_scratch_create(g_heap, 0, &s)), "a scratch area", "");

    PROVEN_TEST_SECTION("spec vectors", "Hand-written from RFC-0075 3.1-3.5 and 4.", "The vector is printed.");
    spec_vectors(s);
    PROVEN_TEST_SECTION("errors and limits", "Malformed patterns, every limit, arguments.", "The pattern is printed.");
    errors_and_limits(s);
    PROVEN_TEST_SECTION("long classes", "1,500 characters in rising, falling and mixed order.", "Inspect range_sort.");
    long_classes(s);
    PROVEN_TEST_SECTION("next", "Walking all matches, empty ones included.", "The walk is printed.");
    iteration(s);
    PROVEN_TEST_SECTION("reference matcher", "Random patterns against references and between Pike VM and backtracker.", "The pattern, text and both answers are printed.");
    against_reference(s);
    PROVEN_TEST_SECTION("unicode lines cross-check", "Random patterns under PROVEN_REGEX_UNICODE_LINES between Pike VM and backtracker.", "");
    unicode_lines_cross(s);
    PROVEN_TEST_SECTION("ReDoS and backtracker limits", "linear flag, step budget, and scratch max_bytes bound.", "");
    redos_and_backtracker_limits(s);
    PROVEN_TEST_SECTION("character rules", "Random bytes, malformed included: positions, the dot, the character before, next.", "");
    character_rules(s);
    PROVEN_TEST_SECTION("failing allocations", "Each allocation in turn fails (Pike VM and backtracker).", "");
    failing_allocations();
    PROVEN_TEST_SECTION("threads", "Four threads share one compiled pattern (both executors).", "");
    threads();

    proven_regex_scratch_destroy(s);
    PROVEN_TEST_PASS("the regex library behaves as RFC-0075 defines.");
    return 0;
}
