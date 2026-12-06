/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_INTERNAL_LOCALE_H
#define PROVEN_INTERNAL_LOCALE_H

#include "proven/locale_ready.h"

#define LOC_TAG(s) { .ptr = (const proven_byte_t *)(s), .size = sizeof(s) - 1 }

/* What a locale's strings are, by number: scripts/generate_locale_data.py's order. */
enum {
    LOC_MONTHS = 0,            /* [format, stand-alone][wide, abbreviated, narrow][12] */
    LOC_DAYS = 72,             /* the same, [7] */
    LOC_AMPM = 114,            /* [wide, abbreviated, narrow][2] */
    LOC_ERAS = 120,            /* [names, abbreviated][2] */
    LOC_DATES = 124, LOC_TIMES = 128, LOC_BOTH = 132,      /* full, long, medium, short */
    LOC_FORMS = 136,           /* yMMMM yMMM MMMMd MMMd yMd Md yM Hm hm GyMMMd MMMEd yMMMEd hms Hms */
    LOC_DIGITS = 150, LOC_DECIMAL, LOC_GROUP, LOC_MINUS, LOC_PLUS, LOC_PERCENT_SIGN, LOC_PERMILLE, LOC_INF, LOC_NAN,
    LOC_NUMBER, LOC_PERCENT, LOC_MONEY, LOC_ACCOUNTING, LOC_MIN_GROUP,
    LOC_LATN_DECIMAL, LOC_LATN_GROUP, LOC_LATN_MINUS, LOC_LATN_PERCENT,
    LOC_MONEY_DECIMAL, LOC_MONEY_GROUP, LOC_PERIODS,      /* 24 names, each ended by 1; mostly empty */
    LOC_CURRENCY, LOC_FIRST_DAY, LOC_HOURS, LOC_REGION, LOC_SCRIPT, LOC_SYMBOLS,
    /* RFC-0066, fields each ended by 1. Plurals: the cardinal program, the ordinal program, ranges (start, end,
     * result: one of "zotfmx" each). Lists: [and, and short, and narrow, or ..., unit ...][start, middle, end, two].
     * Relative: [year, quarter, month, week, day, hour, minute, second][-2..2 words, future by form, past by form]. */
    LOC_PLURALS, LOC_LISTS, LOC_RELATIVE,
    LOC_COUNT,
    /* Of another calendar, in a made locale: proven_locale_names_t's. */
    LOC_X_MONTHS = 180,        /* [format, stand-alone][wide, abbreviated][14]: by number; the 14th is Adar of a leap year */
    LOC_X_ERAS = 236,          /* [names, abbreviated][5] */
    LOC_X_DATES = 246, LOC_X_LEAP = 250, LOC_X_YEARS = 252, LOC_X_ERAS_NARROW = 253, LOC_X_LEAP_NUMBER = 254,
    LOC_TOTAL = 255
};

static_assert(LOC_COUNT == LOC_X_MONTHS, "a locale's own strings end where another calendar's begin");

/* A string of a locale's, its own or the nearest parent's; empty when there is none. */
proven_u8str_view_t loc_get(const proven_locale_t *l, int id);

typedef struct { proven_byte_t *p; proven_size_t cap, n; bool over; } loc_out_t;
void loc_put(loc_out_t *o, proven_u8str_view_t v);
/* A number of at least `width` digits, in the locale's. */
void loc_put_number(loc_out_t *o, const proven_numfmt_t *f, proven_u32 v, int width);
/* The k-th field, each ended by 1, of a string; empty when there are fewer. */
proven_u8str_view_t loc_field(proven_u8str_view_t s, proven_size_t k);
/* What loc_out_t ended as: PROVEN_ERR_OUT_OF_BOUNDS if it ran over. */
proven_err_t loc_done(const loc_out_t *o, proven_size_t *written);

#endif
