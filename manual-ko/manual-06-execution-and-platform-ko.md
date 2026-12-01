# 6장: 실행, 별칭, PAL, Freestanding, 크로스 빌드

**6부 — 더 나아가기. 선행 조건: 2–5부.**
**이 장을 마치면** 메모리 모델에 놀라는 일 없이 둘 이상의 스레드에서 작업을 실행할 수 있고,
루프처럼 읽히는 상태 기계를 작성할 수 있으며, 운영체제가 없는 대상용으로 빌드할 수 있다.

이 장은 `coro.h`, `job.h`, `thread.h`, `alias_xcv.h`, 스레드 안전성과 포인터 프로버넌스, PAL
계약, 프리스탠딩(freestanding) 모드, 플랫폼 빌드 관련 사항을 다룬다. 이것은 이 매뉴얼에서 가장 어려운
내용이며, 의도적으로 맨 마지막에 놓았다 — 1–5부의 어떤 것도 여기에 의존하지 않는다.

## 목차

1. [스택리스 코루틴](#1-스택리스-코루틴)
2. [Job system](#2-job-시스템)
3. [스레드, allocator, 포인터 프로버넌스](#3-스레드-allocator-포인터-프로버넌스)
4. [별칭 계층](#4-별칭-계층)
5. [PAL 계약](#5-pal-계약)
6. [Freestanding 부분집합](#6-freestanding-부분집합)
7. [크로스 컴파일](#7-크로스-컴파일)
8. [예제와 오용 사례](#8-예제와-오용-사례)

## 1. 스택리스 코루틴

코루틴 매크로는 switch 안에서 `__LINE__` 라벨을 사용하여 스택리스 상태 기계를 구현한다. 코루틴 함수는 `proven_i32`를 반환해야 한다: `0`은 yield 또는 대기 중을 의미하고, `1`은 완료를 의미한다.

### 구조체

```text
typedef struct {
proven_i32 state;
} proven_coro_t;
```

### 매크로

| 매크로 | 의도 |
|---|---|
| `PROVEN_CORO_INIT(c)` | 첫 사용 전에 state를 0으로 설정한다. |
| `PROVEN_CORO_BEGIN(c)` | 코루틴 switch 블록을 시작한다. |
| `PROVEN_CORO_YIELD(c)` | 재개 지점을 저장하고 0을 반환한다. |
| `PROVEN_CORO_AWAIT(c, cond)` | `cond`가 참이 될 때까지 0을 반환하고, 참이 되면 계속 진행한다. `cond`는 처음을 포함해 들를 때마다 평가한다. |
| `PROVEN_CORO_END(c)` | 완료로 표시하고 1을 반환한다. |
| `PROVEN_CORO_IS_DONE(c)` | state가 -1인지 확인한다. |

### 어떻게 전개되는가 (그리고 유일하게 중요한 규칙 하나)

이 매크로들은 고전적인 Protothreads/Duff's-device 기법이다. `BEGIN`은
`switch (state)`를 열고, 각 `YIELD`/`AWAIT`는 `__LINE__`을 재개 라벨로 기록한 뒤
`return`하며, `END`는 switch를 닫는다. 개념적으로는 다음과 같다:

```text
proven_i32 f(Ctx *c) {
    switch (c->coro.state) {       /* PROVEN_CORO_BEGIN */
    case 0:
        /* ... code before the first yield ... */
        c->coro.state = 42; return 0; case 42:;   /* PROVEN_CORO_YIELD on line 42 */
        /* ... code after the yield ... */
    }
    c->coro.state = -1; return 1;  /* PROVEN_CORO_END */
}
```

함수는 각 yield 지점에서 **반환**되고, **맨 위에서 다시 진입**하여
재개 `case`로 곧장 점프한다. 그 결과로 기억해야 할 단 하나의 규칙:

> **지역(스택) 변수는 yield를 넘어 살아남지 못한다.** `YIELD`/`AWAIT`를 넘어
> 값이 유지되어야 하는 것은 코루틴 자신의 구조체 안에(또는 `static`으로)
> 있어야 한다. 지역 변수는 호출할 때마다 다시 생성되기 때문이다.

전개에서 따라 나오는 다른 제약들: 두 코루틴 매크로는 같은 소스 라인을 공유해서는
안 되고(`__LINE__`이 충돌한다), `YIELD`/`AWAIT`는 여러분 자신의 `switch` 안에
있으면 안 된다(잘못된 `case`에 착지하게 된다). 코루틴은 스택이 없으므로 자신이
호출하는 헬퍼 함수에서는 yield할 수 없다 — 오직 자기 본문에서만 가능하다.

#### 반례 — yield를 넘는 지역 변수

```text
static proven_i32 bad(Ctx *c) {
    PROVEN_CORO_BEGIN(&c->coro);
    int i = 0;                       /* WRONG: a local */
    while (i < 3) {
        i += 1;
        PROVEN_CORO_YIELD(&c->coro); /* on re-entry `i` is re-initialized to 0 */
    }
    PROVEN_CORO_END(&c->coro);       /* loop never ends: infinite yields */
}
/* RIGHT: put `i` in Ctx (like `value` in the Counter example below). */
```

예제(스케치: 코루틴은 함수 전체이므로 문장 조각으로는 보여줄 수 없다 —
이 형태를 컴파일한 버전은 [8절](#8-예제와-오용-사례)의 다루어진 예제,
`manual/examples/ex_06_coro.c`이다):

```text
typedef struct Counter {
proven_coro_t coro;
int value;
} Counter;

static proven_i32 counter_next(Counter *c) {
PROVEN_CORO_BEGIN(&c->coro);
c->value = 0;
while (c->value < 3) {
c->value += 1;
PROVEN_CORO_YIELD(&c->coro);
}
PROVEN_CORO_END(&c->coro);
}

Counter c = {0};
PROVEN_CORO_INIT(&c.coro);
while (!counter_next(&c)) {
use_value(c.value);
}
```

### 다른 코루틴을 기다리기

부모는 자식의 step 함수를 자기 `AWAIT`에 넣어 자식을 기다린다.

```text
PROVEN_CORO_BEGIN(&req->coro);
PROVEN_CORO_AWAIT(&req->coro, reader_step(&req->reader));
req->length = req->reader.length;
PROVEN_CORO_END(&req->coro);
```

부모를 한 번 부를 때마다 자식이 한 번 진행하고, 자식이 끝나는 바로 그 호출에서 부모도 이어 간다.
안전하게 쓰려면 규칙이 둘 있다.

- **진행시키는 쪽은 하나다.** 자식은 부모만 진행시킨다. 부르는 쪽도 자식을 진행시키면 입력 하나에
  두 번 나아간다.
- **끝난 상태는 들러붙는다.** `END` 뒤의 상태 -1은 어떤 `case`와도 맞지 않으므로, 그 뒤의 호출은
  본문을 건너뛰고 다시 1을 돌려준다. 그래서 끝난 부모를 다시 불러도 자식은 진행하지 않는다.

함정도 하나 있다. `AWAIT(PROVEN_CORO_IS_DONE(&child))`는 자식을 결코 진행시키지 않는다. 그 밖에
자식을 진행시키는 것이 없기 때문이다. 신호는 자식의 반환값이고, 결과가 0이어도 "끝났다"고 말한다.
실행되는 판은 아래의 [다루어진 예제](#다루어진-예제-다른-코루틴을-기다리는-코루틴)로, 바이트가 오는
대로 2바이트 길이를 읽는다.

## 2. Job 시스템
작업(job) 시스템은 워커 스레드와 경계가 있는 MPMC 방식 큐를 소유한다. 생산자는 `routine(arg)` 작업 항목을 제출한다. 워커는 시스템이 닫히고 비워질 때까지 큐에 들어온 작업을 실행한다.

### 구조체

```text
typedef struct {
void (*routine)(void *arg);
void *arg;
} proven_job_t;

typedef struct proven_job_sys proven_job_sys_t;
```

`proven_job_sys_t`는 불투명(opaque) 타입이다.

### 함수

| API | 의도 | 반환 |
|---|---|---|
| `proven_job_system_init(alloc, num_workers, max_queue_capacity, out_sys)` | job system을 할당하고 시작한다. 큐 용량은 2의 거듭제곱이어야 한다. | `proven_err_t`. |
| `proven_job_system_close(sys)` | 새 작업 수락을 중단한다. | void. |
| `proven_job_system_destroy(sys)` | 필요하면 닫고, 큐를 비우고, 워커를 join하고, 자원을 해제한다. | void. |
| `proven_job_submit(sys, routine, arg)` | 작업 하나를 제출한다. 다른 제출자와 스레드 안전하다. | 큐에 들어가면 true, 가득 차거나 닫혀 있으면 false. |
| `proven_job_execute_one(sys)` | 호출 스레드가 사용 가능한 작업 하나를 실행하게 한다. | 작업이 실행되었으면 true. |
| `proven_job_submit_ex(sys, routine, arg)` | 제출하되, 거절되면 이유를 말한다. | `PROVEN_OK`. 가득 차면 `PROVEN_ERR_AGAIN`(재시도하거나 거든다), 닫혔으면 `PROVEN_ERR_INVALID_STATE`(멈춘다). |
| `proven_job_group_init(&group)` | 작업 묶음을 세기 시작한다. | void. |
| `proven_job_group_submit(sys, &group, routine, arg)` | 그룹이 세는 작업을 제출한다. 거절된 작업은 세지 않는다. | `submit_ex`와 같다. |
| `proven_job_group_pending(&group)` | 그룹에서 아직 끝나지 않은 작업 수. | `proven_size_t`. |
| `proven_job_group_wait(sys, &group)` | 센 작업이 모두 실행되면 돌아온다. 기다리는 동안 호출자가 큐의 작업을 직접 실행한다. 작업이 쓴 내용은 돌아온 뒤에 보인다. | void. |

```c
/* Render 16 tiles on the pool and wait for all of them. render_tile is the
 * program's own job routine; the wait runs queued tiles itself while it waits. */
void render_tile(void *tile);
static int tiles[16];
proven_job_sys_t *pool = NULL;
if (proven_is_ok(proven_job_system_init(alloc, 4, 64, &pool))) {
    proven_job_group_t frame;
    proven_job_group_init(&frame);
    for (int i = 0; i < 16; ++i) {
        proven_err_t e = proven_job_group_submit(pool, &frame, render_tile, &tiles[i]);
        if (e == PROVEN_ERR_AGAIN) { (void)proven_job_execute_one(pool); --i; continue; }   /* full: help, retry */
        if (e != PROVEN_OK) break;                                                          /* closed */
    }
    proven_job_group_wait(pool, &frame);
    proven_println("{} tiles still pending", PROVEN_ARG(proven_job_group_pending(&frame)));
    proven_job_system_close(pool);
    if (proven_job_submit_ex(pool, render_tile, &tiles[0]) == PROVEN_ERR_INVALID_STATE) {
        proven_println("closed: no more work is taken");   /* not "full - try again" */
    }
    proven_job_system_destroy(pool);
}
```

중요한 제약:

- `proven_job_system_close()`는 제출자와 경쟁할 수 있다. close 전에 진입을 허가받은
  제출은 close가 반환되기 전에 작업을 commit하거나 `false`를 반환하며, 그 이후의
  제출은 거부된다.
- `proven_job_system_destroy()`는 여전히 `proven_job_submit()`을 호출하는 생산자 스레드와 경쟁(race)해서는 안 된다.
- close를 정지 신호로 사용하려면 close를 호출하고, 모든 생산자를 join한 뒤에만
  destroy해야 한다.
- 큐 시퀀스 카운터는 하나의 job-system 수명 동안 부호 있는 포인터 차이(signed pointer-difference) 범위를 넘어 랩(wrap)하지 않는다고 가정한다.

### 동시성 모델

큐는 `max_queue_capacity`개의 슬롯을 가진 고정 크기 링 버퍼이다(2의 거듭제곱이어야
하며, 그래서 슬롯 인덱스는 `seq & (capacity - 1)`이다). 생산자와 소비자는 큐 전체를
잠그지 않고 **원자적 시퀀스 카운터**로 협조한다:

- 생산자(`proven_job_submit`)는 다음 enqueue 위치를 원자적으로 확보한다. 확보가
  아직 소비되지 않은 가장 느린 슬롯을 덮어쓰게 되는 경우, 큐가 가득 찬 것이며 submit은
  용량이 생기기를 기다리거나 대기 중인 작업을 덮어쓰는 대신 `false`를 반환한다.
  워커 wake를 post하는 과정에서는 플랫폼 동기화에 잠시 진입할 수 있다.
- 소비자(워커 스레드, 또는 `proven_job_execute_one`을 통한 여러분 자신의 스레드)는
  다음 dequeue 위치를 원자적으로 확보하고, `routine`/`arg`를 읽고, 슬롯을
  재사용 가능으로 표시한 뒤, 확보 구간 바깥에서 routine을 실행한다.

유휴 워커는 계속 폴링하고 yield하는 대신 플랫폼 카운팅 세마포어에서 블록한다.
성공한 submit은 슬롯을 먼저 공개한 뒤 permit 하나를 post한다. 대기 중인 워커가
없어도 permit은 남으므로 빈 큐를 확인한 시점과 대기에 들어가는 시점 사이에서 wake가
유실되지 않는다. `close`는 먼저 새 진입을 막고 이미 허가된 submit이 끝나기를 기다린
다음, 워커마다 최종 permit 하나를 post한다. 외부
`proven_job_execute_one`이 워커보다 먼저 작업을 가져가면 남은 permit은 단지
stale 상태가 된다. 워커는 빈 큐를 다시 확인한 뒤 다시 대기하거나, close 뒤라면
종료한다.

submit과 execute가 MPMC-안전하므로, *여러* 스레드가 동시에 제출할 수 있고 *여러*
스레드가 동시에 소비할 수 있다. 라이브러리가 여러분을 위해 **하지 않는** 것: 그것은
*작업이 건드리는 데이터*를 동기화하지 않는다. 같은 변수를 쓰는 두 작업은 여전히
자체 잠금/원자 연산이 필요하다 — 큐는 인계(handoff)만 순서 짓고 작업 자체는 아니다.
그 작업이 사용하는 할당자(allocator)의 스레드 안전성, 할당을 공유할 때의 포인터 프로버넌스
위험, 그리고 락프리 도구 상자(CAS, ABA, 태그 포인터, hazard pointer, 에폭 기반 회수)에
대해서는 2장 §7 "Allocator 스레드 안전성과 프로버넌스"를 참조하라.

수명 주기 상태 기계(이 순서로 구동하라):

```
init  --->  running  --(close)-->  closed  --(destroy: drain + join)-->  freed
```

- `init`은 `num_workers`개의 OS 스레드와 슬롯 버퍼를 미리 예약한다.
- `close`는 플래그를 뒤집어 이후의 모든 `submit`이 `false`를 반환하게 한다. 이미
  허가된 submit은 close가 반환되기 전에 정리되며, 수락된 모든 작업은 여전히 실행된다.
- `destroy`는 필요하면 닫은 다음, **큐가 비고 모든 워커가 join될 때까지 호출
  스레드를 블록**한 뒤, 모든 것을 해제한다.

**메모리 가시성.** `destroy` 내부에서 워커가 join되는 것은 동기화 지점이다:
모든 작업의 모든 메모리 효과는 *`destroy`가 반환된 후* `destroy`를 호출한 스레드에
가시적이다. 따라서 결과를 수집하는 안전한 패턴은 "모두 submit → close → destroy →
결과 읽기"이다. 그 join *이전에* 다른 스레드에서 작업의 출력을 읽으려면 여러분
자신의 동기화가 필요하다.

#### 반례

```text
/* WRONG: capacity must be a power of two. */
proven_job_system_init(alloc, 4, 100, &sys);   /* 100 is not 2^n */

/* WRONG: reading a result before the join makes it visible. */
int total = 0;
(void)proven_job_submit(sys, accumulate, &total);
proven_println("total = {}", PROVEN_ARG(total));  /* data race: job may still be running */
/* RIGHT: */
proven_job_system_close(sys);
proven_job_system_destroy(sys);                   /* joins workers -> writes now visible */
proven_println("total = {}", PROVEN_ARG(total));

/* WRONG: ignoring the submit result drops work silently when the ring is full. */
proven_job_submit(sys, work, arg);   /* [[nodiscard]]: a false return means NOT queued */
```

예제(스케치인 이유는 job routine이 자체 함수여야 하기 때문이다. 공유 카운터가
실제로 필요로 하는 원자 연산을 포함한 컴파일된 버전은 [8절](#8-예제와-오용-사례)의
다루어진 예제, `manual/examples/ex_06_job.c`이다):

```text
static void increment(void *arg) {
int *p = arg;
*p += 1;
}

proven_job_sys_t *sys = NULL;
proven_err_t e = proven_job_system_init(alloc, 2, 64, &sys);
if (!proven_is_ok(e)) return e;

int value = 0;
if (!proven_job_submit(sys, increment, &value)) {
proven_job_system_close(sys);
proven_job_system_destroy(sys);
return PROVEN_ERR_BUSY;
}

proven_job_system_close(sys);
proven_job_system_destroy(sys);
```

routine이 전혀 보이지 않는, 수명 주기 그 자체는 평범한 문장 코드이다:

```c
proven_job_sys_t *sys = NULL;
proven_err_t e = proven_job_system_init(alloc, 2, 64, &sys);  /* capacity: power of two */
if (proven_is_ok(e)) {
    /* ... submit work here, from this thread or from producers you own ... */
    proven_job_system_close(sys);     /* every later submit now returns false */
    proven_job_system_destroy(sys);   /* drains the queue, joins the workers */
}
```

### 직접 만드는 스레드 (`thread.h`)

작업 시스템은 차례를 기다릴 수 있는 일을 위한 것이다. 스레드여야 하는 것도 있다. 자기 호출 안에서
기다리는 것, 프로그램만큼 오래 사는 것이 그렇다. C11에는 `<threads.h>`가 있지만 MinGW-w64와 macOS에는
없다. 그래서 프로그램들은 `<pthread.h>`를, 그리고 다시 `<windows.h>`를 포함한다. `thread.h`는 둘 위에
놓인 한 벌의 호출이다.

| | |
|---|---|
| `proven_thread_create(&t, options, fn, ctx)`, `proven_thread_join(&t)` | 모든 스레드를 한 번 join한다. 이미 돌고 있거나, join했거나, 부르는 자신이면 `INVALID_STATE`. 시스템이 주지 않는 스택이면 `OUT_OF_BOUNDS`. `NOMEM`. |
| `proven_thread_yield()`, `proven_thread_hardware_count()` | 다른 스레드에게 차례를 넘긴다. 동시에 몇 개가 도는가. |
| `proven_mutex_init`, `_lock`, `_try_lock`, `_unlock`, `_destroy` | 재귀적이지 않다. |
| `proven_cond_init`, `_wait`, `_wait_until`, `_signal`, `_broadcast`, `_destroy` | `_wait_until`은 `proven_time_monotonic_now`의 시각을 받으며, 그 시각이 되면 거짓이다. |
| `proven_once(&o, fn, ctx)` | 부른 이 가운데 하나가 실행하고, 끝나기 전에는 아무도 돌아오지 않는다. |

- **아무것도 할당하지 않고** 모든 것을 제자리에 담는다. 쓰는 동안 복사하거나 옮기지 않는다. 스레드의
  객체는 create부터 join까지 그 자리에 있어야 한다.
- **잘못 쓰면 오류가 아니라 panic이다.** 다른 스레드가 쥔 것을 풀기, 두 번 잠그기, 뮤텍스 없이
  기다리기. 오류 값을 받아도 할 수 있는 일이 없고, 무시하면 경쟁 상태가 된다. `NDEBUG`가 없는 빌드와
  hardened 빌드에서 찾아낸다.
- **detach는 없다.** 아무도 기다리지 않는 스레드는 자기가 쓰는 것들보다 오래 산다. 일을 작업 시스템에
  주거나, 객체를 간직했다가 join한다.
- **감싸지 않은 것:** 원자 연산은 C의 `<stdatomic.h>`, 스레드마다의 변수는 C의 `thread_local`이다.

틀림 - 한 번만 확인한다:

```text
proven_mutex_lock(&m);
if (!ready) proven_cond_wait(&c, &m);      /* 틀림: 바뀐 것 없이, 또는 남이 가져간 뒤에 깨어난다 */
use();
```

옳음 - `while (!ready) proven_cond_wait(&c, &m);`.

<!-- example: manual/examples/ko/ex_06_thread.c -->
```c
/*
 * 두 스레드 사이의 크기가 정해진 큐: 뮤텍스, 조건 둘, join, once, 마감 시각.
 */

enum { ROOM = 4, ITEMS = 100 };

typedef struct {
    proven_mutex_t lock;              /* 아래의 모든 것을 지킨다 */
    proven_cond_t not_full, not_empty;
    int items[ROOM], head, count;
    bool closed;
} ex_queue_t;

static void produce(void *ctx) {
    ex_queue_t *q = ctx;
    for (int i = 1; i <= ITEMS; i++) {
        proven_mutex_lock(&q->lock);
        while (q->count == ROOM) proven_cond_wait(&q->not_full, &q->lock);      /* 반복문이다: 바뀐 것 없이 깨어날 수 있다 */
        q->items[(q->head + q->count++) % ROOM] = i;
        proven_cond_signal(&q->not_empty);
        proven_mutex_unlock(&q->lock);
    }
    proven_mutex_lock(&q->lock);
    q->closed = true;
    proven_cond_broadcast(&q->not_empty);
    proven_mutex_unlock(&q->lock);
}

static proven_once_t g_once;
static int g_limit;
static void read_limit(void *ctx) { *(int *)ctx = 5050; }       /* 모든 스레드에 필요한 설정 */

int main(void) {
    static ex_queue_t q;
    EXAMPLE_REQUIRE(proven_mutex_init(&q.lock) == PROVEN_OK && proven_cond_init(&q.not_full) == PROVEN_OK && proven_cond_init(&q.not_empty) == PROVEN_OK, "a lock and two conditions");
    proven_thread_t producer = { 0 };
    const proven_thread_options_t options = { .name = "producer" };
    EXAMPLE_REQUIRE(proven_thread_create(&producer, &options, produce, &q) == PROVEN_OK, "a thread");

    int sum = 0;
    for (;;) {
        proven_mutex_lock(&q.lock);
        while (q.count == 0 && !q.closed) proven_cond_wait(&q.not_empty, &q.lock);
        if (q.count == 0) { proven_mutex_unlock(&q.lock); break; }
        sum += q.items[q.head];
        q.head = (q.head + 1) % ROOM;
        q.count--;
        proven_cond_signal(&q.not_full);
        proven_mutex_unlock(&q.lock);
    }
    EXAMPLE_REQUIRE(proven_thread_join(&producer) == PROVEN_OK, "every thread is joined");

    /* 누가 먼저 오든 한 번. */
    proven_once(&g_once, read_limit, &g_limit);
    proven_once(&g_once, read_limit, &g_limit);
    EXAMPLE_REQUIRE(sum == g_limit, "each item was taken once");

    /* 마감 시각: 기다리는 것이 끝내 오지 않는다. */
    proven_mutex_lock(&q.lock);
    const proven_time_t due = proven_time_monotonic_now() + 5 * (proven_time_t)1000000;
    while (proven_cond_wait_until(&q.not_empty, &q.lock, due)) { }
    EXAMPLE_REQUIRE(proven_time_monotonic_now() >= due, "not before its time");
    proven_mutex_unlock(&q.lock);
    EXAMPLE_REQUIRE(proven_mutex_try_lock(&q.lock), "nobody has it");
    proven_mutex_unlock(&q.lock);
    proven_thread_yield();
    EXAMPLE_REQUIRE(proven_thread_hardware_count() >= 1, "at least one processor");

    proven_cond_destroy(&q.not_empty);
    proven_cond_destroy(&q.not_full);
    proven_mutex_destroy(&q.lock);
    return EXAMPLE_OK();
}
```

## 3. 스레드, allocator, 포인터 프로버넌스

**이 절은 2장에서 여기로 옮겨 왔다.** 매뉴얼에서 가장 어려운 내용이 독자가 가장 먼저 여는 장
중 하나에 놓여 있었고, 1–5장의 어떤 것도 여기에 의존하지 않는다. `proven` 객체를 스레드 간에
공유하고 있거나 그 위에 락프리 구조를 만들고 있다면 이 절이 필요한 절이다. 그렇지 않다면 통째로
건너뛰어도 되고, 이후에 아무 지장도 없다.

`proven_allocator_t` 트레이트는 `ctx` 하나에 함수 포인터 셋일 뿐이며, **자체적인
동기화를 전혀 담고 있지 않다**. 동시 사용이 안전한지는 전적으로 트레이트 뒤에 있는
구체 allocator에, 그리고 allocator가 만들어 낸 *객체*를 어떻게 공유하는지에 달려
있다. 이 절은 먼저 보장 사항을 밝히고, 그다음 더 깊은 포인터 프로버넌스 위험과 그
위에 동시성 구조를 만들 때 필요한 락프리 개념들을 설명한다.

### 3.1 무엇이 스레드 안전하고 무엇이 아닌가

| Allocator | 한 인스턴스의 동시 사용 | 이유 |
|---|---|---|
| `proven_heap_allocator()` | 동시 `alloc`/`realloc`/`free`에 **안전** | 트레이트는 상태가 없다(`ctx == NULL`). 플랫폼의 `aligned_alloc`/`posix_memalign`/`_aligned_malloc`+`free`로 넘기며, 이들은 C11 이래 스레드 안전하다. |
| `proven_arena_t` | **안전하지 않음** | `proven_arena_alloc_*`는 `arena->offset`을 비원자적으로 읽고-수정하고-쓴다. |
| `proven_pool_t` | **안전하지 않음** | `proven_pool_*`는 프리리스트(`bin`, `bin_len`)를 비원자적으로 pop/push한다. |

여기서 두 가지 규칙이 따라 나온다:

1. **"allocator 안전"은 "객체 안전"이 아니다.** 힙 allocator를 쓰더라도 그 위에
   세워진 컨테이너들(`proven_u8str_t`, `proven_array_t`, `proven_map_t`, …)은
   내부 잠금을 전혀 추가하지 않는다. 한 스레드가 append하는 동안 다른 스레드가
   읽는 `proven_u8str_t`는 allocator가 얼마나 스레드 안전하든 데이터 경쟁이다.
   공유 가변 객체에는 언제나 *여러분의* 동기화가 필요하다.
2. **Arena와 풀(pool)은 공유해서는 안 된다.** 동시 `proven_arena_alloc`은 `offset`을
   찢어 놓아 *같은 바이트*를 두 스레드에 넘기거나 할당 하나를 통째로 잃어버릴 수
   있고, 동시 pool pop/push는 같은 슬롯을 두 번 내주거나 `bin_len`을 언더플로시킬
   수 있다. 데이터 경쟁은 그 자체로 미정의 동작이다 — 그 결과가 왜 "숫자가 하나
   틀린 것"보다 나쁜지는 §7.3을 보라.

### 3.2 한 문단으로 보는 포인터 프로버넌스

C의 추상 기계에서 모든 포인터는 **프로버넌스**를 지닌다: 그 포인터가 유래한 저장소
인스턴스의 정체성이다. 여기서 중요한 규칙은 둘이다: (a) 포인터를 그 프로버넌스
객체의 수명이나 경계 바깥에서 사용하는 것은 미정의이며, (b) 최적화기는 **프로버넌스가
다른 포인터끼리는 앨리어싱하지 않는다**고 가정하고 그 근거로 메모리 접근을 재정렬하거나
제거해도 된다. 할당, 재할당, 해제는 모두 프로버넌스를 만들고 없앤다 — 바로 그래서
동기화되지 않은 공유와 나쁘게 상호작용한다.

### 3.3 스레드에서 할당 + 프로버넌스가 물어뜯는 지점

- **여기서 `realloc`은 항상 재배치한다.** 플랫폼의 `realloc`은 *새로 할당 + 복사 +
  옛것 해제*이므로(정렬된 블록은 이식성 있게 제자리에서 크기를 바꿀 수 없다), 성공한
  성장은 **항상** 새 프로버넌스를 가진 새 객체를 반환하고 옛 객체를 끝낸다. 옛
  포인터를 남겨 둔 복사본은 무엇이든 — 캐시해 둔 원소 포인터, 빌려온
  `proven_mem_view_t`/`proven_u8str_view_t` — 이제 댕글링이다. 단일 스레드에서는
  성장을 넘어 뷰를 들고 있지 않음으로써 이를 피하지만, 스레드가 여럿이면 다른
  스레드가 *아무 순간에나* 공유 컨테이너를 성장시킬 수 있고, 여러분의 뷰는 해제된
  저장소를 가리키게 된다(규칙 (a): UB, 게다가 데이터 경쟁).
- **주소 재사용 / ABA.** `free` 후 `alloc`(특히 pool의 프리리스트 재활용)은 *같은
  주소*를 *다른* 객체에 *새* 프로버넌스로 돌려줄 수 있다. 옛 포인터를 여전히 들고
  있는 스레드는 옛 프로버넌스를 가정한다. 규칙 (b)에 따라 컴파일러는 바이트가
  일치하더라도 둘을 앨리어싱하지 않는 것으로 취급할 수 있고, happens-before 간선이
  없으면 새 객체에 대한 쓰기가 가시적일 필요도 없다. 같은 주소, 다른 프로버넌스 —
  여전히 UB다.
- **`uintptr_t` 왕복 + 찢어진 읽기.** 아레나(arena)는 정렬 계산을 위해 `backing.ptr`을
  정수로 변환한다. arena는 정수로부터 포인터를 날조하는 대신 원래 `backing.ptr`을
  오프셋하여 *결과* 포인터를 유도하도록(그 프로버넌스를 보존하도록) 조심한다 —
  프로버넌스 관점에서 올바른 기법이다. 하지만 `offset`이 경쟁 상황에서 찢어진 채로
  읽히면, 계산된 포인터가 backing 객체 *바깥*에 착지할 수 있다. 즉 그 위치에 대한
  유효한 프로버넌스가 없는 접근이 된다. 경쟁은 단지 틀린 오프셋이 아니라 그곳을
  가리킬 권리가 없는 포인터를 만들어 낸다.
- **데이터 경쟁 × 프로버넌스 추론 = 잘못된 값이 아니라 미스컴파일.** 컴파일러는 각
  스레드 안에서 단일 스레드적, 프로버넌스 기반의 비앨리어싱 추론을 적용하므로,
  경쟁하는 allocator는 최적화기가 런타임에는 성립하지 않는 비앨리어싱을 "증명"하게
  만들 수 있다 — 찢어진 포인터, 컴파일러가 겹칠 수 없다고 믿는 이중 할당, 사라진
  저장이 그 결과다. 실패 양상은 어쩌다 나오는 값이 아니라 구조적이다.

### 3.4 락프리 도구 상자 (그 위에 동시성을 만든다면, 개념 정리)

`proven`은 락프리 allocator나 안전 메모리 회수(safe-memory-reclamation) 기법을
**전혀** 구현하지 않는다. 이 allocator들 위에 동시 자료구조를 만든다면 다음은
여러분이 직접 공급한다(`<stdatomic.h>`는 사용 가능하다 — 6장의 job system이 큐
인덱스에 이를 쓴다). 아래는 표준적인 조각들과 그것들이 위의 프로버넌스 위험과 어떻게
관계되는지다.

- **CAS (compare-and-swap).** 거의 모든 락프리 코드의 바탕이 되는 원자 기본 연산이다:
  `atomic_compare_exchange_strong(&p, &expected, desired)`는 `p == expected`일 때만
  원자적으로 `p = desired`로 설정하고, 아니면 현재 값을 보고한다. 다른 스레드가
  그 워드를 먼저 바꾸지 않았을 때만 한 스레드가 변경을 공표하게 해 준다.

  ```text
  /* Treiber-stack style push (sketch): ex_node_t and n are illustrative, so this
     is a listing rather than a compiled block. */
  _Atomic(ex_node_t *) head;
  ex_node_t *old = atomic_load(&head);
  do { n->next = old; } while (!atomic_compare_exchange_weak(&head, &old, n));
  ```

- **ABA 문제.** CAS는 *값*을 비교하지 이력을 비교하지 않는다. 락프리 pop이
  `head == A`를 읽고 `A->next`를 설치할 계획을 세운 뒤 CAS를 한다. 그 사이에 다른
  스레드들이 `A`를 pop하고, 그 후속을 pop하고, 그것들을 해제한 뒤, `A`를 다시
  push하면(주소가 재사용되어), CAS는 여전히 `head == A`를 보고 *성공한다* — 해제된
  메모리를 가리키는 포인터를 설치하면서. 값은 일치했지만(A→B→A) 세상은 바뀌었다.
  pool의 프리리스트는 순진하게 락프리로 만들면 교과서적인 ABA 후보다.
- **태그 포인터 / 버전 카운터.** 단조 증가하는 태그를 포인터 옆에 담아 함께
  CAS한다(더블 폭 CAS를 쓰거나, 낮은 정렬 비트나 상위 비트를 훔쳐서). 성공한 갱신마다
  태그가 올라가므로 A→B→A 시퀀스는 *다른* 태그로 돌아오고 CAS는 실패한다 — ABA가
  탐지된다. 비용/한계: 비트 훔치기는 정렬이 보장되어야 하고 쓸 수 있는 주소 범위를
  줄인다. 전체 폭 태그는 하드웨어 더블 워드 CAS(예: `cmpxchg16b`)를 필요로 한다.
  태그는 원리상 랩할 수 있다. **결정적으로, 태그는 공유 워드에서의 ABA *탐지*를
  해결할 뿐 프로버넌스를 복원하지는 않는다.** 재사용된 주소는 여전히 새 객체이며,
  태그는 낡은 관점에 따라 *행동하는* 것을 막아 줄 뿐이다.
- **Hazard pointer (안전 메모리 회수).** 각 스레드가 단일 기록자/다중 독자 "hazard"
  슬롯을 몇 개 소유한다. 공유 포인터를 역참조하기 전에 그 포인터를 슬롯에 공표하고
  다시 검증한다. 객체를 해제하려는 스레드는 먼저 모든 hazard 슬롯을 훑고, 누군가
  보호 중이면 해제를 **미룬다**(retire 목록). 이는 메모리를 유계로 유지하고
  use-after-free와 회수-ABA를 막아 주며, 대가는 보호되는 접근마다 저장 한 번 + 펜스
  하나, 그리고 스레드당 동시에 보호할 수 있는 포인터 개수가 고정된다는 점이다.
- **에폭 기반 회수(EBR).** 전역 에폭 카운터를 둔다. 스레드는 공유 구조를 건드리는
  동안 현재 에폭을 "핀"하고, 은퇴시킨 메모리에는 은퇴한 에폭을 태그한다. 에폭 *e*에서
  은퇴한 메모리는 모든 스레드가 *e*를 지난 것이 관찰된 뒤에야 해제된다(에폭 두어 개
  분량의 유예 기간). 연산당 비용은 hazard pointer보다 싸지만(핀 플래그 하나뿐), 핀한
  채로 멈춰 버린 스레드는 모든 회수를 막는다 — 무한한 메모리 증가. 변종: 정지 상태
  기반(QSBR)과 구간 기반 회수.
- **이것들이 프로버넌스와 어떻게 이어지는가.** 회수 기법(hazard pointer, EBR)은
  정확히 해제된 객체의 *저장소를 살려 두기* 위해 — 그 프로버넌스를 유효하게 유지하기
  위해 — 존재한다. 어떤 스레드도 더는 참조할 수 없을 때까지 말이다. CAS + 태그는 공유
  *워드*를 일관되게 유지하지만 그것이 가리키는 대상의 수명에 대해서는 아무 말도 하지
  않는다. 그래서 올바른 락프리 스택은 보통 **둘 다** 필요하다: 태그(head 워드의 ABA용)
  *그리고* SMR 기법(pop된 노드의 안전한 회수용). `proven`의 pool이나 arena는 둘 중
  아무것도 주지 않으므로, 동시성은 그것들 위에 층으로 쌓아야지 가정해서는 안 된다.

### 3.5 `proven`에서의 안전한 패턴

- **스레드별 arena/pool.** 각 스레드에 자신의 `proven_arena_t` /
  `proven_pool_t`를 준다. 공유가 없으면 경쟁도 없고 스레드 간 프로버넌스도 없다 —
  가장 단순하게 올바른 설계이며, 보통 가장 빠르기도 하다.
- **스레드 간 alloc/free에는 힙을 쓰되, 객체는 동기화하라.** 스레드 A가 할당하고
  스레드 B가 `proven_heap_allocator()`로 해제하는 것은 괜찮다. 하지만 둘이 잠금 없이
  같은 `proven_array_t`/`proven_u8str_t`를 변경하는 것은 괜찮지 *않다*.
- **happens-before 간선과 함께 소유권을 넘겨라.** 포인터를 다른 스레드로 넘길 때는
  뮤텍스, release/acquire 순서를 가진 원자 연산, 또는 (job system 같은) 큐를 통해서
  넘겨, 한 번에 한 스레드만 그것을 관찰하게 하라. 이렇게 하면 각 할당의 프로버넌스가
  한 스레드 안에 갇히고, 생산자의 쓰기가 소비자에게 가시화된다.
- **빌려온 뷰를 스레드 간에 넘기지 말라.** 빌림이 지속되는 내내 소유자가 성장/이동/해제
  하지 않는다고 보장되지 않는 한 그렇다 — 그리고 여기서 성장은 항상 재배치임을 기억하라.
- **꼭 arena/pool을 공유해야 한다면 감싸라.** 여러분 자신의 뮤텍스로 감싸거나(또는
  §7.4의 도구로 진짜 락프리 allocator를 만들거나) 하라. 내장된 것들은 한 번에 한
  소유자를 가정한다.

## 4. 별칭 계층

### 왜 두 번째 이름 집합이 존재하는가

`proven_u8str_view_slice`는 26자다. 그런 함수를 스무 번 호출하는 파일에서 접두사는 한 줄의
3분의 1을 차지하고, 정작 달라지는 부분 — 여러분이 실제로 읽는 부분 — 은 남은 자리에 눌려 들어간다.

C에서 접두사는 장식이 아니다. 이 언어에는 함수를 위한 전역 이름 공간이 하나뿐이므로, 슬라이스(slice)를 뜻하는 `slice`나
`create`를 내보내는 라이브러리는 언젠가 프로그램이 링크하는 다른 무언가와 충돌하게 된다. 접두사는
C 라이브러리를 다른 것들과 안전하게 조합할 수 있게 해 주는 장치이며, 진지한 C 라이브러리마다
접두사가 있는 이유다.

`alias_xcv.h`는 그 타협안이다: 모든 공개 심벌에 대한 더 짧은 `xcv_` 표기를, 여러분이 선택해서
포함하는 헤더에 담았다. 포함하면 `xcv_u8str_view_slice`가 동작하고, 포함하지 않으면 짧은 이름은
아예 존재하지 않으므로 무엇과도 충돌하지 않는다.

**정규(canonical) 이름은 여전히 진실의 원천으로 남는다** — ABI에 대해서도, 이 매뉴얼에 대해서도,
테스트에 대해서도 그렇다. 별칭 계층은 표기이지 API가 아니다: 긴 이름으로 내보내지 않은 것은 짧은
이름으로도 내보내지 않으며, 완전성 게이트(`tests/test_docs_alias_completeness.c`)는 공개 함수가
별칭 없이 추가되면 빌드를 실패시킨다. 구멍 난 별칭 계층은 아예 없느니만 못하기 때문이다 — 그것을
채택한 호출자는 컴파일 오류를 하나씩 만나며 그 구멍들을 발견하게 된다.

잘못됨 — 헤더를 포함하지 않고 별칭을 기대하기:

```text
#include "proven.h"
xcv_u8str_view_t v;   /* wrong: proven.h does not pull in the alias layer */
```

잘못됨 — 한 파일에서 같은 개념에 두 표기를 섞기:

```text
proven_result_u8str_t s = xcv_u8str_create(alloc, 32);   /* wrong: pick one and stay with it */
```

둘 다 컴파일된다. 둘 다 좋은 생각은 아니다: 이제 독자는 함수 하나를 따라가기 위해 두 어휘를 모두
알아야 한다.

정규 헤더 다음에 포함하라:

```c
#include "proven.h"
#include "proven/alias_xcv.h"

xcv_allocator_t heap = xcv_heap_allocator();
(void)heap;
xcv_println("{}", XCV_ARG(123));
```

별칭 설계 규칙:

- 별칭은 전처리기 편의 기능이지 별도의 ABI가 아니다.
- 정규 API가 진실의 원천으로 남는다.
- 프로젝트가 자체적인 더 짧은 로컬 접두사를 원한다면 `alias_xcv.h`를 템플릿으로 취급하라.
- 공개 API 이름이 추가되거나 제거될 때 별칭 테스트를 동기화 상태로 유지하라.

별칭 매크로 계열:

- 포매팅: `XCV_ARG`, `XCV_ARG_CSTR`, `XCV_ARG_CSTR_N`, `XCV_FMT_IS_OK`.
- 컨테이너: `XCV_ARRAY_*`, `XCV_RING_*`, `XCV_MAP_*`, `XCV_LIST_*`.
- 오류 및 산술: `XCV_ERR_*`, `XCV_IS_OK`, `XCV_CKD_*`.
- 코루틴: `XCV_CORO_*`.
- 파일시스템 및 sysio: `xcv_fs_*`, `xcv_print*`, `xcv_scan*` 별칭.
- 타입 및 allocator: `xcv_*_t` 타입 별칭과 allocator 별칭.

소스에 근거한 완전한 별칭 테이블은 [7장: 별칭 인덱스](manual-07-alias-xcv-index-ko.md)를 참조하라.

## 5. PAL 계약

### 왜 syscall을 격리했는가

운영체제를 건드리는 모든 라이브러리는 OS별 코드를 어디에 둘지 결정해야 한다. 흔한 답은 "필요한
곳마다"이고, 그러면 소스 곳곳에 `#ifdef _WIN32`가 흩뿌려진다. 그것도 동작은 하지만, 누적되는 두
가지 비용이 있다: 이 라이브러리가 OS에 실제로 무엇을 요구하는지 아무도 알 수 없고, 이식은 모든
파일을 감사한다는 뜻이 된다.

이 라이브러리는 그 전부를 한 디렉터리에 넣는다. **`platform/`은 syscall을 하는 유일한
장소다.** `src/proven/` 안의 모든 것은 PAL을 통해 호출하는 이식 가능한 C이며, 그 결과:

- **요구 사항 목록이 곧 파일 목록이다.** 이 라이브러리가 운영체제에 요구하는 것은 정확히
  `proven_sys_*` 함수들의 집합이다 — 숨은 것도 없고, 뒤늦게 발견될 것도 없다.
- **이식의 범위가 유계다.** 새 대상은 `platform/`을 다시 구현한다. `src/proven/` 안의 것은
  아무것도 바뀌지 않고, 이식 가능한 절반을 검사하는 테스트들은 계속 통과한다.
- **Freestanding은 특수 사례가 아니라 같은 메커니즘이다.** 호스티드 PAL 파일 없이 빌드하면
  남는 것이 이식 가능한 코어다. [freestanding 가이드](manual-freestanding-ko.md)가 별도의
  이식 작업이 아니라 어떤 파일을 빼는지의 목록인 이유가 그것이다.

PAL은 **내부**다. `proven_sys_*` 함수는 공개 API가 아니며 시그니처가 바뀔 수 있다. 여러분이
호출할 것은 `fs.h`, `sysio.h`, `time.h`, `random.h`의 공개 래퍼다. 심벌 게이트도 이를 알고
있어서 PAL을 "문서화되어야 한다"는 요구에서 면제한다. 바로 그것이 여러분이 대상으로 프로그래밍할
표면이 아니기 때문이다.

잘못됨 — 애플리케이션 코드에서 PAL을 직접 호출하기:

```text
proven_sys_fs_open(path, flags);   /* wrong: internal. Use proven_fs_open. */
```

오류 변환, 인자 검증, 그리고 다음 릴리스에서도 그 호출이 계속 동작한다는 보장을 모두 잃는다.

PAL 영역:

- `proven_sys_mem`: 힙 할당 백엔드.
- `proven_sys_fs`: 파일, 디렉터리, 경로, 링크, 권한, 잠금.
- `proven_sys_time`: 벽시계, 단조 시계, 슬립, 시간 분해.
- `proven_sys_net`: 소켓, 준비 상태, 이름 해석.
- `proven_sys_env`: 환경 변수.
- `proven_sys_thread`: job system을 위한 스레드와 동기화.
- `proven_sys_io`: 표준 스트림 I/O.
- `proven_sys_math`: 필요한 경우의 수학 헬퍼.
- `proven_sys_crc`: 프로세서에 있을 때 CRC를 위한 캐리 없는 곱셈(v0.120.0부터).

공개 애플리케이션 코드는 고수준 API를 선호해야 한다:

- 파일시스템 연산에는 `proven_fs_*`.
- 콘솔 I/O에는 `proven_sysio_*`와 print/scan 매크로.
- 시간에는 `proven_time_*`.
- 스레드 작업에는 `proven_job_*`.

PAL 내부 예외: 스레드 수명 주기 코드는 불투명한 OS 메타데이터를 진입점을 넘어 살려 두기 위해 내부 플랫폼 할당이 필요할 수 있다. 이 예외는 PAL 코드 안에 머물러야 하며 핵심 컨테이너 API로 새어 나가서는 안 된다.

## 6. Freestanding 부분집합

`PROVEN_FREESTANDING`는 OS가 없거나 libc가 최소인 대상을 위한 축소된 부분집합을 빌드한다. 현재 freestanding 빌드는 또한 다음을 정의한다:

```sh
-DPROVEN_FREESTANDING -DPROVEN_FMT_NO_FLOAT -DPROVEN_NO_U16STR -ffreestanding
```

현재 freestanding 구성에서 사용 가능한 모듈:

- `types`
- `error`
- `memory`
- `align`
- `allocator`
- `arena`
- `pool`
- `buffer`
- `array`
- `list`
- `ring`
- `map`
- `algorithm`
- `u8str`
- `coro`
- `scan`
- 부동소수점 포매팅이 없는 `fmt`
- `panic` — 패닉(panic) 처리

제외되거나 스텁 처리된 모듈:

- `heap` — 힙(heap): 컴파일되지만, `proven_heap_allocator()`는 유효하지 않은 0 allocator를 반환한다.
- `u16str`: 현재 freestanding 빌드에서 `PROVEN_NO_U16STR`에 의해 제외됨.
- `time`: 부분적. `src/proven/time.c`는 컴파일되므로 `proven_time_breakdown()`과
  datetime 포매터는 사용 가능하지만, 클럭 백엔드
  (`platform/proven_sys_time.c`)는 포함되지 않는다 — 따라서 `proven_time_now()`,
  `proven_time_now_datetime()`, `proven_time_sleep()`은 링크할 구현이
  없다.
- `fs`, `sysio`, `mmap`, `job`, `net`: 호스티드/PAL 서비스로, 현재 freestanding 부분집합에서 제외됨. 호스티드 빌드에서도 `-DPROVEN_NO_NET`으로 `net`을 뺄 수 있다.

정확한 소스 목록과 명령 예제는 `manual-freestanding-ko.md`를 참조하라.

## 7. 크로스 컴파일

### 왜 실행할 수도 없는 대상용으로 빌드하는가

이식 가능하다고 주장하는 라이브러리는 조용히 썩어 가는 주장을 하고 있는 것이다. 포인터가
64비트라고, `char`가 부호 있다고, 정렬되지 않은 로드가 괜찮다고 가정한 코드는 그것이 작성된
기계에서는 완벽하게 컴파일되고 여섯 달 뒤 ARM 보드에서 깨진다 — 그리고 그것을 깨뜨린 커밋은
무해해 보였다.

`./nob cross`는 아무것도 실행하지 않고 매트릭스의 모든 대상에 대해 라이브러리를 컴파일한다.
설정된 MinGW 경로는 smoke 실행 파일을 추가로 링크한다. 약해 보이지만 그렇지 않다:
**대부분의 이식성 실패는 컴파일 타임 실패다.** 가정한 폭이 아닌 타입,
없는 인트린식, 대상이 실제로 강제하는 정렬 요구, 거기에는 존재하지 않는 헤더 — 전부 컴파일러에서
실패한다. 이 기계에서, 몇 초 만에, 그것을 도입한 커밋에서.

컴파일 전용 검사가 잡을 수 없는 것은 동작이다: 엔디안 버그, 런타임에만 일어나는 정렬 폴트, 그리고
타이밍에 의존하는 모든 것. 그것들에는 실제 하드웨어나 에뮬레이터가 필요하고, 이 매트릭스는 그런
척하지 않는다. 이것은 이식성 테스트의 값싼 절반이며, 비싼 절반을 결코 하지 않는 대신 모든 빌드에서
돌아간다.

크로스 빌드는 또한 freestanding 프로파일이 실제 대상 — 그중에도 Cortex-M, RISC-V, wasm32 — 에 대해
실전으로 검증되는 곳이다. 그래서 "운영체제 없음"이라는 주장은 가이드의 한 문단이 아니라 컴파일러가
검사한다.

잘못됨 — 크로스 매트릭스가 초록색이라고 해서 라이브러리가 그 대상에서 동작한다는 증거로 취급하기:

```text
/* wrong: ./nob cross compiles and links objects. It does not execute anything.
   Endianness, alignment faults and real timing still need the hardware. */
```

빌드 드라이버 명령은 다음과 같다:

```sh
./nob cross -build-root build-out/proven_c_lib
```

현재 대상 범주:

- 네이티브 GCC 호스티드.
- 사용 가능한 경우 네이티브 Clang 호스티드.
- Linux AArch64 호스티드 컴파일 전용.
- Linux ARM 하드플로트 호스티드 컴파일 전용.
- `i686-linux-gnu-gcc` 또는 `gcc -m32`를 통한 Linux i686 호스티드 컴파일 전용.
- MinGW를 통한 Windows x86_64 및 i686 WinAPI 컴파일·링크 smoke 검사.
- ARM Cortex-M freestanding 컴파일 전용.
- RISC-V ELF freestanding 컴파일 전용.

규칙:

- 없는 선택적 컴파일러는 건너뛴다.
- 실제 컴파일 오류는 명령을 실패시킨다.
- 크로스 빌드는 설정된 MinGW 컴파일·링크 smoke를 제외하면 컴파일 전용이며, 어느 경로도
  런타임 검증은 아니다.
- 런타임 동작은 여전히 대상 러너, 에뮬레이터, 장치, 또는 OS 환경이 필요하다.

## 8. 예제와 오용 사례

### 코루틴 매크로는 하나의 소스 라인을 공유해서는 안 된다

잘못됨:

```text
PROVEN_CORO_YIELD(&c->coro); PROVEN_CORO_YIELD(&c->coro);
/* wrong: both use the same __LINE__ value */
```

올바름:

```text
PROVEN_CORO_YIELD(&c->coro);
PROVEN_CORO_YIELD(&c->coro);
```

### 코루틴 지역 변수는 평범한 지역 변수이다

스택리스 코루틴은 호출자에게 반환된다. yield를 넘어 값이 유지되어야 하는 지역 변수는 코루틴 함수 안의 자동 지역 변수가 아니라 코루틴 상태 객체 안에 있어야 한다.

잘못됨:

```text
static proven_i32 next(Task *t) {
int temporary = 0;
PROVEN_CORO_BEGIN(&t->coro);
temporary = 42;
PROVEN_CORO_YIELD(&t->coro);
use_int(temporary); /* wrong assumption: ordinary local lifetime/state is not persistent */
PROVEN_CORO_END(&t->coro);
}
```

올바름:

```text
typedef struct Task {
proven_coro_t coro;
int temporary;
} Task;
```

### Job destroy는 제출자와 경쟁해서는 안 된다

잘못됨:

```text
/* thread A */
proven_job_system_destroy(sys);

/* thread B at the same time */
proven_job_submit(sys, work, arg); /* wrong: external synchronization missing */
```

올바름:

```text
proven_job_system_close(sys); /* submit과 경쟁할 수 있으며 submit을 false로 만든다 */
join_producer_threads();      /* 이 지점 뒤에는 어떤 생산자도 sys에 접근하지 않는다 */
proven_job_system_destroy(sys);
```

### Job 인자 수명

잘못됨:

```text
void submit_bad(proven_job_sys_t *sys) {
int value = 10;
proven_job_submit(sys, work, &value);
} /* wrong: value may be dead before work runs */
```

올바름:

```text
JobData *data = allocate_job_data();
proven_job_submit(sys, work_and_free_data, data);
```

### 별칭 계층은 정규 문서를 가려서는 안 된다

잘못됨:

```text
/* Document only xcv_map_t and forget proven_map_t. */
```

올바름: 정규 `proven_` API를 먼저 문서화한 다음, 별칭을 선택적 로컬 표기로 언급하라.

### 다루어진 예제: 경계가 있는 job system

테스트 스위트가 컴파일하고 실행한다. 계약이 요구하는 순서에 주목하라: submit, 그다음 close, 그다음 destroy. `proven_job_system_destroy`는 `proven_job_submit`과 경쟁해서는 안 된다.

<!-- example: manual/examples/ko/ex_06_job.c -->
```c
#include <stdatomic.h>

/*
 * 작업 시스템: 일꾼 스레드와 경계가 있는 원자적 MPMC 큐. 놀고 있는 일꾼은 플랫폼
 * 동기화에 세워 둔다. 이것이 순서를 정해 주는 것은 일의 *넘김*이지, 그 일이 건드리는
 * 자료가 아니다. 아래 계수기가 그냥 int 가 아니라 atomic 인 이유가 그것이다 - 두 작업이
 * 같은 변수를 올리는 것은 부르는 쪽이 달리 말하지 않는 한 자료 경합이다.
 *
 * 수명은 곧은 한 줄이고, 선택 사항이 아니다.
 *
 *     init -> submit... -> close -> destroy
 *
 * destroy 는 submit 과 경합해서는 안 된다. 라이브러리 안의 어느 것도 그것을 강제하지
 * 않는다. 부르는 쪽이 먼저 생산자를 멈춰야 한다. 여기서는 생산자가 이 스레드 하나뿐이라,
 * "생산자를 멈춘다" 는 것은 "닫기 전에 submit 반복문을 끝낸다" 는 뜻이다.
 */

#define JOB_COUNT 64

static void increment(void *arg) {
    atomic_int *counter = arg;
    /* relaxed 로 충분하다. 우리는 합계가 맞기만 하면 되지, 그것에 맞춰 무엇의 순서를
     * 정할 필요가 없다. 결과를 우리에게 공표하는 것은 destroy 안의 join 이다. */
    atomic_fetch_add_explicit(counter, 1, memory_order_relaxed);
}

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    proven_job_sys_t *sys = NULL;
    /* 큐 용량은 2의 거듭제곱이어야 한다 - 고리가 마스크로 순번을 칸에 대응시킨다.
     * JOB_COUNT 보다 크게 잡아, 일꾼이 모두 아직 뜨는 중이어도 submit 이 고리가 가득 찬
     * 것을 만나지 않게 했다. */
    proven_err_t err = proven_job_system_init(alloc, 4, 128, &sys);
    EXAMPLE_REQUIRE(proven_is_ok(err), "starting a job system with 4 workers should succeed");
    if (!proven_is_ok(err)) return 1;

    /* destroy 뒤까지 산다. 작업의 인자는 작업보다 오래 살아야 하고, 작업은 destroy 가
     * 큐를 비울 때까지 돈다. */
    atomic_int counter = 0;

    proven_size_t submitted = 0;
    for (proven_size_t i = 0; i < JOB_COUNT; ++i) {
        /* submit 은 고리가 가득 찼거나 시스템이 닫혔을 때 false 를 돌려준다. 큐에 자리가
         * 나기를 기다리는 일도, 일을 조용히 버리는 일도 없다. 깨우는 경로에서 잠깐 플랫폼
         * 동기화에 들어갈 수는 있다. 그 답을 무시하는 것이 작업을 잃는 방법이고, 그래서
         * [[nodiscard]] 가 붙어 있다. */
        if (!proven_job_submit(sys, increment, &counter)) {
            /* 실제 부르는 쪽이라면 물러났다 다시 시도하거나 proven_job_execute_one 으로
             * 그 자리에서 돌릴 것이다. 여기서 고리가 가득 찼다는 것은 위의 크기 잡기가
             * 틀렸다는 뜻이므로, 덮어 두지 말고 그렇다고 말한다. */
            EXAMPLE_REQUIRE(false, "the queue was sized to hold every job");
            break;
        }
        ++submitted;
    }

    /* 이 스레드가 유일한 생산자이고 submit 을 마쳤다 - 그러니 닫아도 안전하다. close 는
     * 그 뒤의 submit 을 모두 실패시킨다. 이미 줄에 선 작업은 그대로 돈다. */
    proven_job_system_close(sys);

    /* destroy 는 큐가 비고 모든 일꾼이 join 될 때까지 막는다. 그 join 이 동기화 지점이다.
     * destroy 가 돌아온 뒤에는 모든 작업의 모든 기억 효과가 이 스레드에 보인다. 이 줄
     * 앞에서 `counter` 를 읽는 것은 일꾼들이 아직 쓰고 있는 값을 읽는 것이다. */
    proven_job_system_destroy(sys);

    int ran = atomic_load(&counter);
    EXAMPLE_REQUIRE(submitted == JOB_COUNT, "every job should have been accepted");
    EXAMPLE_REQUIRE(ran == (int)submitted, "every submitted job should have run exactly once");

    printf("submitted %zu jobs, %d ran\n", (size_t)submitted, ran);

    return EXAMPLE_OK();
}
```

### 다루어진 예제: 스택리스 코루틴

테스트 스위트가 컴파일하고 실행한다. 모두를 잡는 규칙: 지역 변수는 yield를 넘어 살아남지 못하므로, 코루틴이 서스펜션을 넘어 필요로 하는 모든 상태는 자신의 구조체 안에 있어야 한다.

<!-- example: manual/examples/ko/ex_06_coro.c -->
```c
/*
 * 스택 없는 코루틴은 사실 switch 문이다. BEGIN 이 저장된 상태를 두고 switch 를 열고,
 * YIELD 마다 __LINE__ 을 재개 표지로 적고 *돌아간다*. 다음 호출은 함수를 위에서부터 다시
 * 들어와 그 표지로 곧장 뛴다.
 *
 * 뒤따르는 모든 것이 그 사실 하나에서 나온다.
 *
 *   - 지역 변수는 yield 를 넘겨 살아남지 *못한다*. 함수가 돌아갔고 그 스택 프레임은
 *     사라졌다. 남아 있어야 할 것은 코루틴 자신의 구조체에 산다 - 아래의 `value` 와
 *     `remaining` 이 하는 일이 그것이다.
 *   - 코루틴 매크로 둘이 같은 소스 줄에 있으면 안 된다(__LINE__ 이 부딪친다).
 *   - 자기가 부른 도우미 안에서 yield 할 수 없다. 멈춰 둘 스택이 없기 때문이다.
 *
 * 그 대가로, 멈춰 있는 코루틴은 정확히 자기 구조체만큼의 값이 든다 - 상태 4바이트에
 * 여러분이 곁에 둔 것 - 그리고 스레드도, 스택도, 문맥 전환도 없다.
 */

typedef struct {
    proven_coro_t coro;
    /* 생성기의 상태. 보통의 반복문이라면 `int i` 같은 지역 변수였을 것들이다. 여기서는
     * 필드여야 한다. 아니면 재개할 때마다 처음 값으로 되돌아가 반복문이 끝나지 않는다. */
    int value;
    int remaining;
} ex_squares_t;

/* 코루틴은 proven_i32 를 돌려준다. 0 = 멈췄음(다시 불러 달라), 1 = 끝. */
static proven_i32 squares_next(ex_squares_t *g) {
    PROVEN_CORO_BEGIN(&g->coro);

    g->remaining = 5;
    g->value = 1;

    while (g->remaining > 0) {
        g->value = g->value * g->value;
        PROVEN_CORO_YIELD(&g->coro);      /* 부르는 쪽이 여기서 g->value 를 읽는다 */
        g->value = g->value + 1;          /* 정확히 이 줄에서 재개한다 */
        g->remaining -= 1;
    }

    PROVEN_CORO_END(&g->coro);
}

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* 코루틴은 기억을 소유하지 않으므로 지울 것이 없다 - 다만 그것이 내놓는 값들은
     * 어딘가로 가야 하고, 그 문자열에는 소유자가 있다. */
    proven_result_u8str_t out = proven_u8str_create(alloc, 32);
    EXAMPLE_REQUIRE(proven_is_ok(out.err), "creating the output string should succeed");
    if (!proven_is_ok(out.err)) return 1;

    ex_squares_t gen = {0};
    PROVEN_CORO_INIT(&gen.coro);   /* 조건 없이, 첫 호출 전에, 정확히 한 번 */

    int produced = 0;
    int last = 0;

    /* 끝까지 굴린다. squares_next 는 본문의 끝을 지나 달리는 호출에서 1 을 돌려준다 -
     * 그 호출은 값을 내놓지 않으므로, 반복문 본문은 0 을 돌려준 동안에만 돈다. */
    while (!squares_next(&gen)) {
        proven_fmt_result_t r = proven_u8str_append_fmt_grow(alloc, &out.value, "{} ",
                                                             PROVEN_ARG(gen.value));
        EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "appending a generated value should succeed");
        last = gen.value;
        ++produced;
    }

    /* 끝난 상태는 들러붙는다. 상태는 -1 이고 그대로 있다. 다시 불러도 본문을 다시 돌리지
     * 않고 1 만 돌려준다. */
    EXAMPLE_REQUIRE(PROVEN_CORO_IS_DONE(&gen.coro), "the generator should have finished");
    EXAMPLE_REQUIRE(squares_next(&gen) == 1, "a finished coroutine stays finished");

    /* 1, 그다음 (1+1)^2 = 4, 그다음 (4+1)^2 = 25, 그다음 676, 그다음 458329. */
    EXAMPLE_REQUIRE(produced == 5, "the generator yields once per iteration");
    EXAMPLE_REQUIRE(last == 458329, "the state carried across every yield");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out.value),
                                         PROVEN_LIT("1 4 25 676 458329 ")),
                    "the generated sequence should be exactly this");

    printf("squares: %s\n", proven_u8str_as_cstr(&out.value));

    proven_u8str_destroy(alloc, &out.value);
    return EXAMPLE_OK();
}
```

### 다루어진 예제: 다른 코루틴을 기다리는 코루틴

테스트 스위트가 컴파일하고 실행한다. `EXAMPLE_REQUIRE` 하나가 부모 호출 한 번과 그 호출이 해야 하는
일이다. 읽는 쪽은 바이트가 오는 대로 가져가고, 호출마다 정확히 한 번 진행하며, 부모는 읽는 쪽이 끝나는
바로 그 호출에서 길이를 내놓는다 - 길이가 0일 때도.

<!-- example: manual/examples/ko/ex_06_coro_await.c -->
```c
/*
 * 다른 코루틴을 기다리는 코루틴: 부모가 자식의 step 함수를 PROVEN_CORO_AWAIT 의 조건에
 * 넣는다. AWAIT 는 들를 때마다(처음 들를 때도) 조건을 평가하므로, 부모를 한 번 부를 때마다
 * 자식이 한 번 진행하고, 자식이 끝나는 바로 그 호출에서 부모도 이어 간다.
 *
 * 여기서 자식은 2바이트 빅엔디언 길이를 바이트가 오는 대로 읽는다. 첫 바이트가 오면 곧바로
 * 가져가 자기 구조체에 둔다 - 지역 변수는 멈춤을 넘어 살아남지 못한다 - 그리고 둘째를
 * 기다린다.
 *
 * 규칙 둘:
 *   - 진행시키는 쪽은 하나다. 자식은 부모만 진행시킨다. 부르는 쪽도 자식을 진행시키면
 *     입력 하나에 두 번 나아간다.
 *   - 끝난 상태는 들러붙는다. END 뒤의 상태 -1 은 어떤 case 와도 맞지 않으므로, 그 뒤의
 *     호출은 본문을 건너뛰고 다시 1 을 돌려준다.
 *
 * 그리고 함정 하나: AWAIT(PROVEN_CORO_IS_DONE(&child)) 는 자식을 결코 진행시키지 않는다.
 * 부르는 쪽은 부모만 진행시키기 때문이다. 신호는 자식의 반환값이고, 길이가 0 이어도
 * "끝났다"고 말한다.
 */

typedef struct {
    proven_coro_t coro;
    const unsigned char *in;    /* 지금까지의 입력. 부르는 쪽이 쓴다 */
    int available;              /* `in` 에 있는 바이트 수 */
    int taken;                  /* 읽는 쪽이 쓴 바이트 수 */
    int high;                   /* 첫 바이트. 멈춤을 넘어 간직한다 */
    int length;                 /* 결과 */
    int steps;                  /* 진행된 횟수(검사용) */
} length_reader_t;

static proven_i32 reader_step(length_reader_t *r) {
    r->steps += 1;
    PROVEN_CORO_BEGIN(&r->coro);
    PROVEN_CORO_AWAIT(&r->coro, r->available >= 1);
    r->high = r->in[0];
    r->taken = 1;
    PROVEN_CORO_AWAIT(&r->coro, r->available >= 2);
    r->length = (r->high << 8) | r->in[1];
    r->taken = 2;
    PROVEN_CORO_END(&r->coro);
}

typedef struct {
    proven_coro_t coro;
    length_reader_t reader;
    int length;                 /* 부모가 내놓는다. 그때까지는 -1 */
} request_t;

static proven_i32 request_step(request_t *q) {
    PROVEN_CORO_BEGIN(&q->coro);
    PROVEN_CORO_AWAIT(&q->coro, reader_step(&q->reader));
    q->length = q->reader.length;
    PROVEN_CORO_END(&q->coro);
}

static void request_init(request_t *q, const unsigned char *in, int available) {
    *q = (request_t){ .length = -1 };
    q->reader.in = in;
    q->reader.available = available;
    PROVEN_CORO_INIT(&q->coro);         /* 둘 다, 첫 호출 전에 한 번 */
    PROVEN_CORO_INIT(&q->reader.coro);
}

int main(void) {
    static const unsigned char bytes[] = { 0x01, 0x02 };
    request_t q;
    request_init(&q, bytes, 0);

    /* 한 덩어리가 부모 호출 한 번이다. 부르는 쪽은 입력만 더한다. */
    EXAMPLE_REQUIRE(request_step(&q) == 0 && q.length == -1 && q.reader.taken == 0,
                    "no bytes: the parent waits, the reader has taken nothing");
    q.reader.available = 1;
    EXAMPLE_REQUIRE(request_step(&q) == 0 && q.length == -1 && q.reader.taken == 1,
                    "one byte: the reader took it and waits for the second");
    EXAMPLE_REQUIRE(request_step(&q) == 0 && q.length == -1 && q.reader.taken == 1,
                    "a call with nothing new changes nothing");
    q.reader.available = 2;
    EXAMPLE_REQUIRE(request_step(&q) == 1 && q.length == 258 && q.reader.taken == 2,
                    "both bytes: the child completes and the parent publishes 0x0102 in the same call");
    EXAMPLE_REQUIRE(q.reader.steps == 4, "the reader was stepped exactly once per call of the parent");
    EXAMPLE_REQUIRE(request_step(&q) == 1 && q.length == 258 && q.reader.steps == 4,
                    "done is sticky: a finished parent does not step the reader again");

    /* 첫 호출 전에 입력이 다 와 있으면 호출 한 번으로 끝난다. */
    static const unsigned char zero[] = { 0x00, 0x00 };
    request_init(&q, zero, 2);
    EXAMPLE_REQUIRE(request_step(&q) == 1 && q.length == 0,
                    "a length of zero is a result, not a pending child");
    request_init(&q, bytes, 2);
    EXAMPLE_REQUIRE(request_step(&q) == 1 && q.length == 258, "both bytes at once: 258 on the first call");

    printf("length: %d\n", q.length);
    return EXAMPLE_OK();
}
```
