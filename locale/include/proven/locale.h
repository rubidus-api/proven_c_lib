/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_LOCALE_H
#define PROVEN_LOCALE_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"
#include "proven/allocator.h"
#include "proven/u8str.h"
#include "proven/numfmt.h"
#include "proven/time.h"
#include "proven/fmt.h"
#include "proven/calendar.h"

/**
 * @file locale.h
 * @brief A place's way of writing, as an object that is passed (RFC-0065).
 *
 * A function whose result depends on a place takes the place. There is no current locale and no default
 * one: two may be alive at once, in any threads and in one line of text. A locale does not change after
 * it is made, so threads share one without a lock.
 *
 * - **Ready ones** (locale_ready.h): `const` objects, one for each locale of CLDR, linked when named. No
 *   allocation, freestanding too.
 * - **Made ones**: proven_locale_create finds one in a source by its tag, lays the caller's options over
 *   it, and copies all of it into one block. What it was made from may then go.
 *
 * What is written is for people: CLDR changes its forms twice a year, so nothing is to parse or compare it.
 * Writing refuses rather than truncates: PROVEN_ERR_OUT_OF_BOUNDS when `out` is too small, and then nothing
 * in it is to be used.
 */

typedef struct proven_locale proven_locale_t;

/** @brief A locale. `tag` says which; the rest is the library's. */
struct proven_locale {
    proven_u8str_view_t tag;               /**< "ko-KR" */
    const proven_locale_t *parent;         /**< where what is not here is looked for; NULL: nowhere */
    const proven_calendar_t *calendar;     /**< what its dates are written in */
    const proven_u8 *ids;
    const proven_u16 *at;
    const proven_byte_t *text;
    proven_u32 count, size;
};

// -------------------------------------------------------------
// Sources and the factory
// -------------------------------------------------------------

/** @brief Where locales come from, as an allocator is where memory comes from. A program can write its own. */
typedef struct {
    void *ctx;
    /** The locale of exactly this tag ("zh-Hant-TW", in that case), or NULL. It is the source's. */
    const proven_locale_t *(*find)(void *ctx, proven_u8str_view_t tag);
} proven_locale_source_t;

/** @brief The locales a program names. The list is the caller's and stays. */
typedef struct {
    const proven_locale_t *const *locales;
    proven_size_t count;
} proven_locale_list_t;
[[nodiscard]]
proven_locale_source_t proven_locale_source_list(const proven_locale_list_t *list);

/** @brief Every locale of CLDR. It links all their data, about 370 KB. */
[[nodiscard]]
proven_locale_source_t proven_locale_source_all(void);

/** @brief One source, and what it does not have from another. The pair is the caller's and stays. */
typedef struct {
    proven_locale_source_t first, second;
} proven_locale_chain_t;
[[nodiscard]]
proven_locale_source_t proven_locale_source_chain(const proven_locale_chain_t *chain);

/** @brief Locales from a file, as scripts/generate_locale_data.py writes it: a newer CLDR without a new program. */
typedef struct proven_locale_file proven_locale_file_t;

/**
 * @brief Read a file's bytes. All of it is checked, so it may come from anywhere; all that is needed is copied
 *        into one block of `alloc`'s, and `bytes` may go.
 * @return PROVEN_ERR_INVALID_FORMAT; PROVEN_ERR_UNSUPPORTED for a later format; PROVEN_ERR_NOMEM.
 */
[[nodiscard]]
proven_err_t proven_locale_file_open(proven_allocator_t alloc, proven_mem_view_t bytes, proven_locale_file_t **out);
void proven_locale_file_close(proven_allocator_t alloc, proven_locale_file_t *file);
/** @brief Its locales, until it is closed. One made from them stays. */
[[nodiscard]]
proven_locale_source_t proven_locale_source_file(const proven_locale_file_t *file);

/** @brief A calendar's own words in every language: its months, eras and forms of dates. A program names those of
 *         the calendars it shows; a made locale takes what it needs of them. */
typedef struct {
    proven_u8str_view_t calendar;
    const proven_locale_t *const *names;
    proven_size_t count;
} proven_locale_names_t;

