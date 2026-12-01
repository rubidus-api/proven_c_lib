# 18장: 달력

**5부 — 운영체제와 대화하기. 선행 조건: `proven_datetime_t`를 다루는 [챕터 5](manual-05-hosted-services-ko.md).**
**이 장을 마치면** 하루가 열여섯 가지 달력에서 어떤 날짜인지 말하고, 한 달력에서 다른 달력으로 옮기고,
어느 달력으로든 한 달을 펼치고, 각 달력이 어디까지 답하는지 말할 수 있다.

이 장은 **proven_locale**(`locale/`)의 첫 헤더 `calendar.h`를 다룬다. 순수한 계산이며 상태도 할당도 없고,
[프리스탠딩(freestanding)](manual-freestanding-ko.md) 부분집합에 들어 있다.

## 목차

1. [하루와, 하루가 갖는 날짜들](#1-하루와-하루가-갖는-날짜들)
2. [달력들](#2-달력들)
3. [가정하지 말 것](#3-가정하지-말-것)
4. [직접 만드는 달력](#4-직접-만드는-달력)

## 1. 하루와, 하루가 갖는 날짜들

하루는 번호다. *율리우스일*이라는 정수로, 하루에 하나씩 커지고 모든 달력이 함께 쓴다. 달력은 번호를
날짜로, 날짜를 번호로 바꾸는 객체다. 한 달력에서 다른 달력으로 가는 길은 하루를 거치는 것이다.

현재 로케일이 없듯 현재 달력도 없다. 호출이 달력을 받으므로, 나란한 두 호출이 서로 다른 달력을 쓸 수 있다.

```c
proven_calendar_date_t d;
proven_err_t err = proven_calendar_date(&proven_calendar_hebrew, 2451545, &d);      /* 2000년 1월 1일 */
```

| 함수 | 하는 일 | 반환과 오류 |
|---|---|---|
| `proven_calendar_date(c, day, &date)` | 하루가 갖는 날짜. | `OUT_OF_BOUNDS`: 그 달력에 그 날의 답이 없다. |
| `proven_calendar_day(c, &date, &day)` | 날짜가 가리키는 하루. 날짜에서 `year`, `month`, `day`만 읽는다. | `INVALID_ARG`: 없는 날짜. `OUT_OF_BOUNDS`: 답하지 않는 해. |
| `proven_calendar_months_in_year(c, year, &n)` | 12 또는 13. | 위와 같다. |
| `proven_calendar_days_in_month(c, year, month, &n)` | 한 달의 길이. | 위와 같다. |
| `proven_calendar_weekday(day)` | 0 일요일에서 6 토요일. 하루의 것이라 모든 달력에서 같다. | `int`. |

1970년 1월 1일은 `PROVEN_CALENDAR_UNIX_DAY`다. `proven_time_now`의 시각이 속한 하루는, UTC와의 차이를
더한 뒤의 온전한 날 수를 여기에 더한 것이다.

날짜는 연·월·일보다 많은 것을 말한다.

```text
typedef struct {
    proven_i32 year;       /* 연도. japanese에서는 그레고리력의 연도 */
    proven_u8 month;       /* 그 해에서 달의 자리: 1에서 `months`까지 */
    proven_u8 day;
    proven_u8 months;      /* 이 해가 몇 달인지 */
    proven_u8 number;      /* 달을 부르는 번호 */
    bool leap;             /* 더해진 달인지 */
    proven_u8 era;         /* japanese: 0 메이지, 1 다이쇼, 2 쇼와, 3 헤이세이, 4 레이와 */
    proven_i32 era_year;   /* 연호 안의 해. 연호가 없으면 `year` */
} proven_calendar_date_t;
```

`month`는 자리이고 `number`는 이름이다. 한국 음력 2025년의 일곱째 자리는 윤6월(`number` 6, `leap`)이고,
8월은 아홉째 자리에 있다. 히브리력의 윤년에는 여섯째 자리가 아다르 1월(6, `leap`), 일곱째가 아다르(7)다.
평년에는 아다르가 여섯째 자리에 있고 역시 7로 불린다.

<!-- example: manual/examples/ko/ex_18_calendar.c -->
```c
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
```

## 2. 달력들

저마다 `const` 객체이고, 프로그램은 이름을 부른 것만 링크한다.

| 객체 | 무엇인가 | 답하는 범위 |
|---|---|---|
| `proven_calendar_gregorian` | 그레고리력. 1582년 이전에도 적용 | 1~9999년 |
| `proven_calendar_julian` | 율리우스력 | 1~9999년 |
| `proven_calendar_buddhist` | 태국력(불기) | 1941년 1월 1일부터 |
| `proven_calendar_roc` | 민국력 | 1912년부터 |
| `proven_calendar_japanese` | 일본력: 그레고리력의 연도와, 연호와 그 해 | 1873년부터 |
| `proven_calendar_indian` | 인도 국정력(사카) | 1~9999년 |
| `proven_calendar_persian` | 페르시아력 | 1178~1633년 (1799~2255) |
| `proven_calendar_hebrew` | 히브리력 | 1~9999년 |
| `proven_calendar_ethiopic` | 에티오피아력, 13개월 | 1~9999년 |
| `proven_calendar_coptic` | 콥트력, 13개월 | 1~9999년 |
| `proven_calendar_islamic_civil` | 산술 규칙의 히즈라력 | 1~9999년 |
| `proven_calendar_islamic_umalqura` | 사우디아라비아가 발표하는 히즈라력 | 1300~1600년 (1882~2174) |
| `proven_calendar_islamic_mabims` | 말레이시아·인도네시아·브루나이·싱가포르의 히즈라력 | 1443~1626년 (2021~2199) |
| `proven_calendar_chinese` | 중국 음력 | 1901~2200년의 날 |
| `proven_calendar_dangi` | 한국 음력 | 1900~2200년의 날 |
| `proven_calendar_vietnamese` | 베트남 음력 | 1968~2200년의 날 |

확인한 방법: 1900년부터 2200년까지의 모든 날을 ICU와(산술 달력과 움알쿠라력: 차이 없음), 중국 음력은
홍콩천문대의 1901~2100년 표와, 한국 음력은 한국천문연구원(KASI)의 1900~2050년 달들과, 베트남 음력은
1968년부터 호 응옥 득(Ho Ngoc Duc)의 표와 대조했다. 새 달이 자정에 걸리는 베트남의 2054년 한 달을 빼고는
차이가 없다.

계산으로 정해지지 않는 것:

- **히즈라력.** 달을 관측해 시작하는 곳에서는 발표가 어느 표와도 하루이틀 다를 수 있다. 여기에 셋이 있는
  것은 표기가 셋이 아니라 달력이 셋이기 때문이다.
- **먼 앞날의 동아시아 음력.** 합삭이 자정의 몇 분 안에 들면, 지구 자전이 얼마나 느려질지에 따라 날이
  갈린다. 발표된 표의 뒤에서는 한 달의 시작이 하루 어긋날 수 있다.
- **2100년 뒤의 페르시아력.** 2124, 2157, 2223년의 새해는 테헤란 정오 앞뒤의 몇 분에 달려 있다.

## 3. 가정하지 말 것

- **한 해가 열두 달이라고.** 물어보거나 `months`를 읽는다.
- **더해진 달이 마지막이라고.** 콥트력과 에티오피아력에서만 그렇다.
- **모든 날에 날짜가 있다고.** 답이 없는 달력은 `OUT_OF_BOUNDS`라고 말하며, 다른 달력의 날짜로 답하지
  않는다. 그때 무엇을 보일지는 프로그램이 정한다.
- **하루가 자정에 시작한다고.** 여기서는 그렇다. 해질 때 바뀌어야 하는 히브리력이나 히즈라력의 날짜는
  해진 뒤부터 다음 날의 것이다. 번호에 1을 더한다.

틀림 - 달의 자리를 이름으로 쓴다:

```text
proven_println("month {}", PROVEN_ARG(d.month));     /* 틀림: 윤달이 든 해에는 8월이 9로 나온다 */
```

옳음 - `d.number`를 쓰고, 그 곁에 `d.leap`을 밝힌다.

## 4. 직접 만드는 달력

`proven_calendar_t`는 평범한 구조체다. 답하는 날의 범위와 함수 셋(한 해의 첫날, 몇 달인지, 한 달이 며칠인지)을
담는다. 하루와 날짜를 오가는 일과 검사와 범위는 라이브러리의 달력에서와 똑같이 라이브러리가 맡는다. 스스로
어긋나는 달력(달들이 한 해를 이루지 못하는 것)은 드러나는 곳에서 `INVALID_ARG`다. `year_days`는 한 해의 평균
길이(1/1000일)로, 어디부터 찾을지를 말한다. 0이면 첫 해부터 찾는다.
