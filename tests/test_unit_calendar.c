/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven/calendar.h"
#include "proven_test.h"
#include <string.h>

/*
 * RFC-0065's calendars. Every day each answers for is turned into a date and back, with its neighbours; a
 * digest of 1900 to 2200 holds what was compared with ICU, the Hong Kong Observatory's tables, KASI's months
 * and Ho Ngoc Duc's (the maintainers' private check), and published dates are written out here.
 */

static const struct { const proven_calendar_t *c; proven_u64 digest; } all[] = {
    { &proven_calendar_gregorian, 0x1868e9be72f5b8beull },
    { &proven_calendar_julian, 0x7d8717f0f9777d5eull },
    { &proven_calendar_buddhist, 0x654621d1f669e834ull },
    { &proven_calendar_roc, 0x25d3fadf67ac7724ull },
    { &proven_calendar_japanese, 0xe43fa5c5d6c1566full },
    { &proven_calendar_indian, 0xd97382274131b287ull },
    { &proven_calendar_persian, 0x6ccc17f48da8b5dfull },
    { &proven_calendar_hebrew, 0x4dcb7898705502ebull },
    { &proven_calendar_ethiopic, 0xcf00257b735ce0f2ull },
    { &proven_calendar_coptic, 0x99b5d33214433ed2ull },
    { &proven_calendar_islamic_civil, 0xb999804ae46a5534ull },
    { &proven_calendar_islamic_umalqura, 0x21114ba322e3b81aull },
    { &proven_calendar_islamic_mabims, 0x80dece16319b4b69ull },
    { &proven_calendar_chinese, 0x77219f3ae8353753ull },
    { &proven_calendar_dangi, 0x73758892c54ef09aull },
    { &proven_calendar_vietnamese, 0xc8abdcd2415b01cdull },
};

static proven_u64 mix(proven_u64 h, proven_i32 v) {
    for (int i = 0; i < 4; ++i) { h ^= (proven_u32)v >> (8 * i) & 255u; h *= 0x100000001b3ull; }
    return h;
}
static proven_i32 gregorian(int y, int m, int d) {
    const proven_calendar_date_t t = { .year = y, .month = (proven_u8)m, .day = (proven_u8)d };
    proven_i32 day = 0;
    PROVEN_TEST_ASSERT(proven_calendar_day(&proven_calendar_gregorian, &t, &day) == PROVEN_OK, "a Gregorian date", "");
    return day;
}
/* The calendar's date of a Gregorian one: year, the number its month is called by, whether that is added, day. */
static bool is(const proven_calendar_t *c, int y, int m, int d, int yy, int number, bool leap, int dd) {
    proven_calendar_date_t t;
    return proven_calendar_date(c, gregorian(y, m, d), &t) == PROVEN_OK && t.year == yy && t.number == number && t.leap == leap && t.day == dd;
}

