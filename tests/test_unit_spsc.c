/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#if PROVEN_SPSC_LOCK_FREE
extern void proven_spsc_set_indices_for_test_(proven_spsc_t *q, proven_size_t start);
#endif

/* RFC-0079 phase 3: the single-producer single-consumer queue. Meant to be run under TSan too. */

/* An allocator that counts and can refuse, over the heap. */
typedef struct { proven_allocator_t heap; long live; bool refuse; proven_size_t last_align; } track_t;
static proven_result_mem_mut_t t_alloc(void *ctx, proven_size_t size, proven_size_t align) {
    track_t *t = ctx;
    if (t->refuse) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    proven_result_mem_mut_t r = t->heap.alloc_fn(t->heap.ctx, size, align);
    if (PROVEN_IS_OK(r.err)) { t->live++; t->last_align = align; }
    return r;
}
static proven_result_mem_mut_t t_realloc(void *ctx, void *p, proven_size_t old, proven_size_t size, proven_size_t align) {
    track_t *t = ctx;
    return t->heap.realloc_fn(t->heap.ctx, p, old, size, align);
}
static void t_free(void *ctx, void *p) {
    track_t *t = ctx;
    if (p) t->live--;
    t->heap.free_fn(t->heap.ctx, p);
}

/* The element the threads pass: a sequence number and a value made from it, so a lost, doubled,
 * reordered or torn element shows. */
typedef struct { proven_u64 seq; proven_u64 check; proven_u32 pad[6]; } item_t;
static proven_u64 mix(proven_u64 x) { x ^= x >> 33; x *= 0xff51afd7ed558ccdull; x ^= x >> 33; return x; }

enum { N_ITEMS = 2000000 };
typedef struct { proven_spsc_t *q; proven_u64 n; bool batched; atomic_bool fail; proven_u64 got; proven_u64 busy, empty; } run_t;

static void producer(void *ctx) {
    run_t *r = ctx;
    item_t batch[37];
    proven_u64 i = 0;
    while (i < r->n) {
        if (r->batched) {
            proven_size_t k = 0;
            for (; k < 37 && i + k < r->n; ++k) batch[k] = (item_t){ .seq = i + k, .check = mix(i + k), .pad = { (proven_u32)(i + k) } };
            proven_size_t done = 0;
            while (done < k) {
                proven_size_t put = proven_spsc_push_n(r->q, batch + done, k - done);
                if (put == 0) { r->busy++; proven_thread_yield(); }
                done += put;
            }
            i += k;
        } else {
            item_t it = { .seq = i, .check = mix(i), .pad = { (proven_u32)i } };
            proven_err_t e;
            while ((e = proven_spsc_push(r->q, &it)) == PROVEN_ERR_BUSY) { r->busy++; proven_thread_yield(); }
            if (e != PROVEN_OK) { atomic_store(&r->fail, true); return; }
            ++i;
        }
    }
}

static void consumer(void *ctx) {
    run_t *r = ctx;
    item_t batch[23];
    proven_u64 next = 0;
    while (next < r->n) {
        proven_size_t k;
        if (r->batched) {
            k = proven_spsc_pop_n(r->q, batch, 23);
        } else {
            proven_err_t e = proven_spsc_pop(r->q, batch);
            if (e != PROVEN_OK && e != PROVEN_ERR_EOF) { atomic_store(&r->fail, true); return; }
            k = e == PROVEN_OK;
        }
        if (k == 0) { r->empty++; proven_thread_yield(); continue; }
        for (proven_size_t j = 0; j < k; ++j, ++next)
            if (batch[j].seq != next || batch[j].check != mix(next) || batch[j].pad[0] != (proven_u32)next) { atomic_store(&r->fail, true); return; }
    }
    r->got = next;
}

