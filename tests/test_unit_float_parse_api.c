/* SPDX-License-Identifier: MIT */
#include "proven/float_parse.h"
#include "proven_test.h"
#include "../src/proven/float_decimal.h"
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#if !defined(PROVEN_FREESTANDING)
#include <errno.h>
#endif

static uint64_t double_bits(double value) {
    uint64_t bits = 0;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

static void expect_parse_ok_bits(const char *label, const char *text, proven_size_t consumed, double expected) {
    proven_parse_double_result_t res = proven_parse_double_ascii(proven_u8str_view_from_cstr(text));
    PROVEN_TEST_ASSERT(res.err == PROVEN_OK, label, "Inspect the locale-free ASCII parser if a valid token stops parsing.");
    PROVEN_TEST_ASSERT(res.consumed == consumed, label, "Inspect consumed-length bookkeeping if the parser stops at the wrong byte.");
    PROVEN_TEST_ASSERT(double_bits(res.val) == double_bits(expected), label, "Inspect decimal-to-binary64 rounding if the parsed value drifts.");
}

[[maybe_unused]] static void observe_decimal_path(const char *label, const char *text, proven_float_decimal_stats_t *stats) {
    proven_u8str_view_t input = proven_u8str_view_from_cstr(text);
    proven_float_parse_result_t parsed = proven_float_parse_ascii_token(input.ptr, input.size);
    double value = 0.0;

    PROVEN_TEST_ASSERT(parsed.err == PROVEN_OK, label, "Inspect the internal decimal tokenizer if a valid metrics input stops parsing.");
    PROVEN_TEST_ASSERT(parsed.kind == PROVEN_FLOAT_PARSE_KIND_DECIMAL, label, "Inspect the metrics corpus if a non-decimal token reaches decimal conversion.");
    PROVEN_TEST_ASSERT(parsed.consumed == input.size, label, "Inspect the metrics corpus if a decimal input contains an unobserved suffix.");
    PROVEN_TEST_ASSERT(
        proven_float_convert_decimal_observed(input.ptr, parsed.consumed, &value, stats) == PROVEN_OK,
        label,
        "Inspect the caller-owned decimal observation path if a valid metrics input stops converting."
    );
}

int main(void) {
    PROVEN_TEST_SUITE(
        "test_unit_float_parse_api",
        "Verify the public ASCII float parser and strtod-like wrapper expose consumed-length, endptr, and range-error behavior over the shared exact backend, and read hexadecimal floats as C's strtod does.",
        "Inspect include/proven/float_parse.h, src/proven/float_parse.c, and src/proven/float_decimal.c if the RFC parser seam or wrapper contract drifts."
    );

    PROVEN_TEST_SECTION(
        "ascii parser",
        "Confirm the locale-free parser reports consumed length, special values, and malformed input without skipping leading whitespace.",
        "Inspect proven_parse_double_ascii if consumed length or no-whitespace behavior regresses."
    );
    expect_parse_ok_bits("simple decimal", "3.14", 4u, strtod("3.14", NULL));
    expect_parse_ok_bits("trailing junk", "123abc", 3u, 123.0);
    expect_parse_ok_bits("inf", "inf", 3u, strtod("inf", NULL));
    expect_parse_ok_bits("nan payload", "-nan(payload)", 13u, -strtod("nan", NULL));
    /*
     * A dangling exponent marker is not part of the number. Match strtod:
     * accept the mantissa and stop at the `e`, rather than rejecting the token.
     */
    expect_parse_ok_bits("dangling exponent sign", "1e+", 1u, strtod("1e+", NULL));
    expect_parse_ok_bits("dangling exponent", "1e", 1u, strtod("1e", NULL));
    expect_parse_ok_bits("dangling exponent minus", "3e-", 1u, strtod("3e-", NULL));
    expect_parse_ok_bits("exponent letter junk", "1.5eZ", 3u, strtod("1.5eZ", NULL));
    {
        proven_parse_double_result_t res = proven_parse_double_ascii(proven_u8str_view_from_cstr(" 1"));
        PROVEN_TEST_ASSERT(res.err == PROVEN_ERR_INVALID_ARG, "leading whitespace rejected", "Inspect the ASCII parser if it starts skipping whitespace instead of leaving that policy to the wrapper.");
        PROVEN_TEST_ASSERT(res.consumed == 0u, "leading whitespace consumed", "Inspect failure-path consumed bookkeeping if invalid input advances.");
    }

    PROVEN_TEST_SECTION(
        "strtod wrapper",
        "Confirm the wrapper skips leading whitespace, updates endptr, and reports overflow and underflow in the hosted errno path.",
        "Inspect proven_strtod if whitespace handling, endptr placement, or range signaling drifts."
    );
    {
        const char *text = " \t-12.5xyz";
        char *end = NULL;
        double value = proven_strtod(text, &end);
        PROVEN_TEST_ASSERT(double_bits(value) == double_bits(-12.5), "wrapper whitespace parse", "Inspect wrapper whitespace skipping or sign handling if the parsed value drifts.");
        PROVEN_TEST_ASSERT(end == text + 7, "wrapper endptr", "Inspect endptr bookkeeping if the wrapper stops at the wrong byte.");
    }
    {
        const char *text = "e10";
        char *end = (char *)1;
        double value = proven_strtod(text, &end);
        PROVEN_TEST_ASSERT(double_bits(value) == double_bits(0.0), "wrapper no conversion value", "Inspect no-conversion behavior if the wrapper returns a non-zero value.");
        PROVEN_TEST_ASSERT(end == text, "wrapper no conversion endptr", "Inspect no-conversion behavior if endptr advances.");
    }
#if !defined(PROVEN_FREESTANDING)
    {
        const char *text = "1e309tail";
        char *end = NULL;
        errno = 0;
        double value = proven_strtod(text, &end);
        PROVEN_TEST_ASSERT(double_bits(value) == double_bits(strtod("inf", NULL)), "wrapper overflow value", "Inspect overflow handling if the wrapper stops returning signed infinity.");
        PROVEN_TEST_ASSERT(end == text + 5, "wrapper overflow endptr", "Inspect overflow endptr bookkeeping if the wrapper stops at the wrong byte.");
        PROVEN_TEST_ASSERT(errno == ERANGE, "wrapper overflow errno", "Inspect hosted range signaling if overflow stops setting ERANGE.");
    }
    {
        const char *text = "-1e-9999";
        char *end = NULL;
        errno = 0;
        double value = proven_strtod(text, &end);
        PROVEN_TEST_ASSERT(double_bits(value) == double_bits(-0.0), "wrapper underflow value", "Inspect underflow handling if signed zero is not preserved.");
        PROVEN_TEST_ASSERT(end == text + 8, "wrapper underflow endptr", "Inspect underflow endptr bookkeeping if the wrapper stops at the wrong byte.");
        PROVEN_TEST_ASSERT(errno == ERANGE, "wrapper underflow errno", "Inspect hosted range signaling if underflow stops setting ERANGE.");
    }
#endif

    PROVEN_TEST_SECTION(
        "every digit shape the one-pass builder reads, against strtod",
        "The builder keeps 19 digits in a u64, takes the 20th apart, and only counts past that; the u64 edge, zeros on every side, points and exponents must all give strtod's bits.",
        "Inspect proven_float_decimal_build_number in src/proven/float_decimal.c: mantissa, significant digits and exp10 for this spelling."
    );
    {
        static const char *shapes[] = {
            "18446744073709551615", "18446744073709551616", "18446744073709551610", "18446744073709551619",
            "1844674407370955161.5", "1844674407370955162e1", "9999999999999999999", "99999999999999999999",
            "10000000000000000000", "1000000000000000000000", "12345678901234567890", "12345678901234567890123",
            "0.00000000000000000000001234567890123456789012", "000000123.456000000", "-0.000100", "+5.",
            ".25e3", "1.e-5", "100000000000000000000000000000000000001e-38", "9007199254740993",
            "9007199254740993.00000000000000000001", "9007199254740992.99999999999999999999",
            "2.2250738585072011e-308", "4.9406564584124654e-324", "1.7976931348623157e308",
            "123456789012345678901234567890e-330", "0.1000000000000000055511151231257827",
        };
        for (size_t i = 0; i < sizeof shapes / sizeof *shapes; ++i) {
            proven_parse_double_result_t r = proven_parse_double_ascii(proven_u8str_view_from_cstr(shapes[i]));
            PROVEN_TEST_ASSERT(r.err == PROVEN_OK && r.consumed == strlen(shapes[i]) &&
                               double_bits(r.val) == double_bits(strtod(shapes[i], NULL)),
                shapes[i], "Compare mantissa, significant digits and exp10 with the spelling.");
        }
    }

    PROVEN_TEST_SECTION(
        "hexadecimal floats",
        "C's strtod reads 0x1.8p3 as 12: the same here, with no C library, rounded to nearest, ties to even, from every digit; a number too large for binary64 is PROVEN_ERR_OVERFLOW with its length.",
        "Inspect proven_float_parse_hex in src/proven/float_parse.c: the digits kept, the point, the exponent, the rounding."
    );
    {
        static const struct { const char *text; proven_size_t consumed; uint64_t bits; } hex[] = {
            { "0x1.8p3", 7, 0x4028000000000000ull },             /* 12 */
            { "0x1p-2", 6, 0x3fd0000000000000ull },              /* 0.25 */
            { "-0X1P+3", 7, 0xc020000000000000ull },             /* -8 */
            { "0x10", 4, 0x4030000000000000ull },                /* 16: no exponent */
            { "0x.8", 4, 0x3fe0000000000000ull },                /* 0.5 */
            { "0x1.", 4, 0x3ff0000000000000ull },
            { "0xA.Bp0", 7, 0x4025600000000000ull },             /* 10.6875 */
            { "0x0p0", 5, 0x0000000000000000ull },
            { "-0x0.000p99", 11, 0x8000000000000000ull },
            { "0x1p", 3, 0x3ff0000000000000ull },                /* a p with no digits is not taken */
            { "0x1p+", 3, 0x3ff0000000000000ull },
            { "0x1.8p1z", 7, 0x4008000000000000ull },
            { "0x1.fffffffffffffp1023", 22, 0x7fefffffffffffffull },
            { "0x1p-1022", 9, 0x0010000000000000ull },
            { "0x1p-1074", 9, 0x0000000000000001ull },           /* the smallest subnormal */
            { "0x1p-1075", 9, 0x0000000000000000ull },           /* half of it: the tie goes to even, 0 */
            { "0x1.0000000000000000001p-1075", 29, 0x0000000000000001ull },
            { "0x3p-1076", 9, 0x0000000000000001ull },           /* 0.75 of it */
            { "0x1.fffffffffffff8p-1023", 24, 0x0010000000000000ull }, /* rounds up into the normals */
            { "0x1.00000000000008p0", 20, 0x3ff0000000000000ull },  /* a tie, to the even below */
            { "0x1.00000000000018p0", 20, 0x3ff0000000000002ull },  /* a tie, to the even above */
            { "0x1.000000000000080000000000000000001p0", 39, 0x3ff0000000000001ull }, /* past the tie */
            { "0x0000000000000000000000001p0", 29, 0x3ff0000000000000ull },
            { "0x0.0000000000000000000000001p100", 33, 0x3ff0000000000000ull },
            { "0x100000000000000000000p-80", 27, 0x3ff0000000000000ull },
            { "0x1p-99999999999999999999", 25, 0x0000000000000000ull },
        };
        for (size_t i = 0; i < sizeof hex / sizeof *hex; ++i) {
            proven_parse_double_result_t r = proven_parse_double_ascii(proven_u8str_view_from_cstr(hex[i].text));
            PROVEN_TEST_ASSERT(r.err == PROVEN_OK && r.consumed == hex[i].consumed && double_bits(r.val) == hex[i].bits,
                hex[i].text, "Compare the value and the length with what C's strtod gives for this spelling.");
        }
        /* Not a hexadecimal float: the decimal 0, and the x is not taken. */
        static const char *not_hex[] = { "0x", "0xg", "0x.", "0x.p1", "-0x" };
        for (size_t i = 0; i < sizeof not_hex / sizeof *not_hex; ++i) {
            proven_parse_double_result_t r = proven_parse_double_ascii(proven_u8str_view_from_cstr(not_hex[i]));
            PROVEN_TEST_ASSERT(r.err == PROVEN_OK && r.consumed == (not_hex[i][0] == '-' ? 2u : 1u) && r.val == 0.0,
                not_hex[i], "A 0x with no hex digit after it is the decimal 0.");
        }
        static const struct { const char *text; proven_size_t consumed; bool negative; } over[] = {
            { "1e400", 5, false }, { "-1e400xyz", 6, true }, { "0x1p1024", 8, false }, { "-0x1p99999999999999999999", 25, true },
            { "0x1.fffffffffffff8p1023", 23, false }, /* rounds past the largest double */
        };
        for (size_t i = 0; i < sizeof over / sizeof *over; ++i) {
            proven_parse_double_result_t r = proven_parse_double_ascii(proven_u8str_view_from_cstr(over[i].text));
            PROVEN_TEST_ASSERT(r.err == PROVEN_ERR_OVERFLOW && r.consumed == over[i].consumed &&
                               double_bits(r.val) == (over[i].negative ? 0xfff0000000000000ull : 0x7ff0000000000000ull),
                over[i].text, "A number too large is PROVEN_ERR_OVERFLOW, the signed infinity and its length - not INVALID_ARG.");
        }
        {
            proven_parse_double_result_t r = proven_parse_double_ascii(proven_u8str_view_from_cstr("0x1.fffffffffffff7ffp1023"));
            PROVEN_TEST_ASSERT(r.err == PROVEN_OK && double_bits(r.val) == 0x7fefffffffffffffull,
                "just under the tie above the largest double: the largest double", "Inspect the overflow test after rounding.");
        }
        {
            const char *text = "  -0x1.8p1 rest";
            char *end = NULL;
            double v = proven_strtod(text, &end);
            PROVEN_TEST_ASSERT(double_bits(v) == double_bits(-3.0) && end == text + 10, "proven_strtod reads a hexadecimal float", "");
        }
#if !defined(PROVEN_FREESTANDING)
        {
            const char *text = "0x1p-1080";
            char *end = NULL;
            errno = 0;
            double v = proven_strtod(text, &end);
            PROVEN_TEST_ASSERT(v == 0.0 && end == text + 9 && errno == ERANGE, "proven_strtod: a hexadecimal float that underflows sets ERANGE", "");
            errno = 0;
            v = proven_strtod("0x1p1024", &end);
            PROVEN_TEST_ASSERT(double_bits(v) == 0x7ff0000000000000ull && errno == ERANGE, "proven_strtod: one that overflows, infinity and ERANGE", "");
        }
#endif
        /* Every double, written exactly in hex, reads back to itself; with digits past its last
         * bit it rounds as the digits say: below the half, down; the half, to even; past it, up. */
        uint64_t x = 0x9e3779b97f4a7c15ull;
        size_t bad = 0;
        for (int i = 0; i < 200000; ++i) {
            x ^= x << 13; x ^= x >> 7; x ^= x << 17;
            uint64_t bits = x;
            if (i % 4 == 1) bits &= 0x800fffffffffffffull;          /* subnormals too */
            if (((bits >> 52) & 0x7ffu) == 0x7ffu) continue;
            uint64_t mag = bits & 0x7fffffffffffffffull;
            bool neg = (bits >> 63) != 0;
            unsigned biased = (unsigned)(mag >> 52);
            uint64_t frac = mag & 0xfffffffffffffull;
            char text[64];
            static const char *tail[] = { "", "0", "7ff", "8", "800001", "8000000000000000000001" };
            for (size_t t = 0; t < sizeof tail / sizeof *tail; ++t) {
                int n = 0;
                const char *digits = "0123456789abcdef";
                if (neg) text[n++] = '-';
                text[n++] = '0'; text[n++] = 'x'; text[n++] = biased ? '1' : '0'; text[n++] = '.';
                for (int k = 48; k >= 0; k -= 4) text[n++] = digits[(frac >> k) & 0xfu];
                for (const char *c = tail[t]; *c; ++c) text[n++] = *c;
                text[n++] = 'p';
                int e = biased ? (int)biased - 1023 : -1022;
                if (e < 0) { text[n++] = '-'; e = -e; }
                char ebuf[8]; int en = 0;
                do { ebuf[en++] = (char)('0' + e % 10); e /= 10; } while (e);
                while (en) text[n++] = ebuf[--en];
                text[n] = '\0';
                bool up = tail[t][0] == '8' && (tail[t][1] != '\0' || (mag & 1u));
                uint64_t want = mag + (up ? 1u : 0u);
                proven_parse_double_result_t r = proven_parse_double_ascii(proven_u8str_view_from_cstr(text));
                if (want == 0x7ff0000000000000ull) {
                    if (r.err != PROVEN_ERR_OVERFLOW) ++bad;
                } else if (r.err != PROVEN_OK || r.consumed != (proven_size_t)n ||
                           double_bits(r.val) != (want | (neg ? 0x8000000000000000ull : 0))) {
                    if (bad++ == 0) PROVEN_TEST_ASSERT(false, text, "This spelling reads to the wrong double.");
                }
            }
        }
        PROVEN_TEST_ASSERT(bad == 0, "200,000 doubles in hex, six ways each, read to the double their digits round to", "");
    }

    /* With PROVEN_FLOAT_DECIMAL_SMALL there is no Eisel-Lemire path to observe. */
#if !PROVEN_FLOAT_DECIMAL_SMALL
    PROVEN_TEST_SECTION(
        "backend path metrics",
        "Confirm representative inputs can be observed hitting the small Clinger path, the Eisel-Lemire layer, and the exact bigint fallback.",
        "Inspect src/proven/float_decimal.c if the decimal conversion counters stop distinguishing fast paths from the exact fallback."
    );
    {
        proven_float_decimal_stats_t stats = {0};

        stats = (proven_float_decimal_stats_t){0};
        observe_decimal_path("observe clinger path", "3.14", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after clinger", "Inspect conversion entry counting if a valid decimal stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 1u, "metrics clinger hit", "Inspect the small exact-range fast path if a representative short decimal stops reaching it.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 0u, "metrics no eisel-lemire on clinger", "Inspect fast-path accounting if the Eisel-Lemire layer is counted for a simple decimal.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on clinger", "Inspect fallback accounting if a simple decimal stops staying on the first fast path.");

        stats = (proven_float_decimal_stats_t){0};
        observe_decimal_path("observe eisel-lemire path", "1844674407370955161e27", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after eisel-lemire", "Inspect conversion entry counting if an Eisel-Lemire candidate stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on eisel-lemire", "Inspect Clinger gating if a large positive-exponent integer starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics eisel-lemire hit", "Inspect the Eisel-Lemire layer if a representative large decimal integer stops reaching it.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on eisel-lemire", "Inspect fast-path certainty checks if a representative Eisel-Lemire case starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("positive exponent generated u128 subset", "1e40", 4u, strtod("1e40", NULL));
        observe_decimal_path("observe positive exponent generated u128 subset", "1e40", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after positive-exponent u128 subset", "Inspect conversion entry counting if a generated-u128 positive exponent candidate stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on positive-exponent u128 subset", "Inspect Clinger exponent limits if a wide positive exponent starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics positive-exponent u128 eisel-lemire hit", "Inspect the generated-u128 Eisel-Lemire path if a wide positive exponent stops reaching it.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_product_plan_hits == 1u, "metrics positive-exponent product-plan hit", "Inspect cached-power product-plan routing if a representative positive exponent stops finishing through the staged product path.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on positive-exponent u128 subset", "Inspect the widened positive-exponent Eisel-Lemire path if a generated-u128 case starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("negative exponent eisel-lemire subset", "11920928955078125e-23", 21u, strtod("11920928955078125e-23", NULL));
        observe_decimal_path("observe negative exponent eisel-lemire subset", "11920928955078125e-23", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after negative-exponent eisel-lemire", "Inspect conversion entry counting if an exact negative-exponent subset stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on negative-exponent eisel-lemire", "Inspect Clinger range limits if a large negative exponent starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics negative-exponent eisel-lemire hit", "Inspect the Eisel-Lemire layer if the exact negative-exponent subset stops reaching it.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_product_plan_hits == 1u, "metrics negative-exponent product-plan hit", "Inspect reciprocal cached-power routing if a representative negative exponent stops finishing through the staged product family.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on negative-exponent eisel-lemire", "Inspect negative-exponent certainty handling if an exact power-of-two subset starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("negative exponent rounded ratio subset", "9007199254740993e-1", 19u, strtod("9007199254740993e-1", NULL));
        observe_decimal_path("observe negative exponent rounded ratio subset", "9007199254740993e-1", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after negative-exponent rounded ratio", "Inspect conversion entry counting if a rounded negative-exponent ratio stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on negative-exponent rounded ratio", "Inspect Clinger range limits if a large negative exponent ratio starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics negative-exponent rounded ratio eisel-lemire hit", "Inspect the Eisel-Lemire layer if the rounded negative-exponent ratio subset stops reaching it.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on negative-exponent rounded ratio", "Inspect negative-exponent ratio certainty handling if a rounded subset case starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("negative exponent wide-shift ratio subset", "1e-27", 5u, strtod("1e-27", NULL));
        observe_decimal_path("observe negative exponent wide-shift ratio subset", "1e-27", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after negative-exponent wide shift", "Inspect conversion entry counting if a wide-shift negative exponent ratio stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on negative-exponent wide shift", "Inspect Clinger range limits if a wide-shift negative exponent starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics negative-exponent wide shift eisel-lemire hit", "Inspect the Eisel-Lemire layer if a wide-shift negative exponent ratio stops reaching it.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on negative-exponent wide shift", "Inspect the __uint128_t negative-ratio path if a wide-shift normal-range case starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("negative exponent generated u128 ratio subset", "1e-30", 5u, strtod("1e-30", NULL));
        observe_decimal_path("observe negative exponent generated u128 ratio subset", "1e-30", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after negative-exponent u128 ratio", "Inspect conversion entry counting if a generated-u128 negative exponent candidate stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on negative-exponent u128 ratio", "Inspect Clinger exponent limits if a wide negative exponent starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics negative-exponent u128 ratio eisel-lemire hit", "Inspect the generated-u128 negative-exponent Eisel-Lemire path if a wide ratio case stops reaching it.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on negative-exponent u128 ratio", "Inspect the widened negative-exponent ratio path if a generated-u128 case starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("negative exponent deep wide-shift ratio subset", "1e-40", 5u, strtod("1e-40", NULL));
        observe_decimal_path("observe negative exponent deep wide-shift ratio subset", "1e-40", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after negative-exponent deep wide shift", "Inspect conversion entry counting if a deep wide-shift negative exponent ratio stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on negative-exponent deep wide shift", "Inspect Clinger exponent limits if a deep wide-shift negative exponent starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics negative-exponent deep wide shift eisel-lemire hit", "Inspect the u256-backed Eisel-Lemire ratio path if a deep wide-shift negative exponent stops reaching it.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on negative-exponent deep wide shift", "Inspect the u256-backed negative ratio path if a deep wide-shift case starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("negative exponent reciprocal cache subset", "1e-100", 6u, strtod("1e-100", NULL));
        observe_decimal_path("observe negative exponent reciprocal cache subset", "1e-100", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after reciprocal cache subset", "Inspect conversion entry counting if a wider reciprocal-cache negative exponent candidate stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on reciprocal cache subset", "Inspect Clinger exponent limits if a wide reciprocal-cache negative exponent starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics reciprocal cache eisel-lemire hit", "Inspect the generated reciprocal-cache Eisel-Lemire path if a wider negative exponent stops reaching it.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on reciprocal cache subset", "Inspect the generated reciprocal-cache negative exponent path if a wider case starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("zero exponent eisel-lemire integer", "9007199254740993", 16u, strtod("9007199254740993", NULL));
        observe_decimal_path("observe zero exponent eisel-lemire integer", "9007199254740993", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after zero-exponent eisel-lemire", "Inspect conversion entry counting if a zero-exponent integer candidate stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on zero-exponent eisel-lemire", "Inspect Clinger exactness guards if a tie-to-even boundary integer starts slipping through the small fast path.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics zero-exponent eisel-lemire hit", "Inspect the Eisel-Lemire candidate validator if a zero-exponent integer stops reaching the staged fast path.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on zero-exponent eisel-lemire", "Inspect the Eisel-Lemire midpoint validator if a tie-to-even boundary integer starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("positive exponent scaled cache subset", "1e100", 5u, strtod("1e100", NULL));
        observe_decimal_path("observe positive exponent scaled cache subset", "1e100", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after positive scaled cache subset", "Inspect conversion entry counting if a scaled-cache positive exponent candidate stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on positive scaled cache subset", "Inspect Clinger range limits if a wide positive exponent starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics positive scaled cache eisel-lemire hit", "Inspect the generated scaled-cache Eisel-Lemire path if a wider positive exponent stops reaching it.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on positive scaled cache subset", "Inspect the generated scaled-cache positive exponent path if a wider case starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("subnormal staged eisel-lemire", "5e-324", 6u, strtod("5e-324", NULL));
        observe_decimal_path("observe subnormal staged eisel-lemire", "5e-324", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after staged subnormal", "Inspect conversion entry counting if a staged subnormal candidate stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on staged subnormal", "Inspect Clinger range limits if the true-min subnormal starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u, "metrics staged subnormal eisel-lemire hit", "Inspect cached-power candidate packing if the staged layer stops accepting the smallest subnormal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_product_plan_hits == 1u, "metrics staged subnormal product-plan hit", "Inspect cached-power product-plan routing if the staged true-min subnormal stops finishing through the shared product family.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 0u, "metrics no fallback on staged subnormal", "Inspect staged subnormal packing or midpoint validation if the smallest subnormal starts falling through.");

        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("below-half true-min fallback", "2.4703282292062327e-324", 23u, strtod("2.4703282292062327e-324", NULL));
        observe_decimal_path("observe below-half true-min fallback", "2.4703282292062327e-324", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after below-half true-min fallback", "Inspect conversion entry counting if a below-half true-min case stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on below-half true-min fallback", "Inspect Clinger range limits if a below-half true-min case starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 0u, "metrics no eisel-lemire on below-half true-min fallback", "Inspect staged subnormal certainty rules if a below-half true-min case stops deferring to exact fallback.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 1u, "metrics fallback on below-half true-min", "Inspect exact fallback accounting if a below-half true-min case stops reaching the bigint path.");

        /* More than 19 digits: the first 19 and the first 19 plus one bound the value; when
         * both round to the same double, that is the answer without the exact layer. */
        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("long significand, bounded", "123456789012345678901e40", 24u, strtod("123456789012345678901e40", NULL));
        observe_decimal_path("observe long significand, bounded", "123456789012345678901e40", &stats);
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 1u && stats.exact_fallback_hits == 0u,
            "a long significand whose 19-digit bounds agree takes the fast path", "Inspect proven_float_try_eisel_lemire_truncated.");

        /* Just above the midpoint 2^53 + 1: the 19-digit lower bound IS the tie and the upper
         * bound rounds up, so they disagree and only the exact layer can decide (up). */
        stats = (proven_float_decimal_stats_t){0};
        expect_parse_ok_bits("fallback long significand", "9007199254740993.00000000000000000001", 37u, strtod("9007199254740993.00000000000000000001", NULL));
        observe_decimal_path("observe fallback long significand", "9007199254740993.00000000000000000001", &stats);
        PROVEN_TEST_ASSERT(stats.total_conversions == 1u, "metrics total after fallback", "Inspect conversion entry counting if a long-significand decimal stops incrementing the total counter.");
        PROVEN_TEST_ASSERT(stats.clinger_fast_path_hits == 0u, "metrics no clinger on fallback", "Inspect Clinger range limits if a long-significand decimal starts being misclassified as a small exact-range decimal.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_fast_path_hits == 0u, "metrics no eisel-lemire on fallback", "Inspect Eisel-Lemire gating if a long-significand decimal stops falling through.");
        PROVEN_TEST_ASSERT(stats.eisel_lemire_product_plan_hits == 0u, "metrics no product-plan hit on fallback", "Inspect staged success accounting if a long-significand fallback case is still being counted as a product-plan success.");
        PROVEN_TEST_ASSERT(stats.exact_fallback_hits == 1u, "metrics fallback hit", "Inspect exact fallback accounting if a long-significand decimal stops reaching the bigint path.");

        {
            proven_float_decimal_stats_t first = {0};
            proven_float_decimal_stats_t second = {0};

            observe_decimal_path("observe first independent sink", "3.14", &first);
            observe_decimal_path("accumulate first independent sink", "3.14", &first);
            observe_decimal_path("observe second independent sink", "9007199254740993.00000000000000000001", &second);
            PROVEN_TEST_ASSERT(first.total_conversions == 2u, "metrics accumulate in one sink", "Inspect caller-owned metrics accumulation if repeated observations overwrite prior counts.");
            PROVEN_TEST_ASSERT(first.clinger_fast_path_hits == 2u, "metrics first sink clinger total", "Inspect caller-owned Clinger accounting if repeated observations do not accumulate.");
            PROVEN_TEST_ASSERT(first.exact_fallback_hits == 0u, "metrics first sink remains independent", "Inspect caller-owned stats isolation if another sink's fallback leaks into the first sink.");
            PROVEN_TEST_ASSERT(second.total_conversions == 1u, "metrics second sink total", "Inspect caller-owned stats isolation if another sink's observations leak into the second sink.");
            PROVEN_TEST_ASSERT(second.clinger_fast_path_hits == 0u, "metrics second sink remains independent", "Inspect caller-owned stats isolation if the first sink's Clinger hits leak into the second sink.");
            PROVEN_TEST_ASSERT(second.exact_fallback_hits == 1u, "metrics second sink fallback total", "Inspect caller-owned fallback accounting if the second sink does not record its own observation.");
        }
    }
#endif

    PROVEN_TEST_PASS("Float parse API checks passed.");
    return 0;
}
