/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven/locale.h"
#include "proven/locale_ready.h"
#include "proven/thread.h"
#include "proven_test.h"
#include <stdio.h>
#include <string.h>

/* RFC-0065: locales as objects. Against ICU every locale was compared outside the suite; here is a digest of
 * what they write, and the objects themselves: sources, tags, the factory, two at once. */

static proven_allocator_t g_heap;
static long g_live, g_allow = -1;
static proven_result_mem_mut_t c_alloc(void *c, proven_size_t n, proven_size_t a) {
    if (g_allow == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (g_allow > 0) g_allow--;
    proven_result_mem_mut_t r = g_heap.alloc_fn(c, n, a);
    if (r.err == PROVEN_OK) g_live++;
    return r;
}
static proven_result_mem_mut_t c_realloc(void *c, void *p, proven_size_t o, proven_size_t n, proven_size_t a) { return g_heap.realloc_fn(c, p, o, n, a); }
static void c_free(void *c, void *p) { if (p) g_live--; g_heap.free_fn(c, p); }

static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
static proven_byte_t g_buf[512];
static proven_size_t g_n;
#define OUT ((proven_mem_mut_t){ .ptr = g_buf, .size = sizeof g_buf })
static bool is(proven_err_t e, const char *want) {
    if (e == PROVEN_OK && g_n == strlen(want) && memcmp(g_buf, want, g_n) == 0) return true;
    printf("got %d \"%.*s\", not \"%s\"\n", (int)e, e == PROVEN_OK ? (int)g_n : 0, (const char *)g_buf, want);
    return false;
}
static const proven_datetime_t T = { .year = 2026, .month = 1, .day = 5, .hour = 15, .min = 4, .sec = 9 };

static bool date(const proven_locale_t *l, proven_locale_date_style_t s, const char *want) { return is(proven_locale_date(l, &T, s, OUT, &g_n), want); }
static bool money(const proven_locale_t *l, proven_i64 v, const char *code, proven_locale_money_style_t s, const char *want) { return is(proven_locale_money(l, v, sv(code), s, OUT, &g_n), want); }
static bool tagged(proven_locale_source_t src, const char *tag, bool exact, const char *want) {
    proven_locale_t *l = NULL;
    const proven_locale_options_t o = { .tag = sv(tag), .exact = exact };
    const proven_err_t e = proven_locale_create(g_heap, src, &o, &l);
    const bool ok = want ? e == PROVEN_OK && l->tag.size == strlen(want) && memcmp(l->tag.ptr, want, l->tag.size) == 0 : e != PROVEN_OK && l == NULL;
    if (!ok) printf("%s: %d %.*s\n", tag, (int)e, l ? (int)l->tag.size : 0, l ? (const char *)l->tag.ptr : "");
    proven_locale_destroy(g_heap, l);
    return ok;
}

typedef struct { const proven_locale_t *l; const char *want; int bad; } job_t;
static void write_many(void *ctx) {
    job_t *j = ctx;
    for (int i = 0; i < 4000; ++i) {
        proven_byte_t b[128];
        proven_size_t n = 0;
        if (proven_locale_datetime(j->l, &T, PROVEN_LOCALE_DATE_LONG, PROVEN_LOCALE_TIME_SHORT, (proven_mem_mut_t){ .ptr = b, .size = sizeof b }, &n) != PROVEN_OK || n != strlen(j->want) || memcmp(b, j->want, n) != 0) j->bad++;
    }
}

/* A file of locales, as scripts/generate_locale_data.py writes one; format 1 leaves out RFC-0066's strings. */
static proven_size_t file_of(proven_byte_t *f, const proven_locale_t *const *ls, int count, int format) {
    proven_size_t n = 0;
#define PUT(v, k) do { const proven_u32 x_ = (proven_u32)(v); for (int b_ = 0; b_ < (k); ++b_) f[n++] = (proven_byte_t)(x_ >> (8 * b_)); } while (0)
    memcpy(f, "PVLOCALE", 8);
    n = 8;
    PUT(format, 4); PUT(count, 4); PUT(0, 4);
    for (int i = 0; i < count; ++i) {
        const proven_locale_t *l = ls[i];
        proven_u32 keep = 0, size = l->size;
        while (keep < l->count && (format > 1 || l->ids[keep] < 177)) keep++;
        if (keep < l->count) size = l->at[keep];
        PUT(l->tag.size, 1); PUT(i == 0 ? 0xffff : i - 1, 2); PUT(keep, 2); PUT(size, 4);
        memcpy(f + n, l->tag.ptr, l->tag.size); n += l->tag.size;
        memcpy(f + n, l->ids, keep); n += keep;
        for (proven_u32 k = 0; k < keep; ++k) PUT(l->at[k], 2);
        memcpy(f + n, l->text, size); n += size;
    }
#undef PUT
    const proven_size_t body = n - 20;
    for (int b = 0; b < 4; ++b) f[16 + b] = (proven_byte_t)(body >> (8 * b));
    return n;
}

int main(void) {
    PROVEN_TEST_SUITE("locales", "RFC-0065: what a place writes, sources, tags, the factory, and several at once; RFC-0066: plurals, lists, relative times, messages.", "Inspect locale/src/locale*.c.");
    g_heap = proven_heap_allocator();
    const proven_allocator_t count = { .ctx = g_heap.ctx, .alloc_fn = c_alloc, .realloc_fn = c_realloc, .free_fn = c_free };

    PROVEN_TEST_SECTION("ready locales", "Dates, times, money and numbers of a few places.", "locale_date.c, locale_number.c.");
    PROVEN_TEST_ASSERT(date(&proven_locale_en, PROVEN_LOCALE_DATE_FULL, "Monday, January 5, 2026") && date(&proven_locale_en, PROVEN_LOCALE_DATE_SHORT, "1/5/26") &&
                       date(&proven_locale_en_GB, PROVEN_LOCALE_DATE_LONG, "5 January 2026") && date(&proven_locale_ko, PROVEN_LOCALE_DATE_FULL, "2026\xeb\x85\x84 1\xec\x9b\x94 5\xec\x9d\xbc \xec\x9b\x94\xec\x9a\x94\xec\x9d\xbc") &&
                       date(&proven_locale_de, PROVEN_LOCALE_DATE_MEDIUM, "05.01.2026") && date(&proven_locale_fr, PROVEN_LOCALE_DATE_MONTH_DAY, "5 janvier") &&
                       date(&proven_locale_ja, PROVEN_LOCALE_DATE_YEAR_MONTH, "2026\xe5\xb9\xb4""1\xe6\x9c\x88") && date(&proven_locale_haw, PROVEN_LOCALE_DATE_SHORT, "5/i/26"), "dates", "");
    PROVEN_TEST_ASSERT(is(proven_locale_time(&proven_locale_en, &T, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n), "3:04\xe2\x80\xafPM") && is(proven_locale_time(&proven_locale_de, &T, PROVEN_LOCALE_TIME_SECONDS, OUT, &g_n), "15:04:09") &&
                       is(proven_locale_time(&proven_locale_ko, &T, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n), "\xec\x98\xa4\xed\x9b\x84 3:04") &&
                       is(proven_locale_time(&proven_locale_zh_Hant, &T, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n), "\xe4\xb8\x8b\xe5\x8d\x88""3:04"), "times", "");
    {
        static const struct { int h; const char *en, *zh; } hours[] = { { 0, "12:04\xe2\x80\xaf""AM", "\xe5\x87\x8c\xe6\x99\xa8""12:04" }, { 4, "4:04\xe2\x80\xaf""AM", "\xe5\x87\x8c\xe6\x99\xa8""4:04" }, { 5, "5:04\xe2\x80\xaf""AM", "\xe6\xb8\x85\xe6\x99\xa8""5:04" },
            { 11, "11:04\xe2\x80\xaf""AM", "\xe4\xb8\x8a\xe5\x8d\x88""11:04" }, { 12, "12:04\xe2\x80\xafPM", "\xe4\xb8\xad\xe5\x8d\x88""12:04" }, { 23, "11:04\xe2\x80\xafPM", "\xe6\x99\x9a\xe4\xb8\x8a""11:04" } };
        for (int i = 0; i < 6; ++i) {
            proven_datetime_t t = T;
            t.hour = (proven_u8)hours[i].h;
            PROVEN_TEST_ASSERT(is(proven_locale_time(&proven_locale_en, &t, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n), hours[i].en) && is(proven_locale_time(&proven_locale_zh_Hant, &t, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n), hours[i].zh), "each end of the day", "");
        }
    }
    PROVEN_TEST_ASSERT(is(proven_locale_datetime(&proven_locale_en, &T, PROVEN_LOCALE_DATE_LONG, PROVEN_LOCALE_TIME_SECONDS, OUT, &g_n), "January 5, 2026 at 3:04:09\xe2\x80\xafPM"), "both", "");
    PROVEN_TEST_ASSERT(money(&proven_locale_en, 123456, "USD", PROVEN_LOCALE_MONEY_SYMBOL, "$1,234.56") && money(&proven_locale_en, -123456, "USD", PROVEN_LOCALE_MONEY_SYMBOL, "-$1,234.56") &&
                       money(&proven_locale_en, -123456, "USD", PROVEN_LOCALE_MONEY_ACCOUNTING, "($1,234.56)") && money(&proven_locale_en, 5, "CHF", PROVEN_LOCALE_MONEY_SYMBOL, "CHF\xc2\xa0""0.05") &&
                       money(&proven_locale_de, 123456, "EUR", PROVEN_LOCALE_MONEY_SYMBOL, "1.234,56\xc2\xa0\xe2\x82\xac") && money(&proven_locale_ko, 1234500, "KRW", PROVEN_LOCALE_MONEY_SYMBOL, "\xe2\x82\xa9""1,234,500") &&
                       money(&proven_locale_en, 1234567, "KWD", PROVEN_LOCALE_MONEY_CODE, "KWD\xc2\xa0""1,234.567") && money(&proven_locale_hi, 1234567890, "INR", PROVEN_LOCALE_MONEY_SYMBOL, "\xe2\x82\xb9""1,23,45,678.90") &&
                       money(&proven_locale_de_AT, 123456, "EUR", PROVEN_LOCALE_MONEY_SYMBOL, "\xe2\x82\xac\xc2\xa0""1.234,56") && money(&proven_locale_ko, 5, "", PROVEN_LOCALE_MONEY_SYMBOL, "\xe2\x82\xa9""5") &&
                       money(&proven_locale_en, INT64_MIN, "JPY", PROVEN_LOCALE_MONEY_SYMBOL, "-\xc2\xa5""9,223,372,036,854,775,808") && money(&proven_locale_es, 123456, "EUR", PROVEN_LOCALE_MONEY_SYMBOL, "1234,56\xc2\xa0\xe2\x82\xac") &&
                       money(&proven_locale_es, 1234567, "EUR", PROVEN_LOCALE_MONEY_SYMBOL, "12.345,67\xc2\xa0\xe2\x82\xac"), "money", "");
    PROVEN_TEST_ASSERT(is(proven_locale_percent(&proven_locale_en, 0.25, 0, OUT, &g_n), "25%") && is(proven_locale_percent(&proven_locale_de, -0.125, 1, OUT, &g_n), "-12,5\xc2\xa0%") && is(proven_locale_percent(&proven_locale_tr, 0.5, 0, OUT, &g_n), "%50"), "percent", "");
    {
        const proven_numfmt_t ar = proven_locale_numfmt(&proven_locale_ar_EG);
        PROVEN_TEST_ASSERT(is(proven_numfmt_f64(&ar, 1234.5, 1, OUT, &g_n), "\xd9\xa1\xd9\xac\xd9\xa2\xd9\xa3\xd9\xa4\xd9\xab\xd9\xa5"), "Arabic digits", "");
        double back = 0;
        proven_i64 whole = 0;
        PROVEN_TEST_ASSERT(proven_numfmt_parse_f64(&ar, (proven_u8str_view_t){ .ptr = g_buf, .size = g_n }, NULL, &back) == PROVEN_OK && back == 1234.5, "read back", "");
        PROVEN_TEST_ASSERT(proven_numfmt_parse_i64(&ar, sv("42"), NULL, &whole) == PROVEN_OK && whole == 42, "and ASCII's", "");
        PROVEN_TEST_ASSERT(proven_numfmt_parse_i64(&ar, sv("\xd9\xa4"), NULL, &whole) == PROVEN_OK && whole == 4 && proven_numfmt_parse_i64(&ar, sv("\xd9"), NULL, &whole) == PROVEN_ERR_INVALID_ARG, "a digit, and half of one", "");
        const proven_numfmt_t es = proven_locale_numfmt(&proven_locale_es);
        PROVEN_TEST_ASSERT(es.min_grouping == 2 && is(proven_numfmt_i64(&es, 1234, OUT, &g_n), "1234") && is(proven_numfmt_i64(&es, -12345, OUT, &g_n), "-12.345"), "at least two digits before the first separator", "");
        PROVEN_TEST_ASSERT(is(proven_numfmt_f64(&proven_numfmt_en, 1234, 0, OUT, &g_n), "1,234"), "numfmt's own are as they were", "");
    }
    PROVEN_TEST_ASSERT(memcmp(proven_locale_month_name(&proven_locale_ru, 1, PROVEN_LOCALE_WIDE, false).ptr, "\xd1\x8f\xd0\xbd\xd0\xb2\xd0\xb0\xd1\x80\xd1\x8f", 12) == 0 &&
                       memcmp(proven_locale_month_name(&proven_locale_ru, 1, PROVEN_LOCALE_WIDE, true).ptr, "\xd1\x8f\xd0\xbd\xd0\xb2\xd0\xb0\xd1\x80\xd1\x8c", 12) == 0, "Russian January, within a date and alone", "");
    PROVEN_TEST_ASSERT(proven_locale_month_name(&proven_locale_en, 0, PROVEN_LOCALE_WIDE, false).size == 0 && proven_locale_month_name(&proven_locale_en, 13, PROVEN_LOCALE_WIDE, false).size == 0 &&
                       proven_locale_month_name(&proven_locale_en, 1, (proven_locale_width_t)3, false).size == 0 && proven_locale_weekday_name(&proven_locale_en, 7, PROVEN_LOCALE_WIDE, false).size == 0 && proven_locale_weekday_name(&proven_locale_en, -1, PROVEN_LOCALE_WIDE, true).size == 0 &&
                       proven_locale_weekday_name(&proven_locale_en, 6, PROVEN_LOCALE_NARROW, true).size == 1, "names that are none", "");
    PROVEN_TEST_ASSERT(proven_locale_first_weekday(&proven_locale_en) == 0 && proven_locale_first_weekday(&proven_locale_de) == 1 && proven_locale_first_weekday(&proven_locale_ar_EG) == 6 &&
                       proven_locale_hours(&proven_locale_en) == 12 && proven_locale_hours(&proven_locale_de) == 24 && proven_locale_hours(&proven_locale_en_GB) == 24, "weeks and hours", "");
    PROVEN_TEST_ASSERT(proven_locale_currency_digits(sv("KRW")) == 0 && proven_locale_currency_digits(sv("KWD")) == 3 && proven_locale_currency_digits(sv("EUR")) == 2 && proven_locale_currency_digits((proven_u8str_view_t){ 0 }) == 2 &&
                       memcmp(proven_locale_currency(&proven_locale_de_CH).ptr, "CHF", 3) == 0, "currencies", "");

    PROVEN_TEST_SECTION("refusals", "Room, arguments, calendars without names.", "");
    for (proven_size_t room = 0; room < 23; ++room) PROVEN_TEST_ASSERT(proven_locale_date(&proven_locale_en, &T, PROVEN_LOCALE_DATE_FULL, (proven_mem_mut_t){ .ptr = g_buf, .size = room }, &g_n) == PROVEN_ERR_OUT_OF_BOUNDS, "too little room", "");
    for (proven_size_t room = 0; room < 9; ++room) PROVEN_TEST_ASSERT(proven_locale_money(&proven_locale_en, 123456, sv("USD"), PROVEN_LOCALE_MONEY_SYMBOL, (proven_mem_mut_t){ .ptr = g_buf, .size = room }, &g_n) == PROVEN_ERR_OUT_OF_BOUNDS, "for money", "");
    {
        proven_datetime_t t = T;
        t.day = 32;
        PROVEN_TEST_ASSERT(proven_locale_date(&proven_locale_en, &t, PROVEN_LOCALE_DATE_LONG, OUT, &g_n) == PROVEN_ERR_INVALID_ARG, "no such day", "");
        t = T; t.hour = 24;
        PROVEN_TEST_ASSERT(proven_locale_time(&proven_locale_en, &t, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_datetime(&proven_locale_en, &t, PROVEN_LOCALE_DATE_LONG, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n) == PROVEN_ERR_INVALID_ARG, "no such hour", "");
        PROVEN_TEST_ASSERT(proven_locale_date(NULL, &T, PROVEN_LOCALE_DATE_LONG, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_date(&proven_locale_en, NULL, PROVEN_LOCALE_DATE_LONG, OUT, &g_n) == PROVEN_ERR_INVALID_ARG &&
                           proven_locale_date(&proven_locale_en, &T, (proven_locale_date_style_t)9, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_date(&proven_locale_en, &T, PROVEN_LOCALE_DATE_LONG, OUT, NULL) == PROVEN_ERR_INVALID_ARG &&
                           proven_locale_time(&proven_locale_en, &T, (proven_locale_time_style_t)2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_datetime(&proven_locale_en, &T, PROVEN_LOCALE_DATE_NUMBERS, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n) == PROVEN_ERR_INVALID_ARG &&
                           proven_locale_money(&proven_locale_en, 1, sv("usd"), PROVEN_LOCALE_MONEY_SYMBOL, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_money(&proven_locale_en, 1, sv("US"), PROVEN_LOCALE_MONEY_SYMBOL, OUT, &g_n) == PROVEN_ERR_INVALID_ARG &&
                           proven_locale_percent(&proven_locale_en, 1, -1, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_percent(&proven_locale_en, 1, 341, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_percent(NULL, 1, 1, OUT, &g_n) == PROVEN_ERR_INVALID_ARG, "arguments", "");
        PROVEN_TEST_ASSERT(proven_locale_percent(&proven_locale_en, 1e300, 0, OUT, &g_n) == PROVEN_OK && g_n == 404 && g_buf[403] == '%', "a large one", "");
        PROVEN_TEST_ASSERT(proven_locale_percent(&proven_locale_ar_EG, 1e300, 340, (proven_mem_mut_t){ .ptr = g_buf, .size = sizeof g_buf }, &g_n) == PROVEN_ERR_OUT_OF_BOUNDS, "and one too large for the room", "");
    }

    PROVEN_TEST_SECTION("sources and tags", "A list, all, one and then the other; tags in any case, parents, scripts.", "tag_read and tag_find.");
    const proven_locale_t *const few[] = { &proven_locale_ko, &proven_locale_de, &proven_locale_zh_Hant, &proven_locale_zh };
    const proven_locale_list_t list = { few, 4 };
    const proven_locale_source_t some = proven_locale_source_list(&list), every = proven_locale_source_all();
    PROVEN_TEST_ASSERT(tagged(every, "ko", false, "ko") && tagged(every, "ko-KR", false, "ko") && tagged(every, "ko-KR", true, "ko") && tagged(every, "KO_kr", true, "ko") && tagged(every, "ko-KP", true, "ko-KP"), "Korean", "");
    PROVEN_TEST_ASSERT(tagged(every, "zh-TW", true, "zh-Hant") && tagged(every, "zh-hant-tw", true, "zh-Hant") && tagged(every, "zh-HK", true, "zh-Hant-HK") && tagged(every, "zh-CN", true, "zh") && tagged(every, "zh-Hans-SG", true, "zh-Hans-SG") && tagged(every, "zh-SG", true, "zh-Hans-SG") &&
                       tagged(every, "zh-Hans", true, "zh-Hans") && tagged(some, "zh-Hans-CN", true, "zh") && tagged(every, "ko-Kore-KR", true, "ko") && tagged(every, "en-Latn-US", true, "en") && tagged(every, "en-Cyrl", false, NULL) && tagged(every, "sr-Latn", true, "sr-Latn"), "Chinese, and scripts", "");
    PROVEN_TEST_ASSERT(tagged(every, "de-LI", true, "de-LI") && tagged(some, "de-LI", false, "de") && tagged(some, "de-LI", true, NULL) && tagged(some, "de-DE", true, "de") && tagged(some, "de-1996", false, "de") && tagged(some, "de-1996", true, NULL), "a parent answers, unless exact", "");
    PROVEN_TEST_ASSERT(tagged(some, "zh-HK", false, "zh-Hant") && tagged(some, "zh-HK", true, NULL) && tagged(some, "zh-Hant-US", false, "zh-Hant") && tagged(some, "zh-Latn", false, NULL) && tagged(some, "zh-Latn-CN", false, NULL), "a script is not given up", "");
    PROVEN_TEST_ASSERT(tagged(some, "fr", false, NULL) && tagged(every, "xx", false, NULL) && tagged(every, "xx-US", false, NULL) && tagged(every, "sr-RS", true, "sr") && tagged(every, "sr-ME", true, "sr-Latn-ME") && tagged(every, "es-419", true, "es-419") && tagged(every, "und", true, "und"), "none, and others", "");
    static const char *const bad[] = { "", "-", "k", "ko-", "-ko", "ko--KR", "ko KR", "korean", "1o", "ko-KR!", "ko-K", "ko-u", "ko-toolongsubtag", "ko-abc", "ko-a1", "x-ko", "ko-u-cu-euro", "ko-u-cu-12x" };
    for (proven_size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) PROVEN_TEST_ASSERT(tagged(every, bad[i], false, NULL), "not a tag", "");
    {
        const proven_locale_t *const plain[] = { &proven_locale_zh, &proven_locale_de };
        const proven_locale_list_t only = { plain, 2 };
        PROVEN_TEST_ASSERT(tagged(proven_locale_source_list(&only), "zh-TW", false, NULL) && tagged(proven_locale_source_list(&only), "zh-HK", false, NULL) && tagged(proven_locale_source_list(&only), "zh-SG", false, "zh") , "Traditional is nobody's where only Simplified is", "");
        char many[160] = "de";
        for (int i = 0; i < 10; ++i) strcat(many, "-variantt");
        PROVEN_TEST_ASSERT(tagged(every, many, false, NULL), "more variants than a tag has room for", "");
        char longer[300];
        memset(longer, 'a', sizeof longer);
        for (int i = 2; i < 299; i += 5) longer[i] = '-';
        longer[299] = 0;
        PROVEN_TEST_ASSERT(tagged(every, longer, false, NULL), "a long one", "");
        const proven_locale_t *const fr[] = { &proven_locale_fr };
        const proven_locale_list_t l2 = { fr, 1 };
        const proven_locale_chain_t pair = { some, proven_locale_source_list(&l2) };
        PROVEN_TEST_ASSERT(tagged(proven_locale_source_chain(&pair), "fr-CA", false, "fr") && tagged(proven_locale_source_chain(&pair), "de", false, "de") && tagged(proven_locale_source_chain(&pair), "en", false, NULL), "one and then the other", "");
    }

    PROVEN_TEST_SECTION("the factory", "Options, extensions, independence of the source, memory.", "proven_locale_create.");
    {
        proven_locale_t *l = NULL;
        proven_locale_options_t o = { .tag = sv("en-US"), .hours = PROVEN_LOCALE_HOURS_24, .first_weekday = 1, .currency = sv("EUR") };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_OK && g_live == 1 && l->parent == NULL, "one block", "");
        PROVEN_TEST_ASSERT(proven_locale_hours(l) == 24 && proven_locale_first_weekday(l) == 1 && is(proven_locale_time(l, &T, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n), "15:04") && is(proven_locale_time(l, &T, PROVEN_LOCALE_TIME_SECONDS, OUT, &g_n), "15:04:09") && money(l, 100, "", PROVEN_LOCALE_MONEY_SYMBOL, "\xe2\x82\xac""1.00") &&
                           money(l, 100, "GBP", PROVEN_LOCALE_MONEY_SYMBOL, "\xc2\xa3""1.00"), "its options", "");
        proven_locale_destroy(count, l);
        o = (proven_locale_options_t){ .tag = sv("de"), .hours = PROVEN_LOCALE_HOURS_12 };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_OK && is(proven_locale_time(l, &T, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n), "3:04\xe2\x80\xafPM"), "the other clock", "");
        proven_locale_destroy(count, l);
        o = (proven_locale_options_t){ .tag = sv("en-CA"), .number = &proven_numfmt_in };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_OK, "other numbers", "");
        proven_numfmt_t f = proven_locale_numfmt(l);
        PROVEN_TEST_ASSERT(is(proven_numfmt_i64(&f, 1234567, OUT, &g_n), "12,34,567"), "are its", "");
        proven_locale_destroy(count, l);
        o = (proven_locale_options_t){ .tag = sv("de-AT"), .number = &proven_numfmt_en, .first_weekday = 7 };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_OK && money(l, 123456, "EUR", PROVEN_LOCALE_MONEY_SYMBOL, "\xe2\x82\xac\xc2\xa0""1,234.56") && proven_locale_first_weekday(l) == 0, "money too, and Sunday", "");
        proven_locale_destroy(count, l);
        o = (proven_locale_options_t){ .tag = sv("ar-EG-u-nu-latn-fw-mon-hc-h23-cu-usd") };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_OK && proven_locale_first_weekday(l) == 1 && proven_locale_hours(l) == 24 && memcmp(proven_locale_currency(l).ptr, "USD", 3) == 0, "a tag's extension", "");
        f = proven_locale_numfmt(l);
        PROVEN_TEST_ASSERT(f.digits.size == 0 && is(proven_numfmt_f64(&f, 1234.5, 1, OUT, &g_n), "1,234.5"), "Latin digits, and their marks", "");
        PROVEN_TEST_ASSERT(proven_locale_percent(l, 0.25, 0, OUT, &g_n) == PROVEN_OK && memchr(g_buf, '%', g_n) != NULL && proven_locale_percent(&proven_locale_ar_EG, 0.25, 0, OUT, &g_n) == PROVEN_OK && memchr(g_buf, '%', g_n) == NULL, "and the percent sign", "");
        proven_locale_destroy(count, l);
        const proven_calendar_t *const cals[] = { &proven_calendar_buddhist, &proven_calendar_hebrew, &proven_calendar_islamic_umalqura };
        o = (proven_locale_options_t){ .tag = sv("en-u-ca-buddhist"), .calendars = cals, .calendar_count = 3 };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_OK && l->calendar == &proven_calendar_buddhist && date(l, PROVEN_LOCALE_DATE_LONG, "January 5, 2569"), "a calendar of the Gregorian months", "");
        proven_locale_destroy(count, l);
        o.tag = sv("en-u-ca-islamic-umalqura-hc-h23");
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_OK && l->calendar == &proven_calendar_islamic_umalqura && proven_locale_hours(l) == 24 &&
                           proven_locale_date(l, &T, PROVEN_LOCALE_DATE_LONG, OUT, &g_n) == PROVEN_ERR_UNSUPPORTED && date(l, PROVEN_LOCALE_DATE_SHORT, "7/16/47"), "one of other months: numbers only", "");
        proven_locale_destroy(count, l);
        o = (proven_locale_options_t){ .tag = sv("en"), .calendar = &proven_calendar_vietnamese };
        proven_locale_destroy(count, NULL);
        const proven_locale_options_t both = { .tag = sv("en-u-ca-coptic"), .calendar = &proven_calendar_buddhist };
        proven_locale_t *b = NULL;
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &both, &b) == PROVEN_OK && b->calendar == &proven_calendar_buddhist, "an option goes before the tag", "");
        proven_locale_destroy(count, b);
        proven_datetime_t early = { .year = 1950, .month = 1, .day = 1 };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_OK && proven_locale_date(l, &early, PROVEN_LOCALE_DATE_SHORT, OUT, &g_n) == PROVEN_ERR_OUT_OF_BOUNDS, "a day its calendar has no answer for", "");
        proven_locale_destroy(count, l);
        static const char *const unsupported[] = { "en-u-nu-thai", "en-u-ca-coptic", "en-u-ca-islamic" };
        for (int i = 0; i < 3; ++i) { o = (proven_locale_options_t){ .tag = sv(unsupported[i]), .calendars = cals, .calendar_count = 3 }; PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_ERR_UNSUPPORTED && l == NULL, "what cannot be had", ""); }
        static const char *const passed[] = { "en-u-co-phonebk", "en-t-ko", "en-u-attr-hc-h23", "en-x-anything", "en-u-hc-nonsense" };
        for (int i = 0; i < 5; ++i) { o = (proven_locale_options_t){ .tag = sv(passed[i]) }; PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_OK, "passed over", ""); proven_locale_destroy(count, l); }
        const proven_numfmt_t no_mark = { .group = sv(","), .minus = sv("-") }, odd_digits = { .decimal = sv("."), .minus = sv("-"), .digits = sv("012") };
        const proven_locale_options_t wrong[] = { { .tag = sv("en"), .first_weekday = 8 }, { .tag = sv("en"), .first_weekday = -1 }, { .tag = sv("en"), .hours = (proven_locale_hours_t)13 }, { .tag = sv("en"), .currency = sv("EURO") }, { .tag = sv("en"), .currency = sv("eur") }, { .tag = sv("en"), .number = &no_mark }, { .tag = sv("en"), .number = &odd_digits }, { .tag = sv("en"), .calendar_count = 1 }, { .tag = { 0 } } };
        for (proven_size_t i = 0; i < sizeof wrong / sizeof wrong[0]; ++i) PROVEN_TEST_ASSERT(proven_locale_create(count, every, &wrong[i], &l) == PROVEN_ERR_INVALID_ARG && l == NULL, "options that are not", "");
        o = (proven_locale_options_t){ .tag = sv("en") };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, NULL, &l) == PROVEN_ERR_INVALID_ARG && proven_locale_create(count, every, &o, NULL) == PROVEN_ERR_INVALID_ARG && proven_locale_create(count, (proven_locale_source_t){ 0 }, &o, &l) == PROVEN_ERR_INVALID_ARG && proven_locale_create((proven_allocator_t){ 0 }, every, &o, &l) == PROVEN_ERR_INVALID_ARG, "NULL", "");
        g_allow = 0;
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_ERR_NOMEM && l == NULL && g_live == 0, "no memory", "");
        g_allow = -1;
        proven_locale_destroy(count, NULL);

        /* A locale of the program's own memory, made into one, and wiped. */
        static proven_locale_t mine;
        static proven_byte_t text[4096];
        static proven_u16 at[256];
        static proven_u8 ids[256];
        mine = proven_locale_fr;
        memcpy(text, proven_locale_fr.text, proven_locale_fr.size);
        memcpy(at, proven_locale_fr.at, proven_locale_fr.count * sizeof at[0]);
        memcpy(ids, proven_locale_fr.ids, proven_locale_fr.count);
        mine.text = text; mine.at = at; mine.ids = ids;
        const proven_locale_t *const own[] = { &mine };
        const proven_locale_list_t ol = { own, 1 };
        o = (proven_locale_options_t){ .tag = sv("fr") };
        PROVEN_TEST_ASSERT(proven_locale_create(count, proven_locale_source_list(&ol), &o, &l) == PROVEN_OK, "from a source of our own", "");
        memset(text, 'X', sizeof text); memset(at, 0xff, sizeof at); memset(ids, 0, sizeof ids); memset(&mine, 0, sizeof mine);
        PROVEN_TEST_ASSERT(date(l, PROVEN_LOCALE_DATE_FULL, "lundi 5 janvier 2026") && money(l, 123456, "EUR", PROVEN_LOCALE_MONEY_SYMBOL, "1\xe2\x80\xaf""234,56\xc2\xa0\xe2\x82\xac"), "which may go: the object is whole", "");
        proven_locale_destroy(count, l);
        PROVEN_TEST_ASSERT(g_live == 0, "nothing kept", "");
    }

    PROVEN_TEST_SECTION("other calendars", "Their months, eras and forms, in the language of the locale.", "put_field, put_month; the names' files.");
    {
        static const struct { const char *tag; const proven_calendar_t *c; int y, m, d; proven_locale_date_style_t s; const char *want; } x[] = {
            { "en", &proven_calendar_hebrew, 2024, 3, 24, PROVEN_LOCALE_DATE_LONG, "14 Adar II 5784" },
            { "en", &proven_calendar_hebrew, 2025, 3, 14, PROVEN_LOCALE_DATE_LONG, "14 Adar 5785" },
            { "en", &proven_calendar_hebrew, 2024, 2, 24, PROVEN_LOCALE_DATE_LONG, "15 Adar I 5784" },
            { "he", &proven_calendar_hebrew, 2026, 1, 5, PROVEN_LOCALE_DATE_LONG, "\xd7\x98\xd7\xb4\xd7\x96 \xd7\x91\xd7\x98\xd7\x91\xd7\xaa \xd7\xaa\xd7\xa9\xd7\xa4\xd7\xb4\xd7\x95" },
            { "he", &proven_calendar_hebrew, 2026, 1, 4, PROVEN_LOCALE_DATE_LONG, "\xd7\x98\xd7\xb4\xd7\x95 \xd7\x91\xd7\x98\xd7\x91\xd7\xaa \xd7\xaa\xd7\xa9\xd7\xa4\xd7\xb4\xd7\x95" },
            { "en", &proven_calendar_islamic_umalqura, 2025, 3, 1, PROVEN_LOCALE_DATE_LONG, "Ramadan 1, 1446 AH" },
            { "en", &proven_calendar_persian, 2025, 3, 21, PROVEN_LOCALE_DATE_MEDIUM, "Farvardin 1, 1404 AP" },
            { "en", &proven_calendar_coptic, 2025, 9, 10, PROVEN_LOCALE_DATE_LONG, "Nasie 5, 1741 AM" },
            { "en", &proven_calendar_japanese, 2019, 5, 1, PROVEN_LOCALE_DATE_LONG, "May 1, 1 Reiwa" },
            { "ja", &proven_calendar_japanese, 2019, 5, 1, PROVEN_LOCALE_DATE_LONG, "\xe4\xbb\xa4\xe5\x92\x8c\xe5\x85\x83\xe5\xb9\xb4""5\xe6\x9c\x88""1\xe6\x97\xa5" },
            { "ja", &proven_calendar_japanese, 2026, 5, 1, PROVEN_LOCALE_DATE_SHORT, "R8/5/1" },
            { "en", &proven_calendar_chinese, 2025, 7, 25, PROVEN_LOCALE_DATE_LONG, "Sixth Monthbis 1, 2025(yi-si)" },
            { "ko", &proven_calendar_dangi, 2025, 7, 25, PROVEN_LOCALE_DATE_LONG, "\xec\x9d\x84\xec\x82\xac\xeb\x85\x84 \xec\x9c\xa4""6\xec\x9b\x94 1\xec\x9d\xbc" },
            { "zh", &proven_calendar_chinese, 2025, 8, 13, PROVEN_LOCALE_DATE_LONG, "2025\xe4\xb9\x99\xe5\xb7\xb3\xe5\xb9\xb4\xe9\x97\xb0\xe5\x85\xad\xe6\x9c\x88\xe4\xba\x8c\xe5\x8d\x81" },
            { "en", &proven_calendar_buddhist, 2026, 1, 5, PROVEN_LOCALE_DATE_LONG, "January 5, 2569 BE" },
            { "en", &proven_calendar_hebrew, 2025, 8, 2, PROVEN_LOCALE_DATE_MONTH_DAY, "Av 8" },
            { "he", &proven_calendar_hebrew, 2025, 9, 23, PROVEN_LOCALE_DATE_LONG, "\xd7\x90\xd7\xb3 \xd7\x91\xd7\xaa\xd7\xa9\xd7\xa8\xd7\x99 \xd7\xaa\xd7\xa9\xd7\xa4\xd7\xb4\xd7\x95" },
            { "af", &proven_calendar_hebrew, 2025, 8, 2, PROVEN_LOCALE_DATE_SHORT, "5785-11-08 AM" },
            { "zh", &proven_calendar_chinese, 2025, 8, 3, PROVEN_LOCALE_DATE_LONG, "2025\xe4\xb9\x99\xe5\xb7\xb3\xe5\xb9\xb4\xe9\x97\xb0\xe5\x85\xad\xe6\x9c\x88\xe5\x88\x9d\xe5\x8d\x81" },
        };
        const proven_locale_names_t *const names[] = { &proven_locale_names_buddhist, &proven_locale_names_chinese, &proven_locale_names_coptic, &proven_locale_names_dangi, &proven_locale_names_hebrew, &proven_locale_names_islamic, &proven_locale_names_japanese, &proven_locale_names_persian };
        for (proven_size_t i = 0; i < sizeof x / sizeof x[0]; ++i) {
            proven_locale_t *l = NULL;
            const proven_locale_options_t o = { .tag = sv(x[i].tag), .calendar = x[i].c, .names = names, .name_count = 8 };
            const proven_datetime_t t = { .year = (proven_u16)x[i].y, .month = (proven_u8)x[i].m, .day = (proven_u8)x[i].d };
            PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_OK && is(proven_locale_date(l, &t, x[i].s, OUT, &g_n), x[i].want), "a date of another calendar", "");
            proven_locale_destroy(count, l);
        }
        proven_locale_t *l = NULL;
        const proven_locale_options_t o = { .tag = sv("en"), .name_count = 1 };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &o, &l) == PROVEN_ERR_INVALID_ARG, "names that are not there", "");
        /* Chinese digits are the date's and not the time's after it. */
        const proven_locale_names_t *const cn = &proven_locale_names_chinese;
        const proven_locale_options_t oj = { .tag = sv("ja"), .calendar = &proven_calendar_chinese, .names = &cn, .name_count = 1 };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &oj, &l) == PROVEN_OK && proven_locale_datetime(l, &T, PROVEN_LOCALE_DATE_LONG, PROVEN_LOCALE_TIME_SHORT, OUT, &g_n) == PROVEN_OK && g_n > 5 && memcmp(g_buf + g_n - 5, "15:04", 5) == 0, "the time is in its own digits", "");
        proven_locale_destroy(count, l);
        proven_calendar_t like = proven_calendar_hebrew;
        like.id = sv("hebrewish");
        const proven_locale_names_t *const hn = &proven_locale_names_hebrew;
        const proven_locale_options_t ol2 = { .tag = sv("en"), .calendar = &like, .names = &hn, .name_count = 1 };
        PROVEN_TEST_ASSERT(proven_locale_create(count, every, &ol2, &l) == PROVEN_OK && proven_locale_date(l, &T, PROVEN_LOCALE_DATE_LONG, OUT, &g_n) == PROVEN_ERR_UNSUPPORTED, "another calendar's words are not its", "");
        proven_locale_destroy(count, l);
        /* Every calendar's every month in every language has a name, and each new pattern is known. */
        static const struct { const proven_calendar_t *c; const proven_locale_names_t *n; } all_of[] = { { &proven_calendar_buddhist, &proven_locale_names_buddhist }, { &proven_calendar_chinese, &proven_locale_names_chinese }, { &proven_calendar_coptic, &proven_locale_names_coptic }, { &proven_calendar_dangi, &proven_locale_names_dangi },
            { &proven_calendar_ethiopic, &proven_locale_names_ethiopic }, { &proven_calendar_hebrew, &proven_locale_names_hebrew }, { &proven_calendar_indian, &proven_locale_names_indian }, { &proven_calendar_islamic_civil, &proven_locale_names_islamic }, { &proven_calendar_japanese, &proven_locale_names_japanese }, { &proven_calendar_persian, &proven_locale_names_persian }, { &proven_calendar_roc, &proven_locale_names_roc } };
        static const proven_locale_t *const langs[] = { &proven_locale_root, &proven_locale_ko, &proven_locale_he, &proven_locale_ar_EG, &proven_locale_zh_Hant_HK, &proven_locale_haw, &proven_locale_ja, &proven_locale_fa };
        for (int c = 0; c < 11; ++c) for (int k = 0; k < 8; ++k) {
            const proven_locale_options_t oc = { .tag = langs[k]->tag, .calendar = all_of[c].c, .names = &all_of[c].n, .name_count = 1 };
            PROVEN_TEST_ASSERT(proven_locale_create(count, every, &oc, &l) == PROVEN_OK, "made", "");
            for (int m = 1; m <= 12; ++m) for (int s = 0; s <= PROVEN_LOCALE_DATE_NUMBERS; ++s) {
                const proven_datetime_t t = { .year = 2025, .month = (proven_u8)m, .day = 9 };
                PROVEN_TEST_ASSERT(proven_locale_date(l, &t, (proven_locale_date_style_t)s, OUT, &g_n) == PROVEN_OK && g_n > 0, "written", "");
            }
            proven_locale_destroy(count, l);
        }
        PROVEN_TEST_ASSERT(g_live == 0, "nothing kept", "");
    }

    PROVEN_TEST_SECTION("in a line of text", "Two places in one line.", "locale_fmt.c.");
    {
        proven_result_u8str_t line = proven_u8str_create(g_heap, 256);
        PROVEN_TEST_ASSERT(line.err == PROVEN_OK, "room", "");
        const proven_fmt_result_t r = proven_u8str_append_fmt(&line.value, "{} | {:>14} | {} | {}", PROVEN_ARG_MONEY(&proven_locale_de, 199950, "EUR"), PROVEN_ARG_DATE(&proven_locale_en, &T, PROVEN_LOCALE_DATE_MEDIUM), PROVEN_ARG_TIME(&proven_locale_ko, &T, PROVEN_LOCALE_TIME_SHORT), PROVEN_ARG_INT(&proven_locale_hi, 1234567));
        PROVEN_TEST_ASSERT(proven_is_ok(r.err), "written", "");
        const proven_u8str_view_t v = proven_u8str_as_view(&line.value);
        memcpy(g_buf, v.ptr, v.size);
        g_n = v.size;
        PROVEN_TEST_ASSERT(is(PROVEN_OK, "1.999,50\xc2\xa0\xe2\x82\xac |    Jan 5, 2026 | \xec\x98\xa4\xed\x9b\x84 3:04 | 12,34,567"), "each in its own place's way", "");
        PROVEN_TEST_ASSERT(proven_locale_money_render((proven_fmt_sink_t){ 0 }, NULL) == PROVEN_ERR_INVALID_ARG && proven_locale_date_render((proven_fmt_sink_t){ 0 }, NULL) == PROVEN_ERR_INVALID_ARG && proven_locale_time_render((proven_fmt_sink_t){ 0 }, NULL) == PROVEN_ERR_INVALID_ARG && proven_locale_int_render((proven_fmt_sink_t){ 0 }, NULL) == PROVEN_ERR_INVALID_ARG, "NULL", "");
        proven_u8str_destroy(g_heap, &line.value);
    }

    PROVEN_TEST_SECTION("a file", "Made here of two ready ones; read, used after it is gone; every byte cut, and every byte changed.", "locale_file.c.");
    {
        static proven_byte_t f[32768];
        const proven_locale_t *const two[] = { &proven_locale_root, &proven_locale_ko, &proven_locale_ko_KP };
        const proven_size_t n = file_of(f, two, 3, 2);
        proven_locale_file_t *file = NULL;
        const proven_mem_view_t whole = { .ptr = f, .size = n };
        PROVEN_TEST_ASSERT(proven_locale_file_open(count, whole, &file) == PROVEN_OK && g_live == 1, "read", "");
        PROVEN_TEST_ASSERT(tagged(proven_locale_source_file(file), "ko-KR", true, "ko") && tagged(proven_locale_source_file(file), "ko-KP", true, "ko-KP") && tagged(proven_locale_source_file(file), "en", false, NULL), "its locales", "");
        proven_locale_t *l = NULL;
        proven_locale_options_t o = { .tag = sv("ko-KP") };
        PROVEN_TEST_ASSERT(proven_locale_create(count, proven_locale_source_file(file), &o, &l) == PROVEN_OK, "one made", "");
        proven_locale_file_close(count, file);
        PROVEN_TEST_ASSERT(date(l, PROVEN_LOCALE_DATE_LONG, "2026\xeb\x85\x84 1\xec\x9b\x94 5\xec\x9d\xbc") && memcmp(proven_locale_currency(l).ptr, "KPW", 3) == 0, "outlives the file", "");
        proven_locale_destroy(count, l);
        for (proven_size_t cut = 0; cut < n; ++cut) PROVEN_TEST_ASSERT(proven_locale_file_open(count, (proven_mem_view_t){ .ptr = f, .size = cut }, &file) == PROVEN_ERR_INVALID_FORMAT && file == NULL, "cut", "");
        f[n] = 0;
        PROVEN_TEST_ASSERT(proven_locale_file_open(count, (proven_mem_view_t){ .ptr = f, .size = n + 1 }, &file) == PROVEN_ERR_INVALID_FORMAT, "more than it says", "");
        int refused = 0, taken = 0;
        for (proven_size_t i = 0; i < n; ++i) {
            static const proven_byte_t to[] = { 0x00, 0xff, 0x27, 0x7b, 0x80 };
            const proven_byte_t was = f[i];
            for (int k = 0; k < 5; ++k) {
                f[i] = to[k];
                if (proven_locale_file_open(count, whole, &file) != PROVEN_OK) { refused++; continue; }
                taken++;
                /* What is taken is used: whatever it says, nothing is read that is not its own. */
                if (proven_locale_create(count, proven_locale_source_file(file), &o, &l) == PROVEN_OK) {
                    for (int s = 0; s < 4; ++s) (void)proven_locale_datetime(l, &T, (proven_locale_date_style_t)s, PROVEN_LOCALE_TIME_SECONDS, OUT, &g_n);
                    (void)proven_locale_money(l, -123456789, sv("USD"), PROVEN_LOCALE_MONEY_ACCOUNTING, OUT, &g_n);
                    (void)proven_locale_percent(l, -1234.5, 2, OUT, &g_n);
                    (void)proven_locale_hours(l); (void)proven_locale_first_weekday(l);
                    proven_locale_destroy(count, l);
                }
                proven_locale_file_close(count, file);
            }
            f[i] = was;
        }
        PROVEN_TEST_ASSERT(refused > 1000 && taken > 1000 && g_live == 0, "changed: refused or harmless", "");
        f[8] = 3;
        PROVEN_TEST_ASSERT(proven_locale_file_open(count, whole, &file) == PROVEN_ERR_UNSUPPORTED, "a later format", "");
        f[8] = 1;
        PROVEN_TEST_ASSERT(proven_locale_file_open(count, whole, &file) == PROVEN_ERR_INVALID_FORMAT, "format 1 has no string 177 or later", "");
        f[8] = 2;
        g_allow = 0;
        PROVEN_TEST_ASSERT(proven_locale_file_open(count, whole, &file) == PROVEN_ERR_NOMEM && g_live == 0, "no memory", "");
        g_allow = -1;
        PROVEN_TEST_ASSERT(proven_locale_file_open(count, whole, NULL) == PROVEN_ERR_INVALID_ARG && proven_locale_file_open(count, (proven_mem_view_t){ .ptr = NULL, .size = 5 }, &file) == PROVEN_ERR_INVALID_ARG, "arguments", "");
        proven_locale_file_close(count, NULL);
        PROVEN_TEST_ASSERT(tagged(proven_locale_source_file(NULL), "ko", false, NULL), "no file", "");
    }

    PROVEN_TEST_SECTION("a file of format 1", "v0.128.0's files are read; what they do not hold is UNSUPPORTED.", "locale_file.c, locale_plural.c, locale_words.c.");
    {
        static proven_byte_t f[32768];
        const proven_locale_t *const two[] = { &proven_locale_root, &proven_locale_en };
        const proven_size_t n = file_of(f, two, 2, 1);
        proven_locale_file_t *file = NULL;
        PROVEN_TEST_ASSERT(proven_locale_file_open(g_heap, (proven_mem_view_t){ .ptr = f, .size = n }, &file) == PROVEN_OK, "read", "");
        proven_locale_t *l = NULL;
        const proven_locale_options_t o = { .tag = sv("en") };
        PROVEN_TEST_ASSERT(proven_locale_create(g_heap, proven_locale_source_file(file), &o, &l) == PROVEN_OK && date(l, PROVEN_LOCALE_DATE_LONG, "January 5, 2026"), "dates as before", "");
        proven_locale_plural_t form = PROVEN_LOCALE_PLURAL_ZERO;
        const proven_u8str_view_t two_items[2] = { sv("a"), sv("b") };
        PROVEN_TEST_ASSERT(proven_locale_plural(l, sv("1"), false, &form) == PROVEN_ERR_UNSUPPORTED && proven_locale_plural_int(l, 1, false) == PROVEN_LOCALE_PLURAL_OTHER, "no plurals", "");
        PROVEN_TEST_ASSERT(proven_locale_list(l, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, two_items, 2, OUT, &g_n) == PROVEN_ERR_UNSUPPORTED && proven_locale_relative(l, 1, PROVEN_LOCALE_UNIT_DAY, true, OUT, &g_n) == PROVEN_ERR_UNSUPPORTED, "no lists or relative times", "");
        proven_locale_destroy(g_heap, l);
        proven_locale_file_close(g_heap, file);
    }

    PROVEN_TEST_SECTION("plurals", "Forms by number as written, ordinals, ranges, and which forms a language has.", "locale_plural.c; the rules are generate_locale_data.py's rule().");
    {
        static const struct { const proven_locale_t *l; const char *n; bool ord; proven_locale_plural_t want; } c[] = {
            { &proven_locale_en, "1", false, PROVEN_LOCALE_PLURAL_ONE }, { &proven_locale_en, "1.0", false, PROVEN_LOCALE_PLURAL_OTHER },
            { &proven_locale_en, "0", false, PROVEN_LOCALE_PLURAL_OTHER }, { &proven_locale_en, "-1", false, PROVEN_LOCALE_PLURAL_ONE },
            { &proven_locale_en, "1", true, PROVEN_LOCALE_PLURAL_ONE }, { &proven_locale_en, "2", true, PROVEN_LOCALE_PLURAL_TWO },
            { &proven_locale_en, "3", true, PROVEN_LOCALE_PLURAL_FEW }, { &proven_locale_en, "11", true, PROVEN_LOCALE_PLURAL_OTHER },
            { &proven_locale_en, "112", true, PROVEN_LOCALE_PLURAL_OTHER }, { &proven_locale_en, "122", true, PROVEN_LOCALE_PLURAL_TWO },
            { &proven_locale_fr, "0", false, PROVEN_LOCALE_PLURAL_ONE }, { &proven_locale_fr, "1.5", false, PROVEN_LOCALE_PLURAL_ONE },
            { &proven_locale_fr, "2", false, PROVEN_LOCALE_PLURAL_OTHER }, { &proven_locale_fr, "1000000", false, PROVEN_LOCALE_PLURAL_MANY },
            { &proven_locale_fr, "1e6", false, PROVEN_LOCALE_PLURAL_MANY }, { &proven_locale_fr, "1.2c6", false, PROVEN_LOCALE_PLURAL_MANY },
            { &proven_locale_fr, "1.5e1", false, PROVEN_LOCALE_PLURAL_OTHER },
            { &proven_locale_ru, "1", false, PROVEN_LOCALE_PLURAL_ONE }, { &proven_locale_ru, "21", false, PROVEN_LOCALE_PLURAL_ONE },
            { &proven_locale_ru, "11", false, PROVEN_LOCALE_PLURAL_MANY }, { &proven_locale_ru, "3", false, PROVEN_LOCALE_PLURAL_FEW },
            { &proven_locale_ru, "14", false, PROVEN_LOCALE_PLURAL_MANY }, { &proven_locale_ru, "1.5", false, PROVEN_LOCALE_PLURAL_OTHER },
            { &proven_locale_ar, "0", false, PROVEN_LOCALE_PLURAL_ZERO }, { &proven_locale_ar, "2", false, PROVEN_LOCALE_PLURAL_TWO },
            { &proven_locale_ar, "103", false, PROVEN_LOCALE_PLURAL_FEW }, { &proven_locale_ar, "111", false, PROVEN_LOCALE_PLURAL_MANY },
            { &proven_locale_ar, "100", false, PROVEN_LOCALE_PLURAL_OTHER }, { &proven_locale_ar, "0.0", false, PROVEN_LOCALE_PLURAL_ZERO },
            { &proven_locale_ko, "1", false, PROVEN_LOCALE_PLURAL_OTHER }, { &proven_locale_ja, "1", true, PROVEN_LOCALE_PLURAL_OTHER },
            { &proven_locale_pt, "0", false, PROVEN_LOCALE_PLURAL_ONE }, { &proven_locale_pt_PT, "0", false, PROVEN_LOCALE_PLURAL_OTHER },
            { &proven_locale_pt_AO, "0", false, PROVEN_LOCALE_PLURAL_ONE },
            { &proven_locale_cy, "3", true, PROVEN_LOCALE_PLURAL_FEW }, { &proven_locale_sl, "102", false, PROVEN_LOCALE_PLURAL_TWO },
            { &proven_locale_lv, "0.1", false, PROVEN_LOCALE_PLURAL_ONE }, { &proven_locale_he, "2", false, PROVEN_LOCALE_PLURAL_TWO },
            { &proven_locale_en, "999999999999999999.999999999999999999", false, PROVEN_LOCALE_PLURAL_OTHER },
        };
        bool ok = true;
        for (proven_size_t i = 0; i < sizeof c / sizeof c[0]; ++i) {
            proven_locale_plural_t f = PROVEN_LOCALE_PLURAL_ZERO;
            const proven_err_t e = proven_locale_plural(c[i].l, sv(c[i].n), c[i].ord, &f);
            if (e != PROVEN_OK || f != c[i].want) { printf("%.*s %s%s: %d %d\n", (int)c[i].l->tag.size, (const char *)c[i].l->tag.ptr, c[i].n, c[i].ord ? " ordinal" : "", (int)e, (int)f); ok = false; }
        }
        PROVEN_TEST_ASSERT(ok, "each as CLDR says (and ICU wrote)", "");
        static const char *const bad[] = { "", "-", "1.", ".5", "1..2", "1e", "1e19", "1e-1", "1,5", " 1", "1 ", "0x10", "1234567890123456789", "1.1234567890123456789", "999999999999999999e1", "\xd9\xa1" };
        proven_locale_plural_t f = PROVEN_LOCALE_PLURAL_ZERO;
        for (proven_size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) PROVEN_TEST_ASSERT(proven_locale_plural(&proven_locale_en, sv(bad[i]), false, &f) == PROVEN_ERR_INVALID_ARG, "not a number as written", bad[i]);
        PROVEN_TEST_ASSERT(proven_locale_plural(NULL, sv("1"), false, &f) == PROVEN_ERR_INVALID_ARG && proven_locale_plural(&proven_locale_en, sv("1"), false, NULL) == PROVEN_ERR_INVALID_ARG, "arguments", "");
        PROVEN_TEST_ASSERT(proven_locale_plural_int(&proven_locale_ru, 22, false) == PROVEN_LOCALE_PLURAL_FEW && proven_locale_plural_int(&proven_locale_ru, INT64_MIN, false) == PROVEN_LOCALE_PLURAL_MANY && proven_locale_plural_int(&proven_locale_en, -2, true) == PROVEN_LOCALE_PLURAL_TWO && proven_locale_plural_int(NULL, 1, false) == PROVEN_LOCALE_PLURAL_OTHER, "whole numbers", "");
        PROVEN_TEST_ASSERT(proven_locale_plural_range(&proven_locale_ru, PROVEN_LOCALE_PLURAL_ONE, PROVEN_LOCALE_PLURAL_FEW) == PROVEN_LOCALE_PLURAL_FEW && proven_locale_plural_range(&proven_locale_fr, PROVEN_LOCALE_PLURAL_ONE, PROVEN_LOCALE_PLURAL_ONE) == PROVEN_LOCALE_PLURAL_ONE
                           && proven_locale_plural_range(&proven_locale_en, PROVEN_LOCALE_PLURAL_ONE, PROVEN_LOCALE_PLURAL_OTHER) == PROVEN_LOCALE_PLURAL_OTHER && proven_locale_plural_range(&proven_locale_asa, PROVEN_LOCALE_PLURAL_OTHER, PROVEN_LOCALE_PLURAL_ONE) == PROVEN_LOCALE_PLURAL_OTHER
                           && proven_locale_plural_range(&proven_locale_en, (proven_locale_plural_t)9, PROVEN_LOCALE_PLURAL_ONE) == PROVEN_LOCALE_PLURAL_OTHER && proven_locale_plural_range(NULL, PROVEN_LOCALE_PLURAL_ONE, PROVEN_LOCALE_PLURAL_ONE) == PROVEN_LOCALE_PLURAL_OTHER, "ranges; a pair not listed is OTHER", "");
        PROVEN_TEST_ASSERT(proven_locale_plural_forms(&proven_locale_ar, false) == 0x3f && proven_locale_plural_forms(&proven_locale_ru, false) == 0x3a && proven_locale_plural_forms(&proven_locale_en, true) == 0x2e
                           && proven_locale_plural_forms(&proven_locale_ko, false) == 0x20 && proven_locale_plural_forms(NULL, false) == 0x20, "the forms a language has", "");
    }

    PROVEN_TEST_SECTION("lists", "And, or and units, three widths; Spanish y and o, Hebrew vav, as ICU.", "locale_words.c.");
    {
        const proven_u8str_view_t a[] = { sv("Francia"), sv("Italia"), sv("Inglaterra"), sv("Holanda") };
        const proven_u8str_view_t ice[] = { sv("agua"), sv("hielo"), sv("hierro") }, thread[] = { sv("agua"), sv("hilo") }, num[] = { sv("siete"), sv("ocho") }, eleven[] = { sv("diez"), sv("11") };
        PROVEN_TEST_ASSERT(is(proven_locale_list(&proven_locale_en, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, a, 3, OUT, &g_n), "Francia, Italia, and Inglaterra"), "English", "");
        PROVEN_TEST_ASSERT(is(proven_locale_list(&proven_locale_en, PROVEN_LOCALE_LIST_OR, PROVEN_LOCALE_WIDE, a, 2, OUT, &g_n), "Francia or Italia"), "or", "");
        PROVEN_TEST_ASSERT(is(proven_locale_list(&proven_locale_en, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_ABBREVIATED, a, 4, OUT, &g_n), "Francia, Italia, Inglaterra, & Holanda"), "short", "");
        PROVEN_TEST_ASSERT(is(proven_locale_list(&proven_locale_en, PROVEN_LOCALE_LIST_UNIT, PROVEN_LOCALE_NARROW, a, 3, OUT, &g_n), "Francia Italia Inglaterra"), "unit, narrow", "");
        PROVEN_TEST_ASSERT(is(proven_locale_list(&proven_locale_ko, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, a, 3, OUT, &g_n), "Francia, Italia \xeb\xb0\x8f Inglaterra"), "Korean", "");
        PROVEN_TEST_ASSERT(is(proven_locale_list(&proven_locale_es, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, a, 3, OUT, &g_n), "Francia, Italia e Inglaterra") && is(proven_locale_list(&proven_locale_es, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, ice, 3, OUT, &g_n), "agua, hielo y hierro")
                           && is(proven_locale_list(&proven_locale_es_MX, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, ice, 2, OUT, &g_n), "agua y hielo") && is(proven_locale_list(&proven_locale_es_MX, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, thread, 2, OUT, &g_n), "agua e hilo"), "Spanish y before i and hi, not hie", "");
        PROVEN_TEST_ASSERT(is(proven_locale_list(&proven_locale_es, PROVEN_LOCALE_LIST_OR, PROVEN_LOCALE_WIDE, num, 2, OUT, &g_n), "siete u ocho") && is(proven_locale_list(&proven_locale_es, PROVEN_LOCALE_LIST_OR, PROVEN_LOCALE_WIDE, eleven, 2, OUT, &g_n), "diez u 11"), "Spanish o before o and 11", "");
        const proven_u8str_view_t he[] = { sv("\xd7\x90"), sv("Paris") }, he2[] = { sv("\xd7\x90"), sv("\xd7\x91") };
        PROVEN_TEST_ASSERT(is(proven_locale_list(&proven_locale_he, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, he, 2, OUT, &g_n), "\xd7\x90 \xd7\x95-Paris") && is(proven_locale_list(&proven_locale_he, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, he2, 2, OUT, &g_n), "\xd7\x90 \xd7\x95\xd7\x91"), "Hebrew vav", "");
        PROVEN_TEST_ASSERT(is(proven_locale_list(&proven_locale_en, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, a, 1, OUT, &g_n), "Francia") && is(proven_locale_list(&proven_locale_en, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, a, 0, OUT, &g_n), ""), "one, none", "");
        /* Every room too small is refused, whole. */
        bool all_refused = true;
        proven_size_t full = 0;
        (void)proven_locale_list(&proven_locale_es, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, a, 4, OUT, &full);
        for (proven_size_t room = 0; room < full; ++room) if (proven_locale_list(&proven_locale_es, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, a, 4, (proven_mem_mut_t){ .ptr = g_buf, .size = room }, &g_n) != PROVEN_ERR_OUT_OF_BOUNDS) all_refused = false;
        PROVEN_TEST_ASSERT(all_refused && full == strlen("Francia, Italia, Inglaterra y Holanda"), "too little room", "");
        PROVEN_TEST_ASSERT(proven_locale_list(&proven_locale_en, (proven_locale_list_kind_t)3, PROVEN_LOCALE_WIDE, a, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_list(&proven_locale_en, PROVEN_LOCALE_LIST_AND, (proven_locale_width_t)3, a, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG
                           && proven_locale_list(&proven_locale_en, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, NULL, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_list(NULL, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, a, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG, "arguments", "");
    }

    PROVEN_TEST_SECTION("relative times", "Words where the place has them, else the number in its form.", "locale_words.c.");
    {
        PROVEN_TEST_ASSERT(is(proven_locale_relative(&proven_locale_en, -3, PROVEN_LOCALE_UNIT_DAY, true, OUT, &g_n), "3 days ago") && is(proven_locale_relative(&proven_locale_en, -1, PROVEN_LOCALE_UNIT_DAY, true, OUT, &g_n), "yesterday")
                           && is(proven_locale_relative(&proven_locale_en, -1, PROVEN_LOCALE_UNIT_DAY, false, OUT, &g_n), "1 day ago") && is(proven_locale_relative(&proven_locale_en, 0, PROVEN_LOCALE_UNIT_SECOND, true, OUT, &g_n), "now")
                           && is(proven_locale_relative(&proven_locale_en, 0, PROVEN_LOCALE_UNIT_DAY, false, OUT, &g_n), "in 0 days") && is(proven_locale_relative(&proven_locale_en, 2, PROVEN_LOCALE_UNIT_HOUR, true, OUT, &g_n), "in 2 hours")
                           && is(proven_locale_relative(&proven_locale_en, -1234, PROVEN_LOCALE_UNIT_YEAR, false, OUT, &g_n), "1,234 years ago") && is(proven_locale_relative(&proven_locale_en, 1, PROVEN_LOCALE_UNIT_QUARTER, true, OUT, &g_n), "next quarter"), "English", "");
        PROVEN_TEST_ASSERT(is(proven_locale_relative(&proven_locale_ko, -2, PROVEN_LOCALE_UNIT_DAY, true, OUT, &g_n), "\xea\xb7\xb8\xec\xa0\x80\xea\xbb\x98") && is(proven_locale_relative(&proven_locale_ko, 3, PROVEN_LOCALE_UNIT_WEEK, true, OUT, &g_n), "3\xec\xa3\xbc \xed\x9b\x84"), "Korean", "");
        PROVEN_TEST_ASSERT(is(proven_locale_relative(&proven_locale_ru, -5, PROVEN_LOCALE_UNIT_MINUTE, false, OUT, &g_n), "5 \xd0\xbc\xd0\xb8\xd0\xbd\xd1\x83\xd1\x82 \xd0\xbd\xd0\xb0\xd0\xb7\xd0\xb0\xd0\xb4") && is(proven_locale_relative(&proven_locale_ru, -22, PROVEN_LOCALE_UNIT_MINUTE, false, OUT, &g_n), "22 \xd0\xbc\xd0\xb8\xd0\xbd\xd1\x83\xd1\x82\xd1\x8b \xd0\xbd\xd0\xb0\xd0\xb7\xd0\xb0\xd0\xb4"), "Russian by form", "");
        PROVEN_TEST_ASSERT(is(proven_locale_relative(&proven_locale_ar_EG, 3, PROVEN_LOCALE_UNIT_DAY, false, OUT, &g_n), "\xd8\xae\xd9\x84\xd8\xa7\xd9\x84 \xd9\xa3 \xd8\xa3\xd9\x8a\xd8\xa7\xd9\x85"), "Arabic digits", "");
        PROVEN_TEST_ASSERT(proven_locale_relative(&proven_locale_en, INT64_MIN, PROVEN_LOCALE_UNIT_SECOND, false, OUT, &g_n) == PROVEN_OK && g_n == strlen("9,223,372,036,854,775,808 seconds ago"), "the least amount", "");
        bool all_refused = true;
        for (proven_size_t room = 0; room < strlen("1,234 years ago"); ++room) if (proven_locale_relative(&proven_locale_en, -1234, PROVEN_LOCALE_UNIT_YEAR, false, (proven_mem_mut_t){ .ptr = g_buf, .size = room }, &g_n) != PROVEN_ERR_OUT_OF_BOUNDS) all_refused = false;
        PROVEN_TEST_ASSERT(all_refused, "too little room", "");
        PROVEN_TEST_ASSERT(proven_locale_relative(&proven_locale_en, 1, (proven_locale_unit_t)8, true, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_relative(NULL, 1, PROVEN_LOCALE_UNIT_DAY, true, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_relative(&proven_locale_en, 1, PROVEN_LOCALE_UNIT_DAY, true, OUT, NULL) == PROVEN_ERR_INVALID_ARG, "arguments", "");
    }

    PROVEN_TEST_SECTION("messages", "ICU MessageFormat's patterns: plural, selectordinal, select, offset, #, quoting, nesting, kinds; every error.", "locale_message.c.");
    {
#define ARG_I(nm, x) { .name = sv(nm), .kind = PROVEN_LOCALE_MSG_INT, .v.i = (x) }
#define ARG_T(nm, x) { .name = sv(nm), .kind = PROVEN_LOCALE_MSG_TEXT, .v.text = sv(x) }
        const char *files = "{count, plural, =0 {No files} one {# file} other {# files}} in {folder}";
        proven_locale_msg_arg_t a[] = { ARG_I("count", 0), ARG_T("folder", "Docs") };
#define MSG(l, p, args, n_, want) is(proven_locale_message((l), sv(p), (args), (n_), OUT, &g_n), (want))
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, files, a, 2, "No files in Docs"), "an exact case first", "");
        a[0].v.i = 1;
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, files, a, 2, "1 file in Docs"), "one", "");
        a[0].v.i = 1234;
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, files, a, 2, "1,234 files in Docs") && MSG(&proven_locale_de, files, a, 2, "1.234 files in Docs"), "# in the place's way", "");
        proven_locale_msg_arg_t d[] = { { .name = sv("n"), .kind = PROVEN_LOCALE_MSG_DEC, .v.dec = { 150, 2 } } };
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{n, plural, one {# hour} other {# hours}}", d, 1, "1.50 hours") && MSG(&proven_locale_fr, "{n}", d, 1, "1,50"), "a decimal keeps its digits", "");
        d[0].v.dec.digits = 100;
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{n, plural, =1 {exactly one} one {# hour} other {# hours}}", d, 1, "exactly one") && MSG(&proven_locale_en, "{n, plural, one {# hour} other {# hours}}", d, 1, "1.00 hours"), "=1 is 1.00; its form is not", "");
        d[0].v.dec.digits = 125;
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{n, number, integer}|{n, number, percent}", d, 1, "1|125%"), "integer and percent", "");
        d[0].v.dec.digits = 250;
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{n, number, integer}", d, 1, "2"), "a half to the even one", "");
        d[0].v.dec.digits = 350;
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{n, number, integer}", d, 1, "4"), "and up to it", "");
        d[0].v.dec.digits = -5;
        d[0].v.dec.scale = 1;
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{n}", d, 1, "-0.5"), "below zero", "");
        proven_locale_msg_arg_t o[] = { { .kind = PROVEN_LOCALE_MSG_INT, .v.i = 23 } };
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{0, selectordinal, one {#st} two {#nd} few {#rd} other {#th}}", o, 1, "23rd"), "ordinal", "");
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{0, plural, offset:1 =0 {nobody} =1 {you} one {you and # other} other {you and # others}}", o, 1, "you and 22 others"), "offset: # less it, =n not", "");
        o[0].v.i = 2;
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{0, plural, offset:1 =0 {nobody} =1 {you} one {you and # other} other {you and # others}}", o, 1, "you and 1 other"), "offset's form", "");
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "it''s '{0}' {0} '#' a'b", o, 1, "it's {0} 2 '#' a'b"), "quoting outside a plural", "");
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{0, plural, other {# '#' ''#'' 'x}}", o, 1, "2 # '2' 'x"), "quoting inside one", "");
        proven_locale_msg_arg_t g[] = { ARG_T("g", "female"), ARG_I("n", 2) };
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{g, select, female {{n, plural, one {her # cat} other {her # cats, # not here: {g}}}} other {their}}", g, 2, "her 2 cats, 2 not here: female"), "nested", "");
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{n, plural, other {{g, select, other {# stays}}}}", g, 2, "# stays"), "# only directly in a plural", "");
        g[0].v.text = sv("unknown");
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{g, select, female {her} male {his} other {their}}", g, 2, "their"), "select's other", "");
        proven_locale_msg_arg_t dt[] = { { .kind = PROVEN_LOCALE_MSG_DATE, .v.date = T }, { .kind = PROVEN_LOCALE_MSG_MONEY, .v.money = { 123450, { 0 } } } };
        dt[1].v.money.code = sv("EUR");
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{0, date, long} {0, time, short}|{0}|{0, date}|{0, time}|{1}|{1, money}", dt, 2, "January 5, 2026 3:04\xe2\x80\xafPM|1/5/26, 3:04\xe2\x80\xafPM|Jan 5, 2026|3:04:09\xe2\x80\xafPM|\xe2\x82\xac" "1,234.50|\xe2\x82\xac" "1,234.50"), "dates and money", "");
        PROVEN_TEST_ASSERT(MSG(&proven_locale_ko, "{ 0 , date , full }", dt, 2, "2026\xeb\x85\x84 1\xec\x9b\x94 5\xec\x9d\xbc \xec\x9b\x94\xec\x9a\x94\xec\x9d\xbc"), "spaces inside braces", "");
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "", NULL, 0, "") && MSG(&proven_locale_en, "plain", NULL, 0, "plain"), "no arguments", "");
        /* Kinds that do not fit, and arguments not given. */
        PROVEN_TEST_ASSERT(proven_locale_message(&proven_locale_en, sv("{folder, number}"), a, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_message(&proven_locale_en, sv("{count, date}"), a, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG
                           && proven_locale_message(&proven_locale_en, sv("{folder, plural, other {x}}"), a, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_message(&proven_locale_en, sv("{count, select, other {x}}"), a, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG
                           && proven_locale_message(&proven_locale_en, sv("{count, money}"), a, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG, "kinds", "");
        PROVEN_TEST_ASSERT(proven_locale_message(&proven_locale_en, sv("{nobody}"), a, 2, OUT, &g_n) == PROVEN_ERR_NOT_FOUND && proven_locale_message(&proven_locale_en, sv("{2}"), a, 2, OUT, &g_n) == PROVEN_ERR_NOT_FOUND
                           && proven_locale_message(&proven_locale_en, sv("{99999999999999999999999}"), a, 2, OUT, &g_n) == PROVEN_ERR_NOT_FOUND && proven_locale_message(&proven_locale_en, sv("{1}"), a, 2, OUT, &g_n) == PROVEN_OK, "names and places", "");
        proven_locale_msg_arg_t big[] = { { .kind = PROVEN_LOCALE_MSG_INT, .v.i = INT64_MIN }, { .kind = PROVEN_LOCALE_MSG_DEC, .v.dec = { 1, 19 } } };
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, "{0}", big, 2, "-9,223,372,036,854,775,808") && proven_locale_message(&proven_locale_en, sv("{0, plural, offset:1 other {#}}"), big, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG
                           && proven_locale_message(&proven_locale_en, sv("{1}"), big, 2, OUT, &g_n) == PROVEN_ERR_INVALID_ARG, "the edges of a number", "");
        /* Patterns that are not ones: where each goes wrong. */
        static const struct { const char *p; proven_size_t at; } bad[] = {
            { "{n, plural, one {x}}", 19 }, { "{n, choice, 0#a}", 13 }, { "abc {", 5 }, { "abc }", 4 }, { "{n, number, ::currency/EUR}", 12 },
            { "{n, select, a {x} other {y}", 27 }, { "{}", 1 }, { "{n, plural, other {x}", 21 }, { "{n, plural, one x other {y}}", 16 }, { "{n, plural, =a {x} other {y}}", 13 },
            { "{n, plural, lots {x} other {y}}", 12 }, { "{n, date, huge}", 14 }, { "{n, time, full}", 14 }, { "{n, spellout}", 12 }, { "{n, number, percent, x}", 19 },
            { "{n, plural, offset:x other {y}}", 19 }, { "{n, plural}", 10 }, { "{n, select, 1 {x} other {y}}", 12 }, { "{n,", 3 }, { "{n, plural, other {{n, plural, other {x}}", 41 },
        };
        bool ok = true;
        for (proven_size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
            proven_size_t at = 9999;
            const proven_err_t e = proven_locale_message_check(sv(bad[i].p), &at);
            if (e != PROVEN_ERR_INVALID_FORMAT || at != bad[i].at) { printf("%s: %d at %zu\n", bad[i].p, (int)e, (size_t)at); ok = false; }
            if (proven_locale_message(&proven_locale_en, sv(bad[i].p), a, 2, OUT, &g_n) != PROVEN_ERR_INVALID_FORMAT) { printf("%s: formatted\n", bad[i].p); ok = false; }
        }
        PROVEN_TEST_ASSERT(ok, "refused, and where", "");
        proven_size_t at = 9;
        PROVEN_TEST_ASSERT(proven_locale_message_check(sv(files), &at) == PROVEN_OK && at == 0 && proven_locale_message_check(sv("'{x}'"), NULL) == PROVEN_OK, "well formed", "");
        /* Eight deep is taken, nine is not. */
        char deep[512] = "", tail[64] = "";
        for (int k = 0; k < 8; ++k) { strcat(deep, "{n, plural, other {"); strcat(tail, "}}"); }
        strcat(deep, "#");
        strcat(deep, tail);
        proven_locale_msg_arg_t one[] = { ARG_I("n", 7) };
        PROVEN_TEST_ASSERT(MSG(&proven_locale_en, deep, one, 1, "7"), "eight deep", "");
        char deeper[512] = "{n, plural, other {";
        strcat(deeper, deep);
        strcat(deeper, "}}");
        PROVEN_TEST_ASSERT(proven_locale_message_check(sv(deeper), NULL) == PROVEN_ERR_INVALID_FORMAT, "nine", "");
        bool all_refused = true;
        a[0].v.i = 1234;
        for (proven_size_t room = 0; room < strlen("1,234 files in Docs"); ++room) if (proven_locale_message(&proven_locale_en, sv(files), a, 2, (proven_mem_mut_t){ .ptr = g_buf, .size = room }, &g_n) != PROVEN_ERR_OUT_OF_BOUNDS) all_refused = false;
        PROVEN_TEST_ASSERT(all_refused, "too little room", "");
        PROVEN_TEST_ASSERT(proven_locale_message(NULL, sv("x"), NULL, 0, OUT, &g_n) == PROVEN_ERR_INVALID_ARG && proven_locale_message(&proven_locale_en, sv("x"), NULL, 1, OUT, &g_n) == PROVEN_ERR_INVALID_ARG
                           && proven_locale_message(&proven_locale_en, sv("x"), NULL, 0, OUT, NULL) == PROVEN_ERR_INVALID_ARG && proven_locale_message_check((proven_u8str_view_t){ .ptr = NULL, .size = 1 }, NULL) == PROVEN_ERR_INVALID_ARG, "arguments", "");
#undef MSG
#undef ARG_I
#undef ARG_T
    }

    PROVEN_TEST_SECTION("several at once", "Two locales in two threads each, sharing them.", "There is no state: nothing to lock.");
    {
        proven_locale_t *ko = NULL;
        const proven_locale_options_t o = { .tag = sv("ko-KR") };
        PROVEN_TEST_ASSERT(proven_locale_create(g_heap, every, &o, &ko) == PROVEN_OK, "made", "");
        job_t jobs[4] = { { ko, "2026\xeb\x85\x84 1\xec\x9b\x94 5\xec\x9d\xbc \xec\x98\xa4\xed\x9b\x84 3:04", 0 }, { &proven_locale_de, "5. Januar 2026 um 15:04", 0 }, { ko, "2026\xeb\x85\x84 1\xec\x9b\x94 5\xec\x9d\xbc \xec\x98\xa4\xed\x9b\x84 3:04", 0 }, { &proven_locale_de, "5. Januar 2026 um 15:04", 0 } };
        proven_thread_t t[4] = { 0 };
        for (int i = 0; i < 4; ++i) PROVEN_TEST_ASSERT(proven_thread_create(&t[i], NULL, write_many, &jobs[i]) == PROVEN_OK, "a thread", "");
        for (int i = 0; i < 4; ++i) PROVEN_TEST_ASSERT(proven_thread_join(&t[i]) == PROVEN_OK && jobs[i].bad == 0, "each wrote its own", "");
        proven_locale_destroy(g_heap, ko);
    }

    PROVEN_TEST_SECTION("every locale", "A digest of what all of them write, ready and made.", "The data (scripts/generate_locale_data.py), or a change of the code.");
    {
        static const proven_locale_t *const all[] = {
#include "../locale/src/locale_list_ready.h"
        };
        proven_u64 h = 0xcbf29ce484222325ull, h2 = 0xcbf29ce484222325ull;
        for (proven_size_t i = 0; i < sizeof all / sizeof all[0]; ++i) {
            proven_u64 last = 0, last2 = 0;
            proven_locale_t *made = NULL;
            const proven_locale_options_t o = { .tag = all[i]->tag, .exact = true };
            PROVEN_TEST_ASSERT(proven_locale_create(g_heap, every, &o, &made) == PROVEN_OK && made->tag.size == all[i]->tag.size, "found by its tag", "");
            for (int k = 0; k < 2; ++k) {
                const proven_locale_t *l = k ? made : all[i];
                proven_u64 g = 0xcbf29ce484222325ull;
#define MIX(call) do { const proven_err_t e = (call); PROVEN_TEST_ASSERT(e == PROVEN_OK, "written", ""); for (proven_size_t b = 0; b < g_n; ++b) { g ^= g_buf[b]; g *= 0x100000001b3ull; } } while (0)
                for (int s = 0; s <= PROVEN_LOCALE_DATE_NUMBERS; ++s) MIX(proven_locale_date(l, &T, (proven_locale_date_style_t)s, OUT, &g_n));
                for (int s = 0; s < 2; ++s) MIX(proven_locale_time(l, &T, (proven_locale_time_style_t)s, OUT, &g_n));
                for (int s = 0; s < 4; ++s) MIX(proven_locale_datetime(l, &T, (proven_locale_date_style_t)s, PROVEN_LOCALE_TIME_SECONDS, OUT, &g_n));
                for (int s = 0; s < 3; ++s) { MIX(proven_locale_money(l, -123456789, sv("USD"), (proven_locale_money_style_t)s, OUT, &g_n)); MIX(proven_locale_money(l, 5, sv("KWD"), (proven_locale_money_style_t)s, OUT, &g_n)); MIX(proven_locale_money(l, 1234, (proven_u8str_view_t){ 0 }, (proven_locale_money_style_t)s, OUT, &g_n)); }
                MIX(proven_locale_percent(l, -1234.5, 2, OUT, &g_n));
                const proven_numfmt_t f = proven_locale_numfmt(l);
                MIX(proven_numfmt_f64(&f, -1234567.891, 2, OUT, &g_n));
                if (k == 0) { h ^= g; h *= 0x100000001b3ull; } else PROVEN_TEST_ASSERT(g == last, "a made one writes as the ready one", "");
                last = g;
                /* RFC-0066's, apart: the digest above stays what P1 wrote. */
                g = 0xcbf29ce484222325ull;
                static const char *const nums[] = { "0", "1", "2", "3", "5", "11", "21", "101", "1.5", "0.0", "1.0", "1e6" };
                for (proven_size_t x = 0; x < sizeof nums / sizeof nums[0]; ++x) {
                    proven_locale_plural_t f1 = PROVEN_LOCALE_PLURAL_ZERO, f2 = PROVEN_LOCALE_PLURAL_ZERO;
                    PROVEN_TEST_ASSERT(proven_locale_plural(l, sv(nums[x]), false, &f1) == PROVEN_OK && proven_locale_plural(l, sv(nums[x]), true, &f2) == PROVEN_OK, "a form", "");
                    g ^= (proven_u64)(f1 * 8 + f2 + 1); g *= 0x100000001b3ull;
                }
                g ^= proven_locale_plural_range(l, PROVEN_LOCALE_PLURAL_ONE, PROVEN_LOCALE_PLURAL_OTHER) + 64u * proven_locale_plural_forms(l, false);
                const proven_u8str_view_t items[3] = { sv("i1"), sv("o2"), sv("h3") };
                for (int kind = 0; kind < 3; ++kind) for (int w = 0; w < 3; ++w) MIX(proven_locale_list(l, (proven_locale_list_kind_t)kind, (proven_locale_width_t)w, items, 3, OUT, &g_n));
                for (int u = 0; u <= PROVEN_LOCALE_UNIT_SECOND; ++u) for (int a = -3; a <= 3; ++a) { MIX(proven_locale_relative(l, a * 7 / 3, (proven_locale_unit_t)u, true, OUT, &g_n)); MIX(proven_locale_relative(l, a, (proven_locale_unit_t)u, false, OUT, &g_n)); }
                if (k == 0) { h2 ^= g; h2 *= 0x100000001b3ull; } else PROVEN_TEST_ASSERT(g == last2, "and its plurals, lists and relative times", "");
                last2 = g;
            }
            proven_locale_destroy(g_heap, made);
        }
        if (h != 0x36c3c484fce58ea9ull) printf("digest %#llx\n", (unsigned long long)h);
        PROVEN_TEST_ASSERT(sizeof all / sizeof all[0] == 657 && h == 0x36c3c484fce58ea9ull, "what they wrote when compared", "");
        if (h2 != 0x1f610f9132326c94ull) printf("digest 2 %#llx\n", (unsigned long long)h2);
        PROVEN_TEST_ASSERT(h2 == 0x1f610f9132326c94ull, "and RFC-0066's, when compared", "");
    }
    PROVEN_TEST_PASS("places write as CLDR has it, and as many at once as there are.");
    return 0;
}
