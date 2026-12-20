/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32) && !defined(_WIN64)
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32) && !defined(_WIN64)
#include <time.h>
#endif

/* RFC-0059: a date to a time, checked arithmetic, RFC 3339. */

static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }

static bool reads(const char *s, proven_time_t want, int want_off) {
    proven_time_t t = 77;
    int off = 77;
    const proven_err_t e = proven_time_rfc3339_parse(sv(s), &t, &off);
    if (e == PROVEN_OK && t == want && off == want_off) return true;
    printf("%s: error %d, %lld, offset %d\n", s, (int)e, (long long)t, off);
    return false;
}

static bool refuses(const char *s, proven_err_t want) {
    proven_time_t t = 77;
    int off = 77;
    const proven_err_t e = proven_time_rfc3339_parse(sv(s), &t, &off);
    if (e == want && t == 77 && off == 77) return true;
    printf("%s: error %d, %lld\n", s, (int)e, (long long)t);
    return false;
}

static bool writes(proven_time_t t, int off, int digits, const char *want) {
    proven_byte_t out[PROVEN_TIME_RFC3339_SIZE];
    proven_size_t len = 0;
    const proven_err_t e = proven_time_rfc3339_format(t, off, digits, out, sizeof out, &len);
    if (e == PROVEN_OK && len == strlen(want) && strcmp((const char *)out, want) == 0) return true;
    printf("want %s: error %d, %s\n", want, (int)e, e == PROVEN_OK ? (const char *)out : "");
    return false;
}

#define S ((proven_time_t)1000000000)

