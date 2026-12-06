/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_CALENDAR_H
#define PROVEN_CALENDAR_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/u8str.h"

/**
 * @file calendar.h
 * @brief Calendars as objects that are passed (RFC-0065): a day, and the date it has in one of them.
 *
 * A day is a number that all calendars share: its Julian day number (JDN), an integer that grows by one
 * a day. 1 January 1970 (Gregorian) is 2440588. A calendar turns one into a date and back; to go from
 * one calendar to another is to go through the day. The weekday belongs to the day and is the same in
 * all of them.
 *
 * - **Nothing assumes twelve months.** A year of the Hebrew, Coptic, Ethiopian and East Asian calendars may
 *   have thirteen, and the added one may stand in the middle. A date says how many its year has and which it is.
 * - **A calendar that has no answer says so**, with PROVEN_ERR_OUT_OF_BOUNDS. It does not answer with another's.
 * - A day begins at midnight here, also in calendars whose day begins at sunset.
 *
 * Every calendar is a `const` object of its own, so a program links those it names. There is no state, and
 * nothing allocates. Freestanding too.
 */

/** @brief The Julian day number of 1 January 1970. */
#define PROVEN_CALENDAR_UNIX_DAY 2440588

/** @brief A date in some calendar. Only `year`, `month` and `day` are read when one is turned into a day. */
typedef struct {
    proven_i32 year;       /**< the year's number; for `japanese`, the Gregorian year */
    proven_u8 month;       /**< the month's place in its year: 1 to `months` */
    proven_u8 day;         /**< 1 to 31 */
    proven_u8 months;      /**< how many months this year has: 12 or 13 */
    proven_u8 number;      /**< the number the month is called by: `month`, but a leap month has the one before it
                                (East Asian), and Hebrew counts from Tishri with the added Adar as 6 and Adar as 7 */
    bool leap;             /**< the month is the added one */
    proven_u8 era;         /**< 0; `japanese`: 0 Meiji, 1 Taisho, 2 Showa, 3 Heisei, 4 Reiwa */
    proven_i32 era_year;   /**< the year within the era; `year` where there are none */
} proven_calendar_date_t;

typedef struct proven_calendar proven_calendar_t;

/** @brief A calendar: what it is made of. A program can make its own. */
struct proven_calendar {
    proven_u8str_view_t id;                /**< "gregory", "hebrew" ...: BCP 47's names where it has one */
    proven_i32 first_day, last_day;        /**< the days it answers for */
    proven_i32 first_year, last_year;      /**< the years those lie in */
    proven_i32 epoch;                      /**< the calendar's own; with `year_days`, where to begin to look for a year */
    proven_u32 year_days;                  /**< the mean year in 1/1000 days */
    const void *data;                      /**< the calendar's own */
    /** The first day of a year from first_year to last_year + 1. */
    proven_i32 (*new_year)(const proven_calendar_t *c, proven_i32 year);
    proven_u8 (*months)(const proven_calendar_t *c, proven_i32 year);
    proven_u8 (*days)(const proven_calendar_t *c, proven_i32 year, proven_u8 month);
    /** Fill in number, leap, era and era_year; NULL: none of them is special. */
    void (*describe)(const proven_calendar_t *c, proven_i32 day, proven_calendar_date_t *date);
};

/** @brief The Gregorian calendar, before 1582 too (proleptic): years 1 to 9999. */
extern const proven_calendar_t proven_calendar_gregorian;
/** @brief The Julian calendar: years 1 to 9999. */
extern const proven_calendar_t proven_calendar_julian;
/** @brief The Thai calendar, Buddhist Era: from 1 January 2484 (1941), when its new year became January's. */
extern const proven_calendar_t proven_calendar_buddhist;
/** @brief Minguo: year 1 is 1912; no days before it. */
extern const proven_calendar_t proven_calendar_roc;
/** @brief The Japanese calendar, from 1 January 1873, when it became Gregorian: an era and a year within it. */
extern const proven_calendar_t proven_calendar_japanese;
/** @brief The Indian national calendar, Saka era: years 1 to 9999. */
extern const proven_calendar_t proven_calendar_indian;
/** @brief The Persian (Solar Hijri) calendar, 1178 to 1633 (1799 to 2255): its 33-year cycle, and the two years in
 *         which the equinox leaves it. Past 2100 the new years of 2124, 2157 and 2223 hang on minutes. */