static bool run_pair(proven_size_t cap, proven_u64 n, bool batched, proven_u64 *busy, proven_u64 *empty) {
    run_t r = { .n = n, .batched = batched };
    if (proven_spsc_create(proven_heap_allocator(), cap, sizeof(item_t), alignof(item_t), &r.q) != PROVEN_OK) return false;
    atomic_init(&r.fail, false);
    proven_thread_t a = { 0 }, b = { 0 };
    bool ok = proven_thread_create(&a, NULL, producer, &r) == PROVEN_OK;
    ok = proven_thread_create(&b, NULL, consumer, &r) == PROVEN_OK && ok;
    ok = proven_thread_join(&a) == PROVEN_OK && ok;
    ok = proven_thread_join(&b) == PROVEN_OK && ok;
    ok = ok && !atomic_load(&r.fail) && r.got == n && proven_spsc_size_approx(r.q) == 0;
    *busy += r.busy;
    *empty += r.empty;
    proven_spsc_destroy(r.q);
    return ok;
}

int main(void) {
    PROVEN_TEST_SUITE("spsc.h: a queue two threads share without a lock",
                      "RFC-0079 phase 3 (D-112): one producer and one consumer, no lock, no allocation after create; full is BUSY, empty is EOF; every element arrives once, in order, whole.",
                      "Inspect src/proven/spsc.c: a lost or doubled element is an index stored before its slot was written (release) or read before the other's index (acquire).");
    track_t tr = { .heap = proven_heap_allocator() };
    const proven_allocator_t alloc = { .ctx = &tr, .alloc_fn = t_alloc, .realloc_fn = t_realloc, .free_fn = t_free };

    PROVEN_TEST_SECTION("one thread", "Create, rounding, order, full and empty, the batch calls, refusals.", "proven_spsc_create, _push, _pop, _push_n, _pop_n.");
    {
        proven_spsc_t *q = (proven_spsc_t *)1;
#if !PROVEN_SPSC_LOCK_FREE
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, 4, 4, 4, &q) == PROVEN_ERR_UNSUPPORTED && q == NULL, "no lock-free atomics: UNSUPPORTED", "");
        PROVEN_TEST_PASS("spsc.h: no lock-free size_t atomics on this target; create refuses");
        return 0;
