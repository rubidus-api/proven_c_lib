# Chapter 18: Calendars

**Part V - Talking to the operating system. Prerequisites: [Chapter 5](manual-05-hosted-services.md) for
`proven_datetime_t`.**
**After this chapter** you can say what date a day has in any of sixteen calendars, go from one to
another, lay out a month of any of them, and say where each stops answering.

This chapter covers `calendar.h`, the first header of **proven_locale** (`locale/`). It is pure
computation, with no state and no allocation, and is part of the [freestanding](manual-freestanding.md)
subset.

## Table of contents

1. [A day, and the dates it has](#1-a-day-and-the-dates-it-has)
2. [The calendars](#2-the-calendars)
3. [What not to assume](#3-what-not-to-assume)
4. [A calendar of your own](#4-a-calendar-of-your-own)

## 1. A day, and the dates it has

A day is a number: its *Julian day number*, an integer that grows by one a day and that every
calendar shares. A calendar is an object that turns the number into a date and a date into the
number. To go from one calendar to another is to go through the day.

There is no current calendar, as there is no current locale: the call takes the calendar, and two
calls side by side may take two.

```c
proven_calendar_date_t d;
proven_err_t err = proven_calendar_date(&proven_calendar_hebrew, 2451545, &d);      /* 1 January 2000 */
```

| Function | What it does | Returns, and errors |
|---|---|---|
| `proven_calendar_date(c, day, &date)` | The date a day has. | `OUT_OF_BOUNDS`: the calendar has no answer for that day. |
| `proven_calendar_day(c, &date, &day)` | The day a date has; of the date only `year`, `month` and `day` are read. | `INVALID_ARG`: no such date. `OUT_OF_BOUNDS`: a year it does not answer for. |
| `proven_calendar_months_in_year(c, year, &n)` | 12 or 13. | As above. |
| `proven_calendar_days_in_month(c, year, month, &n)` | How long a month is. | As above. |
| `proven_calendar_weekday(day)` | 0 Sunday to 6 Saturday. It is the day's, the same in every calendar. | `int`. |

1 January 1970 is `PROVEN_CALENDAR_UNIX_DAY`: the day of a time of `proven_time_now`'s is that plus
its whole days, after the caller has added its offset from UTC.

A date says more than its year, month and day:

```text
typedef struct {
    proven_i32 year;       /* the year's number; for japanese, the Gregorian year */
    proven_u8 month;       /* the month's place in its year: 1 to `months` */
    proven_u8 day;
    proven_u8 months;      /* how many months this year has */
    proven_u8 number;      /* the number the month is called by */
    bool leap;             /* the month is the added one */
    proven_u8 era;         /* japanese: 0 Meiji, 1 Taisho, 2 Showa, 3 Heisei, 4 Reiwa */
    proven_i32 era_year;   /* the year within the era; `year` where there are none */
} proven_calendar_date_t;
```

`month` is a place and `number` a name. In the Korean year 2025 the seventh place is the leap sixth
month (`number` 6, `leap`), and the eighth month stands at the ninth place. In a Hebrew leap year the
sixth place is Adar I (6, `leap`) and the seventh Adar (7); in a plain year Adar stands at the sixth
place and is called 7 too.

<!-- example: manual/examples/en/ex_18_calendar.c -->
```c
#include "proven/calendar.h"

/*
 * One day, and the dates it has in calendars that are passed to the call.
 */

static void show(const proven_calendar_t *calendar, proven_i32 day) {
    proven_calendar_date_t d;
    proven_err_t err = proven_calendar_date(calendar, day, &d);
    if (err != PROVEN_OK) { proven_println("{:<18} -", PROVEN_ARG(calendar->id)); return; }     /* it has no answer for this day, and says so */
    proven_println("{:<18} {}-{}{}-{}", PROVEN_ARG(calendar->id), PROVEN_ARG(d.year), PROVEN_ARG(d.number), PROVEN_ARG(d.leap ? "+" : ""), PROVEN_ARG(d.day));
}

int main(void) {
    /* A day is a number all calendars share. */
    proven_datetime_t now = proven_time_now_datetime();
    const proven_calendar_date_t today = { .year = now.year, .month = now.month, .day = now.day };
    proven_i32 day = 0;
    EXAMPLE_REQUIRE(proven_calendar_day(&proven_calendar_gregorian, &today, &day) == PROVEN_OK, "today has a number");
    EXAMPLE_REQUIRE(proven_calendar_weekday(day) == now.weekday, "and the weekday is the number's");

    const proven_calendar_t *const shown[] = {
        &proven_calendar_gregorian, &proven_calendar_dangi, &proven_calendar_hebrew,
        &proven_calendar_islamic_umalqura, &proven_calendar_persian, &proven_calendar_japanese,
    };
    for (proven_size_t i = 0; i < sizeof shown / sizeof shown[0]; i++) show(shown[i], day);

    /* A date of one calendar in another: through the day. 2025 has a leap sixth month, so the eighth is the ninth. */
    const proven_calendar_date_t chuseok = { .year = 2025, .month = 9, .day = 15 };
    int months = 0, days = 0;
    EXAMPLE_REQUIRE(proven_calendar_months_in_year(&proven_calendar_dangi, 2025, &months) == PROVEN_OK && months == 13, "a year of thirteen months");
    EXAMPLE_REQUIRE(proven_calendar_days_in_month(&proven_calendar_dangi, 2025, 9, &days) == PROVEN_OK && days >= 29, "its ninth place, the eighth month");
    proven_calendar_date_t d;
    EXAMPLE_REQUIRE(proven_calendar_day(&proven_calendar_dangi, &chuseok, &day) == PROVEN_OK &&
                    proven_calendar_date(&proven_calendar_gregorian, day, &d) == PROVEN_OK && d.year == 2025 && d.month == 10 && d.day == 6, "Chuseok 2025 is 6 October");
    EXAMPLE_REQUIRE(proven_calendar_date(&proven_calendar_dangi, day, &d) == PROVEN_OK && d.month == 9 && d.number == 8 && !d.leap, "the 8th month at the 9th place");

    /* What does not exist, and what is not known, are errors. */
    const proven_calendar_date_t no = { .year = 2025, .month = 2, .day = 29 };
    EXAMPLE_REQUIRE(proven_calendar_day(&proven_calendar_gregorian, &no, &day) == PROVEN_ERR_INVALID_ARG, "no such day");
    EXAMPLE_REQUIRE(proven_calendar_date(&proven_calendar_islamic_mabims, 2415021, &d) == PROVEN_ERR_OUT_OF_BOUNDS, "1900 is before its table");
    return EXAMPLE_OK();
}
```

## 2. The calendars

Each is a `const` object, and a program links those it names.

| Object | What it is | Answers for |
|---|---|---|
| `proven_calendar_gregorian` | Gregorian, before 1582 too | years 1 to 9999 |
| `proven_calendar_julian` | Julian | years 1 to 9999 |
| `proven_calendar_buddhist` | Thai, Buddhist Era | from 1 January 1941 |
| `proven_calendar_roc` | Minguo | from 1912 |
| `proven_calendar_japanese` | Japanese: the Gregorian year, and an era and its year | from 1873 |
| `proven_calendar_indian` | Indian national, Saka | years 1 to 9999 |
| `proven_calendar_persian` | Persian | 1178 to 1633 (1799 to 2255) |
| `proven_calendar_hebrew` | Hebrew | years 1 to 9999 |
| `proven_calendar_ethiopic` | Ethiopian, 13 months | years 1 to 9999 |
| `proven_calendar_coptic` | Coptic, 13 months | years 1 to 9999 |
| `proven_calendar_islamic_civil` | Hijri by the tabular rule | years 1 to 9999 |
| `proven_calendar_islamic_umalqura` | Hijri as Saudi Arabia publishes it | 1300 to 1600 (1882 to 2174) |
| `proven_calendar_islamic_mabims` | Hijri of Malaysia, Indonesia, Brunei and Singapore | 1443 to 1626 (2021 to 2199) |
| `proven_calendar_chinese` | Chinese lunisolar | the days of 1901 to 2200 |
| `proven_calendar_dangi` | Korean lunisolar | the days of 1900 to 2200 |
| `proven_calendar_vietnamese` | Vietnamese lunisolar | the days of 1968 to 2200 |

How they were checked: every day from 1900 to 2200 was compared with ICU (the arithmetic calendars and
Umm al-Qura: no difference), the Chinese with the Hong Kong Observatory's tables of 1901 to 2100, the
Korean with KASI's months of 1900 to 2050 and the Vietnamese with Ho Ngoc Duc's tables from 1968: no
difference, but for one Vietnamese month of 2054, whose new moon falls at midnight.

What no calculation settles:

- **Hijri.** Where a month begins by sighting, what is announced can differ from any table by a day or
  two. There are three reckonings here because they are three calendars, not three spellings.
- **East Asian, far ahead.** Where a new moon falls within minutes of midnight, the day depends on how
  the Earth's rotation will have slowed. Past the published tables a month may begin a day off.
- **Persian, past 2100.** The new years of 2124, 2157 and 2223 hang on minutes about noon at Tehran.

## 3. What not to assume

- **That a year has twelve months.** Ask, or read `months`.
- **That the added month is the last.** Only the Coptic and Ethiopian one is.
- **That a date can be written for every day.** A calendar that has no answer says `OUT_OF_BOUNDS`; it
  does not answer with another calendar's date. What to show then is the program's choice.
- **That a day begins at midnight.** It does here. A Hebrew or Hijri date that is to change at sunset is
  the next day's, from sunset on: add one to the number.

Wrong - the month's place taken for its name:

```text
proven_println("month {}", PROVEN_ARG(d.month));     /* wrong: in a leap year 9 for the eighth month */
```

Correct - `d.number`, and `d.leap` beside it.

## 4. A calendar of your own

`proven_calendar_t` is a plain struct: the days it answers for, and three functions - the first day of a
year, how many months it has, and how long a month is. The turning of days into dates, the checks and
the bounds are the library's, for yours as for its own; one that contradicts itself (months that do not
make up the year) is `INVALID_ARG` where it shows. `year_days`, the mean length of a year in thousandths
of a day, says where to begin to look; 0 looks from the first year on.
