#include "example.h"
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