#endif
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, 0, 4, 4, &q) == PROVEN_ERR_INVALID_ARG && q == NULL, "capacity 0", "");
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, 4, 0, 4, &q) == PROVEN_ERR_INVALID_ARG, "element size 0", "");
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, 4, PROVEN_SPSC_MAX_ELEM_SIZE + 1u, 4, &q) == PROVEN_ERR_INVALID_ARG, "element too large", "");
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, 4, 4, 3, &q) == PROVEN_ERR_INVALID_ARG && proven_spsc_create(alloc, 4, 4, 8192, &q) == PROVEN_ERR_INVALID_ARG, "alignment not a power of two, or over 4096", "");
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, 4, 4, 4, NULL) == PROVEN_ERR_INVALID_ARG && proven_spsc_create((proven_allocator_t){ 0 }, 4, 4, 4, &q) == PROVEN_ERR_INVALID_ARG, "no out, no allocator", "");
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, ((proven_size_t)-1) / 2u + 2u, 4, 4, &q) == PROVEN_ERR_OVERFLOW && q == NULL, "a capacity past every power of two", "");
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, ((proven_size_t)-1) / 8u, 64, 4, &q) == PROVEN_ERR_OVERFLOW && q == NULL, "a block past a size", "");
        tr.refuse = true;
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, 4, 4, 4, &q) == PROVEN_ERR_NOMEM && q == NULL, "the allocator's refusal", "");
        tr.refuse = false;
        PROVEN_TEST_ASSERT(tr.live == 0, "nothing allocated by a refusal", "");

        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, 5, sizeof(int), alignof(int), &q) == PROVEN_OK && proven_spsc_capacity(q) == 8 && tr.live == 1 && tr.last_align >= 64,
                           "5 becomes 8; one block, on a cache line or more", "");
        int v = 0, out = -1;
        PROVEN_TEST_ASSERT(proven_spsc_pop(q, &out) == PROVEN_ERR_EOF && out == -1 && proven_spsc_size_approx(q) == 0, "empty: EOF, out untouched", "");
        for (int round = 0; round < 5; ++round) {   /* the indexes go round several times */
            bool ok = true;
            for (v = 0; v < 8; ++v) ok = ok && proven_spsc_push(q, &(int){ round * 100 + v }) == PROVEN_OK;
            ok = ok && proven_spsc_push(q, &v) == PROVEN_ERR_BUSY && proven_spsc_size_approx(q) == 8;
            for (v = 0; v < 8; ++v) ok = ok && proven_spsc_pop(q, &out) == PROVEN_OK && out == round * 100 + v;
            ok = ok && proven_spsc_pop(q, &out) == PROVEN_ERR_EOF;
            PROVEN_TEST_ASSERT(ok, "eight in, the ninth BUSY, eight out in order, then EOF", "");
        }
        PROVEN_TEST_ASSERT(proven_spsc_push(q, &v) == PROVEN_OK && proven_spsc_pop(q, NULL) == PROVEN_OK && proven_spsc_size_approx(q) == 0, "a pop into NULL drops it", "");
        PROVEN_TEST_ASSERT(proven_spsc_push(NULL, &v) == PROVEN_ERR_INVALID_ARG && proven_spsc_push(q, NULL) == PROVEN_ERR_INVALID_ARG && proven_spsc_pop(NULL, &out) == PROVEN_ERR_INVALID_ARG,
                           "NULL", "");
        PROVEN_TEST_ASSERT(proven_spsc_push_n(q, NULL, 3) == 0 && proven_spsc_push_n(NULL, &v, 1) == 0 && proven_spsc_pop_n(NULL, &out, 1) == 0 && proven_spsc_size_approx(NULL) == 0 && proven_spsc_capacity(NULL) == 0,
                           "NULL in the batch calls and the queries", "");

        int in[12], got[12];
        for (int i = 0; i < 12; ++i) in[i] = 1000 + i;
        PROVEN_TEST_ASSERT(proven_spsc_push_n(q, in, 5) == 5 && proven_spsc_pop_n(q, got, 3) == 3 && memcmp(got, in, 3 * sizeof(int)) == 0, "five in, three out", "");
        PROVEN_TEST_ASSERT(proven_spsc_push_n(q, in + 5, 7) == 6 && proven_spsc_size_approx(q) == 8, "a batch past the room takes what fits (6 of 7)", "");
        PROVEN_TEST_ASSERT(proven_spsc_push_n(q, in, 1) == 0, "full: a batch takes none", "");
        PROVEN_TEST_ASSERT(proven_spsc_pop_n(q, got, 12) == 8 && memcmp(got, in + 3, 8 * sizeof(int)) == 0 && proven_spsc_pop_n(q, got, 1) == 0,
                           "the rest across the wrap, in order; then none", "");
        PROVEN_TEST_ASSERT(proven_spsc_push_n(q, in, 4) == 4 && proven_spsc_pop_n(q, NULL, 2) == 2 && proven_spsc_pop(q, &out) == PROVEN_OK && out == in[2], "a batch dropped into NULL", "");
        PROVEN_TEST_ASSERT(proven_spsc_pop_n(q, got, 0) == 0 && proven_spsc_push_n(q, in, 0) == 0 && proven_spsc_size_approx(q) == 1, "batches of 0", "");
        proven_spsc_destroy(q);
        proven_spsc_destroy(NULL);
        PROVEN_TEST_ASSERT(tr.live == 0, "destroyed through its allocator", "");

        /* Elements of an odd size with a large alignment: each slot on its own boundary. */
        typedef struct { char c[3]; } three_t;
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, 3, sizeof(three_t), 256, &q) == PROVEN_OK && tr.last_align >= 256, "3-byte elements aligned to 256", "");
        three_t a3 = { { 'a', 'b', 'c' } }, b3 = { { 0 } };
        PROVEN_TEST_ASSERT(proven_spsc_push(q, &a3) == PROVEN_OK && proven_spsc_push(q, &a3) == PROVEN_OK && proven_spsc_pop(q, &b3) == PROVEN_OK && memcmp(&a3, &b3, 3) == 0,
                           "copied whole", "");
        proven_spsc_destroy(q);
        PROVEN_TEST_ASSERT(tr.live == 0, "and freed", "");
    }

