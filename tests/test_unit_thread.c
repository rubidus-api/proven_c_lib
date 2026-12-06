/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* RFC-0063: threads, mutex, condition, once. Meant to be run under TSan too. */

static int g_panics;
static void on_panic(const char *msg) { (void)msg; g_panics++; }

static atomic_int g_ran;
static void count(void *ctx) { (void)ctx; atomic_fetch_add(&g_ran, 1); }

static proven_thread_t g_self;
static proven_err_t g_self_join;
static proven_mutex_t g_self_go;
static void join_self(void *ctx) { (void)ctx; proven_mutex_lock(&g_self_go); proven_mutex_unlock(&g_self_go); g_self_join = proven_thread_join(&g_self); }

static proven_mutex_t g_m;
static long g_n;
static void add(void *ctx) { for (int i = 0; i < *(int *)ctx; ++i) { proven_mutex_lock(&g_m); g_n++; proven_mutex_unlock(&g_m); } }
static atomic_int g_got;
static void try_it(void *ctx) { (void)ctx; if (proven_mutex_try_lock(&g_m)) { atomic_store(&g_got, 1); proven_mutex_unlock(&g_m); } else atomic_store(&g_got, 2); }
static void unlock_it(void *ctx) { (void)ctx; proven_mutex_unlock(&g_m); }

/* A bounded queue, two putting and two taking. */
enum { ROOM = 8, EACH = 50000 };
static proven_cond_t g_space, g_items;
static int g_q[ROOM], g_head, g_len, g_puts, g_takes;
static long long g_sum;
static void put(void *ctx) {
    (void)ctx;
    for (;;) {
        proven_mutex_lock(&g_m);
        while (g_len == ROOM && g_puts < 2 * EACH) proven_cond_wait(&g_space, &g_m);
        if (g_puts == 2 * EACH) { proven_cond_broadcast(&g_space); proven_mutex_unlock(&g_m); return; }
        g_q[(g_head + g_len++) % ROOM] = ++g_puts;
        proven_cond_signal(&g_items);
        proven_mutex_unlock(&g_m);
    }
}
static void take(void *ctx) {
    (void)ctx;
    for (;;) {
        proven_mutex_lock(&g_m);
        while (g_len == 0 && g_takes < 2 * EACH) proven_cond_wait(&g_items, &g_m);
        if (g_takes == 2 * EACH) { proven_cond_broadcast(&g_items); proven_mutex_unlock(&g_m); return; }
        g_sum += g_q[g_head];
        g_head = (g_head + 1) % ROOM;
        g_len--;
        if (++g_takes == 2 * EACH) proven_cond_broadcast(&g_items);
        proven_cond_signal(&g_space);
        proven_mutex_unlock(&g_m);
    }
}

static bool g_go;
static int g_waiting, g_woken;
static void wait_go(void *ctx) {
    (void)ctx;
    proven_mutex_lock(&g_m);
    g_waiting++;
    while (!g_go) proven_cond_wait(&g_items, &g_m);
    g_woken++;
    proven_mutex_unlock(&g_m);
}

static void wait_far(void *ctx) {
    (void)ctx;
    proven_mutex_lock(&g_m);
    g_waiting++;
    bool in_time = true;
    while (!g_go && in_time) in_time = proven_cond_wait_until(&g_items, &g_m, INT64_MAX);
    g_woken += in_time;
    proven_mutex_unlock(&g_m);
}

static proven_once_t g_once, g_inner;
static int g_once_ran, g_once_value;
static atomic_int g_early;
static void inner(void *ctx) { *(int *)ctx = 7; }
static void slow(void *ctx) { (void)ctx; int v = 0; proven_once(&g_inner, inner, &v); proven_time_sleep(30); g_once_ran++; g_once_value = 42 + (v != 7); }
static void once_it(void *ctx) { (void)ctx; proven_once(&g_once, slow, NULL); if (g_once_value != 42) atomic_fetch_add(&g_early, 1); }

/* A reader that meets `done` only: nothing but once itself orders its read after the write. */
static proven_once_t g_fast;
static int g_plain;
static atomic_int g_hint;
static void set_plain(void *ctx) { (void)ctx; g_plain = 9; }
static void fast_write(void *ctx) { (void)ctx; proven_once(&g_fast, set_plain, NULL); atomic_store_explicit(&g_hint, 1, memory_order_relaxed); }
static void fast_read(void *ctx) {
    while (atomic_load_explicit(&g_hint, memory_order_relaxed) == 0) proven_thread_yield();
    proven_once(&g_fast, set_plain, NULL);
    *(int *)ctx = g_plain;
}

