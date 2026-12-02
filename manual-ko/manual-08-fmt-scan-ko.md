# Chapter 8: Formatting and Scanning (v0.128.0)

이 장은 `fmt.h`와 `scan.h`에 대한 상세 레퍼런스다.
Chapter 3은 더 짧은 개요와 일상적인 예제를 제공한다.
이 장은 정확한 문법, 파라미터 형태, 반환값, 그리고 호출자가 흔히 실수하는 지점에 초점을 맞춘다.

## 목차
1. [Design model](#1-설계-모델)
2. [Formatter data model](#2-포매터-데이터-모델)
3. [Formatter constructors and selectors](#3-포매터-생성자와-선택자)
4. [Format string grammar](#4-형식-문자열-문법)
5. [Formatting APIs](#5-형식화-api)
5.1. [Formatting a type of your own](#51-내가-만든-타입-형식화하기)
6. [Console print helpers](#6-콘솔-출력-헬퍼)
7. [Scanner data model](#7-스캐너-데이터-모델)
8. [Scanner primitive APIs](#8-스캐너-기본-api)
9. [Scan argument model](#9-스캔-인자-모델)
10. [Structural scan grammar](#10-구조적-스캔-문법)
11. [Scan formatting APIs](#11-스캔-형식화-api)
11.1. [Scan error code guide and recovery](#111-스캔-에러-코드-안내와-복구)
12. [Examples and misuse cases](#12-예제와-오용-사례)
13. [Freestanding and build-mode notes](#13-프리스탠딩과-빌드-모드-참고)

## 1. 설계 모델
### 타입을 두 번 쓰지 않는 이유

이 장의 두 절반은 모두 한 가지를 없애기 위해 존재한다. 프로그래머가 타입을 말하는데 컴파일러가 그것을
값과 대조해 볼 수 없는 자리다.

`printf("%d", x)`는 타입을 두 번 말한다 — 한 번은 `%d`로, 한 번은 `x`를 넘기면서 — 그리고 varargs가
두 번째를 지워버리므로 아무것도 둘을 비교할 수 없다. `scanf("%d", &x)`는 더 나쁘다. 포맷이 어떻게
파싱할지 *그리고* 포인터를 통해 무엇을 쓸지를 둘 다 결정하므로, 불일치는 헛소리를 출력하는 대신 메모리를
망가뜨린다. 둘은 반대 방향에서 온 같은 결함이고, 둘 다 조용히 컴파일된다.

여기서 플레이스홀더는 **타입을 전혀 담지 않는다**. `{}`는 위치를 표시할 뿐이고, 타입은 포매팅 쪽에서는
`PROVEN_ARG(x)`, 스캐닝 쪽에서는 `PROVEN_SCAN_ARG(&x)`에서 오며, 둘 다 인자의 정적 타입에 대해
컴파일 시점에 `_Generic`으로 결정된다. `:` 뒤의 spec은 표현만 제어한다 — width, fill, 정렬, 정밀도,
진법 — 결코 해석을 제어하지 않는다. 문자열에 타입을 쓴 적이 없으므로 `%d`냐 `double`이냐를 틀릴
여지가 없다.

두 번째 설계 결정은 **어느 쪽도 버퍼를 소유하지 않는다**는 것이다. 포매팅은 여러분이 제공한 목적지에
덧붙이고 들어가지 않으면 거부한다. 스캐닝은 여러분이 제공한 뷰(view)에서 읽고 여러분이 읽을 수 있는 커서를
옮긴다. 할당자(allocator)를 건네지 않는 한 여기서는 아무것도 할당하지 않으며, 바로 그 점이 이 장 전체가
프리스탠딩(freestanding) 빌드에서 동작하게 만든다(§13).

포매팅 측면과 스캐닝 측면은 정반대의 문제를 해결한다.

- 포매팅은 타입이 있는 값을 받아 텍스트로 렌더링한다.
- 스캐닝은 텍스트를 받아 타입이 있는 값을 기록한다.

이 프로젝트는 양쪽 모두 의도적으로 작게 유지한다.

- 포매팅은 간결한 플레이스홀더 언어, positional 재사용, 단순한 정렬(alignment), width, 그리고 숫자 값에 대한 hex 렌더링을 지원한다.
- 스캐닝은 타입이 있는 목적지 포인터, 엄격한 플레이스홀더 개수 검사, 16진 정수를 위한 `{:x}`, scanf의 실수 글자(`{:f}`, `{:e}`, `{:g}`), 그리고 공백 축약(whitespace collapsing)을 포함한 리터럴 매칭을 지원한다.
- 어느 쪽도 완전한 `printf`나 `scanf` 복제를 목표로 하지 않는다.

실용적인 결과로, 이 API들은 대규모 범용 포맷 엔진보다 추론하기 쉬우면서도, 문법은 일반적인 시스템 코드 작업에 충분히 표현력이 있다.

## 2. 포매터 데이터 모델
### `proven_fmt_result_t`

```text
typedef struct {
proven_err_t  err;
proven_size_t written;
proven_size_t required;
} proven_fmt_result_t;
```

의미:

- `err`: 연산의 상태 코드.
- `written`: 목적지에 실제로 기록된 바이트 수.
- `required`: 전체 포맷 출력에 필요한 총 바이트 수.

먼저 `err`를 사용하라. 나머지 필드는 잘림(truncating)이나 부분적으로 성공한 연산에서 가장 유용하다.

성공한 result는 다음과 같은 모습이다.

```c
proven_result_u8str_t rs = proven_u8str_create(alloc, 64);
if (proven_is_ok(rs.err)) {
    proven_u8str_t s = rs.value;

    proven_fmt_result_t r = proven_u8str_append_fmt_trunc(
        &s,
        "hello {}",
        PROVEN_ARG("world")
    );
    if (proven_is_ok(r.err)) {
        proven_println("{}", PROVEN_ARG(proven_u8str_as_view(&s)));
    }

    proven_u8str_destroy(alloc, &s);
}
```

잘림이 발생한 result도 얼마나 더 많은 공간이 필요했는지는 여전히 알려줄 수 있다.
여기서는 목적지를 일부러 너무 작게 만들었으므로 `written`이 `required`에
못 미치게 되며, 그럼에도 문자열은 여전히 유효하다.

```c
proven_result_u8str_t rs = proven_u8str_create(alloc, 8);   /* on purpose: too small */
if (proven_is_ok(rs.err)) {
    proven_u8str_t s = rs.value;

    proven_fmt_result_t r = proven_u8str_append_fmt_trunc(
        &s,
        "name={} score={}",
        PROVEN_ARG("ada"),
        PROVEN_ARG(42)
    );
    /* r.written is what fit; r.required is what the whole output needed. */
    proven_println("wrote {} of {} bytes",
                   PROVEN_ARG(r.written), PROVEN_ARG(r.required));

    proven_u8str_destroy(alloc, &s);
}
```

### `proven_arg_type_t`

```text
typedef enum {
PROVEN_ARG_NONE,
PROVEN_ARG_I32,
PROVEN_ARG_U32,
PROVEN_ARG_I64,
PROVEN_ARG_U64,
#ifndef PROVEN_FMT_NO_FLOAT
PROVEN_ARG_F64,
#endif
PROVEN_ARG_CSTR,
PROVEN_ARG_STR_VIEW,
PROVEN_ARG_DATETIME,
PROVEN_ARG_PTR,
PROVEN_ARG_FN,
} proven_arg_type_t;
```

포매터는 현재 다음 값 클래스들을 인식한다.

- signed 32비트 정수
- unsigned 32비트 정수
- signed 64비트 정수
- unsigned 64비트 정수
- 부동소수점 값 (`PROVEN_FMT_NO_FLOAT`가 정의되지 않은 경우)
- 신뢰할 수 있는 C 문자열
- 빌려 쓰는(borrowed) U8 문자열 뷰
- datetime
- 객체 포인터
- 함수 포인터

### `proven_arg_t`

```text
typedef struct {
proven_arg_type_t type;
union {
proven_i32 i32;
proven_u32 u32;
proven_i64 i64;
proven_u64 u64;
double f64;
const char *cstr;
proven_u8str_view_t str_view;
proven_datetime_t datetime;
const void *ptr;
void (*fn)(void);
} value;
} proven_arg_t;
```

union 필드는 선택된 `type`과 일치해야 한다.
union 필드를 잘못 채워 놓고 포매터가 알아서 추측해 주기를 바라며 `proven_arg_t`를 억지로 만들지 마라.

잘못된 예:

```text
proven_arg_t arg = {0};
arg.type = PROVEN_ARG_I64;
arg.value.u64 = 123; /* wrong: type and union field do not match */
```

올바른 예:

```c
proven_arg_t arg = proven_arg_i64(123);
(void)arg;   /* pass it to a formatting macro; PROVEN_ARG(arg) accepts it as-is */
```

## 3. 포매터 생성자와 선택자
### 생성자 요약
| API | 파라미터 | 반환 | 의도 |
|---|---|---|---|
| `proven_arg_none(void)` | 없음 | `proven_arg_t` | 내부 sentinel 값. |
| `proven_arg_i32(int v)` | signed 정수 | `proven_arg_t` | 32비트 signed 정수로 렌더링. |
| `proven_arg_u32(unsigned int v)` | unsigned 정수 | `proven_arg_t` | 32비트 unsigned 정수로 렌더링. |
| `proven_arg_i64(long long v)` | 넓은 signed 정수 | `proven_arg_t` | 64비트 signed 정수로 렌더링. |
| `proven_arg_u64(unsigned long long v)` | 넓은 unsigned 정수 | `proven_arg_t` | 64비트 unsigned 정수로 렌더링. |
| `proven_arg_f64(double v)` | 부동소수점 값 | `proven_arg_t` | float 포매팅이 비활성화되지 않은 한, 부동소수점 텍스트로 렌더링. |
| `proven_arg_cstr(const char *v)` | 신뢰할 수 있는 live C 문자열 | `proven_arg_t` | NUL로 종료되는 C 문자열을 렌더링. |
| `proven_arg_cstr_n(const char *v, proven_size_t max_len)` | 경계가 있을 수 있는 C 문자열 | `proven_arg_t` | NUL을 찾되 `max_len`까지만 렌더링. |
| `proven_arg_str_view(proven_u8str_view_t v)` | 빌려온 U8 뷰 | `proven_arg_t` | NUL 종료를 가정하지 않고 빌려온 뷰를 렌더링. |
| `proven_arg_datetime(proven_datetime_t v)` | datetime 값 | `proven_arg_t` | 포매터의 datetime 규칙으로 datetime을 렌더링. |
| `proven_arg_ptr(const void *v)` | 객체 포인터 | `proven_arg_t` | 포인터 값을 렌더링. |
| `proven_arg_fn(void (*v)(void))` | 함수 포인터 | `proven_arg_t` | 원시 함수 포인터 표현을 렌더링. |
| `proven_arg_ucstr(const unsigned char *v)` | unsigned-char 문자열 | `proven_arg_t` | `proven_arg_cstr`에 대한 편의 래퍼. |
| `proven_arg_identity(proven_arg_t v)` | 기존 argument 객체 | `proven_arg_t` | 통과(pass-through) 헬퍼. |
| `proven_arg_bool(bool v)` | boolean | `proven_arg_t` | `1` / `0`이 아니라 `true` / `false`를 단어로 렌더링. |
| `proven_arg_char(char v)` | 문자 하나 | `proven_arg_t` | **문자**를 렌더링. 이것이 바로 `char` 변수는 문자로 렌더링되는데 리터럴 `PROVEN_ARG('Z')`는 여전히 `90`으로 렌더링되는 이유다. C에서 `'Z'`는 `int` 타입이며, 어떤 `_Generic`으로도 이것을 숫자 90과 구별할 수 없다. |
| `proven_arg_custom(const void *v, proven_fmt_custom_fn fn)` | 어떤 타입이든 | `proven_arg_t` | 라이브러리가 전혀 알지 못하는 타입을, 당신이 제공하는 함수를 통해 렌더링. [Formatting a user-defined type](#51-내가-만든-타입-형식화하기) 참조. |

### `PROVEN_ARG(x)`

`PROVEN_ARG(x)`는 통상적인 진입점이다.
`_Generic`을 사용하여 컴파일러가 `x`의 타입으로부터 생성자를 고른다.

현재 매핑은 다음과 같다.

- `_Bool`, `char`, `signed char`, `short`, `int` -> `proven_arg_i32`
- `unsigned char`, `unsigned short`, `unsigned int` -> `proven_arg_u32`
- `long`, `long long` -> `proven_arg_i64`
- `unsigned long`, `unsigned long long` -> `proven_arg_u64`
- `double`, `float` -> `proven_arg_f64` (`PROVEN_FMT_NO_FLOAT`가 정의되지 않은 경우)
- `const char *`, `char *` -> `proven_arg_cstr`
- `unsigned char *`, `const unsigned char *` -> `proven_arg_ucstr`
- `void *`, `const void *` -> `proven_arg_ptr`
- `proven_u8str_view_t` -> `proven_arg_str_view`
- `proven_datetime_t` -> `proven_arg_datetime`
- `proven_arg_t` -> `proven_arg_identity`

중요한 결과:

- `PROVEN_ARG`는 함수 포인터를 선택하지 않는다.
- 함수 포인터에는 `PROVEN_ARG_FN(f)`를 사용하라.

잘못된 예:

```text
void helper(void) {}
proven_u8str_append_fmt_grow(alloc, &s, "{}", PROVEN_ARG(helper)); /* wrong */
```

올바른 예:

```c
void helper(void);   /* whatever function you want to print the address of */

proven_result_u8str_t rs = proven_u8str_create(alloc, 64);
if (proven_is_ok(rs.err)) {
    proven_fmt_result_t r = proven_u8str_append_fmt_grow(alloc, &rs.value, "{}",
                                                         PROVEN_ARG_FN(helper));
    (void)r;
    proven_u8str_destroy(alloc, &rs.value);
}
```

### `PROVEN_ARG_FN(f)`

이 매크로는 호출자가 함수 포인터를 `void *`로 캐스팅하지 않고도 넘길 수 있도록 존재한다.
`proven_arg_fn`을 감싼 작은 안전 래퍼다.

예:

```c
void helper(void);

proven_result_u8str_t rs = proven_u8str_create(alloc, 64);
if (proven_is_ok(rs.err)) {
    proven_u8str_t s = rs.value;

    proven_fmt_result_t r = proven_u8str_append_fmt_grow(
        alloc,
        &s,
        "callback = {}",
        PROVEN_ARG_FN(helper)
    );
    if (!PROVEN_FMT_IS_OK(r)) {
        proven_eprintln("formatting the callback failed");
    }

    proven_u8str_destroy(alloc, &s);
}
```

### `PROVEN_ARG_CSTR_N(v, max_len)`

이 매크로는 경계가 있는 문자열 헬퍼다.
소스가 완전히 신뢰할 수 있는 C 문자열이 아닐 수 있지만 여전히 C 문자열과 유사한 입력 처리를 원할 때 사용하라.

이 매크로는 `max_len`까지만 NUL을 탐색한 뒤 경계 지어진 접두부를 뷰로서 포매팅한다.

좋은 사용 사례 - `buf`가 통신선(wire)에서 들어왔으므로 NUL 종료가 전혀 보장되지 않는 경우:

```c
char buf[128];                       /* filled from an untrusted source */
(void)proven_mem_copy(buf, sizeof buf, proven_mem_view_from_u8(PROVEN_LIT("payload")));

proven_result_u8str_t rs = proven_u8str_create(alloc, 64);
if (proven_is_ok(rs.err)) {
    proven_fmt_result_t r = proven_u8str_append_fmt_grow(
        alloc,
        &rs.value,
        "payload={}",
        PROVEN_ARG_CSTR_N(buf, sizeof buf)   /* looks for NUL only within 128 bytes */
    );
    (void)r;
    proven_u8str_destroy(alloc, &rs.value);
}
```

나쁜 사용 사례:

```text
const char *buf = get_network_buffer();
proven_u8str_append_fmt_grow(alloc, &s, "{}", PROVEN_ARG(buf)); /* wrong if buf is not trusted */
```

### 부동소수점 형식화 참고
`PROVEN_FMT_NO_FLOAT`가 정의되면 float 지원은 제네릭 셀렉터에서 제거되고 float 생성자는 사용할 수 없다.
이는 런타임 토글이 아니라 컴파일 시점의 구성 선택이다.

`double`의 기본 `{}` 렌더링은 유한 값에 대해 소수점 이하 6자리 고정 형식을
만들며, 크기가 간결한 형식에 비해 너무 크거나 너무 작으면 과학적 표기(scientific)로
전환된다. 이전 버전과 달리, 이 출력은 이제 **정확하고 정수만 사용하는** 엔진으로
계산된다(`double`/`long double` 근사 없음). 자릿수는 정확히 반올림되므로(round-half-to-even),
`{}`는 같은 값에 대해 `printf("%.6f")` / `%.6e`가 출력하는 것과 일치한다. 다른 형식은
스펙 글자로 고른다(`{:.3}`, `{:f}`, `{:e}`, `{:g}`, `{:r}` - 아래 "부동소수점" 절). 아래에
설명하는 `proven_float_format_*` 정책 API는 같은 형식을 포맷 문법 없이 준다.

### 정확도와 한계
- 기본 `{}` float 출력은 소수점 이하 6자리를 사용하며, 가장 가까운 값으로
  정확히 반올림하되 동점(tie)은 짝수로 처리한다(glibc `%.6f`/`%.6e`와 일치). 어떤
  크기에서도 정확하며, 구성 가능한 큰 정수(big-integer) 용량을 넘어서는
  precision/크기 한계는 없다.
- 라운드트립 직렬화에는 **최단(shortest)** 정책
  (`proven_float_format_options_shortest()`)을 사용하라. 이는 다시 파싱하면 정확히
  같은 값이 되는 가장 짧은 십진 문자열을 방출한다.
- 십진수-double 스캐닝은 IEEE-754 binary64로, 가장 가까운 값으로 반올림하되
  동점은 짝수로 처리하도록 정확히 반올림되며, 호스트의 `strtod`와 비트 단위로 일치한다.
  가장 작은 subnormal에 대한 중간 임계값 아래의 값들은 입력 부호를 보존한 채
  부호 있는 0으로 반올림된다.
- 파서는 `Clinger fast path -> Eisel-Lemire -> 정확한 big-integer 폴백`으로
  계층화되어 있다. 모든 계층이 정확하고 폴백이 최종 판정자이므로, 결과는 모든
  입력에 대해 정확히 반올림된다. 캐시된 거듭제곱 테이블은 생성된 소스다
  (`scripts/generate_float_decimal_tables.py`).
- 정확 폴백 big-integer 용량은 임베디드 타겟을 위해
  `PROVEN_FLOAT_BIGINT_LIMBS`(`include/proven/float_config.h` 참조)로 조정할 수 있다.
  fast path는 big integer를 절대 건드리지 않는다. `PROVEN_FLOAT_DECIMAL_SMALL=1`은 fast path와 그
  표를 빼며 결과는 같다(프리스탠딩 장 8a).
- 검증: 포매터와 파서는 40.8억 개의 모든 유한 `binary32` 값과 25.6억 개의
  무작위 `binary64` 값에 대해 호스트 C 라이브러리와 남김없이 대조 검사되었으며,
  불일치가 하나도 없었다. 알고리즘, 방법론, glibc와의 벤치마크는
  `docs/float-correctness-and-performance.md`를 참조하라.

### 엔진 내부(개념적으로)
API를 사용하는 데 이 내용이 전혀 필요하지 않다. 이는 출력이 왜 신뢰할 수 있는지
알고 싶은 독자를 위한 것이다. 전체 내용은
`docs/float-correctness-and-performance.md`에 있다.

**파싱(십진수 → binary64), 세 계층, 빠른 것 우선.** 결과는 항상 정확히
반올림된다. 계층은 순전히 속도의 계단일 뿐이며, 각 계층은 정확한 답을 보장할 수
있을 때만 선택된다.

1. *Clinger fast path.* 값의 유효 자릿수가 적고 지수가 작을 때, 유효숫자(significand)와
   `10^exp` 모두 `double`로 정확히 표현 가능하므로, 단 한 번의 반올림된
   곱셈/나눗셈이 증명 가능하게 올바르다. 일상적인 대부분의 숫자를 커버한다.
2. *Eisel-Lemire.* 캐시된 10의 거듭제곱과의 64×128비트 고정소수점 곱셈이며,
   결과가 반올림 경계로부터 충분히 멀어 확실한지를 검사한다. 검사가 불확실하면(값이
   중간의 동점 지점에 놓이면) 다음 계층으로 넘어간다.
3. *정확한 big-integer 폴백.* 값을 큰 정수들의 비(`significand`와 `5^q`/`2^q`)로
   구성하고, 후보 `double` 및 그 이웃과 정확히 비교한다. 이것이 동점과 subnormal을
   올바르게 만드는 최종 판정자다. 시드된 ±16-ULP 윈도우가 탐색을 몇 번의 비교로
   유지한다. big-integer 용량은 `PROVEN_FLOAT_BIGINT_LIMBS`로 제한된다. 이 계층만이
   limb를 (스택에) 할당하며, fast path는 여기에 절대 도달하지 않는다.

**포매팅(binary64/32 → 십진수).** 두 엔진, 그 어디에도 `long double` 없음:

- *최단(shortest)* (`proven_float_format_options_shortest()`): **Grisu3** fast path가
  거의 모든 입력에 대해 최소한의 라운드트립 자릿수를 ~90 ns에 만든다. Grisu3가
  최소성을 증명할 수 없는 드문 경우에는 정확한 **Dragon4**(Burger–Dybvig,
  round-to-even) 코어로 폴백한다. 결과는 같은 비트로 다시 파싱되는 유일한 최단
  십진수다.
- *고정 `%f` / 과학적 `%e`* (기본 `{}`와 고정 옵션): 정확한 정수 엔진이 값을
  big-integer `mul_pow5`/시프트로 `10^precision`만큼 스케일링하고, 정수 `divmod`를
  수행한 뒤, round-half-to-even으로 반올림한다. 따라서 어떤 precision과 크기에서도
  glibc와 일치하며, `2^64`/precision 한계가 없다. 극단적인 지수는 실제
  임의정밀도(arbitrary-precision) 연산을 하며 그만큼 느리다(실무에서는 드물다).

### 공개 부동소수점 파싱 API
세 진입점이 하나의 정확히 반올림되는 백엔드를 공유한다.

- `proven_scan_f64(scan)` — `proven_scan_t` 커서로부터 파싱하며, 실패 시 커서를
  복원한다. 네이티브하고 길이로 경계 지어진 경로(NUL 종료 불필요).
- `proven_parse_double_ascii(view)` — `proven_u8str_view_t`로부터 로케일 독립적인
  ASCII 토큰 하나를 파싱하고 소비한 길이를 보고한다.
- `proven_strtod(nptr, endptr)` — C 문자열 위의 `strtod` 스타일 편의 래퍼로, 선행
  ASCII 공백을 건너뛰고 `endptr`을 보고한다.

뒤의 둘은 16진 부동소수도 C의 `strtod`처럼 읽는다. `0x`, 소수점을 둘 수 있는 16진
숫자, 생략할 수 있는 이진 지수 `p`와 십진 숫자(`"0x1.8p3"`은 12, `"0x10"`은 16)이며,
모든 숫자로부터 최근접·짝수 쪽으로 반올림한다. 뒤에 16진 숫자가 없는 `"0x"`는 십진
`0`이고 `x`는 소비하지 않는다. `proven_scan_f64`는 십진수만 읽는다.

binary64에 담기에 너무 큰 수(`"1e400"`, `"0x1p1024"`)는 `proven_parse_double_ascii`에서
`PROVEN_ERR_OVERFLOW`이며, `val`은 부호 있는 무한대, `consumed`는 그 길이다. 그래서
호출자는 수가 아닌 텍스트(`PROVEN_ERR_INVALID_ARG`, `consumed` 0)와 구별할 수 있다.
`proven_strtod`는 무한대를 돌려주고 `ERANGE`를 설정한다. v0.107.3까지 뷰 파서는
오버플로를 `PROVEN_ERR_INVALID_ARG`로 보고했다.

#### 실전 예제: 파싱
```c
#include "proven/scan.h"
#include "proven/float_parse.h"

/* (1) Native, view-based parsing through a scanner cursor. */
proven_scan_t sc = proven_scan_init(proven_u8str_view_from_cstr("3.14159e2 rest"));
proven_result_f64_t r = proven_scan_f64(&sc);
if (r.err == PROVEN_OK) {
    /* r.val == 314.159; the cursor now sits at " rest". */
    proven_println("parsed {}", PROVEN_ARG(r.val));
}

/* (2) strtod-style wrapper for C strings. endptr reports where parsing stopped. */
char *end = NULL;
double v = proven_strtod("  -0.5\t", &end);   /* v == -0.5, *end == '\t' */
(void)v;

/* (3) A hexadecimal float, and a number too large for a double. */
proven_parse_double_result_t h = proven_parse_double_ascii(PROVEN_LIT("0x1.8p3"));
/* h.err == PROVEN_OK, h.val == 12.0, h.consumed == 7 */
proven_parse_double_result_t big = proven_parse_double_ascii(PROVEN_LIT("1e400"));
/* big.err == PROVEN_ERR_OVERFLOW, big.val == +infinity, big.consumed == 5 */
(void)h; (void)big;

/* A trailing exponent marker with no digits stops like strtod: "1e" parses 1,
   leaving endptr at 'e'. Inputs with hundreds of significant digits and extreme
   exponents are still rounded correctly via the exact fallback. */
```

#### 실전 예제: 정책 API로 형식화하기
`proven_float_format_f64_policy` / `_f32_policy`는 호출자 버퍼에 직접 기록하고 기록한
바이트 수를 보고한다. 이들은 절대 할당하지 않는다.

```c
#include "proven/float_format.h"

char buf[64];
proven_size_t n = 0;

/* Shortest round-trippable form: 0.1 -> "0.1" (not "0.10000000000000001"). */
(void)proven_float_format_f64_policy(buf, sizeof buf, 0.1,
    PROVEN_FLOAT_FORMAT_POLICY_RYU,
    proven_float_format_options_shortest(), &n);
/* buf == "0.1", n == 3 */

/* Fixed precision (correctly rounded, round-half-to-even). */
proven_float_format_options_t opt = proven_float_format_options_fixed_default();
opt.precision = 2;
(void)proven_float_format_f64_policy(buf, sizeof buf, 3.14159,
    PROVEN_FLOAT_FORMAT_POLICY_DEFAULT, opt, &n);
/* buf == "3.14" */

/* Always scientific - this is what {:e} selects. Six fractional digits by default,
   a signed two-digit-minimum exponent: exactly what printf's %e prints. */
proven_float_format_options_t sci = proven_float_format_options_scientific();
sci.precision = 2;
(void)proven_float_format_f64_policy(buf, sizeof buf, 42.0,
    PROVEN_FLOAT_FORMAT_POLICY_DEFAULT, sci, &n);
/* buf == "4.20e+01" - where fixed would give "42.00" and shortest "42" */

/* printf's %g - this is what {:g} selects: significant digits (six by default), the fixed
   or the scientific form by the rounded value's exponent, trailing zeros dropped. */
proven_float_format_options_t gen = proven_float_format_options_general();
(void)proven_float_format_f64_policy(buf, sizeof buf, 0.1 + 0.2,
    PROVEN_FLOAT_FORMAT_POLICY_DEFAULT, gen, &n);
/* buf == "0.3" - where shortest gives "0.30000000000000004" */
```

- `PROVEN_FLOAT_FORMAT_POLICY_RYU`는 최단 출력을 선택한다. `DEFAULT`/`SIMPLE`은
  정확한 고정 precision 경로(`%f`, 아주 크거나 작은 크기에서는 `%e`로 전환)를
  선택한다.
- 버퍼가 너무 작으면 `PROVEN_ERR_OUT_OF_BOUNDS`를 반환하며(값은 절대 소리 없이
  잘리지 않는다), 지원되지 않는 정책에는 `PROVEN_ERR_INVALID_ARG`를 반환한다.
- 제네릭 `{}` 포매터(`proven_u8str_append_fmt*`)는 내부적으로 `DEFAULT` 정책을
  사용하므로, 일상적인 로깅에서는 이 API를 직접 호출할 필요가 없다.

### binary64 연산 (`float_ops.h`)

`float_ops.h`(RFC-0054; proven_math, `math/include` 아래)는 답이 정확히 하나인 binary64 연산 - 정확하거나 올바르게 반올림되는
것 - 을 모아 두었고, 컴파일러의 부동소수점 플래그나 FPU와 상관없이 모든 타깃에서 그 답을 낸다.
정수로 비트를 다룬다. 제곱근만은 IEEE 명령이 있는 곳(SSE2, AArch64, WebAssembly)에서 그
명령을 쓰고, 다른 곳에서는 같은 비트를 내는 정수 제곱근을 쓴다. libm도 `errno`도 없고
freestanding에서 쓸 수 있다.

| 함수 | 결과 |
|---|---|
| `proven_float_sqrt(x)` | 올바르게 반올림한 제곱근; -0은 -0, 음수는 NaN `0x7FF8000000000000` |
| `proven_float_floor` `proven_float_ceil` `proven_float_trunc` | 정수 값; 0이 되면 `x`의 부호를 유지(`ceil(-0.5)`는 -0) |
| `proven_float_round(x)` | 가장 가까운 정수, 절반은 0에서 먼 쪽(`round(2.5)`는 3) |
| `proven_float_rint(x)` | 가장 가까운 정수, 절반은 짝수 쪽(`rint(2.5)`는 2) |
| `proven_float_fabs` `proven_float_copysign` | 부호 비트만(signalling NaN은 그대로 남는다) |
| `proven_float_fmin` `proven_float_fmax` | NaN보다 숫자가 이긴다; -0이 +0보다 작다 |
| `proven_float_fmod(x, y)` | 정확한 나머지, `x`의 부호 |
| `proven_float_frexp` `proven_float_ldexp` | 가수와 지수; 비정규수로 들어갈 때 한 번만 반올림하는 스케일 |
| `proven_float_from_i64` | 가장 가까운 짝수(2^53까지 정확) |
| `proven_float_to_i64(x, &out)` | 0 쪽으로 자름; NaN과 [-2^63, 2^63) 밖은 `PROVEN_ERR_OUT_OF_BOUNDS` |
| `proven_float_is_nan` `proven_float_is_inf` `proven_float_is_finite` | 비트로 판정: `-ffast-math`가 없애지 못한다 |
| `proven_float_to_bits` `proven_float_from_bits` | double의 비트, 그리고 그 반대 |
| `proven_float_remainder(x, y)`, `_remquo` | IEEE 754 나머지, 정확함; 결과가 0이면 `x`의 부호; `remquo`는 몫의 부호와 아래 31비트도 준다 |
| `proven_float_nextafter(x, y)` | `x`에서 `y` 쪽으로 다음 값 |
| `proven_float32_nexttoward(x, y)` | binary32 `x`에서 binary64 `y` 쪽으로; `y`는 두 float 사이에 있을 수 있다(C의 `nexttowardf`; binary64에는 더 넓은 타입이 없으므로 그 `nexttoward`는 `nextafter`다) |
| `proven_float_modf(x, &i)` | 소수 부분, 그리고 `i`에 정수 부분 |
| `proven_float_ilogb`, `proven_float_logb` | 지수, `int`로 또는 double로 |
| `proven_float_fdim(x, y)` | `x > y`이면 `x - y`, 아니면 +0 |
| `proven_float_round_to_i64`, `_rint_to_i64` | `llround`와 `llrint`; 정해지지 않은 값 대신 `PROVEN_ERR_OUT_OF_BOUNDS` |
| `proven_float_round_to_i32`, `_rint_to_i32` | 같은 것을 32비트로: `long`이 32비트일 때의 `lround`와 `lrint` |

들어온 NaN은 payload를 유지하고 quiet 비트를 켜서 돌려주며, 여기서 새로 만드는 NaN은
`0x7FF8000000000000`이다. 그래서 한 프로그램의 네 빌드 - 네이티브, 다른 컴파일러, 내보낸 C,
WebAssembly - 가 같은 비트를 출력한다.

예외가 하나 있는데, 타깃의 호출 규약 때문이다. 32비트 x86은 `double`과 `float`을 x87 레지스터로
돌려주는데, signalling NaN을 그 레지스터에 올리면 quiet이 된다. 그래서 그 타깃에서는 이 헤더의
함수를 포함해 어떤 함수가 돌려주는 값에서도 signalling NaN이 남지 않는다(NaN이 quiet으로 들어오므로
`pow(sNaN, 0)`은 1이다). quiet NaN과 그 payload는 그곳에서도 다른 곳과 똑같이 지켜진다.

```c
#include "proven/float_ops.h"

/* What a language runtime does with a user's number: classify it, round it the way the user
 * asked, and hand an index to integer code only when it fits. */
proven_i64 n = 0;
int e2 = 0;
double x = 1e30;
proven_err_t got = !proven_float_is_finite(x) || proven_float_is_nan(x) || proven_float_is_inf(x)
                 ? PROVEN_ERR_OUT_OF_BOUNDS
                 : proven_float_to_i64(proven_float_floor(x), &n);    /* PROVEN_ERR_OUT_OF_BOUNDS: above 2^63 */
double r = proven_float_rint(2.5);                    /* 2.0: halves to even */
r = proven_float_round(2.5);                          /* 3.0: halves away from zero */
r = proven_float_ceil(-0.5);                          /* -0.0 */
r = proven_float_trunc(proven_float_fmod(-7.5, 2.0)); /* fmod is -1.5 exactly; trunc -1.0 */
r = proven_float_fmin(0.0, -0.0);                     /* -0.0: -0 is below +0 */
r = proven_float_fmax(r, proven_float_from_bits(0x7ff8000000000000u));   /* -0.0: a number wins over NaN */
r = proven_float_copysign(proven_float_fabs(-3.0), -1.0);               /* -3.0 */
r = proven_float_ldexp(proven_float_frexp(48.0, &e2), e2);              /* 0.75 * 2^6 = 48.0 */
r = proven_float_sqrt(proven_float_from_i64(1000000));                  /* 1000.0 */
proven_u64 bits = proven_float_to_bits(r);            /* 0x408f400000000000 */
(void)got; (void)bits;
```

`math.h`의 나머지 정확한 함수들(RFC-0058). 모두 `proven_float32_` 짝이 있다.

```c
int quo = 0;
double whole = 0;
proven_i64 n = 0;
const double r = proven_float_remainder(7.0, 2.0);        /* -1: 7 - 4 * 2, n = 3.5 rounded to even */
const double rq = proven_float_remquo(7.0, -2.0, &quo);   /* -1, and quo -4: x/y's sign, n's low bits */
const double up = proven_float_nextafter(1.0, 2.0);       /* 1 + 2^-52 */
const double frac = proven_float_modf(-2.5, &whole);      /* -0.5, whole -2 */
const int ex = proven_float_ilogb(10.0);                  /* 3 */
const double lb = proven_float_logb(10.0);                /* 3.0 */
const double dim = proven_float_fdim(1.0, 2.0);           /* +0: 1 is not above 2 */
const proven_err_t e1 = proven_float_round_to_i64(2.5, &n);   /* 3: halves away from zero */
const proven_err_t e2 = proven_float_rint_to_i64(2.5, &n);    /* 2: halves to even */
int q32 = 0;
float w32 = 0;
proven_i64 n32 = 0;
const float f[] = { proven_float32_remainder(7.0f, 2.0f), proven_float32_remquo(7.0f, 2.0f, &q32),
                    proven_float32_nextafter(1.0f, 0.0f), proven_float32_modf(1.5f, &w32),
                    proven_float32_logb(8.0f), proven_float32_fdim(3.0f, 1.0f) };
const int ex32 = proven_float32_ilogb(8.0f);
const proven_err_t e3 = proven_float32_round_to_i64(-0.5f, &n32);   /* -1 */
const proven_err_t e4 = proven_float32_rint_to_i64(-0.5f, &n32);    /* -0, so 0 */
proven_i32 n31 = 0;
const proven_err_t e5 = proven_float_round_to_i32(-2.5, &n31);       /* -3: C's lround, 32 bits */
const proven_err_t e6 = proven_float_rint_to_i32(3e9, &n31);         /* PROVEN_ERR_OUT_OF_BOUNDS */
const proven_err_t e7 = proven_float32_round_to_i32(2.5f, &n31);     /* 3 */
const proven_err_t e8 = proven_float32_rint_to_i32(2.5f, &n31);      /* 2 */
const float toward = proven_float32_nexttoward(1.0f, 1.0 + 0x1p-40); /* 1 + 2^-23: y lies between floats */
proven_float_env_t near = { PROVEN_ROUND_UP, 0 };
const double nb = proven_float_env_nearbyint(&near, 2.1);            /* 3.0, and near.flags stays 0 */
const float nb32 = proven_float32_env_nearbyint(&near, -2.1f);       /* -2.0f */
(void)r; (void)rq; (void)up; (void)frac; (void)ex; (void)lb; (void)dim; (void)e1; (void)e2;
(void)f; (void)ex32; (void)e3; (void)e4; (void)e5; (void)e6; (void)e7; (void)e8; (void)toward; (void)nb; (void)nb32;
```

`remainder`는 IEEE 754의 것이다. 정확하고, 결과가 0이면 부호는 `x`를 따른다(`y`가 가장 작은 비정규수일
때 glibc는 반대 부호를 내지만, 이 함수는 표준대로 한다).

### 사칙연산과 binary32 (`float_ops.h`, RFC-0055)

FPU가 없거나 단정도 FPU만 있는 타깃을 위해 `float_ops.h`에는 연산 자체도 있다:
`proven_float_add`, `_sub`, `_mul`, `_div`, `_fma`(반올림 한 번). 모두 가장 가까운 값으로,
동점은 짝수로 올바르게 반올림하며 비정규수도 빠짐없이 다룬다. 타깃의 명령이 구조상 IEEE 754인
곳 - x86 SSE2, AArch64, ARM VFP, RISC-V F/D, WebAssembly; fma는 타깃이 융합 연산이라고 밝힌
곳만; `-ffast-math` 빌드에서는 어디서도 쓰지 않음 - 에서는 그 명령을, 다른 곳에서는 같은 비트를 내는 정수 구현을 쓴다. 정수 구현은 FPU도
컴파일러의 soft-float 런타임도 필요 없다. binary32 판 `proven_float32_*`는 `float`에 대한 같은
함수들이며, 위 표의 함수도 모두 있다.

| 함수 | 결과 |
|---|---|
| `proven_float_add` `_sub` `_mul` `_div` | 반올림 한 번; inf - inf, 0 * inf, 0 / 0, inf / inf는 `0x7FF8000000000000`; x - x는 +0 |
| `proven_float_fma(x, y, z)` | x * y + z를 한 번 반올림; 0 * inf는 `z`가 숫자여도 NaN |
| `proven_float_compare` | -1, 0, 1, 어느 쪽이든 NaN이면 2; -0과 +0은 같다 |
| `proven_float_eq` `_lt` `_le` `_unordered` | IEEE 비교: NaN은 자기 자신을 포함해 어떤 값과도 같지 않다 |
| `proven_float_to_float32` `proven_float_from_float32` | binary32로 가장 가까운 짝수 반올림, 되돌리기는 정확; NaN은 부호와 payload 윗부분을 유지 |
| `proven_float_from_i32` `_from_u32` `_from_u64` | 정확; `_from_u64`는 2^53을 넘으면 가장 가까운 짝수로 |
| `proven_float_to_i32` `_to_u32` `_to_u64` | 0 쪽으로 자름; NaN과 타입 범위 밖은 `PROVEN_ERR_OUT_OF_BOUNDS`(부호 없는 타입에서 -0.5는 0) |
| `proven_float32_*` | 위의 함수와 앞 표의 함수 모두를 `float`로; `_from_i64` `_from_u64` `_to_i64` `_to_u64`도 |

NaN 결과는 어디서나 같은 규칙으로 만든다: 인자 순서로 첫 NaN 피연산자의 payload를 살려 quiet로
돌려주고, 없으면 `0x7FF8000000000000`(binary32는 `0x7FC00000`)이다. x86, ARM, RISC-V마다 다른
명령의 NaN은 쓰지 않는다. 예외 플래그는 없고, 명령 경로는 기본 부동소수점 환경을 전제한다.
반올림 모드를 바꾸거나 flush-to-zero를 켜는 프로그램(x86에서 `-ffast-math`의 시작 코드가
켠다)은 `PROVEN_FLOAT_SOFT=1`로 빌드해야 이 비트를 얻는다. 이 매크로는 모든 함수가 정수 구현을
쓰게 한다. 64비트 시프트나 32x32 곱셈을 한 명령으로 못 하는 코어(armv6-M, M 확장 없는 RV32)에서는
정수 구현이 그 일에 컴파일러의 정수 헬퍼(`__aeabi_llsr`, `__aeabi_lmul`, `__muldi3`)를 부른다.
부동소수점 헬퍼나 나눗셈 헬퍼는 부르지 않는다.

```c
#include "proven/float_ops.h"

/* A soft-float runtime of its own: the same bits on a Cortex-M0 with no FPU, on a Cortex-M4F
 * with a single-precision one, and on a desktop. */
double a = proven_float_add(0.1, 0.2);                /* 0.30000000000000004, as SSE gives */
double b = proven_float_sub(a, 0.3);                  /* 2^-54 */
double c = proven_float_mul(proven_float_div(1.0, 3.0), 3.0);           /* 1.0 */
double d = proven_float_fma(0.1, 10.0, -1.0);         /* 2^-54: the product's error, kept */
int order = proven_float_compare(a, proven_float_from_bits(0x7ff8000000000000u));   /* 2: unordered */
bool same = proven_float_eq(0.0, -0.0) && proven_float_lt(b, a) && proven_float_le(c, 1.0)
         && !proven_float_unordered(c, d);            /* true */
float f = proven_float_to_float32(a);                 /* 0.3f, rounded once */
double back = proven_float_from_float32(f);           /* 0.30000001192092896, exact */
double big = proven_float_from_u64(UINT64_MAX);       /* 2^64: rounded to nearest even */
double small = proven_float_add(proven_float_from_i32(-7), proven_float_from_u32(7u));   /* +0 */
proven_i32 i32 = 0;
proven_u32 u32 = 0;
proven_u64 u64 = 0;
proven_err_t e1 = proven_float_to_i32(-2147483648.5, &i32);   /* OK: truncates to INT32_MIN */
proven_err_t e2 = proven_float_to_u32(-0.5, &u32);    /* OK: 0 */
proven_err_t e3 = proven_float_to_u64(big, &u64);     /* PROVEN_ERR_OUT_OF_BOUNDS: 2^64 */

/* binary32: rounded once in binary32, never through binary64. */
float g = proven_float32_fma(proven_float32_from_i32(3), proven_float32_div(1.0f, 3.0f), -1.0f);
g = proven_float32_add(g, proven_float32_mul(proven_float32_sub(2.5f, 0.5f), proven_float32_sqrt(4.0f)));
g = proven_float32_rint(proven_float32_round(proven_float32_floor(proven_float32_ceil(proven_float32_trunc(g)))));
g = proven_float32_copysign(proven_float32_fabs(g), -1.0f);
g = proven_float32_fmin(proven_float32_fmax(g, -8.0f), proven_float32_fmod(7.5f, 2.0f));
int ex = 0;
g = proven_float32_ldexp(proven_float32_frexp(g, &ex), ex);
bool cls = proven_float32_is_nan(g) || proven_float32_is_inf(g) || !proven_float32_is_finite(g);
bool cmp = proven_float32_eq(g, g) && proven_float32_lt(g, 0.0f) && proven_float32_le(g, g)
        && !proven_float32_unordered(g, 1.0f) && proven_float32_compare(g, 0.0f) == -1;
proven_u32 fb = proven_float32_to_bits(proven_float32_from_bits(0x3f800000u));   /* 1.0f */
float h = proven_float32_from_u32(16777217u);         /* 16777216.0f: to even */
h = proven_float32_add(h, proven_float32_from_i64(-1));
h = proven_float32_add(h, proven_float32_from_u64(1u));
proven_i64 i64 = 0;
proven_err_t e4 = proven_float32_to_i64(h, &i64);
proven_err_t e5 = proven_float32_to_i32(h, &i32);
proven_err_t e6 = proven_float32_to_u32(h, &u32);
proven_err_t e7 = proven_float32_to_u64(h, &u64);
(void)order; (void)same; (void)back; (void)small; (void)e1; (void)e2; (void)e3;
(void)cls; (void)cmp; (void)fb; (void)e4; (void)e5; (void)e6; (void)e7;
```

### 값으로 다루는 부동소수점 환경 (`float_env.h`)

C의 `<fenv.h>`는 반올림 방향과 예외 플래그 다섯 개를 프로세서에 둔다. `fesetround`는 그 스레드의 모든
연산이 반올림하는 방식을, 요청한 적 없는 코드까지 바꾸고, 어디서 올라간 플래그든 계속 남아 있다.
`float_env.h`(RFC-0058)는 이것을 값 `proven_float_env_t` - 방향과 지금까지의 플래그 - 로 만든다. 그 값을
쓸 연산에만 넘기며, 그 밖에는 아무것도 건드리지 않고, 다른 모든 함수는 계속 가장 가까운 쪽으로
반올림한다.

| 함수 | `env->round`로 반올림하고, 일어난 예외를 `env->flags`에 OR한다 |
|---|---|
| `proven_float_env_add`, `_sub`, `_mul`, `_div`, `_fma`, `_sqrt` | 산술 |
| `proven_float_env_rint`, `_to_i64` | 정수 값이나 정수로(C의 `rint`, `llrint`) |
| `proven_float_env_nearbyint` | inexact를 올리지 않는 `rint`(C의 `nearbyint`) |
| `proven_float_env_to_float32`, `_from_i64` | 형식 사이, 그리고 정수에서 |
| `proven_float32_env_*` | binary32에 대해 같은 것 |

방향은 `PROVEN_ROUND_NEAREST`, `_TOWARD_ZERO`, `_UP`, `_DOWN`이고, 플래그는 `PROVEN_FLOAT_INEXACT`,
`_UNDERFLOW`(반올림 뒤에 작고 부정확할 때 - x86과 RISC-V가 판정하는 방식), `_OVERFLOW`, `_DIVBYZERO`,
`_INVALID`다. 계산은 `float_ops.h`의 정수 코어가 하므로 FPU가 있든 없든 모든 타깃에서 비트와 플래그가
같다. `tests/test_unit_float_env`는 이것을 모든 방향에서 x86-64 프로세서와 비교한다.

<!-- example: manual/examples/ko/ex_08_float_env.c -->
```c
/*
 * float_env.h: 값으로 다루는 부동소수점 환경. C 는 반올림 방향과 예외 플래그를 프로세서에 두고,
 * 스레드가 부르는 모든 것이 그것을 함께 쓴다. 여기서는 당신이 들고 넘기는 proven_float_env_t 이고,
 * 그 밖에는 아무것도 건드리지 않는다.
 *
 * 전형적인 쓰임은 구간 산술이다. 같은 합을 아래로 반올림한 것과 위로 반올림한 것이, 반올림 오차가
 * 어떠했든 참값을 감싼다. 뒤쪽 절반은 플래그 - 지우기 전까지 남아 있다 - 와 binary32 형태를 보인다.
 */

int main(void) {
    /* 1/1 + 1/2 + ... + 1/1000 을, 한 번은 모든 연산을 아래로, 한 번은 위로 반올림하며. */
    proven_float_env_t down = { PROVEN_ROUND_DOWN, 0 }, up = { PROVEN_ROUND_UP, 0 };
    double lo = 0, hi = 0;
    for (int k = 1; k <= 1000; k++) {
        lo = proven_float_env_add(&down, lo, proven_float_env_div(&down, 1.0, proven_float_env_from_i64(&down, k)));
        hi = proven_float_env_add(&up, hi, proven_float_env_div(&up, 1.0, proven_float_env_from_i64(&up, k)));
    }
    /* H(1000) = 7.4854708605503449... - 분명히 안에 있고, 구간의 폭은 몇 ulp 다. */
    EXAMPLE_REQUIRE(lo < hi && lo <= 7.4854708605503449 && 7.4854708605503449 <= hi, "the true sum is between the two");
    EXAMPLE_REQUIRE(hi - lo < 1e-12, "and the bracket is tight");
    EXAMPLE_REQUIRE(down.flags == PROVEN_FLOAT_INEXACT && up.flags == PROVEN_FLOAT_INEXACT, "only inexact was raised");

    /* 다른 연산들, 그리고 문제를 알리는 플래그. */
    proven_float_env_t env = { PROVEN_ROUND_NEAREST, 0 };
    const double big = proven_float_env_mul(&env, 1e300, 1e10);          /* 넘침: 무한대 */
    EXAMPLE_REQUIRE(env.flags & PROVEN_FLOAT_OVERFLOW, "overflow raised");
    env.flags = 0;                                                       /* 남아 있으므로 직접 지운다 */
    const double root = proven_float_env_sqrt(&env, -1.0);               /* invalid: NaN */
    const double inf = proven_float_env_div(&env, 1.0, 0.0);             /* 0 으로 나눔 */
    EXAMPLE_REQUIRE(env.flags == (PROVEN_FLOAT_INVALID | PROVEN_FLOAT_DIVBYZERO), "both reported, nothing else");
    env.flags = 0;
    const double tiny = proven_float_env_mul(&env, 1e-300, 1e-300);      /* 0 으로 아래넘침 */
    EXAMPLE_REQUIRE(tiny == 0 && env.flags == (PROVEN_FLOAT_UNDERFLOW | PROVEN_FLOAT_INEXACT), "underflow and inexact");
    proven_float_env_t z = { PROVEN_ROUND_TOWARD_ZERO, 0 };
    EXAMPLE_REQUIRE(proven_float_env_sub(&z, 1.0, 1.0) == 0 && proven_float_env_fma(&z, 2.0, 3.0, 1.0) == 7.0, "exact results raise nothing");
    EXAMPLE_REQUIRE(z.flags == 0, "no flag");

    /* 방향에 맞춘 정수로 - fesetround 아래 C 의 rint 와 llrint - 그리고 binary32 로. */
    proven_i64 n = 0;
    EXAMPLE_REQUIRE(proven_float_env_rint(&up, 2.1) == 3.0 && proven_float_env_rint(&down, -2.1) == -3.0, "rint up and down");
    EXAMPLE_REQUIRE(proven_float_env_to_i64(&z, -2.9, &n) == PROVEN_OK && n == -2, "toward zero");
    EXAMPLE_REQUIRE(proven_float_env_to_i64(&env, 1e30, &n) == PROVEN_ERR_OUT_OF_BOUNDS && (env.flags & PROVEN_FLOAT_INVALID), "too large: an error, and invalid");
    EXAMPLE_REQUIRE(proven_float_env_to_float32(&up, 0.1) > 0.1 && proven_float_env_to_float32(&down, 0.1) < 0.1, "0.1 narrowed up and down");

    /* binary32: 앞에 proven_float32_ 가 붙은 같은 함수들. */
    proven_float_env_t f = { PROVEN_ROUND_UP, 0 };
    const float s = proven_float32_env_add(&f, 1.0f, 1e-10f);            /* 1 을 넘어 위로 반올림 */
    EXAMPLE_REQUIRE(s > 1.0f && proven_float32_env_sub(&f, s, 1.0f) > 0.0f, "1 + tiny, rounded up");
    EXAMPLE_REQUIRE(proven_float32_env_mul(&f, 3.0f, 3.0f) == 9.0f && proven_float32_env_div(&f, 1.0f, 3.0f) > 0.3333333f, "mul exact, div up");
    EXAMPLE_REQUIRE(proven_float32_env_fma(&f, 2.0f, 2.0f, 1.0f) == 5.0f && proven_float32_env_sqrt(&f, 2.0f) > 1.4142135f, "fma, sqrt");
    EXAMPLE_REQUIRE(proven_float32_env_rint(&f, 0.5f) == 1.0f && proven_float32_env_from_i64(&f, 16777217) == 16777218.0f, "rint, from_i64");
    EXAMPLE_REQUIRE(proven_float32_env_to_i64(&f, 2.5f, &n) == PROVEN_OK && n == 3, "to_i64 up");

    printf("H(1000) in [%.17g, %.17g]\n", lo, hi);
    (void)big; (void)root; (void)inf;
    return EXAMPLE_OK();
}
```

### 지역이 쓰는 방식의 수 (`numfmt.h`)

`{}`와 파서는 일부러 로케일에 매이지 않는다. 수는 어느 프로세스에서나 똑같이 읽히고 찍힌다. 어느
지역의 사람이 읽을 때는 `numfmt.h`(RFC-0058)가 그 지역의 표기로 수를 쓰고 읽는다 - 프로세스의 상태가
아니라 호출에 넘기는 값 `proven_numfmt_t`로(C의 `setlocale`은 프로그램의 모든 `printf`를 바꾼다).

| 함수 | 하는 일 |
|---|---|
| `proven_numfmt_u64`, `_i64` | 자릿수 구분 기호를 넣은 정수 |
| `proven_numfmt_f64(f, v, decimals, out, &n)` | 소수점 뒤 `decimals`자리, 올바르게 반올림 |
| `proven_numfmt_parse_i64`, `_parse_f64` | 다시 읽기: 구분 기호는 숫자 사이에만, 소수점은 하나 |

`proven_numfmt_t`는 소수점, 자릿수 구분 기호(UTF-8 무엇이든), 오른쪽부터의 묶음 크기(`{3}`, 또는 인도식
`{3, 2}`), 빼기 기호, 그리고 열 개의 숫자와 첫 구분 기호 앞에 있어야 할 자릿수(0이면 ASCII 숫자와 1)로
이루어진다. 미리 정한 값은 `proven_numfmt_c`, `_en`, `_de`, `_fr`(좁은 줄바꿈 없는
공백), `_ch`(오른쪽 작은따옴표), `_in`이다. 쓸 때는 자르지 않고 거부한다. 날짜에는 따로 값
`proven_time_locale_t`가 있다(5장).

<!-- example: manual/examples/ko/ex_08_numfmt.c -->
```c
/*
 * numfmt.h: 어느 지역이 쓰는 방식대로의 수, 값으로. C 의 setlocale 은 그 프로세스의 모든 printf 와
 * strtod 가 소수점을 쓰는 방식을 바꾼다. 여기서는 표기 방식이 그것이 필요한 호출 하나에만 넘기는
 * proven_numfmt_t 이고, `{}` 는 어디서나 그대로다.
 *
 * 한 금액을 여러 독자를 위해 쓰고 다시 읽는다. 그다음 직접 정한 표기.
 */

static void show(const char *who, const proven_numfmt_t *f, double amount) {
    proven_byte_t buf[64];
    proven_size_t n = 0;
    EXAMPLE_REQUIRE(proven_numfmt_f64(f, amount, 2, (proven_mem_mut_t){ buf, sizeof buf }, &n) == PROVEN_OK, "written");
    printf("%-8s %.*s\n", who, (int)n, (const char *)buf);
    double back = 0;
    EXAMPLE_REQUIRE(proven_numfmt_parse_f64(f, (proven_u8str_view_t){ buf, n }, NULL, &back) == PROVEN_OK && back == (double)1234567.89, "and read back");
}

int main(void) {
    const double amount = 1234567.891;
    show("C", &proven_numfmt_c, amount);        /* 1234567.89 */
    show("English", &proven_numfmt_en, amount); /* 1,234,567.89 */
    show("German", &proven_numfmt_de, amount);  /* 1.234.567,89 */
    show("French", &proven_numfmt_fr, amount);  /* 좁은 줄바꿈 없는 공백으로 1 234 567,89 */
    show("Swiss", &proven_numfmt_ch, amount);   /* 1'234'567.89 */
    show("Indian", &proven_numfmt_in, amount);  /* 12,34,567.89 */

    /* 정수, 그리고 한 줄의 앞부분: `used` 는 그중 얼마가 수였는지 말한다. */
    proven_byte_t buf[32];
    proven_size_t n = 0;
    EXAMPLE_REQUIRE(proven_numfmt_i64(&proven_numfmt_en, -1500000, (proven_mem_mut_t){ buf, sizeof buf }, &n) == PROVEN_OK
                    && proven_u8str_view_eq(proven_u8str_view_from_bytes(buf, n), PROVEN_LIT("-1,500,000")), "an integer");
    EXAMPLE_REQUIRE(proven_numfmt_u64(&proven_numfmt_de, 2026, (proven_mem_mut_t){ buf, sizeof buf }, &n) == PROVEN_OK
                    && proven_u8str_view_eq(proven_u8str_view_from_bytes(buf, n), PROVEN_LIT("2.026")), "an unsigned one");
    proven_i64 qty = 0;
    proven_size_t used = 0;
    EXAMPLE_REQUIRE(proven_numfmt_parse_i64(&proven_numfmt_en, PROVEN_LIT("12,000 units"), &used, &qty) == PROVEN_OK && qty == 12000 && used == 6,
                    "the number at the front of a line");

    /* 직접 정한 표기: 네 자리씩, 공백, 그리고 빼기 기호 U+2212. */
    const proven_numfmt_t wan = { .decimal = PROVEN_LIT("."), .group = PROVEN_LIT(" "), .grouping = { 4 }, .minus = PROVEN_LIT("\xe2\x88\x92") };
    EXAMPLE_REQUIRE(proven_numfmt_i64(&wan, -123456789, (proven_mem_mut_t){ buf, sizeof buf }, &n) == PROVEN_OK
                    && proven_u8str_view_eq(proven_u8str_view_from_bytes(buf, n), PROVEN_LIT("\xe2\x88\x92" "1 2345 6789")), "grouped by ten thousands");

    /* 자르지 않고 거부한다. */
    proven_byte_t tiny[4];
    EXAMPLE_REQUIRE(proven_numfmt_u64(&proven_numfmt_en, 12345, (proven_mem_mut_t){ tiny, sizeof tiny }, &n) == PROVEN_ERR_OUT_OF_BOUNDS, "too small: refused");
    return EXAMPLE_OK();
}
```

### exp, log, pow와 삼각함수 (`float_math.h`, RFC-0056)

`proven_float_exp`, `_log`, `_pow`, `_sin`, `_cos`, `_tan`, `_atan2`와 그 binary32 판
`proven_float32_*`는 올바르게 반올림한다. 모든 결과는 정확한 값을 가장 가까운 쪽으로, 동점은 짝수로
한 번 반올림한 것이다. 입력마다 정답이 하나이므로 모든 타깃과 모든 빌드가 같은 비트를 내고, 올바르게
반올림하는 다른 라이브러리(CORE-MATH, MPFR, LLVM libc의 올바른 반올림 함수)와도 같다. 사인, 코사인,
탄젠트는 인수를 정확히 축소하므로 `sin(1e22)`도 맞다.

두 경로가 같은 비트를 낸다.

- **FPU 경로.** FMA와 AVX2가 있는 x86-64(실행 중에 고른다), AArch64, WebAssembly에서는 CORE-MATH
  프로젝트의 코드(MIT; `THIRD_PARTY_NOTICES.md`)가 계산한다. x86-64에서는 호출당 6~36 ns로, 올바르게
  반올림하지 않는 glibc libm의 0.65~1.9배다. WebAssembly에는 융합 곱셈-덧셈이 없어서 그곳에서는 fma를
  그 명령 없이 정확하게 계산한다(Node.js에서 binary32 호출당 약 10~35 ns, binary64 30 ns~2 us).
  함수마다 코드가 따로 있으므로 모듈에는 부르는 함수만 링크된다. 35개 함수를 두 형식 모두 쓰면 wasm 모듈이 약 615 KB 커지며(앞의 일곱 함수만이면 약 220 KB), `PROVEN_FLOAT_MATH_SMALL=1`로 줄일 수 있다. wasm에서는 clang이 부르는
  128비트 정수 헬퍼 세 개(`__multi3`, `__lshrti3`, `__ashlti3`)도 proven_math가 weak 정의로 넣어 두므로
  `-nostdlib` 링크에 더 필요한 것이 없다. 툴체인이 자기 것을 링크하면 그쪽이 쓰인다.
- **정수 경로.** 그 밖의 모든 타깃과 `PROVEN_FLOAT_SOFT=1` 또는 `PROVEN_FLOAT_MATH_SMALL=1`
  빌드에서는 이 라이브러리의 다정밀도 정수 연산이 계산한다. FPU도 soft-float 런타임도 쓰지 않으며,
  더 느리다. 나노초가 아니라 마이크로초 단위다.

FPU 경로는 CORE-MATH가 공개한 오차 분석에 기댄다. 정수 경로는 함수마다 센 오차 한계에 기대고,
반올림 검사는 마지막 자리의 4단위를 허용한다. 정밀도 단계마다 잰 오차는 최대 1단위다. 768비트에서도
결정되지 않는 결과는 검사 없이 가장 가까운 쪽으로 반올림하는데, 그런 입력은 아직 없었다. 두 경로는
반올림하기 어려운 입력 약 9백만 개와 형식 전체에서 고르게 뽑은 binary32 입력으로 GNU MPFR과, 그리고
서로 비교해 검증했다. 네이티브(gcc 14와 16, clang 19와 23 각각)와 WebAssembly에서 모두 돌렸다.

| 함수 | 특수값(C23 Annex F) |
|---|---|
| `proven_float_exp(x)` | `exp(+-0) = 1`, `exp(-inf) = +0`, `exp(+inf) = +inf`; 709.78을 넘으면 무한대, -745.13보다 작으면 0 |
| `proven_float_log(x)` | `log(1) = +0`, `log(+-0) = -inf`, `log(x < 0)`은 NaN `0x7FF8000000000000` |
| `proven_float_pow(x, y)` | quiet NaN이어도 `pow(x, +-0) = 1`, `pow(+1, y) = 1`; 음수 `x`의 정수 아닌 거듭제곱은 NaN; 0과 무한대는 Annex F의 목록대로; 정확한 결과(`pow(9, 0.5) = 3`)는 정확히 |
| `proven_float_sin` `_cos` `_tan` | 무한대는 NaN; `sin(-0) = -0` |
| `proven_float_atan2(y, x)` | 부호 있는 0과 무한대는 +-0, +-pi/4, +-pi/2, +-3pi/4, +-pi |

들어온 NaN은 `float_ops.h`와 같이 payload를 유지한 채 quiet로 돌려준다(둘이면 인자 순서로 첫째).
`y = 0` 또는 `x = 1`인 `pow`에 들어온 signalling NaN도 IEEE 754대로 quiet로 바꿔 돌려준다.

```c
#include "proven/float_math.h"

/* The same bits in every build of a program: native, exported C, WebAssembly, a core without
 * an FPU. Each result is the exact value rounded once. */
double e = proven_float_exp(1.0);                     /* 2.718281828459045 */
double l = proven_float_log(e);                       /* 1.0 */
double p = proven_float_pow(2.0, 0.5);                /* 1.4142135623730951 */
double q = proven_float_pow(-8.0, 3.0);               /* -512.0, exactly */
double s = proven_float_sin(1e22);                    /* -0.8522008497671888: reduced exactly */
double c = proven_float_cos(0.0);                     /* 1.0 */
double t = proven_float_tan(proven_float_atan2(1.0, 1.0));   /* tan(pi/4 rounded): 0.9999999999999999 */
double a = proven_float_atan2(-0.0, -1.0);            /* -pi */
float ef = proven_float32_exp(1.0f);                  /* 2.7182817f */
float lf = proven_float32_log(ef);                    /* 0.99999994f: log of the rounded e */
float pf = proven_float32_pow(10.0f, -2.0f);          /* 0.01f */
float sf = proven_float32_sin(3.14159265f);           /* -8.742278e-08f */
float cf = proven_float32_cos(sf);                    /* 1.0f */
float tf = proven_float32_tan(0.5f);                  /* 0.5463025f */
float af = proven_float32_atan2(1.0f, -1.0f);         /* 2.3561945f: 3 pi / 4 */
(void)l; (void)p; (void)q; (void)s; (void)c; (void)t; (void)a;
(void)lf; (void)pf; (void)cf; (void)tf; (void)af;
```

### math.h의 나머지 초월함수 (`float_math.h`, RFC-0058)

`float_math.h`에는 `exp2`, `exp10`, `expm1`, `log2`, `log10`, `log1p`, `cbrt`, `hypot`, `asin`,
`acos`, `atan`, `sinh`, `cosh`, `tanh`, `asinh`, `acosh`, `atanh`도 binary64(`proven_float_*`)와
binary32(`proven_float32_*`)로 있다. 모두 올바르게 반올림하며 같은 두 경로를 쓴다. FPU 경로에서는
CORE-MATH의 코드가, 그 밖에서는 이 라이브러리의 정수 연산이 계산한다. x86-64에서 정수 경로는 호출당
0.5~10 us이고, hypot이 가장 빠르고 asinh가 가장 느리다. 앞의 일곱 함수와 같은 방식으로 검증했다.
CORE-MATH의 반올림하기 어려운 입력 목록(이 함수들에 대해 약 4백만 개), 형식 전체에서 고르게 뽑은
binary32 입력, 무작위 입력을 두 경로 모두 MPFR과 비교했다.

함수값이 유리수인 곳에서는 결과가 정확하거나, 동점을 짝수 쪽으로 반올림한 것이다. 정수의 `exp2`와
`exp10`은 정확하다. 2의 거듭제곱의 `log2`와 10의 거듭제곱의 `log10`은 정수다. 세제곱수의 `cbrt`와
피타고라스 수의 `hypot`도 정수다. `exp10(23)`은 두 double의 정확히 한가운데이므로 짝수 쪽으로 간다.
정수 경로는 근사를 시작하기 전에 이런 경우를 정수로 찾아낸다. `hypot`은 그곳에서 전부 정수로 계산한다.

| 함수 | 특수값(C23 Annex F) |
|---|---|
| `exp2` `exp10` | `+-0`은 1, `-inf`는 +0, `+inf`는 +inf; 범위 밖이면 무한대나 0 |
| `expm1` | `expm1(+-0) = +-0`, `expm1(-inf) = -1` |
| `log2` `log10` | `log(1) = +0`, `log(+-0) = -inf`, 음수 `x`는 NaN |
| `log1p` | `log1p(+-0) = +-0`, `log1p(-1) = -inf`, -1보다 작으면 NaN |
| `cbrt` | 홀함수: `cbrt(-8) = -2`; 0과 무한대는 부호를 유지 |
| `hypot(x, y)` | `y`가 quiet NaN이어도 `hypot(+-inf, y) = +inf`(signalling NaN이면 NaN); `hypot(x, +-0)`은 부호를 뗀 x |
| `asin` `acos` | `asin(+-1) = +-pi/2`, `acos(-1) = pi`를 반올림한 값, `acos(1) = +0`; +-1을 벗어난 `x`는 NaN |
| `atan` | `atan(+-inf) = +-pi/2`를 반올림한 값 |
| `sinh` `cosh` `tanh` | `cosh(+-0) = 1`, `tanh(+-inf) = +-1`, `sinh(+-inf) = +-inf`, `cosh(+-inf) = +inf` |
| `asinh` `acosh` `atanh` | `acosh(1) = +0`, `acosh(x < 1)`은 NaN; `atanh(+-1) = +-inf`, +-1을 벗어나면 NaN |

```c
#include "proven/float_math.h"

double a = proven_float_exp2(-1074.0);                /* 5e-324: the smallest subnormal, exactly */
double b = proven_float_exp10(23.0);                  /* 1e+23: a tie, to the even neighbour */
double c = proven_float_expm1(1e-10);                 /* 1.00000000005e-10 */
double d = proven_float_log2(1024.0);                 /* 10.0, exactly */
double e = proven_float_log10(1e22);                  /* 22.0, exactly */
double f = proven_float_log1p(-0.5);                  /* -0.6931471805599453 */
double g = proven_float_cbrt(-27.0);                  /* -3.0 */
double h = proven_float_hypot(1e300, 1e300);          /* 1.4142135623730952e+300: no overflow */
double i = proven_float_asin(1.0);                    /* 1.5707963267948966 */
double j = proven_float_acos(-1.0);                   /* 3.141592653589793 */
double k = proven_float_atan(1.0);                    /* 0.7853981633974483 */
double l = proven_float_sinh(1.0);                    /* 1.1752011936438014 */
double m = proven_float_cosh(1.0);                    /* 1.5430806348152437 */
double n = proven_float_tanh(0.5);                    /* 0.46211715726000974 */
double o = proven_float_asinh(1.0);                   /* 0.881373587019543 */
double p = proven_float_acosh(2.0);                   /* 1.3169578969248168 */
double q = proven_float_atanh(0.5);                   /* 0.5493061443340549 */
float af = proven_float32_exp2(10.5f);                /* 1448.1547f */
float bf = proven_float32_exp10(10.0f);               /* 1e+10f, exactly */
float cf = proven_float32_expm1(1e-5f);               /* 1.000005e-05f */
float df = proven_float32_log2(10.0f);                /* 3.321928f */
float ef = proven_float32_log10(1000.0f);             /* 3.0f */
float ff = proven_float32_log1p(1e-5f);               /* 9.99995e-06f */
float gf = proven_float32_cbrt(0.001f);               /* 0.1f */
float hf = proven_float32_hypot(5.0f, 12.0f);         /* 13.0f */
float jf = proven_float32_asin(0.5f);                 /* 0.5235988f */
float kf = proven_float32_acos(0.0f);                 /* 1.5707964f */
float lf = proven_float32_atan(1e10f);                /* 1.5707964f */
float mf = proven_float32_sinh(-2.0f);                /* -3.6268604f */
float nf = proven_float32_cosh(2.0f);                 /* 3.7621956f */
float of = proven_float32_tanh(10.0f);                /* 1.0f */
float pf = proven_float32_asinh(-1.0f);               /* -0.8813736f */
float qf = proven_float32_acosh(1.0f);                /* 0.0f */
float rf = proven_float32_atanh(-0.5f);               /* -0.54930615f */
(void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k;
(void)l; (void)m; (void)n; (void)o; (void)p; (void)q; (void)af; (void)bf; (void)cf; (void)df;
(void)ef; (void)ff; (void)gf; (void)hf; (void)jf; (void)kf; (void)lf; (void)mf; (void)nf; (void)of;
(void)pf; (void)qf; (void)rf;
```

### 오차 함수 (`erf`, `erfc`, RFC-0058)

`proven_float_erf`와 `proven_float_erfc`, 그리고 `proven_float32_`로 시작하는 같은 함수는 같은 두
경로에서 올바르게 반올림한다. `erfc(x)`는 상쇄 없이 계산한 `1 - erf(x)`다. 그래서 `x`가 커도
서브노멀까지 자릿수를 지킨다. `erfc(27)`은 5.2e-319이고, 약 27.23(binary32는 10.06)부터는 +0으로
반올림된다. 정수 경로에서 `erf`는 4 아래에서 양수 항만 더하는 급수로 계산한다. 4 위에서 `erfc`는
연분수로 계산하는데, 그 근사분수도 양수 항의 합이다. 그래서 어느 쪽도 상쇄가 없다. 그곳에서 호출 한
번은 x86-64에서 1~25 us이고, 4 근처에서 가장 오래 걸린다. 검증은 앞과 같다. CORE-MATH의 목록(`erf`에
약 66,000개, `erfc`에 약 119,000개), binary32 입력 61개마다 하나, 무작위 입력을 두 경로 모두 MPFR과
비교했다.

| 함수 | 특수값(C23 Annex F) |
|---|---|
| `erf` | 홀함수: `erf(+-0) = +-0`, `erf(+-inf) = +-1` |
| `erfc` | `erfc(+-0) = 1`, `erfc(-inf) = 2`, `erfc(+inf) = +0` |

```c
#include "proven/float_math.h"

double a = proven_float_erf(0.5);                     /* 0.5204998778130465 */
double b = proven_float_erf(-3.0);                    /* -0.9999779095030014 */
double c = proven_float_erf(6.0);                     /* 1.0: 1 - 2e-17 rounds to 1 */
double d = proven_float_erfc(1.0);                    /* 0.15729920705028513 */
double e = proven_float_erfc(-1.0);                   /* 1.8427007929497148 */
double f = proven_float_erfc(10.0);                   /* 2.088487583762545e-45, not 1 - erf(10) = 0 */
double g = proven_float_erfc(27.0);                   /* 5.23705e-319: a subnormal */
float af = proven_float32_erf(0.5f);                  /* 0.5204999f */
float bf = proven_float32_erfc(5.0f);                 /* 1.5374598e-12f */
float cf = proven_float32_erfc(10.0f);                /* 1e-45f: the smallest subnormal */
(void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)af; (void)bf; (void)cf;
```

### 감마 함수 (`tgamma`, `lgamma`, RFC-0058)

`proven_float_tgamma`와 `proven_float_lgamma`, 그리고 `proven_float32_`로 시작하는 같은 함수는 같은
두 경로에서 올바르게 반올림한다. `lgamma(x)`는 `log|Gamma(x)|`다. C의 `lgamma`는 `Gamma(x)`의 부호를
전역 변수 `signgam`에도 넣는다. proven은 상태를 두지 않으므로,
`proven_float_lgamma_sign`(binary32는 `proven_float32_lgamma_sign`)이 값과 부호(1 또는 -1)를 함께
돌려준다. 부호는 `-0`에서 -1, 다른 극에서는 1이다. 양의 정수 `n`의 `tgamma`는 `(n - 1)!`을 한 번 반올림한 값이며,
들어가는 동안은 정확하다. `tgamma`는 171.62(binary32는 35.04)를 넘으면 오버플로한다. 약 -178(binary32는
-38)보다 작으면 결과는 부호 있는 0이다. 다만 음의 정수 바로 옆에서는 약 -183(binary32는 -41)까지
0이 아니다.

정수 경로의 중심은 Stirling 급수로 계산한 `log Gamma`다. 급수는 첫 정밀도에서 32부터 쓰고, 정밀도가
높을수록 더 큰 값부터 쓴다. 계수 50개의 표를 쓴다. 그보다 작은 인수는 거기까지 옮기고, 음수는
반사 공식으로 바꾼다. `tgamma`는 이 값의 `exp`다. `lgamma`의 영점 근처에서는 두 부분의 차가 상쇄된다.
영점은 1과 2, 그리고 음의 정수 사이마다 두 곳이다. 이 손실을 재서 더 많은 비트로 부분을 다시 계산한다.
모든 영점에 이웃한 float의 손실은 최대 71비트다. 그곳에서 호출 한 번은 x86-64에서 3~30 us다. 검증은
앞과 같다. CORE-MATH의 목록, 형식 전체에서 뽑은 binary32 입력, 무작위 입력, `tgamma`의 모든 양의 정수,
`lgamma`의 영점 117개에 이웃한 float를 두 경로 모두 MPFR과 비교했다.

| 함수 | 특수값(C23 Annex F) |
|---|---|
| `tgamma` | `tgamma(+-0) = +-inf`; 음의 정수나 `-inf`는 NaN; `tgamma(+inf) = +inf` |
| `lgamma` | `lgamma(1) = lgamma(2) = +0`; 극(`+-0`과 음의 정수)과 `+-inf`에서 `+inf` |

```c
#include "proven/float_math.h"

double a = proven_float_tgamma(0.5);                  /* 1.772453850905516: sqrt(pi) */
double b = proven_float_tgamma(5.0);                  /* 24.0: 4!, exactly */
double c = proven_float_tgamma(171.0);                /* 7.257415615307999e+306: 170!, rounded once */
double d = proven_float_tgamma(-0.5);                 /* -3.544907701811032 */
double e = proven_float_tgamma(-150.5);               /* -4.478447658150641e-264 */
double f = proven_float_lgamma(0.5);                  /* 0.5723649429247001 */
double g = proven_float_lgamma(-2.5);                 /* -0.056243716497674054: log 0.945... */
double h = proven_float_lgamma(1.0 + 0x1p-52);        /* -1.2816762426960008e-16, near the zero at 1 */
double i = proven_float_lgamma(1e300);                /* 6.897755278982137e+302 */
float af = proven_float32_tgamma(4.5f);               /* 11.631728f */
float bf = proven_float32_tgamma(-1.5f);              /* 2.3632717f */
float cf = proven_float32_lgamma(10.0f);              /* 12.801827f: log 9! */
proven_float_lgamma_t k = proven_float_lgamma_sign(-0.5);      /* 1.2655121234846454 and -1: Gamma(-0.5) = -3.54... */
proven_float32_lgamma_t kf = proven_float32_lgamma_sign(-1.5f); /* 0.8600470f and 1 */
(void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)af; (void)bf; (void)cf; (void)k; (void)kf;
```

### `sinpi`, `cospi`, `tanpi`, `rsqrt`와 정수 거듭제곱 (C23, RFC-0058)

C23이 `<math.h>`에 더한 함수들이다. binary64와 binary32 모두 올바르게 반올림한다.

- **`sinpi`, `cospi`, `tanpi`**는 `pi x`의 `sin`, `cos`, `tan`이다. 모든 유한한 `x`에서 정확하게
  줄이므로 인수가 커도 잃는 것이 없다.
- **`rsqrt`**는 `1 / sqrt(x)`를 두 번이 아니라 한 번 반올림한 값이다.
- **`pown(x, n)`, `rootn(x, n)`, `compoundn(x, n)`**은 정수 `n`(`proven_i64`)을 받는다.
  - `pown`은 `x^n`이다.
  - `rootn`은 `n`제곱근이다. `n`이 홀수이면 음수 `x`에도 있다.
  - `compoundn`은 `1 + x`를 먼저 반올림하지 않은 `(1 + x)^n`이다. 그래서 작은 이율의 복리도
    자릿수를 지킨다.

경로는 다음과 같다.

- **앞의 네 함수**는 FPU 경로에서 CORE-MATH의 코드를 쓴다. 정수 경로에서는 정확하게 줄인 뒤
  `sin`·`cos` 급수나 제곱근을 쓴다.
- **`pown`**은 `n`이 형식 안에 들어가는 동안(2^53, binary32는 2^24) 정확한 `y`로 부른 `pow`이고,
  두 경로 모두 그렇다. 그보다 크면 `exp(n log|x|)`이며, 1에 아주 가까울 때만 범위 안에 남는다.
- **`compoundn`**은 binary32에서 `n`이 형식 안에 들어가는 동안(2^24) CORE-MATH의 `compoundf`를 쓴다.
  binary64와 그보다 큰 `n`은 정수 경로를 쓴다.
- **`rootn`**은 FPU 경로가 없다. CORE-MATH에 없기 때문이다. 어디서나 정수 경로를 쓰며 호출 한 번에
  몇 마이크로초가 걸린다.

정확한 경우는 먼저 정수로 찾는다. `rootn`에서는 완전 거듭제곱을, `pown`과 `compoundn`에서는 정확한
거듭제곱과 한가운데 거듭제곱을 찾는다.

검증은 두 경로 모두 MPFR과 비교했다. 앞의 네 함수는 CORE-MATH의 목록과 형식 전체에서 뽑은 binary32
입력으로, 일곱 함수 모두 무작위 입력과 경계 경우로 검사했다. `compoundn`의 기준값은 정확하게 계산한
`1 + x`에 `mpfr_pow_si`를 쓴 것이다. MPFR 4.2.2의 `mpfr_compound_si`는 음수 `n` 일부에서 마지막
자리가 틀렸고, 그 경우는 정확한 유리수 계산으로 판정했다.

| 함수 | 특수값(C23 Annex F) |
|---|---|
| `sinpi` | 정수에서 `x`의 부호를 가진 `+-0`; 반정수에서 `+-1`; `+-inf`에서 NaN |
| `cospi` | 반정수에서 `+0`; 정수에서 `+-1`; `+-inf`에서 NaN |
| `tanpi` | 정수에서 `+-0`(`x`의 부호, 홀수에서는 뒤집힘); 4분점에서 `+-1`; 짝수 `n`의 `n + 1/2`에서 `+inf`, 홀수이면 `-inf` |
| `rsqrt` | `+-0`에서 `+-inf`; 0보다 작으면 NaN; `+inf`에서 `+0`; 4의 거듭제곱에서 정확 |
| `pown` | 모든 `x`(quiet NaN 포함)에서 `pown(x, 0) = 1`; 그 밖에는 정수 `y`를 준 `pow`와 같다 |
| `rootn` | `n = 0`이거나 음수 `x`에 짝수 `n`이면 NaN; `rootn(+-0, n)`은 홀수 `n > 0`에서 `+-0`, 홀수 `n < 0`에서 `+-inf` |
| `compoundn` | `n = 0`이면 `x >= -1`이거나 NaN일 때 1; -1보다 작으면 NaN; `compoundn(-1, n)`은 `n > 0`에서 +0, `n < 0`에서 +inf |

```c
#include "proven/float_math.h"

double a = proven_float_sinpi(1.0 / 3);               /* 0.8660254037844386: sin(pi/3) */
double b = proven_float_sinpi(1e300);                 /* 0.0: an even integer, no reduction to get wrong */
double c = proven_float_cospi(1e15 + 0.375);          /* 0.3826834323650898 */
double d = proven_float_tanpi(-0.5);                  /* -inf: a pole */
double e = proven_float_rsqrt(2.0);                   /* 0.7071067811865476 */
double f = proven_float_pown(1.0001, 1000000);        /* 2.6747109931126854e+43 */
double g = proven_float_pown(0.1, 3);                 /* 0.0010000000000000002: the double 0.1, cubed, rounded once */
double h = proven_float_rootn(-27.0, 3);              /* -3.0, exactly */
double i = proven_float_rootn(2.0, 12);               /* 1.0594630943592953: a semitone */
double j = proven_float_compoundn(0.05 / 12, 120);    /* 1.647009497690283: ten years of 5 % a month */
float af = proven_float32_rsqrt(4.0f);                /* 0.5f, exactly */
float bf = proven_float32_compoundn(1.0f, 10);        /* 1024.0f, exactly */
float cf = proven_float32_sinpi(0.5f);                /* 1.0f */
float df = proven_float32_cospi(1.0f);                /* -1.0f */
float ef = proven_float32_tanpi(0.25f);               /* 1.0f */
float ff = proven_float32_pown(2.0f, -3);             /* 0.125f */
float gf = proven_float32_rootn(-8.0f, 3);            /* -2.0f */
(void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)af; (void)bf;
(void)cf; (void)df; (void)ef; (void)ff; (void)gf;
```

### 복소수 (`complex.h`, RFC-0058)

`proven_complex_t`는 binary64 두 부분 `re`, `im`의 구조체이고, `proven_complex32_t`는 그 binary32
판이다. C의 `_Complex`가 아니므로 MSVC를 포함한 모든 컴파일러에서 같고, 각 부분은 평범한 필드다.
`proven_complex(re, im)`로 만든다. 함수는 C의 `<complex.h>`와 같다. `proven_complex_add`, `_sub`,
`_mul`, `_div`, `_abs`, `_arg`, `_conj`, `_proj`, `_exp`, `_log`, `_pow`, `_sqrt`, `_sin`, `_cos`,
`_tan`, `_asin`, `_acos`, `_atan`, `_sinh`, `_cosh`, `_tanh`, `_asinh`, `_acosh`, `_atanh`가 있고,
`proven_complex32_`로도 같은 것이 있다.

함수마다 올바르게 반올림하는 연산으로 짠 고정된 식이다. `float_ops.h`의 산술과 `float_math.h`의
함수를 C 연산자로 쓰지 않고 이름으로 부른다. 그래서 컴파일러가 연산을 합치거나 넓히지 못하고, 모든
타깃이 같은 비트를 낸다. 테스트가 함수마다 출력의 해시를 x86-64의 것과 비교한다. 결과 전체가 올바르게
반올림되지는 않는다. 각 부분의 오차를 함수당 무작위 입력 20만 개로 GNU MPC와 비교해 쟀다. 입력은
어려운 곳(`|z| = 1` 근처, +-1과 +-i 근처, 분지 절단, 범위의 양 끝)에 몰았다.

| 함수 | 잰 최대 오차, 각 부분의 마지막 자리 단위(binary64) |
|---|---|
| `abs`, `arg` | 0.5 (올바르게 반올림하는 hypot과 atan2) |
| `mul` | 1.1 (각 부분은 곱 두 개의 합에 융합 보정 하나) |
| `exp`, `log`, `sqrt`, `sin`, `cos`, `sinh`, `cosh` | 2.0 |
| `div`, `asin`, `acos`, `asinh`, `acosh` | 3.4 |
| `atan`, `atanh` | 3.8 |
| `tan`, `tanh` | 4.6 (커지는 쪽 부분은 2^10까지만 시험: 그 너머에서는 MPC가 몇 분씩 걸리며, 결과는 +-1이나 +-i에 아주 작은 부분) |
| `pow` | `w log z`의 크기에 따라 커짐: `pow`는 C의 `cpow`가 흔히 그렇듯 `exp(w log z)` |

binary32 판은 binary64로 계산하고 각 부분을 한 번 반올림한다. 시험한 입력에서 오차는 최대 마지막 자리
0.5단위였으므로, 그 입력에서는 올바르게 반올림되었다. 범위 안에 드는 결과로 가는 도중에는 넘침도
아래넘침도 없다. `mul`과 `div`는 곱의 가수와 지수를 따로 들고 가고, `exp`, `sinh`, `cosh`는 지수를
마지막에 한 번 되돌린다. `|z| = 1` 근처에서 `log`의 실수부는 `log1p(x^2 + y^2 - 1) / 2`이고 인수를
정확히 더하므로, `log(1 + 2^-30 i)`의 실수부는 0이 아니라 2^-61이다.

분지 절단, 0, 무한대, NaN은 C23 Annex G(G.6)를 따른다. 0의 부호가 절단의 어느 쪽인지를 고른다.
`sqrt(-4 + i0) = 2i`, `sqrt(-4 - i0) = -2i`이다. 결과의 NaN 부분은 기본 NaN `0x7FF8000000000000`
(binary32 `0x7FC00000`)이다. Annex G가 부호를 정하지 않은 곳에서는 함수의 대칭이 주는 부호를 내고,
다음은 이렇다.

- `exp(-inf + i inf) = +0 + i0`, `exp(+inf + i inf) = +inf + i NaN`
- `sqrt(-inf + i NaN) = NaN + i inf`
- `acos(+-inf + i NaN) = NaN - i inf`
- `cos(NaN + i0) = NaN - i0`

{+-0, +-1e-300, +-0.5, +-1, +-2, +-1e300, +-inf, NaN}에서 고른 모든 부분 쌍에 대해, 각 부분의 종류(0,
유한, 무한, NaN)와 부호는 역시 Annex G를 따르는 glibc의 `<complex.h>`와 같다. 다른 곳은 Annex G가
부호를 정하지 않은 곳과 `div`의 0 부호뿐이다. `div`의 0 부호는 `z conj(w) / |w|^2`의 것이고, Annex G는
이를 정하지 않는다. (0 + 0i) / (-1 - 0i)는 여기서 -0 + 0i이고 glibc에서는 -0 - 0i이다. 정확한 0은
`mul`을 거쳐도 IEEE의 부호를 유지하므로 (-0 + i)(1 + 0i)는 허수축의 왼쪽에 남는다.

`pow(z, 0) = 1`은 NaN을 포함한 모든 `z`에서 성립한다. double의 `pow`와 같다.

```c
#include "proven/complex.h"

const proven_complex_t z = proven_complex(1.0, 2.0), w = proven_complex(3.0, -4.0);
const proven_complex_t a = proven_complex_add(z, w);         /* 4 - 2i */
const proven_complex_t s = proven_complex_sub(z, w);         /* -2 + 6i */
const proven_complex_t m = proven_complex_mul(z, w);         /* 11 + 2i */
const proven_complex_t q = proven_complex_div(z, w);         /* -0.2 + 0.4i */
const double r = proven_complex_abs(w);                      /* 5.0 */
const double t = proven_complex_arg(w);                      /* -0.9272952180016122 */
const proven_complex_t c = proven_complex_conj(z);           /* 1 - 2i */
const proven_complex_t j = proven_complex_proj(proven_complex(-1.0 / 0.0, 2.0));   /* inf + i0 */
const proven_complex_t e = proven_complex_exp(proven_complex(0.0, 3.141592653589793));
                                                             /* -1 + 1.2246467991473532e-16 i */
const proven_complex_t l = proven_complex_log(proven_complex(-1.0, 0.0));          /* 0 + i pi */
const proven_complex_t p = proven_complex_pow(proven_complex(0.0, 1.0), proven_complex(0.0, 1.0));
                                                             /* i^i = 0.20787957635076193 */
const proven_complex_t sq = proven_complex_sqrt(proven_complex(-4.0, -0.0));        /* -2i: the cut's lower side */
const proven_complex_t sn = proven_complex_sin(z);           /* 3.165778513216168 + 1.959601041421606i */
const proven_complex_t cs = proven_complex_cos(z);           /* 2.0327230070196656 - 3.0518977991517997i */
const proven_complex_t tn = proven_complex_tan(z);           /* 0.03381282607989669 + 1.0147936161466335i */
const proven_complex_t as = proven_complex_asin(proven_complex(2.0, 0.0));
                                                             /* pi/2 + 1.3169578969248166i: on the cut */
const proven_complex_t ac = proven_complex_acos(proven_complex(2.0, 0.0));          /* -1.3169578969248166i */
const proven_complex_t at = proven_complex_atan(z);          /* 1.3389725222944935 + 0.40235947810852507i */
const proven_complex_t sh = proven_complex_sinh(z);          /* -0.4890562590412937 + 1.4031192506220405i */
const proven_complex_t ch = proven_complex_cosh(z);          /* -0.64214812471552 + 1.0686074213827783i */
const proven_complex_t th = proven_complex_tanh(z);          /* 1.1667362572409197 - 0.24345820118572525i */
const proven_complex_t ash = proven_complex_asinh(z);        /* 1.4693517443681854 + 1.0634400235777521i */
const proven_complex_t ach = proven_complex_acosh(proven_complex(-1.0, 0.0));       /* 0 + i pi */
const proven_complex_t ath = proven_complex_atanh(proven_complex(2.0, 0.0));
                                                             /* 0.5493061443340549 + i pi/2 */
const proven_complex32_t zf = proven_complex32(1.0f, 2.0f), wf = proven_complex32(3.0f, -4.0f);
const proven_complex32_t af = proven_complex32_add(zf, wf), sf = proven_complex32_sub(zf, wf);
const proven_complex32_t mf = proven_complex32_mul(zf, wf), qf = proven_complex32_div(zf, wf);
const float rf = proven_complex32_abs(wf), tf = proven_complex32_arg(wf);       /* 5.0f, -0.9272952f */
const proven_complex32_t cf = proven_complex32_conj(zf), jf = proven_complex32_proj(zf);
const proven_complex32_t ef = proven_complex32_exp(zf);      /* -1.1312044f + 2.4717267f i */
const proven_complex32_t lf = proven_complex32_log(zf);      /* 0.804719f + 1.1071488f i */
const proven_complex32_t pf = proven_complex32_pow(zf, proven_complex32(2.0f, 0.0f));   /* -3 + 4i */
const proven_complex32_t qrf = proven_complex32_sqrt(wf);    /* 2 - i */
const proven_complex32_t snf = proven_complex32_sin(zf), csf = proven_complex32_cos(zf), tnf = proven_complex32_tan(zf);
const proven_complex32_t asf = proven_complex32_asin(zf), acf = proven_complex32_acos(zf), atf = proven_complex32_atan(zf);
const proven_complex32_t shf = proven_complex32_sinh(zf), chf = proven_complex32_cosh(zf), thf = proven_complex32_tanh(zf);
const proven_complex32_t ashf = proven_complex32_asinh(zf), achf = proven_complex32_acosh(zf), athf = proven_complex32_atanh(zf);
(void)a; (void)s; (void)m; (void)q; (void)r; (void)t; (void)c; (void)j; (void)e; (void)l; (void)p; (void)sq;
(void)sn; (void)cs; (void)tn; (void)as; (void)ac; (void)at; (void)sh; (void)ch; (void)th; (void)ash; (void)ach;
(void)ath; (void)af; (void)sf; (void)mf; (void)qf; (void)rf; (void)tf; (void)cf; (void)jf; (void)ef; (void)lf;
(void)pf; (void)qrf; (void)snf; (void)csf; (void)tnf; (void)asf; (void)acf; (void)atf; (void)shf; (void)chf;
(void)thf; (void)ashf; (void)achf; (void)athf;
```

### C의 `_Complex`와 오가기

이미 `double _Complex` 값을 쓰는 코드는 `proven_complex_from_c(z)`와 `proven_complex_to_c(z)`로,
`float _Complex`는 `proven_complex32_from_c`와 `_to_c`로 넘어온다. 두 부분을 비트 그대로 옮기며, NaN의
페이로드와 0의 부호도 유지한다. `<complex.h>`도 libm도 필요 없다. 컴파일러에 `_Complex`가 있는 곳에서만
선언된다. `__STDC_NO_COMPLEX__` 아래, C++, Microsoft 자체 컴파일러에서는 없다(clang-cl에는 있다). 선언된
곳에서는 `PROVEN_HAVE_C_COMPLEX`가 1이다. 넘어가는 것은 표현뿐이다. `double _Complex`의 `a * b`는 여전히
컴파일러의 공식이고, 그 비트는 컴파일러와 옵션(`-ffast-math`, `-fcx-limited-range`)에 따라 달라진다.
그러므로 계산은 여기서 하고 경계에서만 변환하라.

```c
#if PROVEN_HAVE_C_COMPLEX
const double _Complex c = proven_complex_to_c(proven_complex(1.0, 2.0));
const proven_complex_t m = proven_complex_mul(proven_complex_from_c(c), proven_complex(3.0, -4.0));
const double _Complex back = proven_complex_to_c(m);                        /* 11 + 2i */
const proven_complex32_t f = proven_complex32_from_c(proven_complex32_to_c(proven_complex32(1.0f, -0.0f)));
(void)back; (void)f;                                                        /* 1 - 0i: 부호 유지 */
#endif
```

## 4. 형식 문자열 문법
포매터는 의도적으로 작은 문법을 받아들인다.

### 치환 필드
지원되는 형식:

- `{}`: 다음 positional argument
- `{0}`: 첫 번째 사용자 argument
- `{1}`: 두 번째 사용자 argument
- `{2}`: 세 번째 사용자 argument
- 이하 계속

번호 매김은 사용자 대상이며 0부터 시작한다.
구현은 인덱스 0에 숨겨진 sentinel을 저장하고, 사용자 인덱스 `0`을 내부 argument 슬롯 `1`로 매핑한다.

**호출이 넘기는 인자의 수**(v0.109.0부터 명시된 규칙): `{}`는 앞의 `{}`가 가리킨 인자의 다음 것을
가리키며 0에서 시작한다. `{N}`은 N을 가리키고 그 순번을 움직이지 않는다. 호출은 가리킨 가장 큰
번호에 1을 더한 수만큼 정확히 넘긴다. 하나 적으면 비는 자리가 생기고, 하나 많으면 아무도 보이지
않는 인자가 생기며, 어느 쪽이든 아무것도 쓰지 않고 `PROVEN_ERR_INVALID_ARG`를 돌려준다.
`proven_fmt_arg_count(fmt)`는 이 규칙을 형식 문자열에 적용하므로, 시험이나 프로젝트 자체 스크립트가
리터럴 형식을 검사할 수 있다. `-DPROVEN_FMT_CHECK_ARGS`로 빌드한 라이브러리는 개수가 틀리면 대신
패닉(panic)하며, 메시지에 형식과 두 개수가 담긴다(`proven fmt: "{} and {}" names 2 argument(s), 1 given`).
C23에는 상수식에서 문자열 리터럴을 읽을 방법이 없어 컴파일 시점에는 검사할 수 없다.

### 중괄호 이스케이프
- `{{`는 리터럴 `{`가 된다
- `}}`는 리터럴 `}`가 된다

### 레이아웃 명세
```text
{:[[fill]align][sign][#][0][width][.precision][type]}
```

모든 부분은 선택적이며, 순서는 나머지 세계가 사용하는 것과 같다. 따라서 Python이나
Rust에서 복사한 스펙은 여기서도 그곳과 같은 의미를 가진다.

| 부분 | 값 | 하는 일 |
|---|---|---|
| `align` | `<` `>` `^` | 왼쪽, 오른쪽, 가운데. 기본값 `>`. |
| `fill` | align 앞에 오는 임의의 문자 | 패딩 문자. 기본값은 공백. |
| `sign` | `+` 또는 공백 | 음수가 아닌 수에 부호를 강제하거나, 부호 자리를 하나 예약한다. |
| `#` | | 대체 형식(alternate form): `0x`, `0X`, `0o`, `0b` 접두어. 정수 전용. |
| `0` | | 0 채움. `42`에 대한 `{:08}`은 `00000042`. |
| `width` | 숫자, 최대 10000 | 최소 필드 width. |
| `.precision` | `.N` | float의 소수 자릿수(최대 60), 문자열이 보일 최대 바이트 수(최대 10000, UTF-8 문자 경계까지 줄임). 정수에는 쓸 수 없다. |
| `type` | `x X o b d`(int), `f e E g G r`(float) | 기수(base)와 대소문자. `f` 고정, `e`/`E` 과학적 표기(printf `%e`/`%E`), `g`/`G` printf의 `%g`/`%G`, `r` 최단 라운드트립. |

과거에 거짓이었던 만큼 알아둘 가치가 있는 두 가지가 있다.

- **선행 `0`은 0 채움이지 width의 첫 자리가 아니다.** `{:08}`은 v26.07.12f 전까지
  `"      42"`를 만들었다(공백 패딩, 오류 없음). 명시적 fill은 여전히 우선한다:
  `{:*>08}`은 `*`로 채운다.
- **0 채움은 부호와 자릿수 사이에 들어간다.** `42`에 대한 `{:+08}`은
  `+0000042`이며, `0000+42`가 아니다. 패딩은 숫자의 일부이고, 숫자의 부호가 먼저
  온다.

### 부동소수점
`{}`는 정확히 반올림된 소수점 이하 6자리를 준다. `{:.3}`은 3자리, `{:.0}`은 0자리를
준다. 타입 글자는 printf의 것이며, printf가 쓰는 것을 자릿수 하나까지 똑같이 쓴다:

| 스펙 | printf | 0.1 + 0.2 | 1234567.0 | 1e-5 |
|---|---|---|---|---|
| `{:f}`, `{:.2f}` | `%f`, `%.2f` | `0.300000`, `0.30` | `1234567.000000` | `0.000010` |
| `{:e}`, `{:E}` | `%e`, `%E` | `3.000000e-01` | `1.234567e+06` | `1.000000E-05` (`{:E}`) |
| `{:g}`, `{:.3g}`, `{:G}` | `%g`, `%.3g`, `%G` | `0.3` | `1.23457e+06`, `1.23e+06` | `1e-05`, `1E-05` (`{:G}`) |
| `{:r}` | 없음 | `0.30000000000000004` | `1234567` | `1e-05` |

- `{:g}`는 printf의 `%g`다: `precision`개의 **유효** 자릿수(기본 6, `{:.0g}`은 1). 그
  자릿수로 *반올림한* 값의 지수가 -4보다 작거나 precision 이상이면 과학적 표기, 아니면 고정
  형식이고, 끝의 0은 지운다. 999999.5는 `1e+06`이다.
- `{:r}`은 같은 double로 다시 읽히는 가장 짧은 표현이다 - 라운드트립 직렬화용 형식.
  **v0.114.0 전까지는 이것이 `{:g}`였다.** `{:r}`에 precision이나 `#`을 붙이면 거부된다.
- `f`, `e`, `g`의 `#`는 printf의 대체 형식이다: 소수점을 항상 쓰고, `g`는 끝의 0을 남긴다
  (2.0에 `{:#g}`는 `2.00000`).
- `f`, `e`, `g` 글자 아래에서 무한대와 NaN은 printf의 표기다: `inf`, `-inf`, `nan`, `-nan`
  (부호 비트가 켜진 NaN, glibc처럼), `E`와 `G`에서는 `INF`, `NAN`이고, `0` 플래그나 채움 문자에서도
  공백으로 채운다. `{}`와 `{:r}`은 `Inf`, `-Inf`, `NaN`을 쓴다.

v26.07.12i 전까지 **이 중 어느 것도 존재하지 않았다**: 모든 float은 영원히 정확히
6자리 소수로만 나왔다. 정확 엔진은 언제나 이 모든 것을 할 수 있었으나, `{}` 문법이
그것에 도달하지 못했을 뿐이다. 눈에 보이는 대가는 float 컬럼을 정렬할 수 없다는
것이었다. `12.5`는 9자 폭으로, `100.0`은 10자 폭으로 렌더링되었기 때문이다.

```c
proven_byte_t buf[64];
proven_u8str_t line = proven_u8str_borrow(buf, sizeof buf);
(void)proven_u8str_append_fmt(&line, "{:>9.2}", PROVEN_ARG(12.5));    /* "    12.50" */
```

### 문자열: `.N`
C 문자열이나 뷰에 대한 `{:.N}`은 printf의 `%.Ns`처럼 최대 N바이트를 보인다. N번째 바이트가 UTF-8
문자 안에 떨어지면 그 문자가 시작하는 곳까지 줄여서, 문자의 일부만 나오는 일이 없다(v0.109.0부터,
그 전에는 거부했다). 너비와 정렬은 남은 부분에 적용된다. `"abc"`에 `{:6.2}`는 `"    ab"`,
`{:<6.2}`는 `"ab    "`이다. C 문자열은 N바이트보다 더 읽지 않으므로 그 안에서 끝나지 않아도 된다.
UTF-8이 아닌 바이트는 N이 가리키는 곳에서 자른다.

### printf와 다른 점
정수와 문자열 변환에서는 다음이 전부다(각각 glibc와 비교했다).

| proven | printf | proven 결과 | printf 결과 |
|---|---|---|---|
| 0에 대한 `{:#x}` | `%#x` | `0x0` | `0` |
| 8에 대한 `{:#o}` | `%#o` | `0o10` | `010` |
| NULL C 문자열에 대한 `{}` | `%s` | 없음 | `(null)` (glibc, C에서는 정의되지 않음) |
| `"h\xc3\xa9llo"`에 대한 `{:.2}` | `%.2s` | `h` | `h\xc3` (문자의 절반) |
| `{:^5}` | 없음 | 가운데 정렬 | - |
| 999999.5에 `{:#g}` | `%#g` | `1.00000e+06` (C17) | `1.e+06` (glibc 2.41: 반올림 자리올림에서 0을 잃음) |

나머지는 같은 바이트를 낸다. `{}`는 `%d`, `%u`, `%lld`, `%zu`, `%c`, `%s`와, `{:5}`는 `%5d`, `%5s`와
(문자열도 기본은 오른쪽 정렬이고, 너비는 printf처럼 바이트를 센다), `{:<5}`는 `%-5d`, `%-5s`와,
`{:05}`는 `%05d`와(0은 부호 뒤에), `{:+}`와 `{: }`는 `%+d`, `% d`와, `{:x}`, `{:X}`, `{:o}`는
음수 `int`에서도(`ffffffff`) `%x`, `%X`, `%o`와, `{:08X}`는 `%08X`와, 0이 아닌 값의 `{:#x}`와
`{:#010x}`는 `%#x`, `%#010x`와, `{:.N}`은 문자가 온전할 때 `%.Ns`와, 포인터는 glibc의 `%p`와 같다.
부동소수점은 위 절에 있다.

### 인자가 지킬 수 없는 명세는 에러다
double에 대한 `{:x}`, 정수에 대한 `{:.2}`, 정수에 대한 `{:f}`, 문자열에 대한 `{:#}`:
모두 `PROVEN_ERR_INVALID_FORMAT`.

이들은 과거에 *무시*되었다 - double에 대한 `{:x}`는 `3.500000`을 출력하고 성공을
보고했다. 호출자는 무언가를 요청하고, 다른 것을 받았으며, 그것이 제대로 되었다는
말을 들었다. 그것은 있을 수 있는 최악의 결과이며, 거부하는 것보다 나쁘다.

### `char` and `bool`

`PROVEN_ARG('Z')`는 `Z`로 렌더링되고, `bool`은 `true` 또는 `false`로 렌더링된다.
둘 다 과거에는 정수 경로를 거쳤으므로, 문자가 `90`으로 출력되었고 문자 하나를
방출할 방법이 아예 없었다 - hex 덤프의 ASCII 컬럼은 별도 버퍼에서 손으로 만들어
문자열로 넘겨야 했다. 이제 대문자 hex 덤프는 한 개의 루프다.

```c
proven_byte_t hexbuf[64];
proven_u8str_t hexline = proven_u8str_borrow(hexbuf, sizeof hexbuf);
unsigned char byte = 0xde;
(void)proven_u8str_append_fmt(&hexline, "{:02X} ", PROVEN_ARG((unsigned)byte));
(void)proven_u8str_append_fmt(&hexline, "{}", PROVEN_ARG((char)'.'));
```

## 5. 형식화 API
### `proven_u8str_fmt_internal(...)`

```text
proven_fmt_result_t proven_u8str_fmt_internal(
proven_allocator_t alloc,
proven_u8str_t *str,
bool trunc,
const char *fmt,
proven_allocator_t scratch,
const proven_arg_t *args,
proven_size_t args_count
);
```

이것은 내부 포매팅 엔진이다.
사용자 코드는 보통 대신 공개 매크로를 호출해야 한다.

파라미터:

- `alloc`: 문자열이 커져야 할 때 사용되는 할당자
- `str`: 목적지 U8 문자열
- `trunc`: true이면 best-effort 잘림을 허용하고, false이면 atomic(원자적) 동작을 유지
- `fmt`: 포맷 텍스트
- `scratch`: 필요할 때 임시 alias 패칭에 사용되는 할당자
- `args`: 인덱스 0의 숨겨진 sentinel을 포함한 포맷 argument 배열
- `args_count`: sentinel을 포함한 `args`의 총 길이

반환값:

- `proven_fmt_result_t`

중요한 규칙:

- `args_count`는 플레이스홀더 개수에 숨겨진 sentinel을 더한 값과 일치해야 한다
- 사용되지 않는 여분의 argument는 오류다
- 누락된 argument는 오류다
- 엔진이 목적지 문자열과 빌려온 뷰 argument 사이의 aliasing을 감지하면, 실패 atomicity를 보존하기 위해 임시 작업용(scratch) 할당자를 사용할 수 있다

### `proven_u8str_append_fmt(str, fmt, ...)`

고정 용량 문자열로의 atomic(원자적) 포매팅.
결과가 들어맞지 않으면, 함수는 실패를 보고하고 목적지를 변경하지 않는다.

전부 아니면 전무(all-or-nothing) 동작을 원할 때 사용하라.

### `proven_u8str_append_fmt_trunc(str, fmt, ...)`

Best-effort 포매팅.
들어맞는 만큼 기록하고, 얼마나 기록되었는지와 얼마나 필요했는지를 보고한다.
v0.109.0부터는 UTF-8 문자 사이에서만 자른다. 통째로 들어가지 않는 문자는 빠진다.

부분 출력이 허용될 때 사용하라.

### `proven_u8str_append_fmt_grow(alloc, str, fmt, ...)`

성장 가능한(growable) 포매팅.
제공된 할당자를 통해 목적지 문자열을 재할당할 수 있다.
할당 실패 시, 기존 문자열은 유효하게 유지된다.

수동 용량 계획 없이 출력을 들어맞게 하고 싶을 때 사용하라.

### `proven_u8str_append_fmt_with_scratch(alloc, str, fmt, scratch, ...)`

별도의 scratch 할당자를 사용하는 성장 가능한 포매팅.
argument 목록에 목적지 버퍼와 alias할 수 있는 문자열 뷰가 있어 임시 패칭이 필요할 때 유용하다.

`alloc`과 `scratch` 모두에 실제 할당자를 사용하라.
호출에 충분할 만큼 수명이 길지 않은 한, 죽은 아레나(arena)나 일회용 임시 버퍼를 넘기지 마라.

### `proven_fmt_to(buf, cap, fmt, ...)`

고정 버퍼에 쓰는 snprintf 모양의 호출이다. `cap`은 NUL을 포함하고, 최대 `cap - 1`바이트를 쓰며,
`cap > 0`이면 텍스트는 언제나 NUL로 끝난다(에러 뒤에는 비어 있다). 들어가지 않는 출력은 UTF-8 문자
사이에서 잘리고, `PROVEN_ERR_OUT_OF_BOUNDS`와 함께 `written`은 남긴 바이트, `required`는 전체
길이(NUL 제외)를 알린다. `cap == 0`이면 길이만 재며 이때 `buf`는 NULL이어도 된다.
`proven_u8str_borrow`와 `proven_u8str_append_fmt_trunc`를 한 번에 하는 것이다(v0.109.0부터).

```c
char line[64];
proven_fmt_result_t r = proven_fmt_to(line, sizeof line, "{:<10.8}|{:>6}", PROVEN_ARG("filename.txt"), PROVEN_ARG(42));
/* line is "filename  |    42", r.written == 17 == r.required */
(void)r;
```

### `proven_fmt_arg_count(fmt)`

`fmt`로 하는 호출이 넘겨야 할 인자 수(「치환 필드」의 규칙), 또는 `fmt`가 형식이 아니면
`PROVEN_ERR_INVALID_FORMAT`. 형식만 읽으며, 각 인자가 명세에 맞는지는 호출이 검사한다.

```c
proven_result_size_t n = proven_fmt_arg_count("{} of {1:x}, {{literal}}");   /* n.value == 2 */
(void)n;
```

### 부동소수점 형식화 정책 이음매
공개 float 정책 헤더는 float 포매팅을 위한 명시적 정책 레이어를 제공한다.
의도적으로 작으며, 정확한 고정 precision 포매터를 기본 경로로 유지한다.

주요 진입점은 다음과 같다.

- `proven_float_format_f64_policy(...)`
- `proven_float_format_f32_policy(...)`
- `proven_float_format_options_fixed_default()`
- `proven_float_format_options_shortest()`

정책 참고 사항:

- `PROVEN_FLOAT_FORMAT_POLICY_DEFAULT`와 `PROVEN_FLOAT_FORMAT_POLICY_SIMPLE`은 정확한 고정 precision 출력(정확히 반올림, round-half-to-even)을 선택한다.
- `PROVEN_FLOAT_FORMAT_POLICY_RYU`는 최단 출력 정책 분기다.
- 정책 API는 지원되지 않는 enum 값에 대해 `PROVEN_ERR_INVALID_ARG`를 반환한다.
- 정책 API는 호출자가 제공한 버퍼가 너무 작을 때 `PROVEN_ERR_OUT_OF_BOUNDS`를 반환한다.

예:

```c
char buf[128];
proven_size_t written = 0;
proven_err_t err = proven_float_format_f64_policy(
    buf,
    sizeof buf,
    0.1,
    PROVEN_FLOAT_FORMAT_POLICY_RYU,
    proven_float_format_options_shortest(),
    &written
);
if (proven_is_ok(err)) {
    /* buf holds the shortest form that parses back to exactly 0.1 */
    proven_println("{}", PROVEN_ARG_CSTR_N(buf, written));
}
```

### `PROVEN_FMT_IS_OK(res)`

`proven_fmt_result_t`를 검사하는 작은 헬퍼 매크로.
의도를 간결하게 유지하고 싶을 때 사용하라.

예:

```c
proven_result_u8str_t rs = proven_u8str_create(alloc, 32);
if (proven_is_ok(rs.err)) {
    proven_u8str_t s = rs.value;

    proven_fmt_result_t r = proven_u8str_append_fmt_grow(
        alloc,
        &s,
        "name={} score={:0>4}",
        PROVEN_ARG("ada"),
        PROVEN_ARG(42)
    );
    if (!PROVEN_FMT_IS_OK(r)) {
        /* the string is untouched: grow-mode formatting is failure-atomic */
        proven_eprintln("formatting failed");
    }

    proven_u8str_destroy(alloc, &s);
}
```

### 콘솔식 헬퍼
`sysio` 레이어는 같은 포매터 기계를 사용하는 print 헬퍼들을 제공한다.

- `proven_print(fmt, ...)`
- `proven_println(fmt, ...)`
- `proven_eprint(fmt, ...)`
- `proven_eprintln(fmt, ...)`

이들은 stdout이나 stderr로 직접 포맷 출력을 원할 때 편리하다.
여전히 `proven_err_t`를 반환하므로, 출력이 중요할 때는 결과를 검사하라.

예:

```c
if (!proven_is_ok(proven_println("hello {}", PROVEN_ARG("world")))) {
    /* the write to stdout failed - a closed pipe, a full disk */
    proven_eprintln("stdout is not writable");
}
```

### 5.1. 내가 만든 타입 형식화하기
`PROVEN_ARG`는 `_Generic` 위에 세워졌고, `_Generic`은 컴파일 시점에 알려준 타입에
대해서만 디스패치할 수 있다. 당신의 타입은 알려줄 수 없다. 그래서 포매터의 argument
집합 — 정수, float, 문자열, 포인터, datetime — 은 **닫힌** 집합이었다: `ex_rect_t`,
`uuid_t`, `vec3_t`는 `{}`에 전혀 넘길 수 없었다.

이를 우회하는 두 방법은 모두 나빴다. 값을 scratch 문자열로 미리 포매팅해서 *그것*을
넘기는 방법: 값마다 할당과 복사가 로깅 경로에서 발생하는데, 로깅 경로야말로 할당이
바로 실패한 상황에서도 계속 동작해야 하는 유일한 경로다. 아니면 필드를 하나씩
출력하고 컬럼 정렬은 포기하는 방법.

`PROVEN_ARG_OF(&obj, render)`가 그 문이다.

```c
proven_err_t render(proven_fmt_sink_t out, const void *obj);
```

그 시그니처의 형태로부터 세 가지가 따라 나온다.

- **렌더러는 버퍼가 아니라 sink를 받는다.** 렌더러는 공간이 얼마나 있는지 알 필요가
  없고, 무엇도 오버플로할 수 없다. `proven_fmt_put`으로 방출한다.
- **합성(compose)된다.** 렌더러는 포매터를 다시 호출할 수 있으며 — 스택 버퍼로,
  할당자 없이 — 그 결과를 sink에 넘길 수 있다. 필드 자체가 사용자 타입인 타입도
  자연스럽게 중첩된다.
- **Width, fill, alignment가 동작한다.** 포매터는 렌더러를 **두 번** 실행한다:
  먼저 counting sink에 대해 출력 폭을 알아내고, 그다음 실제로, 그 주위에 패딩을
  적용하여 실행한다. 이것이 `{:>10}`이 당신의 타입 컬럼을 int 컬럼을 정렬하는 것과
  똑같이 정렬하는 이유이며, 렌더러가 **결정적(deterministic)**이어야 하고 `obj`를
  변경해서는 안 되는 이유다. 두 패스가 불일치하면, 포매터는 정렬된 컬럼에 잘못된
  폭의 필드를 방출하고 나중에 알아차리게 하는 대신 `PROVEN_ERR_INVALID_ARG`를
  반환한다.

포매터가 **하지 않을** 일은 추측이다. 사각형에 대한 `{:x}`, UUID에 대한 `{:.2}`,
행렬에 대한 `{:+}` — 라이브러리는 그것들이 당신의 타입에 무엇을 의미하는지 전혀
모르므로, `PROVEN_ERR_INVALID_FORMAT`으로 거부한다. 그럴듯한 답을 지어내고 성공을
보고하는 것이야말로 포매터가 거짓말을 시작하는 방식이다. 당신이 요청하지 않은 타입
글자는 오류보다 낫지 않다.

테스트 스위트가 컴파일하고 실행함:

<!-- example: manual/examples/ko/ex_08_fmt_custom.c -->
```c
/*
 * 라이브러리가 들어 본 적 없는 타입을 형식화하기.
 *
 * `PROVEN_ARG` 는 `_Generic` 위에 서 있고, 그것은 미리 알려 준 타입에만 갈래를 태울 수
 * 있다 - 그리고 여러분의 타입을 알려 줄 방법이 없다. 그래서 `PROVEN_ARG_OF` 가 생기기
 * 전에는 `ex_rect_t` 를 찍을 방법이 아예 없었다. 임시 문자열에 미리 형식화해서 그것을
 * 건네거나(값마다 할당 한 번과 복사 한 번, 그것도 할당하면 안 되는 그 로그 경로에서),
 * 필드를 하나씩 찍고 열 맞추기는 포기하거나 둘 중 하나였다.
 *
 * 렌더러는 버퍼가 아니라 *그릇*을 받는다. 그것이 이 방식을 조립 가능하게 만든다. 렌더러는
 * 형식화기를 다시 부를 수 있고, 그 출력은 그저 어딘가로 가는 바이트다. 그리고 형식화기가
 * 내보내기 전에 렌더러의 출력을 재기 때문에 - 세는 그릇에 대고 한 번 돌려 본다 - 폭과
 * 채움과 정렬이 사용자 타입에서도 int 에서와 똑같이 먹는다.
 */

typedef struct { int w, h; } ex_rect_t;

static proven_err_t render_rect(proven_fmt_sink_t out, const void *obj) {
    const ex_rect_t *r = (const ex_rect_t *)obj;

    /* 조립: 형식화기를 스택 버퍼로. 할당자는 어디에도 없다. */
    proven_byte_t tmp[64];
    proven_u8str_t s = proven_u8str_borrow(tmp, sizeof tmp);
    proven_fmt_result_t f = proven_u8str_append_fmt(&s, "{}x{}",
                                                    PROVEN_ARG(r->w), PROVEN_ARG(r->h));
    if (!PROVEN_FMT_IS_OK(f)) return f.err;

    return proven_fmt_put(out, proven_u8str_as_view(&s));
}

int main(void) {
    ex_rect_t a = { .w = 1920, .h = 1080 };
    ex_rect_t b = { .w = 640,  .h = 480  };

    proven_byte_t buf[128];
    proven_u8str_t line = proven_u8str_borrow(buf, sizeof buf);

    /* 다른 인자와 똑같다. */
    proven_fmt_result_t r = proven_u8str_append_fmt(&line, "mode={}", PROVEN_ARG_OF(&a, render_rect));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "a user type should format");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&line), PROVEN_LIT("mode=1920x1080")),
                    "the renderer's bytes should be what came out");

    /* 그리고 정렬된다. 형식화기가 먼저 재는 이유가 바로 이것이다 - 사용자 정의 값의 열이
     * 다른 무엇의 열과 똑같이 줄을 맞춘다. */
    (void)proven_u8str_reset(&line);
    r = proven_u8str_append_fmt(&line, "[{:>10}]\n[{:>10}]",
                                PROVEN_ARG_OF(&a, render_rect),
                                PROVEN_ARG_OF(&b, render_rect));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "two user types should format");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&line),
                                         PROVEN_LIT("[ 1920x1080]\n[   640x480]")),
                    "both rows should be right-aligned to the same width");

    /* 여러분의 타입에 대해 라이브러리가 해석할 수 없는 지정자는 추측하지 않고 거부된다.
     * 사각형에 `{:x}` 는 뜻이 없고, 성공했다고 알리면서 그럴듯한 무언가로 답하는 것이
     * 형식화기가 여러분에게 거짓말을 시작하는 방식이다. */
    (void)proven_u8str_reset(&line);
    r = proven_u8str_append_fmt(&line, "{:x}", PROVEN_ARG_OF(&a, render_rect));
    EXAMPLE_REQUIRE(r.err == PROVEN_ERR_INVALID_FORMAT,
                    "a type letter on a user type should be an error");

    return EXAMPLE_OK();
}
```

## 6. 콘솔 출력 헬퍼
### `proven_println`은 무엇이고, 비용은 얼마인가

`proven_println("{}", PROVEN_ARG(x))`는 프로그램에서 텍스트를 내보내는 가장 짧은 방법이며, 진단
출력이나 일회성 도구, 출력이 몇 줄뿐인 프로그램에는 알맞은 도구다.

루프에는 잘못된 도구인데, 그 이유는 호출 지점에서 보이지 않으므로 명시할 가치가 있다. **호출 하나가
각각 하나의 write 시스템 콜이다.** `proven_println` 만 번 호출은 시스템 콜 만 번이고, 이는 포매팅
자체보다 대략 두 자릿수만큼 비싸다. `printf`는 libc가 대신 flush해 주는 버퍼 뒤에 이것을 숨긴다. 이
라이브러리는 여러분 모르게 버퍼링하지 않는데, 요청하지 않은 버퍼는 종료 시점에, 크래시 때, 또는 두
기록자가 뒤섞일 때 여러분을 놀라게 하는 버퍼이기 때문이다.

**할당에 관한 주의 하나.** 줄은 512바이트 스택 버퍼에 포매팅되므로 일반적인 줄은 할당 비용이 0이다.
들어가지 *않는* 줄은 거부되는 대신 그 호출에 한해 전역 힙(heap)으로 물러난다 — 길다는 이유로 출력을
거부하는 편이 더 나쁘기 때문이다. 이는 allocator 매개변수가 없는 호출이 그래도 할당할 수 있는
라이브러리 내 유일한 지점이며, 과도하게 긴 경우로 한정된다. 아무것도 할당하지 않는다는 보장이
필요하다면 직접 버퍼에 포매팅한 뒤 그것을 기록할 것.

출력량이 문제가 될 때는 `proven_sysio_stdout_buffered`에서 버퍼드 쓰기 스트림(writer)를 받아 거기에 포매팅한다 —
argument 규칙은 동일하고, 줄마다 한 번이 아니라 flush마다 한 번의 시스템 콜이 된다.
[Chapter 5](manual-05-hosted-services-ko.md)가 스트림 계층을 다룬다.

잘못된 예 — 출력하면서 스캐닝용 argument 생성자를 집어들기:

```text
proven_println("{}", PROVEN_SCAN_ARG(&x));   /* wrong: that builds a scan destination */
```

이 섹션은 상세 I/O API가 Chapter 5에 있기 때문에 의도적으로 짧다.
포매터 사용자에게 중요한 점은 콘솔 헬퍼들이 문자열 append API와 같은 argument 규칙을 공유한다는 것이다.

흔한 실수:

- `proven_println`에 `PROVEN_SCAN_ARG`를 사용하기
- 모든 포맷 문자열에 `PROVEN_LIT`이 필요하다고 가정하기
- 출력 함수도 여전히 실패할 수 있다는 것을 잊기

## 7. 스캐너 데이터 모델
스캐너는 당신이 이미 가지고 있는 바이트 위의 커서다. 텍스트를 소유하지 않고,
복사하지 않으며, 어디에서도 읽지 않는다 - `proven_scan_t`는 뷰에 오프셋을 더한
것이며, 그것이 전부다.

```text
typedef struct {
    proven_u8str_view_t view;    /* the bytes being read; not owned */
    proven_size_t       cursor;  /* how far in we are */
} proven_scan_t;
```

이것이 `scanf`와 다른 이유이므로 언급할 가치가 있는 두 가지 결과:

- **스캐너는 절대 할당하지 않고 당신의 입력에 절대 기록하지 않는다.** 스캔된 단어는
  원본 바이트 *안*을 가리키는 `proven_u8str_view_t`로 반환된다. 그것은 정확히 그
  바이트가 유효한 동안만 유효하며, 그 이상은 아니다. 그것들보다 오래 살아야 한다면,
  `proven_u8str_create_from_view()`로 복사하라.
- **커서는 당신의 것이다.** 그것은 평범한 필드다. 저장하거나, 복원하거나, 손으로
  진행시킬 수 있다(§12는 `proven_scan_skip_until` 이후 정확히 그렇게 한다). 스캐너의
  어떤 것도 당신에게 숨겨져 있지 않으므로, 당신을 위해 되돌려야 할 것도 없다.

`proven_scan_init()`은 잘못된 형식의 뷰(`size > 0`인데 null 포인터)를 신뢰하는 대신
빈 뷰로 정규화한다. 따라서 쓰레기로부터 만들어진 스캐너는 역참조 대신 입력 끝(EOF)으로
읽힌다.

각 primitive는 값을 그것을 지키는 오류와 짝지은 result 구조체를 반환한다:
`proven_result_i64_t`, `proven_result_u64_t`, `proven_result_f64_t`,
`proven_result_u8str_view_t`. **오류가 `PROVEN_OK`가 아닌 한 값은 무의미하다** -
스캐너는 실패를 뜻하는 sentinel 값을 사용하지 않는데, 모든 sentinel은 동시에
정당한 입력이기도 하기 때문이다.

## 8. 스캐너 기본 API
```text
void                       proven_scan_skip_whitespace(proven_scan_t *scan);
proven_result_i64_t        proven_scan_i64(proven_scan_t *scan);
proven_result_u64_t        proven_scan_u64(proven_scan_t *scan);
proven_result_i64_t        proven_scan_i64_hex(proven_scan_t *scan);
proven_result_u64_t        proven_scan_u64_hex(proven_scan_t *scan);
proven_result_f64_t        proven_scan_f64(proven_scan_t *scan);
proven_result_u8str_view_t proven_scan_str(proven_scan_t *scan);
proven_err_t               proven_scan_skip_until(proven_scan_t *scan, proven_u8str_view_t target);
void                       proven_scan_skip_until_number(proven_scan_t *scan);
```

값을 반환하는 것들은 `[[nodiscard]]`다: 결과를 버리는 스캔은 애초에 할 필요가 없던 스캔이다.

### 공통 동작
- **선행 공백은 건너뛴다** — 모든 값 스캐너가 그렇게 한다. 먼저
  `proven_scan_skip_whitespace()`를 호출할 필요가 없다. 그 함수는 커서를 직접
  위치시키고 싶을 때를 위해 존재한다.
- **스캐닝은 값에 속할 수 없는 첫 바이트에서 멈춘다.** `"12abc"`는 `12`를 내고
  커서를 `a`에 남긴다. 그것은 오류가 아니다 - 스캐너는 당신이 물은 질문에 답했고
  나머지는 다음에 묻는 이를 위해 남겼다.
- **실패 시 커서는 복원된다.** 따라서 실패한 스캔은 비사건(non-event)이다: 돌아서서
  같은 위치를 다른 것으로 파싱할 수 있다. §12가 이렇게 한다.

### 정수 스캐너
| 입력 | `proven_scan_i64` | 이유 |
|---|---|---|
| `"42"`, `"+42"`, `"-42"` | `OK` - 42, 42, -42 | 부호는 숫자의 일부다 |
| `"9223372036854775808"` | `PROVEN_ERR_OVERFLOW` | `INT64_MAX`보다 하나 큼. **랩(wrap)하지 않는다** |
| `"abc"`, `""` | `PROVEN_ERR_INVALID_ARG` | 여기에 숫자가 없다 |
| `"0x10"` | `OK` - **0**, 커서는 1에 | **십진수만**: 0, 그 뒤에 텍스트 |

마지막 행이 사람들을 놀라게 하는 것이다. `proven_scan_i64`와 `proven_scan_u64`는
십진수를 읽는다: 8진수도, 기수 접두어도 없다. `0x10`은 정수 0이고, `x10`은 여전히
입력에 남아 있다.

16진수는 따로, 명시적으로 요청한다. `proven_scan_u64_hex`는 대소문자 16진 숫자를 읽으며, `0x`는 뒤에
숫자가 올 때만 받아들인다(`strtoul`과 같아서 `"0xg"`는 0 다음에 `"xg"`). `proven_scan_i64_hex`는 부호를
더한다. 포맷 문자열에서는 `{:x}`(또는 `{:X}`)가 어떤 정수 인자든 같은 방식으로 읽는다 - 16진 출력을 위한
포매터의 spec을 거꾸로 읽은 것이다. 오버플로, 커서 복원, 스트림 신호는 십진수와 같다.

```c
/* A UnicodeData-style range, "0041..005A", read as two hexadecimal numbers. */
proven_u32 first = 0, last = 0;
proven_err_t e = proven_scan_fmt(PROVEN_LIT("0041..005A"), "{:x}..{:x}", PROVEN_SCAN_ARG(&first), PROVEN_SCAN_ARG(&last));
/* e == PROVEN_OK, first == 0x41, last == 0x5A */

/* The primitive, for a hand-written loop: */
proven_scan_t s = proven_scan_init(PROVEN_LIT("0x1F rest"));
proven_result_u64_t h = proven_scan_u64_hex(&s);   /* h.val == 0x1F, cursor on " rest" */
proven_scan_t t = proven_scan_init(PROVEN_LIT("-7f"));
proven_result_i64_t g = proven_scan_i64_hex(&t);   /* g.val == -0x7F: the signed form takes a sign */
(void)e; (void)h; (void)g;
```

`proven_scan_u64`는 unsigned를 뜻한다: `"-1"`은 `18446744073709551615`로 랩하는 것이
아니라 `PROVEN_ERR_INVALID_ARG`다. 음수를 조용히 거대한 양수로 바꾸는 스캐너는
경계 검사가 무력화되는 방식이다.

### 부동소수점 스캐너
`proven_scan_f64`는 라이브러리의 나머지와 같은 정확히 반올림되는 십진 엔진을 거친다:
가장 가까운 값으로 반올림, 동점은 짝수로, 그 어디에도 `long double` 없음. `nan`과
`inf`를 받아들인다.

두 경계 동작은 **의도적으로 비대칭**이며, 그 비대칭이 요점이다.

- `"1e309"`는 `PROVEN_ERR_OVERFLOW`를 준다. 올바른 유한 답이 없으므로, 요청하지
  않은 무한대를 건네는 대신 거부한다.
- `"1e-400"`은 `PROVEN_OK`와 `0.0`을 주며, 부호는 보존된다. 0으로의 언더플로는
  정확히 반올림된 답 *그 자체*다. 그것을 오류로 보고하는 것은 올바른 산술을 실패로
  보고하는 것이 될 것이다.

### 낱말과 커서 이동
`proven_scan_str`은 다음 공백으로 구분된 구간을 입력 안을 가리키는 뷰로 반환한다.
공백 외에 아무것도 남지 않은 경우는 `PROVEN_ERR_INVALID_ARG`다.

**완전한 뷰**에서는 "입력이 떨어졌다"와 "입력이 틀렸다"가 같은 사실이다 - 더 이상
입력이 없으므로, 끝에서 잘린 숫자는 정말로 잘못된 형식이다. **스트림** 위에서는 이
둘이 반대되는 사실이며, 그 차이가 기다릴지 오류를 보고할지를 결정한다. 파싱이 가진
것의 끝을 넘어 달렸을 때 스캐너는 `proven_scan_t::needs_more`를 설정하며, 버퍼드
스캐너는 정확히 그것을 사용해 다시 채우고 재시도한다: `-`를 전달한 뒤 잠시 후 `12`를
전달하는 파이프는 `-12`로 스캔된다. 이전에는 잘못된 형식의 숫자였다. 실제로 *존재하는*
잘못된 바이트 - 숫자가 와야 할 자리의 글자 - 는 여전히 오류이며, 이후 어떤 입력도
그것을 바꾸지 못한다. 스캐너는 그것을 기다리지 않는다.

`proven_scan_skip_until(scan, target)`은 커서를 target을 **지나서**가 아니라
target으로 옮긴다 - 그것을 얼마나 소비할지는 당신이 결정한다. target이 거기 없으면
결과는 `PROVEN_ERR_NOT_FOUND`이고 **커서는 움직이지 않는다**: 스캐너는 탐색에 실패한
입력을 소비하지 않는다.

`proven_scan_skip_until_number`는 첫 숫자에서, 또는 바로 뒤에 숫자가 따라오는
부호에서 멈춘다. 숫자가 없으면 커서를 입력의 끝까지 몰아간다 - 따라서 읽을 것이
있다고 가정하기 전에 커서(cursor), 곧 스캐너가 지금까지 읽어 온 위치를 `scan.cursor < scan.view.size`로 검사하라.

## 9. 스캔 인자 모델
스캔 argument는 컴파일러가 선택하는 **당신의 목적지를 가리키는 타입 있는 포인터**다.

```text
PROVEN_SCAN_ARG(&x)     /* _Generic on the pointer type */
```

이것이 스캐너가 `scanf`와 가장 첨예하게 다른 지점이다. 잘못 쓸 포맷 글자가 없는데,
포맷 글자가 아예 없기 때문이다. `long`에 대한 `%d`나, 너무 작은 버퍼에 대한 `%s`는
여기서 가능한 실수가 아니다: 목적지의 타입 *자체*가 명세이며, 불일치는 손상된
스택이 아니라 컴파일 오류다.

지원되는 목적지: `short`, `unsigned short`, `int`, `unsigned int`, `long`,
`unsigned long`, `long long`, `unsigned long long`, `double`, 그리고
`proven_u8str_view_t`.

`PROVEN_SCAN_ARG_LONG(&x)`와 `PROVEN_SCAN_ARG_ULONG(&x)`는 호출 지점에서 명시적이길
원하는 호출자를 위해 존재한다. `PROVEN_SCAN_ARG`는 이미 `long*`와 `unsigned long*`를
처리한다.

**좁은 목적지는 범위 검사된다.** `"70000"`을 `short`로 스캔하는 것은 잘린 `4464`가
아니라 `PROVEN_ERR_OVERFLOW`다. 값은 64비트로 파싱되어, 무언가를 저장하기 전에
목적지의 범위와 대조 검사된다.

`proven_scan_arg_*` 생성자들은 argument 배열을 손으로 만들어야 할 때를 위해
공개되어 있지만, 호출자가 사용하는 것은 매크로다.

## 10. 구조적 스캔 문법
### 포맷 문자열로 파싱하는 것이 출력하는 것보다 위험한 이유

잘못된 포맷 문자열로 포매팅하면 잘못된 출력이 나온다. **그것으로 파싱하면 메모리가 망가진다.** 포맷이
여러분이 넘긴 포인터를 통해 무엇을 쓸지 결정하기 때문이다. `c`가 `char`인데 `sscanf("%d", &c)`를 하면
1바이트 객체에 4바이트를 쓰는데, 호출문 어디에도 그런 말이 없다.

이 비대칭이 이 섹션의 모양을 결정한다. 구조적 스캔은 포매터와 같은 `{}` 문법을 쓰지만, 목적지 타입은
`PROVEN_SCAN_ARG(&x)`에서 온다 — 같은 `_Generic` 디스패치이므로 기록되는 폭은 객체의 폭이고, 거기
담기에 너무 큰 값은 이웃한 세 바이트가 아니라 `PROVEN_ERR_OVERFLOW`가 된다.

쓰기 전에 반드시 체득해야 할 성질 하나. **구조적 스캔은 플레이스홀더 전체에 걸쳐 트랜잭션이 아니다.**
세 번째 `{}`가 실패하면 앞의 두 목적지는 이미 기록된 뒤다. 이는 의도한 절충이다 — 줄 전체가 파싱될
때까지 모든 목적지를 버퍼링하려면 할당이 필요한데, 이 스캐너는 아무것도 할당하지 않는다 — 그러나 그
결과로 실패한 `proven_scan_fmt`는 변수들을 일부만 갱신된 상태로 남긴다. 실패 시 그것들을 쓰레기로
취급하거나, 지역 변수에 스캔한 뒤 성공했을 때만 복사해 낼 것. §11.1이 두 패턴을 모두 보여준다.

패턴 속 리터럴은 문법의 나머지 절반이며 사람들이 잘 활용하지 않는 부분이다. 플레이스홀더가 아닌
모든 것은 입력과 정확히 일치해야 하므로, `"12-34"`에 대한 `"{}:{}"`는 한 필드를 조용히 돌려주는 대신
리터럴에서 실패한다.

스캔 포맷 문자열은 포매터의 것을 거꾸로 읽은 것이다.

- 플레이스홀더는 argument 하나를 순서대로 소비한다.
- 그 외의 모든 것은 **입력과 정확히 일치해야 하는 리터럴**이다.

스캐닝 측의 스펙은 두 종류다: `{:x}`(또는 `{:X}`)는 정수 인자를 16진수로 읽고(8절), scanf의 실수
글자 `{:f}`, `{:e}`, `{:E}`, `{:g}`, `{:G}`는 double을 `{}`처럼 읽는다 - 포매터가 쓰는 모든 표기를,
`inf`와 `nan`까지. 다른 종류의 인자에 붙으면 포매터와 마찬가지로 `PROVEN_ERR_INVALID_FORMAT`이다. Width, fill, alignment는 포매팅의
관심사이며, 스캐너는 거기 있는 것을 읽는다.

포맷 안의 공백은 특별하지 않다. 값 스캐너들이 스스로 선행 공백을 건너뛰므로, 두
플레이스홀더 사이에 공백이 있는 포맷과 없는 포맷은 `"7 8"`을 동일하게 파싱한다 -
포맷의 공백은 입력의 공백과 일치하고, 그것이 없었더라도 두 번째 스캐너가 어차피
건너뛰었을 것이다.

플레이스홀더의 수는 argument의 수와 같아야 한다. 입력의 값이 너무 적은 것은 오류다.
**너무 많은 것은 오류가 아니다**(§11.1).

## 11. 스캔 형식화 API
```text
proven_scan_fmt(view, fmt, ...)            /* scan a view from the beginning */
proven_scan_fmt_cursor(&scan, fmt, ...)    /* continue from an existing cursor */
proven_err_t proven_scan_fmt_internal(...) /* what the macros expand to */
```

자기완결적인 한 줄에는 `proven_scan_fmt`를 사용하라. 스캔이 같은 입력 위를 걷는 더
긴 여정의 한 단계일 때는 `proven_scan_fmt_cursor`를 사용하라: 이것은 당신이 소유한
커서를 진행시키므로, §8의 primitive들과 자유롭게 섞인다.

### 11.1. 스캔 에러 코드 안내와 복구
| 코드 | 실제로 일어난 일 | 할 일 |
|---|---|---|
| `PROVEN_OK` | 모든 플레이스홀더가 채워졌고 모든 리터럴이 일치했다. | 값들을 발행(publish)하라. |
| `PROVEN_ERR_INVALID_ARG` | 입력이 당신이 요청한 형태가 아니다 - 플레이스홀더가 읽을 값이 없었거나, 입력이 떨어졌다. | 그 줄은 일치하지 않는다. 보고하되, 같은 형태로 재시도하지 마라. |
| `PROVEN_ERR_NEED_MORE` | **버퍼드 스캐너 전용.** 토큰이 읽기 경계에서 반으로 잘렸다: 그 나머지가 아직 도착하지 않았다. 보통은 이것을 보지 않는다 - `proven_sysio_scanner_scan`이 당신을 위해 다시 채우고 재시도한다 - 이는 스캐너가 스스로에게 하는 말이다. | 아무것도. 이미 처리되었다. |
| `PROVEN_ERR_NOT_FOUND` | 포맷 안의 **리터럴**이 일치하지 않았다. | 그 줄은 예상과 다른 형태다. 저장된 커서에서 다른 포맷을 시도하라. |
| `PROVEN_ERR_OVERFLOW` | 숫자는 제대로 된 형식이었지만 목적지에 들어맞지 않는다. | 입력이 유효한데 목적지가 너무 좁은 것일 수도, 입력이 적대적인 것일 수도 있다. 그 둘은 매우 다른 상황이다 - 타입을 넓히기 전에 구별하라. |
| `PROVEN_ERR_INVALID_FORMAT` | 포맷 문자열 자체가 잘못된 형식이다. | 입력이 아니라 당신 코드의 버그다. |

**구조적 스캐너는 트랜잭션이 아니며, 이것이 물어뜯는 그 지점이다.**

리터럴이 일치에 실패했을 때, 불일치 *이전*의 플레이스홀더들은 이미 기록되어 있다.
호출은 `PROVEN_ERR_NOT_FOUND`를 반환하는데 당신의 목적지는 그래도 값을 담고 있다 -
아래의 `id`는 실패한 호출에서 온 7이다.

```text
int id = -1;
double ratio = -1.0;
proven_err_t err = proven_scan_fmt(line, "id={} XXX={}",
                                   PROVEN_SCAN_ARG(&id), PROVEN_SCAN_ARG(&ratio));
/* err == PROVEN_ERR_NOT_FOUND, and id == 7: it was written before the failure. */
```

그러므로: **실패 시 모든 목적지를 오염된(clobbered) 것으로 취급하라.** 전부 아니면
전무가 필요하면, 지역 변수로 스캔하고 호출이 성공한 뒤에만 발행하라 - §12의 예제가
그 형태를 보여준다. 대안으로, 호출 전에 `scan.cursor`를 저장하고 이후에 복원하라.
커서는 평범한 필드이며, 그것은 의도적이다.

**후행 입력은 오류가 아니다.** `"7 8"`에 대해 플레이스홀더 하나를 스캔하면 값 7로
성공하고 `8`은 소비되지 않은 채 남는다. 스캐너는 당신이 요청한 것을 일치시키고
멈췄다. 당신이 묻지 않은 것을 단속하지 않는다. 줄 전체가 소비되어야 한다면, 커서를
직접 검사하라.

```text
if (scan.cursor != scan.view.size) { /* there is unparsed input left */ }
```

## 12. 예제와 오용 사례
### 실전 예제: 한 줄을 형식화하고 다시 읽어 들이기
테스트 스위트가 컴파일하고 실행함. 스택에서 빌린 문자열(오버플로 시 atomic)과
할당자 기반 문자열(성장함)로 포매팅하고, 신뢰할 수 없는 바이트에 경계 argument를
사용한 뒤, 그 줄을 다시 파싱한다 - float은 정확히 라운드트립된다.

<!-- example: manual/examples/ko/ex_08_fmt_scan.c -->
```c
/*
 * 형식화와 파싱은 같은 생각의 두 반쪽이다. `{}` 는 타입 있는 값을 글로 그려 내고,
 * 스캐너는 글을 타입 있는 목적지로 되읽는다. 둘 다 호출 자리에서 타입이 검사되므로
 * (_Generic 이 생성자를 고른다), 실행 중에 어긋날 서식 문자열/인자 짝이 없다.
 *
 * 중요한 선택은 *바이트가 어디로 가는가* 다.
 *
 *   append_fmt       - 용량 고정, 원자적. 너무 길면? 아무것도 쓰이지 않고
 *                      PROVEN_ERR_OUT_OF_BOUNDS 를 받는다. 할당자가 끼지 않으므로
 *                      스택 버퍼에서도 돈다.
 *   append_fmt_grow  - 할당자를 등에 업는다. 들어가도록 늘리고, 할당이 실패하면
 *                      문자열은 있던 그대로 남는다.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* --- 용량 고정: 할당자도, 할당도 없다 ---------------------------------- */
    /* borrow 는 부르는 쪽의 기억을 감싼다. 그래서 이 문자열은 통째로 스택에 산다. `cap`
     * 은 NUL 을 포함하므로 32 바이트는 내용 31 바이트를 담는다. 지울 것도 없다. */
    proven_byte_t stack_buf[32];
    proven_u8str_t fixed = proven_u8str_borrow(stack_buf, sizeof stack_buf);

    proven_fmt_result_t r = proven_u8str_append_fmt(&fixed, "port={}", PROVEN_ARG(8080));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "a short line should fit in 32 bytes");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&fixed), PROVEN_LIT("port=8080")),
                    "the fixed-capacity append should have rendered the port");

    /* 원자적이라는 말은 원자적이라는 뜻이다. 들어가지 않는 append 는 아무것도 바꾸지
     * 않는다. 문자열은 여전히 온전하고 전에 담고 있던 것을 그대로 담고 있다 - 치울 잘린
     * 꼬리가 없다. (잘린 꼬리가 원하는 것이라면 append_fmt_trunc 를 쓸 것.) */
    proven_fmt_result_t too_long = proven_u8str_append_fmt(
        &fixed, " and a great deal more text than will ever fit here {}", PROVEN_ARG(1));
    EXAMPLE_REQUIRE(too_long.err == PROVEN_ERR_OUT_OF_BOUNDS, "the overlong append must fail");
    EXAMPLE_REQUIRE(too_long.required > too_long.written, "it reports what it would have needed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&fixed), PROVEN_LIT("port=8080")),
                    "a failed atomic append must leave the string untouched");

    /* --- 지정자: 채움, 정렬, 폭, 16진 ------------------------------------- */
    proven_result_u8str_t created = proven_u8str_create(alloc, 8);   /* 일부러 작게 */
    EXAMPLE_REQUIRE(proven_is_ok(created.err), "creating the output string should succeed");
    if (!proven_is_ok(created.err)) return 1;
    proven_u8str_t out = created.value;

    /* grow 는 필요한 만큼 재할당하므로, 처음 용량은 한계가 아니라 힌트다.
     * `{:0>4}` = 채움 '0', 오른쪽 정렬, 폭 4. `{:x}` = 소문자 16진, 0x 없음. */
    r = proven_u8str_append_fmt_grow(alloc, &out, "id={:0>4} tag={:*^9} addr=0x{:x}",
                                     PROVEN_ARG(7),
                                     PROVEN_ARG(PROVEN_LIT("ok")),
                                     PROVEN_ARG(48879));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "the growing append should succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out),
                                         PROVEN_LIT("id=0007 tag=***ok**** addr=0xbeef")),
                    "fill/align/width/hex should render exactly this");
    printf("%s\n", proven_u8str_as_cstr(&out));

    /* --- 믿을 수 없는 글은 경계가 있고, NUL 로 끝난다고 믿지 않는다 -------- */
    /* char* 에 PROVEN_ARG 를 쓰면 "NUL 이 나올 때까지 걸어라" 는 뜻이다 - 리터럴에는
     * 괜찮지만 소켓에서 온 것에는 버퍼 넘어 읽기다. 이 버퍼에는 NUL 이 아예 없다.
     * PROVEN_ARG_CSTR_N 은 대신 길이에서 멈추므로 실제로 있는 것만 읽는다. 여러분이 직접
     * 만들지 않은 것에는 이것을 쓸 것. */
    const char untrusted[4] = {'a', 'b', 'c', 'd'};   /* 일부러 종결자를 두지 않았다 */
    EXAMPLE_REQUIRE(proven_is_ok(proven_u8str_reset(&out)), "reset should keep the buffer");
    r = proven_u8str_append_fmt_grow(alloc, &out, "payload={}",
                                     PROVEN_ARG_CSTR_N(untrusted, sizeof untrusted));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "the bounded append should succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out), PROVEN_LIT("payload=abcd")),
                    "the bounded argument should render its whole 4 bytes and stop");

    /* --- 레코드를 형식화하고, 도로 파싱하기 -------------------------------- */
    proven_i64 sensor_id = 42;
    double reading = 3.14159;

    EXAMPLE_REQUIRE(proven_is_ok(proven_u8str_reset(&out)), "reset should keep the buffer");
    r = proven_u8str_append_fmt_grow(alloc, &out, "{} {} {}",
                                     PROVEN_ARG(sensor_id),
                                     PROVEN_ARG(PROVEN_LIT("boiler")),
                                     PROVEN_ARG(reading));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "formatting the record should succeed");
    printf("record: %s\n", proven_u8str_as_cstr(&out));

    /* 뷰 하나 위의 스캐너 하나. 호출마다 커서를 자기가 삼킨 만큼 앞으로 옮기므로 호출이
     * 왼쪽에서 오른쪽으로 이어진다 - 그리고 하나하나가 따로 실패할 수 있는데, 그것이
     * 파서와 짐작을 가르는 차이다. */
    proven_scan_t sc = proven_scan_init(proven_u8str_as_view(&out));

    proven_result_i64_t id = proven_scan_i64(&sc);
    EXAMPLE_REQUIRE(proven_is_ok(id.err), "the first field should parse as an integer");
    EXAMPLE_REQUIRE(id.val == sensor_id, "the integer should round-trip");

    /* scan_str 은 *파싱 중인 문자열 안*을 가리키는 뷰를 돌려준다 - 복사도 소유도 하지
     * 않으므로 `out` 이 살아 있는 동안에만 쓸 수 있다. */
    proven_result_u8str_view_t name = proven_scan_str(&sc);
    EXAMPLE_REQUIRE(proven_is_ok(name.err), "the second field should parse as a word");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(name.val, PROVEN_LIT("boiler")), "the name should round-trip");

    proven_result_f64_t temp = proven_scan_f64(&sc);
    EXAMPLE_REQUIRE(proven_is_ok(temp.err), "the third field should parse as a float");

    /* 근사하게가 아니라 정확히 같다. 스캐너는 올바르게 반올림하므로 글자에 가장 가까운
     * double 을 돌려주고 - 형식화기가 내놓은 글자(소수 여섯 자리)는 이 값을 모호함 없이
     * 지목한다. 비트 하나까지 우리가 시작한 그 double 이다. 소수 여섯 자리보다 더 필요한
     * 값이라면 가장 짧은 정책(proven_float_format_options_shortest)으로 형식화하면 같은
     * 왕복이 성립한다. */
    EXAMPLE_REQUIRE(temp.val == reading, "the float must round-trip exactly, not approximately");

    /* 입력을 남김없이 삼켰다. 조용히 남겨 둔 것이 없다. */
    proven_result_i64_t extra = proven_scan_i64(&sc);
    EXAMPLE_REQUIRE(!proven_is_ok(extra.err), "there should be nothing left to scan");

    proven_u8str_destroy(alloc, &out);
    return EXAMPLE_OK();
}
```

### 실전 예제: 스캐너의 에러 코드와 그로부터의 복구
테스트 스위트가 컴파일하고 실행함. 위 표의 모든 코드를 여기서 일부러 유발한다.
비-트랜잭션 실패까지 포함하는데 - 읽기만 한 계약은 배우지 못한 계약이기 때문이다.

<!-- example: manual/examples/ko/ex_08_scan_recovery.c -->
```c
/*
 * 스캐너의 오류 코드들, 그리고 거기서 되살아나는 법.
 *
 * 이 스캐너는 scanf 가 아니다. 받지 않은 포인터를 통해 쓰는 일이 없고, 폭을 짐작하지
 * 않으며, 여러 가지 중 무엇이 잘못됐는지를 말해 준다. 마지막 것은 그 코드들이 무슨
 * 뜻인지 알아야 도움이 되므로, 이 프로그램은 하나하나를 일부러 일으켜 본다.
 */

static proven_u8str_view_t v(const char *s) {
    return proven_u8str_view_from_cstr(s);
}

int main(void) {
    /* --- 기본 호출들은 실패하면 커서를 되돌린다 ---------------------------- */
    /* 실패한 파싱은 없던 일이다. 커서는 있던 자리에 있으므로, 같은 자리를 다른 것으로
     * 읽어 볼 수 있다. */
    {
        proven_scan_t sc = proven_scan_init(v("abc"));
        proven_result_i64_t n = proven_scan_i64(&sc);
        EXAMPLE_REQUIRE(n.err == PROVEN_ERR_INVALID_ARG, "'abc' is not an integer");
        EXAMPLE_REQUIRE(sc.cursor == 0, "a failed integer scan leaves the cursor alone");

        /* 그래서 같은 자리를 낱말로 읽을 수 있다. */
        proven_result_u8str_view_t w = proven_scan_str(&sc);
        EXAMPLE_REQUIRE(proven_is_ok(w.err) && proven_u8str_view_eq(w.val, PROVEN_LIT("abc")),
                        "the same bytes parse fine as a word");
    }

    /* --- 들어가지 않는 수는 감긴 값이 아니라 OVERFLOW 다 ------------------ */
    {
        proven_scan_t sc = proven_scan_init(v("9223372036854775808"));   /* INT64_MAX + 1 */
        proven_result_i64_t n = proven_scan_i64(&sc);
        EXAMPLE_REQUIRE(n.err == PROVEN_ERR_OVERFLOW, "one past INT64_MAX must not wrap");
        EXAMPLE_REQUIRE(sc.cursor == 0, "the cursor is restored on overflow too");
    }

    /* --- 그러나 아래로 넘치는 실수는 오류가 *아니다* ---------------------- */
    /* 너무 크면 OVERFLOW 이고, 너무 작으면 부호를 지킨 0 이다. 그 비대칭은 일부러다.
     * 0 으로 내려앉는 것은 올바르게 반올림한 답이지만, 위로 넘치는 데는 올바른 유한한
     * 답이 아예 없다. */
    {
        proven_scan_t big = proven_scan_init(v("1e309"));
        proven_result_f64_t b = proven_scan_f64(&big);
        EXAMPLE_REQUIRE(b.err == PROVEN_ERR_OVERFLOW, "1e309 does not fit a double");

        proven_scan_t tiny = proven_scan_init(v("-1e-400"));
        proven_result_f64_t t = proven_scan_f64(&tiny);
        EXAMPLE_REQUIRE(proven_is_ok(t.err), "1e-400 underflows, which is not an error");
        EXAMPLE_REQUIRE(t.val == 0.0, "it rounds to zero");
    }

    /* --- 정수 스캐너는 십진만 읽는다 -------------------------------------- */
    /* "0x10" 은 열여섯이 아니다. 0 하나이고, 그 뒤는 스캐너가 보라고 하지 않은 글이다.
     * 사람들이 놀라는 자리라 알아 둘 값어치가 있다. */
    {
        proven_scan_t sc = proven_scan_init(v("0x10"));
        proven_result_i64_t n = proven_scan_i64(&sc);
        EXAMPLE_REQUIRE(proven_is_ok(n.err) && n.val == 0, "0x10 scans as the integer 0");
        EXAMPLE_REQUIRE(sc.cursor == 1, "and the cursor stops before the 'x'");
    }

    /* --- 파싱은 그 값에 속할 수 없는 첫 바이트에서 멈춘다 ----------------- */
    {
        proven_scan_t sc = proven_scan_init(v("12abc"));
        proven_result_i64_t n = proven_scan_i64(&sc);
        EXAMPLE_REQUIRE(proven_is_ok(n.err) && n.val == 12, "12abc yields 12");
        EXAMPLE_REQUIRE(sc.cursor == 2, "and leaves 'abc' for whoever asks next");
    }

    /* --- 부호 없음은 부호 없음이라는 뜻이다 ------------------------------- */
    {
        proven_scan_t sc = proven_scan_init(v("-1"));
        proven_result_u64_t n = proven_scan_u64(&sc);
        EXAMPLE_REQUIRE(n.err == PROVEN_ERR_INVALID_ARG,
                        "-1 is rejected rather than wrapping to a huge unsigned value");
    }

    /* --- 값까지 찾아가기: skip_until -------------------------------------- */
    /* skip_until 은 커서를 목표 *위*에 두지, 지나쳐 두지 않는다. 그것을 얼마나 삼킬지는
     * 여러분이 정한다. */
    {
        proven_scan_t sc = proven_scan_init(v("port=8080"));
        proven_err_t err = proven_scan_skip_until(&sc, PROVEN_LIT("="));
        EXAMPLE_REQUIRE(proven_is_ok(err), "the '=' is there");
        EXAMPLE_REQUIRE(sc.cursor == 4, "the cursor sits on the '=' itself");

        ++sc.cursor;                                  /* 그것을 넘어선다 */
        proven_result_i64_t port = proven_scan_i64(&sc);
        EXAMPLE_REQUIRE(proven_is_ok(port.err) && port.val == 8080, "the port parses");

        /* 못 찾으면 NOT_FOUND 이고 커서는 움직이지 않는다 - 스캐너는 찾아가지 못한
         * 입력을 삼키지 않는다. */
        proven_scan_t sc2 = proven_scan_init(v("port=8080"));
        proven_err_t missing = proven_scan_skip_until(&sc2, PROVEN_LIT("#"));
        EXAMPLE_REQUIRE(missing == PROVEN_ERR_NOT_FOUND, "there is no '#'");
        EXAMPLE_REQUIRE(sc2.cursor == 0, "and the cursor stayed put");
    }

    /* --- 구조를 읽는 스캐너 ------------------------------------------------ */
    {
        int id = 0;
        double ratio = 0.0;
        proven_u8str_view_t name = {0};

        proven_err_t err = proven_scan_fmt(v("id=7 ratio=0.5 name=ada"),
                                           "id={} ratio={} name={}",
                                           PROVEN_SCAN_ARG(&id),
                                           PROVEN_SCAN_ARG(&ratio),
                                           PROVEN_SCAN_ARG(&name));
        EXAMPLE_REQUIRE(proven_is_ok(err), "the line matches the shape");
        EXAMPLE_REQUIRE(id == 7 && ratio == 0.5, "the values land in the right places");
        EXAMPLE_REQUIRE(proven_u8str_view_eq(name, PROVEN_LIT("ada")), "including the word");
    }

    /* --- 구조를 읽는 스캐너는 트랜잭션이 *아니다* ------------------------- */
    /*
     * 이것이 사람을 무는 자리다. 리터럴이 맞지 않으면 파싱은 오류를 돌려주는데 - 그
     * 어긋남 *앞*의 자리표들은 이미 목적지에 쓰여 버렸다. 호출이 실패했는데도 `id` 는
     * 7 이다.
     *
     * 그러니 실패했을 때는 모든 목적지가 더럽혀졌다고 여길 것. 전부 아니면 전무가
     * 필요하면 지역 변수로 파싱하고 호출이 성공한 뒤에만 공표할 것. 아래 코드가 하는
     * 일이 그것이다.
     */
    {
        int id = -1;
        double ratio = -1.0;
        proven_err_t err = proven_scan_fmt(v("id=7 ratio=0.5"),
                                           "id={} XXX={}",       /* 리터럴이 틀렸다 */
                                           PROVEN_SCAN_ARG(&id),
                                           PROVEN_SCAN_ARG(&ratio));
        EXAMPLE_REQUIRE(err == PROVEN_ERR_NOT_FOUND, "the literal 'XXX=' is not in the input");
        EXAMPLE_REQUIRE(id == 7, "and yet id was already written: the scan is not atomic");

        /* 안전한 모양: 지역 변수로 파싱하고 성공했을 때 공표한다. */
        int good_id = 0;
        double good_ratio = 0.0;
        int published_id = -1;
        proven_err_t ok = proven_scan_fmt(v("id=7 ratio=0.5"), "id={} ratio={}",
                                          PROVEN_SCAN_ARG(&good_id), PROVEN_SCAN_ARG(&good_ratio));
        if (proven_is_ok(ok)) published_id = good_id;
        EXAMPLE_REQUIRE(published_id == 7, "publish only what a successful scan produced");
    }

    /* --- 입력이 모자랄 때, 그리고 남을 때 ---------------------------------- */
    {
        int a = 0, b = 0;
        proven_err_t short_input = proven_scan_fmt(v("5"), "{} {}",
                                                   PROVEN_SCAN_ARG(&a), PROVEN_SCAN_ARG(&b));
        EXAMPLE_REQUIRE(!proven_is_ok(short_input), "two placeholders, one value: that fails");

        /* 뒤에 남은 입력은 오류가 *아니다*. 스캐너는 청한 것을 맞추고 멈췄다. 청하지
         * 않은 것까지 단속하지는 않는다. 줄 전체를 삼켜야 한다면 그것은 여러분이
         * 확인할 일이다. */
        int only = 0;
        proven_scan_t sc = proven_scan_init(v("7 8"));
        proven_err_t err = proven_scan_fmt_cursor(&sc, "{}", PROVEN_SCAN_ARG(&only));
        EXAMPLE_REQUIRE(proven_is_ok(err) && only == 7, "the first value scans");
        EXAMPLE_REQUIRE(sc.cursor < sc.view.size, "and '8' is still sitting there, unconsumed");
    }

    /* --- 좁은 목적지는 범위가 검사된다 ------------------------------------ */
    {
        short small = 0;
        proven_err_t err = proven_scan_fmt(v("70000"), "{}", PROVEN_SCAN_ARG(&small));
        EXAMPLE_REQUIRE(err == PROVEN_ERR_OVERFLOW,
                        "70000 does not fit a short, and the scanner says so rather than truncating");
    }

    return EXAMPLE_OK();
}
```

### 오용: `0x10`이 16이라고 가정하기
그것은 0이다. 십진 스캐너들은 십진수 전용이며, `x10`은 여전히 입력에 남아 있다.
입력이 16진이면 그렇다고 말하라: `proven_scan_u64_hex`, 또는 포맷의 `{:x}`.

### 오용: 남은 입력을 에러로 다루기
그것은 오류가 아니다. `"7 8"`에 대한 플레이스홀더 하나는 성공한다. 신경 쓰인다면
커서를 검사하라.

### 오용: 실패한 스캔 뒤의 목적지를 믿기
그것들은 오염되었다. §11.1을 참조하라.

### 오용: 입력이 사라진 뒤에도 스캔한 낱말을 들고 있기
`proven_scan_str`은 복사본이 아니라 **입력 안을 가리키는 뷰**를 반환한다. 버퍼가
사라지면, 그 단어도 사라진다. 그것이 온 바이트보다 오래 살아야 한다면
`proven_u8str_create_from_view()`로 복사하라.

## 13. 프리스탠딩과 빌드 모드 참고
### float만 컴파일에서 빠지는 이유

이 장의 모든 것은 이식 가능한 계산이지만 한 부분만 예외이고, 그 부분은 유난히 비싸다.

`double`을 올바르게 포매팅하는 것 — 왕복(round-trip)하는 가장 짧은 십진 표현을, subnormal을 포함한
모든 입력에 대해 얻는 것 — 에는 큰 정수 연산과 조회 테이블이 필요하다. 포매터에서 단일 코드 조각으로는
가장 크며, 대부분의 펌웨어는 `double`을 아예 출력하지 않는다. 그래서 freestanding 프로파일은
`PROVEN_FMT_NO_FLOAT`를 설정해 그것을 덜어내고, 마이크로컨트롤러용 빌드는 결코 호출하지 않을 수
킬로바이트의 십진 변환 테이블을 지고 다니지 않는다.

이것이 런타임 결정이 아니라 빌드 타임 결정인 것은 의도적이다. 코드가 단지 도달 불가능한 것이 아니라
*부재*하므로, 링커를 설득해 남겨둘 수 없다. 작은 타깃에서도 float를 원하는 빌드를 위한 관련 손잡이 —
큰 정수 용량 — 는 [freestanding 가이드](manual-freestanding-ko.md) §8a가 다룬다.

스캐너는 코어다: I/O를 하지 않고, 아무것도 할당하지 않으며, 어떤 플랫폼 레이어도
건드리지 않는다. 따라서 freestanding 빌드에서도 호스티드(hosted) 빌드에서와 정확히 똑같이
사용할 수 있다.

유일한 빌드 모드 의존성은 float다. Freestanding 빌드는 `PROVEN_FMT_NO_FLOAT`(float
*포매터*를 컴파일에서 제외)와 `PROVEN_NO_U16STR`를 설정한다. `proven_scan_f64`는
십진 파싱 엔진(`float_parse.c`와 `float_decimal.c`)을 끌어오는데, 이는 정수 전용이며
- `long double` 없음, libm 없음, 소프트 float 헬퍼 호출 없음 - 코드 크기 면에서
공짜는 아니다. 그것이 중요한 타겟이면서 float을 읽을 필요가 없다면, 그저 호출하지
마라: 스캐너의 다른 어떤 것도 float 경로를 참조하지 않는다.

`proven_sysio_scanner_*`(Chapter 5)는 **다른** 것이다: 파일 위의 버퍼드 스캐너로,
I/O를 하기 때문에 hosted 전용이다. 이 장에서 설명한 스캐너는 당신이 이미 가지고
있는 바이트를 읽는다.

### 실전 예제: 더 넓은 수, 자유로운 텍스트, 부동소수점

앞의 예제들은 정해진 서식을 `proven_i32`로 읽어 들인다. 입력이 실제 데이터가 되는 순간 세 가지가
따라오며, 이 예제는 그것들을 한꺼번에 다룬다.

**목적지 타입이 곧 계약이다.** `proven_scan_arg_i64()`, `proven_scan_arg_u32()`,
`proven_scan_arg_u64()`는 값이 들어갈 타입을 이름으로 말하고, 스캐너는 감기는 대신 넘침을 보고한다.
32비트로는 모자란 바이트 수와, 결코 음수일 수 없는 값 — 이 둘이 목적지 타입을 잘못 고른 것이 숫자가
커지기 전까지 아무도 모르는 버그가 되는 경우다. 일반 매크로 `PROVEN_SCAN_ARG()`는 넘겨받은 포인터로
이들 중 하나를 골라 주며, 이름 있는 형태는 그 매크로가 고르는 것을 손으로 적은 것이다.

**모든 입력이 정해진 서식인 것은 아니다.** `proven_scan_skip_whitespace()`는 공백·탭·줄바꿈을
지나가고, `proven_scan_skip_until_number()`는 다음 숫자 자리까지, 또는 바로 뒤에 숫자가 붙은 부호
자리까지 커서를 옮긴다. 음수가 부호를 잃지 않는 이유다. 둘 다 실패할 수 없다. "건너뛸 것이 없었다"는
에러가 아니며, 입력의 끝에서 커서는 넘어가지 않고 멈춘다.

**부동소수점에는 로케일(locale) 문제가 있고, 이 라이브러리에는 없다.** `strtod()`는 `"3,5"`를 어떤
로케일에서는 `3.5`로, 다른 로케일에서는 `3`으로 읽으므로 같은 프로그램이 기계마다 다른 말을 한다.
`proven_parse_double_ascii()`는 구조적으로 로케일에서 자유롭다. 쉼표는 결코 소수점이 아니다. 이
함수는 숫자가 쓴 바이트 수를 알려 주어 호출자가 그 지점부터 이어 갈 수 있게 하고, 해석할 수 없는
텍스트를 진짜 `0`과 구분되지 않는 `0`이 아니라 에러로 보고한다. `proven_parse_f64_ascii()`는 같은
함수의 예전 이름이며, 기존 호출 자리가 그대로 읽히도록 남아 있다.

내보내는 쪽에서는 `proven_arg_f64()`가 부동소수점 값이 형식화기로 들어가는 통로다. `float`도
`double`도 이것을 지나므로, 출력이 그 값을 담아 둔 변수의 폭에 좌우되지 않는다. 정확한 표기가
중요할 때는 `proven_float_format_f32_policy()`와 그 `f64` 짝이 정책과 옵션을 명시적으로 받는다.
최단(shortest) 모드는 다시 읽었을 때 정확히 같은 값이 되는 가장 짧은 자릿수를 요구한다. 직렬화기가
원하는 성질이 이것이다. 필요 없는 수에까지 열일곱 자리를 찍지 않으면서 왕복을 정확하게 만든다.

<!-- example: manual/examples/ko/ex_08_numbers.c -->
```c
#include <string.h>

/*
 * 글에서 수를 읽어 내고, 다시 써 넣기.
 *
 * 여기 쓰인 글은 프로그램이 실제로 만나는 종류다. 폭과 부호가 뒤섞인 로그 줄, 그리고
 * 관심 있는 수가 산문 속에 묻혀 있는 측정값 파일. 그래서 앞의 8장 예제들이 다루지 않는
 * 세 가지 일이 나온다.
 *
 *   - int 보다 *넓은* 타입, 그리고 부호 없는 타입으로 파싱하기. 여기서는 목적지 타입이
 *     물음의 전부다 - 32비트에 들어가지 않는 바이트 수야말로 파일이 5 GB 가 될 때까지
 *     아무도 알아채지 못하는 고전적인 넘침이다.
 *   - 입력이 빡빡한 형식이 아닐 때 커서를 손으로 옮기기 - 공백을 건너뛰거나, 다음 수가
 *     시작하는 자리까지 건너뛰기.
 *   - 십진 문자열을 double 로, 그리고 다시 글로, C 라이브러리의 로케일에 매인 변환을
 *     거치지 않고 정확하게 옮기기.
 *
 * 부동소수점 쪽은 들리는 것보다 중요하다. strtod 는 어느 로케일에서는 "3,5" 를 3.5 로,
 * 다른 로케일에서는 3 으로 읽고, 그러면 같은 프로그램이 기계마다 서로 다른 소리를 한다.
 * 여기 쓰인 파서는 만들어질 때부터 로케일이 없다. 환경이 무어라 하든 쉼표가 소수점이
 * 되는 일은 없다.
 */

int main(void) {
    /* --- 1. 값이 필요로 하는 타입으로 파싱하기 ---------------------------- */

    /* 로그 줄 하나: 64비트가 필요한 요청 번호, 결코 음수가 아니고 4 GB 를 넘을 수 있는
     * 바이트 수, 작은 상태 코드, 그리고 음수 오프셋. */
    proven_scan_t scan = proven_scan_init(
        PROVEN_LIT("id=9007199254740993 bytes=5368709120 status=404 delta=-17"));

    proven_i64 id = 0;
    proven_u64 bytes = 0;
    proven_u32 status = 0;
    proven_i32 delta = 0;

    /* 인자 생성자마다 목적지 타입을 이름으로 밝히므로, 스캐너는 옳은 폭으로 쓰고 감기는
     * 대신 넘침을 알린다. 일반 매크로 PROVEN_SCAN_ARG() 는 포인터의 타입에서 이것들을
     * 대신 골라 준다. 이름 붙은 꼴은 그것이 고르는 것 자체이고, 그 선택을 눈에 보이게
     * 하고 싶을 때 여러분이 적는 것이다. */
    proven_err_t err = proven_scan_fmt_cursor(&scan, "id={} bytes={} status={} delta={}",
                                       proven_scan_arg_i64(&id),
                                       proven_scan_arg_u64(&bytes),
                                       proven_scan_arg_u32(&status),
                                       proven_scan_arg_i32(&delta));
    EXAMPLE_REQUIRE(proven_is_ok(err), "scanning the log line must succeed");
    EXAMPLE_REQUIRE(id == 9007199254740993LL, "a 64-bit id survives, which a 32-bit destination could not");
    EXAMPLE_REQUIRE(bytes == 5368709120ULL, "and so does a byte count larger than 4 GiB");
    EXAMPLE_REQUIRE(status == 404u, "the small unsigned value reads normally");
    EXAMPLE_REQUIRE(delta == -17, "and a signed destination accepts the minus sign");

    /* 목적지 타입은 힌트가 아니라 계약이다. 음수에는 부호 없는 표현이 없고, 스캐너는
     * 그것을 어마어마한 값으로 감아 버리는 대신 거부한다. */
    proven_scan_t neg = proven_scan_init(PROVEN_LIT("-17"));
    proven_u32 nowhere = 12345;
    err = proven_scan_fmt_cursor(&neg, "{}", proven_scan_arg_u32(&nowhere));
    EXAMPLE_REQUIRE(err != PROVEN_OK, "a negative value cannot be scanned into an unsigned destination");
    EXAMPLE_REQUIRE(nowhere == 12345, "and the destination is left as it was");

    /* --- 2. 입력이 빡빡하지 않을 때 커서 옮기기 --------------------------- */

    /* 자유로운 글: 수가 중요하고 그 사이의 낱말은 아니다. */
    proven_scan_t notes = proven_scan_init(
        PROVEN_LIT("   sample A measured 42 units; sample B measured -8 units"));

    /* skip_whitespace 는 공백과 탭과 줄바꿈을 지나 나아간다. 손으로 몰고 가는 형식의 필드
     * 사이에서 부르는 것이고, 실패하는 일이 없다. "공백이 없었다" 는 오류가 아니기
     * 때문이다. */
    proven_scan_skip_whitespace(&notes);
    EXAMPLE_REQUIRE(notes.cursor == 3, "the three leading spaces are consumed");

    /* skip_until_number 는 커서를 첫 숫자, 또는 곧바로 숫자가 따라오는 부호까지 몰고
     * 간다. "이 줄에서 수를 찾아라" 를 손으로 쓴 반복문에서 한 문장으로 바꿔 주는
     * 호출이다. */
    proven_scan_skip_until_number(&notes);
    proven_i32 first = 0;
    err = proven_scan_fmt_cursor(&notes, "{}", proven_scan_arg_i32(&first));
    EXAMPLE_REQUIRE(proven_is_ok(err) && first == 42, "the first number in the line is 42");

    proven_scan_skip_until_number(&notes);
    proven_i32 second = 0;
    err = proven_scan_fmt_cursor(&notes, "{}", proven_scan_arg_i32(&second));
    EXAMPLE_REQUIRE(proven_is_ok(err) && second == -8,
                    "and the next one keeps its sign, because the sign is part of the number");

    /* 끝에 이르면 더 찾을 것이 없고, 커서는 달려 나가는 대신 멈춘다. 파싱이 망가진 것이
     * 아니라 끝난 것이다. */
    proven_scan_skip_until_number(&notes);
    EXAMPLE_REQUIRE(notes.cursor == notes.view.size, "with no number left, the cursor lands at the end");

    /* --- 3. 십진 글을 double 로, 로케일 없이 ----------------------------- */

    proven_parse_double_result_t d = proven_parse_double_ascii(PROVEN_LIT("3.14159 rest"));
    EXAMPLE_REQUIRE(proven_is_ok(d.err), "parsing a decimal number must succeed");
    EXAMPLE_REQUIRE(d.val > 3.14158 && d.val < 3.14160, "and produce the value the digits spell");

    /* consumed 는 수가 어디서 끝났는지 알려 주므로 부르는 쪽이 거기서 이어 갈 수 있다 -
     * 목록을 토막으로 복사하지 않고 파싱하는 방법이 그것이다. */
    EXAMPLE_REQUIRE(d.consumed == 7, "consumed reports exactly the bytes the number used");

    /* 여기서 쉼표는 소수점이 아니고 앞으로도 아니다. 프로그램이 어느 로케일에서 돌든
     * 마찬가지다. 수는 쉼표에서 끝난다. */
    proven_parse_double_result_t comma = proven_parse_double_ascii(PROVEN_LIT("3,5"));
    EXAMPLE_REQUIRE(proven_is_ok(comma.err) && comma.consumed == 1 && comma.val == 3.0,
                    "a comma ends the number: the parser is locale-free by construction");

    /* proven_parse_f64_ascii 는 예전 이름을 단 같은 함수다. 지금 이름이 생기기 전에 쓰인
     * 코드를 위해 남겨 두었다. 새 코드는 proven_parse_double_ascii 를 쓸 것. 옛 호출
     * 자리도 그대로 읽히도록 둘 다 여기 있다. */
    proven_parse_f64_result_t same = proven_parse_f64_ascii(PROVEN_LIT("3.14159 rest"));
    EXAMPLE_REQUIRE(same.val == d.val && same.consumed == d.consumed,
                    "the compatibility name is the same parser");

    /* 아예 수가 아닌 글은 조용한 0 이 아니라 오류다 - atof() 였다면 진짜 "0" 과 구별할
     * 방법 없이 그것을 돌려주었을 것이다. */
    proven_parse_double_result_t junk = proven_parse_double_ascii(PROVEN_LIT("not a number"));
    EXAMPLE_REQUIRE(!proven_is_ok(junk.err), "unparsable text is reported, not turned into 0");
    EXAMPLE_REQUIRE(junk.consumed == 0, "and nothing was consumed");

    /* --- 4. float 를 다시 글로 ------------------------------------------- */

    /* proven_arg_f64 가 부동소수점 값이 형식화기로 들어가는 길이다. float 도 double 도
     * 그것을 지나므로, 프로그램이 찍는 자릿수가 그 값이 어쩌다 담겨 있던 변수의 폭에
     * 좌우되지 않는다. */
    proven_allocator_t alloc = proven_heap_allocator();
    proven_result_u8str_t line = proven_u8str_create(alloc, 64);
    EXAMPLE_REQUIRE(proven_is_ok(line.err), "creating the output string must succeed");

    proven_fmt_result_t out = proven_u8str_append_fmt(&line.value, "measured {} units",
                                                      proven_arg_f64(d.val));
    EXAMPLE_REQUIRE(proven_is_ok(out.err), "formatting the parsed value must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_starts_with(proven_u8str_as_view(&line.value),
                                                  PROVEN_LIT("measured 3.14159")),
                    "and spell the number it was given");

    /* 정책을 주는 꼴이 명시적인 쪽이다. 기본값이 아니라 특정한 표기가 필요할 때 쓴다.
     * SHORTEST 는 다시 읽었을 때 정확히 이 값이 되는 가장 적은 자릿수를 청한다 -
     * 직렬화기가 원하는 성질이 그것이다. 필요 없는 수까지 열일곱 자리로 찍지 않고도
     * 왕복을 정확하게 만들어 주기 때문이다. */
    char shortest[64];
    proven_size_t wrote = 0;
    float measured = 0.1f;
    proven_err_t ferr = proven_float_format_f32_policy(shortest, sizeof shortest, measured,
                                                       PROVEN_FLOAT_FORMAT_POLICY_RYU,
                                                       proven_float_format_options_shortest(),
                                                       &wrote);
    EXAMPLE_REQUIRE(proven_is_ok(ferr), "formatting a float in shortest mode must succeed");
    EXAMPLE_REQUIRE(wrote > 0 && shortest[wrote] == '\0', "the result is written and terminated");
    EXAMPLE_REQUIRE(strcmp(shortest, "0.1") == 0,
                    "0.1f prints as 0.1: the shortest text that reads back as the same float");

    /* 그리고 왕복한다. 그 글은 자기가 나온 값으로 되읽힌다. 가장 짧은 방식이 존재하는
     * 이유가 그 보장이다. */
    proven_parse_double_result_t roundtrip = proven_parse_double_ascii(
        (proven_u8str_view_t){ .ptr = (const proven_byte_t *)shortest, .size = wrote });
    EXAMPLE_REQUIRE(proven_is_ok(roundtrip.err), "the shortest form parses back");
    EXAMPLE_REQUIRE((float)roundtrip.val == measured, "as exactly the float it was printed from");

    printf("scanned id=%lld bytes=%llu; formatted %s and %s\n",
           (long long)id, (unsigned long long)bytes, proven_u8str_as_cstr(&line.value), shortest);

    proven_u8str_destroy(alloc, &line.value);
    return EXAMPLE_OK();
}
```

반례 — 큰 값을 32비트 목적지로 읽는 경우:

```text
proven_i32 bytes = 0;
proven_err_t e = proven_scan_fmt_cursor(&scan, "bytes={}", proven_scan_arg_i32(&bytes));
/* input says 5368709120 */                                        /* wrong type */
```

값이 들어가지 않는다. 필드가 담을 수 있는 범위가 아니라 손에 익은 것으로 목적지 타입을 고르는 일은,
파일 오프셋을 `int`로 선언하는 것과 같은 실수다.

반례 — 기계를 건너다니는 데이터에 `atof`나 `strtod`를 쓰는 경우:

```text
double v = strtod(text, NULL);   /* wrong: the decimal point depends on the locale */
```

게다가 `atof`는 실패를 보고할 방법이 아예 없다. 해석할 수 없는 텍스트가 `0`이 되고, 그것은 데이터
안의 진짜 0과 구분되지 않는다.

반례 — `skip_until_number`가 "없음"을 알려 준다고 가정하는 경우:

```text
proven_scan_skip_until_number(&scan);
proven_i32 n = 0;
proven_err_t e = proven_scan_fmt_cursor(&scan, "{}", proven_scan_arg_i32(&n));  /* may fail */
```

이 함수는 커서를 옮길 뿐 아무것도 돌려주지 않는다. 남은 숫자가 없으면 커서는 입력의 끝에 놓이고, 그
사실을 알려 주는 것은 뒤따르는 스캔이다. 숫자를 찾았다고 가정하는 대신 그 에러를 확인한다.

### 실전 예제: 인자 타입을 손으로 이름 붙이기

`PROVEN_ARG(x)`와 `PROVEN_SCAN_ARG(&x)`는 넘겨받은 것의 타입에서 인자 생성자를 골라 주며, 대부분의
코드는 무엇이 골라졌는지 알 필요가 없다. 그 선택을 도로 가져와야 하는 상황이 둘 있다.

1. **매크로가 판단할 타입이 내 의도를 담고 있지 않을 때.** `proven_u8str_view_t`, 분해된 날짜,
   진단용으로 찍는 주소 — `proven_arg_str_view()`, `proven_arg_datetime()`, `proven_arg_ptr()`가
   있는 이유는 이들이 얼떨결에 빠지는 기본값이 아니라 의도적인 선택이기 때문이다.
2. **인자 목록을 실행 중에 만들 때.** 매개변수가 이미 `proven_arg_t`인 로그 헬퍼는 그것을 다시 감쌀
   수 없다. 값을 인자로 바꾸는 매크로는 이미 인자인 것과는 상관이 없다.
   `proven_arg_identity()`와 `proven_scan_arg_identity()`가 바로 그 자리에서, 매크로로 굴러가는
   같은 코드 경로가 미리 만들어진 인자를 받아들이게 해 준다.

예제는 양쪽을 이름으로 적는다. 형식화 쪽은 문자 하나, 불(bool) 값, 부호 없는 32·64비트 값, 텍스트를
넘기는 세 가지 방법(`proven_arg_str_view()`, `proven_arg_cstr()`, `proven_arg_ucstr()`), 날짜와
포인터. 스캔 쪽은 C의 모든 기본 정수 폭(`short`, `int`, `long`, `long long`과 그 부호 없는 형태),
`double`, 그리고 복사 없이 붙잡는 문자열 view.

텍스트 생성자 셋은 호출자를 얼마나 믿는가에서 갈리며, 그 순서를 기억해 둘 값어치가 있다.

| 생성자 | 무엇을 받는가 | 무엇이 잘못될 수 있는가 |
|---|---|---|
| `proven_arg_str_view` | 포인터 **와** 길이 | 종결자를 찾아 훑는 일이 없으니 빠질 종결자도 없다 — 기본으로 이것을 쓴다 |
| `proven_arg_cstr` | NUL로 끝나는 C 문자열 | 종결자가 있어야 하고 메모리가 살아 있어야 한다. 아니면 형식화기가 끝을 넘어 읽는다 |
| `proven_arg_ucstr` | 같은 것을 `unsigned char *`로 | 바이트 버퍼에 진짜 경고를 지우는 캐스트를 붙이지 않아도 되도록 존재한다 |

<!-- example: manual/examples/ko/ex_08_arguments.c -->
```c
/*
 * 형식화기에 건네는 모든 값은 proven_arg_t 로 도착하고, 스캐너가 써 넣는 모든 목적지는
 * proven_scan_arg_t 로 도착한다. 대개는 둘 다 볼 일이 없다. PROVEN_ARG(x) 와
 * PROVEN_SCAN_ARG(&x) 가 건넨 것의 타입에서 알맞은 생성자를 골라 주고, 그것이 그
 * 매크로들의 존재 이유다.
 *
 * 두 상황에서는 그 선택을 매크로에게서 도로 가져오게 되는데, 둘 다 평범한 일이다.
 *
 *   1. 매크로가 알아볼 타입이 없을 때. `proven_u8str_view_t`, 쪼개 놓은 날짜, 진단용으로
 *      찍는 날주소 - 이런 것들은 생성자를 이름으로 불러야 한다. 여러분이 뜻하는 바를
 *      뜻하는, 매크로가 갈래를 태울 수 있는 평범한 C 타입이 없기 때문이다.
 *
 *   2. 인자 목록을 *실행 중에* 짓고 있을 때. "부르는 쪽이 이미 모아 둔 무엇이든" 을 받는
 *      로그 도우미는 int 나 문자열이 아니라 proven_arg_t 값을 받는다 - 그리고 값을
 *      인자로 바꾸는 매크로에 이미 인자인 것을 건넬 수는 없다. 항등 생성자가 그것을 위한
 *      것이다. 매크로로 굴러가는 같은 코드 길이, 앞서 만들어진 인자도 받아들이게 해 준다.
 *
 * 그래서 이 예제는 양쪽을 다 이름으로 적는다. 목적지의 폭과 부호 유무는 장식이 아니다 -
 * 70000 이 70000 으로 도착할지 4464 로 도착할지를 정하는 것이 그것이다.
 */

/* 부르는 쪽이 이미 만들어 둔 인자를 받는 로그 도우미. 매개변수가 proven_arg_t 이므로 그
 * 안에서 PROVEN_ARG 는 틀린 도구다 - 그 값은 이미 인자이고, 그렇다고 말해 주는 것이
 * proven_arg_identity 다. */
static proven_fmt_result_t log_pair(proven_u8str_t *out, const char *fmt,
                                    proven_arg_t a, proven_arg_t b) {
    return proven_u8str_append_fmt(out, fmt, proven_arg_identity(a), proven_arg_identity(b));
}

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    proven_result_u8str_t line = proven_u8str_create(alloc, 256);
    EXAMPLE_REQUIRE(proven_is_ok(line.err), "creating the output string must succeed");
    if (!proven_is_ok(line.err)) {
        return 1;
    }
    proven_u8str_t out = line.value;

    /* --- 형식화 인자를 직접 이름으로 부르기 ------------------------------- */

    /* 문자 하나와 플래그 하나. bool 이 1/0 이 아니라 true/false 로 찍힌다는 것이 눈에
     * 보이도록 여기서는 이름으로 적었다. */
    proven_fmt_result_t r = proven_u8str_append_fmt(&out, "flag={} mark={}",
                                                    proven_arg_bool(true),
                                                    proven_arg_char('!'));
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "formatting a bool and a char must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out), PROVEN_LIT("flag=true mark=!")),
                    "a bool renders as a word, not as a digit");

    EXAMPLE_REQUIRE(proven_is_ok(proven_u8str_reset(&out)), "clearing the line must succeed");

    /* 부호 없는 폭들. 생성자가 그 값이 무엇인지에 대한 선언이다. 부호 없는 32비트 개수와
     * 부호 없는 64비트 바이트 합계는 서로 다른 사실이고, 그것을 적어 두면 자기가 가진
     * 것이 어느 쪽인지 말하게 된다. */
    r = proven_u8str_append_fmt(&out, "files={} bytes={}",
                                proven_arg_u32(1200u),
                                proven_arg_u64(5368709120ULL));
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "formatting unsigned values must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out), PROVEN_LIT("files=1200 bytes=5368709120")),
                    "a 64-bit total is printed in full, not truncated to 32 bits");

    EXAMPLE_REQUIRE(proven_is_ok(proven_u8str_reset(&out)), "clearing the line must succeed");

    /* 형식화기에 글을 주는 세 가지 방법. 부르는 쪽을 얼마나 믿는지 순서대로.
     *
     *   proven_arg_str_view  - 포인터 *와* 길이. 종결자를 찾아 훑는 일이 없으므로,
     *                          없어서 문제가 될 종결자도 없다. 이것을 고를 것.
     *   proven_arg_cstr      - NUL 로 끝나는 C 문자열. 형식화기가 종결자를 찾아 걸으므로
     *                          그것이 반드시 있어야 하고, 그 기억도 살아 있어야 한다.
     *   proven_arg_ucstr     - 같은 것인데 `unsigned char *` 용이다. 바이트 버퍼는 보통
     *                          그 타입으로 적힌다. 부르는 쪽이 진짜 경고를 입막음하는
     *                          형변환을 쓰지 않아도 되도록 있는 것이다.
     */
    const char *name = "report.txt";
    const unsigned char *tag = (const unsigned char *)"draft";
    proven_u8str_view_t note = PROVEN_LIT("first pass");

    r = proven_u8str_append_fmt(&out, "{} [{}] {}",
                                proven_arg_cstr(name),
                                proven_arg_ucstr(tag),
                                proven_arg_str_view(note));
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "formatting the three text forms must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out),
                                         PROVEN_LIT("report.txt [draft] first pass")),
                    "all three produce the same kind of output from different kinds of pointer");

    EXAMPLE_REQUIRE(proven_is_ok(proven_u8str_reset(&out)), "clearing the line must succeed");

    /* 날짜 하나와 주소 하나. 둘 다 자기 뜻을 뜻하는 평범한 C 타입이 없다. 날짜는
     * 구조체이고, 진단용으로 찍는 주소는 우연히 빠지는 것이 아니라 일부러 하는 일이다. */
    proven_datetime_t when = proven_time_breakdown(0);   /* 기점: 고정된, 확인할 수 있는 값 */
    int local = 0;

    r = proven_u8str_append_fmt(&out, "at {} object {}",
                                proven_arg_datetime(when),
                                proven_arg_ptr(&local));
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "formatting a date and a pointer must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_starts_with(proven_u8str_as_view(&out), PROVEN_LIT("at 1970-01-01")),
                    "the epoch breaks down to the first of January 1970");
    EXAMPLE_REQUIRE(proven_u8str_view_find(proven_u8str_as_view(&out), 0, PROVEN_LIT("0x")) != PROVEN_SIZE_MAX,
                    "and an address is rendered in hexadecimal");

    EXAMPLE_REQUIRE(proven_is_ok(proven_u8str_reset(&out)), "clearing the line must succeed");

    /* 여기서 지은 인자를, 넘겨, 저기서 형식화한다. */
    r = log_pair(&out, "status={} retries={}", proven_arg_cstr("ok"), proven_arg_u32(3u));
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "formatting pre-built arguments must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out), PROVEN_LIT("status=ok retries=3")),
                    "an argument built by the caller formats exactly as one built in place");

    /* --- 파싱 목적지를 직접 이름으로 부르기 ------------------------------- */

    /* 들어오는 쪽에서는 생성자가 목적지를 이름으로 밝히고, 목적지가 "너무 크다" 의 뜻을
     * 정한다. 이것들은 평범한 C 타입들 - short, int, long, long long 과 그 부호 없는 꼴 -
     * 이고, 이미 가진 변수가 고정 폭 타입이 아니라 그중 하나인 아주 흔한 경우를 위한
     * 것이다. */
    proven_scan_t scan = proven_scan_init(
        PROVEN_LIT("h=-32000 uh=65000 i=-2000000 ui=4000000000 l=-9000000 ul=9000000 "
                   "ll=-9007199254740993 ull=18446744073709551615 f=2.5 word=alpha"));

    short h = 0;
    unsigned short uh = 0;
    int i = 0;
    unsigned int ui = 0;
    long l = 0;
    unsigned long ul = 0;
    long long ll = 0;
    unsigned long long ull = 0;
    double f = 0.0;
    proven_u8str_view_t word = {0};

    proven_err_t err = proven_scan_fmt_cursor(
        &scan, "h={} uh={} i={} ui={} l={} ul={} ll={} ull={} f={} word={}",
        proven_scan_arg_short(&h),
        proven_scan_arg_ushort(&uh),
        proven_scan_arg_int(&i),
        proven_scan_arg_uint(&ui),
        proven_scan_arg_long(&l),
        proven_scan_arg_ulong(&ul),
        proven_scan_arg_llong(&ll),
        proven_scan_arg_ullong(&ull),
        proven_scan_arg_f64(&f),
        proven_scan_arg_str_view(&word));
    EXAMPLE_REQUIRE(proven_is_ok(err), "scanning every plain integer width must succeed");
    EXAMPLE_REQUIRE(h == -32000 && uh == 65000u, "the short forms hold their values");
    EXAMPLE_REQUIRE(i == -2000000 && ui == 4000000000u, "and so do the int forms");
    EXAMPLE_REQUIRE(l == -9000000L && ul == 9000000UL, "and the long forms");
    EXAMPLE_REQUIRE(ll == -9007199254740993LL, "a value needing 64 bits arrives whole");
    EXAMPLE_REQUIRE(ull == 18446744073709551615ULL, "including the largest unsigned 64-bit value");
    EXAMPLE_REQUIRE(f > 2.4999 && f < 2.5001, "the floating-point destination reads a decimal");

    /* 파싱된 문자열 뷰는 파싱 중인 글 *안*을 가리킨다. 복사한 것도 할당한 것도 없으므로,
     * 그 글이 사는 동안 정확히 그만큼만 쓸 수 있다 - 파싱보다 오래 살아야 한다면
     * proven_u8str_t 로 복사할 것. */
    EXAMPLE_REQUIRE(proven_u8str_view_eq(word, PROVEN_LIT("alpha")), "the word is captured as a view");

    /* 목적지의 폭은 스캐너가 지키는 약속이다. 70000 은 short 에 들어가지 않으므로 4464 로
     * 감기는 대신 거부된다 - 형변환이었다면 아무도 다시 보지 않을 파일 안에서 조용히
     * 그렇게 만들어 냈을 값이다. */
    proven_scan_t narrow = proven_scan_init(PROVEN_LIT("70000"));
    short too_small = 7;
    err = proven_scan_fmt_cursor(&narrow, "{}", proven_scan_arg_short(&too_small));
    EXAMPLE_REQUIRE(err != PROVEN_OK, "a value that does not fit the destination is refused");
    EXAMPLE_REQUIRE(too_small == 7, "and the destination keeps the value it had");

    /* 파싱 쪽 항등 생성자. 이유는 형식화 쪽과 같다. 이미 만들어진 파싱 인자를 받는
     * 도우미는 그것을 다시 감쌀 수 없다. */
    proven_scan_t again = proven_scan_init(PROVEN_LIT("41"));
    proven_i32 answer = 0;
    proven_scan_arg_t prebuilt = proven_scan_arg_i32(&answer);
    err = proven_scan_fmt_cursor(&again, "{}", proven_scan_arg_identity(prebuilt));
    EXAMPLE_REQUIRE(proven_is_ok(err) && answer == 41, "a pre-built scan argument works unchanged");

    printf("arguments: %s\n", proven_u8str_as_cstr(&out));

    proven_u8str_destroy(alloc, &out);
    return EXAMPLE_OK();
}
```

반례 — 이미 인자인 것을 다시 감싸는 경우:

```text
static proven_fmt_result_t log_one(proven_u8str_t *out, proven_arg_t a) {
    return proven_u8str_append_fmt(out, "{}", PROVEN_ARG(a));   /* wrong */
}
```

`proven_arg_identity(a)`를 쓴다. `PROVEN_ARG`는 값을 위한 것이고, `a`는 이미 인자다.

반례 — 텍스트가 사라진 뒤에도 스캔한 view를 들고 있는 경우:

```text
proven_u8str_view_t word = {0};
{
    proven_u8str_t line = read_a_line(alloc);
    proven_scan_t s = proven_scan_init(proven_u8str_as_view(&line));
    proven_err_t e = proven_scan_fmt_cursor(&s, "word={}", proven_scan_arg_str_view(&word));
    proven_u8str_destroy(alloc, &line);     /* wrong: `word` pointed into `line` */
}
use(word);
```

스캔한 view는 스캔 대상 텍스트 안쪽을 가리킨다. 그 텍스트보다 오래 살아야 한다면
`proven_u8str_t`로 복사한다.
