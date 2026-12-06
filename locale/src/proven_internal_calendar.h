/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_INTERNAL_CALENDAR_H
#define PROVEN_INTERNAL_CALENDAR_H

#include "proven/calendar.h"

#define CAL_ID(s) { .ptr = (const proven_byte_t *)(s), .size = sizeof(s) - 1 }

/* The quotient rounded down; b > 0. */
static inline proven_i32 cal_div(proven_i32 a, proven_i32 b) { return a / b - (a % b < 0); }
static inline bool cal_gregorian_leap(proven_i32 y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
/* The day before 1 January of a Gregorian year. */
static inline proven_i32 cal_gregorian_before(proven_i32 y) {
    const proven_i32 p = y - 1;
    return 1721425 + 365 * p + cal_div(p, 4) - cal_div(p, 100) + cal_div(p, 400);
}

extern proven_u8 cal_twelve_(const proven_calendar_t *c, proven_i32 year);
extern proven_u8 cal_gregorian_days_(proven_i32 year, proven_u8 month);

#endif