int main(void) {
    PROVEN_TEST_SUITE("threads", "RFC-0063: create and join, a mutex, a condition, once; wrong use is seen.", "Inspect src/proven/thread.c and platform/proven_sys_lock.c.");
    proven_set_panic_handler(on_panic);
    (void)g_panics;

    PROVEN_TEST_SECTION("threads", "Create, join, options, refusals.", "proven_thread_create and _join.");
    {
        proven_thread_t t = { 0 };
        PROVEN_TEST_ASSERT(proven_thread_hardware_count() >= 1, "at least one processor", "");
        PROVEN_TEST_ASSERT(proven_thread_join(&t) == PROVEN_ERR_INVALID_STATE && proven_thread_join(NULL) == PROVEN_ERR_INVALID_ARG, "nothing to join", "");
        PROVEN_TEST_ASSERT(proven_thread_create(NULL, NULL, count, NULL) == PROVEN_ERR_INVALID_ARG && proven_thread_create(&t, NULL, NULL, NULL) == PROVEN_ERR_INVALID_ARG, "NULL", "");
        for (int i = 0; i < 500; ++i) PROVEN_TEST_ASSERT(proven_thread_create(&t, NULL, count, NULL) == PROVEN_OK && proven_thread_join(&t) == PROVEN_OK, "one after another", "");
        PROVEN_TEST_ASSERT(atomic_load(&g_ran) == 500 && proven_thread_join(&t) == PROVEN_ERR_INVALID_STATE, "each ran; joined once", "");
        static proven_thread_t many[64];
        int made = 0;
        for (int i = 0; i < 64; ++i) made += proven_thread_create(&many[i], NULL, count, NULL) == PROVEN_OK;
        for (int i = 0; i < 64; ++i) PROVEN_TEST_ASSERT(proven_thread_join(&many[i]) == PROVEN_OK, "joined", "");
        PROVEN_TEST_ASSERT(made == 64 && atomic_load(&g_ran) == 564, "64 at once", "");
        const proven_thread_options_t o = { .stack_bytes = 300001, .name = "a name longer than fifteen bytes" };
        PROVEN_TEST_ASSERT(proven_thread_create(&t, &o, count, NULL) == PROVEN_OK && strcmp(t.name, "a name longer t") == 0, "a stack and a name, of which fifteen bytes", "");
        PROVEN_TEST_ASSERT(proven_thread_create(&t, NULL, count, NULL) == PROVEN_ERR_INVALID_STATE, "running: not created again", "");
        PROVEN_TEST_ASSERT(proven_thread_join(&t) == PROVEN_OK, "joined", "");
        const proven_thread_options_t huge = { .stack_bytes = (proven_size_t)-1 };
        PROVEN_TEST_ASSERT(proven_thread_create(&t, &huge, count, NULL) == PROVEN_ERR_OUT_OF_BOUNDS && proven_thread_join(&t) == PROVEN_ERR_INVALID_STATE, "a stack of all there is", "");
#if !defined(_WIN32) && !defined(_WIN64)
        const proven_thread_options_t tiny = { .stack_bytes = 1 };
        PROVEN_TEST_ASSERT(proven_thread_create(&t, &tiny, count, NULL) == PROVEN_ERR_OUT_OF_BOUNDS, "a page is no stack", "");
#endif
        PROVEN_TEST_ASSERT(proven_mutex_init(&g_self_go) == PROVEN_OK, "a mutex", "");
        proven_mutex_lock(&g_self_go);
        PROVEN_TEST_ASSERT(proven_thread_create(&g_self, NULL, join_self, NULL) == PROVEN_OK, "one that joins itself", "");
        proven_mutex_unlock(&g_self_go);
        PROVEN_TEST_ASSERT(proven_thread_join(&g_self) == PROVEN_OK && g_self_join == PROVEN_ERR_INVALID_STATE, "is refused, and joined here", "");
        proven_mutex_destroy(&g_self_go);
        proven_thread_yield();
    }

    PROVEN_TEST_SECTION("mutex", "A counter, try_lock, wrong use.", "proven_sys_lock_*.");
    {
        PROVEN_TEST_ASSERT(proven_mutex_init(&g_m) == PROVEN_OK && proven_mutex_init(NULL) == PROVEN_ERR_INVALID_ARG, "init", "");
        proven_thread_t t[8] = { 0 };
        int each = 20000;
        for (int i = 0; i < 8; ++i) PROVEN_TEST_ASSERT(proven_thread_create(&t[i], NULL, add, &each) == PROVEN_OK, "a thread", "");
        for (int i = 0; i < 8; ++i) PROVEN_TEST_ASSERT(proven_thread_join(&t[i]) == PROVEN_OK, "joined", "");
        PROVEN_TEST_ASSERT(g_n == 8L * each, "eight threads added one at a time", "");
        proven_mutex_lock(&g_m);
        PROVEN_TEST_ASSERT(proven_thread_create(&t[0], NULL, try_it, NULL) == PROVEN_OK && proven_thread_join(&t[0]) == PROVEN_OK && atomic_load(&g_got) == 2, "try_lock, held: no", "");
        PROVEN_TEST_ASSERT(!proven_mutex_try_lock(&g_m), "nor by the holder", "");
        proven_mutex_unlock(&g_m);
        PROVEN_TEST_ASSERT(proven_thread_create(&t[0], NULL, try_it, NULL) == PROVEN_OK && proven_thread_join(&t[0]) == PROVEN_OK && atomic_load(&g_got) == 1, "free: yes", "");
#if !defined(NDEBUG) && !defined(__SANITIZE_THREAD__)
        g_panics = 0;
        proven_mutex_unlock(&g_m);
        PROVEN_TEST_ASSERT(g_panics == 1, "unlocking what is not held: a panic", "");
        proven_mutex_lock(&g_m);
        proven_mutex_lock(&g_m);
        PROVEN_TEST_ASSERT(g_panics == 2, "locking it twice: a panic, not a hang", "");
        PROVEN_TEST_ASSERT(proven_thread_create(&t[0], NULL, unlock_it, NULL) == PROVEN_OK && proven_thread_join(&t[0]) == PROVEN_OK && g_panics == 3, "unlocking another's: a panic", "");
        proven_mutex_unlock(&g_m);
        PROVEN_TEST_ASSERT(proven_mutex_try_lock(&g_m) && g_panics == 3, "and it works still", "");
        proven_mutex_unlock(&g_m);
        g_panics = 0;
        proven_mutex_lock(NULL); proven_mutex_unlock(NULL);
        PROVEN_TEST_ASSERT(!proven_mutex_try_lock(NULL) && g_panics == 3, "NULL", "");
        proven_mutex_destroy(NULL);
#else
        (void)unlock_it;
#endif
    }

    PROVEN_TEST_SECTION("condition", "A bounded queue, broadcast, a deadline, wrong use.", "proven_sys_cond_*.");
    {
        PROVEN_TEST_ASSERT(proven_cond_init(&g_space) == PROVEN_OK && proven_cond_init(&g_items) == PROVEN_OK && proven_cond_init(NULL) == PROVEN_ERR_INVALID_ARG, "init", "");
        proven_thread_t t[4] = { 0 };
        for (int i = 0; i < 4; ++i) PROVEN_TEST_ASSERT(proven_thread_create(&t[i], NULL, i < 2 ? put : take, NULL) == PROVEN_OK, "a thread", "");
        for (int i = 0; i < 4; ++i) PROVEN_TEST_ASSERT(proven_thread_join(&t[i]) == PROVEN_OK, "joined", "");
        PROVEN_TEST_ASSERT(g_puts == 2 * EACH && g_takes == 2 * EACH && g_len == 0 && g_sum == (long long)EACH * (2 * EACH + 1), "100,000 went through eight places, each once", "");
        for (int i = 0; i < 4; ++i) PROVEN_TEST_ASSERT(proven_thread_create(&t[i], NULL, wait_go, NULL) == PROVEN_OK, "a thread", "");
        for (bool all = false; !all;) { proven_mutex_lock(&g_m); all = g_waiting == 4; proven_mutex_unlock(&g_m); proven_thread_yield(); }
        proven_mutex_lock(&g_m);
        g_go = true;
        proven_cond_broadcast(&g_items);
        proven_mutex_unlock(&g_m);
        for (int i = 0; i < 4; ++i) PROVEN_TEST_ASSERT(proven_thread_join(&t[i]) == PROVEN_OK, "joined", "");
        PROVEN_TEST_ASSERT(g_woken == 4, "a broadcast wakes all that wait", "");

        proven_mutex_lock(&g_m);
        PROVEN_TEST_ASSERT(!proven_cond_wait_until(&g_items, &g_m, 0) && !proven_cond_wait_until(&g_items, &g_m, -5) && !proven_cond_wait_until(&g_items, &g_m, INT64_MIN), "a time long past: at once", "");
        const proven_time_t start = proven_time_monotonic_now(), due = start + 50 * (proven_time_t)1000000;
        while (proven_cond_wait_until(&g_items, &g_m, due)) { }
        PROVEN_TEST_ASSERT(proven_time_monotonic_now() >= due, "fifty milliseconds, and not less", "");
        proven_mutex_unlock(&g_m);
        g_go = false; g_waiting = 0; g_woken = 0;
        PROVEN_TEST_ASSERT(proven_thread_create(&t[0], NULL, wait_go, NULL) == PROVEN_OK, "a thread", "");
        for (bool all = false; !all;) { proven_mutex_lock(&g_m); all = g_waiting == 1; proven_mutex_unlock(&g_m); proven_thread_yield(); }
        proven_mutex_lock(&g_m); g_go = true; proven_mutex_unlock(&g_m);
        proven_cond_signal(&g_items);
        PROVEN_TEST_ASSERT(proven_thread_join(&t[0]) == PROVEN_OK && g_woken == 1, "signalled without the mutex", "");
        /* The far end of the type is a wait, not an overflow: woken from it. */
        g_go = false; g_waiting = 0; g_woken = 0;
        PROVEN_TEST_ASSERT(proven_thread_create(&t[0], NULL, wait_far, NULL) == PROVEN_OK, "a thread", "");
        for (bool all = false; !all;) { proven_mutex_lock(&g_m); all = g_waiting == 1; proven_mutex_unlock(&g_m); proven_thread_yield(); }
        proven_time_sleep(20);
        proven_mutex_lock(&g_m); PROVEN_TEST_ASSERT(g_woken == 0, "it waits", ""); g_go = true; proven_mutex_unlock(&g_m);
        proven_cond_signal(&g_items);
        PROVEN_TEST_ASSERT(proven_thread_join(&t[0]) == PROVEN_OK && g_woken == 1, "until the last time there is: woken before", "");
#if !defined(NDEBUG) && !defined(__SANITIZE_THREAD__)
        g_panics = 0;
        proven_cond_wait(&g_items, &g_m);
        PROVEN_TEST_ASSERT(g_panics == 1, "waiting without the mutex: a panic", "");
        (void)proven_cond_wait_until(&g_items, &g_m, 0);
        PROVEN_TEST_ASSERT(g_panics == 2, "and until a time", "");
#endif
        proven_cond_signal(NULL); proven_cond_broadcast(NULL); proven_cond_destroy(NULL);
        proven_cond_destroy(&g_space); proven_cond_destroy(&g_items);
    }
    proven_mutex_destroy(&g_m);

    PROVEN_TEST_SECTION("once", "Sixteen threads, one run, finished before any returns; another once inside.", "proven_once.");
    {
        proven_thread_t t[16] = { 0 };
        for (int i = 0; i < 16; ++i) PROVEN_TEST_ASSERT(proven_thread_create(&t[i], NULL, once_it, NULL) == PROVEN_OK, "a thread", "");
        for (int i = 0; i < 16; ++i) PROVEN_TEST_ASSERT(proven_thread_join(&t[i]) == PROVEN_OK, "joined", "");
        PROVEN_TEST_ASSERT(g_once_ran == 1 && g_once_value == 42 && atomic_load(&g_early) == 0, "run once, and over before any returned", "");
        proven_once(&g_once, slow, NULL);
        proven_once(NULL, slow, NULL); proven_once(&g_once, NULL, NULL);
        PROVEN_TEST_ASSERT(g_once_ran == 1, "not again", "");
        int saw = 0;
        PROVEN_TEST_ASSERT(proven_thread_create(&t[0], NULL, fast_read, &saw) == PROVEN_OK && proven_thread_create(&t[1], NULL, fast_write, NULL) == PROVEN_OK, "threads", "");
        PROVEN_TEST_ASSERT(proven_thread_join(&t[0]) == PROVEN_OK && proven_thread_join(&t[1]) == PROVEN_OK && saw == 9, "what it wrote is seen without the lock", "");
    }

    PROVEN_TEST_PASS("threads, a mutex, a condition and once do what they say, and wrong use is seen.");
    return 0;
}
