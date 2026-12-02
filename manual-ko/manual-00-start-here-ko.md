# Chapter 0: 여기서부터 시작

**Part I — 여기서 시작합니다.** 입문용 C 책 한 권 외에 사전 지식은 필요 없습니다.
**이 장을 마치면** `proven`을 링크한 프로그램을 빌드할 수 있고, 다른 어떤 장이든 읽을 수 있으며,
모르는 용어를 찾아볼 수 있습니다.

> **문체에 대해.** 이 장만 경어체(합니다체)로 쓰였고, 1장부터의 레퍼런스 장들은 평서체(해라체)를
> 씁니다. 의도한 것입니다 — 0장은 독자에게 직접 말을 거는 입문 장이고, 나머지는 찾아보는 문서이기
> 때문입니다.

## 목차

1. [이 매뉴얼은 누구를 위한 것인가](#1-이-매뉴얼은-누구를-위한-것인가)
2. [이 라이브러리가 존재하는 이유](#2-이-라이브러리가-존재하는-이유)
3. [첫 프로그램](#3-첫-프로그램)
4. [빌드와 include](#4-빌드와-include)
5. [모든 페이지에서 만나게 될 다섯 가지 계약](#5-모든-페이지에서-만나게-될-다섯-가지-계약)
6. [의도와 설계 철학](#6-의도와-설계-철학)
7. [빌드와 include 모델](#7-빌드와-include-모델)
8. [전역 계약(Global contracts)](#8-전역-계약global-contracts)
9. [소유권과 파괴 매트릭스](#9-소유권과-파괴-매트릭스)
10. [연산 동작 클래스](#10-연산-동작-클래스)
11. [매뉴얼 챕터](#11-매뉴얼-챕터)
12. [플랫폼 지원과 검증](#12-플랫폼-지원과-검증)
13. [부록 B: 용어집](#13-부록-b-용어집)
14. [부록 C: 공개 헤더 맵](#14-부록-c-공개-헤더-맵)
15. [부록 D: libc 대응표](#15-부록-d-libc-대응표)
16. [다음에 읽을 것](#16-다음에-읽을-것)

---

## 1. 이 매뉴얼은 누구를 위한 것인가

이 매뉴얼은 여러분이 입문용 C 책을 한 권 끝냈다고 가정합니다. 구체적으로는 변수와 제어 흐름,
함수, 배열, `struct`, 포인터와 `*`/`&`, `malloc`과 `free`, `printf`, `strlen`을 쓰는 `char *`
문자열, 그리고 `gcc main.c -o main`으로 프로그램을 컴파일하는 것에 익숙하다고 봅니다. 이것들이
모두 익숙하다면 충분합니다.

반대로 다음은 **가정하지 않습니다**: 규율로서의 ownership(소유), 빌려 쓰는(borrowed) 데이터와 소유(owned) 데이터의
차이, 아레나(arena)나 풀(pool), 인터페이스로 쓰이는 함수 포인터 테이블, C23 어트리뷰트, 컴파일러가 적극적으로
이용해 먹는 대상으로서의 미정의 동작(undefined behaviour), "그냥 되던데" 수준을 넘어선 정렬
(alignment), atomic, 그리고 라이브러리가 최선을 다하는 대신 연산을 *거부*할 수도 있다는 발상.
이 하나하나는 처음 등장하는 자리에서 설명하며, 전부 §13의 용어집에도 있습니다.

이 문서는 C 튜토리얼이 아닙니다. 포인터가 무엇인지는 설명하지 않습니다. 대신 이 라이브러리가 왜
`errno`를 설정하는 대신 에러가 담긴 `struct`를 돌려주는지는 길게 설명합니다. 그것은 여러분이
동의하지 않을 권리가 있는 설계 결정이고, 아무도 설명해 주지 않은 결정에는 반대할 수조차 없기
때문입니다.

---

## 2. 이 라이브러리가 존재하는 이유

C는 여러분에게 거의 아무것도 주지 않으면서 여러분을 완전히 믿습니다. 그것이 C의 큰 장점입니다 —
런타임도 없고, 숨은 할당도 없고, 여러분이 쓰지 않은 비용도 없습니다 — 그리고 그래서 C는 여전히
운영체제와 임베디드 장치, 작고 예측 가능해야 하는 모든 것의 언어입니다.

그리고 같은 다섯 가지 버그가 50년째 출하되고 있는 이유이기도 합니다. 이 라이브러리는 그 다섯
가지 버그에 대한 답의 모음입니다. 각 답에는 대가가 따르고, 이 절은 그 대가가 무엇인지 말합니다.

### 문자열 함수는 무엇이 얼마나 큰지 모릅니다

```text
char buf[64];
strcpy(buf, name);            /* wrong: how long is name? strcpy never asks */
strcat(buf, ", welcome!");    /* wrong: and how much room is left now? */
```

`strcpy`는 목적지 포인터와 원본 포인터를 받습니다. 그 시그니처 어디에도 목적지의 크기가 실려
있지 않으므로, 아무것도 그것을 검사할 수 없습니다. 이 함수는 64바이트 버퍼의 200번째 바이트에도
기꺼이 쓰고, 그렇게 망가뜨리는 것은 컴파일러가 마침 그 뒤에 배치한 무엇이든입니다 — 흔히는
반환 주소입니다. 이것은 부주의한 사람들이 가끔 저지르는 실수가 아닙니다. 이 언어의 역사에서 가장
많이 악용된 버그 유형이며, API가 그것을 *기본* 동작으로 만들어 두었습니다.

`strncpy`는 전통적인 해답이지만 그 자체가 또 하나의 함정입니다. 항상 NUL로 종단하지는 않기
때문에, "안전한" 버전이 조용히 문자열이 아닌 문자열을 만들어 냅니다.

**이 라이브러리는 대신 이렇게 합니다.** 문자열이 자기 길이를 지니고 다닙니다.
`proven_u8str_view_t`는 포인터 *와* 크기가 항상 함께 있는 것입니다. append는 목적지의 용량을
알기 때문에 그 용량을 검사하고, 텍스트가 들어가지 않으면 **에러를 반환하고 아무것도 쓰지
않습니다** — 자르지 않습니다. 잘린 경로는 틀린 경로이고, 잘린 명령은 다른 명령이기 때문입니다.
[챕터 3](manual-03-strings-text-ko.md)을 참조하세요.

**대가.** 모든 문자열이 한 워드가 아니라 두 워드이고, NUL 종단 형태를 따로 요청하지 않으면
`proven` 문자열을 `printf("%s")`에 바로 넘길 수 없습니다.

### 실패를 확인하게 만드는 장치가 없습니다

```text
char *p = malloc(n);
p[0] = 'x';                   /* wrong: malloc returns NULL when it fails */
```

`malloc`은 `NULL`을 반환해서 실패를 알리는데, 여러분이 끝내 들여다보지 않아도 C는 한마디도 하지
않습니다. `fopen`도, `realloc`도, 센티널 값을 반환하는 모든 함수가 마찬가지입니다. 에러는
*제공되어* 있고, 알아차리는 것은 선택 사항입니다.

`errno`는 더 나쁩니다. 호출 이후까지 살아남는 전역이기 때문입니다. 다른 라이브러리 호출이
덮어쓸 기회를 갖기 전에, 정확히 알맞은 순간에 확인해야 하고, 성공한 호출도 거기에 쓰레기 값을
넣을 수 있다는 사실을 기억해야 합니다.

**이 라이브러리는 대신 이렇게 합니다.** 실패할 수 있는 함수는 에러를 *값으로* 반환하고, 돌려줄
결과까지 있을 때는 둘이 하나의 `struct`에 담겨 함께 돌아옵니다:

```text
proven_result_u8str_t s = proven_u8str_create(alloc, 64);
if (!proven_is_ok(s.err)) return 1;      /* s.value means nothing until you check */
```

하는 일 자체가 실패할 수 있는 함수에는 `[[nodiscard]]`가 붙어 있어서, 에러를 버리는 코드는
컴파일러가 빌드를 거부합니다. 물론 의도적으로 무시할 수는 있습니다 — 호출 앞에 `(void)`를 붙이면
됩니다 — 그리고 그것을 타이핑해야 한다는 점이 바로 핵심입니다.
[챕터 1](manual-01-foundation-ko.md)을 참조하세요.

**대가.** `if`가 늘어납니다. 깊은 곳의 실패에서 한 번에 빠져나오게 해 주는 예외 메커니즘이
없으므로, 에러 경로가 코드의 모양에 그대로 드러납니다. 그 드러남이 바로 기능입니다.

### `printf`는 여러분이 말하는 것을 그대로 믿습니다

```text
printf("%d\n", 3.0);          /* wrong: %d with a double. This compiles. */
printf("%s\n", 42);           /* wrong: and this one crashes */
```

포맷 문자열은 런타임에 아무도 검사하지 않습니다. 요즘 컴파일러는 리터럴 포맷에 대해 경고해 주는데,
포맷이 변수가 되는 순간까지만 도움이 됩니다. 그다음부터는 varargs 스택에 마침 들어 있는 바이트를
포맷 문자열이 요구한 모양대로 읽어 대는 함수로 되돌아갑니다.

**이 라이브러리는 대신 이렇게 합니다.** `{}`는 타입이 들어 있지 않은 자리표시자이고, 타입은
인자에서 오며 `_Generic`으로 컴파일 타임에 결정됩니다:

```text
proven_println("{} is {}", PROVEN_ARG(name), PROVEN_ARG(count));
```

타입을 두 번 쓰지 않았으므로 `%d`와 `double`이 어긋날 여지 자체가 없습니다. 입문용 설명은
[챕터 3 §3](manual-03-strings-text-ko.md)을, 전체 문법은 [챕터 8](manual-08-fmt-scan-ko.md)을
보세요.

**대가.** 인자마다 `PROVEN_ARG`로 감싸야 하고, 손에 익은 것과는 다른 포맷 언어를 써야 합니다.

### 이건 누가 free하나요?

```text
char *s = build_message();    /* do I free this? the type does not say */
```

함수가 반환한 `char *`는 갓 할당된 것일 수도, 호출자의 버퍼를 가리킬 수도, 읽기 전용 메모리에 있는
문자열 리터럴일 수도, 다음 호출이 덮어쓸 정적 버퍼를 가리킬 수도 있습니다. 네 경우 모두 타입은
똑같습니다. 답은 문서에 있고, 문서는 코드와 어긋나기 마련입니다.

**이 라이브러리는 대신 이렇게 합니다.** ownership이 타입 이름과 시그니처에 드러나 있습니다.
`proven_u8str_t`는 **owned**입니다 — `_create`에서 받았으니 같은 할당자(allocator)로 `_destroy`해야
합니다. `proven_u8str_view_t`는 **borrowed**입니다 — 다른 누군가가 소유한 바이트를 가리키므로
절대 destroy하지 않고, 소유자가 사라지는 순간 유효하지 않게 됩니다. 할당할 수 있는 함수는 모두
allocator를 파라미터로 받으므로, allocator가 없는 시그니처는 할당할 수 없습니다.

**대가.** C에 하나뿐이던 타입이 둘이 되고, 모든 경계에서 "이건 누가 소유하지?"를 물어야 하는
규율이 생깁니다 — 어차피 치르던 비용을, 더 늦게 디버거 안에서 치르는 대신 지금 치르는 것입니다.

### 아무도 타입 검사를 해 줄 수 없는 비교 함수

```text
qsort(a, n, sizeof *a, cmp);  /* cmp takes const void*; get it wrong and it is UB */
```

`qsort`는 비교자를 `void *` 인터페이스로 받으므로, 파라미터 타입이 틀린 비교자도 그대로
컴파일됩니다. 이 버그의 고전적인 형태는 가리키는 대상 대신 포인터 자체를 비교하는 것인데, 그러면
잘 실행되고 아무것도 제대로 정렬하지 않으면서 절대 죽지 않는 프로그램이 나옵니다.

**이 라이브러리는 대신 이렇게 합니다.** 모양은 똑같은 `void *`입니다 — 여기는 C이고, 다른 방법은
없습니다 — 대신 라이브러리가 계약을 정확히 문서화하고, 복사해 쓸 수 있는 동작하는 비교자를
제공하며, `proven_array_sort`는 공격자가 고른 입력에서 *O(n²)*으로 퇴화하는 퀵소트가 아니라
*O(n log n)*을 보장하는 introsort입니다.
[챕터 4](manual-04-containers-algorithms-ko.md)를 참조하세요.

### 바이트에는, 여러분이 정해 주지 않아도, 타입이 있습니다

여러분은 메모리를 바이트로 생각합니다. C의 추상 기계는 그렇지 않습니다. 메모리를 *타입이 있는* 것으로
다루며, 같은 바이트를 서로 다른 두 타입의 포인터로 읽는 것은 미정의 동작입니다 — 그리고 컴파일러는
그것을, 최적화가 켜졌을 때만, 조용히 이용해도 됩니다. 이것을 **strict aliasing**이라 부르며, 바이트
버퍼를 폭이 다른 포인터로 읽는 손수 짠 모든 파서 아래에 깔린 함정입니다:

```text
void *buf = malloc(8);
uint32_t *w = buf;      /* 같은 메모리를 32비트로 봄 — 캐스트도, 경고도 없음 */
uint16_t *h = buf;      /* 같은 메모리를 16비트로 봄 */
*w = 0xAAAAAAAAu;
*h = 0x1234;            /* 하위 절반을 바꿈 */
printf("%08x\n", *w);   /* aaaa1234를 기대하면 틀림: -O2에서는 aaaaaaaa가 찍힘 */
```

`-O0`으로 컴파일하면 `aaaa1234`가, `-O2`에서는 `aaaaaaaa`가 찍힙니다. 컴파일러가 `uint16_t` 쓰기와
`uint32_t` 읽기는 같은 메모리를 건드릴 수 없다고 가정하고 그 쓰기를 지워 버렸기 때문입니다. 경고는
없고, 프로그램은 디버그 빌드에서 돌린 모든 테스트를 통과했습니다. 이것이 리눅스 커널이
`-fno-strict-aliasing`으로 컴파일해 피하는 부류의 버그입니다 — 규칙 하나 때문에 플래그 하나를 통째로.

**이 라이브러리는 대신 이렇게 합니다.** 원시 메모리는 `unsigned char`의 별칭인 `proven_byte_t`입니다
— 이 규칙이 명시적으로 면제하는 유일한 타입입니다. 표준이 어떤 객체의 바이트든 그 타입으로 들여다보는
것을 허용하기 때문입니다. 평범한 API는 여러분의 바이트를 몰래 더 넓은 타입으로 재해석하지 않으므로, 위
버그는 그것을 통해서는 쓸 수가 없습니다. (strict aliasing에는 더 미묘한 형제 *provenance*가 있고,
라이브러리 이름이 거기서 왔습니다. [챕터 6 §3](manual-06-execution-and-platform-ko.md)과 프로젝트
README가 그것을 다룹니다.)

### 이 라이브러리가 아닌 것

이것은 프레임워크가 아니며, 여러분의 `main`을 차지할 생각이 없습니다. 초기화해야 할 전역 상태가
없고, 스레드를 띄우지 않으며, `atexit` 핸들러를 등록하지 않고, 여러분이 allocator를 건네주지 않은
것은 아무것도 할당하지 않습니다. 모든 모듈은 단독으로 쓸 수 있습니다. 대부분은 운영체제가 전혀
없어도 돌아갑니다 — [프리스탠딩(freestanding) 모드](manual-freestanding-ko.md)를 보세요.

| 문제 | C가 주는 것 | `proven`이 주는 것 | 대가 |
|---|---|---|---|
| 버퍼 오버런 | `strcpy`, `strcat` — 어디에도 크기가 없음 | view가 길이를 지님; 쓰기는 자르는 대신 거부 | 문자열당 두 워드 |
| 확인되지 않은 실패 | `NULL` 반환과 `errno` | 에러를 값으로 반환, 버려서는 안 되는 것에는 `[[nodiscard]]` | `if`가 늘어남 |
| 포맷 불일치 | `printf`는 포맷 문자열을 믿음 | 타입을 인자에서 가져오는 `{}` | 호출마다 `PROVEN_ARG` |
| 불분명한 ownership | `char *`가 네 가지 서로 다른 것을 의미 | owned와 borrowed가 서로 다른 타입 | 타입이 하나에서 둘로 |
| 숨은 할당 | 무엇이든 `malloc`을 부를 수 있음 | allocator를 받는 함수만 할당 가능 (한정된 예외 하나: 과도하게 긴 줄에서의 `proven_println`) | 시그니처에 파라미터가 하나 더 |
| 숨은 타입을 가진 바이트 | 메모리를 더 넓은 포인터로 재해석하면 최적화기가 이용하는 UB | 원시 바이트는 규칙이 면제하는 타입 `proven_byte_t`를 거침 | — |

---

## 3. 첫 프로그램

이것이 전부입니다. 모든 줄이 §5의 계약 중 하나이고, 빌드가 바로 이 파일을 컴파일하고 실행하므로
조용히 사실이 아니게 될 수 없습니다.

<!-- example: manual/examples/ko/ex_00_hello.c -->
```c
/*
 * 첫 프로그램. 일부러 작게 만들었고, 여기 있는 줄 하나하나가 이 매뉴얼의 모든
 * 쪽에서 만나게 될 다섯 계약 가운데 하나다.
 *
 * 여러분이 이미 아는 C 와 견주어 보라.
 *
 *     char buf[64];
 *     strcpy(buf, name);          <- name 은 얼마나 긴가? strcpy 는 묻지 않는다.
 *     strcat(buf, ", welcome!");  <- 이제 남은 자리는? strcat 도 묻지 않는다.
 *     printf("%s\n", buf);
 *
 * 저 프로그램은 `name` 이 여러분의 짐작보다 길어지는 날까지만 옳고, 그날부터는
 * 보안 권고문이 된다. 아래 판은 그럴 수 없다. 모든 쓰기가 목적지의 크기를 알고,
 * 실패할 수 있는 모든 연산이 조용히 무시할 수 없는 오류를 돌려준다.
 */

int main(void) {
    /* (1) 할당자를 여러분이 건넨다. 라이브러리가 등 뒤에서 전역 malloc 에 손을
     *     뻗는 일이 없으므로, 무엇을 누가 할당했는지 언제나 알 수 있다. */
    proven_allocator_t alloc = proven_heap_allocator();

    /* (2) 실패할 수 있는 것은 오류를 값과 *함께* 돌려준다. 확인해야 한다고 기억할
     *     errno 같은 것이 없고, `greeting.err` 를 보기 전에는 `greeting.value` 는
     *     아무 뜻도 없다. */
    proven_result_u8str_t greeting = proven_u8str_create(alloc, 64);
    if (!proven_is_ok(greeting.err)) return 1;

    /* (3) 뷰는 자기 길이를 아는, 빌려 쓰는 텍스트다. PROVEN_LIT 은 리터럴에서
     *     컴파일 때 그것을 만든다 - 여기서 strlen 처럼 훑는 일은 없다. */
    proven_u8str_view_t name = PROVEN_LIT("world");

    /* (4) append 는 자르는 대신 거부한다. "hello, " 와 이름이 위에서 요청한 64
     *     바이트에 들어가지 못하면 PROVEN_ERR_OUT_OF_BOUNDS 를 돌려주고 아무것도
     *     쓰지 않는다 - 낱말의 반쪽을 조용히 담아 두고 넘어가는 일이 없다. */
    proven_err_t err = proven_u8str_append(&greeting.value, PROVEN_LIT("hello, "));
    if (proven_is_ok(err)) err = proven_u8str_append(&greeting.value, name);
    if (proven_is_ok(err)) err = proven_u8str_append(&greeting.value, PROVEN_LIT("!"));

    if (!proven_is_ok(err)) {
        proven_u8str_destroy(alloc, &greeting.value);
        return 1;
    }

    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&greeting.value),
                                         PROVEN_LIT("hello, world!")),
                    "the three appends should have built the whole greeting");

    proven_println("{}", PROVEN_ARG(proven_u8str_as_view(&greeting.value)));

    /* (5) `alloc` 으로 만들었으니 *같은* `alloc` 으로 지운다. 소유하는 것은 정확히
     *     한 번 지우고, 빌린 것은 - 위의 `name` 같은 - 아예 지우지 않는다. */
    proven_u8str_destroy(alloc, &greeting.value);

    return EXAMPLE_OK();
}
```

`EXAMPLE_REQUIRE`와 `EXAMPLE_OK`는 라이브러리의 일부가 아닙니다 — `manual/examples/example.h`에서
오며, 이 매뉴얼의 모든 예제가 본문이 말하는 대로 여전히 동작하는지 빌드가 확인할 수 있게 하려고
존재합니다. 여러분의 프로그램에서는 둘 다 쓰지 않습니다.

예제가 직접 정의하는 타입에는 `ex_` 접두사가 붙습니다(`ex_app_t`, `ex_task_t`). 여러분의 프로그램도
자기 접두사를 붙이는 것이 좋습니다. POSIX는 `_t`로 끝나는 이름을 예약하고, 접두사 없는 `task_t`나
`node_t`는 시스템이나 SDK 헤더에 이미 있을 수 있는 이름입니다(macOS의 Mach 헤더에 `task_t`가 있습니다).
이 라이브러리는 접미사를 유지하고, 정의하는 모든 타입에 `proven_`을 붙입니다.

여기저기서 계속 나오므로, 잠시 멈춰서 볼 만한 세부 사항 셋:

- **`proven_u8str_create(alloc, 64)`는 64바이트의 용량을 요청합니다.** 그리고 그 용량에는 NUL
  종단 문자가 포함됩니다. 이 문자열은 스스로 커지지 않습니다. `proven_u8str_append`는 고정 용량
  형태라서, 텍스트가 들어가지 않으면 실패합니다. 성장을 원할 때는 `proven_u8str_append_grow`를
  부르면서 allocator를 넘기며, 어느 쪽을 쓰고 있는지는 시그니처만 봐도 한눈에 드러납니다.
- **`PROVEN_LIT("hello, ")`는 런타임 비용이 0입니다.** 문자열 리터럴에 대한 컴파일 타임
  `sizeof`일 뿐입니다. 텍스트가 다른 곳에서 오는 경우를 위해 `proven_u8str_view_from_cstr(s)`가
  있고, 그쪽은 실제로 NUL을 찾아 스캔합니다 — 하나는 공짜이고 다른 하나는 *O(n)*이기 때문에 이름을
  다르게 지은 것입니다.
- **`destroy`는 allocator를 다시 받습니다.** 문자열은 자신을 만든 allocator를 기억하지 않으므로,
  같은 것을 넘겨야 합니다. 덕분에 문자열이 작게 유지되고 의존 관계가 눈에 보이지만, 실제 위험
  요소이기도 합니다 — §5를 보세요.

---

## 4. 빌드와 include

전부를 위한 헤더는 하나입니다:

```text
#include "proven.h"
```

이것이 공개 API 전체를 끌어옵니다. 쓰는 것만 include하고 싶다면 모든 모듈이 `include/proven/`
아래에 자기 헤더를 가지고 있고 — `#include "proven/u8str.h"`, `#include "proven/fs.h"` 하는
식입니다 — 아래 §14가 모든 헤더를 그것을 문서화한 챕터로 연결해 줍니다.

이 라이브러리에 필요한 전부인, 손으로 컴파일하기:

```text
gcc -std=c2x -Iinclude -Iplatform your_program.c src/proven/*.c platform/*.c -o your_program
```

`src/proven/`은 이식 가능한 라이브러리 본체입니다. `platform/`은 운영체제와 이야기하는 얇은
계층으로, **PAL**(platform abstraction layer, 플랫폼 추상화 계층)입니다. 시스템 호출을 하는 것은
전부 거기에 있고 다른 어디에도 없으며, 그래서 나머지 라이브러리를 운영체제가 전혀 없는 대상용으로
컴파일할 수 있습니다.

이것이 기본 라이브러리 **proven_base**입니다. 그 위에 라이브러리 넷이 더 있고, 프로그램이 쓸 때 함께
컴파일합니다. `math/` 아래의 **proven_math** - `float_ops.h`와 `float_math.h`, 모든 타깃에서 같은 비트를 내는
부동소수점 연산과 `exp`, `log`, `pow`, `sin`, `cos`, `tan`, `atan2`(8장) - 는 아래 둘처럼 base 위에만 섭니다. `crypto/` 아래의 **proven_crypto** - SHA-2, HMAC, 암호, 키 교환, 서명, DER, 인증서 - 와
`codec/` 아래의 **proven_codec** - DEFLATE/gzip, Zstandard, Brotli - 은 v0.113.0부터, `net/` 아래의
**proven_net** - 소켓, 이벤트 루프, TLS, HTTP/1.1·2·3, WebSocket, server-sent events(9~12장, 14장,
15장, 17장) - 은 v0.111.0부터이며, 나머지 둘 위에 섭니다.

```text
gcc -std=c2x -Iinclude -Iplatform -Icrypto/include -Icodec/include -Inet/include -Imath/include -Ilocale/include your_program.c src/proven/*.c platform/*.c crypto/src/*.c crypto/platform/*.c codec/src/*.c codec/platform/*.c net/src/*.c net/platform/*.c math/src/*.c math/src/cm/*.c locale/src/*.c locale/src/data/*.c locale/src/names/*.c -o your_program
```

헤더 이름은 같고(`#include "proven/sign.h"`, `#include "proven/http.h"`), 디렉터리가 경로에 있으면
`proven.h`가 그 라이브러리의 헤더도 포함합니다. 각 라이브러리는 아래쪽 라이브러리의 공개 헤더 말고는
아무것도 쓰지 않으므로, 프로그램은 쓰지 않는 것을 뺍니다. 기존 프로젝트를 이 분리에 맞춰 옮길 때는
`docs/migrating-to-proven-crypto-and-codec.md`와 `docs/migrating-to-proven-net.md`를 따릅니다.

이 저장소는 빌드 시스템 대신 C 프로그램으로 스스로를 빌드합니다:

```text
cc -std=c2x -o nob nob.c     # build the build driver, once
./nob build                  # compile everything and run the whole test suite
./nob release                # the same, optimised (NDEBUG: misuse checks compiled out)
./nob hardened               # optimised, misuse checks kept in
```

인자 없이 `./nob`을 실행하면 나머지 모드를 보여줍니다 — 새니타이저, freestanding, 크로스 컴파일,
벤치마크입니다. `make`도 CMake도 없고, 설치할 것도 없습니다.

**C23 컴파일러가 필요합니다.** 이 라이브러리는 C23 기능을 의도적으로 사용하며, 가장 눈에 띄는
것이 `[[nodiscard]]`입니다. GCC 13+와 Clang 16+, 그리고 Windows 에서는 mingw-w64 GCC(x86-64, i686;
전체 테스트를 네이티브로 실행)가 검증되어 있습니다. MSVC와 clang-cl은 C23 지원이 불완전해 지원하지
않으며, 차후에 지원할 수 있습니다.
빌드 드라이버는 `-std=c23`을 먼저 시험해 보고, 조금 오래된 컴파일러를 위해 `-std=c2x`로 물러섭니다.

---

## 5. 모든 페이지에서 만나게 될 다섯 가지 계약

이 다섯 규칙이 이 라이브러리의 생김새 대부분을 설명합니다. 각각은 여기서 한 번 진술되고, 다른
모든 곳에서는 전제로 깔립니다. 형식적인 버전은 아래 §8에 있고, 여기 있는 것은 일상
언어판입니다.

| # | 계약 | 한 줄 요약 | 챕터 |
|---|---|---|---|
| 1 | **에러는 값이다** | 실패 가능한 호출은 `proven_err_t`나 `{ err, value }` struct를 반환한다 | [1](manual-01-foundation-ko.md) |
| 2 | **view는 borrowed다** | view는 다른 누군가가 소유한 메모리를 가리키는 포인터 + 길이다 | [3](manual-03-strings-text-ko.md) |
| 3 | **할당은 파라미터다** | 할당할 수 있는 함수는 allocator를 받고, 할 수 없는 함수는 받지 않는다 | [2](manual-02-allocation-ko.md) |
| 4 | **호출자 소유 상태는 복사하면 안 된다** | 어떤 struct는 자기 자신을 가리킨다; 복사하면 dangling 포인터가 생긴다 | [5](manual-05-hosted-services-ko.md) |
| 5 | **거부하되 절대 자르지 않는다** | 들어가지 않는 연산은 실패하고 아무것도 쓰지 않는다 | [3](manual-03-strings-text-ko.md) |

### 1. 에러는 값이다

실패 가능한 함수는 모두 에러를 돌려줍니다. 그 외에 돌려줄 것이 없으면 맨(bare) `proven_err_t`이고,
값이 있으면 값과 에러가 함께 이동하며 에러를 확인하기 전까지 값은 무의미합니다. `PROVEN_OK`은
0이며, `proven_is_ok(err)`가 `err == 0`보다 잘 읽힙니다.

잘못된 예 — 에러보다 값을 먼저 읽기:

```text
proven_result_u8str_t s = proven_u8str_create(alloc, 64);
proven_u8str_append(&s.value, text);   /* wrong: s.value is garbage if create failed */
```

둘을 짝지어 놓은 이유가 바로 값이 성공 경로에서만 유효하다는 데 있습니다. 매번, 먼저
확인하세요.

### 2. view는 borrowed다

`proven_u8str_view_t`는 포인터와 크기입니다. 아무것도 소유하지 않고, 아무것도 할당하지 않으며,
마음대로 복사해도 됩니다 — 하지만 가리키는 대상이 파괴되거나 이동하는 순간 유효하지 않게 됩니다.

잘못된 예 — 가리키는 대상보다 오래 사는 view:

```text
proven_u8str_view_t name;
{
    proven_result_u8str_t owned = proven_u8str_create(alloc, 16);
    (void)proven_u8str_append(&owned.value, PROVEN_LIT("temp"));
    name = proven_u8str_as_view(&owned.value);
    proven_u8str_destroy(alloc, &owned.value);   /* the bytes are gone */
}
use(name);                                       /* wrong: dangling view */
```

이것은 dangling 포인터와 똑같은 수명 버그이지만, view가 값*처럼 보이기* 때문에 따로 말해 둘
가치가 있습니다. view는 값이 아닙니다. struct를 뒤집어쓴 포인터입니다.

### 3. 할당은 파라미터다

시그니처를 읽으세요. `proven_u8str_append(str, data)`는 할당할 수 없으므로 텍스트가 들어가지
않으면 실패합니다. `proven_u8str_append_grow(alloc, str, data)`는 allocator를 받으므로 성장할 수
있습니다. 이 라이브러리의 어떤 것도 여러분 몰래 `malloc`을 부르지 않으며, 그래서 arena에서,
pool에서, 또는 힙이 없는 장치에서도 쓸 수 있습니다.

여기서 따라 나오는 것이 바로 위험 요소입니다: **생성할 때 쓴 allocator로 파괴해야 합니다.**
객체는 그것을 기억하지 않습니다.

잘못된 예 — 짝이 맞지 않는 allocator:

```text
proven_result_u8str_t s = proven_u8str_create(arena_alloc, 64);
proven_u8str_destroy(heap_alloc, &s.value);   /* wrong: heap free on arena memory */
```

현재로서는 아무것도 이것을 검사하지 않습니다. 나중에, 다른 어딘가에서 드러나는 힙 손상입니다.

### 4. 호출자 소유 상태는 복사하면 안 된다

어떤 객체는 여러분이 소유하고 포인터로 넘기는 struct입니다 — 버퍼드 쓰기 스트림(writer), line 읽기 스트림(reader), 디렉터리
이터레이터 같은 것들입니다. 그중 여럿은 자기 자신의 필드를 가리키는 포인터를 품고 있어서, struct를
복사하면 여전히 *원본*을 가리키는 포인터가 함께 복사됩니다.

잘못된 예 — state struct 복사:

```text
proven_writer_buf_t a = ...;
proven_writer_buf_t b = a;          /* wrong: b's internals still point into a */
```

아래 §9.2에 이런 타입 스물여덟 개가 모두 나열되어 있습니다. 규칙은 간단합니다. 살아 있을
자리에서 만들고, `&it`을 넘기고, 대입하지 마세요.

### 5. 거부하되 절대 자르지 않는다

결과가 들어가지 않을 때, 이 라이브러리는 연산을 실패시키고 목적지를 그대로 둡니다. "들어가는
만큼"을 쓰지 않습니다. 잘린 경로는 엉뚱한 파일을 열고, 잘린 명령은 엉뚱한 명령을 실행하며, 잘린
숫자는 다른 숫자입니다 — 그리고 그 하나하나가 눈에 보이는 에러보다 나쁩니다.

정말로 자르는 것이 원하는 동작인 경우를 위해서는, 얼마나 썼는지 알려 주는 별도의, 이름이 다른
함수가 있습니다:

```text
proven_result_size_t r = proven_u8str_append_partial(&s, huge);
/* r.value is how many bytes were actually appended. Reading it is the point. */
```

잘못된 예 — 둘이 똑같이 동작한다고 가정하기:

```text
(void)proven_u8str_append_partial(&s, huge);   /* wrong: the count WAS the result */
```

---

여기까지가 일상 언어로 쓴 입문입니다. 이 장의 나머지는 다른 장들이 기대는 레퍼런스입니다:
라이브러리의 의도와 빌드 모델을 형식적으로 적은 것, 전역 계약, 소유권 매트릭스, 연산 동작
클래스, 읽는 순서, 플랫폼 지원, 그리고 부록들. 예전에는 매뉴얼의 첫 페이지인 별도 문서였는데,
첫 페이지를 차례만으로 두기 위해 이곳으로 옮겼습니다.

## 6. 의도와 설계 철학

`proven`은 C 라이브러리를 C23과 그 뒤의 표준에 맞는 현대적인 스타일로 밑바닥부터 다시 쌓으려는 시도입니다. 메모리 ownership, 에러 제어 흐름, 플랫폼 접근을 전역 상태 뒤에 숨기지 않으면서 실용적인 인프라를 원하는 C 프로그램을 위한 것입니다.

처음에는 평범한 C 프로그램에 섞어 쓰는 부품들이었고(Zig처럼 넘겨받는 할당자, NUL로 끝나지 않고 길이를 들고 다니는 문자열과 그 위의 view), 그때는 "libc 대체품이 아니다"라고 소개했습니다. 목표는 그 뒤 C 라이브러리 전체를 다시 설계하는 것으로 커졌습니다. 할당자(allocator) 기반 메모리 도구, 바이트 뷰(view), 컨테이너, 문자열, 형식화(formatting), 파싱(scanning), 부동소수점(`float_ops.h`, `float_math.h`), 해싱, 인코딩, OS 강도 난수, 파일, 버퍼드 스트림, 시간, 메모리 매핑, 코루틴과 작업(job)이 있고, 그 위에 압축, 암호, 네트워킹이 있습니다(proven_base, proven_crypto, proven_codec, proven_net, proven_math 다섯 라이브러리). 여전히 C 라이브러리와 섞어 쓸 수 있고, 곳곳에서 여전히 C 라이브러리에 기댑니다. 주된 것은 이렇습니다. 기본 할당자는 `malloc`과 그 가족이고, `memcpy`, `memmove`, `memset`, `memcmp`, `memchr`, `strlen`을 부르며, `getenv`, `remove`, `rename`, `errno`를 쓰고, 프로그램은 C 런타임을 거쳐 시작하고, 스레드는 플랫폼의 것입니다. 파일, 콘솔, 시간, 소켓, 난수는 stdio가 아니라 시스템 호출입니다(POSIX에서는 C 라이브러리의 얇은 래퍼를 거칩니다).

핵심 설계 원칙:

- C23 우선: 빌드 드라이버는 `-std=c23`를 사용합니다.
- 명시적 에러: 실패 가능한 함수는 `proven_err_t` 또는 `proven_result_*_t`를 반환합니다.
- 명시적 ownership: 소유(owned) 객체는 분명한 destroy 함수와 allocator 규칙을 가집니다.
- Failure atomicity(실패 원자성): grow/realloc 계열 API는 문서에 달리 적지 않는 한 할당 실패 시 기존 객체를 보존합니다.
- 포인터 provenance 규율: 원시 객체 접근은 `proven_byte_t`와 경계 있는 view를 사용합니다.
- PAL 격리: 호스티드(hosted) OS 서비스는 `platform/` 아래에 있고 공개 wrapper를 통해 호출됩니다.
- 핵심 컨테이너는 숨겨진 락을 추가하지 않습니다. 공유 변경(shared mutation)은 호출자의 동기화가 필요합니다.
- 빌드 시스템은 저장소에 체크인된 단일 `nob.c` 하나이며, 테스트는 평범한 C 실행 파일입니다.

## 7. 빌드와 include 모델

### 설치할 것이 없습니다

이 라이브러리에는 `configure`도, CMake도, 받아올 패키지도, 어딘가에 놓아야 할 공유 오브젝트도
없습니다. 그냥 C 소스입니다. 여러분의 파일과 나란히 놓고 프로그램에 함께 컴파일하면 됩니다.

이는 의도한 선택이고, 대가가 있습니다. 시스템 패키지를 얻지 못하고, 업데이트는 버전 제약을 올리는
것이 아니라 새 소스를 받아오는 일이 됩니다. 대신 얻는 것은 이렇습니다. 라이브러리가 지금 보고 있는
것과 다른 버전일 수 없고, 여러분이 고르지 않은 빌드 플래그를 주워올 수 없으며, 배포판이 다른 옵션으로
빌드했다는 이유로 링크에 실패할 수 없습니다. hosted 시스템 *과* 베어메탈 양쪽에서 돌아가야 하는
라이브러리에게 "프로그램과 함께 컴파일한다"는 양쪽 모두에서 통하는 유일한 모델입니다.

중요한 디렉터리는 둘입니다. `src/proven/`은 이식 가능한 라이브러리 본체로, 어디에서도 OS를 호출하지
않습니다. `platform/`은 시스템 호출을 하는 얇은 계층이며, 새 타깃이 교체해야 하는 유일한 부분입니다.
프리스탠딩(freestanding) 빌드는 hosted 파일들을 그냥 빼고 빌드합니다. [freestanding
가이드](manual-freestanding-ko.md)를 보십시오.

빌드 드라이버 `nob.c`는 빌드 시스템이 아니라 C 프로그램이며, 여기의 다른 모든 것과 똑같은 방식으로
컴파일합니다. 저장소에 함께 들어 있으므로 부트스트랩 단계도, 따로 설치할 버전도 없습니다.

**C23 컴파일러가 필요합니다** — GCC 13+ 또는 Clang 16+ (Windows 에서는 mingw-w64 GCC; MSVC는
지원하지 않음). 드라이버가 `-std=c23`을 시험해 보고, 아직 과도기 철자를 쓰는 컴파일러에는 `-std=c2x`로 물러납니다.

hosted 테스트 스위트를 빌드하고 실행:

```sh
cc nob.c -o nob
./nob build
```

자주 쓰는 검증 명령:

```sh
./nob release
./nob strict
./nob strict-error
./nob asan
./nob ubsan
./nob tsan
./nob regression
./nob regression-asan
./nob regression-ubsan
./nob freestanding
./nob cross -build-root build-out/proven_c_lib
```

전체 hosted API가 필요하면 우산(umbrella) 헤더를 사용합니다:

```c
#include "proven.h"
```

더 좁은 translation unit을 원하면 작은 include를 사용합니다:

```c
#include "proven/heap.h"
#include "proven/u8str.h"
#include "proven/fmt.h"
```

직접 hosted 애플리케이션 빌드는 `nob.c`와 같은 소스 레이아웃을 따르면 됩니다:

```sh
cc -std=c23 -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L \
  -Iinclude -Iplatform \
  app.c src/proven/*.c platform/proven_sys_*.c \
  -pthread -o app
```

## 8. 전역 계약(Global contracts)

### 8.1 Result 계약

result 값은 `err == PROVEN_OK`일 때만 사용할 수 있습니다.

올바른 예:

```c
proven_result_mem_mut_t r = alloc.alloc_fn(alloc.ctx, 128, PROVEN_DEFAULT_ALIGNMENT);
if (proven_is_ok(r.err)) {
    /* only now does r.value mean anything */
    proven_mem_mut_t mem = r.value;
    (void)proven_mem_copy(mem.ptr, mem.size, proven_mem_view_from_u8(PROVEN_LIT("hi")));
    alloc.free_fn(alloc.ctx, mem.ptr);
}
```

잘못된 예 (보이는 그대로는 컴파일되지 않음 — 에러를 확인하기 전에 값을 읽음):

```text
proven_result_mem_mut_t r = alloc.alloc_fn(alloc.ctx, 128, PROVEN_DEFAULT_ALIGNMENT);
use_bytes(r.value.ptr, r.value.size); /* wrong: r.err was not checked */
```

### 8.2 공개 struct 계약

많은 공개 struct가 C 사용성을 위해 레이아웃을 노출합니다. 그렇다고 임의 필드 변경이 지원된다는 뜻은 아닙니다. 헤더가 명시적으로 허용하지 않는 한, 내부 필드를 직접 변경하는 것은 호출자 오용으로 취급하세요.

잘못된 예:

```text
arr.len = 999;      /* wrong: breaks array invariants */
str.internal.cap=0; /* wrong: breaks string invariants */
```

불변식(invariant)을 유지하는 함수와 매크로를 사용하세요.

### 8.3 Borrowed view 계약

view는 메모리를 소유하지 않습니다. `proven_u8str_view_t`, `proven_u16str_view_t`, `proven_mem_view_t`, `proven_mem_mut_t`는 참조된 저장소가 살아 있고 이동되지 않은 동안에만 유효합니다.

잘못된 예:

```text
proven_u8str_view_t v = proven_u8str_as_view(&s);
proven_u8str_append_grow(alloc, &s, PROVEN_LIT("more"));
use_view(v); /* wrong: growth may reallocate s */
```

### 8.4 Allocator 계약

`proven_allocator_t`는 세 함수 포인터가 모두 있을 때만 유효합니다. Reallocation은 failure-atomic이어야 합니다: 실패하면 기존 할당이 그대로 유효해야 합니다.

```c
proven_allocator_t heap = proven_heap_allocator();
if (!proven_alloc_is_valid(heap)) {
    /* no usable allocator here: e.g. the freestanding heap stub */
    proven_panic("no heap allocator on this target");
}
```

### 8.5 PAL 경계 계약

`src/proven/` 아래 코드는 OS 헤더에 직접 의존하면 안 됩니다. hosted 서비스는 `platform/proven_sys_*.[ch]`와 `proven_fs_*`, `proven_sysio_*`, `proven_time_*`, `proven_mmap_*` 같은 공개 wrapper를 통해야 합니다.

애플리케이션 코드는 공개 API를 우선하세요. 직접 PAL 호출은 포팅과 플랫폼 통합용입니다.

## 9. 소유권과 파괴 매트릭스

이 라이브러리에는 **두 종류의 객체**가 있고, 그 차이가 여러분이 무엇을 해야 하는지를 결정합니다.

**Owning 객체**는 자신이 할당한 저장소를 쥐고 있으며, 반드시 destroy해야 합니다. 바로 아래 표가 그것입니다.

**Caller-owned state 객체(호출자 소유 상태)**는 아무것도 할당하지 않습니다. 여러분이 — 보통 스택에 — 선언해 생성자에 넘기는 임시 작업용(scratch) struct이고, 생성자는 그 안을 *가리키는* 작은 값 핸들을 돌려줍니다. **destroy 함수가 없습니다.** 해제할 것이 없기 때문입니다. 대신 owning 객체에는 없는 규칙 하나가 있고, 그게 바로 발목을 잡습니다:

> **핸들이 만들어진 뒤에는 caller-owned state 객체를 복사하거나 이동해서는 안 됩니다.** 핸들은 그 struct 내부를 가리키는 포인터를 쥐고 있습니다. struct를 복사하면 핸들은 여전히 원본을 가리키고, 원본이 스코프를 벗어나면 핸들은 죽은 메모리를 가리킵니다.

이들은 [§4.2](#92-caller-owned-state--destroy-없음-복사-금지)에 정리되어 있습니다.

### 9.1 Owning 객체 — 반드시 destroy해야 함

| 객체 | 저장소 소유 | allocator 보관 | Destroy 함수 | 비고 |
|---|---:|---:|---|---|
| `proven_arena_t` | 아니오 — 호출자가 backing 슬라이스(slice) 소유 | 아니오 | `proven_arena_destroy(&arena)` (no-op) | 호출자 메모리 위의 bump pointer: `alloc`은 오프셋을 전진시키고, `free`는 no-op, `reset`은 빈 상태로 되감음. backing 블록은 호출자가 소유·해제. |
| `proven_pool_t` | 예 — 아이템 + recycle bin | 예 (`base_alloc`) | `proven_pool_destroy(&pool)` | 고정 아이템 크기. **allocator 트레잇을 통해**(`proven_pool_as_allocator`) 사용합니다: 트레잇의 `free_fn`은 슬롯을 해제하는 대신 재사용을 위해 recycle bin으로 되돌립니다. `proven_pool_free`는 없습니다 — 다른 allocator와 마찬가지로 해제는 트레잇을 거칩니다. |
| `proven_buf_t` | 예 | 아니오 | `proven_buf_destroy(alloc, &buf)` | 호출자가 일치하는 allocator를 넘겨야 함. |
| `proven_u8str_t` | 예 | 아니오 | `proven_u8str_destroy(alloc, &str)` | 유효할 때 항상 NUL 종단. |
| `proven_u16str_t` | 예 | 아니오 | `proven_u16str_destroy(alloc, &str)` | 내부 길이는 바이트로 추적; API 길이는 `proven_u16` 단위. |
| `proven_array_t` | 예 | 예 | `proven_array_destroy(&arr)` 또는 `PROVEN_ARRAY_DESTROY(&arr)` | 원소를 가리키는 포인터는 성장으로 무효화될 수 있음. |
| `proven_ring_t` | 예 | 예 | `proven_ring_destroy(&ring)` 또는 `PROVEN_RING_DESTROY(&ring)` | 고정 용량; 성장 없음. |
| `proven_map_t` | 예 | 예 | `proven_map_destroy(&map)` 또는 `PROVEN_MAP_DESTROY(&map)` | Borrowed U8 키는 복사되지 않음. |
| `proven_fs_list()`가 반환한 `proven_array_t` | 예 | 예 + owned 엔트리 이름 | `proven_fs_list_destroy(alloc, &list)` | 평범한 array destroy를 쓰지 말 것; 엔트리 이름 정리가 필요. |
| `proven_mmap_t` | OS 매핑 | OS 핸들 상태 | `proven_mmap_destroy(&map)` | 매핑을 가리키는 view는 매핑과 함께 죽음. |
| `proven_job_sys_t *` | 예 | 내부 | `proven_job_system_close(sys)` 후 `proven_job_system_destroy(sys)` | destroy는 producer와 경쟁(race)하면 안 됨. |

### 9.2 Caller-owned state — destroy 없음, 복사 금지

이들은 아무것도 할당하지 않고 아무것도 해제하지 않습니다. 하나 선언해 그 주소를 생성자에 넘기고, 돌려받은 작은 핸들을 사용합니다. struct는 핸들보다 **오래 살아야** 하며, 핸들이 살아 있는 동안 **복사·이동해서는 안 됩니다**.

| State 객체 | 생성 함수 | 뒷받침하는 핸들 | 비고 |
|---|---|---|---|
| `proven_sha256_t` | `proven_sha256_init` | (직접 사용) | 해싱 컨텍스트. 시작 *전*에는 복사해도 안전하고, 스트림 도중 복사는 해시를 fork하려는 의도가 아닌 한 무의미. |
| `proven_sha1_t`, `proven_md5_t` | `proven_sha1_init`, `proven_md5_init` | (직접 사용) | 레거시 다이제스트 컨텍스트. `proven_sha256_t`와 같은 규칙이다. |
| `proven_sha512_t` | `proven_sha512_init` / `proven_sha384_init` | (직접 사용) | SHA-512와 SHA-384의 컨텍스트. 같은 규칙입니다. 시작한 계열의 함수로 끝내십시오. |
| `proven_hmac_t` | `proven_hmac_init` | (직접 사용) | 진행 중인 MAC. **키 재료를 담고 있습니다.** `proven_hmac_final`이 그것을 지웁니다. 복사본은 키의 두 번째 사본입니다. |
| `proven_xoshiro256ss_t` | `proven_xoshiro256ss_seed` | `proven_rng_t` | 복사하면 **수열이 복제됩니다** — 재현(replay)에는 의도적이고 유용하지만, 그 외에는 버그. |
| `proven_chacha_rng_t` | `proven_chacha_rng_seed` / `_seed_from_entropy` | `proven_rng_t` | 복사하면 키스트림이 복제됩니다: "독립적인" 두 토큰이 같은 토큰이 됨. |
| `proven_writer_buf_t` | `proven_writer_from_buffer` | `proven_writer_t` | **복사 금지.** |
| `proven_writer_u8str_t` | `proven_writer_from_u8str` | `proven_writer_t` | **복사 금지.** 문자열과 allocator도 그보다 오래 살아야 함. |
| `proven_writer_buffered_t` | `proven_writer_buffered` | `proven_writer_t` | **복사 금지.** 그것이나 그 버퍼가 죽기 전에 반드시 `proven_writer_flush` 해야 함. |
| `proven_reader_view_t` | `proven_reader_from_view` | `proven_reader_t` | **복사 금지.** |
| `proven_reader_buffered_t` | `proven_reader_buffered` | `proven_reader_t` | **복사 금지.** `proven_reader_read_line`이 반환한 view는 이 버퍼 *안을* 가리킴. |
| `proven_sysio_std_t` | `proven_sysio_stdout_writer` / `_stderr_writer` / `_stdin_reader` | `proven_writer_t` / `proven_reader_t` | **복사 금지.** 쓰기 스트림(writer)가 가리키는 표준 핸들을 보관. |
| `proven_sysio_out_t` | `proven_sysio_stdout_buffered` / `_file_buffered` | `proven_writer_t` | **복사 금지.** 반드시 flush 필요. |
| `proven_sysio_lines_t` | `proven_sysio_lines_open` / `_stdin_lines` | (`proven_sysio_read_line`으로 사용) | 유일한 예외: `proven_sysio_read_line`이 매 호출마다 재바인딩하므로, 이것은 **이동해도** 됨. |
| `proven_sysio_scanner_t` | `proven_sysio_scanner_init` | (직접 사용) | 반대 방향의 예외: 이것은 버퍼를 **소유**하므로 `proven_sysio_scanner_deinit`을 호출해야 함. |
| `proven_transport_stream_t` | `proven_transport_reader` / `proven_transport_writer` | `proven_reader_t` / `proven_writer_t` | **복사 금지.** 감싼 전송도 이것보다 오래 살아야 합니다. |
| `proven_http_body_t` | `proven_http_body_init` | (직접 사용) | 디코딩 중인 본문. 도중에 복사하면 디코더가 갈라집니다. 하지 마세요. |
| `proven_url_query_iter_t` | `proven_url_query_iter` | (직접 사용) | 쿼리 문자열 안의 위치. 복사본은 독립된 위치입니다. |
| `proven_net_waker_t` | `proven_net_waker_open` | (직접 사용) | 열려 있는 동안 **복사하지 마십시오.** `proven_net_waker_close`가 필요합니다. |
| `proven_http_cookie_jar_t` | `proven_http_cookie_jar_init` | (직접 사용) | **복사하지 마십시오:** 메모리를 소유합니다. `proven_http_cookie_jar_destroy`가 필요합니다. |
| `proven_sse_t` | `proven_sse_init` | (직접 사용) | 여러분이 준 작업 메모리 안을 가리키며, 그 메모리는 이것보다 오래 살아야 합니다. |
| `proven_http_client_response_t` | `proven_http_client_send` / `_get` | (직접 사용) | 살아 있는 동안 **복사하지 마십시오.** send가 실패한 뒤에도 `proven_http_client_finish`가 필요합니다. |
| `proven_ws_decoder_t` | `proven_ws_decoder_init` | (직접 사용) | 디코딩 중인 스트림. 도중에 복사하면 디코더가 갈라집니다. 복사하지 마십시오. |

잘못된 예 — 이 복사는 무해해 보이지만 use-after-free입니다:

```text
proven_sysio_out_t out;
proven_writer_t w = proven_sysio_stdout_buffered(&out, buf);

proven_sysio_out_t saved = out;   /* wrong: `w` still points into `out`, not `saved` */
use_elsewhere(&saved);            /* and if `out` goes out of scope, `w` is dangling */
```

잘못된 예 — 팩토리 함수에서 state를 값으로 반환해도 같은 일이 벌어집니다:

```text
proven_sysio_out_t make_logger(void) {
    proven_sysio_out_t out;
    proven_writer_t w = proven_sysio_stdout_buffered(&out, buf);
    (void)w;
    return out;   /* wrong: any writer made from `out` addresses this dead frame */
}
```

올바른 예 — state는 제자리에 두고, 핸들이 이동합니다:

```c
proven_byte_t buf[512];
proven_sysio_out_t out;                                   /* lives as long as `w` */
proven_writer_t w = proven_sysio_stdout_buffered(&out,
    (proven_mem_mut_t){ .ptr = buf, .size = sizeof buf });

(void)proven_fprintln(w, "one syscall, not {}", PROVEN_ARG(100));
(void)proven_writer_flush(w);                             /* or the bytes never happened */
```

## 10. 연산 동작 클래스

### 한 연산, 세 가지 정직한 대답

"이 텍스트를 저 문자열에 덧붙여라"는 텍스트가 들어가지 않을 때 옹호할 만한 동작이 셋 있고, 대부분의
라이브러리는 그중 하나를 골라 그 선택을 숨깁니다. 이 라이브러리는 셋을 모두 드러내고, 각각에 다른
이름을 주며, 그 차이를 시그니처에 둡니다 — 어느 것을 원하는지는 그 텍스트가 *무엇인지*에 달려 있고,
그것은 호출자만 알기 때문입니다.

파일 경로에 덧붙이는 경우를 생각해 보십시오.

- 경로가 들어가지 않는데 **자르는 것은 치명적입니다.** `documents/report.pdf`가
  `documents/rep`가 되는데, 이는 다른 파일이고 실제로 존재할 수도 있는 파일입니다. 이 연산은
  실패하고 아무것도 바꾸지 않아야 합니다.
- 이제 로그 한 줄에 덧붙이는 경우를 생각해 보십시오. 들어가지 않으면 **자르는 것이 괜찮습니다** —
  메시지 전체를 잃느니 대부분이라도 남는 편이 낫습니다 — 얼마나 썼는지 알려주기만 한다면요.
- 그리고 쌓아 올리는 중인 버퍼에 덧붙이는 경우, 그냥 **자라기를** 원할 것입니다.

아래 세 클래스가 그 세 대답입니다. 어느 것을 받을지는 함수 이름과 allocator 매개변수의 유무가
결정하며, 플래그나 전역 변수가 결정하는 일은 결코 없습니다.

- `proven_u8str_append(str, data)` — allocator가 없으므로 자랄 수 없습니다: **거부합니다**.
- `proven_u8str_append_partial(str, data)` — 개수를 반환합니다: **자르고 알려줍니다**.
- `proven_u8str_append_grow(alloc, str, data)` — allocator를 받습니다: **자랍니다**.

라이브러리 전반의 기본값은 첫 번째이며, [챕터 0
§5](#5-모든-페이지에서-만나게-될-다섯-가지-계약)가 그 이유를 설명합니다.
잘린 경로는 엉뚱한 파일을 열고, 잘린 명령은 엉뚱한 명령을 실행하며, 잘린 숫자는 다른 숫자입니다.

잘못된 예 — truncating 형태가 돌려준 개수를 무시:

```text
(void)proven_u8str_append_partial(&s, huge);   /* wrong: the count WAS the answer */
```

여러 API가 의도적으로 세 가지 동작 클래스를 드러냅니다:

| 클래스 | 예 | 용량 부족 시 동작 |
|---|---|---|
| Atomic 고정 용량 | `proven_u8str_append`, `proven_u16str_append`, `proven_u8str_append_fmt` | 에러를 반환하고 기존 객체를 그대로 둠. |
| Best-effort truncating | `proven_u8str_append_partial`, `proven_u16str_append_partial`, `proven_u8str_append_fmt_trunc` | 들어가는 만큼 쓰고, 유효한 객체를 보존하며, 얼마를 썼는지 보고. |
| Atomic growable | `proven_u8str_append_grow`, `proven_u16str_append_grow`, `proven_u8str_append_fmt_grow` | allocator로 성장; 할당 실패 시 기존 객체를 그대로 둠. |
| **거부하되 절대 자르지 않음** | `proven_hex_encode`, `proven_base64_encode`, `proven_base64_decode`, `proven_reader_read_line` | **아무것도 쓰지 않고** `PROVEN_ERR_OUT_OF_BOUNDS`를 반환. 반쯤 인코딩된 문자열이나 짧아진 줄은 옳아 보이는 오답이므로, 이들은 그런 것을 만들지 않음. 버퍼 크기는 눈대중이 아니라 모듈의 크기 함수(`proven_base64_encoded_size` 등)로 정할 것. |

클래스를 의도적으로 고르세요. truncating 함수를 all-or-nothing 함수처럼 다루지 마세요.

잘못된 예 — truncating과 atomic 형태가 똑같이 동작한다고 가정:

```text
/* `_partial` wrote what fit and told you so; the error you did not read is the
   difference between "all of it" and "some of it". */
(void)proven_u8str_append_partial(&s, huge);   /* wrong: the result was the point */
```

## 11. 매뉴얼 챕터

상세 레퍼런스는 읽기 쉽고 소스에 근거를 두도록 챕터별로 나뉩니다.

**입문용 C 책을 막 뗐다면 [따라 하며 익히기](manual-t-tutorial-ko.md)부터 보세요.** 짧은 프로그램 아홉 개로 개념을 하나씩만 더해 갑니다. 여섯 번째에서 이 장의 인사말 프로그램을 한 줄씩 읽고, 마지막 셋은 아레나·컨테이너·파일로 나아갑니다.

**그 밖의 경우 이 장부터 읽으십시오.** 아무것도 전제하지
않는 유일한 장입니다: 이 라이브러리가 왜 존재하는지를 이 라이브러리가 답하려는 C의 버그들로부터
논증하고, hello world 프로그램, 빌드 방법, 나머지 장들이 당연하게 여기는 다섯 가지 계약, 그리고
용어집과 libc 대응표를 담고 있습니다.

### 읽는 순서

챕터들은 부(Part)로 묶여 있고, 각 부는 그 앞의 부들만 필요로 하도록 배열되어 있습니다. 이 순서는
헤더 의존 그래프와 같지 않으며, 임의로 정한 것도 아닙니다. 문자열은 allocator가 필요하고, 컨테이너도
allocator가 필요하며, hosted 서비스는 문자열이 필요합니다. 아래 순서는 자료 자체가 요구하는 순서입니다.

챕터 *번호*는 안정적인 식별자이지 읽는 순서가 아닙니다. 그중 둘은 일부러 순서를 벗어나 있습니다.
alias 인덱스는 찾아보는 부록이고, 8장은 3장이 주제를 소개한 뒤에 읽는 레퍼런스입니다.

| 부 | 읽을 것 | 선행 조건 | 그러면 할 수 있는 것 |
|---|---|---|---|
| **I — 여기서부터** | [따라 하며 익히기](manual-t-tutorial-ko.md) → [0](manual-00-start-here-ko.md) | 입문용 C 책 한 권 | 라이브러리를 붙여 빌드하고, 아래 무엇이든 읽기 |
| **II — 모든 프로그램이 쓰는 어휘** | [1](manual-01-foundation-ko.md) → [2](manual-02-allocation-ko.md) → [3](manual-03-strings-text-ko.md) | 0장 | 에러를 값으로 다루고, 메모리를 의도적으로 소유하고, 텍스트를 안전하게 담기 |
| **III — 자료구조** | [4](manual-04-containers-algorithms-ko.md) → [16](manual-16-compression-ko.md) | II부 | array, map, list, ring, 정렬, 검색, 해싱, 인코딩. 압축(gzip, Zstandard, Brotli) |
| **IV — 텍스트 입출력** | [8](manual-08-fmt-scan-ko.md) | 3장 §3–§4 | 무엇이든 형식화하고 파싱하며, 포매터에 내 타입 가르치기 |
| **V — 운영체제와 대화하기** | [5](manual-05-hosted-services-ko.md) → [9](manual-09-networking-ko.md) → [10](manual-10-http-ko.md) → [11](manual-11-http-client-server-ko.md) → [12](manual-12-websocket-ko.md) → [13](manual-13-certificates-ko.md) → [14](manual-14-tls-ko.md) → [15](manual-15-event-loop-ko.md) → [17](manual-17-http2-ko.md) → [18](manual-18-calendars-ko.md) → [19](manual-19-locales-ko.md) | II부 | 파일, 디렉터리, 스트림, 표준 I/O, 시간, 난수, 매핑. 기한이 있는 소켓. URL과 HTTP 메시지. HTTP 클라이언트와 서버. WebSocket. 인증서와 신뢰. TLS. 이벤트 루프와 그 위의 서버. HTTP/2와 HTTP/3 |
| **VI — 더 나아가기** | [6](manual-06-execution-and-platform-ko.md) → [freestanding](manual-freestanding-ko.md) | II–V부 | 코루틴, job, 스레드 안전성, 베어메탈, 크로스 빌드 |
| **부록** | [A](manual-07-alias-xcv-index-ko.md), [B](#13-부록-b-용어집), [C](#14-부록-c-공개-헤더-맵), [D](#15-부록-d-libc-대응표) | — | 찾아보기 |

### 챕터 목록

- [**따라 하며 익히기**: 짧은 프로그램 아홉 개, 한 번에 개념 하나](manual-t-tutorial-ko.md) — *Part I, 선택 입구*
0. [**여기서부터 시작**: 왜 존재하는가, hello world, 다섯 계약, 용어집, libc 대응표](manual-00-start-here-ko.md) — *I부*
1. [**Foundation**: 타입, 에러, 메모리 view, 정렬, 버전, 패닉(panic)](manual-01-foundation-ko.md) — *II부*
2. [**Allocation**: 힙(heap), 아레나(arena), 풀(pool), byte buffer, 그리고 allocator 트레잇](manual-02-allocation-ko.md) — *II부*
3. [**문자열과 텍스트**: U8, U16, 그리고 형식화와 파싱 입문](manual-03-strings-text-ko.md) — *II부; 텍스트 자료의 튜토리얼 절반*
4. [**컨테이너와 알고리즘**: array, list, ring, map, 정렬/검색, 해싱, 인코딩](manual-04-containers-algorithms-ko.md) — *III부*
5. [**Hosted 서비스**: 파일시스템, 트리 순회, 스트림, sysio, 환경변수, 난수, mmap, 시간](manual-05-hosted-services-ko.md) — *V부*
6. [**실행과 플랫폼**: 코루틴, job, 스레드 안전성, alias, PAL, 크로스 빌드](manual-06-execution-and-platform-ko.md) — *VI부*
7. [**부록 A — Alias 인덱스**: `alias_xcv.h`의 모든 철자](manual-07-alias-xcv-index-ko.md) — *참조 전용; 읽는 자료가 아님*
8. [**형식화와 파싱**: 전체 `fmt.h`와 `scan.h` 레퍼런스](manual-08-fmt-scan-ko.md) — *IV부; 텍스트 자료의 레퍼런스 절반*
9. [**네트워킹**: 주소, TCP, UDP, 기한, 준비 상태, 전송](manual-09-networking-ko.md) — *V부; 5장 다음*
10. [**URL과 HTTP 메시지**: URL 파싱과 안전한 경로, HTTP/1.1 헤드 파서, 본문 프레이밍, 쓰기 함수, 날짜, 범위, multipart, 인증, 쿠키, 이벤트 스트림](manual-10-http-ko.md) — *V부; 순수 텍스트 처리, 프리스탠딩에서 사용 가능*
11. [**HTTP 클라이언트와 서버**: 모든 기다림에 한도가 있는 핸들러와 루프, 리다이렉트·인증 요구·쿠키·프록시를 다루는 클라이언트](manual-11-http-client-server-ko.md) — *V부; 9장과 10장 다음*
12. [**WebSocket**: 어느 쪽에서든 여는 연결, 메시지, 닫기. 그리고 프레임 코덱만 따로](manual-12-websocket-ko.md) — *V부; 11장 다음; 코덱은 프리스탠딩에서 사용 가능*
13. [**인증서와 신뢰**: X.509 인증서 읽기, 인증서가 위하는 이름, 신뢰 앵커, 체인 검증, 피닝](manual-13-certificates-ko.md) — *V부; 4장 다음; 시스템 루트 읽기 외에는 프리스탠딩에서 사용 가능*
14. [**TLS**: 두 줄로 하는 HTTPS와 wss, 전송 래퍼, 엔진, 재개, 클라이언트 인증서와 핀, 실패의 뜻](manual-14-tls-ko.md) — *V부; 11장과 13장 다음; 엔진은 프리스탠딩에서 사용 가능*
15. [**이벤트 루프와 이벤트 구동 서버**: 타이머와 게시된 일을 가진 루프, 아무것도 기다리지 않는 HTTP 서버, 나중에 답하기, backpressure, 연결마다 스레드를 두지 않는 WebSocket, 여러 요청을 동시에 진행하는 클라이언트, 여러 루프, 한가한 연결이 붙드는 것과 측정한 것](manual-15-event-loop-ko.md) — *V부; 9장과 11장 다음; 호스티드 전용*
16. [**압축**: DEFLATE, zlib, gzip 양방향, Zstandard 양방향(레벨 열아홉, 사전), Brotli 풀기. HTTP 드라이버의 콘텐츠 코딩](manual-16-compression-ko.md) — *III부; 2장과 4장 다음; 코덱은 프리스탠딩에서 사용 가능*
17. [**HTTP/2와 HTTP/3**: HPACK, 프레임, 연결 엔진, 이벤트 구동 서버와 클라이언트의 HTTP/2와 HTTP/3, 시험한 것](manual-17-http2-ko.md) — *V부; 10장과 15장 다음*
18. [**달력**: 하루와, 열여섯 달력에서 그 하루가 갖는 날짜](manual-18-calendars-ko.md) — *V부; 5장 다음*
19. [**로케일**: 지역마다 다르게 쓰는 숫자·돈·날짜·시각, 여러 지역을 동시에](manual-19-locales-ko.md) — *V부; 18장 다음*

**3장과 8장은 둘 다 포매터와 스캐너를 다루며, 이 분담은 의도적입니다.** 3장은 문자열과 나란히 이들을
소개하며, 일상적인 경우와 생산성을 내기에 충분한 만큼을 담습니다. 8장은 완전한 레퍼런스입니다. 전체
형식 문법, 모든 인자 생성자, 스캐너의 에러 코드와 복구 규칙, 그리고 포매터에 내 타입을 가르치는 방법을
담습니다. 3장을 먼저 읽고, 어떤 지정자나 실패의 정확한 동작이 필요할 때 8장을 펴십시오.

## 12. 플랫폼 지원과 검증

주요 검증 hosted 대상:

- C23 모드의 GCC 또는 Clang을 쓰는 Linux x86_64.

해당 toolchain이 설치되어 있으면 compile-only 크로스 커버리지가 존재합니다:

- Linux AArch64.
- Linux ARM hard-float.
- `i686-linux-gnu-gcc` 또는 `gcc -m32` multilib을 통한 Linux i686.
- MinGW/WinAPI 경로를 통한 Windows x86_64와 i686.
- ARM Cortex-M freestanding.
- RISC-V ELF freestanding.

크로스 매트릭스는 컴파일, 공개 헤더 가시성, 대상 ABI 가정을 확인합니다. 대상 플랫폼에서의 런타임 검증을 대체하지는 않습니다.

Freestanding 모드는 OS 기반 서비스를 제거한 축소된 서브셋을 빌드합니다. 자세한 내용은 [`manual-freestanding-ko.md`](manual-freestanding-ko.md)와 챕터 6을 참조하세요.

## 13. 부록 B: 용어집

이 매뉴얼이 평범한 단어인 양 쓰는 용어들입니다. 평범한 C 단어가 아니며, 하나하나가 무게를
지고 있습니다.

본문이 지키는 규칙이 셋 있습니다. 덕분에 여기 나오는 어떤 말도 짐작할 필요가 없습니다.

- **저희끼리만 쓰는 은어를 만들지 않습니다.** 어떤 생각에 널리 쓰이는 말이 이미 있으면 그 말을
  씁니다. 이 라이브러리가 새로 만든 것만 여기에서 정의합니다.
- **영어 용어는 각 장에서 처음 나올 때 괄호로 원문을 함께 적습니다** — 뷰(view)처럼. 영어로 개념을
  익힌 분은 원래 이름을 찾을 수 있고, 그렇지 않은 분은 번역되지 않은 낱말을 마주치지 않습니다.
- **줄임말은 처음 나올 때 풀어 씁니다.** 예를 들어 PAL은 플랫폼 추상화 계층(Platform Abstraction
  Layer, PAL)으로 적습니다. 모든 줄임말은 아래 표에도 들어 있습니다.

| 용어 | 여기서의 뜻 |
|---|---|
| **owned** | 파괴할 책임이 여러분에게 있습니다. `_create`에서 와서 `_destroy`로 가며, 정확히 한 번입니다. |
| **borrowed** | 다른 누군가가 소유한 메모리를 가리킵니다. 절대 파괴하지 않습니다. 소유자가 살아 있는 동안에만 유효합니다. |
| **view** | borrowed 포인터 + 길이 쌍, 예를 들어 `proven_u8str_view_t`. 복사 가능하고, 소유하지 않으며, 할당하지 않습니다. |
| **allocator** | 네 가지를 담은 값: 컨텍스트 포인터 하나와 함수 포인터 셋(alloc, realloc, free). 할당할 수 있는 모든 것에 값으로 전달됩니다. |
| **arena** | 하나의 블록 안에서 포인터를 밀어 가며 메모리를 나눠 주는 allocator. 개별 free는 아무 일도 하지 않고, arena 전체를 한 번에 reset하거나 파괴합니다. 빠르며, "수명이 같은 작은 것 여럿"에 딱 맞습니다. |
| **pool** | 고정 크기 하나짜리 객체를 여럿 다루는 allocator로, free 리스트를 두어 해제가 실제로 슬롯을 재활용합니다. |
| **trait(트레잇)** | 인터페이스로 쓰이는 함수 포인터 struct — 가상 함수 테이블에 대한 C의 답입니다. `proven_allocator_t`, `proven_writer_t`, `proven_rng_t`가 트레잇입니다. C 키워드가 아니라 빌려 온 용어입니다. |
| **PAL** | 플랫폼 추상화 계층(platform abstraction layer): 실제 시스템 호출을 하는 `platform/` 아래의 코드. OS에 의존하는 유일한 부분입니다. |
| **freestanding** | 운영체제도 libc도 없는 빌드 — 베어메탈입니다. `PROVEN_FREESTANDING`으로 선택합니다. |
| **failure atomicity(실패 원자성)** | 연산이 실패하면 아무것도 바꾸지 않습니다. 실패한 grow는 기존 데이터를 온전하고 유효하게 남겨 둡니다. |
| **provenance** | 포인터가 어느 할당에서 왔는가. C의 최적화기는 서로 다른 할당에서 온 포인터가 절대 겹치지 않는다고 가정하며, 이를 어기는 것은 단지 놀라운 일이 아니라 미정의 동작입니다. 챕터 6에서 다룹니다. |
| **UB**(undefined behaviour, 미정의 동작) | "예측할 수 없는 출력"이 아닙니다 — 표준이 아무 요구도 하지 않으며, 최적화기는 그런 일이 결코 일어나지 않는다고 가정해도 됩니다. UB가 여러분의 `if`를 지워 버릴 수 있는 이유입니다. |
| **`[[nodiscard]]`** | C23 어트리뷰트. 반환값을 버리면 컴파일러가 에러를 냅니다. 에러를 놓쳐서는 안 되는 모든 함수에 붙어 있습니다. |
| **fixed-capacity(고정 용량)** | 성장하지 않습니다. 가득 차면 실패합니다. allocator를 받지 않습니다. |
| **growable(성장 가능)** | 가득 차면 재할당합니다. allocator를 받습니다. 이름에 항상 `_grow`가 붙습니다. |
| **CSPRNG** | 암호학적으로 안전한 의사난수 생성기: 앞선 출력을 본 뒤에도 공격자가 예측할 수 없는 출력. |
| **intrusive(침입형)** | 리스트의 링크가 따로 할당된 노드가 아니라 여러분의 struct *안에* 들어 있습니다. 원소마다 할당이 발생하지 않습니다. |
| **code unit(코드 유닛)** | 인코딩의 원소 하나: UTF-8에서는 한 바이트, UTF-16에서는 16비트 값. 문자가 아닙니다 — 한 문자가 여러 개를 차지할 수 있습니다. |
| **code point(코드 포인트)** | 유니코드에서 한 글자에 매겨진 번호입니다. 한 코드 포인트는 UTF-8에서 1~4바이트, UTF-16에서 코드 유닛 1~2개를 차지합니다. 둘 중 무엇을 세어도 글자 수가 되지 않는 이유입니다. |
| **API**(Application Programming Interface, 응용 프로그래밍 인터페이스) | 라이브러리가 다른 프로그램이 부르라고 내놓은 함수와 타입의 집합입니다. 이 라이브러리에서는 `include/proven/`에 선언된 모든 것입니다. |
| **hosted(호스티드)** | 밑에 운영체제와 C 표준 라이브러리가 있는 빌드입니다. *freestanding*의 반대입니다. |
| **heap(힙)** | `malloc`이 메모리를 나눠 주는 범용 메모리 영역입니다. `proven_heap_allocator()`가 이것을 쓰는 allocator입니다. |
| **slice(슬라이스)** | **쓸 수 있는** borrowed 포인터 + 길이 쌍입니다. 예를 들어 `proven_mem_mut_t`. 같은 생각의 읽기 전용 형태가 *view*입니다. |
| **result(결과 구조체)** | 에러 코드와 값을 함께 담은 작은 struct입니다. 예를 들어 `proven_result_u8str_t`. 옆에 있는 에러를 확인하기 전까지 값은 아무 뜻도 없습니다. |
| **panic(패닉)** | 실패를 돌려줄 호출자가 없을 때 택하는 의도적인 정지입니다. `proven_set_panic_handler()`로 그때 할 일을 고르며, 기본값은 프로그램을 멈춥니다. |
| **reserve(예약)** | 컨테이너의 용량을 **지금** 올려서 이후의 증가가 재할당하지 않게 하는 일입니다. 힙에서는 복사를, arena에서는 죽은 저장 공간을 아낍니다. |
| **dangling(허공을 가리키는)** | 이미 해제되었거나 옮겨진 메모리를 가리키는 포인터입니다. 그것을 쓰는 것은 미정의 동작이며, 여기서 흔한 원인은 재할당할 수 있는 호출을 사이에 두고 포인터를 붙들고 있는 것입니다. |
| **use-after-free(해제 후 사용)** | dangling 포인터로 읽거나 쓰는 일입니다. 아래의 새니타이저가 잡아냅니다. |
| **sanitizer(새니타이저)** | 실행 시 검사를 덧붙이는 컴파일러 모드입니다. **ASan**(AddressSanitizer)은 메모리 오류를, **UBSan**(UndefinedBehaviorSanitizer)은 미정의 동작을, **TSan**(ThreadSanitizer)은 데이터 경쟁을 찾습니다. `./nob asan`, `./nob ubsan`, `./nob tsan`. |
| **partial write / short read(부분 쓰기 / 짧은 읽기)** | 요청한 것보다 *적은* 바이트를 옮긴 한 번의 쓰기나 읽기입니다. 에러가 아니라 정상이며, 짧은 읽기를 입력의 끝으로 착각하는 것이 파일 뒤끝을 잃는 고전적인 방법입니다. |
| **EOF**(End Of File, 파일의 끝) | 더 읽을 입력이 없다는 뜻입니다. 0바이트 성공이 아니라 `PROVEN_ERR_EOF`로 보고되므로 "아직 아무것도 안 왔다"와 혼동될 수 없습니다. |
| **flush(비우기)** | 버퍼드 writer에 쌓인 바이트를 다음 단계로 밀어 보내는 일입니다. 이 라이브러리의 어떤 것도 종료 시에 대신 flush해 주지 않습니다. |
| **back-pressure(배압)** | 소비자가 따라오지 못해 생산자를 늦추는 일입니다. `proven_writer_write_partial()`이 그것을 알아채고 대응하게 해 주는 호출입니다. |
| **durability(지속성)** | 정전을 겪고도 데이터가 남는다는 보장입니다. 운영체제에 도달한 것만으로는 모자랍니다. `proven_fs_sync()`가 파일의 바이트를 저장 장치에 올리고, `proven_fs_sync_dir()`이 이름 바꾸기에 대해 같은 일을 합니다. |
| **atomic rename(원자적 이름 바꾸기)** | 완성된 임시 파일을 원래 이름 위로 rename해 파일을 교체하는 방식입니다. 읽는 쪽은 옛 파일 전체나 새 파일 전체를 보며, 반쯤 쓰인 혼합물은 보지 않습니다. |
| **advisory lock(권고 잠금)** | 마찬가지로 잠금을 요청하는 프로세스만 막는 잠금입니다(`proven_fs_lock()`). 접근 권한 통제가 아니라 협력하는 프로그램들 사이의 약속입니다. |
| **hard link(하드 링크)** | 같은 파일에 대한 두 번째 **이름**입니다. 원본이라는 것이 없고, 마지막 이름이 지워질 때까지 데이터가 삽니다. 같은 파일 시스템 안에서만 됩니다. |
| **symbolic link(심볼릭 링크)** | 경로를 담은 작은 파일입니다. 파일 시스템을 건너뛸 수 있고, 아무것도 가리키지 않을 수도 있습니다. 그때는 따라가기가 실패합니다. |
| **memory mapping(메모리 매핑)** | 파일 내용을 어떤 주소에 나타나게 해서 프로세서가 메모리처럼 읽게 하는 일입니다(`mmap.h`). **SHARED** 매핑의 쓰기는 파일로 돌아가고, **PRIVATE** 매핑은 *기록 시 복사*라서 쓰기가 이 프로세스에만 남습니다. |
| **copy-on-write(기록 시 복사)** | 누군가 쓰기 전까지 메모리를 공유하다가, 쓰는 쪽에게만 사적인 사본을 주는 방식입니다. `PROVEN_MMAP_PRIVATE`가 하는 일입니다. |
| **cursor(커서)** | 스캐너가 읽고 있는 텍스트에서의 현재 위치입니다(`proven_scan_t.cursor`). 스캔은 이것을 앞으로 밀고, `proven_scan_skip_*`은 의도적으로 옮깁니다. |
| **locale(로케일)** | 소수점이 `.`인지 `,`인지를 포함한, 지역 관습에 대한 시스템의 설정입니다. 이 라이브러리의 수 파싱은 **로케일에서 자유롭습니다**. 어떤 기계에서도 쉼표는 소수점이 아닙니다. |
| **entropy(엔트로피)** | 운영체제나 하드웨어에서 오는, 진짜로 예측할 수 없는 비트입니다. 생성기는 엔트로피로 *씨앗을 받고*, 시계나 계수기는 아무리 무작위처럼 보여도 엔트로피가 아닙니다. |
| **seed(씨앗)** | 생성기의 시작값입니다. 같은 씨앗은 같은 수열을 다시 냅니다. 재현 가능한 시험에는 꼭 필요하고, 키에는 치명적입니다. |
| **PRNG / CSPRNG** | 의사난수 생성기(Pseudo-Random Number Generator)는 씨앗에서 수열을 계산합니다. **암호학적으로 안전한**(Cryptographically Secure) 것은 앞선 출력을 본 공격자에게도 예측 불가능하다는 성질이 더 있습니다. |
| **HashDoS(해시 서비스 거부 공격)** | 충돌하도록 고른 키를 해시 테이블에 먹여 *O(1)* 조회를 *O(n²)*으로 만드는 공격입니다. `proven_map_create()`는 키가 있는 해시로 이를 막고, `proven_map_create_trusted()`는 내가 고른 키에 한해 그 방어를 포기합니다. |
| **open addressing(개방 주소법)** | map의 배치 방식입니다. 항목들이 평평한 버킷 배열 하나에 살고, 충돌하면 따로 할당된 노드 사슬을 따라가는 대신 다음 칸으로 옮겨 갑니다. |
| **tombstone(묘비)** | map에서 항목이 지워진 자리에 남기는 표시입니다. 조회가 그 자리를 지나 계속 탐색하게 해 줍니다. 묘비도 적재율에 셈되므로, 삭제가 잦으면 여전히 리해시가 일어납니다. |
| **rehash(리해시)** | 버킷 배열을 새 크기로 다시 만드는 일입니다. 앞서 `get_mut`이 돌려준 모든 포인터를 무효로 만들며, 그래서 포인터가 아니라 키를 붙들어야 합니다. |
| **checksum(검사합)** | 우연한 손상을 알아내는 짧은 값입니다 — `proven_crc32()`. 사고는 잡아내지만 변조는 결코 잡지 못합니다. |
| **digest / hash(다이제스트 / 해시)** | 데이터에서 계산한 고정 크기 값입니다. **SHA-256**은 변조를 드러내는 암호학적 다이제스트이고, **FNV-1a**와 **SipHash-2-4**는 테이블용 해시이며 이 중 키를 쓰는 것은 SipHash뿐입니다. |
| **hex / Base64 / Base64URL** | 바이트를 텍스트로 적는 방법들입니다. hex는 바이트당 두 글자, Base64는 3바이트를 `+ / =`를 쓰는 네 글자로 묶고, Base64URL은 `- _`를 쓰고 패딩이 없어 URL이나 파일 이름에 안전합니다. |
| **padding(패딩)** | 출력 길이를 4의 배수로 맞추려고 Base64가 붙이는 `=` 문자입니다. Base64URL은 붙이지 않습니다. |
| **BMP**(Basic Multilingual Plane, 기본 다국어 평면) | 유니코드의 첫 65,536개 코드 포인트입니다. 그 밖의 글자 — 이모지, 드문 한중일 한자 다수 — 는 UTF-16 코드 유닛 두 개가 필요합니다. |
| **NUL terminator(NUL 종결자)** | C 문자열의 끝을 표시하는 0 바이트입니다. *view*에는 이것이 없으며, 그래서 대신 길이를 지니고 다닙니다. |
| **shortest round trip(최단 왕복 표기)** | 다시 읽었을 때 정확히 같은 부동소수점 값이 되는 가장 짧은 자릿수로 찍는 것입니다. `PROVEN_FLOAT_FORMAT_MODE_SHORTEST`가 이것을 요청하며, 직렬화기가 원하는 성질입니다. |
| **dispatch macro(디스패치 매크로)** | 인자의 타입에서 함수를 골라 주는, C11 `_Generic` 위에 만든 매크로입니다 — `PROVEN_ARG(x)`와 `PROVEN_SCAN_ARG(&x)`. 이름 있는 생성자들 중에서 고를 뿐, 그 자신이 생성자는 아닙니다. |
| **identity constructor(항등 생성자)** | `proven_arg_identity()` / `proven_scan_arg_identity()`. 이미 만들어진 인자를 받아 그대로 통과시켜, 매크로로 굴러가는 코드가 그것을 받아들일 수 있게 합니다. |
| **scratch(임시 작업용) allocator** | 결과를 소유하는 allocator와 따로, 임시 작업 메모리만을 위해 넘기는 allocator입니다. 예를 들어 `proven_map_set_with_scratch()`의 `scratch` 매개변수. |
| **stackless coroutine(스택 없는 코루틴)** | 자기 스택 없이 멈췄다 이어 갈 수 있는 함수입니다. 상태가 여러분이 들고 있는 struct 안에 삽니다. `coro.h`는 이것을 switch로 구현하므로 스레드도 할당도 들지 않습니다. |
| **bounded queue(상한 있는 큐)** | 용량이 정해져 있어 가득 차면 늘어나는 대신 거절하는 큐입니다. job 시스템이 이것을 쓰므로, 일꾼보다 빠른 생산자는 메모리를 소진하는 대신 거절을 듣습니다. |
| **monotonic clock(단조 시계)** | 앞으로만 가는 시계로, 무언가에 걸린 시간을 재는 데 씁니다. 시스템 시각이 교정될 때 뛸 수 있는 벽시계(wall clock)와 다릅니다. 벽시계로 소요 시간을 재면 음수가 나오는 일이 그래서 생깁니다. |

---

## 14. 부록 C: 공개 헤더 맵

### 찾는 방법

공개 헤더는 35개이고 우산 헤더가 하나 있습니다. `#include "proven.h"`는 전부를 끌어오며, 이 매뉴얼의
예제들이 하는 방식입니다. 개별 헤더를 include하는 것은 컴파일 시간이 신경 쓰이거나 의존 관계를 파일에
드러내고 싶을 때 씁니다.

이 표가 파일 이름만으로는 알 수 없는 두 가지를 알려줍니다.

- **어느 챕터가 그것을 문서화하는가.** 모든 헤더에는 그것을 설명하는 챕터가 정확히 하나 있고, 빌드는
  모든 공개 함수가 `manual/` 어딘가에 이름을 올리도록 강제합니다 — 그러니 어떤 심벌이 기대한 챕터에
  없더라도 매뉴얼 어딘가에는 있고, 이 맵이 그 위치를 알려줍니다.
- **freestanding 빌드에서 살아남는가.** 챕터 5에 배정된 헤더들이 hosted 쪽입니다. 파일시스템, 표준
  스트림, 시계, 가상 메모리 또는 스레드가 필요합니다. 그 밖의 모든 것은 운영체제 없이 컴파일됩니다.
  모듈별 권위 있는 표는 [freestanding 가이드](manual-freestanding-ko.md)에 있습니다.

| 헤더 | 주요 용도 | 챕터 |
|---|---|---|
| `proven.h` | 우산 include | 이 파일 |
| `types.h` | 고정 폭 별칭, 검사된 산술, 에러 enum | 챕터 1 |
| `error.h` | 에러 술어(predicate) 헬퍼 | 챕터 1 |
| `memory.h` | 바이트 view, 슬라이싱, 범위 검사, memcmp | 챕터 1 |
| `align.h` | 정렬 상수와 align-up 헬퍼 | 챕터 1 |
| `version.h` | 버전 매크로 | 챕터 1 |
| `panic.h` | 등록 가능한 panic 핸들러 | 챕터 1 |
| `config.h` | 컴파일 타임 기능 토글 (`PROVEN_FREESTANDING`, `PROVEN_FMT_NO_FLOAT`, `PROVEN_NO_U16STR` 등) | 챕터 1, 6 |
| `allocator.h` | Allocator 트레잇 | 챕터 2 |
| `heap.h` | PAL 기반 heap allocator | 챕터 2 |
| `alloc_check.h` | 자기 블록을 아는 할당자 래퍼: 남의 블록 해제, 이중 해제, 잘못된 realloc을 그 호출에서 잡는다(테스트와 디버깅용; `PROVEN_ALLOC_CHECK` 없으면 꺼짐) | 챕터 2 |
| `arena.h` | Bump allocator | 챕터 2 |
| `pool.h` | 고정 크기 recycler allocator | 챕터 2 |
| `buffer.h` | 고정 용량 byte buffer | 챕터 2 |
| `u8str.h` | Owned U8 문자열과 빌려 쓰는(borrowed) U8 view | 챕터 3 |
| `u16str.h` | Owned U16 문자열과 borrowed U16 view | 챕터 3 |
| `utf.h` | 엄격한 UTF-8 <-> UTF-16 변환: 재기, 변환, 조각 단위 변환, 늘리기 | 챕터 3 |
| `unicode.h` | 유니코드 문자 데이터베이스에 따른, ASCII 밖의 대소문자와 문자 분류 | 챕터 3 |
| `fmt.h` | 구조적 formatter와 format 인자 | 챕터 3 |
| `scan.h` | 구조적 scanner와 타입 있는 scan 목적지 | 챕터 3 |
| `float_parse.h` | 로케일 없는 십진수·16진수 → `double`/`float` 파서 (`proven_strtod`, `proven_parse_double_ascii`) | 챕터 8 |
| `float_format.h` | `double`/`float` → 십진수 formatter (고정 `%f`/`%e`, shortest) | 챕터 8 |
| `float_ops.h` | 모든 타깃에서 같은 비트를 내는 binary64·binary32 연산: `add`/`sub`/`mul`/`div`/`fma`, 비교, `sqrt`, `floor`/`ceil`/`trunc`/`round`/`rint`, `fmod`, `frexp`/`ldexp`, 정수·binary32 변환, 분류; 명령 또는 정수 구현, FPU 없이도 | 챕터 8 |
| `float_math.h` | binary64·binary32 `exp`, `exp2`, `exp10`, `expm1`, `log`, `log2`, `log10`, `log1p`, `pow`, `cbrt`, `hypot`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `atan2`, `sinh`, `cosh`, `tanh`, `asinh`, `acosh`, `atanh`, `erf`, `erfc`, `tgamma`, `lgamma`, `sinpi`, `cospi`, `tanpi`, `rsqrt`, `pown`, `rootn`, `compoundn`, 올바른 반올림: 모든 타깃에서 같은 비트 | 챕터 8 |
| `complex.h` | 두 값의 쌍인 복소수, binary64·binary32: 사칙연산, `abs`, `arg`, `exp`, `log`, `pow`, `sqrt`, 삼각함수와 쌍곡선함수, 그 역함수, Annex G의 분지 절단과 특수값; 모든 타깃에서 같은 비트 | 챕터 8 |
| `calendar.h` | 달력: 하루가 열여섯 달력에서 갖는 날짜와 그 반대 | 챕터 18 |
| `locale.h`, `locale_ready.h` | 숫자·돈·날짜·시각을 지역마다 쓰는 방식을, 넘겨주는 객체로 | 챕터 19 |
| `float_config.h` | Float 엔진 튜닝 (`PROVEN_FLOAT_BIGINT_LIMBS`, 정밀도 상한) | 챕터 6, 8 |
| `array.h` | 제네릭 growable 벡터 | 챕터 4 |
| `list.h` | 침입형(intrusive) 이중 연결 리스트 | 챕터 4 |
| `ring.h` | 고정 용량 FIFO ring | 챕터 4 |
| `map.h` | Open-addressing map | 챕터 4 |
| `algorithm.h` | Array 정렬·검색 헬퍼 | 챕터 4 |
| `hash.h` | FNV-1a, SipHash-2-4, CRC-32, 용도별 | 챕터 4 |
| `sha2.h` | SHA-256, SHA-384, SHA-512(proven_crypto, v0.113.0부터; 그전에는 `hash.h`) | 챕터 4 |
| `hmac.h` | SHA-2 계열(오래된 형식을 위해 SHA-1도) 위의 HMAC, HKDF, PBKDF2 | 챕터 4, 13 |
| `deflate.h` | DEFLATE 압축과 풀기, 그대로 또는 zlib·gzip으로. 스트리밍이며 출력은 호출자가 한정한다 | 챕터 16 |
| `zstd.h` | Zstandard 풀기와 압축(레벨 열아홉, 사전, 먼 거리 일치). 스트리밍이며 출력과 창은 호출자가 한정한다 | 챕터 16 |
| `brotli.h` | Brotli 풀기. 스트리밍이며 출력과 창은 호출자가 한정한다. `PROVEN_NO_BROTLI`로 뺄 수 있다 | 챕터 16 |
| `hash_legacy.h` | SHA-1과 MD5, 그것을 못 박은 형식용 | 챕터 4 |
| `encode.h` | Hex와 Base64 (표준 + URL-safe), 바이트↔텍스트 | 챕터 4 |
| `fs.h` | 파일, 디렉터리, 메타데이터, 링크, 락, read-all, 트리 순회 | 챕터 5 |
| `stream.h` | 버퍼드 writer·읽기 스트림(reader)와 line reader — 그리고 `sysio.h`를 통해 표준 스트림 (hosted 전용) | 챕터 5 |
| `net.h` | 주소, TCP, UDP, 유닉스 도메인 스트림, 기한, 준비 상태, 전송 (hosted 전용) | 챕터 9 |
| `url.h` | URL 파싱, 퍼센트 코딩, 루트 안에 머물도록 해소한 요청 경로 | 챕터 10 |
| `http.h` | HTTP/1.1 코덱: 헤드 파서, 본문 프레이밍과 디코더, 쓰기 함수, 날짜, 범위, multipart 본문, 콘텐츠 코딩 헤더 | 챕터 10 |
| `hpack.h` | HPACK, HTTP/2의 헤더 압축: 인코더와 디코더와 그 테이블. 한도는 호출자가 정한다 | 챕터 17 |
| `h2.h` | HTTP/2 프레임, 종류별 규칙, 헤더 목록을 요청이나 응답으로 만드는 검사, 그리고 바이트를 받고 바이트를 돌려주는, 스트림과 흐름 제어를 가진 연결: 소켓 없는 프로토콜이다. (소켓은 `http_event.h`다.) | 챕터 17 |
| `http_auth.h` | Basic과 Digest 인증 값 | 챕터 10 |
| `http_cookie.h` | 호스트 전용 쿠키 보관함 | 챕터 10 |
| `sse.h` | 서버 전송 이벤트 파서 | 챕터 10 |
| `http_client.h` | HTTP/1.1 클라이언트: 리다이렉트, 인증 요구, 쿠키, 프록시, 연결 재사용, 요청하면 gzip·zstd·br 응답을 풀어 준다. 요청한 것은 HTTP/3로 (호스티드 전용) | 챕터 11, 16, 17 |
| `http_server.h` | HTTP/1.1 서버: 핸들러와 한도가 있는 루프, 스레드 하나 또는 job system. 핸들러가 요청하면 응답을 압축한다 (호스티드 전용) | 챕터 11, 16 |
| `ws.h` | WebSocket 코덱: 핸드셰이크 값과 확인, 프레임, 메시지 디코더, 압축 확장의 핸드셰이크와 프레임 비트 | 챕터 12 |
| `ws_conn.h` | 전송 위의 WebSocket 연결, 클라이언트와 서버. 요청하면 메시지를 압축한다 (호스티드 전용) | 챕터 12 |
| `cert.h` | X.509 인증서: 엄격한 읽기, 호스트 이름 대조, PEM, 신뢰 앵커 저장소, 체인 검증. 시스템 루트 읽기만 호스티드 전용. | 챕터 13 |
| `sign.h` | PEM, DER, 부품에서 만드는 개인 키(RSA, P-256, P-384), 다이제스트 서명(PKCS #1 v1.5, PSS, 결정적 ECDSA)과 검증 | 챕터 13 |
| `der.h` | 엄격한 DER 읽개, 그리고 길이를 고쳐 쓰고 SET OF를 정렬하는 쓰개 | 챕터 13 |
| `aes.h` | 암호화된 키 파일을 읽기 위한 AES-CBC(128, 192, 256)와 PKCS #7 패딩; AES-256-CTR 난수 생성기 `proven_aes_rng_t` | 챕터 13, 5 |
| `tls.h` | TLS 1.3과 줄인 TLS 1.2, 클라이언트와 서버: 설정, I/O 없는 엔진, 그리고 (호스티드 전용) 전송 래퍼와 HTTP 랩 | 챕터 14 |
| `loop.h` | 이벤트 루프: 소켓 준비 상태, 타이머, 다른 스레드가 게시한 일, 함께 쓰는 임시 작업용 버퍼 (호스티드 전용) | 챕터 15 |
| `stop.h` | 그만두라는 요청(Ctrl-C, SIGTERM, 닫힌 콘솔)을 루프의 스레드에서 부르는 함수로 | 챕터 15 |
| `http_event.h` | 루프 위에서 이벤트로 구동되는 HTTP 서버 - HTTP/1.1, 그리고 요청하면 그 옆에 HTTP/2와 HTTP/3: 콜백, backpressure가 있는 조각 응답, 선택적 TLS, 요청하면 응답을 압축한다 (호스티드 전용) | 챕터 15, 16, 17 |
| `ws_event.h` | 이벤트 구동 서버 위의 WebSocket: 조각으로 오는 메시지, 거절되고 재개되는 보내기, 생존 확인과 close 처리, 요청하면 메시지 압축 (호스티드 전용) | 챕터 15, 12 |
| `http_event_client.h` | 루프 위에서 이벤트로 구동되는 HTTP 클라이언트: 한 스레드에서 동시에 진행되는 여러 요청. 요청하면 HTTP/2 - 오리진마다 간직하는 연결 하나에서 - 그리고 요청한 것은 HTTP/3. HTTP/1.1 연결은 다음 요청을 위해 간직한다. 좁다 - 리다이렉트와 이름 해석 없음. 요청하면 gzip·zstd·br 응답을 풀어 준다 (호스티드 전용) | 챕터 15, 16, 17 |
| `sysio.h` | 표준 스트림을 writer/reader로, stdin 줄 입력, 버퍼드 출력, 출력, 파싱, 환경변수 접근 | 챕터 5 |
| `random.h` | 용도별 난수: xoshiro256** (재현 가능), ChaCha20 (암호학적), OS CSPRNG, 무편향 range/shuffle 헬퍼. 생성기는 freestanding에서 동작하고 OS 소스만 hosted. | 챕터 5 |
| `mmap.h` | 메모리 매핑 파일 영역 | 챕터 5 |
| `time.h` | 타임스탬프, datetime, sleep, datetime 형식화 | 챕터 5 |
| `coro.h` | 스택리스 코루틴 매크로 | 챕터 6 |
| `job.h` | Bounded worker-thread job system | 챕터 6 |
| `thread.h` | 스레드, 뮤텍스, 조건 변수, once | 챕터 6 |
| `alias_xcv.h` | 선택적 짧은 alias 계층과 생성된 철자 맵 | 챕터 6, 7 |

## 15. 부록 D: libc 대응표

이미 C를 쓰고 있다면 이것이 가장 빠른 입구입니다. 각 행은 그 맞바꿈을 설명하는 챕터로
연결됩니다.

| 원래 쓰던 것 | 대신 쓸 것 | 무엇이 다른가 |
|---|---|---|
| `malloc` / `free` | `proven_heap_allocator()` + `_create` / `_destroy` | allocator가 파라미터라서, 같은 코드가 arena나 pool 위에서도 돌아갑니다. [챕터 2](manual-02-allocation-ko.md) |
| `strcpy`, `strcat` | `proven_u8str_append`, `_append_grow` | 크기를 알고 있으므로, 오버런을 저지르는 대신 거부합니다. [챕터 3](manual-03-strings-text-ko.md) |
| `strlen` | `view.size` | 길이가 이미 거기 있습니다. 아무것도 스캔하지 않습니다. [챕터 3](manual-03-strings-text-ko.md) |
| 동등 비교용 `strcmp` | `proven_u8str_view_eq` | 중간에 NUL이 박힌 텍스트에서도 동작하고, 끝을 넘어가지 않습니다. [챕터 3](manual-03-strings-text-ko.md) |
| `strstr` | `proven_u8str_view_find` | 인덱스 또는 `PROVEN_INDEX_NOT_FOUND`를 반환하며, 탐색이 단순 무식하지 않습니다. [챕터 3](manual-03-strings-text-ko.md) |
| `strtok` | `proven_u8str_view_split`, `_split_next` | 입력을 가리키는 view를 돌려주므로 입력에 아무것도 쓰지 않고, 두 분할을 동시에 진행할 수 있습니다. [챕터 3](manual-03-strings-text-ko.md) |
| `printf` | `proven_println("{}", PROVEN_ARG(x))` | 타입이 포맷 문자열이 아니라 인자에서 옵니다. [챕터 8](manual-08-fmt-scan-ko.md) |
| `sprintf` | `proven_u8str_append_fmt` | 크기가 정해진 목적지에 쓰고, 그것을 넘기기를 거부합니다. [챕터 8](manual-08-fmt-scan-ko.md) |
| `sscanf` | `proven_scan_*`, `proven_scan_fmt` | 어느 필드가 실패했고 커서가 어디서 멈췄는지 알려 줍니다. [챕터 8](manual-08-fmt-scan-ko.md) |
| `memchr`, `strspn`, `strcspn`, `strpbrk` | `proven_mem_find_byte`, `proven_mem_span`, `_span_not`, `_find_any` (`bytes.h`) | 뷰 위에서, 끝을 넘지 않습니다. 바이트 집합은 문자열이 아니라 값입니다. [챕터 3](manual-03-strings-text-ko.md) |
| `isalpha`, `isdigit`, `toupper` ... | `proven_ascii_is_alpha`, `_is_digit`, `proven_ascii_upper` ... (`bytes.h`) | 로케일이 없고, 0x80부터의 바이트는 어느 분류에도 들지 않습니다. [챕터 3](manual-03-strings-text-ko.md) |
| `towupper`, `iswalpha`, `wcscasecmp` ... | `proven_cp_to_upper`, `proven_cp_is_alphabetic`, `proven_u8str_view_eq_fold` ... (`unicode.h`) | 프로세스의 로케일이 아니라 유니코드 문자 데이터베이스를 따른다. [3장](manual-03-strings-text-ko.md) |
| `strtol`, `strtoull` | `proven_u8str_view_parse_i64`, `_u64` | 2-36 아무 진법, 공백을 건너뛰지 않고, 넘치면 오류입니다. [챕터 3](manual-03-strings-text-ko.md) |
| `strerror` | `proven_err_name`, `proven_err_message` | `proven_err_t`용, 정적 글. [챕터 1](manual-01-foundation-ko.md) |
| `stdc_count_ones`, `stdc_bit_ceil` ..., `htonl` | `proven_bit_count_ones_u32`, `proven_bit_ceil_u32` ..., `proven_store_u32_be` (`bit.h`) | 0을 포함해 모든 입력에 정의됩니다. [챕터 4](manual-04-containers-algorithms-ko.md) |
| `strtod` | `proven_parse_f64_ascii` | 올바르게 반올림하고, 로케일에 영향받지 않으며, `errno`를 쓰지 않습니다. [챕터 8](manual-08-fmt-scan-ko.md) |
| `sqrt`, `floor`, `fmod`, `fma`, `+ - * /` | `proven_float_sqrt`, `_floor`, `_fmod`, `_fma`, `_add` ... (`float_ops.h`) | FPU가 있든 없든, 어떤 타깃과 컴파일러 플래그에서든 같은 비트를 냅니다. [챕터 8](manual-08-fmt-scan-ko.md) |
| `remainder`, `nextafter`, `modf`, `ilogb`, `fdim`, `llround` ... | `proven_float_remainder`, `_nextafter`, `_modf`, `_ilogb`, `_fdim`, `_round_to_i64` ... (`float_ops.h`) | 정확하고 어디서나 같은 비트이며, 범위 밖 정수는 오류입니다. [챕터 8](manual-08-fmt-scan-ko.md) |
| `setlocale`, `strftime`, `localeconv` | `proven_locale_t`와 `proven_locale_date`, `_money`, ... (`locale.h`) | 호출에 넘기는 객체이며 여럿을 동시에 쓴다. [19장](manual-19-locales-ko.md) |
| `setlocale`, `localeconv`(수에 대해) | `proven_numfmt_t`와 `proven_numfmt_f64`, `_parse_f64` ... (`numfmt.h`) | 표기는 프로세스 상태가 아니라 호출 하나에 넘기는 값입니다. [챕터 8](manual-08-fmt-scan-ko.md) |
| `fesetround`, `fetestexcept` | `proven_float_env_t`와 `proven_float_env_add` ... (`float_env.h`) | 방향과 플래그는 프로세서의 상태가 아니라 넘기는 값입니다. [챕터 8](manual-08-fmt-scan-ko.md) |
| `exp`, `exp2`, `exp10`, `expm1`, `log`, `log2`, `log10`, `log1p`, `pow`, `cbrt`, `hypot`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `atan2`, `sinh`, `cosh`, `tanh`, `asinh`, `acosh`, `atanh`, `erf`, `erfc`, `tgamma`, `lgamma`, `sinpi`, `cospi`, `tanpi`, `rsqrt`, `pown`, `rootn`, `compoundn` | `proven_float_exp` ... (`float_math.h`), `float`에는 `proven_float32_*` | 올바르게 반올림하므로 모든 빌드가 같은 비트를 내며, `errno`를 쓰지 않습니다. [챕터 8](manual-08-fmt-scan-ko.md) |
| `<complex.h>`: `cexp`, `clog`, `csqrt`, `cpow`, ... | `proven_complex_t`와 `proven_complex_exp` ... (`complex.h`), `float`에는 `proven_complex32_*` | 두 부분의 구조체로, 모든 컴파일러(MSVC 포함)에서 같고 모든 타깃에서 같은 비트를 냅니다. [챕터 8](manual-08-fmt-scan-ko.md) |
| `fopen` / `fread` / `fclose` | `proven_fs_open`, `_read`, `_close`, 또는 `proven_fs_read_all_u8str` | 명시적인 에러, 숨은 버퍼링 없음, 파일 전체를 한 번의 호출로. [챕터 5](manual-05-hosted-services-ko.md) |
| `fgets` | `proven_sysio_read_line`, `proven_reader_read_line` | 버퍼를 정확히 꽉 채우는 줄도 잃어버리지 않고 반환합니다. [챕터 5](manual-05-hosted-services-ko.md) |
| `qsort` | `proven_array_sort` | introsort입니다: 퀵소트의 최악 경우가 아니라 *O(n log n)* 보장. [챕터 4](manual-04-containers-algorithms-ko.md) |
| `bsearch` | `proven_array_binary_search` | 같은 모양, 같은 비교자 계약. [챕터 4](manual-04-containers-algorithms-ko.md) |
| `rand` | `proven_xoshiro256ss_*` 또는 `proven_random_bytes` | 재현 가능하고 빠르거나, 예측 불가능하고 안전하거나 — 여러분이 의도적으로 고릅니다. [챕터 5](manual-05-hosted-services-ko.md) |
| `tmpfile`, `tmpnam` | `proven_fs_temp_unnamed`, `proven_fs_temp_create`, `proven_fs_temp_dir` | 이름과 파일을 한 번에 만들고, 남길 수도 있다. [5장](manual-05-hosted-services-ko.md) |
| `signal` (SIGINT, SIGTERM) | `proven_stop_watch_create` (`stop.h`) | 처리기가 아니라 루프의 스레드에서 부르는 함수이며, 없애면 되돌려진다. [15장](manual-15-event-loop-ko.md) |
| `<threads.h>`: `thrd_create`, `mtx_lock`, `cnd_wait`, `call_once` | `proven_thread_create`, `proven_mutex_lock`, `proven_cond_wait`, `proven_once` (`thread.h`) | 모든 hosted 타깃에서 같고, 할당이 없고, detach가 없다. 원자 연산과 `thread_local`은 C의 것을 쓴다. [6장](manual-06-execution-and-platform-ko.md) |
| `time` / `clock` | `proven_time_now`, `proven_time_monotonic_now`, `proven_time_process_cpu`, `proven_time_breakdown` | 나노초 단위이고, 벽시계와 단조 시계가 서로 다른 두 호출입니다. [챕터 5](manual-05-hosted-services-ko.md) |
| `mktime` / `timegm` / `strptime` | `proven_time_from_datetime`, `proven_time_rfc3339_parse` | 범위를 벗어난 필드는 넘기지 않고 거부한다. UTC나 적힌 오프셋을 쓰며 프로세스의 시간대를 쓰지 않는다. |
| `socket` / `connect` / `send` / `recv` / `poll` | `proven_net_connect`, `_read`, `_write_all`, `proven_net_poll` | 기다리는 모든 호출이 기한을 받고, 거절·리셋·입력의 끝이 서로 다른 답입니다. [챕터 9](manual-09-networking-ko.md) |
| `assert` | `proven_panic` + panic 훅 | freestanding 빌드에서도 동작하고, 교체할 수 있습니다. [챕터 1](manual-01-foundation-ko.md) |

---

## 16. 다음에 읽을 것

각 장이 그 앞의 장들만 필요로 하도록 순서를 잡았습니다.

| 파트 | 읽을 것 | 무엇을 위해 |
|---|---|---|
| **I** | 이 장 | 계약과 어휘 |
| **II** | [1](manual-01-foundation-ko.md) → [2](manual-02-allocation-ko.md) → [3](manual-03-strings-text-ko.md) | 에러, 메모리, 텍스트: 모든 프로그램이 쓰는 것 |
| **III** | [4](manual-04-containers-algorithms-ko.md) → [16](manual-16-compression-ko.md) | 배열, 맵, 리스트, 링, 정렬, 해싱, 인코딩. 그다음 압축 |
| **IV** | [8](manual-08-fmt-scan-ko.md) | 챕터 3이 소개한 뒤의, 형식화와 파싱 전체 |
| **V** | [5](manual-05-hosted-services-ko.md) → [9](manual-09-networking-ko.md) → [10](manual-10-http-ko.md) → [11](manual-11-http-client-server-ko.md) → [12](manual-12-websocket-ko.md) → [13](manual-13-certificates-ko.md) → [14](manual-14-tls-ko.md) → [15](manual-15-event-loop-ko.md) → [17](manual-17-http2-ko.md) → [18](manual-18-calendars-ko.md) → [19](manual-19-locales-ko.md) | 파일, 스트림, 표준 I/O, 시간, 난수, 매핑. 그다음 소켓. 그다음 URL과 HTTP. 그다음 클라이언트와 서버. 그다음 WebSocket. 그다음 인증서. 그다음 TLS. 그다음 이벤트 루프. 그다음 HTTP/2와 HTTP/3 |
| **VI** | [6](manual-06-execution-and-platform-ko.md) → [freestanding](manual-freestanding-ko.md) | 코루틴, job, 스레드 안전성, 베어메탈, 크로스 빌드 |
| **부록** | [A: alias 인덱스](manual-07-alias-xcv-index-ko.md), 위의 B와 D | 찾아보기 |

숙련된 C 프로그래머이고 시간이 없다면, 위의 §15를 읽고, 그다음
[챕터 1](manual-01-foundation-ko.md)을 읽고, 그다음 필요한 것을 다루는 챕터를 읽으세요. 더
초심자라면 파트 I과 II를 순서대로 읽으세요 — 짧고, 뒤의 모든 것이 그것을 전제로 합니다.