extern const proven_calendar_t proven_calendar_persian;
/** @brief The Hebrew calendar: years 1 to 9999. */
extern const proven_calendar_t proven_calendar_hebrew;
/** @brief The Ethiopian calendar (Amete Mihret): years 1 to 9999, of thirteen months. */
extern const proven_calendar_t proven_calendar_ethiopic;
/** @brief The Coptic calendar (Anno Martyrum): years 1 to 9999, of thirteen months. */
extern const proven_calendar_t proven_calendar_coptic;
/** @brief The Hijri calendar by the tabular rule (civil): years 1 to 9999. A month of it may begin a day or two
 *         from where a country announced it. */
extern const proven_calendar_t proven_calendar_islamic_civil;
/** @brief The Hijri calendar Saudi Arabia publishes, Umm al-Qura: 1300 to 1600 (1882 to 2174). */
extern const proven_calendar_t proven_calendar_islamic_umalqura;
/** @brief The Hijri calendar of Malaysia, Indonesia, Brunei and Singapore by their criteria of 2021 (MABIMS):
 *         1443 to 1626 (2021 to 2199). What is announced can differ by a day. */
extern const proven_calendar_t proven_calendar_islamic_mabims;
/** @brief The Chinese lunisolar calendar: the days of 1901 to 2200, a year named by the Gregorian one it begins in.
 *         To 2100 it is the Hong Kong Observatory's; after that a month may begin a day off where the new moon falls
 *         near midnight. */
extern const proven_calendar_t proven_calendar_chinese;
/** @brief The Korean one: the days of 1900 to 2200, to 2050 KASI's. */
extern const proven_calendar_t proven_calendar_dangi;
/** @brief The Vietnamese one: the days of 1968, when its meridian was settled, to 2200. */
extern const proven_calendar_t proven_calendar_vietnamese;

/**
 * @brief The date a day has.
 * @return PROVEN_ERR_OUT_OF_BOUNDS for a day the calendar does not answer for; PROVEN_ERR_INVALID_ARG.
 */
[[nodiscard]]
proven_err_t proven_calendar_date(const proven_calendar_t *c, proven_i32 day, proven_calendar_date_t *out);

/**
 * @brief The day a date has: of `date`, only year, month and day.
 * @return PROVEN_ERR_INVALID_ARG for a date that does not exist (a 13th month of a year of twelve, 30 February);
 *         PROVEN_ERR_OUT_OF_BOUNDS for a year the calendar does not answer for.
 */
[[nodiscard]]
proven_err_t proven_calendar_day(const proven_calendar_t *c, const proven_calendar_date_t *date, proven_i32 *out);

/** @brief How many months a year has. PROVEN_ERR_OUT_OF_BOUNDS, PROVEN_ERR_INVALID_ARG. */
[[nodiscard]]
proven_err_t proven_calendar_months_in_year(const proven_calendar_t *c, proven_i32 year, int *out);

/** @brief How many days a month has. PROVEN_ERR_OUT_OF_BOUNDS for the year, PROVEN_ERR_INVALID_ARG for the month. */
[[nodiscard]]
proven_err_t proven_calendar_days_in_month(const proven_calendar_t *c, proven_i32 year, int month, int *out);

/** @brief A day's weekday: 0 Sunday to 6 Saturday, as proven_datetime_t has it. */
[[nodiscard]]
int proven_calendar_weekday(proven_i32 day);

#endif /* PROVEN_CALENDAR_H */
