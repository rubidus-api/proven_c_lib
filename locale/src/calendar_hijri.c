/* SPDX-License-Identifier: MIT */
#include "proven_internal_calendar.h"
#include "calendar_hijri_tables.h"

// --- the tabular rule: 11 leap years in each 30, the 2nd, 5th, 7th, 10th, 13th, 16th, 18th, 21st, 24th, 26th and 29th

static proven_i32 hi_new_year(const proven_calendar_t *c, proven_i32 year) { return c->epoch + 354 * (year - 1) + (11 * year + 3) / 30; }
static proven_u8 hi_days(const proven_calendar_t *c, proven_i32 year, proven_u8 month) {
    if (month == 12) return (proven_u8)(hi_new_year(c, year + 1) - hi_new_year(c, year) - 325);
    return month % 2 == 1 ? 30 : 29;
}
const proven_calendar_t proven_calendar_islamic_civil = {
    .id = CAL_ID("islamic-civil"), .first_day = 1948440, .last_day = 5491751, .first_year = 1, .last_year = 9999, .epoch = 1948440, .year_days = 354367,
    .new_year = hi_new_year, .months = cal_twelve_, .days = hi_days };

// --- the tables

typedef struct { const proven_u16 *lengths; const proven_i8 *dev; } hi_table_t;

static proven_i32 ht_new_year(const proven_calendar_t *c, proven_i32 year) {
    if (year > c->last_year) return c->last_day + 1;
    const hi_table_t *t = c->data;
    const proven_i32 i = year - c->first_year;
    return c->epoch + 354 * i + 11 * i / 30 + t->dev[i];
}
static proven_u8 ht_days(const proven_calendar_t *c, proven_i32 year, proven_u8 month) {
    const hi_table_t *t = c->data;
    return (proven_u8)(29 + (t->lengths[year - c->first_year] >> (12 - month) & 1));
}
static const hi_table_t ht_umalqura = { hi_umalqura, hi_umalqura_dev }, ht_mabims = { hi_mabims, hi_mabims_dev };

const proven_calendar_t proven_calendar_islamic_umalqura = {
    .id = CAL_ID("islamic-umalqura"), .first_day = 2408762, .last_day = 2515426, .first_year = 1300, .last_year = 1600, .epoch = 2408762, .year_days = 354367,
    .data = &ht_umalqura, .new_year = ht_new_year, .months = cal_twelve_, .days = ht_days };
const proven_calendar_t proven_calendar_islamic_mabims = {
    .id = CAL_ID("islamic-mabims"), .first_day = 2459437, .last_day = 2524639, .first_year = 1443, .last_year = 1626, .epoch = 2459437, .year_days = 354367,
    .data = &ht_mabims, .new_year = ht_new_year, .months = cal_twelve_, .days = ht_days };