extern const proven_locale_names_t proven_locale_names_buddhist, proven_locale_names_chinese, proven_locale_names_coptic,
    proven_locale_names_dangi, proven_locale_names_ethiopic, proven_locale_names_hebrew, proven_locale_names_indian,
    proven_locale_names_islamic, proven_locale_names_japanese, proven_locale_names_persian, proven_locale_names_roc;

typedef enum {
    PROVEN_LOCALE_HOURS_DEFAULT = 0,       /**< as the place does */
    PROVEN_LOCALE_HOURS_12 = 12,
    PROVEN_LOCALE_HOURS_24 = 24
} proven_locale_hours_t;

/** @brief Zero-initialise it and set what applies; what is not set is as the place does. */
typedef struct {
    proven_u8str_view_t tag;               /**< "ko", "de-AT", "ar-EG-u-nu-latn-hc-h23"; `_` is taken for `-`, and any case */
    bool exact;                            /**< false: de-LI may be answered by de */
    const proven_numfmt_t *number;         /**< another way to write numbers */
    proven_locale_hours_t hours;
    int first_weekday;                     /**< 1 Monday to 7 Sunday; 0: as the place does */
    proven_u8str_view_t currency;          /**< "EUR" */
    const proven_calendar_t *calendar;
    /** Calendars a `-u-ca-` of the tag may name, by their id. */
    const proven_calendar_t *const *calendars;
    proven_size_t calendar_count;
    /** The words of calendars; those of the one it is made with are taken. Without them its eras are not written,
     *  and its months, if they are not the Gregorian ones, as numbers only. */
    const proven_locale_names_t *const *names;
    proven_size_t name_count;
} proven_locale_options_t;

/**
 * @brief Make a locale. `(*out)->tag` says what answered.
 *
 * A tag without its script is the one it usually has (zh-TW is zh-Hant-TW). One that is not there is
 * answered by its parent (de-LI by de), unless `exact`; never by a locale of another language or script.
 * Of the tag's `-u-` part nu (latn), hc, fw, cu and ca are taken, and others are passed over. An option
 * goes before the tag.
 * @return PROVEN_ERR_NOT_FOUND; PROVEN_ERR_INVALID_ARG for a tag that is not one, or an option that is not;
 *         PROVEN_ERR_UNSUPPORTED for a `-u-nu-` or `-u-ca-` that cannot be had; PROVEN_ERR_NOMEM.
 */
[[nodiscard]]
proven_err_t proven_locale_create(proven_allocator_t alloc, proven_locale_source_t source, const proven_locale_options_t *options, proven_locale_t **out);

/** @brief Free one that proven_locale_create made, with the allocator it was made with. NULL is accepted. */
void proven_locale_destroy(proven_allocator_t alloc, proven_locale_t *locale);

// -------------------------------------------------------------
// Numbers and money
// -------------------------------------------------------------

/** @brief Its way of writing numbers: give it to proven_numfmt_*. It points into the locale. */
[[nodiscard]]
proven_numfmt_t proven_locale_numfmt(const proven_locale_t *l);

/** @brief `v` as a percentage: 0.25 is 25%, with `decimals` digits (0 to 340) after the mark. */
[[nodiscard]]
proven_err_t proven_locale_percent(const proven_locale_t *l, double v, int decimals, proven_mem_mut_t out, proven_size_t *written);

typedef enum {
    PROVEN_LOCALE_MONEY_SYMBOL = 0,        /**< with the currency's symbol, the minus before it all */
    PROVEN_LOCALE_MONEY_ACCOUNTING,        /**< a negative amount as accounts have it: often in parentheses */
    PROVEN_LOCALE_MONEY_CODE               /**< with the code: EUR */
} proven_locale_money_style_t;

/**
 * @brief An amount of money: `minor` of the currency's smallest unit - won, cents - never a double.
 * @param code  ISO 4217, three capital letters; empty: the place's own.
 */
[[nodiscard]]
proven_err_t proven_locale_money(const proven_locale_t *l, proven_i64 minor, proven_u8str_view_t code, proven_locale_money_style_t style, proven_mem_mut_t out, proven_size_t *written);

/** @brief How many digits a currency's smallest unit is below one: 2 for EUR, 0 for KRW, 3 for KWD. */
[[nodiscard]]
int proven_locale_currency_digits(proven_u8str_view_t code);

