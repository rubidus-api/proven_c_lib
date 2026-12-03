# 19장: 로케일

**5부 — 운영체제와 대화하기. 선행 조건: 로케일을 만들 때 쓰는 할당자(allocator)는
[2장](manual-02-allocation-ko.md), 달력은 [18장](manual-18-calendars-ko.md).**
**이 장을 마치면** 숫자와 돈, 날짜와 시각을 그 지역이 쓰는 대로, 여러 지역을 동시에 쓸 수 있고, 수에 붙는 말과
문장을 지역마다의 방식으로 쓸 수 있으며, 자료가 어디서 오는지 말할 수 있다.

이 장은 **proven_locale**의 `locale.h`와 `locale_ready.h`를 다룬다.

## 목차

1. [현재 로케일은 없다](#1-현재-로케일은-없다)
2. [준비된 로케일](#2-준비된-로케일)
3. [만들기](#3-만들기)
4. [쓰기](#4-쓰기)
5. [다른 달력](#5-다른-달력)
6. [자료가 오는 곳](#6-자료가-오는-곳)
7. [복수형, 메시지, 목록, 지금부터의 시간](#7-복수형-메시지-목록-지금부터의-시간)

## 1. 현재 로케일은 없다

C에는 프로세스마다 로케일이 하나다. `setlocale`은 묻지도 않은 코드까지 포함해 프로그램의 모든 `printf`와
`strtod`가 쓰고 읽는 방식을 바꾸고, 한국인과 독일인에게 동시에 답하는 서버는 잠금 아래에서 둘을 오가야 한다.
여기서는 지역이 객체이고, 지역에 따라 결과가 달라지는 함수가 그것을 받는다. 할당하는 함수가 할당자를 받는 것과
같다. 다른 것은 바뀌지 않는다. `{}`와 파서들은 그대로다.

| 할당자 | 로케일 |
|---|---|
| `proven_allocator_t`: 메모리가 어디서 오는가 | `proven_locale_source_t`: 로케일이 어디서 오는가 |
| `proven_arena_t`: 그것으로 만든 객체 | `proven_locale_t`: 그것으로 만든 객체 |
| 기본값이 없다 | 기본값도, 현재의 것도 없다 |

다른 점이 하나 있다. 할당자는 쓰면 변하지만 로케일은 변하지 않는다. 몇 개의 스레드(thread)가 함께 써도 되고 잠글
것이 없다.

## 2. 준비된 로케일

`locale_ready.h`에는 CLDR의 로케일 657개가 저마다 객체로 있고(`proven_locale_ko`, `proven_locale_en_GB`,
`proven_locale_zh_Hant_HK`), 언어에 기본 지역을 붙인 이름도 있다(`proven_locale_ko_KR`은 `proven_locale_ko`다).
`const`이고 할당이 필요 없으며, 프로그램은 이름을 부른 언어만 링크한다. 한국어와 루트는 합쳐 약 4.1 KB다.

<!-- example: manual/examples/ko/ex_19_locale.c -->
```c
#include "proven/locale.h"
#include "proven/locale_ready.h"

/*
 * 여러 지역을 동시에, 그에 따라 달라지는 함수에 하나씩 넘긴다.
 */

int main(void) {
    proven_allocator_t heap = proven_heap_allocator();
    const proven_datetime_t when = { .year = 2026, .month = 1, .day = 5, .hour = 15, .min = 4, .sec = 9 };

    /* 준비된 것: 할당이 없고, 한 줄에 둘을 쓴다. */
    proven_println("{} / {}", PROVEN_ARG_MONEY(&proven_locale_fr, 199950, "EUR"), PROVEN_ARG_DATE(&proven_locale_ko, &when, PROVEN_LOCALE_DATE_FULL));
    proven_println("{} / {}", PROVEN_ARG_TIME(&proven_locale_en, &when, PROVEN_LOCALE_TIME_SHORT), PROVEN_ARG_INT(&proven_locale_hi, 1234567));

    /* 만든 것: 소스에서 태그로 찾아 옵션을 덧씌우고, 블록 하나에 온전히 담는다. */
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

    /* 숫자 표기는 numfmt다. 쓸 때도 읽을 때도 쓴다. */
    const proven_numfmt_t f = proven_locale_numfmt(de);
    double v = 0;
    EXAMPLE_REQUIRE(proven_numfmt_parse_f64(&f, PROVEN_LIT("1.234,5"), NULL, &v) == PROVEN_OK && v == 1234.5, "a number read");
    proven_locale_destroy(heap, de);

    /* 다른 달력을, 로케일의 언어로. */
    const proven_locale_names_t *const names[] = { &proven_locale_names_hebrew };
    const proven_locale_options_t hebrew = { .tag = PROVEN_LIT("en"), .calendar = &proven_calendar_hebrew, .names = names, .name_count = 1 };
    proven_locale_t *en = NULL;
    EXAMPLE_REQUIRE(proven_locale_create(heap, proven_locale_source_all(), &hebrew, &en) == PROVEN_OK, "English over the Hebrew calendar");
    proven_println("{}", PROVEN_ARG_DATE(en, &when, PROVEN_LOCALE_DATE_LONG));
    proven_locale_destroy(heap, en);

    /* 파일은 조심해서 읽는다. 밖에서 온 것은 무엇이든 될 수 있다. */
    proven_locale_file_t *file = NULL;
    EXAMPLE_REQUIRE(proven_locale_file_open(heap, proven_mem_view_from_u8(PROVEN_LIT("not locales")), &file) == PROVEN_ERR_INVALID_FORMAT, "bytes that are not");
    const proven_locale_chain_t either = { proven_locale_source_file(file), source };
    EXAMPLE_REQUIRE(proven_locale_create(heap, proven_locale_source_chain(&either), &wanted, &de) == PROVEN_OK, "the next source answers");
    proven_locale_destroy(heap, de);
    proven_locale_file_close(heap, file);
    return EXAMPLE_OK();
}
```

## 3. 만들기

`proven_locale_create`는 소스에서 태그로 로케일을 찾아 호출자의 옵션을 덧씌우고, 모두를 호출자의 할당자가 준 블록
하나에 복사한다. 그 뒤의 객체는 아무것에도 기대지 않는다. 소스는 사라져도 된다.

| | |
|---|---|
| `proven_locale_source_list(&list)` | 프로그램이 이름을 부른 준비된 로케일들. |
| `proven_locale_source_all()` | 전부. 약 680 KB가 링크된다. |
| `proven_locale_source_file(file)` | 파일의 것들(6절). |
| `proven_locale_source_chain(&pair)` | 한 소스, 그리고 거기 없는 것은 다른 소스에서. |
| `proven_locale_create(alloc, source, &options, &l)` | `NOT_FOUND`, 태그나 옵션이 아니면 `INVALID_ARG`, `UNSUPPORTED`, `NOMEM`. |
| `proven_locale_destroy(alloc, l)` | 만들 때의 할당자로. |

- **태그**는 대소문자를 가리지 않고 `_`도 된다. 문자를 적지 않으면 흔히 쓰는 문자다. `zh-TW`는
  `zh-Hant-TW`다.
- **없는 로케일에는 부모가 답한다.** `de-LI`에는 `de`가 답하고, `l->tag`이 누가 답했는지 말한다. `exact`이면
  `NOT_FOUND`다. 다른 언어나 다른 문자의 로케일이 답하는 일은 없다.
- **옵션**: `number`(`proven_numfmt_t`), `hours`, `first_weekday`, `currency`, `calendar`. 태그의 `-u-` 부분도
  따른다: `ar-EG-u-nu-latn-hc-h23`. 옵션이 태그보다 앞선다.

틀림 - 프로그램 깊은 곳에서 환경의 로케일을 읽는다:

```text
const char *tag = getenv("LANG");      /* 틀림: 한 사용자에게 줄 답이, 누가 서버를 켰는지에 달린다 */
```

옳음 - 프로그램의 가장자리(요청의 헤더, 설정)에서 정하고 객체를 넘겨준다.

## 4. 쓰기

| 함수 | 쓰는 것 |
|---|---|
| `proven_locale_date(l, &t, style, out, &n)` | 날짜: `FULL`, `LONG`, `MEDIUM`, `SHORT`, 그리고 날짜의 일부. |
| `proven_locale_time(l, &t, style, out, &n)` | 하루 중의 시각. 그 지역의 시간제 또는 요청한 시간제로. |
| `proven_locale_datetime(l, &t, date, time, out, &n)` | 둘을 그 지역이 잇는 대로. |
| `proven_locale_money(l, minor, code, style, out, &n)` | 돈: 통화의 가장 작은 단위의 정수이며, double이 아니다. |
| `proven_locale_percent(l, v, decimals, out, &n)` | 0.25는 25%. |
| `proven_locale_numfmt(l)` | 숫자 표기. `proven_numfmt_*`([8장](manual-08-fmt-scan-ko.md))로 쓰고 읽는다. |
| `proven_locale_month_name`, `_weekday_name` | 이름만. 날짜 안에 서지 않을 때는 `alone`. |
| `proven_locale_first_weekday`, `_hours`, `_currency`, `_currency_digits` | 그 지역이 하는 방식. |

모두 자르지 않고 거절한다. `OUT_OF_BOUNDS`이면 `out`의 어떤 것도 쓰지 않는다. 한 줄의 글에서는 인자가 자기 지역을
지닌다: `PROVEN_ARG_MONEY`, `PROVEN_ARG_DATE`, `PROVEN_ARG_TIME`, `PROVEN_ARG_INT`(그 아래는
`proven_locale_money_render`, `_date_render`, `_time_render`, `_int_render`).

**쓴 것은 사람을 위한 것이다.** CLDR은 한 해에 두 번 형식을 바꾼다. 파싱하지 말고, 시험에서 비교하지도 말라. 그
안의 공백은 줄바꿈 없는 공백일 수 있고, 아랍어와 히브리어 형식에는 방향 표시가 들어 있다. 읽기는 숫자만 된다.
프로그램이 읽을 날짜는 [RFC 3339](manual-05-hosted-services-ko.md)의 것이다.

## 5. 다른 달력

로케일은 날짜를 쓸 달력을 가리킨다. 옵션이나 태그(`-u-ca-`)가 달리 말하지 않으면 그레고리력이다. 다른 달력의 달과
연호의 이름은 모든 언어의 것이 달력마다 표 하나로 있다(`proven_locale_names_hebrew` 등). 보여 줄 것의 이름을 부르면
팩토리가 필요한 것만 가져간다. 없으면 연호를 쓰지 않고, 그레고리력과 다른 달은 이름이 설 자리에서 `UNSUPPORTED`다.

윤달, 히브리 숫자, 중국력의 날, 일본 연호의 첫해는 그것을 읽는 사람들이 쓰는 대로 쓴다. 중국과 한국 음력의 연도는
그해 자체다. CLDR의 짧은 형식은 예순 해 주기의 몇째 해인지를 쓴다.

## 6. 자료가 오는 곳

표는 CLDR의 것(`PROVEN_LOCALE_CLDR_VERSION`)이며 `scripts/generate_locale_data.py`가 만든다. 이 스크립트는 같은 것을
파일로도 쓴다. `proven_locale_file_open(alloc, bytes, &file)`이 그것을 읽으므로, 새 CLDR을 쓰려고 프로그램을 다시
만들 필요가 없다. 열 때 전부 검사하고(파일은 어디서든 올 수 있다) 블록 하나에 복사한다: `INVALID_FORMAT`, 뒤의
형식이면 `UNSUPPORTED`, `NOMEM`. `proven_locale_file_close`가 해제하며, 거기서 만든 로케일은 남는다. 생성기는
7절의 자료를 담은 형식 2를 쓴다. 형식 1의 파일(v0.128.0의 것)도 여전히 읽으며, 그 로케일에 대해 7절의 호출은
`UNSUPPORTED`로 답한다.

모든 로케일의 날짜, 시각, 숫자, 퍼센트, 돈을 같은 CLDR 자료로 ICU와 대조했다: 로케일 628개의 글 약 134,000개와, 열한
달력의 날짜 141,000개. ICU에 내장된 자료가 CLDR이 발표한 것과 다른 곳(25개 로케일의 돈, 두 로케일의 시간제)과
패턴의 실수가 알려진 곳에서만 다르다.

**여기 없는 것:** 정렬, 통화와 시간대의 이름, 날짜 읽기.

## 7. 복수형, 메시지, 목록, 지금부터의 시간

"1 file", "2 files": 영어는 수에 따라 낱말의 형태가 둘이고, 러시아어는 넷, 아랍어는 여섯, 한국어는 하나다. 프랑스어는
영어가 1만 따로 두는 자리에 0과 1을 함께 둔다. 수와 낱말을 손으로 잇는 프로그램은 한 언어에서만 맞다. 여기서는 지역이
어떤 형태인지 말해 주고, 메시지로 번역자가 문장 전체를 쓴다.

<!-- example: manual/examples/ko/ex_19_messages.c -->
```c
#include "proven/locale.h"
#include "proven/locale_ready.h"

/*
 * 수를 따르는 말을 지역마다의 방식으로: 복수형, 메시지, 목록, 지금부터의 시간.
 */

static void say(const proven_locale_t *l, proven_u8str_view_t pattern, const proven_locale_msg_arg_t *args, proven_size_t n) {
    proven_byte_t buf[256];
    proven_size_t used = 0;
    EXAMPLE_REQUIRE(proven_locale_message(l, pattern, args, n, (proven_mem_mut_t){ .ptr = buf, .size = sizeof buf }, &used) == PROVEN_OK, "a message");
    proven_println("{}", PROVEN_ARG(((proven_u8str_view_t){ .ptr = buf, .size = used })));
}

int main(void) {
    /* 수가 갖는 형태는 보이는 대로의 수에 따른다: 1 file이지만 1.0 files. */
    proven_locale_plural_t form = PROVEN_LOCALE_PLURAL_OTHER;
    EXAMPLE_REQUIRE(proven_locale_plural(&proven_locale_en, PROVEN_LIT("1"), false, &form) == PROVEN_OK && form == PROVEN_LOCALE_PLURAL_ONE, "1 is one");
    EXAMPLE_REQUIRE(proven_locale_plural(&proven_locale_en, PROVEN_LIT("1.0"), false, &form) == PROVEN_OK && form == PROVEN_LOCALE_PLURAL_OTHER, "1.0 is not");
    EXAMPLE_REQUIRE(proven_locale_plural_int(&proven_locale_ru, 22, false) == PROVEN_LOCALE_PLURAL_FEW, "Russian has more forms");
    EXAMPLE_REQUIRE(proven_locale_plural_int(&proven_locale_en, 3, true) == PROVEN_LOCALE_PLURAL_FEW, "and ordinals: 3rd");
    EXAMPLE_REQUIRE(proven_locale_plural_forms(&proven_locale_ar, false) == 0x3f, "what an Arabic translator must write: all six");
    EXAMPLE_REQUIRE(proven_locale_plural_range(&proven_locale_ru, PROVEN_LOCALE_PLURAL_ONE, PROVEN_LOCALE_PLURAL_FEW) == PROVEN_LOCALE_PLURAL_FEW, "1-3 takes the form of its end in Russian");

    /* 메시지: 번역자가 문장 전체를 쓴다. 형태와 어순까지. */
    const proven_u8str_view_t files = PROVEN_LIT("{count, plural, =0 {No files} one {# file} other {# files}} in {folder}");
    proven_locale_msg_arg_t args[] = {
        { .name = PROVEN_LIT("count"), .kind = PROVEN_LOCALE_MSG_INT, .v.i = 1234 },
        { .name = PROVEN_LIT("folder"), .kind = PROVEN_LOCALE_MSG_TEXT, .v.text = PROVEN_LIT("Documents") },
    };
    say(&proven_locale_en, files, args, 2);
    say(&proven_locale_de, files, args, 2);
    const proven_locale_msg_arg_t place[] = { { .kind = PROVEN_LOCALE_MSG_INT, .v.i = 23 } };
    say(&proven_locale_en, PROVEN_LIT("{0, selectordinal, one {#st} two {#nd} few {#rd} other {#th}} place"), place, 1);

    /* 패턴은 내보내기 전에 검사한다. 어디가 틀렸는지 알려 준다. */
    proven_size_t at = 0;
    EXAMPLE_REQUIRE(proven_locale_message_check(PROVEN_LIT("{count, plural, one {# file}}"), &at) == PROVEN_ERR_INVALID_FORMAT && at == 28, "plural needs other");
    EXAMPLE_REQUIRE(proven_locale_message(&proven_locale_en, PROVEN_LIT("{nobody}"), args, 2, (proven_mem_mut_t){ 0 }, &at) == PROVEN_ERR_NOT_FOUND, "an argument not given");

    /* 목록과 지금부터의 시간. */
    const proven_u8str_view_t cities[] = { PROVEN_LIT("Seoul"), PROVEN_LIT("Busan"), PROVEN_LIT("Incheon") };
    proven_byte_t buf[128];
    proven_size_t n = 0;
    const proven_mem_mut_t out = { .ptr = buf, .size = sizeof buf };
    EXAMPLE_REQUIRE(proven_locale_list(&proven_locale_es, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, cities, 3, out, &n) == PROVEN_OK, "Seoul, Busan e Incheon");
    proven_println("{}", PROVEN_ARG(((proven_u8str_view_t){ .ptr = buf, .size = n })));
    EXAMPLE_REQUIRE(proven_locale_relative(&proven_locale_ko, -1, PROVEN_LOCALE_UNIT_DAY, true, out, &n) == PROVEN_OK, "a word where there is one");
    proven_println("{}", PROVEN_ARG(((proven_u8str_view_t){ .ptr = buf, .size = n })));
    EXAMPLE_REQUIRE(proven_locale_relative(&proven_locale_en, 3, PROVEN_LOCALE_UNIT_HOUR, true, out, &n) == PROVEN_OK, "in 3 hours");
    proven_println("{}", PROVEN_ARG(((proven_u8str_view_t){ .ptr = buf, .size = n })));
    return EXAMPLE_OK();
}
```

| 함수 | 하는 일 |
|---|---|
| `proven_locale_plural(l, number, ordinal, &form)` | 쓰인 그대로 ASCII로 준 수의 형태: `"1"`, `"1.50"`, `"1.2e6"`. 그런 수가 아닌 글이면 `INVALID_ARG`. |
| `proven_locale_plural_int(l, n, ordinal)` | 정수에 대해 같은 것. |
| `proven_locale_plural_range(l, start, end)` | "1-3일"의 형태를 양 끝의 형태로부터. |
| `proven_locale_plural_forms(l, ordinal)` | 그 언어에 있는 형태들, 하나에 한 비트: 번역자가 써야 할 것. |
| `proven_locale_message(l, pattern, args, n, out, &n)` | ICU MessageFormat 패턴으로 만든 메시지. |
| `proven_locale_message_check(pattern, &at)` | 패턴이 바른지, 아니면 어디가 틀렸는지. 로케일이 필요 없다. |
| `proven_locale_list(l, kind, width, items, n, out, &n)` | "A, B, and C": `AND`, `OR`, `UNIT`, 세 가지 너비. |
| `proven_locale_relative(l, amount, unit, words, out, &n)` | "3일 전", "2시간 후". `words`이면 그 지역에 낱말이 있는 곳에서 "어제". |

- **형태는 보이는 대로의 수의 것이다.** 영어에서 1은 `ONE`이고 1.0은 `OTHER`다. 쓰일 글을 주거나, 메시지에서는
  `DEC` 인자를 주라. 그 `#`과 형태가 같은 숫자에서 나온다.
- **패턴**은 ICU MessageFormat의 것이다: `{x}`, `integer`나 `percent`를 붙인 `{x, number}`, `short`부터 `full`까지의
  `{x, date, short}`, `short`나 `medium`의 `{x, time, short}`, `{x, money}`, `offset:`과 `=n`을 쓰는 `plural`,
  `selectordinal`, `select`. `#`은 plural의 수에서 offset을 뺀 것이며, 그 지역의 숫자로 쓴다. `''`는 아포스트로피이고,
  중괄호 앞의 하나는 인용을 시작한다. 스켈레톤(`::`), `choice`, `spellout`은 그냥 넘기지 않고 거절한다.
- **인자**에는 종류가 있다: `INT`, `DEC`(숫자와 소수 자릿수: 150과 2는 1.50), `TEXT`, `DATE`, `MONEY`. `{0}`은 처음
  준 것, `{count}`는 그 이름의 것이다. 틀린 패턴은 인자와 상관없이 `INVALID_FORMAT`, 주지 않은 인자는 `NOT_FOUND`,
  종류가 맞지 않는 인자는 `INVALID_ARG`다.
- **패턴을 어디에 두는지**는 프로그램의 몫이다. 표든, 자기 파일이든, gettext의 것이든. 여기에는 카탈로그가 없다.
- **목록**은 그 지역이 잇는 대로 잇되, ICU의 두 예외를 따른다. 스페인어 "y"는 "i" 소리 앞에서 "e"가, "o"는 "o" 소리
  앞에서 "u"가 된다. 히브리어 vav(U+05D5)는 히브리 문자가 아닌 낱말 앞에서 하이픈을 붙인다.
- **어느 단위로 말할지**("59분 전"인지 "1시간 전"인지)는 호출자가 정한다.

모두 CLDR 48.2의 자료로 ICU 78과 대조했다. 로케일 563개에서, 0부터 200까지와 소수 17개의 복수형(기수와 서수)
245,000건, 범위 7,900건, 아홉 종류의 목록 88,000건, 지금부터의 시간 108,000건이며, 다른 것은 없다. 메시지는 이
부분들로 이루어지며, 메시지 자체의 규칙은 시험이 확인한다.
