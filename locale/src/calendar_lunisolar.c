/* SPDX-License-Identifier: MIT */
#include "proven_internal_calendar.h"
#include "calendar_lunisolar_tables.h"

/* Chinese, Korean and Vietnamese: tables of 1899 to 2201. Each answers for the days it has been compared for, and to the
 * end of 2200: China from 1901 (the Hong Kong Observatory's), Korea from 1900 (KASI's), Vietnam from 1968, when its
 * meridian was settled. */

#define LS_FIRST 1899

typedef struct { const proven_u16 *days, *year; } ls_table_t;

static int ls_leap(const proven_calendar_t *c, proven_i32 year) { return ((const ls_table_t *)c->data)->year[year - LS_FIRST] >> 6; }
static proven_i32 ls_new_year(const proven_calendar_t *c, proven_i32 year) {
    return cal_gregorian_before(year) + 20 + (((const ls_table_t *)c->data)->year[year - LS_FIRST] & 63);
}
static proven_u8 ls_months(const proven_calendar_t *c, proven_i32 year) { return ls_leap(c, year) ? 13 : 12; }
static proven_u8 ls_days(const proven_calendar_t *c, proven_i32 year, proven_u8 month) {
    return (proven_u8)(29 + (((const ls_table_t *)c->data)->days[year - LS_FIRST] >> (month - 1) & 1));
}
static void ls_describe(const proven_calendar_t *c, proven_i32 day, proven_calendar_date_t *d) {
    (void)day;
    const int leap = ls_leap(c, d->year);
    d->leap = leap != 0 && d->month == leap;
    if (leap != 0 && d->month >= leap) d->number = (proven_u8)(d->month - 1);
}
static const ls_table_t ls_cn = { ls_china_days, ls_china_year }, ls_kr = { ls_korea_days, ls_korea_year }, ls_vn = { ls_vietnam_days, ls_vietnam_year };

#define LS_CALENDAR(name, tag, table, day, year) const proven_calendar_t name = { \
    .id = CAL_ID(tag), .first_day = day, .last_day = 2524958, .first_year = year, .last_year = 2200, .year_days = 365243, .data = &table, \
    .new_year = ls_new_year, .months = ls_months, .days = ls_days, .describe = ls_describe }
LS_CALENDAR(proven_calendar_chinese, "chinese", ls_cn, 2415386, 1900);
LS_CALENDAR(proven_calendar_dangi, "dangi", ls_kr, 2415021, 1899);
LS_CALENDAR(proven_calendar_vietnamese, "vietnamese", ls_vn, 2439857, 1967);
