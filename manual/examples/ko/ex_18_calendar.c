#include "example.h"
#include "proven/calendar.h"

/*
 * 하루와, 호출에 넘긴 달력들에서 그 하루가 갖는 날짜.
 */

static void show(const proven_calendar_t *calendar, proven_i32 day) {
    proven_calendar_date_t d;
    proven_err_t err = proven_calendar_date(calendar, day, &d);
    if (err != PROVEN_OK) { proven_println("{:<18} -", PROVEN_ARG(calendar->id)); return; }     /* 이 날의 답이 없고, 없다고 말한다 */
    proven_println("{:<18} {}-{}{}-{}", PROVEN_ARG(calendar->id), PROVEN_ARG(d.year), PROVEN_ARG(d.number), PROVEN_ARG(d.leap ? "+" : ""), PROVEN_ARG(d.day));
}

int main(void) {
    /* 하루는 모든 달력이 함께 쓰는 번호다. */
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

    /* 한 달력의 날짜를 다른 달력으로: 하루를 거쳐 간다. 2025년에는 윤6월이 있어 8월이 아홉째 자리다. */
    const proven_calendar_date_t chuseok = { .year = 2025, .month = 9, .day = 15 };
    int months = 0, days = 0;
    EXAMPLE_REQUIRE(proven_calendar_months_in_year(&proven_calendar_dangi, 2025, &months) == PROVEN_OK && months == 13, "a year of thirteen months");
    EXAMPLE_REQUIRE(proven_calendar_days_in_month(&proven_calendar_dangi, 2025, 9, &days) == PROVEN_OK && days >= 29, "its ninth place, the eighth month");
    proven_calendar_date_t d;
    EXAMPLE_REQUIRE(proven_calendar_day(&proven_calendar_dangi, &chuseok, &day) == PROVEN_OK &&
                    proven_calendar_date(&proven_calendar_gregorian, day, &d) == PROVEN_OK && d.year == 2025 && d.month == 10 && d.day == 6, "Chuseok 2025 is 6 October");
    EXAMPLE_REQUIRE(proven_calendar_date(&proven_calendar_dangi, day, &d) == PROVEN_OK && d.month == 9 && d.number == 8 && !d.leap, "the 8th month at the 9th place");

    /* 없는 날짜와 모르는 날짜는 오류다. */
    const proven_calendar_date_t no = { .year = 2025, .month = 2, .day = 29 };
    EXAMPLE_REQUIRE(proven_calendar_day(&proven_calendar_gregorian, &no, &day) == PROVEN_ERR_INVALID_ARG, "no such day");
    EXAMPLE_REQUIRE(proven_calendar_date(&proven_calendar_islamic_mabims, 2415021, &d) == PROVEN_ERR_OUT_OF_BOUNDS, "1900 is before its table");
    return EXAMPLE_OK();
}
