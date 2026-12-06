/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven/collation.h"
#include "proven/collation_ready.h"
#include "proven/locale_ready.h"
#include "proven_test.h"
#include "collation_conformance.h"
#include <stdio.h>
#include <string.h>

/* RFC-0067: collation. CLDR's conformance files (every line) and every tailoring against ICU are compared
 * outside the suite (ops/checks/locale); here a sample of the first, the languages that show each kind of
 * change, the options, keys against comparisons, and what is not text. */

static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
static proven_byte_t g_ka[65536], g_kb[65536];   /* ten thousand marks: four bytes each */

static int sign(int x) { return (x > 0) - (x < 0); }

/* proven_collate's answer, which the keys' order must give too. */
static int cmp(const proven_collator_t *c, proven_u8str_view_t a, proven_u8str_view_t b) {
    proven_size_t na = 0, nb = 0;
    const int r = proven_collate(c, a, b);
    if (proven_collate_key(c, a, (proven_mem_mut_t){ .ptr = g_ka, .size = sizeof g_ka }, &na) != PROVEN_OK ||
        proven_collate_key(c, b, (proven_mem_mut_t){ .ptr = g_kb, .size = sizeof g_kb }, &nb) != PROVEN_OK)
        return 99;
    const int k = sign(memcmp(g_ka, g_kb, na < nb ? na : nb));
    if (k != r || proven_collate(c, b, a) != -r) {
        printf("comparison %d, keys %d, reversed %d\n", r, k, proven_collate(c, b, a));
        return 98;
    }
    return r;
}

/* Each string sorts after the one before it. */
static bool ascending(const proven_collator_t *c, const char *const *s, proven_size_t n) {
    for (proven_size_t k = 1; k < n; ++k) {
        if (cmp(c, sv(s[k - 1]), sv(s[k])) != -1) {
            printf("not \"%s\" < \"%s\"\n", s[k - 1], s[k]);
            return false;
        }
    }
    return true;
}

static proven_collator_t make(const proven_locale_t *l, proven_collator_options_t o) {
    proven_collator_t c = { 0 };
    if (!o.tailorings) {
        o.tailorings = proven_collation_all;
        o.tailoring_count = proven_collation_all_count;
    }
    if (proven_collator_init(&c, l, &o) != PROVEN_OK) printf("init failed\n");
    return c;
}

static proven_locale_t tagged(const char *tag) { return (proven_locale_t){ .tag = sv(tag) }; }

static bool conformance(const coll_conformance_t *t, proven_size_t n, proven_collate_punctuation_t punct) {
    proven_collator_t c;
    const proven_collator_options_t o = { .punctuation = punct };
    if (proven_collator_init(&c, NULL, &o) != PROVEN_OK) return false;
    for (proven_size_t k = 1; k < n; ++k) {
        const proven_u8str_view_t a = { .ptr = (const proven_byte_t *)t[k - 1].s, .size = t[k - 1].n };
        const proven_u8str_view_t b = { .ptr = (const proven_byte_t *)t[k].s, .size = t[k].n };
        if (cmp(&c, a, b) != t[k].want) {
            printf("line %zu: want %d\n", (size_t)k, t[k].want);
            return false;
        }
    }
    return true;
}