/** @brief The place's currency, "XXX" where there is none. */
[[nodiscard]]
proven_u8str_view_t proven_locale_currency(const proven_locale_t *l);

// -------------------------------------------------------------
// Dates and times
// -------------------------------------------------------------

typedef enum {
    PROVEN_LOCALE_DATE_FULL = 0,           /**< Tuesday, December 1, 2026 */
    PROVEN_LOCALE_DATE_LONG,               /**< December 1, 2026 */
    PROVEN_LOCALE_DATE_MEDIUM,             /**< Dec 1, 2026 */
    PROVEN_LOCALE_DATE_SHORT,              /**< 12/1/26 */
    PROVEN_LOCALE_DATE_YEAR_MONTH,         /**< December 2026 */
    PROVEN_LOCALE_DATE_YEAR_MONTH_SHORT,   /**< Dec 2026 */
    PROVEN_LOCALE_DATE_MONTH_DAY,          /**< December 1 */
    PROVEN_LOCALE_DATE_MONTH_DAY_SHORT,    /**< Dec 1 */
    PROVEN_LOCALE_DATE_NUMBERS             /**< 12/1/2026 */
} proven_locale_date_style_t;

typedef enum {
    PROVEN_LOCALE_TIME_SHORT = 0,          /**< 3:04 PM */
    PROVEN_LOCALE_TIME_SECONDS             /**< 3:04:05 PM */
} proven_locale_time_style_t;

/**
 * @brief A date, in the locale's calendar. Of `t`, a Gregorian date, year, month and day are read.
 * @return PROVEN_ERR_INVALID_ARG for no such date; PROVEN_ERR_OUT_OF_BOUNDS for a day its calendar does not
 *         answer for, or too little room; PROVEN_ERR_UNSUPPORTED for a calendar whose months it has no names of.
 */
[[nodiscard]]
proven_err_t proven_locale_date(const proven_locale_t *l, const proven_datetime_t *t, proven_locale_date_style_t style, proven_mem_mut_t out, proven_size_t *written);

/** @brief A time of day. Of `t`, hour, minute and second are read. */
[[nodiscard]]
proven_err_t proven_locale_time(const proven_locale_t *l, const proven_datetime_t *t, proven_locale_time_style_t style, proven_mem_mut_t out, proven_size_t *written);

/** @brief Both, as the place puts them together. `date` is FULL, LONG, MEDIUM or SHORT. */
[[nodiscard]]
proven_err_t proven_locale_datetime(const proven_locale_t *l, const proven_datetime_t *t, proven_locale_date_style_t date, proven_locale_time_style_t time, proven_mem_mut_t out, proven_size_t *written);

typedef enum { PROVEN_LOCALE_WIDE = 0, PROVEN_LOCALE_ABBREVIATED, PROVEN_LOCALE_NARROW } proven_locale_width_t;

/** @brief A Gregorian month's name, 1 to 12; `alone`: as it stands by itself (Russian January is other within a date).
 *         Empty for a month that is not one. */
[[nodiscard]]
proven_u8str_view_t proven_locale_month_name(const proven_locale_t *l, int month, proven_locale_width_t width, bool alone);
/** @brief A weekday's, 0 Sunday to 6 Saturday. */
[[nodiscard]]
proven_u8str_view_t proven_locale_weekday_name(const proven_locale_t *l, int weekday, proven_locale_width_t width, bool alone);
/** @brief The day its weeks begin with: 0 Sunday to 6 Saturday. */
[[nodiscard]]
int proven_locale_first_weekday(const proven_locale_t *l);
/** @brief 12 or 24: how it writes the time of day. */
[[nodiscard]]
int proven_locale_hours(const proven_locale_t *l);

// -------------------------------------------------------------
// Plurals (RFC-0066)
// -------------------------------------------------------------

/** @brief The forms a word takes by number, as CLDR names them. A language has `OTHER` and some of the rest. */
typedef enum {
    PROVEN_LOCALE_PLURAL_ZERO = 0,
    PROVEN_LOCALE_PLURAL_ONE,
    PROVEN_LOCALE_PLURAL_TWO,
    PROVEN_LOCALE_PLURAL_FEW,
    PROVEN_LOCALE_PLURAL_MANY,
    PROVEN_LOCALE_PLURAL_OTHER
} proven_locale_plural_t;

