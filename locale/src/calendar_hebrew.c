/* SPDX-License-Identifier: MIT */
#include "proven_internal_calendar.h"

/* Hebrew: the mean new moon in parts (1,080 to the hour) of the Metonic cycle's months, and the four
 * postponements of the new year. */

static bool he_leap(proven_i32 year) { return (7 * (proven_i64)year + 1) % 19 < 7; }

/* Days from the epoch to the new moon of Tishri, with the first postponement. */
static proven_i32 he_molad(proven_i32 year) {
    const proven_i64 months = (235 * (proven_i64)year - 234) / 19;
    proven_i64 day = months * 29 + (12084 + 13753 * months) / 25920;
    if (3 * (day + 1) % 7 < 3) day++;
    return (proven_i32)day;
}
static proven_i32 he_new_year(const proven_calendar_t *c, proven_i32 year) {
    const proven_i32 here = he_molad(year);
    const proven_i32 delay = he_molad(year + 1) - here == 356 ? 2 : year > 1 && here - he_molad(year - 1) == 382 ? 1 : 0;
    return c->epoch + here + delay;
}
static proven_u8 he_months(const proven_calendar_t *c, proven_i32 year) { (void)c; return he_leap(year) ? 13 : 12; }
static proven_u8 he_days(const proven_calendar_t *c, proven_i32 year, proven_u8 month) {
    if (he_leap(year)) {
        if (month == 6) return 30;                 /* Adar I */
        if (month > 6) month--;
    }
    if (month == 2 || month == 3) {
        const proven_i32 n = (he_new_year(c, year + 1) - he_new_year(c, year)) % 10;     /* 3, 4 or 5 of 35x and 38x */
        return month == 2 ? (n == 5 ? 30 : 29) : (n == 3 ? 29 : 30);
    }
    return month % 2 == 1 ? 30 : 29;
}
static void he_describe(const proven_calendar_t *c, proven_i32 day, proven_calendar_date_t *d) {
    (void)c; (void)day;
    d->leap = d->months == 13 && d->month == 6;
    if (d->months == 12 && d->month >= 6) d->number = (proven_u8)(d->month + 1);
}
const proven_calendar_t proven_calendar_hebrew = {
    .id = CAL_ID("hebrew"), .first_day = 347998, .last_day = 4000075, .first_year = 1, .last_year = 9999, .epoch = 347998, .year_days = 365247,
    .new_year = he_new_year, .months = he_months, .days = he_days, .describe = he_describe };
