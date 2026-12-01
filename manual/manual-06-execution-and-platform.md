# Chapter 6: Execution, Aliases, PAL, Freestanding, and Cross Builds

**Part VI - Going further. Prerequisites: Parts II-V.**
**After this chapter** you can run work on more than one thread without the memory model
surprising you, write a state machine that reads like a loop, and build for a target that has no
operating system.

This chapter covers `coro.h`, `job.h`, `thread.h`, `alias_xcv.h`, thread-safety and pointer provenance, PAL
contracts, freestanding mode, and platform build notes. This is the hardest material in the
manual, and it is last on purpose - nothing in Parts I-V depends on it.

## Table of contents

1. [Stackless coroutines](#1-stackless-coroutines)
2. [Job system](#2-job-system)
3. [Threads, allocators, and pointer provenance](#3-threads-allocators-and-pointer-provenance)
4. [Alias layer](#4-alias-layer)
5. [PAL contract](#5-pal-contract)
6. [Freestanding subset](#6-freestanding-subset)
7. [Cross compilation](#7-cross-compilation)
8. [Examples and misuse cases](#8-examples-and-misuse-cases)

## 1. Stackless coroutines

The coroutine macros implement stackless state machines using `__LINE__` labels inside a switch. A coroutine function should return `proven_i32`: `0` means yielded or waiting, `1` means done.

### Structure

```text
typedef struct {
proven_i32 state;
} proven_coro_t;
```

### Macros

| Macro | Intent |
|---|---|
| `PROVEN_CORO_INIT(c)` | Set state to zero before first use. |
| `PROVEN_CORO_BEGIN(c)` | Begin coroutine switch block. |
| `PROVEN_CORO_YIELD(c)` | Save resume point and return 0. |
| `PROVEN_CORO_AWAIT(c, cond)` | Return 0 until `cond` is true, then continue. `cond` is evaluated on every visit, the first one included. |
| `PROVEN_CORO_END(c)` | Mark done and return 1. |
| `PROVEN_CORO_IS_DONE(c)` | Check whether state is -1. |

### How it expands (and the one rule that matters)

These macros are the classic Protothreads/Duff's-device trick. `BEGIN` opens a
`switch (state)`, each `YIELD`/`AWAIT` records `__LINE__` as the resume label and
`return`s, and `END` closes the switch. Conceptually:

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

The function **returns** at each yield and is **re-entered from the top**, jumping
straight to the resume `case`. The consequence - the single rule to remember:

> **Local (stack) variables do NOT survive a yield.** Anything whose value must
> persist across a `YIELD`/`AWAIT` must live in the coroutine's own struct (or be
> `static`), because the locals are re-created on every call.

Other constraints that follow from the expansion: two coroutine macros must not
share a source line (they'd collide on `__LINE__`), and a `YIELD`/`AWAIT` must not
sit inside a `switch` of your own (it would land in the wrong `case`). The
coroutine has no stack, so it cannot yield from a helper function it calls - only
from its own body.

#### Counter-example - a local across a yield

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

Example (a sketch: a coroutine is a whole function, so it cannot be shown as a
statement fragment - the compiled version of this shape is the worked example in
[section 8](#8-examples-and-misuse-cases), `manual/examples/ex_06_coro.c`):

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

### Waiting for another coroutine

A parent waits for a child by putting the child's step function in its `AWAIT`:

```text
PROVEN_CORO_BEGIN(&req->coro);
PROVEN_CORO_AWAIT(&req->coro, reader_step(&req->reader));
req->length = req->reader.length;
PROVEN_CORO_END(&req->coro);
```

Each call of the parent steps the child once, and the parent goes on in the same call that
completes the child. Two rules make it safe:

- **One driver.** Only the parent steps the child. A caller that stepped it too would advance it
  twice for one input.
- **Done is sticky.** After `END` the state is -1, which matches no `case`: a later call skips
  the body and returns 1 again. So stepping a finished parent does not step its child.

And one trap: `AWAIT(PROVEN_CORO_IS_DONE(&child))` never steps the child, because nothing else
does. The child's return value is the signal, and it says "done" even when the result is zero.
The runnable version is the [worked example](#worked-example-a-coroutine-that-waits-for-another)
below, a reader of a two-byte length that takes its bytes as they arrive.

## 2. Job system

The job system owns worker threads and a bounded MPMC-style queue. Producers submit `routine(arg)` work items. Workers execute queued jobs until the system is closed and drained.

### Structures

```text
typedef struct {
void (*routine)(void *arg);
void *arg;
} proven_job_t;

typedef struct proven_job_sys proven_job_sys_t;
```

`proven_job_sys_t` is opaque.

### Functions

| API | Intent | Return |
|---|---|---|
| `proven_job_system_init(alloc, num_workers, max_queue_capacity, out_sys)` | Allocate and start a job system. Queue capacity must be a power of two. | `proven_err_t`. |
| `proven_job_system_close(sys)` | Stop accepting new jobs. | void. |
| `proven_job_system_destroy(sys)` | Close if needed, drain queue, join workers, free resources. | void. |
| `proven_job_submit(sys, routine, arg)` | Submit one job. Thread-safe with other submitters. | true if queued, false if full or closed. |
| `proven_job_execute_one(sys)` | Let the calling thread execute one available job. | true if a job ran. |
| `proven_job_submit_ex(sys, routine, arg)` | Submit, saying why a refusal happened. | `PROVEN_OK`; `PROVEN_ERR_AGAIN` when full (retry or help); `PROVEN_ERR_INVALID_STATE` when closed (stop). |
| `proven_job_group_init(&group)` | Start counting a batch of jobs. | void. |
| `proven_job_group_submit(sys, &group, routine, arg)` | Submit a job the group counts. A refused job is not counted. | as `submit_ex`. |
| `proven_job_group_pending(&group)` | Jobs of the group not finished yet. | `proven_size_t`. |
| `proven_job_group_wait(sys, &group)` | Return when every counted job has run; the caller runs queued jobs while it waits. What the jobs wrote is visible afterwards. | void. |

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

Important constraints:

- `proven_job_system_close()` may race with submitters. A submission admitted
  before close either commits or returns `false` before close returns; later
  submissions are rejected.
- `proven_job_system_destroy()` must not race with producer threads still calling `proven_job_submit()`.
- To use close as the stop signal, call close, join every producer, and only then
  destroy.
- Queue sequence counters assume they do not wrap beyond signed pointer-difference range during one job-system lifetime.

### Concurrency model

The queue is a fixed-size ring buffer of `max_queue_capacity` slots (must be a
power of two, so a slot index is `seq & (capacity - 1)`). Producers and consumers
do not lock the whole queue; they coordinate with **atomic sequence counters**:

- A producer (`proven_job_submit`) atomically claims the next enqueue position. If
  claiming would overrun the slowest un-consumed slot, the queue is full and submit
  returns `false` rather than waiting for capacity or overwriting pending work.
  Posting the worker wake may briefly enter platform synchronization.
- A consumer (a worker thread, or your own thread via `proven_job_execute_one`)
  atomically claims the next dequeue position, reads the `routine`/`arg`, marks the
  slot reusable, and runs the routine outside the claim.

An idle worker blocks on a platform counting semaphore instead of repeatedly
polling and yielding. A successful submit publishes its slot before posting one
permit. A permit remains available when no worker is waiting, so a wake cannot
be lost between an empty-queue observation and the wait. `close` first stops
admission and waits for already-admitted submissions to finish, then posts one
final permit per worker. If an external `proven_job_execute_one` consumes a job
before a worker consumes its permit, the retained permit is merely stale: the
worker performs an empty recheck and parks again, or exits after close.

Because submit and execute are MPMC-safe, *many* threads may submit and *many* may
consume at once. What the library does **not** do for you: it does not synchronize
the *data your jobs touch*. Two jobs that write the same variable still need their
own locking/atomics - the queue only orders the handoff, not the work. For the
thread-safety of the allocators those jobs use, the pointer-provenance hazards of
sharing allocations, and the lock-free toolbox (CAS, ABA, tagged pointers, hazard
pointers, epoch-based reclamation), see Chapter 2 section 7 "Allocator thread-safety &
provenance".

Lifecycle state machine (drive it in this order):

```
init  --->  running  --(close)-->  closed  --(destroy: drain + join)-->  freed
```

- `init` reserves `num_workers` OS threads and the slot buffer up front.
- `close` flips a flag so every later `submit` returns `false`; already-queued and
  in-flight submissions settle before close returns, and every accepted job still
  runs.
- `destroy` closes if needed, then **blocks the calling thread until the queue is
  empty and every worker has joined**, then frees everything.

**Memory visibility.** A worker joining inside `destroy` is a synchronization
point: every memory effect of every job is visible to the thread that called
`destroy` *after `destroy` returns*. So the safe pattern for collecting results is
"submit all -> close -> destroy -> read results". Reading a job's output from another
thread *before* that join needs your own synchronization.

#### Counter-examples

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

Example (a sketch, because the job routine has to be a function of its own; the
compiled version, with the atomics a shared counter really needs, is the worked
example in [section 8](#8-examples-and-misuse-cases),
`manual/examples/ex_06_job.c`):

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

The lifecycle itself, with no routine in sight, is ordinary statement code:

```c
proven_job_sys_t *sys = NULL;
proven_err_t e = proven_job_system_init(alloc, 2, 64, &sys);  /* capacity: power of two */
if (proven_is_ok(e)) {
    /* ... submit work here, from this thread or from producers you own ... */
    proven_job_system_close(sys);     /* every later submit now returns false */
    proven_job_system_destroy(sys);   /* drains the queue, joins the workers */
}
```

### Threads of your own (`thread.h`)

The job system is for work that can wait its turn. Some things are a thread: one that blocks in a
call of its own, or that lives as long as the program. C11 has `<threads.h>`, and MinGW-w64 and macOS
do not; so programs include `<pthread.h>` and, again, `<windows.h>`. `thread.h` is one set of calls
over both.

| | |
|---|---|
| `proven_thread_create(&t, options, fn, ctx)`, `proven_thread_join(&t)` | Every thread is joined, once. `INVALID_STATE` for one that runs already, was joined, or is the caller; `OUT_OF_BOUNDS` for a stack the system will not give; `NOMEM`. |
| `proven_thread_yield()`, `proven_thread_hardware_count()` | Let another run; how many run at once. |
| `proven_mutex_init`, `_lock`, `_try_lock`, `_unlock`, `_destroy` | Not recursive. |
| `proven_cond_init`, `_wait`, `_wait_until`, `_signal`, `_broadcast`, `_destroy` | `_wait_until` takes a time of `proven_time_monotonic_now`'s and is false when it came. |
| `proven_once(&o, fn, ctx)` | One caller runs it, and none returns before it has finished. |

- **They allocate nothing,** and hold everything in place: do not copy or move one while it is in
  use. A thread's object stays where it is from create to join.
- **Wrong use is a panic, not an error.** Unlocking what another thread holds, locking twice, waiting
  without the mutex: no caller could do anything with an error value, and an ignored one would be a
  race. They are looked for in a build without `NDEBUG` and in a hardened one.
- **There is no detaching.** A thread nobody waits for outlives the things it uses. Give its work to
  the job system, or keep the object and join it.
- **Not wrapped:** atomics are C's `<stdatomic.h>`, a thread's own variables C's `thread_local`.

Wrong - testing once:

```text
proven_mutex_lock(&m);
if (!ready) proven_cond_wait(&c, &m);      /* wrong: woken with nothing changed, or after another took it */
use();
```

Correct - `while (!ready) proven_cond_wait(&c, &m);`.

<!-- example: manual/examples/en/ex_06_thread.c -->
```c
/*
 * A bounded queue between two threads: a mutex, two conditions, a join, once and a deadline.
 */

enum { ROOM = 4, ITEMS = 100 };

typedef struct {
    proven_mutex_t lock;              /* guards everything below it */
    proven_cond_t not_full, not_empty;
    int items[ROOM], head, count;
    bool closed;
} ex_queue_t;

static void produce(void *ctx) {
    ex_queue_t *q = ctx;
    for (int i = 1; i <= ITEMS; i++) {
        proven_mutex_lock(&q->lock);
        while (q->count == ROOM) proven_cond_wait(&q->not_full, &q->lock);      /* a loop: a wake may come with nothing changed */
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
static void read_limit(void *ctx) { *(int *)ctx = 5050; }       /* a setting every thread needs */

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

    /* Once, whoever comes first. */
    proven_once(&g_once, read_limit, &g_limit);
    proven_once(&g_once, read_limit, &g_limit);
    EXAMPLE_REQUIRE(sum == g_limit, "each item was taken once");

    /* A deadline: the thing waited for never comes. */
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

## 3. Threads, allocators, and pointer provenance

**This section moved here from Chapter 2.** It was the hardest material in the manual sitting in
one of the first chapters a reader opens, and nothing in Chapters 1-5 depends on it. If you are
sharing `proven` objects between threads, or building a lock-free structure on top of one, this
is the section you need; if you are not, you can skip it entirely and nothing later will suffer.

The `proven_allocator_t` trait is just a `ctx` plus three function pointers; it
contains **no synchronization of its own**. Whether concurrent use is safe depends
entirely on the concrete allocator behind the trait, and on how you share the
*objects* the allocator produces. This section states the guarantees, then
explains the deeper pointer-provenance hazards and the lock-free concepts you
would need if you build concurrent structures on top.

### 3.1 What is and isn't thread-safe

| Allocator | Concurrent use of one instance | Why |
|---|---|---|
| `proven_heap_allocator()` | **Safe** for concurrent `alloc`/`realloc`/`free` | The trait is stateless (`ctx == NULL`); it forwards to the platform `aligned_alloc`/`posix_memalign`/`_aligned_malloc`+`free`, which are thread-safe since C11. |
| `proven_arena_t` | **Not safe** | `proven_arena_alloc_*` does a non-atomic read-modify-write of `arena->offset`. |
| `proven_pool_t` | **Not safe** | `proven_pool_*` pop/push the free-list (`bin`, `bin_len`) non-atomically. |

Two rules follow:

1. **"Allocator safe" is not "object safe."** Even with the heap allocator, the
   containers built on it (`proven_u8str_t`, `proven_array_t`, `proven_map_t`, ...)
   add no internal locks. A `proven_u8str_t` that one thread appends to while
   another reads it is a data race regardless of how thread-safe the allocator is.
   Shared mutable objects always need *your* synchronization.
2. **Arena and pool must not be shared.** Concurrent `proven_arena_alloc` can tear
   `offset` and hand the *same bytes* to two threads or drop an allocation
   entirely; concurrent pool pop/push can hand out the same slot twice or underflow
   `bin_len`. A data race is undefined behavior on its own - see section 7.3 for why the
   consequences are worse than "a wrong number."

### 3.2 Pointer provenance in one paragraph

In C's abstract machine every pointer carries **provenance**: the identity of the
storage instance it was derived from. Two rules matter here: (a) using a pointer
outside the lifetime or bounds of its provenance object is undefined; and (b) the
optimizer is allowed to assume that **pointers with different provenance do not
alias**, and to reorder or elide memory accesses on that basis. Allocation,
reallocation, and freeing all create and destroy provenance - which is exactly why
they interact badly with unsynchronized sharing.

### 3.3 Where allocation + provenance bite under threads

- **`realloc` always relocates here.** The platform `realloc` is *allocate-new +
  copy + free-old* (an aligned block cannot be resized in place portably), so a
  successful grow **always** returns a new object with new provenance and ends the
  old one. Any retained copy of the old pointer - a cached element pointer, a
  borrowed `proven_mem_view_t`/`proven_u8str_view_t` - is now dangling. In a single
  thread you avoid this by not holding a view across a grow; under threads another
  thread can grow a shared container at *any* instant, leaving your view pointing
  into freed storage (rule (a): UB, plus a data race).
- **Address reuse / ABA.** `free` then `alloc` (especially the pool's free-list
  recycling) can return the *same address* for a *different* object with *fresh*
  provenance. A thread still holding the old pointer assumes the old provenance; by
  rule (b) the compiler may treat the two as non-aliasing even though the bytes
  coincide, and without a happens-before edge the new object's writes need not be
  visible. Same address, different provenance - still UB.
- **`uintptr_t` round-trips + torn reads.** The arena converts `backing.ptr` to an
  integer for alignment math. It is careful to derive the *result* pointer by
  offsetting the original `backing.ptr` (preserving its provenance) rather than
  fabricating a pointer from the integer - the provenance-correct technique. But if
  `offset` is read torn under a race, the computed pointer can land *outside* the
  backing object, i.e. an access with no valid provenance for that location. The
  race produces not just a wrong offset but a pointer with no right to point there.
- **Data race x provenance reasoning = miscompilation, not just wrong values.**
  Because the compiler applies single-threaded, provenance-based non-aliasing
  reasoning within each thread, a racy allocator can let the optimizer "prove"
  non-aliasing that does not hold at runtime - yielding torn pointers, double
  allocations the compiler believes cannot overlap, or dropped stores. The failure
  mode is structural, not a flaky value.

### 3.4 The lock-free toolbox (concepts, if you build concurrency on top)

`proven` does **not** implement any lock-free allocator or safe-memory-reclamation
scheme. If you build concurrent data structures over these allocators, you supply
the following yourself (`<stdatomic.h>` is available - the job system in Chapter 6
uses it for its queue indices). These are the standard pieces and how they relate
to the provenance hazards above.

- **CAS (compare-and-swap).** The atomic primitive behind almost all lock-free
  code: `atomic_compare_exchange_strong(&p, &expected, desired)` atomically sets
  `p = desired` only if `p == expected`, otherwise reports the current value. It
  lets one thread publish a change only if no other thread changed the word first.

  ```text
  /* Treiber-stack style push (sketch): ex_node_t and n are illustrative, so this
     is a listing rather than a compiled block. */
  _Atomic(ex_node_t *) head;
  ex_node_t *old = atomic_load(&head);
  do { n->next = old; } while (!atomic_compare_exchange_weak(&head, &old, n));
  ```

- **The ABA problem.** CAS compares *values*, not *history*. A lock-free pop reads
  `head == A`, plans to install `A->next`, then CASes. If, in between, other
  threads pop `A`, pop its successor, free them, and push `A` back (its address
  reused), the CAS still sees `head == A` and *succeeds* - installing a pointer to
  freed memory. The value matched (A->B->A) but the world changed. The pool's
  free-list is a textbook ABA candidate if naively made lock-free.
- **Tagged pointers / version counters.** Pack a monotonically increasing tag next
  to the pointer and CAS them together (a double-width CAS, or by stealing the
  low alignment bits / high bits). Every successful update bumps the tag, so an
  A->B->A sequence comes back with a *different* tag and the CAS fails - ABA detected.
  Costs/limits: bit-stealing needs guaranteed alignment and shrinks the usable
  address range; a full-width tag needs hardware double-word CAS (e.g. `cmpxchg16b`);
  the tag can in principle wrap. **Crucially, a tag fixes ABA *detection* on the
  shared word - it does not restore provenance.** The reused address is still a new
  object; the tag only stops you from *acting* on the stale view.
- **Hazard pointers (safe memory reclamation).** Each thread owns a few
  single-writer/multi-reader "hazard" slots. Before dereferencing a shared pointer
  it publishes that pointer into a slot and re-validates; a thread that wants to
  free an object first scans every hazard slot and **defers** the free (a retire
  list) if anyone is protecting it. This bounds memory and prevents use-after-free
  and reclamation-ABA, at the cost of a store + fence per protected access and a
  fixed number of simultaneously protected pointers per thread.
- **Epoch-based reclamation (EBR).** A global epoch counter; a thread "pins" the
  current epoch while touching shared structures, and retired memory is tagged with
  the epoch it was retired in. Memory retired in epoch *e* is freed only once every
  thread has been observed past *e* (a grace period of a couple of epochs). Cheaper
  per operation than hazard pointers (just a pinned flag), but a thread that stalls
  while pinned blocks all reclamation - unbounded memory growth. Variants:
  quiescent-state (QSBR) and interval-based reclamation.
- **How these tie back to provenance.** Reclamation schemes (hazard pointers, EBR)
  exist precisely to keep a freed object's *storage alive* - its provenance valid --
  until no thread can still reference it. CAS + a tag keep the shared *word*
  consistent but say nothing about the lifetime of what it points to. That is why a
  correct lock-free stack typically needs **both**: a tag (for ABA on the head word)
  *and* an SMR scheme (for safe reclamation of popped nodes). A `proven` pool or
  arena gives you neither, so concurrency must be layered above them, not assumed.

### 3.5 Safe patterns with `proven`

- **Per-thread arena/pool.** Give each thread its own `proven_arena_t` /
  `proven_pool_t`. No sharing means no race and no cross-thread provenance - the
  simplest correct design, and usually the fastest.
- **Heap for cross-thread alloc/free, but synchronize the objects.** It is fine for
  thread A to allocate and thread B to free via `proven_heap_allocator()`; it is
  *not* fine for both to mutate the same `proven_array_t`/`proven_u8str_t` without a
  lock.
- **Hand off ownership with a happens-before edge.** Transfer a pointer to another
  thread through a mutex, atomic with release/acquire ordering, or a queue (like the
  job system) so that only one thread observes it at a time. This keeps each
  allocation's provenance confined to a single thread and makes the producer's
  writes visible to the consumer.
- **Do not pass borrowed views across threads** unless the owner is guaranteed not
  to grow/move/free for the whole duration of the borrow - and remember a grow here
  always relocates.
- **If you must share an arena/pool, wrap it** in your own mutex (or build a real
  lock-free allocator with the tools in section 7.4); the built-in ones assume a single
  owner at a time.

## 4. Alias layer

### Why a second set of names exists

`proven_u8str_view_slice` is 26 characters. In a file that calls twenty such functions, the prefix
is a third of the line, and the part that varies - the part you actually read - is squeezed into
what is left.

Prefixes are not decoration in C. The language has one global namespace for functions, so a library
that exports `slice` or `create` will eventually collide with something else the program links. The
prefix is what makes a C library safe to combine with others, and it is why every serious C library
has one.

`alias_xcv.h` is the compromise: a shorter `xcv_` spelling for every public symbol, in a header you
opt into. Include it and `xcv_u8str_view_slice` works; do not, and the short names do not exist to
collide with anything.

**The canonical names remain the source of truth** - for the ABI, for this manual, and for the
tests. The alias layer is a spelling, not an API: nothing is exported under the short name that is
not exported under the long one, and a completeness gate (`tests/test_docs_alias_completeness.c`)
fails the build if a public function is ever added without its alias, because an alias layer with
holes is worse than none - a caller who adopts it discovers the gaps one compile error at a time.

Wrong - expecting the aliases without including the header:

```text
#include "proven.h"
xcv_u8str_view_t v;   /* wrong: proven.h does not pull in the alias layer */
```

Wrong - mixing the two spellings for the same idea in one file:

```text
proven_result_u8str_t s = xcv_u8str_create(alloc, 32);   /* wrong: pick one and stay with it */
```

Both compile. Neither is a good idea: a reader now has to know both vocabularies to follow one
function.

Include it after the canonical headers:

```c
#include "proven.h"
#include "proven/alias_xcv.h"

xcv_allocator_t heap = xcv_heap_allocator();
(void)heap;
xcv_println("{}", XCV_ARG(123));
```

Alias design rules:

- Aliases are preprocessor conveniences, not a separate ABI.
- The canonical API remains the source of truth.
- Treat `alias_xcv.h` as a template if a project wants its own shorter local prefix.
- Keep alias tests synchronized when public API names are added or removed.

Alias macro families:

- Formatting: `XCV_ARG`, `XCV_ARG_CSTR`, `XCV_ARG_CSTR_N`, `XCV_FMT_IS_OK`.
- Containers: `XCV_ARRAY_*`, `XCV_RING_*`, `XCV_MAP_*`, `XCV_LIST_*`.
- Errors and arithmetic: `XCV_ERR_*`, `XCV_IS_OK`, `XCV_CKD_*`.
- Coroutines: `XCV_CORO_*`.
- Filesystem and sysio: `xcv_fs_*`, `xcv_print*`, `xcv_scan*` aliases.
- Types and allocators: `xcv_*_t` type aliases and allocator aliases.

For an exhaustive source-grounded alias table, see [Chapter 7: Alias Index](manual-07-alias-xcv-index.md).

## 5. PAL contract

### Why the syscalls are quarantined

Every library that touches an operating system has to decide where the OS-specific code goes. The
usual answer is "wherever it is needed", with `#ifdef _WIN32` sprinkled through the source. That
works, and it has two costs that compound: nobody can tell what the library actually requires from
the OS, and porting means auditing every file.

This library puts all of it in one directory. **`platform/` is the only place that makes a
syscall.** Everything in `src/proven/` is portable C that calls through the PAL, which means:

- **The requirement list is a file listing.** What this library needs from an operating system is
  exactly the set of `proven_sys_*` functions - nothing hidden, nothing discovered late.
- **Porting is bounded.** A new target reimplements `platform/`. Nothing in `src/proven/` changes,
  and the tests that exercise the portable half keep passing.
- **Freestanding is the same mechanism, not a special case.** Build without the hosted PAL files
  and the portable core is what remains. That is why [the freestanding
  guide](manual-freestanding.md) is a list of which files to leave out rather than a separate port.

The PAL is **internal**. `proven_sys_*` functions are not the public API and their signatures may
change; the public wrappers in `fs.h`, `sysio.h`, `time.h` and `random.h` are what you call. The
symbols gate knows this - it exempts the PAL from the "must be documented" requirement precisely
because it is not a surface you are meant to program against.

Wrong - calling the PAL directly from application code:

```text
proven_sys_fs_open(path, flags);   /* wrong: internal. Use proven_fs_open. */
```

You lose the error translation, the argument validation, and any guarantee that the call keeps
working next release.

PAL areas:

- `proven_sys_mem`: heap allocation backend.
- `proven_sys_fs`: files, directories, paths, links, permissions, locks.
- `proven_sys_time`: the wall clock, the monotonic clock, sleep, time breakdown.
- `proven_sys_net`: sockets, readiness, name resolution.
- `proven_sys_env`: environment variables.
- `proven_sys_thread`: threads and synchronization for the job system.
- `proven_sys_io`: standard stream I/O.
- `proven_sys_math`: math helpers where needed.
- `proven_sys_crc`: carry-less multiplication for the CRCs, where the processor has it (since v0.120.0).

Public application code should prefer high-level APIs:

- `proven_fs_*` for filesystem operations.
- `proven_sysio_*` and print/scan macros for console I/O.
- `proven_time_*` for time.
- `proven_job_*` for threaded jobs.

PAL internal exception: thread lifecycle code may need internal platform allocation to keep opaque OS metadata alive across entry points. That exception stays inside PAL code and should not leak into core container APIs.

## 6. Freestanding subset

`PROVEN_FREESTANDING` builds a reduced subset for OS-free or libc-minimal targets. The current freestanding build also defines:

```sh
-DPROVEN_FREESTANDING -DPROVEN_FMT_NO_FLOAT -DPROVEN_NO_U16STR -ffreestanding
```

Available modules in the current freestanding configuration:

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
- `fmt` without floating-point formatting
- `panic`

Excluded or stubbed modules:

- `heap`: compiled, but `proven_heap_allocator()` returns an invalid zero allocator.
- `u16str`: excluded by `PROVEN_NO_U16STR` in the current freestanding build.
- `time`: partial. `src/proven/time.c` is compiled, so `proven_time_breakdown()` and
  the datetime formatters are available, but the clock backend
  (`platform/proven_sys_time.c`) is not - so `proven_time_now()`,
  `proven_time_now_datetime()`, and `proven_time_sleep()` have no implementation to
  link against.
- `fs`, `sysio`, `mmap`, `job`, `net`: hosted/PAL services excluded from the current freestanding subset. A hosted build can also leave `net` out with `-DPROVEN_NO_NET`.

See `manual-freestanding.md` for the exact source list and command examples.

## 7. Cross compilation

### Why the build compiles for targets it cannot run

A library that claims to be portable is making a claim that decays silently. Code that assumed
64-bit pointers, or that `char` is signed, or that unaligned loads are fine, compiles perfectly on
the machine it was written on and breaks on an ARM board six months later - and the commit that
broke it looked harmless.

`./nob cross` compiles the library for every target in a matrix without running anything. The
configured MinGW lanes additionally link a smoke executable. That
sounds weak and is not: **most portability failures are compile-time failures.** A type that is not
the width you assumed, a missing intrinsic, an alignment requirement the target actually enforces,
a header that does not exist there - all of them fail the compiler, on this machine, in seconds,
in the commit that introduced them.

What a compile-only check cannot catch is behaviour: endianness bugs, alignment faults that only
happen at run time, and anything timing-dependent. Those need real hardware or an emulator, and the
matrix does not pretend otherwise. It is the cheap half of portability testing, run on every build,
rather than the expensive half run never.

Cross builds are also where the freestanding profile is exercised for real targets - Cortex-M,
RISC-V and wasm32 among them - so the "no operating system" claim is checked by a compiler rather than by a
paragraph in a guide.

Wrong - treating a green cross matrix as proof the library runs on that target:

```text
/* wrong: ./nob cross compiles and links objects. It does not execute anything.
   Endianness, alignment faults and real timing still need the hardware. */
```

The build driver command is:

```sh
./nob cross -build-root build-out/proven_c_lib
```

Current target categories:

- Native GCC hosted.
- Native Clang hosted when available.
- Linux AArch64 hosted compile-only.
- Linux ARM hard-float hosted compile-only.
- Linux i686 hosted compile-only through `i686-linux-gnu-gcc` or `gcc -m32`.
- Windows x86_64 and i686 WinAPI compile-and-link smoke checks through MinGW.
- ARM Cortex-M freestanding compile-only.
- RISC-V ELF freestanding compile-only.

Rules:

- Missing optional compilers are skipped.
- Real compile errors fail the command.
- Cross builds are compile-only except for the configured MinGW compile-and-link smoke; none is
  runtime verification.
- Runtime behavior still needs a target runner, emulator, device, or OS environment.

## 8. Examples and misuse cases

### Coroutine macros must not share one source line

Wrong:

```text
PROVEN_CORO_YIELD(&c->coro); PROVEN_CORO_YIELD(&c->coro);
/* wrong: both use the same __LINE__ value */
```

Correct:

```text
PROVEN_CORO_YIELD(&c->coro);
PROVEN_CORO_YIELD(&c->coro);
```

### Coroutine local variables are ordinary locals

A stackless coroutine returns to the caller. Any local variable whose value must survive across yields should live in the coroutine state object, not as an automatic local inside the coroutine function.

Wrong:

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

Correct:

```text
typedef struct Task {
proven_coro_t coro;
int temporary;
} Task;
```

### Job destroy must not race with submitters

Wrong:

```text
/* thread A */
proven_job_system_destroy(sys);

/* thread B at the same time */
proven_job_submit(sys, work, arg); /* wrong: external synchronization missing */
```

Correct:

```text
proven_job_system_close(sys); /* may race with submit and makes it return false */
join_producer_threads();      /* no producer can access sys after this point */
proven_job_system_destroy(sys);
```

### Job argument lifetime

Wrong:

```text
void submit_bad(proven_job_sys_t *sys) {
int value = 10;
proven_job_submit(sys, work, &value);
} /* wrong: value may be dead before work runs */
```

Correct:

```text
JobData *data = allocate_job_data();
proven_job_submit(sys, work_and_free_data, data);
```

### Alias layer should not hide canonical docs

Wrong:

```text
/* Document only xcv_map_t and forget proven_map_t. */
```

Correct: document canonical `proven_` API first, then mention aliases as optional local spelling.

### Worked example: the bounded job system

Compiled and run by the test suite. Note the ordering the contract requires: submit, then close, then destroy. `proven_job_system_destroy` must not race with `proven_job_submit`.

<!-- example: manual/examples/en/ex_06_job.c -->
```c
#include <stdatomic.h>

/*
 * The job system: worker threads plus a bounded atomic MPMC queue. Idle workers
 * park on platform synchronization. It orders the *handoff* of work - it does
 * not synchronize the data the work touches. That is why the counter below is
 * an atomic and not a plain int: two jobs incrementing the same variable is a
 * data race unless the caller says otherwise.
 *
 * The lifecycle is a straight line, and it is not optional:
 *
 *     init -> submit... -> close -> destroy
 *
 * destroy must not race with submit. Nothing in the library enforces that; the
 * caller has to stop its producers first. Here there is only one producer - this
 * thread - so "stop the producers" means "finish the submit loop before closing".
 */

#define JOB_COUNT 64

static void increment(void *arg) {
    atomic_int *counter = arg;
    /* relaxed is enough: we only need the total to be right, not to order anything
     * against it. The join inside destroy is what publishes the result to us. */
    atomic_fetch_add_explicit(counter, 1, memory_order_relaxed);
}

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    proven_job_sys_t *sys = NULL;
    /* Queue capacity must be a power of two - the ring maps a sequence number to a
     * slot with a mask. Sized above JOB_COUNT so a submit cannot find the ring
     * full even if every worker is still starting up. */
    proven_err_t err = proven_job_system_init(alloc, 4, 128, &sys);
    EXAMPLE_REQUIRE(proven_is_ok(err), "starting a job system with 4 workers should succeed");
    if (!proven_is_ok(err)) return 1;

    /* Lives until after destroy: a job's arg must outlive the job, and jobs run
     * until destroy has drained the queue. */
    atomic_int counter = 0;

    proven_size_t submitted = 0;
    for (proven_size_t i = 0; i < JOB_COUNT; ++i) {
        /* submit returns false when the ring is full or the system is closed. It
         * never waits for queue capacity and never drops work silently; its wake
         * path may briefly enter platform synchronization. Ignoring the answer is
         * how you lose jobs, which is why it is [[nodiscard]]. */
        if (!proven_job_submit(sys, increment, &counter)) {
            /* A real caller would back off and retry, or run the job inline with
             * proven_job_execute_one. Here a full ring means the sizing above is
             * wrong, so say so rather than paper over it. */
            EXAMPLE_REQUIRE(false, "the queue was sized to hold every job");
            break;
        }
        ++submitted;
    }

    /* This thread is the only producer, and it is done submitting - so it is safe
     * to close. close makes every later submit fail; jobs already queued still run. */
    proven_job_system_close(sys);

    /* destroy blocks until the queue is empty and every worker has been joined.
     * That join is the synchronization point: after destroy returns, every memory
     * effect of every job is visible to this thread. Reading `counter` before this
     * line would be reading a value the workers are still writing. */
    proven_job_system_destroy(sys);

    int ran = atomic_load(&counter);
    EXAMPLE_REQUIRE(submitted == JOB_COUNT, "every job should have been accepted");
    EXAMPLE_REQUIRE(ran == (int)submitted, "every submitted job should have run exactly once");

    printf("submitted %zu jobs, %d ran\n", (size_t)submitted, ran);

    return EXAMPLE_OK();
}
```

### Worked example: a stackless coroutine

Compiled and run by the test suite. The rule that catches everyone: locals do not survive a yield, so every piece of state the coroutine needs across a suspension has to live in its struct.

<!-- example: manual/examples/en/ex_06_coro.c -->
```c
/*
 * A stackless coroutine is a switch statement in disguise: BEGIN opens a
 * switch on the saved state, each YIELD records __LINE__ as a resume label and
 * *returns*, and the next call re-enters the function from the top and jumps
 * straight back to that label.
 *
 * Everything that follows comes from that one fact:
 *
 *   - Locals do NOT survive a yield. The function returned; its stack frame is
 *     gone. Anything that must persist lives in the coroutine's own struct - which
 *     is what `value` and `remaining` are doing below.
 *   - Two coroutine macros must not share a source line (they would collide on
 *     __LINE__).
 *   - It cannot yield from a helper it calls: there is no stack to suspend.
 *
 * The payoff is that a suspended coroutine costs exactly its struct - four bytes
 * of state plus whatever you put next to it - and no thread, no stack, no context
 * switch.
 */

typedef struct {
    proven_coro_t coro;
    /* The generator's state. These would be `int i` locals in a normal loop; here
     * they have to be fields, or they would be reset to their initial values on
     * every resume and the loop would never end. */
    int value;
    int remaining;
} ex_squares_t;

/* A coroutine returns proven_i32: 0 = suspended (call me again), 1 = done. */
static proven_i32 squares_next(ex_squares_t *g) {
    PROVEN_CORO_BEGIN(&g->coro);

    g->remaining = 5;
    g->value = 1;

    while (g->remaining > 0) {
        g->value = g->value * g->value;
        PROVEN_CORO_YIELD(&g->coro);      /* the caller reads g->value here */
        g->value = g->value + 1;          /* resumes exactly on this line */
        g->remaining -= 1;
    }

    PROVEN_CORO_END(&g->coro);
}

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* The coroutine owns no memory, so there is nothing to destroy - but the values
     * it produces have to go somewhere, and that string does have an owner. */
    proven_result_u8str_t out = proven_u8str_create(alloc, 32);
    EXAMPLE_REQUIRE(proven_is_ok(out.err), "creating the output string should succeed");
    if (!proven_is_ok(out.err)) return 1;

    ex_squares_t gen = {0};
    PROVEN_CORO_INIT(&gen.coro);   /* unconditional, exactly once, before the first call */

    int produced = 0;
    int last = 0;

    /* Drive it to completion. squares_next returns 1 on the call that runs off the
     * end of the body - that call produces no value, so the loop body only runs
     * while it returned 0. */
    while (!squares_next(&gen)) {
        proven_fmt_result_t r = proven_u8str_append_fmt_grow(alloc, &out.value, "{} ",
                                                             PROVEN_ARG(gen.value));
        EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "appending a generated value should succeed");
        last = gen.value;
        ++produced;
    }

    /* Done is sticky: the state is -1 and stays there. Calling it again would just
     * return 1 without re-running the body. */
    EXAMPLE_REQUIRE(PROVEN_CORO_IS_DONE(&gen.coro), "the generator should have finished");
    EXAMPLE_REQUIRE(squares_next(&gen) == 1, "a finished coroutine stays finished");

    /* 1, then (1+1)^2 = 4, then (4+1)^2 = 25, then 676, then 458329. */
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

### Worked example: a coroutine that waits for another

Compiled and run by the test suite. Each `EXAMPLE_REQUIRE` is one call of the parent and what it
must have done: the reader takes its bytes as they come, is stepped exactly once per call, and
the parent publishes the length in the same call that completes the reader - also when the
length is zero.

<!-- example: manual/examples/en/ex_06_coro_await.c -->
```c
/*
 * A coroutine that waits for another: the parent puts the child's step function
 * in PROVEN_CORO_AWAIT's condition. AWAIT evaluates the condition on every visit,
 * the first one included, so each call of the parent steps the child once, and
 * the parent goes on in the same call that completes the child.
 *
 * The child here reads a two-byte big-endian length as the bytes arrive. It takes
 * the first byte as soon as it is there and keeps it in its struct - a local would
 * not survive the suspension - then waits for the second.
 *
 * Two rules:
 *   - One driver. Only the parent steps the child. A caller that also stepped it
 *     would advance it twice for one input.
 *   - Done is sticky. After END the state is -1, which matches no case: a later
 *     call skips the body and returns 1 again.
 *
 * And one trap: AWAIT(PROVEN_CORO_IS_DONE(&child)) would never step the child,
 * since the caller steps only the parent. The child's return value is the signal,
 * and it says "done" even for a length of zero.
 */

typedef struct {
    proven_coro_t coro;
    const unsigned char *in;    /* the input so far, written by the caller */
    int available;              /* how many bytes of `in` there are */
    int taken;                  /* how many the reader has used */
    int high;                   /* the first byte, kept across the suspension */
    int length;                 /* the result */
    int steps;                  /* how many times it was stepped (for the checks) */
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
    int length;                 /* published by the parent; -1 until then */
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
    PROVEN_CORO_INIT(&q->coro);         /* both, once, before the first call */
    PROVEN_CORO_INIT(&q->reader.coro);
}

int main(void) {
    static const unsigned char bytes[] = { 0x01, 0x02 };
    request_t q;
    request_init(&q, bytes, 0);

    /* Each block is one call of the parent; the caller only adds input. */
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

    /* All the input there before the first call: one call does it all. */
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