#if PROVEN_SPSC_LOCK_FREE
    PROVEN_TEST_SECTION("index wrap", "Starting indices at SIZE_MAX - 5 wraps head and tail cleanly across 0.",
                        "Inspect modular subtraction (t - h) and masking (t & mask) in src/proven/spsc.c.");
    {
        proven_allocator_t alloc = proven_heap_allocator();
        proven_spsc_t *q = NULL;
        PROVEN_TEST_ASSERT(proven_spsc_create(alloc, 8, sizeof(int), alignof(int), &q) == PROVEN_OK, "create capacity 8", "");
        proven_spsc_set_indices_for_test_(q, SIZE_MAX - 5u);
        int out = 0;
        PROVEN_TEST_ASSERT(proven_spsc_size_approx(q) == 0 && proven_spsc_pop(q, &out) == PROVEN_ERR_EOF, "empty before wrap", "");
        for (int i = 0; i < 8; ++i) {
            PROVEN_TEST_ASSERT(proven_spsc_push(q, &i) == PROVEN_OK, "push across SIZE_MAX", "");
        }
        int extra = 99;
        PROVEN_TEST_ASSERT(proven_spsc_size_approx(q) == 8 && proven_spsc_push(q, &extra) == PROVEN_ERR_BUSY, "full after wrap", "");
        for (int i = 0; i < 8; ++i) {
            PROVEN_TEST_ASSERT(proven_spsc_pop(q, &out) == PROVEN_OK && out == i, "pop across SIZE_MAX in order", "");
        }
        PROVEN_TEST_ASSERT(proven_spsc_size_approx(q) == 0 && proven_spsc_pop(q, &out) == PROVEN_ERR_EOF, "empty after wrap", "");

        proven_spsc_set_indices_for_test_(q, SIZE_MAX - 3u);
        int in[6] = { 10, 11, 12, 13, 14, 15 }, got[6] = { 0 };
        PROVEN_TEST_ASSERT(proven_spsc_push_n(q, in, 6) == 6 && proven_spsc_size_approx(q) == 6, "batch push across wrap", "");
        PROVEN_TEST_ASSERT(proven_spsc_pop_n(q, got, 6) == 6 && memcmp(got, in, sizeof in) == 0, "batch pop across wrap", "");
        proven_spsc_destroy(q);
    }
#endif

    PROVEN_TEST_SECTION("two threads", "A producer and a consumer pass two million 48-byte elements, one at a time and in batches, through small and larger queues.",
                        "A failure names no element here: run under TSan (./nob tsan) for the race, or print seq and next in consumer().");
    {
        proven_u64 busy = 0, empty = 0;
        PROVEN_TEST_ASSERT(run_pair(4, N_ITEMS, false, &busy, &empty), "one at a time, capacity 4: every element once, in order, whole", "");
        PROVEN_TEST_ASSERT(run_pair(1, N_ITEMS / 4, false, &busy, &empty), "capacity 1", "");
        PROVEN_TEST_ASSERT(run_pair(64, N_ITEMS, true, &busy, &empty), "batches of 37 in and 23 out, capacity 64", "");
        PROVEN_TEST_ASSERT(run_pair(1024, N_ITEMS, false, &busy, &empty), "one at a time, capacity 1024", "");
        PROVEN_TEST_INFO("waits: producer found it full {} times, consumer found it empty {} times", PROVEN_ARG(busy), PROVEN_ARG(empty));
    }

    PROVEN_TEST_PASS("spsc.h: refusals, order across the wrap, batches, and two threads passing every element once, in order, whole");
    return 0;
}