/**
 * @brief Which form a number takes: "1 file", "2 files"; with `ordinal`, "1st", "2nd".
 *
 * The number is given as it is written, in ASCII: "1", "-2", "1.50", "1.2e6". What is shown counts: in
 * English 1 is ONE and 1.0 is OTHER. At most 18 digits on each side of the point.
 * @return PROVEN_ERR_INVALID_ARG for text that is not such a number; PROVEN_ERR_UNSUPPORTED for a locale
 *         without plural rules (from a file of format 1).
 */
[[nodiscard]]
proven_err_t proven_locale_plural(const proven_locale_t *l, proven_u8str_view_t number, bool ordinal, proven_locale_plural_t *out);

/** @brief The form of a whole number; OTHER for a locale without rules. */
[[nodiscard]]
proven_locale_plural_t proven_locale_plural_int(const proven_locale_t *l, proven_i64 n, bool ordinal);

/** @brief The form of a range, "1-3 days", from the forms of its ends; OTHER for a pair CLDR does not list. */
[[nodiscard]]
proven_locale_plural_t proven_locale_plural_range(const proven_locale_t *l, proven_locale_plural_t start, proven_locale_plural_t end);

/** @brief Which forms the language has: bit k for form k. OTHER's is always set. */
[[nodiscard]]
unsigned proven_locale_plural_forms(const proven_locale_t *l, bool ordinal);

// -------------------------------------------------------------
// Lists and relative times
// -------------------------------------------------------------

typedef enum {
    PROVEN_LOCALE_LIST_AND = 0,            /**< A, B, and C */
    PROVEN_LOCALE_LIST_OR,                 /**< A, B, or C */
    PROVEN_LOCALE_LIST_UNIT                /**< 3 feet, 7 inches */
} proven_locale_list_kind_t;

/** @brief Items joined as the place joins them. `width` is WIDE (long), ABBREVIATED (short) or NARROW. */
[[nodiscard]]
proven_err_t proven_locale_list(const proven_locale_t *l, proven_locale_list_kind_t kind, proven_locale_width_t width,
                                const proven_u8str_view_t *items, proven_size_t n, proven_mem_mut_t out, proven_size_t *written);

typedef enum {
    PROVEN_LOCALE_UNIT_YEAR = 0, PROVEN_LOCALE_UNIT_QUARTER, PROVEN_LOCALE_UNIT_MONTH, PROVEN_LOCALE_UNIT_WEEK,
    PROVEN_LOCALE_UNIT_DAY, PROVEN_LOCALE_UNIT_HOUR, PROVEN_LOCALE_UNIT_MINUTE, PROVEN_LOCALE_UNIT_SECOND
} proven_locale_unit_t;

/**
 * @brief A time from now: -3 DAY is "3 days ago", 2 HOUR "in 2 hours". With `words`, an amount the place
 *        has a word for is written so: -1 DAY "yesterday", 0 SECOND "now". Which unit to say is the caller's.
 * @return PROVEN_ERR_UNSUPPORTED for a locale without relative times (from a file of format 1).
 */
[[nodiscard]]
proven_err_t proven_locale_relative(const proven_locale_t *l, proven_i64 amount, proven_locale_unit_t unit, bool words,
                                    proven_mem_mut_t out, proven_size_t *written);

// -------------------------------------------------------------
// Messages: ICU MessageFormat's patterns
// -------------------------------------------------------------

typedef enum {
    PROVEN_LOCALE_MSG_INT = 0,             /**< `i` */
    PROVEN_LOCALE_MSG_DEC,                 /**< `dec.digits` / 10^`dec.scale`: 150 and 2 is 1.50; scale 0 to 18 */
    PROVEN_LOCALE_MSG_TEXT,                /**< `text`, as it is */
    PROVEN_LOCALE_MSG_DATE,                /**< `date`, a Gregorian date and time */
    PROVEN_LOCALE_MSG_MONEY                /**< `money.minor` of `money.code`'s smallest unit; code empty: the place's */
} proven_locale_msg_kind_t;

/** @brief An argument of a message: by its place ({0}) when `name` is empty, else by its name. */
typedef struct {
    proven_u8str_view_t name;
    proven_locale_msg_kind_t kind;
    union {
        proven_i64 i;
        struct { proven_i64 digits; int scale; } dec;
        proven_u8str_view_t text;
        proven_datetime_t date;
        struct { proven_i64 minor; proven_u8str_view_t code; } money;
    } v;
} proven_locale_msg_arg_t;

