/* SPDX-License-Identifier: MIT */
/* test_unit_luapat.c - Lua 5.4 pattern matcher in proven_fmt (RFC-0075 phase 3). */

#include "proven.h"
#include "proven/luapat.h"
#include "proven/alloc_check.h"
#include "proven_test.h"
#include <stdio.h>
#include <string.h>

static proven_u8str_view_t sv(const char *s) {
    return (proven_u8str_view_t){ (const proven_byte_t *)s, strlen(s) };
}

typedef struct {
    proven_allocator_t inner;
    proven_i64         fail_after;
} test_fail_ctx_t;

static proven_result_mem_mut_t fail_alloc_fn(void *raw, proven_size_t size, proven_size_t align) {
    test_fail_ctx_t *ctx = (test_fail_ctx_t *)raw;
    if (ctx->fail_after == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (ctx->fail_after > 0) --ctx->fail_after;
    return ctx->inner.alloc_fn(ctx->inner.ctx, size, align);
}

static proven_result_mem_mut_t fail_realloc_fn(void *raw, void *old_ptr, proven_size_t os,
                                               proven_size_t ns, proven_size_t align) {
    test_fail_ctx_t *ctx = (test_fail_ctx_t *)raw;
    if (ns > 0 && ctx->fail_after == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (ns > 0 && ctx->fail_after > 0) --ctx->fail_after;
    return ctx->inner.realloc_fn(ctx->inner.ctx, old_ptr, os, ns, align);
}

static void fail_free_fn(void *raw, void *ptr) {
    test_fail_ctx_t *ctx = (test_fail_ctx_t *)raw;
    ctx->inner.free_fn(ctx->inner.ctx, ptr);
}

typedef struct {
    bool   keep_on_even;
    bool   fail_on_third;
    size_t calls;
} test_repl_ctx_t;

static proven_err_t test_repl_cb(
    void *ctx_ptr,
    proven_u8str_view_t whole,
    const proven_luapat_cap_t *caps,
    proven_size_t ncaps,
    proven_allocator_t alloc,
    proven_u8str_t *out,
    bool *keep_original) {
    (void)caps; (void)ncaps;
    test_repl_ctx_t *ctx = (test_repl_ctx_t *)ctx_ptr;
    ctx->calls++;
    if (ctx->fail_on_third && ctx->calls == 3u) return PROVEN_ERR_CANCELLED;
    if (ctx->keep_on_even && (ctx->calls % 2u) == 0u) {
        *keep_original = true;
        return PROVEN_OK;
    }
    *keep_original = false;
    proven_err_t err = proven_u8str_append_byte(alloc, out, '<');
    if (err != PROVEN_OK) return err;
    err = proven_u8str_append_grow(alloc, out, whole);
    if (err != PROVEN_OK) return err;
    return proven_u8str_append_byte(alloc, out, '>');
}

int main(void) {
    PROVEN_TEST_SUITE("luapat: Lua 5.4 string patterns",
        "Validate syntax rules, all classes/sets/quantifiers/captures/anchors/balanced/frontier items, gmatch/gsub semantics, upfront validation, step/depth limits, and OOM rollback.",
        "Inspect fmt/src/luapat.c and ops/checks/luapat-lua-diff/diff.c.");

    proven_allocator_t heap = proven_heap_allocator();

    PROVEN_TEST_SECTION("find: Lua 5.4 syntax and edge vectors",
        "Classes, ranges, brackets with leading ']', anchors, quantifiers, %b, %f, %z, backrefs, and position captures.",
        "Inspect lp_match, lp_match_class, lp_match_bracket_class in fmt/src/luapat.c.");
    {
        bool found = false;
        proven_size_t st = 0, en = 0, nc = 0;
        proven_luapat_cap_t caps[PROVEN_LUAPAT_CAPTURES_MAX];

        /* Basic find + captures + position captures */
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("ab123cd"), sv("()%d+()"), 0, 0, &found, &st, &en, caps, &nc) == PROVEN_OK &&
                           found && st == 2 && en == 5 && nc == 2 &&
                           caps[0].position && caps[0].start == 2 && caps[0].len == 0 &&
                           caps[1].position && caps[1].start == 5 && caps[1].len == 0,
            "position captures return 0-based byte offsets", "");

        /* ^ anchors at init; init > size is not-found with PROVEN_OK */
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("abc"), sv("^b"), 1, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 1 && en == 2,
            "leading ^ anchors at 0-based init offset", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("ab"), sv("^$"), 2, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 2 && en == 2,
            "^$ matches empty slice at init == s.size", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("ab"), sv("a"), 3, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK && !found,
            "init > s.size returns not found cleanly", "");

        /* $ is anchor only at very end of pattern; literal otherwise */
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("ab"), sv("($)"), 0, 0, &found, &st, &en, caps, &nc) == PROVEN_OK && !found,
            "non-final $ inside parens is literal", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("a$b"), sv("$b"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 1 && en == 3,
            "non-final $ matches literal '$'", "");

        /* (a)* treats * as literal '*' after group */
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("aa"), sv("(a)*"), 0, 0, &found, &st, &en, caps, &nc) == PROVEN_OK && !found,
            "quantifiers never apply to capture groups", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("a*"), sv("(a)*"), 0, 0, &found, &st, &en, caps, &nc) == PROVEN_OK &&
                           found && st == 0 && en == 2 && nc == 1 && caps[0].len == 1,
            "(a)* matches group followed by literal '*'", "");

        /* Bracket edge rules matching Lua 5.4 */
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("-"), sv("[%a-z]"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK && found,
            "[%a-z] matches literal '-' (class followed by '-')", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("a"), sv("[z-a]"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK && !found,
            "inverted range [z-a] matches nothing without error", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("]"), sv("[]a]"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK && found,
            "leading ']' inside bracket class is included verbatim", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("x"), sv("[^]a]"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK && found &&
                           proven_luapat_find(sv("]"), sv("[^]a]"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK && !found,
            "negated bracket [^]a] excludes leading ']'", "");

        /* %z / %Z with embedded NUL */
        proven_u8str_view_t nul_s = { (const proven_byte_t *)"a\0b", 3 };
        PROVEN_TEST_ASSERT(proven_luapat_find(nul_s, sv("%z"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 1 && en == 2,
            "%z matches embedded NUL byte", "");
        PROVEN_TEST_ASSERT(proven_luapat_find((proven_u8str_view_t){ (const proven_byte_t *)"\0z", 2 },
                                              sv("%Z"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 1 && en == 2,
            "%Z skips embedded NUL and matches non-NUL byte", "");

        /* Greedy vs lazy, %b, %f, backref */
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("aaabbb"), sv("a+b"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 0 && en == 4,
            "greedy + consumes all leading 'a'", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("aaabbb"), sv("a-b"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 0 && en == 4,
            "lazy - expands minimally from start pos", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("xxaaabbb"), sv("a-b"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 2 && en == 6,
            "leftmost start wins even with lazy '-'", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("zzab"), sv("z-ab"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 0 && en == 4,
            "lazy quantifier advances until continuation matches", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("ab123"), sv("1-"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 0 && en == 0,
            "empty lazy match at 0", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("a(b(c)d)e"), sv("%b()"), 0, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK &&
                           found && st == 1 && en == 8,
            "%b() matches balanced parentheses", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("foobar bar foo"), sv("%f[%a](%a+)%f[%A]"), 0, 0, &found, &st, &en, caps, &nc) == PROVEN_OK &&
                           found && st == 0 && en == 6 && nc == 1 && caps[0].len == 6,
            "%f frontier detects start/end word boundaries", "");
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("xyxyab"), sv("(%a%a)%1"), 0, 0, &found, &st, &en, caps, &nc) == PROVEN_OK &&
                           found && st == 0 && en == 4,
            "%1 matches exact earlier capture", "");
    }

    PROVEN_TEST_SECTION("class completeness: all 256 byte values against Lua C-locale classes",
        "Verify %a %c %d %g %l %p %s %u %w %x %z and their uppercase negations on every byte 0..255.",
        "Inspect lp_match_class in fmt/src/luapat.c.");
    {
        static const char *const CL[] = { "a", "c", "d", "g", "l", "p", "s", "u", "w", "x", "z" };
        for (size_t ci = 0; ci < sizeof CL / sizeof CL[0]; ++ci) {
            char pos[4] = { '%', CL[ci][0], 0 };
            char neg[4] = { '%', (char)(CL[ci][0] - ('a' - 'A')), 0 };
            for (int b = 0; b < 256; ++b) {
                proven_byte_t ch = (proven_byte_t)b;
                bool f1 = false, f2 = false;
                PROVEN_TEST_ASSERT(proven_luapat_find((proven_u8str_view_t){ &ch, 1 }, sv(pos), 0, 0, &f1, NULL, NULL, NULL, NULL) == PROVEN_OK &&
                                   proven_luapat_find((proven_u8str_view_t){ &ch, 1 }, sv(neg), 0, 0, &f2, NULL, NULL, NULL, NULL) == PROVEN_OK &&
                                   (f1 != f2),
                    "lowercase class and uppercase complement partition 0..255 cleanly", "");
            }
        }
    }

    PROVEN_TEST_SECTION("upfront pattern and template validation",
        "Malformed patterns fail with PROVEN_ERR_INVALID_FORMAT regardless of subject; >32 captures fail with PROVEN_ERR_LIMIT.",
        "Inspect lp_validate_impl and lp_validate_repl in fmt/src/luapat.c.");
    {
        static const char *const BAD[] = {
            "a%", "(", ")", "((a)", "[]", "[^]", "%b", "%ba", "%f", "%fa", "%f[a", "%0", "%1", "(a%1)", "abc)"
        };
        for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; ++i) {
            PROVEN_TEST_ASSERT(proven_luapat_validate(sv(BAD[i])) == PROVEN_ERR_INVALID_FORMAT,
                "malformed Lua pattern refused upfront", "");
            bool f = false;
            PROVEN_TEST_ASSERT(proven_luapat_find(sv("unrelated subject"), sv(BAD[i]), 0, 0, &f, NULL, NULL, NULL, NULL) == PROVEN_ERR_INVALID_FORMAT && !f,
                "find refuses malformed pattern even if error token would not be reached", "");
        }

        /* 33 captures exceeds PROVEN_LUAPAT_CAPTURES_MAX (32). */
        char many[128];
        for (size_t i = 0; i < 33u; ++i) {
            many[i * 2u] = '(';
            many[i * 2u + 1u] = ')';
        }
        many[66] = '\0';
        PROVEN_TEST_ASSERT(proven_luapat_validate(sv(many)) == PROVEN_ERR_LIMIT,
            "more than 32 captures rejected with PROVEN_ERR_LIMIT", "");

        /* Bad gsub replacement templates fail before writing to out */
        proven_u8str_t out = {0};
        PROVEN_TEST_ASSERT(proven_luapat_gsub(heap, sv("unrelated"), sv("z"), sv("bad%x"), PROVEN_LUAPAT_REPLACE_ALL, 0, &out, NULL) == PROVEN_ERR_INVALID_FORMAT,
            "invalid %x in gsub replacement fails upfront", "");
        PROVEN_TEST_ASSERT(proven_luapat_gsub(heap, sv("unrelated"), sv("(%a)"), sv("%2"), PROVEN_LUAPAT_REPLACE_ALL, 0, &out, NULL) == PROVEN_ERR_INVALID_FORMAT,
            "out-of-range %2 capture index fails upfront", "");
        PROVEN_TEST_ASSERT(proven_luapat_gsub(heap, sv("unrelated"), sv("z"), sv("x%"), PROVEN_LUAPAT_REPLACE_ALL, 0, &out, NULL) == PROVEN_ERR_INVALID_FORMAT,
            "trailing % in gsub replacement fails upfront", "");
        proven_u8str_destroy(heap, &out);
    }

    PROVEN_TEST_SECTION("gmatch iterator and gsub replacement rules",
        "Verify leading '^' as literal in gmatch, lastmatch empty rule, %0/%1 without captures, 0-based position captures, callbacks, and atomic OOM rollback.",
        "Inspect proven_luapat_iter_next and lp_gsub_impl in fmt/src/luapat.c.");
    {
        /* gmatch leading ^ is literal per Lua 5.4 */
        proven_luapat_iter_t it;
        proven_luapat_iter_init(&it, sv("^a^b^"), sv("^%a"), 0);
        bool found = false;
        proven_size_t st = 0, en = 0;
        PROVEN_TEST_ASSERT(proven_luapat_iter_next(&it, &found, &st, &en, NULL, NULL) == PROVEN_OK && found && st == 0 && en == 2,
            "gmatch first ^a", "");
        PROVEN_TEST_ASSERT(proven_luapat_iter_next(&it, &found, &st, &en, NULL, NULL) == PROVEN_OK && found && st == 2 && en == 4,
            "gmatch second ^b", "");
        PROVEN_TEST_ASSERT(proven_luapat_iter_next(&it, &found, &st, &en, NULL, NULL) == PROVEN_OK && !found,
            "gmatch ends cleanly", "");

        /* gmatch empty lastmatch rule: "a" with "a*" produces only 1 match ("a") */
        proven_luapat_iter_init(&it, sv("a"), sv("a*"), 0);
        PROVEN_TEST_ASSERT(proven_luapat_iter_next(&it, &found, &st, &en, NULL, NULL) == PROVEN_OK && found && st == 0 && en == 1,
            "gmatch a* on a emits 'a'", "");
        PROVEN_TEST_ASSERT(proven_luapat_iter_next(&it, &found, &st, &en, NULL, NULL) == PROVEN_OK && !found,
            "gmatch lastmatch skips trailing empty at same end", "");

        /* gsub: %1 with 0 captures, () 0-based position, max_repl */
        proven_u8str_t out = {0};
        proven_size_t cnt = 0;
        PROVEN_TEST_ASSERT(proven_luapat_gsub(heap, sv("abc"), sv("b"), sv("[%1]"), PROVEN_LUAPAT_REPLACE_ALL, 0, &out, &cnt) == PROVEN_OK &&
                           cnt == 1 && proven_u8str_view_eq(proven_u8str_as_view(&out), sv("a[b]c")),
            "%1 with 0 captures expands to whole match", "");
        (void)proven_u8str_reset(&out);

        PROVEN_TEST_ASSERT(proven_luapat_gsub(heap, sv("abc"), sv("()b"), sv("%1"), PROVEN_LUAPAT_REPLACE_ALL, 0, &out, &cnt) == PROVEN_OK &&
                           cnt == 1 && proven_u8str_view_eq(proven_u8str_as_view(&out), sv("a1c")),
            "() position capture formats 0-based byte offset in gsub", "");
        (void)proven_u8str_reset(&out);

        PROVEN_TEST_ASSERT(proven_luapat_gsub(heap, sv("aaa"), sv("a"), sv("X"), 0, 0, &out, &cnt) == PROVEN_OK &&
                           cnt == 0 && proven_u8str_view_eq(proven_u8str_as_view(&out), sv("aaa")),
            "max_repl=0 replaces nothing and preserves s", "");

        /* Callback keep_original and atomic rollback on error */
        (void)proven_u8str_reset(&out);
        PROVEN_TEST_ASSERT(proven_u8str_append_grow(heap, &out, sv("prefix:")) == PROVEN_OK, "seed prefix", "");
        test_repl_ctx_t ctx = { .keep_on_even = true, .fail_on_third = false, .calls = 0 };
        PROVEN_TEST_ASSERT(proven_luapat_gsub_fn(heap, sv("one two three"), sv("%a+"), test_repl_cb, &ctx,
                                                 PROVEN_LUAPAT_REPLACE_ALL, 0, &out, &cnt) == PROVEN_OK &&
                           cnt == 3 && proven_u8str_view_eq(proven_u8str_as_view(&out), sv("prefix:<one> two <three>")),
            "gsub_fn appends to out and supports keep_original", "");

        ctx = (test_repl_ctx_t){ .keep_on_even = false, .fail_on_third = true, .calls = 0 };
        PROVEN_TEST_ASSERT(proven_luapat_gsub_fn(heap, sv("one two three"), sv("%a+"), test_repl_cb, &ctx,
                                                 PROVEN_LUAPAT_REPLACE_ALL, 0, &out, &cnt) == PROVEN_ERR_CANCELLED &&
                           cnt == 0 && proven_u8str_view_eq(proven_u8str_as_view(&out), sv("prefix:<one> two <three>")),
            "gsub_fn error rolls back out to its pre-call length", "");
        proven_u8str_destroy(heap, &out);

        /* OOM injection via failing allocator wrapped by proven_alloc_check */
        test_fail_ctx_t fctx = { .inner = heap, .fail_after = -1 };
        proven_allocator_t fa = {
            .ctx = &fctx,
            .alloc_fn = fail_alloc_fn,
            .realloc_fn = fail_realloc_fn,
            .free_fn = fail_free_fn,
        };
        proven_alloc_check_t chk;
        proven_alloc_check_entry_t entries[16];
        proven_allocator_t ca = proven_alloc_check_wrap(&chk, fa, entries, 16);
        proven_u8str_t chk_s = {0};
        PROVEN_TEST_ASSERT(proven_u8str_append_grow(ca, &chk_s, sv("keep:")) == PROVEN_OK, "seed under chk", "");
        fctx.fail_after = 0;
        PROVEN_TEST_ASSERT(proven_luapat_gsub(ca, sv("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"), sv("a"), sv("bbbb"),
                                              PROVEN_LUAPAT_REPLACE_ALL, 0, &chk_s, &cnt) == PROVEN_ERR_NOMEM &&
                           cnt == 0 && proven_u8str_view_eq(proven_u8str_as_view(&chk_s), sv("keep:")),
            "OOM rolls back out cleanly", "");
        proven_u8str_destroy(ca, &chk_s);
        PROVEN_TEST_ASSERT(proven_alloc_check_live(&chk) == 0 && chk.faults == 0, "no leaks after OOM rollback", "");
    }

    PROVEN_TEST_SECTION("safety bounds: step limit, recursion depth limit, and invalid arguments",
        "Ensure pathological backtracking hits max_steps with PROVEN_ERR_LIMIT and deep nesting hits depth 200.",
        "Inspect PROVEN_LUAPAT_DEPTH_MAX and max_steps in fmt/src/luapat.c.");
    {
        bool found = false;
        PROVEN_TEST_ASSERT(proven_luapat_find(sv("aaaaaaaaaaaaaaaaaaaaaaaaaab"),
                                              sv("a*a*a*a*a*c"), 0, 200, &found, NULL, NULL, NULL, NULL) == PROVEN_ERR_LIMIT,
            "pathological backtrack halts cleanly with PROVEN_ERR_LIMIT", "");

        /* Nesting > 200 depth (chained lazy quantifiers recurse inside lp_match without >32 captures) */
        char deep_pat[512];
        for (size_t i = 0; i < 210u; ++i) {
            deep_pat[i * 2u] = 'a';
            deep_pat[i * 2u + 1u] = '?';
        }
        deep_pat[420] = 'b';
        deep_pat[421] = '\0';
        char deep_sub[256];
        memset(deep_sub, 'a', 210);
        deep_sub[210] = 'b';
        deep_sub[211] = '\0';
        PROVEN_TEST_ASSERT(proven_luapat_find(sv(deep_sub), sv(deep_pat), 0, UINT64_MAX, &found, NULL, NULL, NULL, NULL) == PROVEN_ERR_LIMIT,
            "recursion exceeding PROVEN_LUAPAT_DEPTH_MAX (200) returns PROVEN_ERR_LIMIT", "");

        PROVEN_TEST_ASSERT(proven_luapat_find(sv("a"), sv("a"), 0, 0, NULL, NULL, NULL, NULL, NULL) == PROVEN_ERR_INVALID_ARG,
            "NULL found rejected", "");
        PROVEN_TEST_ASSERT(proven_luapat_validate((proven_u8str_view_t){ NULL, 3 }) == PROVEN_ERR_INVALID_ARG,
            "NULL pat ptr with nonzero size rejected", "");
    }

    PROVEN_TEST_SECTION("the step budget covers what one step reads (RFC-0090 F-P5-1)",
        "%b and %1 read many bytes in one step; the budget must bound them too.",
        "Read lp_charge in fmt/src/luapat.c.");
    {
        enum { N = 1 << 17 };
        proven_allocator_t heap = proven_heap_allocator();
        proven_result_mem_mut_t m = heap.alloc_fn(heap.ctx, N, 1);
        PROVEN_TEST_ASSERT(m.err == PROVEN_OK, "a long subject", "");
        const proven_u8str_view_t subj = { m.value.ptr, N };
        bool found = true;
        memset(m.value.ptr, '(', N);
        PROVEN_TEST_ASSERT(proven_luapat_find(subj, sv("%b()"), 0, 0, &found, NULL, NULL, NULL, NULL) == PROVEN_ERR_LIMIT && !found,
            "unbalanced brackets end at the budget", "");
        memset(m.value.ptr, 'a', N);
        PROVEN_TEST_ASSERT(proven_luapat_find(subj, sv("(.*)%1x"), 0, 0, &found, NULL, NULL, NULL, NULL) == PROVEN_ERR_LIMIT && !found,
            "a back reference compared over and over ends at the budget", "");
        memset(m.value.ptr, '(', N / 2);
        memset(m.value.ptr + N / 2, ')', N / 2);
        proven_size_t end = 0;
        PROVEN_TEST_ASSERT(proven_luapat_find(subj, sv("^%b()$"), 0, 0, &found, NULL, &end, NULL, NULL) == PROVEN_OK && found && end == N,
            "one long balanced run is within it", "");
        heap.free_fn(heap.ctx, m.value.ptr);
    }

    PROVEN_TEST_SECTION("an empty view without a pointer",
        "A zero view is an empty subject, pattern or replacement, and answers as \"\" does: a pattern that matches nothing matches it.",
        "Check lp_view in fmt/src/luapat.c: the matcher's NULL means \"no match\".");
    {
        const proven_u8str_view_t none = { 0 };
        bool found = false;
        proven_size_t st = 9, en = 9, nc = 9, count = 9;
        PROVEN_TEST_ASSERT(proven_luapat_find(none, sv("^%s*$"), 0, 0, &found, &st, &en, NULL, &nc) == PROVEN_OK && found && st == 0 && en == 0 && nc == 0,
            "an empty subject", "");
        found = false;
        PROVEN_TEST_ASSERT(proven_luapat_find(none, none, 0, 0, &found, NULL, NULL, NULL, NULL) == PROVEN_OK && found &&
                           proven_luapat_find(sv("ab"), none, 1, 0, &found, &st, &en, NULL, NULL) == PROVEN_OK && found && st == 1 && en == 1 &&
                           proven_luapat_validate(none) == PROVEN_OK,
            "an empty pattern", "");
        proven_luapat_iter_t it;
        proven_luapat_iter_init(&it, none, sv("a*"), 0);
        PROVEN_TEST_ASSERT(proven_luapat_iter_next(&it, &found, NULL, NULL, NULL, NULL) == PROVEN_OK && found &&
                           proven_luapat_iter_next(&it, &found, NULL, NULL, NULL, NULL) == PROVEN_OK && !found,
            "one empty match, then the end", "");
        proven_u8str_t out = { 0 };
        PROVEN_TEST_ASSERT(proven_luapat_gsub(heap, none, sv("(a*)"), sv("<%1>"), PROVEN_LUAPAT_REPLACE_ALL, 0, &out, &count) == PROVEN_OK && count == 1 &&
                           proven_u8str_as_view(&out).size == 2 && proven_luapat_gsub(heap, sv("aba"), sv("a"), none, PROVEN_LUAPAT_REPLACE_ALL, 0, &out, &count) == PROVEN_OK &&
                           count == 2 && proven_u8str_as_view(&out).size == 3 && memcmp(proven_u8str_as_view(&out).ptr, "<>b", 3) == 0,
            "a substitution in nothing, and by nothing", "");
        proven_u8str_destroy(heap, &out);
    }

    PROVEN_TEST_PASS("every Lua 5.4 pattern rule, limit, and substitution contract holds.");
    return 0;
}
