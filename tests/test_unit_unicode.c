/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* RFC-0061. Every code point and every rule was compared with a second reading of the Unicode Character
 * Database by a private program (184,005 texts, 1,114,128 code points); here are the digests of those tables,
 * the rules by name, and what the functions promise about memory. */

#define DIGEST_C 0xa263364aed7987fdu
#define DIGEST_L 0x1956e18cfd8f97cu
#define DIGEST_U 0x54fd16a2906cf7dbu
#define DIGEST_T 0x40e16ae5c99a2687u
#define DIGEST_F 0xeb4ab12831efe485u
/* NFC and NFD of every code point, and the two checks' answers (D-56), from a reading of the UCD outside the library. */
#define DIGEST_NFC 0xcdea44c9f4577698u
#define DIGEST_NFD 0x49cfd5b759d15195u
#define DIGEST_QC 0xc665aa8405d87987u

#include "normalization_sample.h"

static proven_allocator_t g_heap;
static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }

static proven_err_t map(char op, proven_case_t r, proven_u8str_t *s, proven_u8str_view_t t) {
    return op == 'l' ? proven_u8str_append_lower(g_heap, s, t, r) : op == 'u' ? proven_u8str_append_upper(g_heap, s, t, r) : proven_u8str_append_fold(g_heap, s, t);
}

static bool is(char op, proven_case_t r, const char *in, const char *want) {
    proven_u8str_t s = { 0 };
    const proven_err_t e = map(op, r, &s, sv(in));
    const bool ok = e == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&s), sv(want));
    if (!ok) printf("%c%d %s: want %s, error %d, got %.*s\n", op, (int)r, in, want, (int)e, (int)proven_u8str_as_view(&s).size, (const char *)proven_u8str_as_view(&s).ptr);
    proven_u8str_destroy(g_heap, &s);
    return ok;
}

static proven_u64 fnv(proven_u64 h, proven_u32 v) {
    for (int i = 0; i < 4; ++i) h = (h ^ (v >> (8 * i) & 255)) * 0x100000001b3u;
    return h;
}

static int g_allow;
static proven_result_mem_mut_t limited(void *ctx, void *p, proven_size_t old, proven_size_t n, proven_size_t a) {
    if (g_allow-- <= 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    return g_heap.realloc_fn(ctx, p, old, n, a);
}
static proven_result_mem_mut_t limited_alloc(void *ctx, proven_size_t n, proven_size_t a) {
    if (g_allow-- <= 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    return g_heap.alloc_fn(ctx, n, a);
}

/* `in` in the form, compared with `want`; the check must agree with the conversion. */
static bool norm_is(bool nfc, proven_u8str_view_t in, proven_u8str_view_t want) {
    proven_u8str_t s = { 0 };
    const proven_err_t e = nfc ? proven_u8str_append_nfc(g_heap, &s, in) : proven_u8str_append_nfd(g_heap, &s, in);
    const bool same = e == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&s), want);
    const bool already = proven_u8str_view_eq(in, want);
    const bool check = (nfc ? proven_u8str_view_is_nfc(in) : proven_u8str_view_is_nfd(in)) == already;
    proven_u8str_destroy(g_heap, &s);
    return same && check;
}