/**
 * @brief A message from a pattern in ICU MessageFormat's form, its parts in the place's way.
 *
 *     {count, plural, =0 {No files} one {# file} other {# files}} in {folder}
 *     {n, selectordinal, one {#st} two {#nd} few {#rd} other {#th}}
 *     {who, select, female {her} male {his} other {their}}
 *     {n, number}  {n, number, integer}  {n, number, percent}  {sum, money}
 *     {d, date, short|medium|long|full}  {d, time, short|medium}
 *
 * `{x}` alone writes an argument as its kind does: a number in the place's digits, a date and time short.
 * plural's `offset:n` is taken; `#` is the number less the offset. `''` is an apostrophe, and one before
 * `{`, `}`, `#` or `|` quotes until the next. Nesting goes 8 deep. Skeletons (`::`), choice, spellout and
 * the rest are refused, not passed through.
 * @return PROVEN_ERR_INVALID_FORMAT for a pattern that is not one; PROVEN_ERR_NOT_FOUND for an argument not
 *         given; PROVEN_ERR_INVALID_ARG for one of a kind that does not fit; PROVEN_ERR_OUT_OF_BOUNDS for
 *         too little room.
 */
[[nodiscard]]
proven_err_t proven_locale_message(const proven_locale_t *l, proven_u8str_view_t pattern, const proven_locale_msg_arg_t *args, proven_size_t n,
                                   proven_mem_mut_t out, proven_size_t *written);

/** @brief Whether a pattern is well formed, for a translator's check; *error_at is where it is not. No locale needed. */
[[nodiscard]]
proven_err_t proven_locale_message_check(proven_u8str_view_t pattern, proven_size_t *error_at);

// -------------------------------------------------------------
// In a line of text: an argument carries its locale
// -------------------------------------------------------------

typedef struct { const proven_locale_t *locale; proven_i64 minor; proven_u8str_view_t code; proven_locale_money_style_t style; } proven_locale_money_arg_t;
typedef struct { const proven_locale_t *locale; const proven_datetime_t *t; proven_locale_date_style_t style; } proven_locale_date_arg_t;
typedef struct { const proven_locale_t *locale; const proven_datetime_t *t; proven_locale_time_style_t style; } proven_locale_time_arg_t;
typedef struct { const proven_locale_t *locale; proven_i64 v; } proven_locale_int_arg_t;

/** @brief Renderers for PROVEN_ARG_OF, at most 1,024 bytes. `{}` itself looks at no locale. */
[[nodiscard]] proven_err_t proven_locale_money_render(proven_fmt_sink_t out, const void *arg);
[[nodiscard]] proven_err_t proven_locale_date_render(proven_fmt_sink_t out, const void *arg);
[[nodiscard]] proven_err_t proven_locale_time_render(proven_fmt_sink_t out, const void *arg);
[[nodiscard]] proven_err_t proven_locale_int_render(proven_fmt_sink_t out, const void *arg);

/** @brief `proven_println("{} on {}", PROVEN_ARG_MONEY(fr, 1999, "EUR"), PROVEN_ARG_DATE(ko, &t, PROVEN_LOCALE_DATE_LONG))`. */
#define PROVEN_ARG_MONEY(l, minor_, code_) PROVEN_ARG_OF((&(proven_locale_money_arg_t){ .locale = (l), .minor = (minor_), .code = PROVEN_LIT(code_) }), proven_locale_money_render)
#define PROVEN_ARG_DATE(l, t_, style_) PROVEN_ARG_OF((&(proven_locale_date_arg_t){ .locale = (l), .t = (t_), .style = (style_) }), proven_locale_date_render)
#define PROVEN_ARG_TIME(l, t_, style_) PROVEN_ARG_OF((&(proven_locale_time_arg_t){ .locale = (l), .t = (t_), .style = (style_) }), proven_locale_time_render)
#define PROVEN_ARG_INT(l, v_) PROVEN_ARG_OF((&(proven_locale_int_arg_t){ .locale = (l), .v = (v_) }), proven_locale_int_render)

#endif /* PROVEN_LOCALE_H */