int main(void) {
    PROVEN_TEST_SUITE("calendars", "RFC-0065: sixteen calendars, every day of each, published dates, and what they refuse.",
        "Inspect locale/src/calendar*.c: the calendar the failing check names.");
    PROVEN_TEST_SECTION("every day", "Each date follows the one before, and turns back into its day; a digest of 1900 to 2200.", "new_year, months and days of the calendar.");
    for (proven_size_t i = 0; i < sizeof all / sizeof all[0]; ++i) {
        const proven_calendar_t *c = all[i].c;
        proven_calendar_date_t was = { 0 }, t;
        proven_u64 h = 0xcbf29ce484222325ull;
        bool first = true, ok = true;
        /* All of the years that hold a table; of the long ones every day of 1900 to 2200 and each end. */
        for (proven_i32 day = c->first_day; ok && day <= c->last_day; ++day) {
            const bool brief = c->last_day - c->first_day < 400000;
            if (!brief && day == c->first_day + 4000 && day < 2414000) { day = 2414000; first = true; }
            if (!brief && day == 2526000 && c->last_day - 4000 > day) { day = c->last_day - 4000; first = true; }
            if (day < c->first_day || day > c->last_day) continue;
            proven_i32 back = 0;
            int n = 0, months = 0;
            ok = proven_calendar_date(c, day, &t) == PROVEN_OK && proven_calendar_day(c, &t, &back) == PROVEN_OK && back == day &&
                 proven_calendar_days_in_month(c, t.year, t.month, &n) == PROVEN_OK && t.day >= 1 && t.day <= n &&
                 proven_calendar_months_in_year(c, t.year, &months) == PROVEN_OK && t.months == months && t.month >= 1 && t.month <= months;
            if (ok && !first) {
                if (t.day != 1) ok = t.day == was.day + 1 && t.month == was.month && t.year == was.year;
                else if (t.month != 1) ok = t.month == was.month + 1 && t.year == was.year;
                else ok = t.year == was.year + 1 && was.month == was.months;
            }
            if (ok && t.month == 1 && t.day == 1) {       /* its months make up its year */
                proven_i32 sum = 0;
                for (int m = 1; m <= months; ++m) { ok = ok && proven_calendar_days_in_month(c, t.year, m, &n) == PROVEN_OK; sum += n; }
                ok = ok && sum == c->new_year(c, t.year + 1) - c->new_year(c, t.year);
            }
            if (day >= 2415021 && day <= 2524958) {
                h = mix(mix(mix(mix(h, day), t.year), t.month * 64 + t.day), t.number * 2 + t.leap);
                h = mix(mix(h, t.months), t.era * 100000 + t.era_year);
            }
            was = t;
            first = false;
        }
        if (!ok || h != all[i].digest) PROVEN_TEST_INFO("{}: digest {:#x}, last {} {} {}", PROVEN_ARG(c->id), PROVEN_ARG(h), PROVEN_ARG(was.year), PROVEN_ARG(was.month), PROVEN_ARG(was.day));
        PROVEN_TEST_ASSERT(ok, "its days follow one another", "");
        PROVEN_TEST_ASSERT(h == all[i].digest, "its dates are those compared", "");
        PROVEN_TEST_ASSERT(proven_calendar_date(c, c->first_day - 1, &t) == PROVEN_ERR_OUT_OF_BOUNDS && proven_calendar_date(c, c->last_day + 1, &t) == PROVEN_ERR_OUT_OF_BOUNDS &&
                           proven_calendar_date(c, INT32_MIN, &t) == PROVEN_ERR_OUT_OF_BOUNDS && proven_calendar_date(c, INT32_MAX, &t) == PROVEN_ERR_OUT_OF_BOUNDS, "and it has no answer beyond", "");
    }

    PROVEN_TEST_SECTION("published dates", "Announcements, holidays and leap months.", "The calendar of the failing line.");
    PROVEN_TEST_ASSERT(gregorian(1970, 1, 1) == PROVEN_CALENDAR_UNIX_DAY && gregorian(2000, 1, 1) == 2451545 && gregorian(1, 1, 1) == 1721426, "day numbers", "");
    PROVEN_TEST_ASSERT(proven_calendar_weekday(gregorian(1970, 1, 1)) == 4 && proven_calendar_weekday(gregorian(2026, 11, 29)) == 0 && proven_calendar_weekday(gregorian(2026, 12, 5)) == 6 &&
                       proven_calendar_weekday(0) == 1 && proven_calendar_weekday(-1) == 0 && proven_calendar_weekday(-8) == 0 && proven_calendar_weekday(INT32_MIN) == 6 && proven_calendar_weekday(INT32_MAX) == 2, "weekdays", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_julian, 1582, 10, 15, 1582, 10, false, 5) && is(&proven_calendar_julian, 2026, 1, 14, 2026, 1, false, 1), "Julian: 1582, and the old new year", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_persian, 2024, 3, 20, 1403, 1, false, 1) && is(&proven_calendar_persian, 2025, 3, 20, 1403, 12, false, 30) && is(&proven_calendar_persian, 2025, 3, 21, 1404, 1, false, 1), "Persian: Nowruz", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_persian, 2124, 3, 20, 1503, 1, false, 1) && is(&proven_calendar_persian, 2125, 3, 20, 1503, 12, false, 30), "where the 33-year cycle is a day late", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_islamic_umalqura, 2024, 7, 7, 1446, 1, false, 1) && is(&proven_calendar_islamic_umalqura, 2025, 3, 1, 1446, 9, false, 1) && is(&proven_calendar_islamic_umalqura, 2025, 3, 30, 1446, 10, false, 1), "Umm al-Qura: 1446, Ramadan, Eid", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_islamic_umalqura, 2174, 11, 25, 1600, 12, false, 30), "to its last day", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_islamic_mabims, 2026, 2, 19, 1447, 9, false, 1), "MABIMS: Ramadan 1447", "");
    {
        static const proven_u8 leap[] = { 2, 5, 7, 10, 13, 16, 18, 21, 24, 26, 29 };
        proven_size_t k = 0;
        for (int y = 1; y <= 30; ++y) {
            int n = 0;
            PROVEN_TEST_ASSERT(proven_calendar_days_in_month(&proven_calendar_islamic_civil, y, 12, &n) == PROVEN_OK, "a month", "");
            const bool is_leap = k < sizeof leap && leap[k] == y;
            k += is_leap;
            PROVEN_TEST_ASSERT(n == (is_leap ? 30 : 29), "tabular Hijri: the eleven leap years", "");
        }
    }
    PROVEN_TEST_ASSERT(is(&proven_calendar_hebrew, 2024, 10, 3, 5785, 1, false, 1) && is(&proven_calendar_hebrew, 2025, 9, 23, 5786, 1, false, 1) && is(&proven_calendar_hebrew, 2025, 4, 13, 5785, 8, false, 15), "Hebrew: new years, Passover", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_hebrew, 2024, 2, 10, 5784, 6, true, 1) && is(&proven_calendar_hebrew, 2024, 3, 24, 5784, 7, false, 14) && is(&proven_calendar_hebrew, 2025, 3, 14, 5785, 7, false, 14), "Adar I of a leap year, and Purim in Adar", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_ethiopic, 2023, 9, 12, 2016, 1, false, 1) && is(&proven_calendar_ethiopic, 2025, 9, 11, 2018, 1, false, 1) && is(&proven_calendar_ethiopic, 2025, 9, 10, 2017, 13, true, 5), "Ethiopian: new years, the 13th month", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_coptic, 2025, 9, 11, 1742, 1, false, 1), "Coptic: Nayrouz", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_indian, 2026, 8, 15, 1948, 5, false, 24) && is(&proven_calendar_indian, 2024, 3, 21, 1946, 1, false, 1) && is(&proven_calendar_indian, 2025, 3, 22, 1947, 1, false, 1), "Indian: as the Gazette writes it", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_buddhist, 2026, 12, 1, 2569, 12, false, 1) && is(&proven_calendar_roc, 1912, 1, 1, 1, 1, false, 1) && is(&proven_calendar_roc, 2026, 12, 1, 115, 12, false, 1), "Thai and Minguo", "");
    {
        static const struct { int y, m, d, era, year; } e[] = { { 1873, 1, 1, 0, 6 }, { 1912, 7, 29, 0, 45 }, { 1912, 7, 30, 1, 1 }, { 1926, 12, 24, 1, 15 }, { 1926, 12, 25, 2, 1 }, { 1989, 1, 7, 2, 64 }, { 1989, 1, 8, 3, 1 }, { 2019, 4, 30, 3, 31 }, { 2019, 5, 1, 4, 1 }, { 2026, 12, 1, 4, 8 } };
        for (int i = 0; i < 10; ++i) {
            proven_calendar_date_t t;
            PROVEN_TEST_ASSERT(proven_calendar_date(&proven_calendar_japanese, gregorian(e[i].y, e[i].m, e[i].d), &t) == PROVEN_OK && t.era == e[i].era && t.era_year == e[i].year && t.year == e[i].y, "Japanese: the eras' ends", "");
        }
    }
    PROVEN_TEST_ASSERT(is(&proven_calendar_chinese, 2025, 1, 29, 2025, 1, false, 1) && is(&proven_calendar_chinese, 2025, 7, 25, 2025, 6, true, 1) && is(&proven_calendar_chinese, 2033, 12, 22, 2033, 11, true, 1), "Chinese: new year, leap 6 of 2025, leap 11 of 2033", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_chinese, 1917, 3, 23, 1917, 2, true, 1) && is(&proven_calendar_chinese, 1922, 6, 25, 1922, 5, true, 1) && is(&proven_calendar_chinese, 1906, 4, 23, 1906, 3, false, 30), "the years Beijing's own meridian decided", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_dangi, 2017, 6, 24, 2017, 5, true, 1) && is(&proven_calendar_chinese, 2017, 6, 24, 2017, 6, false, 1) && is(&proven_calendar_dangi, 2025, 10, 6, 2025, 8, false, 15), "Korean: leap 5 of 2017, where China has none; Chuseok", "");
    PROVEN_TEST_ASSERT(is(&proven_calendar_vietnamese, 2007, 2, 17, 2007, 1, false, 1) && is(&proven_calendar_chinese, 2007, 2, 18, 2007, 1, false, 1) && is(&proven_calendar_vietnamese, 1968, 1, 29, 1968, 1, false, 1), "Vietnamese: Tet a day before China's; 1968", "");

    PROVEN_TEST_SECTION("refusals", "Dates that do not exist, years without an answer, NULL, a calendar that contradicts itself.", "proven_calendar_day and _date.");
    {
        static const struct { const proven_calendar_t *c; int y, m, d; proven_err_t e; } no[] = {
            { &proven_calendar_gregorian, 2025, 2, 29, PROVEN_ERR_INVALID_ARG }, { &proven_calendar_gregorian, 1900, 2, 29, PROVEN_ERR_INVALID_ARG }, { &proven_calendar_gregorian, 2025, 13, 1, PROVEN_ERR_INVALID_ARG },
            { &proven_calendar_gregorian, 2025, 0, 1, PROVEN_ERR_INVALID_ARG }, { &proven_calendar_gregorian, 2025, 4, 31, PROVEN_ERR_INVALID_ARG }, { &proven_calendar_gregorian, 2025, 1, 0, PROVEN_ERR_INVALID_ARG },
            { &proven_calendar_gregorian, 0, 1, 1, PROVEN_ERR_OUT_OF_BOUNDS }, { &proven_calendar_gregorian, 10000, 1, 1, PROVEN_ERR_OUT_OF_BOUNDS }, { &proven_calendar_gregorian, INT32_MAX, 1, 1, PROVEN_ERR_OUT_OF_BOUNDS },
            { &proven_calendar_gregorian, INT32_MIN, 1, 1, PROVEN_ERR_OUT_OF_BOUNDS }, { &proven_calendar_hebrew, 5785, 13, 1, PROVEN_ERR_INVALID_ARG }, { &proven_calendar_hebrew, 5784, 14, 1, PROVEN_ERR_INVALID_ARG },
            { &proven_calendar_coptic, 1742, 13, 6, PROVEN_ERR_INVALID_ARG }, { &proven_calendar_chinese, 2026, 13, 1, PROVEN_ERR_INVALID_ARG }, { &proven_calendar_chinese, 2201, 1, 1, PROVEN_ERR_OUT_OF_BOUNDS },
            { &proven_calendar_chinese, 2200, 12, 29, PROVEN_ERR_OUT_OF_BOUNDS }, { &proven_calendar_vietnamese, 1967, 11, 1, PROVEN_ERR_OUT_OF_BOUNDS }, { &proven_calendar_persian, 1634, 1, 1, PROVEN_ERR_OUT_OF_BOUNDS },
            { &proven_calendar_islamic_umalqura, 1601, 1, 1, PROVEN_ERR_OUT_OF_BOUNDS }, { &proven_calendar_roc, 0, 12, 31, PROVEN_ERR_OUT_OF_BOUNDS }, { &proven_calendar_buddhist, 2483, 1, 1, PROVEN_ERR_OUT_OF_BOUNDS },
        };
        for (proven_size_t i = 0; i < sizeof no / sizeof no[0]; ++i) {
            const proven_calendar_date_t t = { .year = no[i].y, .month = (proven_u8)no[i].m, .day = (proven_u8)no[i].d };
            proven_i32 day = 77;
            PROVEN_TEST_ASSERT(proven_calendar_day(no[i].c, &t, &day) == no[i].e && day == 77, "no such date", "");
        }
        proven_calendar_date_t t;
        proven_i32 day;
        int n;
        const proven_calendar_date_t good = { .year = 2025, .month = 1, .day = 1 };
        PROVEN_TEST_ASSERT(proven_calendar_date(NULL, 0, &t) == PROVEN_ERR_INVALID_ARG && proven_calendar_date(&proven_calendar_gregorian, 2451545, NULL) == PROVEN_ERR_INVALID_ARG &&
                           proven_calendar_day(NULL, &good, &day) == PROVEN_ERR_INVALID_ARG && proven_calendar_day(&proven_calendar_gregorian, NULL, &day) == PROVEN_ERR_INVALID_ARG &&
                           proven_calendar_day(&proven_calendar_gregorian, &good, NULL) == PROVEN_ERR_INVALID_ARG && proven_calendar_months_in_year(NULL, 1, &n) == PROVEN_ERR_INVALID_ARG &&
                           proven_calendar_months_in_year(&proven_calendar_gregorian, 1, NULL) == PROVEN_ERR_INVALID_ARG && proven_calendar_days_in_month(&proven_calendar_gregorian, 2025, 1, NULL) == PROVEN_ERR_INVALID_ARG &&
                           proven_calendar_days_in_month(&proven_calendar_gregorian, 2025, 13, &n) == PROVEN_ERR_INVALID_ARG && proven_calendar_days_in_month(&proven_calendar_gregorian, 2025, 257, &n) == PROVEN_ERR_INVALID_ARG &&
                           proven_calendar_days_in_month(&proven_calendar_gregorian, 2025, -255, &n) == PROVEN_ERR_INVALID_ARG && proven_calendar_date(&(proven_calendar_t){ 0 }, 0, &t) == PROVEN_ERR_INVALID_ARG, "NULL and nonsense", "");
        /* One of the program's own: Gregorian, said to end two days late. Its last days are past its last month. */
        proven_calendar_t own = proven_calendar_gregorian;
        own.last_year = 2025;
        own.last_day = gregorian(2026, 1, 2);
        PROVEN_TEST_ASSERT(proven_calendar_date(&own, gregorian(2025, 12, 31), &t) == PROVEN_OK && t.year == 2025 && t.day == 31 && proven_calendar_date(&own, gregorian(2026, 1, 1), &t) == PROVEN_ERR_INVALID_ARG, "one that contradicts itself is caught", "");
        /* Without a mean year it is found all the same, from the first year on. */
        own = proven_calendar_gregorian;
        own.first_year = 2000;
        own.first_day = gregorian(2000, 1, 1);
        own.year_days = 0;
        PROVEN_TEST_ASSERT(proven_calendar_date(&own, gregorian(2026, 12, 1), &t) == PROVEN_OK && t.year == 2026 && t.month == 12 && t.day == 1, "and one without a mean year works", "");
    }
    PROVEN_TEST_PASS("every calendar's days follow one another, agree with what is published, and end where it ends.");
    return 0;
}