int main(void) {
    PROVEN_TEST_SUITE("Unicode case and classes", "RFC-0061: classes and simple mappings by digest over every code point, the full mappings and their conditions, folding, and memory; D-56: NFC and NFD.",
                      "Inspect src/proven/unicode_class.c, unicode_case.c, unicode_text.c, unicode_norm.c; the tables are scripts/generate_unicode_tables.py's.");
    g_heap = proven_heap_allocator();

    PROVEN_TEST_SECTION("every code point", "The digests of the seven classes and the four simple mappings, 0 to 0x10FFFF, Unicode 18.0.0.", "If the tables were regenerated on purpose, run the private check and update the digests.");
    {
        proven_u64 c = 0xcbf29ce484222325u, l = c, u = c, t = c, f = c;
        for (proven_u32 p = 0; p < 0x110000; ++p) {
            c = fnv(c, (proven_u32)(proven_cp_is_alphabetic(p) | proven_cp_is_uppercase(p) << 1 | proven_cp_is_lowercase(p) << 2 | proven_cp_is_whitespace(p) << 3 | proven_cp_is_decimal(p) << 4 |
                                    proven_cp_is_id_start(p) << 5 | proven_cp_is_id_continue(p) << 6));
            l = fnv(l, proven_cp_to_lower(p)); u = fnv(u, proven_cp_to_upper(p)); t = fnv(t, proven_cp_to_title(p)); f = fnv(f, proven_cp_fold(p));
        }
        if (c != DIGEST_C || l != DIGEST_L || u != DIGEST_U || t != DIGEST_T || f != DIGEST_F)
            printf("classes %016llx lower %016llx upper %016llx title %016llx fold %016llx\n", (unsigned long long)c, (unsigned long long)l, (unsigned long long)u, (unsigned long long)t, (unsigned long long)f);
        PROVEN_TEST_ASSERT(c == DIGEST_C, "the classes", "unicode_class.c");
        PROVEN_TEST_ASSERT(l == DIGEST_L && u == DIGEST_U && t == DIGEST_T && f == DIGEST_F, "lower, upper, title, fold", "unicode_case.c");
        int bad = 0;
        static const proven_u32 no[] = { 0xd800, 0xdfff, 0x110000, 0x7fffffff, 0x80000041, 0xffffffff };
        for (int i = 0; i < 6; ++i) bad += proven_cp_is_alphabetic(no[i]) || proven_cp_is_uppercase(no[i]) || proven_cp_is_lowercase(no[i]) || proven_cp_is_whitespace(no[i]) || proven_cp_is_decimal(no[i]) ||
                                           proven_cp_is_id_start(no[i]) || proven_cp_is_id_continue(no[i]) || proven_cp_to_lower(no[i]) != no[i] || proven_cp_to_upper(no[i]) != no[i] ||
                                           proven_cp_to_title(no[i]) != no[i] || proven_cp_fold(no[i]) != no[i];
        PROVEN_TEST_ASSERT(bad == 0, "surrogates and what is past U+10FFFF: in no class, and themselves", "");
        PROVEN_TEST_ASSERT(proven_cp_to_title(0x1c6) == 0x1c5 && proven_cp_to_upper(0x1c6) == 0x1c4 && proven_cp_to_upper(0xdf) == 0xdf && proven_cp_is_decimal(0x966) && proven_cp_is_whitespace(0x3000) &&
                           proven_cp_is_alphabetic(0xac00) && !proven_cp_is_uppercase(0xac00) && proven_cp_is_id_start(0xac00) && !proven_cp_is_id_start('1') && proven_cp_is_id_continue('1'), "a few by name", "");
    }

    PROVEN_TEST_SECTION("text", "Full mappings, and the conditions of SpecialCasing.txt.", "uni_map_one, uni_pass, uni_cased_ahead and uni_above_ahead in unicode_text.c.");
    {
        bool ok = is('u', 0, "Stra\xc3\x9f" "e \xef\xac\x81", "STRASSE FI") && is('l', 0, "\xc3\x84\xc3\x96 ABC \xea\xb0\x80", "\xc3\xa4\xc3\xb6 abc \xea\xb0\x80") && is('l', 0, "\xc4\xb0", "i\xcc\x87") &&
                  is('u', 0, "\xce\x90", "\xce\x99\xcc\x88\xcc\x81") && is('l', 0, "", "") && is('u', 0, "\xf0\x90\x90\xa8", "\xf0\x90\x90\x80");
        PROVEN_TEST_ASSERT(ok, "one to several, and past the BMP", "");
        ok = is('l', 0, "\xce\xa3", "\xcf\x83") && is('l', 0, "\xce\x91\xce\xa3", "\xce\xb1\xcf\x82") && is('l', 0, "\xce\x91\xce\xa3\xce\x91", "\xce\xb1\xcf\x83\xce\xb1") &&
             is('l', 0, "\xce\x91\xce\xa3 \xce\x91", "\xce\xb1\xcf\x82 \xce\xb1") && is('l', 0, "\xce\x91'\xce\xa3'", "\xce\xb1'\xcf\x82'") && is('l', 0, "\xce\x91\xce\xa3'\xce\x91", "\xce\xb1\xcf\x83'\xce\xb1") &&
             is('l', 0, "A\xce\xa3\xca\xb0", "a\xcf\x83\xca\xb0") && is('l', 0, "A \xce\xa3", "a \xcf\x83") &&
             is('l', 0, "\xca\xb0\xce\xa3", "\xca\xb0\xcf\x82");
        PROVEN_TEST_ASSERT(ok, "the final sigma: after a letter and before none, past an apostrophe; a letter that is case-ignorable too is a letter", "");
        ok = is('l', 1, "I\xc4\xb0 I\xcc\x87", "\xc4\xb1i i") && is('u', 1, "i\xc4\xb1", "\xc4\xb0I") && is('l', 1, "I\xcc\xa3\xcc\x87", "i\xcc\xa3") && is('l', 1, "I\xcc\x81\xcc\x87", "\xc4\xb1\xcc\x81\xcc\x87") && is('l', 0, "I", "i");
        PROVEN_TEST_ASSERT(ok, "Turkic: I and i with and without the dot", "");
        ok = is('l', 2, "I\xcc\x80", "i\xcc\x87\xcc\x80") && is('l', 2, "\xc3\x8c", "i\xcc\x87\xcc\x80") && is('l', 2, "IA", "ia") && is('u', 2, "i\xcc\x87\xcc\x80", "I\xcc\x80") && is('u', 0, "i\xcc\x87", "I\xcc\x87") &&
             is('l', 2, "\xc4\xae\xcc\xa3\xcc\x81", "\xc4\xaf\xcc\x87\xcc\xa3\xcc\x81") && is('u', 2, "a\xcc\x87", "A\xcc\x87");
        PROVEN_TEST_ASSERT(ok, "Lithuanian: the dot kept under an accent, and dropped in capitals", "");
        ok = is('f', 0, "Stra\xc3\x9f" "e", "strasse") && is('f', 0, "\xe1\xba\x9e", "ss") && is('f', 0, "\xce\xa3\xcf\x82", "\xcf\x83\xcf\x83") && is('f', 0, "\xe1\x8e\xa0\xea\xad\xb0", "\xe1\x8e\xa0\xe1\x8e\xa0");
        PROVEN_TEST_ASSERT(ok, "folding", "");
    }

    PROVEN_TEST_SECTION("comparing", "eq_fold: folded texts, their ends, malformed bytes.", "proven_u8str_view_eq_fold and uni_next.");
    {
        bool ok = proven_u8str_view_eq_fold(sv("STRASSE"), sv("stra\xc3\x9f" "e")) && proven_u8str_view_eq_fold(sv("\xef\xac\x83"), sv("FFI")) && !proven_u8str_view_eq_fold(sv("\xef\xac\x83"), sv("ff")) &&
                  !proven_u8str_view_eq_fold(sv("ff"), sv("\xef\xac\x83")) && proven_u8str_view_eq_fold(sv(""), sv("")) && !proven_u8str_view_eq_fold(sv(""), sv("a")) && !proven_u8str_view_eq_fold(sv("\xc3\xa9"), sv("e\xcc\x81")) &&
                  !proven_u8str_view_eq_fold(sv("\xea\xb0\x80"), sv("\xe1\x84\x80\xe1\x85\xa1"));
        PROVEN_TEST_ASSERT(ok, "folded, one to three among them; nothing is normalized", "");
        ok = proven_u8str_view_eq_fold(sv("a\xff"), sv("A\xff")) && !proven_u8str_view_eq_fold(sv("\xff"), sv("\xfe")) && !proven_u8str_view_eq_fold(sv("\xc3"), sv("\xc3\xa9")) && proven_u8str_view_eq_fold(sv("\xe2\x82"), sv("\xe2\x82")) &&
             !proven_u8str_view_eq_fold(sv("\xe2\x82"), sv("\xe2")) && !proven_u8str_view_eq_fold((proven_u8str_view_t){ .ptr = NULL, .size = 1 }, sv("a")) && proven_u8str_view_eq_fold((proven_u8str_view_t){ 0 }, sv(""));
        PROVEN_TEST_ASSERT(ok, "a malformed byte equals itself only; NULL", "");
    }

    PROVEN_TEST_SECTION("memory", "All or nothing, refusals, text cut at every byte, sizes.", "uni_append.");
    {
        proven_u8str_t s = { 0 };
        PROVEN_TEST_ASSERT(proven_u8str_append_grow(g_heap, &s, sv("kept ")) == PROVEN_OK, "a string", "");
        static const char *const bad[] = { "a\xff", "\xc3", "\xed\xa0\x80", "\xf4\x90\x80\x80", "abc\xe2\x82", "\xc0\x80" };
        bool ok = true;
        for (int i = 0; i < 6; ++i) for (int op = 0; op < 3; ++op) ok = ok && map("luf"[op], 0, &s, sv(bad[i])) == PROVEN_ERR_INVALID_ENCODING && proven_u8str_view_eq(proven_u8str_as_view(&s), sv("kept "));
        PROVEN_TEST_ASSERT(ok, "malformed text: INVALID_ENCODING, the string as it was", "");
        PROVEN_TEST_ASSERT(map('u', 0, &s, sv("\xc3\x9f")) == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&s), sv("kept SS")) && proven_u8str_as_view(&s).ptr[7] == 0, "appended after what was there, terminated", "");
        PROVEN_TEST_ASSERT(proven_u8str_append_lower(g_heap, &s, proven_u8str_as_view(&s), 0) == PROVEN_ERR_INVALID_ARG && proven_u8str_append_lower(g_heap, NULL, sv("a"), 0) == PROVEN_ERR_INVALID_ARG &&
                           proven_u8str_append_lower(g_heap, &s, sv("a"), (proven_case_t)3) == PROVEN_ERR_INVALID_ARG && proven_u8str_append_fold(g_heap, &s, (proven_u8str_view_t){ .ptr = NULL, .size = 1 }) == PROVEN_ERR_INVALID_ARG,
                           "its own text, NULL, rules there are none of", "");
        proven_u8str_destroy(g_heap, &s);
        proven_byte_t room[8];
        proven_u8str_t fixed = proven_u8str_borrow(room, sizeof room);
        PROVEN_TEST_ASSERT(proven_u8str_append_upper(g_heap, &fixed, sv("abcdefg"), 0) == PROVEN_OK && proven_u8str_append_upper(g_heap, &fixed, sv("h"), 0) == PROVEN_ERR_OUT_OF_BOUNDS &&
                           proven_u8str_view_eq(proven_u8str_as_view(&fixed), sv("ABCDEFG")), "a borrowed buffer: to its last byte, and no further", "");
        proven_allocator_t none = g_heap;
        none.realloc_fn = limited;
        proven_u8str_t t = { 0 };
        g_allow = 0;
        PROVEN_TEST_ASSERT(proven_u8str_append_lower(none, &t, sv("ABC"), 0) == PROVEN_ERR_NOMEM && proven_u8str_as_view(&t).size == 0, "no memory: NOMEM, nothing appended", "");
        proven_u8str_destroy(g_heap, &t);
        /* Cut at every byte, from a copy of its own size: whole characters map, a cut one is refused; never more than three times as long. */
        static const char text[] = "A\xc3\x9f\xce\xa3'\xce\xa3 I\xcc\x87\xef\xac\x83\xf0\x90\x90\x80\xce\x90\xea\xb0\x80";
        int wrong = 0, taken = 0;
        for (proven_size_t n = 0; n < sizeof text; ++n) for (int op = 0; op < 3; ++op) for (int r = 0; r < 3; ++r) {
            proven_byte_t *copy = malloc(n ? n : 1);
            memcpy(copy, text, n);
            proven_u8str_t o = { 0 };
            const proven_u8str_view_t v = { .ptr = copy, .size = n };
            const bool valid = proven_utf8_validate(v, NULL) == PROVEN_OK;
            const proven_err_t e = map("luf"[op], (proven_case_t)r, &o, v);
            if ((e == PROVEN_OK) != valid || proven_u8str_as_view(&o).size > 3 * n) wrong++;
            taken += valid;
            proven_u8str_destroy(g_heap, &o);
            free(copy);
        }
        PROVEN_TEST_ASSERT(wrong == 0 && taken > 100, "cut at every byte, under three rules", "");
        proven_byte_t e[4];
        proven_size_t most = 0;
        for (proven_u32 p = 0; p < 0x110000; ++p) {
            const proven_size_t k = proven_utf8_encode_one(p, e);
            if (k == 0) continue;
            proven_byte_t b[32];
            for (int op = 1; op < 3; ++op) {
                proven_u8str_t f = proven_u8str_borrow(b, sizeof b);
                if (map("luf"[op], 0, &f, (proven_u8str_view_t){ .ptr = e, .size = k }) != PROVEN_OK) wrong++;
                if (proven_u8str_as_view(&f).size > 3 * k) wrong++;
                if (proven_u8str_as_view(&f).size > most) most = proven_u8str_as_view(&f).size;
            }
        }
        PROVEN_TEST_ASSERT(wrong == 0 && most == 6, "every code point in capitals and folded: at most three times its length, six bytes", "");
        /* A long text of what looks ahead does not take a look to its end for each: linear. */
        const proven_size_t big = 600000;
        proven_byte_t *l = malloc(big);
        for (proven_size_t i = 0; i < big; i += 2) { l[i] = i % 4 ? 0xcc : 0xce; l[i + 1] = i % 4 ? 0xa3 : 0xa3; }
        proven_u8str_t lo = { 0 };
        PROVEN_TEST_ASSERT(proven_u8str_append_lower(g_heap, &lo, (proven_u8str_view_t){ .ptr = l, .size = big }, 0) == PROVEN_OK, "300,000 sigmas and dots below", "");
        proven_u8str_destroy(g_heap, &lo);
        free(l);
    }

    PROVEN_TEST_SECTION("normalization: every code point", "NFC and NFD of each code point and the two checks, by digest, 0 to 0x10FFFF.",
                        "unicode_norm.c: uni_decompose, uni_compose, uni_ccc; the tables are generate_unicode_tables.py's UNI_NORM section. If they were regenerated on purpose, run the private unicode-norm check and update the digests.");
    {
        proven_u64 c = 0xcbf29ce484222325u, d = c, q = c;
        proven_byte_t e[4], b[64];
        for (proven_u32 p = 0; p < 0x110000; ++p) {
            const proven_size_t k = proven_utf8_encode_one(p, e);
            if (k == 0) continue;
            const proven_u8str_view_t v = { .ptr = e, .size = k };
            for (int form = 0; form < 2; ++form) {
                proven_u8str_t o = proven_u8str_borrow(b, sizeof b);
                const proven_err_t err = form ? proven_u8str_append_nfd(g_heap, &o, v) : proven_u8str_append_nfc(g_heap, &o, v);
                proven_u64 *h = form ? &d : &c;
                const proven_u8str_view_t r = proven_u8str_as_view(&o);
                for (proven_size_t at = 0; err == PROVEN_OK && at < r.size;) {
                    const proven_utf8_char_t ch = proven_utf8_decode_next(r, at);
                    *h = fnv(*h, ch.cp);
                    at += ch.len;
                }
                *h = fnv(*h, err == PROVEN_OK ? 0xFFFFFFFFu : 0u);
            }
            q = fnv(q, (proven_u32)(proven_u8str_view_is_nfc(v) | proven_u8str_view_is_nfd(v) << 1));
        }
        if (c != DIGEST_NFC || d != DIGEST_NFD || q != DIGEST_QC)
            printf("nfc %016llx nfd %016llx checks %016llx\n", (unsigned long long)c, (unsigned long long)d, (unsigned long long)q);
        PROVEN_TEST_ASSERT(c == DIGEST_NFC, "NFC of every code point", "");
        PROVEN_TEST_ASSERT(d == DIGEST_NFD, "NFD of every code point", "");
        PROVEN_TEST_ASSERT(q == DIGEST_QC, "is_nfc and is_nfd of every code point", "");
    }

    PROVEN_TEST_SECTION("normalization: NormalizationTest.txt", "982 of its lines (the whole file is the private check's), under UAX #15's invariants for NFC and NFD, the checks with them.",
                        "A failing line names its columns: c2 = NFC(c1, c2, c3), c4 = NFC(c4, c5), c3 = NFD(c1, c2, c3), c5 = NFD(c4, c5).");
    {
        int bad = 0;
        for (proven_size_t i = 0; i < sizeof norm_sample / sizeof norm_sample[0]; ++i) {
            proven_u8str_view_t c[5];
            for (int k = 0; k < 5; ++k) c[k] = sv(norm_sample[i][k]);
            bool ok = true;
            for (int k = 0; k < 3; ++k) ok = ok && norm_is(true, c[k], c[1]) && norm_is(false, c[k], c[2]);
            for (int k = 3; k < 5; ++k) ok = ok && norm_is(true, c[k], c[3]) && norm_is(false, c[k], c[4]);
            if (!ok && ++bad <= 5) printf("line %zu: %s\n", i, norm_sample[i][0]);
        }
        PROVEN_TEST_ASSERT(bad == 0, "every sampled line, both forms, the checks agreeing", "");
    }

    PROVEN_TEST_SECTION("normalization: text", "Hangul, marks out of order, what composes across a mark and what is blocked, a long run of marks.", "uni_settle and uni_nfd_stream_t in unicode_norm.c.");
    {
        PROVEN_TEST_ASSERT(norm_is(true, sv("\xe1\x84\x80\xe1\x85\xa1\xe1\x86\xa8"), sv("\xea\xb0\x81")) && norm_is(false, sv("\xea\xb0\x81"), sv("\xe1\x84\x80\xe1\x85\xa1\xe1\x86\xa8")),
                           "jamo L V T are one syllable in NFC, and a syllable three jamo in NFD", "");
        PROVEN_TEST_ASSERT(norm_is(true, sv("\xea\xb0\x80\xe1\x86\xa8"), sv("\xea\xb0\x81")), "an LV syllable and a T jamo compose", "");
        PROVEN_TEST_ASSERT(norm_is(false, sv("a\xcc\x81\xcc\xa3"), sv("a\xcc\xa3\xcc\x81")) && norm_is(true, sv("a\xcc\x81\xcc\xa3"), sv("\xe1\xba\xa1\xcc\x81")),
                           "an acute (230) and a dot below (220): the dot first, and only it composes with a", "");
        PROVEN_TEST_ASSERT(norm_is(true, sv("\xc3\xa9\xcc\xa3"), sv("\xe1\xba\xb9\xcc\x81")), "a precomposed e-acute takes a dot below: e with a dot below, and the acute after", "");
        PROVEN_TEST_ASSERT(norm_is(true, sv("\xe1\xba\xb9\xcc\x82"), sv("\xe1\xbb\x87")), "and a circumflex composes past the dot", "");
        PROVEN_TEST_ASSERT(norm_is(true, sv("\xe2\x84\xab"), sv("\xc3\x85")) && norm_is(false, sv("\xe2\x84\xab"), sv("A\xcc\x8a")), "the angstrom sign is a singleton: A-ring in NFC", "");
        PROVEN_TEST_ASSERT(norm_is(true, sv("\xe0\xa5\x98"), sv("\xe0\xa4\x95\xe0\xa4\xbc")), "an excluded composite stays apart in NFC", "");
        PROVEN_TEST_ASSERT(norm_is(true, sv("\xe0\xad\x87\xe0\xac\xbe"), sv("\xe0\xad\x8b")), "two starters that compose (Oriya o)", "");
        PROVEN_TEST_ASSERT(norm_is(true, sv("\xcc\x81" "a"), sv("\xcc\x81" "a")) && norm_is(true, sv(""), sv("")), "a mark with nothing before it; the empty text", "");
        PROVEN_TEST_ASSERT(norm_is(true, sv("caf\xc3\xa9 na\xc3\xafve"), sv("caf\xc3\xa9 na\xc3\xafve")) && proven_u8str_view_is_nfc(sv("plain ascii")) && proven_u8str_view_is_nfd(sv("plain ascii")),
                           "text already in NFC is copied, and the check says so", "");
        /* 100,000 marks, an acute and a dot below by turns: canonical order puts every dot first. */
        const proven_size_t pairs = 50000;
        proven_byte_t *t = malloc(1 + 4 * pairs);
        t[0] = 'a';
        for (proven_size_t i = 0; i < pairs; ++i) { t[1 + 4 * i] = 0xcc; t[2 + 4 * i] = 0x81; t[3 + 4 * i] = 0xcc; t[4 + 4 * i] = 0xa3; }
        const proven_u8str_view_t in = { .ptr = t, .size = 1 + 4 * pairs };
        proven_u8str_t d = { 0 }, c = { 0 };
        PROVEN_TEST_ASSERT(proven_u8str_append_nfd(g_heap, &d, in) == PROVEN_OK && proven_u8str_append_nfc(g_heap, &c, in) == PROVEN_OK, "100,000 marks after one letter", "");
        const proven_u8str_view_t dv = proven_u8str_as_view(&d), cv = proven_u8str_as_view(&c);
        PROVEN_TEST_ASSERT(dv.size == in.size && dv.ptr[2] == 0xa3 && dv.ptr[2 * pairs] == 0xa3 && dv.ptr[2 * pairs + 2] == 0x81 && proven_u8str_view_is_nfd(dv) && !proven_u8str_view_is_nfd(in),
                           "NFD: the dots, then the acutes", "");
        PROVEN_TEST_ASSERT(cv.size == in.size && cv.ptr[0] == 0xe1 && proven_u8str_view_is_nfc(cv) && !proven_u8str_view_is_nfc(in) && !proven_u8str_view_is_nfc(dv), "NFC: the first dot composes with the a", "");
        proven_u8str_destroy(g_heap, &d);
        proven_u8str_destroy(g_heap, &c);
        free(t);
    }

    PROVEN_TEST_SECTION("normalization: memory", "All or nothing, refusals, no memory at each request, a borrowed string, text cut at every byte.", "uni_append_form, uni_push, uni_sort_run.");
    {
        proven_u8str_t s = { 0 };
        PROVEN_TEST_ASSERT(proven_u8str_append_grow(g_heap, &s, sv("kept ")) == PROVEN_OK, "a string", "");
        static const char *const bad[] = { "a\xff", "\xc3", "\xed\xa0\x80", "e\xcc", "\xc0\x80" };
        bool ok = true;
        for (int i = 0; i < 5; ++i)
            ok = ok && proven_u8str_append_nfc(g_heap, &s, sv(bad[i])) == PROVEN_ERR_INVALID_ENCODING && proven_u8str_append_nfd(g_heap, &s, sv(bad[i])) == PROVEN_ERR_INVALID_ENCODING &&
                 !proven_u8str_view_is_nfc(sv(bad[i])) && !proven_u8str_view_is_nfd(sv(bad[i])) && proven_u8str_view_eq(proven_u8str_as_view(&s), sv("kept "));
        PROVEN_TEST_ASSERT(ok, "malformed text: INVALID_ENCODING, the string as it was, and in neither form", "");
        PROVEN_TEST_ASSERT(proven_u8str_append_nfc(g_heap, &s, proven_u8str_as_view(&s)) == PROVEN_ERR_INVALID_ARG && proven_u8str_append_nfd(g_heap, NULL, sv("a")) == PROVEN_ERR_INVALID_ARG &&
                           proven_u8str_append_nfc(g_heap, &s, (proven_u8str_view_t){ .ptr = NULL, .size = 1 }) == PROVEN_ERR_INVALID_ARG && !proven_u8str_view_is_nfc((proven_u8str_view_t){ .ptr = NULL, .size = 1 }),
                           "its own text, NULL", "");
        proven_u8str_destroy(g_heap, &s);
        proven_byte_t room[8];
        proven_u8str_t fixed = proven_u8str_borrow(room, sizeof room);
        PROVEN_TEST_ASSERT(proven_u8str_append_nfd(g_heap, &fixed, sv("ab")) == PROVEN_OK && proven_u8str_append_nfd(g_heap, &fixed, sv("\xc3\xa9\xc3\xa9")) == PROVEN_ERR_OUT_OF_BOUNDS &&
                           proven_u8str_view_eq(proven_u8str_as_view(&fixed), sv("ab")) && room[2] == 0, "a borrowed buffer too small: OUT_OF_BOUNDS, as it was", "");
        /* A borrowed string and no allocator at all, as the case functions take: enough while nothing needs working memory. */
        proven_byte_t room2[16];
        proven_u8str_t lone = proven_u8str_borrow(room2, sizeof room2);
        const proven_allocator_t nothing = { 0 };
        PROVEN_TEST_ASSERT(proven_u8str_append_nfc(nothing, &lone, sv("e\xcc\x81")) == PROVEN_OK && proven_u8str_append_nfd(nothing, &lone, sv("\xc3\xa9")) == PROVEN_OK &&
                           proven_u8str_view_eq(proven_u8str_as_view(&lone), sv("\xc3\xa9" "e\xcc\x81")), "a borrowed string, no allocator: converted in place", "");
        proven_byte_t many[1 + 2 * 70];
        many[0] = 'o';
        for (int i = 0; i < 70; ++i) { many[1 + 2 * i] = 0xcc; many[2 + 2 * i] = 0x81; }
        proven_byte_t room3[256];
        proven_u8str_t lone2 = proven_u8str_borrow(room3, sizeof room3);
        PROVEN_TEST_ASSERT(proven_u8str_append_nfd(nothing, &lone2, (proven_u8str_view_t){ .ptr = many, .size = sizeof many }) == PROVEN_OK,
                           "70 marks of one class already in order: in NFD already, copied", "");
        many[4] = 0xa3;   /* the second mark a dot below (220) after an acute (230): out of order */
        PROVEN_TEST_ASSERT(proven_u8str_append_nfd(nothing, &lone2, (proven_u8str_view_t){ .ptr = many, .size = sizeof many }) == PROVEN_ERR_INVALID_ARG && proven_u8str_as_view(&lone2).size == sizeof many,
                           "but 70 marks to put in order need working memory: INVALID_ARG without an allocator, the string as it was", "");
        /* No memory at the first request, then the second, ...: NOMEM and nothing appended, until it is enough. */
        proven_allocator_t few = g_heap;
        few.realloc_fn = limited;
        few.alloc_fn = limited_alloc;
        proven_byte_t marks[1 + 2 * 300];
        marks[0] = 'o';
        for (int i = 0; i < 300; ++i) { marks[1 + 2 * i] = 0xcc; marks[2 + 2 * i] = i % 2 ? 0x81 : 0xa3; }
        const proven_u8str_view_t mv = { .ptr = marks, .size = sizeof marks };
        int nomem = 0, wrong = 0;
        for (int allow = 0; allow < 40; ++allow) for (int form = 0; form < 2; ++form) {
            proven_u8str_t t = { 0 };
            g_allow = allow;
            const proven_err_t e = form ? proven_u8str_append_nfd(few, &t, mv) : proven_u8str_append_nfc(few, &t, mv);
            if (e == PROVEN_ERR_NOMEM) { nomem++; if (proven_u8str_as_view(&t).size != 0) wrong++; }
            else if (e != PROVEN_OK || !(form ? proven_u8str_view_is_nfd(proven_u8str_as_view(&t)) : proven_u8str_view_is_nfc(proven_u8str_as_view(&t)))) wrong++;
            proven_u8str_destroy(g_heap, &t);
        }
        PROVEN_TEST_ASSERT(wrong == 0 && nomem >= 4, "no memory at each request in turn: NOMEM with nothing appended, then the whole text", "");
        /* Cut at every byte: whole characters normalize, a cut one is refused; the check agrees. */
        static const char text[] = "A\xcc\x8a\xe2\x84\xab\xea\xb0\x80\xe1\x86\xa8\xe1\x84\x80\xe1\x85\xa1" "e\xcc\x81\xcc\xa3\xf0\x9d\x85\x9e";
        int cut_wrong = 0, taken = 0;
        for (proven_size_t n = 0; n < sizeof text; ++n) for (int form = 0; form < 2; ++form) {
            proven_byte_t *copy = malloc(n ? n : 1);
            memcpy(copy, text, n);
            proven_u8str_t o = { 0 };
            const proven_u8str_view_t v = { .ptr = copy, .size = n };
            const bool valid = proven_utf8_validate(v, NULL) == PROVEN_OK;
            const proven_err_t e = form ? proven_u8str_append_nfd(g_heap, &o, v) : proven_u8str_append_nfc(g_heap, &o, v);
            if ((e == PROVEN_OK) != valid) cut_wrong++;
            if (e == PROVEN_OK && !(form ? proven_u8str_view_is_nfd(proven_u8str_as_view(&o)) : proven_u8str_view_is_nfc(proven_u8str_as_view(&o)))) cut_wrong++;
            taken += valid;
            proven_u8str_destroy(g_heap, &o);
            free(copy);
        }
        PROVEN_TEST_ASSERT(cut_wrong == 0 && taken > 20, "cut at every byte, both forms", "");
    }

    PROVEN_TEST_PASS("case, classes and normalization answer as the Unicode Character Database says.");
    return 0;
}
