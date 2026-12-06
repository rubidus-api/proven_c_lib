/* SPDX-License-Identifier: MIT */
#include "proven_internal_calendar.h"

/* What every calendar shares: a day to a date by finding its year and walking its months, and back. A
 * calendar supplies its new years, its months and their lengths; `year_days` is only where to look first. */

static bool cal_ok(const proven_calendar_t *c) { return c && c->new_year && c->months && c->days; }

proven_err_t proven_calendar_date(const proven_calendar_t *c, proven_i32 day, proven_calendar_date_t *out) {
    if (!cal_ok(c) || !out) return PROVEN_ERR_INVALID_ARG;
    if (day < c->first_day || day > c->last_day) return PROVEN_ERR_OUT_OF_BOUNDS;
    proven_i64 guess = c->first_year;
    if (c->year_days) guess += ((proven_i64)day - c->first_day) * 1000 / c->year_days;
    proven_i32 year = guess > c->last_year ? c->last_year : (proven_i32)guess;
    while (year > c->first_year && c->new_year(c, year) > day) year--;
    while (year < c->last_year && c->new_year(c, year + 1) <= day) year++;
    proven_i32 rest = day - c->new_year(c, year);
    const proven_u8 months = c->months(c, year);
    proven_u8 month = 1;
    while (month < months) {
        const proven_u8 n = c->days(c, year, month);
        if (rest < n) break;
        rest -= n;
        month++;
    }
    if (rest < 0 || rest >= c->days(c, year, month)) return PROVEN_ERR_INVALID_ARG;      /* a calendar that contradicts itself */
    *out = (proven_calendar_date_t){ .year = year, .month = month, .day = (proven_u8)(rest + 1), .months = months, .number = month, .era_year = year };
    if (c->describe) c->describe(c, day, out);
    return PROVEN_OK;
}

proven_err_t proven_calendar_months_in_year(const proven_calendar_t *c, proven_i32 year, int *out) {
    if (!cal_ok(c) || !out) return PROVEN_ERR_INVALID_ARG;
    if (year < c->first_year || year > c->last_year) return PROVEN_ERR_OUT_OF_BOUNDS;
    *out = c->months(c, year);
    return PROVEN_OK;
}

proven_err_t proven_calendar_days_in_month(const proven_calendar_t *c, proven_i32 year, int month, int *out) {
    int months = 0;
    const proven_err_t e = proven_calendar_months_in_year(c, year, &months);
    if (e != PROVEN_OK) return e;
    if (!out || month < 1 || month > months) return PROVEN_ERR_INVALID_ARG;
    *out = c->days(c, year, (proven_u8)month);
    return PROVEN_OK;
}

proven_err_t proven_calendar_day(const proven_calendar_t *c, const proven_calendar_date_t *date, proven_i32 *out) {
    if (!date || !out) return PROVEN_ERR_INVALID_ARG;
    int n = 0;
    const proven_err_t e = proven_calendar_days_in_month(c, date->year, date->month, &n);
    if (e != PROVEN_OK) return e;
    if (date->day < 1 || date->day > n) return PROVEN_ERR_INVALID_ARG;
    proven_i32 day = c->new_year(c, date->year);
    for (proven_u8 m = 1; m < date->month; ++m) day += c->days(c, date->year, m);
    day += date->day - 1;
    if (day < c->first_day || day > c->last_day) return PROVEN_ERR_OUT_OF_BOUNDS;
    *out = day;
    return PROVEN_OK;
}

int proven_calendar_weekday(proven_i32 day) { return (int)(((proven_i64)day % 7 + 8) % 7); }

proven_u8 cal_twelve_(const proven_calendar_t *c, proven_i32 year) { (void)c; (void)year; return 12; }

proven_u8 cal_gregorian_days_(proven_i32 year, proven_u8 month) {
    if (month == 2) return cal_gregorian_leap(year) ? 29 : 28;
    return month == 4 || month == 6 || month == 9 || month == 11 ? 30 : 31;
}

// --- Gregorian, and the calendars that are it with another year: `epoch` is the difference

static proven_i32 gr_new_year(const proven_calendar_t *c, proven_i32 year) { return cal_gregorian_before(year + c->epoch) + 1; }
static proven_u8 gr_days(const proven_calendar_t *c, proven_i32 year, proven_u8 month) { return cal_gregorian_days_(year + c->epoch, month); }

const proven_calendar_t proven_calendar_gregorian = {
    .id = CAL_ID("gregory"), .first_day = 1721426, .last_day = 5373484, .first_year = 1, .last_year = 9999, .year_days = 365243,
    .new_year = gr_new_year, .months = cal_twelve_, .days = gr_days };
const proven_calendar_t proven_calendar_buddhist = {
    .id = CAL_ID("buddhist"), .first_day = 2429996, .last_day = 5373484, .first_year = 2484, .last_year = 10542, .epoch = -543, .year_days = 365243,
    .new_year = gr_new_year, .months = cal_twelve_, .days = gr_days };
const proven_calendar_t proven_calendar_roc = {
    .id = CAL_ID("roc"), .first_day = 2419403, .last_day = 5373484, .first_year = 1, .last_year = 8088, .epoch = 1911, .year_days = 365243,
    .new_year = gr_new_year, .months = cal_twelve_, .days = gr_days };

/* Taisho 30 July 1912, Showa 25 December 1926, Heisei 8 January 1989, Reiwa 1 May 2019: the day an era
 * begins is in it. */
static void ja_describe(const proven_calendar_t *c, proven_i32 day, proven_calendar_date_t *d) {
    static const struct { proven_i32 day, year; } eras[] = { { 0, 1868 }, { 2419614, 1912 }, { 2424875, 1926 }, { 2447535, 1989 }, { 2458605, 2019 } };
    (void)c;
    proven_u8 e = 0;
    while (e + 1u < sizeof eras / sizeof eras[0] && day >= eras[e + 1].day) e++;
    d->era = e;
    d->era_year = d->year - eras[e].year + 1;
}
const proven_calendar_t proven_calendar_japanese = {
    .id = CAL_ID("japanese"), .first_day = 2405160, .last_day = 5373484, .first_year = 1873, .last_year = 9999, .year_days = 365243,
    .new_year = gr_new_year, .months = cal_twelve_, .days = gr_days, .describe = ja_describe };
