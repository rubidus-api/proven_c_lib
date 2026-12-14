/* SPDX-License-Identifier: MIT */
/* The size switches against the default build: this file compiles its own copy of the decimal
 * engine with PROVEN_FLOAT_DECIMAL_SMALL=1 and of the hashes with PROVEN_CRC32_SMALL=1, under other
 * names, and compares them with the library's. */
#include "proven.h"
#include "proven/float_config.h"
#include "proven_test.h"
#include "../float/src/float_decimal.h"
#include "../src/proven/proven_internal_crc.h"
#include "test_unit_small_tables_copy.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static proven_u64 rng_state = 0x9e3779b97f4a7c15ull;
static proven_u64 rng(void) {
    proven_u64 z = (rng_state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

static bool same_shortest(proven_u64 bits) {
    double v;
    char a[40], b[40];
    proven_i64 ea = 0, eb = 0;
    memcpy(&v, &bits, sizeof v);
    const int na = proven_float_shortest_digits(v, a, sizeof a, &ea);
    const int nb = small_float_shortest_digits(v, b, sizeof b, &eb);
    if (na > 0 && na == nb && ea == eb && memcmp(a, b, (size_t)na) == 0) return true;
    fprintf(stderr, "shortest differs at %016llx: %.*s e%lld, small %.*s e%lld\n", (unsigned long long)bits,
            na, na > 0 ? a : "-", (long long)ea, nb, nb > 0 ? b : "-", (long long)eb);
    return false;
}

static bool same_shortest_f32(proven_u32 bits) {
    float v;
    char a[40], b[40];
    proven_i64 ea = 0, eb = 0;
    memcpy(&v, &bits, sizeof v);
    const int na = proven_float_shortest_digits_f32(v, a, sizeof a, &ea);
    const int nb = small_float_shortest_digits_f32(v, b, sizeof b, &eb);
    if (na > 0 && na == nb && ea == eb && memcmp(a, b, (size_t)na) == 0) return true;
    fprintf(stderr, "binary32 shortest differs at %08lx\n", (unsigned long)bits);
    return false;
}

static bool same_parse(const char *s) {
    double a = 0.0, b = 0.0;
    proven_u64 ba, bb;
    const proven_size_t n = strlen(s);
    const proven_err_t ra = proven_float_convert_decimal((const proven_u8 *)s, n, &a);
    const proven_err_t rb = small_float_convert_decimal((const proven_u8 *)s, n, &b);
    memcpy(&ba, &a, sizeof ba);
    memcpy(&bb, &b, sizeof bb);
    if (ra == rb && ba == bb) return true;
    fprintf(stderr, "parse differs: %s: %016llx (%d), small %016llx (%d)\n", s, (unsigned long long)ba, (int)ra,
            (unsigned long long)bb, (int)rb);
    return false;
}

static void random_decimal(char *s, size_t cap, int max_digits) {
    const int digits = 1 + (int)(rng() % (proven_u64)max_digits);
    const int point = (int)(rng() % (proven_u64)(digits + 1));
    const int exp = (int)(rng() % 700u) - 360;
    size_t n = 0;
    if (rng() & 1u) s[n++] = '-';
    for (int i = 0; i < digits; ++i) {
        if (i == point && i > 0) s[n++] = '.';
        s[n++] = (char)('0' + (int)(rng() % 10u));
    }
    (void)snprintf(s + n, cap - n, "e%d", exp);
}

int main(void) {
    PROVEN_TEST_SECTION("shortest, binary64", "Powers of two, the edges, subnormals and random bits print the same.",
                        "Compare float/src/decimal_input.c and hash.c with the size switches on and off.");
    {
        bool ok = true;
        for (unsigned e = 0; e < 2047u && ok; ++e) {
            const proven_u64 base = (proven_u64)e << 52;
            ok = same_shortest(base) && same_shortest(base + 1u) && (base == 0u || same_shortest(base - 1u));
        }
        /* The shortest decimal is exactly the rounding boundary, taken because the value is even:
         * eight below the value, eight above (1e23 is one). */
        /* Expected values, since the default build takes the exact path for these too. */
        static const struct { proven_u64 bits; const char *digits; int exp; } on_boundary[] = {
            { 0x448017f7df96be18ull, "95", 21 },
            { 0x4480c570cb5c6a7aull, "99", 21 },
            { 0x448172e9b72216dcull, "103", 22 },
            { 0x44822062a2e7c33eull, "107", 22 },
            { 0x4482cddb8ead6fa0ull, "111", 22 },
            { 0x44837b547a731c02ull, "115", 22 },
            { 0x448428cd6638c864ull, "119", 22 },
            { 0x4484d64651fe74c6ull, "123", 22 },
            { 0x44806eb455799448ull, "97", 21 },
            { 0x44811c2d413f40aaull, "101", 22 },
            { 0x4481c9a62d04ed0cull, "105", 22 },
            { 0x4482771f18ca996eull, "109", 22 },
            { 0x44832498049045d0ull, "113", 22 },
            { 0x4483d210f055f232ull, "117", 22 },
            { 0x44847f89dc1b9e94ull, "121", 22 },
            { 0x44852d02c7e14af6ull, "125", 22 },
        };
        for (size_t i = 0; i < sizeof on_boundary / sizeof on_boundary[0] && ok; ++i) {
            char d[40];
            proven_i64 e10 = 0;
            double v;
            memcpy(&v, &on_boundary[i].bits, sizeof v);
            const int n = small_float_shortest_digits(v, d, sizeof d, &e10);
            ok = same_shortest(on_boundary[i].bits) && n > 0 && (size_t)n == strlen(on_boundary[i].digits) &&
                 memcmp(d, on_boundary[i].digits, (size_t)n) == 0 && e10 == on_boundary[i].exp;
        }
        for (int i = 0; i < 52 && ok; ++i) ok = same_shortest(1ull << i) && same_shortest((1ull << i) | 1u);
        for (int i = 0; i < 20000 && ok; ++i) {
            proven_u64 b = rng() & 0x7fffffffffffffffull;
            if ((b >> 52) == 0x7ffu) b &= 0x000fffffffffffffull;
            ok = same_shortest(b);
        }
        PROVEN_TEST_ASSERT(ok, "the exact path prints what Grisu3 prints",
                           "Inspect proven_float_shortest_digits_core in float/src/decimal_input.c.");
    }

    PROVEN_TEST_SECTION("shortest, binary32", "Powers of two and random bits print the same.",
                        "Compare float/src/decimal_input.c and hash.c with the size switches on and off.");
    {
        bool ok = true;
        for (unsigned e = 0; e < 255u && ok; ++e) {
            const proven_u32 base = (proven_u32)e << 23;
            ok = same_shortest_f32(base) && same_shortest_f32(base + 1u) && (base == 0u || same_shortest_f32(base - 1u));
        }
        for (int i = 0; i < 20000 && ok; ++i) {
            const proven_u32 b = (proven_u32)(rng() % 0x7f800000u);
            ok = same_shortest_f32(b);
        }
        PROVEN_TEST_ASSERT(ok, "the exact path prints what Grisu3 prints, binary32",
                           "Inspect proven_float_shortest_digits_core in float/src/decimal_input.c.");
    }

    PROVEN_TEST_SECTION("parsing", "The edges, ties, round trips and random decimals parse to the same bits.",
                        "Compare float/src/decimal_input.c and hash.c with the size switches on and off.");
    {
        static const char *const cases[] = {
            "0", "-0", "0e999", "1", "-1", "9007199254740993", "9007199254740992.5", "9007199254740995",
            "1e22", "1e23", "8.5e23", "1e-23", "123456789012345678", "1234567890123456789", "12345678901234567890",
            "1.7976931348623157e308", "1.7976931348623158e308", "1.7976931348623159e308", "1e309", "1e400", "-1e400",
            "179769313486231580793728971405303415079934132710037826936173778980444968292764750946649017977587207096330286416692887910946555547851940402630657488671505820681908902000708383676273854845817711531764475730270069855571366959622842914819860834936475292719074168444365510704342711559699508093042880177904174497792",
            "2.2250738585072014e-308", "2.2250738585072011e-308", "2.2250738585072012e-308", "4.9e-324", "5e-324",
            "2.4703282292062327e-324", "2.4703282292062328e-324", "2e-324", "1e-324", "1e-340", "1e-400",
            "0.000000000000000000000000000000000000001", "0.1", "0.30000000000000004", "6.02214076e23",
            "3.4028234664e38", "7.2057594037927933e16", "18446744073709551615", "18446744073709551616",
            "1e350", "1e-350", "9999999999999999999e-343", "1e-342", "4503599627370497.5", "4503599627370496.5",
        };
        bool ok = true;
        for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) ok = same_parse(cases[i]) && ok;
        /* Exact halves between neighbours of 2^53..2^54 and above, written as integers. */
        for (int i = 0; i < 4000 && ok; ++i) {
            char s[40];
            const int sh = (int)(rng() % 10u);
            const proven_u64 m = (1ull << 53) | (rng() & ((1ull << 53) - 1u)) | 1u;
            (void)snprintf(s, sizeof s, "%llu", (unsigned long long)(m << sh));
            ok = same_parse(s);
        }
        for (int i = 0; i < 20000 && ok; ++i) {
            char s[80];
            random_decimal(s, sizeof s, i % 2 == 0 ? 19 : 45);
            ok = same_parse(s);
        }
        for (int i = 0; i < 10000 && ok; ++i) {
            char d[40], s[80];
            proven_i64 e = 0;
            double v, back = 0.0;
            proven_u64 b = rng() & 0x7fffffffffffffffull;
            if ((b >> 52) == 0x7ffu) b &= 0x000fffffffffffffull;
            memcpy(&v, &b, sizeof v);
            const int n = small_float_shortest_digits(v, d, sizeof d, &e);
            if (n <= 0) { ok = false; break; }
            (void)snprintf(s, sizeof s, "%.*se%lld", n, d, (long long)e - n + 1);
            ok = n > 0 && same_parse(s) &&
                 small_float_convert_decimal((const proven_u8 *)s, strlen(s), &back) == PROVEN_OK &&
                 memcmp(&back, &v, sizeof v) == 0;
        }
        PROVEN_TEST_ASSERT(ok, "the exact path parses what Eisel-Lemire parses, errors included",
                           "Inspect proven_float_convert_decimal_impl's exact fallback in float/src/decimal_input.c.");
        double out = 0.0;
        static const char halfway_out[] = "179769313486231580793728971405303415079934132710037826936173778980444968292764750946649017977587207096330286416692887910946555547851940402630657488671505820681908902000708383676273854845817711531764475730270069855571366959622842914819860834936475292719074168444365510704342711559699508093042880177904174497792";
        PROVEN_TEST_ASSERT(small_float_convert_decimal((const proven_u8 *)halfway_out, sizeof halfway_out - 1u, &out) ==
                               PROVEN_ERR_OVERFLOW,
                           "halfway past the largest double overflows", "Inspect the overflow midpoint comparison.");
        proven_float_decimal_stats_t st = { 0 };
        PROVEN_TEST_ASSERT(small_float_convert_decimal_observed((const proven_u8 *)"1.2345678901234567e100", 22, &out, &st) ==
                                   PROVEN_OK &&
                               st.eisel_lemire_fast_path_hits == 0u && st.exact_fallback_hits == 1u,
                           "the copy under test has no Eisel-Lemire path", "Inspect PROVEN_FLOAT_DECIMAL_SMALL.");
    }

    PROVEN_TEST_SECTION("CRC", "The one-table CRCs equal the sliced ones, every length to 600 and offset to 7.",
                        "Compare float/src/decimal_input.c and hash.c with the size switches on and off.");
    {
        static proven_byte_t buf[640];
        bool ok = true;
        for (size_t i = 0; i < sizeof buf; ++i) buf[i] = (proven_byte_t)rng();
        proven_crc_force_portable_(true);
        small_crc_force_portable_(true);
        for (size_t off = 0; off < 8 && ok; ++off) {
            for (size_t n = 0; n <= 600 && ok; ++n) {
                const proven_mem_view_t v = { buf + off, n };
                ok = proven_crc32(v) == small_crc32(v) && proven_crc64(v) == small_crc64(v);
            }
        }
        proven_crc_force_portable_(false);
        PROVEN_TEST_ASSERT(ok, "one table gives the sliced tables' values",
                           "Inspect crc32_soft and crc64_soft in src/proven/hash.c.");
        const proven_mem_view_t check = { (const proven_byte_t *)"123456789", 9 };
        PROVEN_TEST_ASSERT(small_crc32(check) == 0xCBF43926u && small_crc64(check) == 0x995DC9BBDF1939FAull,
                           "the check values of CRC-32 and CRC-64/XZ", "Inspect the small tables.");
    }

    PROVEN_TEST_PASS("the size switches change no result.");
    return 0;
}
