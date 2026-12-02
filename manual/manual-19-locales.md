# Chapter 19: Locales

**Part V - Talking to the operating system. Prerequisites: [Chapter 2](manual-02-allocation.md) for the
allocator a locale is made with, [Chapter 18](manual-18-calendars.md) for calendars.**
**After this chapter** you can write numbers, money, dates and times as a place writes them, for several
places at once, and say where the data comes from.

This chapter covers `locale.h` and `locale_ready.h` of **proven_locale**.

## Table of contents

1. [There is no current locale](#1-there-is-no-current-locale)
2. [Ready locales](#2-ready-locales)
3. [Making one](#3-making-one)
4. [Writing](#4-writing)
5. [Other calendars](#5-other-calendars)
6. [Where the data comes from](#6-where-the-data-comes-from)

## 1. There is no current locale

C has one locale for the process: `setlocale` changes how every `printf` and `strtod` of the program
writes and reads, in code that never asked, and a server that answers a Korean and a German at once has
to switch between them under a lock. Here a place is an object, and a function whose result depends on
a place takes it - as a function that allocates takes an allocator. Nothing else changes: `{}` and the
parsers are what they were.

| Allocator | Locale |
|---|---|
| `proven_allocator_t`: where memory comes from | `proven_locale_source_t`: where locales come from |
| `proven_arena_t`: an object made from it | `proven_locale_t`: an object made from it |
| no default | no default, and no current one |

It stops at one point: an allocator changes as it is used, and a locale does not. Any number of threads
may use one, and there is nothing to lock.

## 2. Ready locales

`locale_ready.h` has an object for each of CLDR's 657 locales - `proven_locale_ko`, `proven_locale_en_GB`,
`proven_locale_zh_Hant_HK` - and a name for each language with the region it is taken to be of
(`proven_locale_ko_KR` is `proven_locale_ko`). They are `const`, need no allocation, and a program links
the languages it names: Korean and the root are about 2.4 KB.

<!-- example: manual/examples/en/ex_19_locale.c -->
```c
#include "proven/locale.h"
#include "proven/locale_ready.h"

/*
 * Several places at once, each passed to what depends on it.
 */

int main(void) {
    proven_allocator_t heap = proven_heap_allocator();
    const proven_datetime_t when = { .year = 2026, .month = 1, .day = 5, .hour = 15, .min = 4, .sec = 9 };

    /* Ready ones: no allocation, and two in one line. */
    proven_println("{} / {}", PROVEN_ARG_MONEY(&proven_locale_fr, 199950, "EUR"), PROVEN_ARG_DATE(&proven_locale_ko, &when, PROVEN_LOCALE_DATE_FULL));
    proven_println("{} / {}", PROVEN_ARG_TIME(&proven_locale_en, &when, PROVEN_LOCALE_TIME_SHORT), PROVEN_ARG_INT(&proven_locale_hi, 1234567));

    /* A made one: found in a source by its tag, with options over it, whole in one block. */
    const proven_locale_t *const mine[] = { &proven_locale_ko, &proven_locale_de, &proven_locale_en };
    const proven_locale_list_t list = { mine, 3 };
    proven_locale_source_t source = proven_locale_source_list(&list);
    const proven_locale_options_t wanted = { .tag = PROVEN_LIT("de-LI"), .hours = PROVEN_LOCALE_HOURS_12, .currency = PROVEN_LIT("CHF") };
    proven_locale_t *de = NULL;
    EXAMPLE_REQUIRE(proven_locale_create(heap, source, &wanted, &de) == PROVEN_OK, "a locale as wanted");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(de->tag, PROVEN_LIT("de")), "and who answered");
    EXAMPLE_REQUIRE(proven_locale_hours(de) == 12 && proven_locale_first_weekday(de) == 1 && proven_u8str_view_eq(proven_locale_currency(de), PROVEN_LIT("CHF")), "with the options over it");

    proven_byte_t buf[128];
    proven_size_t n = 0;
    const proven_mem_mut_t out = { .ptr = buf, .size = sizeof buf };
    EXAMPLE_REQUIRE(proven_locale_money(de, 5, PROVEN_LIT(""), PROVEN_LOCALE_MONEY_SYMBOL, out, &n) == PROVEN_OK, "five centimes: an integer of the smallest unit");
    EXAMPLE_REQUIRE(proven_locale_currency_digits(PROVEN_LIT("KRW")) == 0, "a won has nothing smaller");
    EXAMPLE_REQUIRE(proven_locale_percent(de, 0.256, 1, out, &n) == PROVEN_OK, "25,6 %");
    EXAMPLE_REQUIRE(proven_locale_date(de, &when, PROVEN_LOCALE_DATE_LONG, out, &n) == PROVEN_OK, "a date");
    EXAMPLE_REQUIRE(proven_locale_time(de, &when, PROVEN_LOCALE_TIME_SECONDS, out, &n) == PROVEN_OK, "a time");
    EXAMPLE_REQUIRE(proven_locale_datetime(de, &when, PROVEN_LOCALE_DATE_LONG, PROVEN_LOCALE_TIME_SHORT, out, &n) == PROVEN_OK, "and both");
    EXAMPLE_REQUIRE(proven_locale_date(de, &when, PROVEN_LOCALE_DATE_LONG, (proven_mem_mut_t){ .ptr = buf, .size = 4 }, &n) == PROVEN_ERR_OUT_OF_BOUNDS, "never cut");
    proven_println("{} {}", PROVEN_ARG(proven_locale_month_name(de, 1, PROVEN_LOCALE_WIDE, true)), PROVEN_ARG(proven_locale_weekday_name(de, 1, PROVEN_LOCALE_ABBREVIATED, true)));

    /* Its numbers are a numfmt, to write with and to read with. */
    const proven_numfmt_t f = proven_locale_numfmt(de);
    double v = 0;
    EXAMPLE_REQUIRE(proven_numfmt_parse_f64(&f, PROVEN_LIT("1.234,5"), NULL, &v) == PROVEN_OK && v == 1234.5, "a number read");
    proven_locale_destroy(heap, de);

    /* Another calendar, in the words of the locale's language. */
    const proven_locale_names_t *const names[] = { &proven_locale_names_hebrew };
    const proven_locale_options_t hebrew = { .tag = PROVEN_LIT("en"), .calendar = &proven_calendar_hebrew, .names = names, .name_count = 1 };
    proven_locale_t *en = NULL;
    EXAMPLE_REQUIRE(proven_locale_create(heap, proven_locale_source_all(), &hebrew, &en) == PROVEN_OK, "English over the Hebrew calendar");
    proven_println("{}", PROVEN_ARG_DATE(en, &when, PROVEN_LOCALE_DATE_LONG));
    proven_locale_destroy(heap, en);

    /* Files are read with care: what comes from outside may be anything. */
    proven_locale_file_t *file = NULL;
    EXAMPLE_REQUIRE(proven_locale_file_open(heap, proven_mem_view_from_u8(PROVEN_LIT("not locales")), &file) == PROVEN_ERR_INVALID_FORMAT, "bytes that are not");
    const proven_locale_chain_t either = { proven_locale_source_file(file), source };
    EXAMPLE_REQUIRE(proven_locale_create(heap, proven_locale_source_chain(&either), &wanted, &de) == PROVEN_OK, "the next source answers");
    proven_locale_destroy(heap, de);
    proven_locale_file_close(heap, file);
    return EXAMPLE_OK();
}
```

## 3. Making one

`proven_locale_create` finds a locale in a source by its tag, lays the caller's options over it and copies
all of it into one block of the caller's allocator. The object then depends on nothing: the source may go.

| | |
|---|---|
| `proven_locale_source_list(&list)` | The ready locales a program names. |
| `proven_locale_source_all()` | All of them: links about 370 KB. |
| `proven_locale_source_file(file)` | Those of a file (section 6). |
| `proven_locale_source_chain(&pair)` | One source, and what it does not have from another. |
| `proven_locale_create(alloc, source, &options, &l)` | `NOT_FOUND`; `INVALID_ARG` for a tag or an option that is not one; `UNSUPPORTED`; `NOMEM`. |
| `proven_locale_destroy(alloc, l)` | With the allocator it was made with. |

- **A tag** may be in any case and with `_`. Without its script it is the one it usually has: `zh-TW` is
  `zh-Hant-TW`.
- **A parent answers** for a locale that is not there - `de-LI` by `de` - and `l->tag` says who did. With
  `exact` that is `NOT_FOUND`. A locale of another language or script never answers.
- **Options**: `number` (a `proven_numfmt_t`), `hours`, `first_weekday`, `currency`, `calendar`. The tag's
  own `-u-` part is heeded too: `ar-EG-u-nu-latn-hc-h23`. An option goes before it.

Wrong - a locale taken from the environment, deep in the program:

```text
const char *tag = getenv("LANG");      /* wrong: the answer to one user depends on who started the server */
```

Correct - the program decides at its edge (a request's header, a setting) and passes the object on.

## 4. Writing

| Function | What it writes |
|---|---|
| `proven_locale_date(l, &t, style, out, &n)` | A date: `FULL`, `LONG`, `MEDIUM`, `SHORT`, and parts of one. |
| `proven_locale_time(l, &t, style, out, &n)` | A time of day, by the place's clock or the one asked for. |
| `proven_locale_datetime(l, &t, date, time, out, &n)` | Both, as the place puts them together. |
| `proven_locale_money(l, minor, code, style, out, &n)` | Money: an integer of the currency's smallest unit, never a double. |
| `proven_locale_percent(l, v, decimals, out, &n)` | 0.25 is 25%. |
| `proven_locale_numfmt(l)` | Its numbers, for `proven_numfmt_*` ([Chapter 8](manual-08-fmt-scan.md)): writing and reading. |
| `proven_locale_month_name`, `_weekday_name` | Names by themselves; `alone` where they do not stand in a date. |
| `proven_locale_first_weekday`, `_hours`, `_currency`, `_currency_digits` | What the place does. |

All refuse rather than cut: `OUT_OF_BOUNDS`, and then nothing in `out` is to be used. In a line of text an
argument carries its place: `PROVEN_ARG_MONEY`, `PROVEN_ARG_DATE`, `PROVEN_ARG_TIME`, `PROVEN_ARG_INT`
(`proven_locale_money_render`, `_date_render`, `_time_render`, `_int_render` under them).

**What is written is for people.** CLDR changes its forms twice a year: do not parse it, and do not compare
it in a test. Spaces in it may be no-break ones, and Arabic and Hebrew forms hold marks of direction.
Reading is for numbers only; a date that a program is to read is [RFC 3339's](manual-05-hosted-services.md).

## 5. Other calendars

A locale names the calendar its dates are in, Gregorian unless an option or the tag (`-u-ca-`) says
another. Its months and eras in every language are a table for each calendar, `proven_locale_names_hebrew`
and the rest: name those you show, and the factory takes what it needs. Without them eras are not written,
and months that are not the Gregorian ones are `UNSUPPORTED` where a name would stand.

Leap months, Hebrew numerals, Chinese days and the first year of a Japanese era are written as their
readers write them. Of a Chinese or Korean date the year is the year itself, where CLDR's shorter forms
have the year of the cycle of sixty.

## 6. Where the data comes from

The tables are CLDR's (`PROVEN_LOCALE_CLDR_VERSION`), made by `scripts/generate_locale_data.py`, which can
also write them as a file. `proven_locale_file_open(alloc, bytes, &file)` reads one, so a newer CLDR does
not need a new program. All of it is checked when it is opened - the file may come from anywhere - and
copied into one block: `INVALID_FORMAT`, `UNSUPPORTED` for a later format, `NOMEM`;
`proven_locale_file_close` frees it, and locales made from it stay.

Every locale's dates, times, numbers, percents and money were compared with ICU on the data of the same
CLDR: about 134,000 texts of 628 locales, and 141,000 dates of eleven calendars. They differ where ICU's
built-in data is not CLDR's published one (25 locales' money, the clock of two) and where a pattern has a
known mistake.

**Not here:** plurals and messages, sorting, names of currencies and time zones, dates read.
