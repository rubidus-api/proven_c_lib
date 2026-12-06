/* SPDX-License-Identifier: MIT */
#include "proven_internal_calendar.h"

// --- Julian

static proven_i32 ju_new_year(const proven_calendar_t *c, proven_i32 year) { (void)c; return 1721424 + 365 * (year - 1) + cal_div(year - 1, 4); }
static proven_u8 ju_days(const proven_calendar_t *c, proven_i32 year, proven_u8 month) {
    (void)c;
    if (month == 2) return year % 4 == 0 ? 29 : 28;
    return cal_gregorian_days_(1, month);
}
const proven_calendar_t proven_calendar_julian = {
    .id = CAL_ID("julian"), .first_day = 1721424, .last_day = 5373557, .first_year = 1, .last_year = 9999, .year_days = 365250,
    .new_year = ju_new_year, .months = cal_twelve_, .days = ju_days };

// --- Indian national: 1 Chaitra is 22 March, in a Gregorian leap year the 21st

static proven_i32 in_new_year(const proven_calendar_t *c, proven_i32 year) { (void)c; return cal_gregorian_before(year + 78) + 81; }
static proven_u8 in_days(const proven_calendar_t *c, proven_i32 year, proven_u8 month) {
    (void)c;
    if (month == 1) return cal_gregorian_leap(year + 78) ? 31 : 30;
    return month <= 6 ? 31 : 30;
}
const proven_calendar_t proven_calendar_indian = {
    .id = CAL_ID("indian"), .first_day = 1749995, .last_day = 5402054, .first_year = 1, .last_year = 9999, .year_days = 365243,
    .new_year = in_new_year, .months = cal_twelve_, .days = in_days };

// --- Persian: eight leap years in each 33, but for two years: by the equinox at Tehran 1503 and 1602 begin a day
// earlier, so that they and not 1502 and 1601 are the leap years

static const proven_u8 pe_leap[8] = { 1, 5, 9, 13, 17, 22, 26, 30 };
static proven_i32 pe_new_year(const proven_calendar_t *c, proven_i32 year) {
    (void)c;
    const proven_i32 n = year - 1;
    proven_i32 leaps = n / 33 * 8;
    for (int i = 0; i < 8; ++i) if (pe_leap[i] <= n % 33) leaps++;
    return 1948320 + 365 * n + leaps - (year == 1503 || year == 1602);
}
static proven_u8 pe_days(const proven_calendar_t *c, proven_i32 year, proven_u8 month) {
    (void)c;
    if (month <= 6) return 31;
    if (month <= 11) return 30;
    if (year == 1502 || year == 1601) return 29;
    if (year == 1503 || year == 1602) return 30;
    for (int i = 0; i < 8; ++i) if (year % 33 == pe_leap[i]) return 30;
    return 29;
}
const proven_calendar_t proven_calendar_persian = {
    .id = CAL_ID("persian"), .first_day = 2378211, .last_day = 2544760, .first_year = 1178, .last_year = 1633, .year_days = 365243,
    .new_year = pe_new_year, .months = cal_twelve_, .days = pe_days };

// --- Ethiopian and Coptic: twelve months of 30 and one of 5 or 6

static proven_i32 co_new_year(const proven_calendar_t *c, proven_i32 year) { return c->epoch + 365 * (year - 1) + year / 4; }
static proven_u8 co_months(const proven_calendar_t *c, proven_i32 year) { (void)c; (void)year; return 13; }
static proven_u8 co_days(const proven_calendar_t *c, proven_i32 year, proven_u8 month) {
    (void)c;
    if (month < 13) return 30;
    return year % 4 == 3 ? 6 : 5;
}
static void co_describe(const proven_calendar_t *c, proven_i32 day, proven_calendar_date_t *d) { (void)c; (void)day; d->leap = d->month == 13; }
const proven_calendar_t proven_calendar_ethiopic = {
    .id = CAL_ID("ethiopic"), .first_day = 1724221, .last_day = 5376355, .first_year = 1, .last_year = 9999, .epoch = 1724221, .year_days = 365250,
    .new_year = co_new_year, .months = co_months, .days = co_days, .describe = co_describe };
const proven_calendar_t proven_calendar_coptic = {
    .id = CAL_ID("coptic"), .first_day = 1825030, .last_day = 5477164, .first_year = 1, .last_year = 9999, .epoch = 1825030, .year_days = 365250,
    .new_year = co_new_year, .months = co_months, .days = co_days, .describe = co_describe };