int main(void) {
    PROVEN_TEST_SUITE("collation", "RFC-0067: text in a language's order - the root (CLDR's conformance data), tailorings, options, keys.", "Inspect locale/src/collation.c; the tables are scripts/generate_collation_data.py's.");
    const proven_collator_options_t none = { 0 };

    PROVEN_TEST_SECTION("the root", "A sample of CLDR's conformance files, in order by the weights they state, keys too.", "collation.c's walk: normalization, contractions, implicit weights.");
    PROVEN_TEST_ASSERT(conformance(coll_conformance_non_ignorable, sizeof coll_conformance_non_ignorable / sizeof coll_conformance_non_ignorable[0], PROVEN_COLLATE_PUNCTUATION_COMPARE), "NON_IGNORABLE", "");
    PROVEN_TEST_ASSERT(conformance(coll_conformance_shifted, sizeof coll_conformance_shifted / sizeof coll_conformance_shifted[0], PROVEN_COLLATE_PUNCTUATION_IGNORE), "SHIFTED", "");
    {
        proven_collator_t root;
        PROVEN_TEST_ASSERT(proven_collator_init(&root, NULL, NULL) == PROVEN_OK, "NULL locale and options: the root", "");
        static const char *const words[] = { "", "a", "A", "\xc3\xa1", "\xc3\x81", "ab", "b", "role", "Role", "r\xc3\xb4le", "roles", "zebra", "Zebra" };
        PROVEN_TEST_ASSERT(ascending(&root, words, sizeof words / sizeof words[0]), "letters, then accents, then case", "");
        PROVEN_TEST_ASSERT(cmp(&root, sv("\xc3\xa9"), sv("e\xcc\x81")) == 0 && cmp(&root, sv("\xe1\xbb\x87"), sv("e\xcc\xa3\xcc\x82")) == 0 &&
                           cmp(&root, sv("e\xcc\x82\xcc\xa3"), sv("e\xcc\xa3\xcc\x82")) == 0 && cmp(&root, sv("\xea\xb0\x81"), sv("\xe1\x84\x80\xe1\x85\xa1\xe1\x86\xa8")) == 0,
                           "canonically equivalent text is equal (NFD inside, Hangul syllables to jamo)", "");
        PROVEN_TEST_ASSERT(cmp(&root, sv("\xc3\xa5"), sv("z")) == -1 && cmp(&root, sv("\xc3\xb1"), sv("o")) == -1, "a-ring before z, n-tilde before o", "");
        PROVEN_TEST_ASSERT(proven_collate(NULL, sv("a"), sv("b")) == -1, "a NULL collator is the root's", "");
    }

    PROVEN_TEST_SECTION("tailorings", "A language's own letters where it puts them; the tag's chain; NOT_FOUND.", "coll/coll_<tag>.c; collation.c's proven_collator_init.");
    {
        const proven_collator_t sv_ = make(&proven_locale_sv, none);
        static const char *const s1[] = { "z", "\xc3\xa5", "\xc3\xa4", "\xc3\xb6" };
        PROVEN_TEST_ASSERT(ascending(&sv_, s1, 4), "Swedish: z < a-ring < a-umlaut < o-umlaut", "");
        const proven_collator_t es = make(&proven_locale_es, none);
        static const char *const s2[] = { "n", "nz", "\xc3\xb1", "o" };
        PROVEN_TEST_ASSERT(ascending(&es, s2, 4), "Spanish: n-tilde a letter after n", "");
        const proven_collator_t lt = make(&proven_locale_lt, none);
        static const char *const s3[] = { "i", "y", "j" };
        PROVEN_TEST_ASSERT(ascending(&lt, s3, 3), "Lithuanian: y with i", "");
        const proven_collator_t ko = make(&proven_locale_ko, none);
        static const char *const s4[] = { "\xea\xb0\x80", "\xe4\xbc\xbd", "\xea\xb0\x81", "a" };   /* ga, the hanja ga, gak, a */
        PROVEN_TEST_ASSERT(ascending(&ko, s4, 4), "Korean: hanja by their reading, Hangul before Latin", "");
        const proven_collator_t ja = make(&proven_locale_ja, none);
        PROVEN_TEST_ASSERT(cmp(&ja, sv("\xe3\x81\x82"), sv("\xe3\x82\xa2")) == 0, "Japanese: hiragana and katakana differ at a fourth level only", "");
        static const char *const s5[] = { "a", "\xe3\x81\x82", "\xe4\xba\x9c", "\xe5\x94\x96" };   /* a, hiragana a, two kanji in JIS order */
        PROVEN_TEST_ASSERT(ascending(&ja, s5, 4), "Japanese: Latin, kana, kanji by JIS", "");
        const proven_collator_t zh = make(&proven_locale_zh, none);
        static const char *const s6[] = { "\xe9\x98\xbf", "\xe5\x85\xab", "\xe4\xb8\x80" };   /* a, ba, yi */
        PROVEN_TEST_ASSERT(ascending(&zh, s6, 3), "Chinese: by pinyin", "");
        const proven_collator_t hant = make(&proven_locale_zh_Hant, none);
        static const char *const s7[] = { "\xe4\xb8\x80", "\xe4\xb9\x99", "\xe5\x85\xab", "\xe9\x98\xbf" };   /* by strokes: 1, 1, 2, 7 */
        PROVEN_TEST_ASSERT(ascending(&hant, s7, 4), "Chinese in Taiwan: by strokes", "");
        const proven_collator_t da = make(&proven_locale_da, none);
        static const char *const s8[] = { "A", "a", "z", "\xc3\xa6", "\xc3\xb8", "\xc3\xa5", "aa" };
        PROVEN_TEST_ASSERT(ascending(&da, s8, 7), "Danish: upper case first; ae, o-slash, a-ring after z", "");
        const proven_locale_t fr_ca = tagged("fr-CA"), fr = tagged("fr");
        const proven_collator_t frc = make(&fr_ca, none), frr = make(&fr, none);
        static const char *const s9[] = { "cote", "c\xc3\xb4te", "cot\xc3\xa9", "c\xc3\xb4t\xc3\xa9" };
        static const char *const s10[] = { "cote", "cot\xc3\xa9", "c\xc3\xb4te", "c\xc3\xb4t\xc3\xa9" };
        PROVEN_TEST_ASSERT(ascending(&frc, s9, 4) && ascending(&frr, s10, 4), "French in Canada: accents compared from the end", "");
        const proven_collator_t th = make(&proven_locale_th, none);
        PROVEN_TEST_ASSERT(cmp(&th, sv("a-b"), sv("ab")) == 0 && cmp(&th, sv("a b"), sv("ab")) == 0, "Thai passes over punctuation unless told", "");
        const proven_collator_t th2 = make(&proven_locale_th, (proven_collator_options_t){ .punctuation = PROVEN_COLLATE_PUNCTUATION_COMPARE });
        PROVEN_TEST_ASSERT(cmp(&th2, sv("a-b"), sv("ab")) == -1, "and is told", "");

        proven_collator_t c;
        PROVEN_TEST_ASSERT(proven_collator_init(&c, &proven_locale_sv, NULL) == PROVEN_ERR_NOT_FOUND, "Swedish without its tailoring: NOT_FOUND", "");
        const proven_collation_t *const only_sv[] = { &proven_collation_sv };
        const proven_collator_options_t with_sv = { .tailorings = only_sv, .tailoring_count = 1 };
        PROVEN_TEST_ASSERT(proven_collator_init(&c, &proven_locale_sv, &with_sv) == PROVEN_OK && proven_collator_init(&c, &proven_locale_en, &with_sv) == PROVEN_OK &&
                           proven_collator_init(&c, &proven_locale_de_AT, NULL) == PROVEN_OK && proven_collator_init(&c, &proven_locale_ko, &with_sv) == PROVEN_ERR_NOT_FOUND,
                           "with it; English and German need none; Korean needs its own", "");
        const proven_collation_t *const only_no[] = { &proven_collation_no };
        const proven_collator_options_t with_no = { .tailorings = only_no, .tailoring_count = 1 };
        PROVEN_TEST_ASSERT(proven_collator_init(&c, &proven_locale_nb, NULL) == PROVEN_ERR_NOT_FOUND && proven_collator_init(&c, &proven_locale_nb, &with_no) == PROVEN_OK,
                           "Norwegian Bokmal takes Norwegian's", "");
        /* The bytes both strings begin with are passed over only up to a character that stands alone. Found
         * 2026-12-04: a precomposed character whose decomposition begins a contraction's later letter (Bambara's
         * "kp" from k and p-acute) or a context (Japanese u and the voiced iteration mark). */
        const proven_locale_t blo = tagged("blo"), cs = tagged("cs");
        const proven_collator_t c_blo = make(&blo, none), c_cs = make(&cs, none);
        PROVEN_TEST_ASSERT(cmp(&c_blo, sv("k\xe1\xb9\x95\xc5\x8am"), sv("kSh")) < 2 && cmp(&c_blo, sv("K\xe1\xb9\x96z"), sv("Kz")) < 2 &&
                           cmp(&c_cs, sv("c\xc4\xa5"), sv("cx")) < 2 && cmp(&c_cs, sv("c\xc4\xa5"), sv("ci")) < 2 &&
                           cmp(&ja, sv("\xe3\x81\x86\xe3\x82\x9e"), sv("\xe3\x81\x86x")) < 2 && cmp(&ja, sv("\xe3\x81\x86\xe3\x82\x9e"), sv("\xe3\x81\x86\xe3\x81\x82")) < 2,
                           "passing over a shared start stops before what joins it, decomposed", "");
        const proven_locale_t sr = tagged("sr-Latn-RS"), ext = tagged("sv-SE-u-co-standard"), odd = tagged("x");
        PROVEN_TEST_ASSERT(proven_collator_init(&c, &sr, NULL) == PROVEN_ERR_NOT_FOUND && proven_collator_init(&c, &ext, &with_sv) == PROVEN_OK &&
                           proven_collator_init(&c, &odd, NULL) == PROVEN_OK, "a script and region, extensions, a tag CLDR does not know", "");
    }

    PROVEN_TEST_SECTION("options", "Intl.Collator's four: strength, punctuation, numeric, case first.", "collation.c: levels_of, weight, start_number.");
    {
        const proven_collator_t base = make(NULL, (proven_collator_options_t){ .strength = PROVEN_COLLATE_BASE });
        const proven_collator_t accent = make(NULL, (proven_collator_options_t){ .strength = PROVEN_COLLATE_ACCENT });
        const proven_collator_t kase = make(NULL, (proven_collator_options_t){ .strength = PROVEN_COLLATE_CASE });
        const proven_collator_t variant = make(NULL, none);
        PROVEN_TEST_ASSERT(cmp(&base, sv("a"), sv("A")) == 0 && cmp(&base, sv("a"), sv("\xc3\xa1")) == 0 && cmp(&base, sv("a"), sv("b")) == -1, "BASE: letters only", "");
        PROVEN_TEST_ASSERT(cmp(&accent, sv("a"), sv("A")) == 0 && cmp(&accent, sv("a"), sv("\xc3\xa1")) == -1, "ACCENT: and accents", "");
        PROVEN_TEST_ASSERT(cmp(&kase, sv("a"), sv("A")) == -1 && cmp(&kase, sv("a"), sv("\xc3\xa1")) == 0, "CASE: letters and case", "");
        PROVEN_TEST_ASSERT(cmp(&variant, sv("a"), sv("A")) == -1 && cmp(&variant, sv("A"), sv("\xc3\xa1")) == -1, "VARIANT: everything", "");
        const proven_collator_t ignore = make(NULL, (proven_collator_options_t){ .punctuation = PROVEN_COLLATE_PUNCTUATION_IGNORE });
        PROVEN_TEST_ASSERT(cmp(&ignore, sv("co-op"), sv("coop")) == 0 && cmp(&ignore, sv("co op"), sv("coop")) == 0 && cmp(&variant, sv("co-op"), sv("coop")) == -1, "punctuation passed over", "");
        /* Found by the fuzzer (2026-12-04): after the bytes both share, a U+0000 carried the variable "." before
         * it on to the mark after it in the whole string, and not in what was left to compare. */
        const proven_u8str_view_t dots = { .ptr = (const proven_byte_t *)"..", .size = 2 }, dot_mark = { .ptr = (const proven_byte_t *)".\0\xcc\x81", .size = 4 };
        PROVEN_TEST_ASSERT(cmp(&ignore, dots, dot_mark) == 0, "and what weighs nothing passes it on", "");
        const proven_collator_t num = make(NULL, (proven_collator_options_t){ .numeric = true });
        static const char *const n1[] = { "file1", "file9", "file10", "file100", "file100a" };
        PROVEN_TEST_ASSERT(ascending(&num, n1, 5) && cmp(&num, sv("x01"), sv("x1")) == 0 && cmp(&num, sv("0"), sv("00")) == 0 && cmp(&variant, sv("file9"), sv("file10")) == 1, "numbers by value", "");
        PROVEN_TEST_ASSERT(cmp(&num, sv("1\xd9\xa2"), sv("12")) == 0, "digits of any script, as one number", "");
        const proven_collator_t upper = make(NULL, (proven_collator_options_t){ .case_first = PROVEN_COLLATE_UPPER_FIRST });
        const proven_collator_t lower = make(&proven_locale_da, (proven_collator_options_t){ .case_first = PROVEN_COLLATE_LOWER_FIRST });
        PROVEN_TEST_ASSERT(cmp(&upper, sv("A"), sv("a")) == -1 && cmp(&upper, sv("a"), sv("b")) == -1 && cmp(&lower, sv("a"), sv("A")) == -1, "case first, over the language's", "");
        proven_collator_t c;
        PROVEN_TEST_ASSERT(proven_collator_init(&c, NULL, &(proven_collator_options_t){ .strength = (proven_collate_strength_t)4 }) == PROVEN_ERR_INVALID_ARG &&
                           proven_collator_init(&c, NULL, &(proven_collator_options_t){ .tailoring_count = 1 }) == PROVEN_ERR_INVALID_ARG &&
                           proven_collator_init(NULL, NULL, NULL) == PROVEN_ERR_INVALID_ARG, "options out of range", "");
    }

    PROVEN_TEST_SECTION("keys and text that is not", "Keys against comparisons; room; malformed UTF-8; long runs of marks.", "collation.c: proven_collate_key, fill.");
    {
        const proven_collator_t root = make(NULL, none);
        proven_size_t n = 0, need = 0;
        PROVEN_TEST_ASSERT(proven_collate_key(&root, sv("abc"), (proven_mem_mut_t){ .ptr = g_ka, .size = sizeof g_ka }, &need) == PROVEN_OK && g_ka[need - 1] == 0, "a key ends in 0", "");
        for (proven_size_t room = 0; room < need; ++room)
            PROVEN_TEST_ASSERT(proven_collate_key(&root, sv("abc"), (proven_mem_mut_t){ .ptr = g_ka, .size = room }, &n) == PROVEN_ERR_OUT_OF_BOUNDS && n == need, "too little room: the size needed", "");
        PROVEN_TEST_ASSERT(proven_collate_key(&root, sv("a"), (proven_mem_mut_t){ .ptr = NULL, .size = 0 }, &n) == PROVEN_ERR_OUT_OF_BOUNDS &&
                           proven_collate_key(&root, sv("a"), (proven_mem_mut_t){ .ptr = NULL, .size = 4 }, &n) == PROVEN_ERR_INVALID_ARG &&
                           proven_collate_key(&root, sv("a"), (proven_mem_mut_t){ .ptr = g_ka, .size = 4 }, NULL) == PROVEN_ERR_INVALID_ARG, "measuring, and refusals", "");
        PROVEN_TEST_ASSERT(cmp(&root, sv("\xff"), sv("\xef\xbf\xbd")) == 0 && cmp(&root, sv("a\xe2\x82"), sv("a\xef\xbf\xbd")) == 0 &&
                           cmp(&root, sv("\xf0\x80"), sv("\xef\xbf\xbd\xef\xbf\xbd")) == 0, "a malformed sequence is U+FFFD, one a maximal subpart", "");
        PROVEN_TEST_ASSERT(cmp(&root, (proven_u8str_view_t){ 0 }, sv("")) == 0 && cmp(&root, sv(""), sv("\x01")) == 0 && cmp(&root, sv(""), sv("a")) == -1, "empty, NULL, and what weighs nothing", "");
        static char marks[2 + 2 * 10000 + 1], marks2[sizeof marks];
        marks[0] = marks2[0] = 'a';
        marks[1] = marks2[1] = 'b';
        for (int k = 0; k < 10000; ++k) {
            /* acute (class 230) and dot below (220) by turns; in the second string each pair swapped */
            marks[2 + 2 * k] = marks2[2 + 2 * k] = '\xcc';
            marks[3 + 2 * k] = (char)(k % 2 ? 0xa3 : 0x81);
            marks2[3 + 2 * k] = (char)(k % 2 ? 0x81 : 0xa3);
        }
        marks[2 + 2 * 10000] = marks2[2 + 2 * 10000] = 0;
        PROVEN_TEST_ASSERT(cmp(&root, sv(marks), sv(marks2)) == 0 && cmp(&root, sv(marks), sv("ab")) == 1 && cmp(&root, sv("ac"), sv(marks)) == 1,
                           "ten thousand combining marks", "");
        static const char *const all[] = { "", " ", "-", "a", "A", "\xc3\xa1", "ab", "a b", "a-b", "B", "1", "10", "9", "\xea\xb0\x80", "\xe4\xb8\x80", "\xd8\xa7", "\xce\xb1" };
        bool ok = true;
        for (proven_size_t s = 0; s < 6 && ok; ++s) {
            static const proven_collator_options_t opts[6] = { { 0 }, { .strength = PROVEN_COLLATE_BASE }, { .strength = PROVEN_COLLATE_CASE },
                { .punctuation = PROVEN_COLLATE_PUNCTUATION_IGNORE }, { .numeric = true }, { .case_first = PROVEN_COLLATE_UPPER_FIRST } };
            const proven_locale_t *locs[3] = { NULL, &proven_locale_ko, &proven_locale_fr_CA };
            for (int l = 0; l < 3 && ok; ++l) {
                const proven_collator_t c = make(locs[l], opts[s]);
                for (proven_size_t i = 0; i < sizeof all / sizeof all[0] && ok; ++i)
                    for (proven_size_t j = 0; j < sizeof all / sizeof all[0] && ok; ++j) ok = cmp(&c, sv(all[i]), sv(all[j])) < 2;
            }
        }
        PROVEN_TEST_ASSERT(ok, "keys order as comparisons, under every option", "");
    }
    return 0;
}