int main(void) {
    PROVEN_TEST_SUITE("calendar time",
        "A UTC date to a time and back over the whole range, every field's refusals, checked sums and differences, and RFC 3339 both ways (RFC-0059).",
        "Inspect src/proven/time.c: time_days, time_join, proven_time_from_datetime, proven_time_rfc3339_format and _parse.");

    PROVEN_TEST_SECTION("from a date", "proven_time_breakdown's inverse: every day proven_time_t holds, every second of two days, both ends to the millisecond.", "time_days and time_join.");
    {
        int bad = 0;
        long days = 0;
        for (proven_i64 d = INT64_MIN / S / 86400; d <= INT64_MAX / S / 86400; ++d) {
            proven_time_t t = d * 86400 * S, back = 1;
            proven_datetime_t dt = proven_time_breakdown(t);
            dt.weekday = 9;                         /* not read */
            if (proven_time_from_datetime(&dt, &back) != PROVEN_OK || back != t) bad++;
            days++;
        }
        PROVEN_TEST_ASSERT(bad == 0 && days == 213503, "213,503 days there and back", "");
        for (proven_i64 s = -86400; s < 86400; ++s) {
            proven_time_t t = s * S + 123000000, back = 0;
            const proven_datetime_t dt = proven_time_breakdown(t);
            if (proven_time_from_datetime(&dt, &back) != PROVEN_OK || back != t) bad++;
        }
        PROVEN_TEST_ASSERT(bad == 0, "every second around 1970 there and back", "");
        proven_time_t t = 5;
        proven_datetime_t hi = { .year = 2262, .month = 4, .day = 11, .hour = 23, .min = 47, .sec = 16, .ms = 854 };
        PROVEN_TEST_ASSERT(proven_time_from_datetime(&hi, &t) == PROVEN_OK && t == INT64_MAX - 775807, "the last millisecond", "");
        hi.ms = 855; t = 5;
        PROVEN_TEST_ASSERT(proven_time_from_datetime(&hi, &t) == PROVEN_ERR_OVERFLOW && t == 5, "and the one after it: OVERFLOW, nothing written", "");
        proven_datetime_t lo = { .year = 1677, .month = 9, .day = 21, .hour = 0, .min = 12, .sec = 43, .ms = 146 };
        PROVEN_TEST_ASSERT(proven_time_from_datetime(&lo, &t) == PROVEN_OK && t == INT64_MIN + 775808, "the first whole millisecond", "");
        lo.ms = 145; t = 5;
        PROVEN_TEST_ASSERT(proven_time_from_datetime(&lo, &t) == PROVEN_ERR_OVERFLOW && t == 5, "and the one before it: OVERFLOW", "");
        hi.year = INT32_MAX; lo.year = INT32_MIN;
        PROVEN_TEST_ASSERT(proven_time_from_datetime(&hi, &t) == PROVEN_ERR_OVERFLOW && proven_time_from_datetime(&lo, &t) == PROVEN_ERR_OVERFLOW, "the years an int holds", "");
    }

    PROVEN_TEST_SECTION("fields", "Each field out of range is refused, never carried.", "The checks in proven_time_from_datetime and time_month_days.");
    {
        const proven_datetime_t ok = { .year = 2024, .month = 2, .day = 29, .hour = 23, .min = 59, .sec = 59, .ms = 999 };
        proven_time_t t = 5;
        PROVEN_TEST_ASSERT(proven_time_from_datetime(&ok, &t) == PROVEN_OK && t == 1709251199 * S + 999000000, "the last millisecond of 29 February 2024", "");
        proven_datetime_t v[12];
        for (int i = 0; i < 12; ++i) v[i] = ok;
        v[0].month = 0; v[1].month = 13; v[2].day = 0; v[3].day = 30; v[4].hour = 24; v[5].min = 60; v[6].sec = 61; v[7].ms = 1000;
        v[8].year = 2023; v[9].year = 1900; v[10].sec = 60; v[10].min = 58; v[11].sec = 60; v[11].hour = 22;
        int bad = 0;
        t = 5;
        for (int i = 0; i < 12; ++i) if (proven_time_from_datetime(&v[i], &t) != PROVEN_ERR_INVALID_ARG || t != 5) { printf("case %d\n", i); bad++; }
        static const int last[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        static const int years[] = { 1700, 1800, 1900, 2000, 2001, 2004, 2100, 2200 };
        for (int y = 0; y < 8; ++y) for (int m = 1; m <= 12; ++m) {
            const int n = last[m - 1] + (m == 2 && (years[y] == 2000 || years[y] == 2004));
            proven_datetime_t d = { .year = years[y], .month = (proven_u8)m, .day = (proven_u8)n };
            if (proven_time_from_datetime(&d, &t) != PROVEN_OK) bad++;
            d.day++;
            if (proven_time_from_datetime(&d, &t) != PROVEN_ERR_INVALID_ARG) bad++;
        }
        PROVEN_TEST_ASSERT(bad == 0, "twelve bad fields, and each month's last day and the day after in eight years", "");
        proven_datetime_t leap = ok;
        leap.sec = 60; leap.ms = 0;
        PROVEN_TEST_ASSERT(proven_time_from_datetime(&leap, &t) == PROVEN_OK && t == 1709251200 * S, "23:59:60 is the next second", "");
        PROVEN_TEST_ASSERT(proven_time_from_datetime(NULL, &t) == PROVEN_ERR_INVALID_ARG && proven_time_from_datetime(&ok, NULL) == PROVEN_ERR_INVALID_ARG, "NULL", "");
    }

    PROVEN_TEST_SECTION("sums and differences", "Checked: the result or OVERFLOW with nothing written.", "proven_time_add and proven_time_diff.");
    {
        static const proven_time_t v[] = { INT64_MIN, INT64_MIN + 1, -S, -1, 0, 1, S, INT64_MAX - 1, INT64_MAX };
        int bad = 0;
        for (int i = 0; i < 9; ++i) for (int j = 0; j < 9; ++j) {
            proven_i64 want = 0;
            proven_time_t got = 77;
            bool over = PROVEN_CKD_ADD(&want, v[i], v[j]);
            proven_err_t e = proven_time_add(v[i], v[j], &got);
            if (e != (over ? PROVEN_ERR_OVERFLOW : PROVEN_OK) || got != (over ? 77 : want)) bad++;
            got = 77;
            over = PROVEN_CKD_SUB(&want, v[i], v[j]);
            e = proven_time_diff(v[i], v[j], &got);
            if (e != (over ? PROVEN_ERR_OVERFLOW : PROVEN_OK) || got != (over ? 77 : want)) bad++;
        }
        PROVEN_TEST_ASSERT(bad == 0, "nine values each way, both ends among them", "");
        PROVEN_TEST_ASSERT(proven_time_add(1, 2, NULL) == PROVEN_ERR_INVALID_ARG && proven_time_diff(1, 2, NULL) == PROVEN_ERR_INVALID_ARG, "NULL", "");
    }

    PROVEN_TEST_SECTION("RFC 3339, writing", "Digits cut, offsets, both ends with every offset.", "proven_time_rfc3339_format.");
    {
        bool ok = writes(0, 0, 0, "1970-01-01T00:00:00Z") && writes(1764494100 * S + 250999999, 0, 3, "2025-11-30T09:15:00.250Z") &&
                  writes(-1, 0, 9, "1969-12-31T23:59:59.999999999Z") && writes(-1, 0, 0, "1969-12-31T23:59:59Z") && writes(0, 540, 1, "1970-01-01T09:00:00.0+09:00") &&
                  writes(0, -1439, 0, "1969-12-31T00:01:00-23:59") && writes(0, 1439, 0, "1970-01-01T23:59:00+23:59") && writes(0, -30, 0, "1969-12-31T23:30:00-00:30") &&
                  writes(INT64_MAX, 0, 9, "2262-04-11T23:47:16.854775807Z") && writes(INT64_MIN, 0, 9, "1677-09-21T00:12:43.145224192Z") &&
                  writes(INT64_MAX, 1439, 9, "2262-04-12T23:46:16.854775807+23:59") && writes(INT64_MIN, -1439, 9, "1677-09-20T00:13:43.145224192-23:59");
        PROVEN_TEST_ASSERT(ok, "twelve texts", "printed above");
        proven_byte_t b[PROVEN_TIME_RFC3339_SIZE];
        memset(b, 'x', sizeof b);
        PROVEN_TEST_ASSERT(proven_time_rfc3339_format(0, 0, 0, b, 20, NULL) == PROVEN_ERR_OUT_OF_BOUNDS && b[0] == 'x', "a byte short: nothing written", "");
        PROVEN_TEST_ASSERT(proven_time_rfc3339_format(0, 0, 0, b, 21, NULL) == PROVEN_OK && b[20] == 0 && b[21] == 'x', "just enough, and no byte past it", "");
        PROVEN_TEST_ASSERT(proven_time_rfc3339_format(0, 1440, 0, b, sizeof b, NULL) == PROVEN_ERR_INVALID_ARG && proven_time_rfc3339_format(0, -1440, 0, b, sizeof b, NULL) == PROVEN_ERR_INVALID_ARG &&
                           proven_time_rfc3339_format(0, 0, 10, b, sizeof b, NULL) == PROVEN_ERR_INVALID_ARG && proven_time_rfc3339_format(0, 0, -1, b, sizeof b, NULL) == PROVEN_ERR_INVALID_ARG &&
                           proven_time_rfc3339_format(0, 0, 0, NULL, 99, NULL) == PROVEN_ERR_INVALID_ARG, "arguments out of range", "");
    }

    PROVEN_TEST_SECTION("RFC 3339, reading", "Section 5.8's examples, the grammar's edges, and what is refused.", "proven_time_rfc3339_parse.");
    {
        bool ok = reads("1985-04-12T23:20:50.52Z", 482196050 * S + 520000000, 0) && reads("1996-12-19T16:39:57-08:00", 851042397 * S, -480) &&
                  reads("1990-12-31T23:59:60Z", 662688000 * S, 0) && reads("1990-12-31T15:59:60-08:00", 662688000 * S, -480) && reads("1937-01-01T12:00:27.87+00:20", -1041337173 * S + 870000000, 20) &&
                  reads("1970-01-01t00:00:00z", 0, 0) && reads("1970-01-01T00:00:00-00:00", 0, 0) && reads("1970-01-01T00:00:00.1234567899999Z", 123456789, 0) &&
                  reads("2000-02-29T00:00:00Z", 951782400 * S, 0) && reads("1970-01-01T23:59:00+23:59", 0, 1439) && reads("2262-04-11T23:47:16.854775807Z", INT64_MAX, 0) &&
                  reads("1677-09-21T00:12:43.145224192Z", INT64_MIN, 0) && reads("2262-04-12T23:46:16.854775807+23:59", INT64_MAX, 1439) && reads("1990-12-31T23:59:60.5Z", 662688000 * S + 500000000, 0);
        PROVEN_TEST_ASSERT(ok, "fourteen texts, the RFC's five among them", "printed above");
        static const char *const no[] = { "", "1970-01-01", "1970-01-01 00:00:00Z", "1970-01-01T00:00:00", "1970-01-01T00:00Z", "19700101T000000Z", "1970-01-01T00:00:00.Z", "1970-01-01T00:00:00,5Z",
            "1970-01-01T00:00:00+0900", "1970-01-01T00:00:00+09", "1970-01-01T00:00:00+24:00", "1970-01-01T00:00:00+09:60", "1970-01-01T00:00:00Z ", " 1970-01-01T00:00:00Z", "1970-01-01T00:00:00ZZ",
            "1970-13-01T00:00:00Z", "1970-00-01T00:00:00Z", "1970-01-00T00:00:00Z", "1970-01-32T00:00:00Z", "1900-02-29T00:00:00Z", "2023-02-29T00:00:00Z", "1970-01-01T24:00:00Z", "1970-01-01T00:60:00Z",
            "1970-01-01T00:00:61Z", "1970-01-01T00:00:60Z", "1990-12-31T23:58:60Z", "1990-12-31T23:59:60+09:00", "+970-01-01T00:00:00Z", "1970-1-01T00:00:00Z0", "1970-01-01T00:00:-1Z" };
        bool refused = true;
        for (int i = 0; i < (int)(sizeof no / sizeof no[0]); ++i) refused = refuses(no[i], PROVEN_ERR_INVALID_FORMAT) && refused;
        PROVEN_TEST_ASSERT(refused, "thirty that are not RFC 3339", "printed above");
        PROVEN_TEST_ASSERT(refuses("2262-04-11T23:47:16.854775808Z", PROVEN_ERR_OVERFLOW) && refuses("1677-09-21T00:12:43.145224191Z", PROVEN_ERR_OVERFLOW) &&
                           refuses("0000-01-01T00:00:00Z", PROVEN_ERR_OVERFLOW) && refuses("9999-12-31T23:59:59Z", PROVEN_ERR_OVERFLOW) && refuses("2262-04-11T23:47:16.9-00:01", PROVEN_ERR_OVERFLOW),
                           "well formed and past proven_time_t: OVERFLOW", "");
        /* A view is not a NUL-terminated string: every proper prefix of a text is refused, read from a copy of its own size. */
        static const char whole[] = "1996-12-19T16:39:57.25-08:00";
        int bad = 0;
        for (proven_size_t n = 0; n + 1 < sizeof whole; ++n) {
            proven_byte_t *copy = malloc(n ? n : 1);
            memcpy(copy, whole, n);
            proven_time_t t;
            if (proven_time_rfc3339_parse((proven_u8str_view_t){ .ptr = copy, .size = n }, &t, NULL) != PROVEN_ERR_INVALID_FORMAT) bad++;
            free(copy);
        }
        /* Every byte changed to every value: refused, or a text that says what it was read as. */
        long taken = 0;
        for (proven_size_t i = 0; i + 1 < sizeof whole; ++i) for (int c = 0; c < 256; ++c) {
            char m[sizeof whole];
            memcpy(m, whole, sizeof whole);
            m[i] = (char)c;
            proven_time_t t;
            int off;
            if (proven_time_rfc3339_parse((proven_u8str_view_t){ .ptr = (const proven_byte_t *)m, .size = sizeof whole - 1 }, &t, &off) != PROVEN_OK) continue;
            proven_byte_t b[PROVEN_TIME_RFC3339_SIZE];
            taken++;
            if (proven_time_rfc3339_format(t, off, 2, b, sizeof b, NULL) != PROVEN_OK) { bad++; continue; }
            if (m[10] == 't') m[10] = 'T';
            if (off == 0) continue;                 /* +00:00 and -00:00 are written Z */
            if (strcmp((const char *)b, m) != 0) { printf("%s read as %s\n", m, (const char *)b); bad++; }
        }
        PROVEN_TEST_ASSERT(bad == 0 && taken > 60, "every prefix refused; every one-byte change refused or read as it says", "");
        proven_u64 x = 88172645463325252u;
        for (int i = 0; i < 200000; ++i) {
            x ^= x << 13; x ^= x >> 7; x ^= x << 17;
            const proven_time_t t = (proven_time_t)x;
            const int off = (int)(x % 2879) - 1439, digits = i % 10;
            proven_byte_t b[PROVEN_TIME_RFC3339_SIZE];
            proven_size_t n = 0;
            proven_time_t back = 0, unit = 1;
            int o = 0;
            for (int k = digits; k < 9; ++k) unit *= 10;
            proven_time_t cut = t % unit;
            if (cut < 0) cut += unit;
            if (proven_time_rfc3339_format(t, off, digits, b, sizeof b, &n) != PROVEN_OK || proven_time_rfc3339_parse((proven_u8str_view_t){ .ptr = b, .size = n }, &back, &o) != PROVEN_OK || o != off || back != t - cut) bad++;
        }
        PROVEN_TEST_ASSERT(bad == 0, "200,000 random times and offsets, 0 to 9 digits, there and back", "");
        proven_time_t t;
        PROVEN_TEST_ASSERT(proven_time_rfc3339_parse(sv("1970-01-01T00:00:00Z"), NULL, NULL) == PROVEN_ERR_INVALID_ARG &&
                           proven_time_rfc3339_parse((proven_u8str_view_t){ .ptr = NULL, .size = 20 }, &t, NULL) == PROVEN_ERR_INVALID_ARG &&
                           proven_time_rfc3339_parse((proven_u8str_view_t){ 0 }, &t, NULL) == PROVEN_ERR_INVALID_FORMAT, "NULL", "");
    }

    PROVEN_TEST_SECTION("local time zone", "DST-aware UTC offset and UTC-to-local conversion (RFC-0082 P-3).", "proven_time_local_offset_min and proven_time_to_local_datetime.");
    {
        int off = 777;
        proven_datetime_t dt = { .year = 1234 };
        PROVEN_TEST_ASSERT(proven_time_local_offset_min(0, NULL) == PROVEN_ERR_INVALID_ARG, "offset NULL out", "");
        PROVEN_TEST_ASSERT(proven_time_to_local_datetime(0, NULL, &off) == PROVEN_ERR_INVALID_ARG && off == 777, "local datetime NULL out", "");

        proven_time_t now = proven_time_now();
        int off1 = 9999, off2 = -9999;
        proven_datetime_t ldt = {0};
        PROVEN_TEST_ASSERT(proven_time_to_local_datetime(now, &ldt, &off1) == PROVEN_OK &&
                           proven_time_local_offset_min(now, &off2) == PROVEN_OK &&
                           off1 == off2 && off1 >= -1439 && off1 <= 1439,
                           "now local datetime and offset agree and are in range", "");
        proven_time_t local_as_utc = 0;
        proven_err_t fe = proven_time_from_datetime(&ldt, &local_as_utc);
        proven_time_t now_ms = (now >= 0 ? now / 1000000 : (now - 999999) / 1000000) * 1000000;
        PROVEN_TEST_ASSERT(fe == PROVEN_OK && local_as_utc == now_ms + (proven_time_t)off1 * 60 * S,
                           "local datetime equals UTC plus offset", "");
        proven_datetime_t ldt2 = {0};
        PROVEN_TEST_ASSERT(proven_time_to_local_datetime(now, &ldt2, NULL) == PROVEN_OK &&
                           ldt2.year == ldt.year && ldt2.month == ldt.month && ldt2.day == ldt.day &&
                           ldt2.hour == ldt.hour && ldt2.min == ldt.min && ldt2.sec == ldt.sec &&
                           ldt2.ms == ldt.ms && ldt2.weekday == ldt.weekday,
                           "offset_min NULL is allowed", "");

        /* Pre-epoch millisecond floor division (portable across POSIX and Windows). */
        proven_time_t t_pre = 0;
        int pre_off = 0;
        proven_datetime_t pre_dt = {0};
        proven_time_t pre_as_utc = 0;
        PROVEN_TEST_ASSERT(proven_time_rfc3339_parse(sv("1969-12-31T23:59:59.500Z"), &t_pre, NULL) == PROVEN_OK &&
                           proven_time_to_local_datetime(t_pre, &pre_dt, &pre_off) == PROVEN_OK &&
                           pre_dt.ms == 500 &&
                           proven_time_from_datetime(&pre_dt, &pre_as_utc) == PROVEN_OK &&
                           pre_as_utc == t_pre + (proven_time_t)pre_off * 60 * S,
                           "pre-epoch timestamp keeps ms=500 and matches UTC plus offset", "");

#if !defined(_WIN32) && !defined(_WIN64)
        const char *orig_tz = getenv("TZ");
        char saved_tz[256];
        bool had_tz = (orig_tz != NULL);
        if (had_tz) {
            size_t n = strlen(orig_tz);
            if (n >= sizeof saved_tz) n = sizeof saved_tz - 1;
            memcpy(saved_tz, orig_tz, n);
            saved_tz[n] = '\0';
        }

        /* UTC */
        setenv("TZ", "UTC", 1); tzset();
        PROVEN_TEST_ASSERT(proven_time_local_offset_min(0, &off) == PROVEN_OK && off == 0, "UTC offset is 0", "");

        /* Asia/Seoul (+09:00, no DST) */
        setenv("TZ", "Asia/Seoul", 1); tzset();
        proven_time_t t_kst = 0;
        PROVEN_TEST_ASSERT(proven_time_rfc3339_parse(sv("2026-01-15T12:00:00Z"), &t_kst, NULL) == PROVEN_OK, "parse KST test instant", "");
        PROVEN_TEST_ASSERT(proven_time_to_local_datetime(t_kst, &ldt, &off) == PROVEN_OK &&
                           off == 540 && ldt.year == 2026 && ldt.month == 1 && ldt.day == 15 &&
                           ldt.hour == 21 && ldt.min == 0 && ldt.sec == 0,
                           "Asia/Seoul is +540 (21:00)", "");

        /* America/New_York (EST -300 in winter, EDT -240 in summer, plus DST transition boundaries) */
        setenv("TZ", "America/New_York", 1); tzset();
        proven_time_t t_win = 0, t_sum = 0, t_sp0 = 0, t_sp1 = 0, t_fa0 = 0, t_fa1 = 0;
        PROVEN_TEST_ASSERT(proven_time_rfc3339_parse(sv("2026-01-15T12:00:00Z"), &t_win, NULL) == PROVEN_OK &&
                           proven_time_rfc3339_parse(sv("2026-07-15T12:00:00Z"), &t_sum, NULL) == PROVEN_OK &&
                           proven_time_rfc3339_parse(sv("2026-03-08T06:59:59Z"), &t_sp0, NULL) == PROVEN_OK &&
                           proven_time_rfc3339_parse(sv("2026-03-08T07:00:00Z"), &t_sp1, NULL) == PROVEN_OK &&
                           proven_time_rfc3339_parse(sv("2026-11-01T05:59:59Z"), &t_fa0, NULL) == PROVEN_OK &&
                           proven_time_rfc3339_parse(sv("2026-11-01T06:00:00Z"), &t_fa1, NULL) == PROVEN_OK,
                           "parse New York instants", "");
        PROVEN_TEST_ASSERT(proven_time_to_local_datetime(t_win, &ldt, &off) == PROVEN_OK &&
                           off == -300 && ldt.hour == 7 && ldt.min == 0 && ldt.day == 15,
                           "America/New_York winter is EST (-300, 07:00)", "");
        PROVEN_TEST_ASSERT(proven_time_to_local_datetime(t_sum, &ldt, &off) == PROVEN_OK &&
                           off == -240 && ldt.hour == 8 && ldt.min == 0 && ldt.day == 15,
                           "America/New_York summer is EDT (-240, 08:00)", "");
        PROVEN_TEST_ASSERT(proven_time_local_offset_min(t_sp0, &off) == PROVEN_OK && off == -300 &&
                           proven_time_local_offset_min(t_sp1, &off) == PROVEN_OK && off == -240,
                           "America/New_York spring-forward boundary switches -300 to -240", "");
        PROVEN_TEST_ASSERT(proven_time_local_offset_min(t_fa0, &off) == PROVEN_OK && off == -240 &&
                           proven_time_local_offset_min(t_fa1, &off) == PROVEN_OK && off == -300,
                           "America/New_York fall-back boundary switches -240 to -300", "");
        PROVEN_TEST_ASSERT(proven_time_to_local_datetime(t_pre, &ldt, &off) == PROVEN_OK &&
                           off == -300 && ldt.year == 1969 && ldt.month == 12 && ldt.day == 31 &&
                           ldt.hour == 18 && ldt.min == 59 && ldt.sec == 59 && ldt.ms == 500,
                           "pre-epoch negative timestamp floor-divides ms cleanly", "");

        if (had_tz) setenv("TZ", saved_tz, 1);
        else unsetenv("TZ");
        tzset();
#endif
        (void)dt;
    }

    PROVEN_TEST_PASS("dates, sums, local time zone and RFC 3339 answer exactly or refuse.");
    return 0;
}
