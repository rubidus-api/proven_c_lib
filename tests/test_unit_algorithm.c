/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "proven/sysio.h"

#include <string.h>


// 1. Comparison for integers
int compare_int(const void *a, const void *b) {
    int va = *(const int*)a;
    int vb = *(const int*)b;
    return (va > vb) - (va < vb);
}

// 2. Comparison for structs
typedef struct {
    int id;
    int score;
} score_t;

int compare_score(const void *a, const void *b) {
    const score_t *sa = (const score_t*)a;
    const score_t *sb = (const score_t*)b;
    // Sort by score descending, then by id ascending
    if (sa->score != sb->score) {
        return (sb->score > sa->score) - (sb->score < sa->score);
    }
    return (sa->id > sb->id) - (sa->id < sb->id);
}

typedef struct {
    int key;
    int seq;
} pair_t;

typedef struct {
    alignas(64) int key;
    int seq;
    proven_byte_t pad[56];
} overaligned_pair_t;

typedef struct {
    int key;
    int seq;
    proven_byte_t pad[248];
} large_pair_t;

static int test_cmp_pair_ctx(const void *a, const void *b, void *ctx) {
    const pair_t *pa = a, *pb = b;
    int r = (pa->key > pb->key) - (pa->key < pb->key);
    return (ctx && *(const int *)ctx) ? -r : r;
}

static int test_cmp_pair_count(const void *a, const void *b, void *ctx) {
    proven_size_t *count = ctx;
    (*count)++;
    const pair_t *pa = a, *pb = b;
    return (pa->key > pb->key) - (pa->key < pb->key);
}

static int test_cmp_overaligned_ctx(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const overaligned_pair_t *pa = a, *pb = b;
    return (pa->key > pb->key) - (pa->key < pb->key);
}

static int test_cmp_large_ctx(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const large_pair_t *pa = a, *pb = b;
    return (pa->key > pb->key) - (pa->key < pb->key);
}

static proven_result_mem_mut_t test_oom_alloc(void *ctx, proven_size_t size, proven_size_t align) {
    (void)ctx; (void)size; (void)align;
    return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
}

static proven_result_mem_mut_t test_oom_realloc(void *ctx, void *old_ptr, proven_size_t old_size, proven_size_t new_size, proven_size_t align) {
    (void)ctx; (void)old_ptr; (void)old_size; (void)new_size; (void)align;
    return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
}

static void test_oom_free(void *ctx, void *ptr) {
    (void)ctx; (void)ptr;
}

int main() {
    PROVEN_TEST_INFO("Running Phase 12 Algorithm Tests...");

    proven_allocator_t heap = proven_heap_allocator();

    // 1. Integer Sorting & Binary Search
    PROVEN_TEST_INFO("Testing Integer Sorting & Binary Search...");
    proven_result_array_t res = PROVEN_ARRAY_INIT(heap, int, 5);
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(res.err), "Testing condition: PROVEN_IS_OK(res.err)", "Review logic surrounding PROVEN_IS_OK(res.err)");
    proven_array_t arr = res.value;

    PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 50)), "Testing condition: PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 50))", "Review logic surrounding PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 50))");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 10)), "Testing condition: PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 10))", "Review logic surrounding PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 10))");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 40)), "Testing condition: PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 40))", "Review logic surrounding PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 40))");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 20)), "Testing condition: PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 20))", "Review logic surrounding PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 20))");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 30)), "Testing condition: PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 30))", "Review logic surrounding PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&arr, int, 30))");

    // Sort the integers
    proven_array_sort(&arr, compare_int);

    // Verify order
    PROVEN_TEST_ASSERT(*(int*)proven_array_get(&arr, 0) == 10, "Testing condition: *(int*)proven_array_get(&arr, 0) == 10", "Review logic surrounding *(int*)proven_array_get(&arr, 0) == 10");
    PROVEN_TEST_ASSERT(*(int*)proven_array_get(&arr, 1) == 20, "Testing condition: *(int*)proven_array_get(&arr, 1) == 20", "Review logic surrounding *(int*)proven_array_get(&arr, 1) == 20");
    PROVEN_TEST_ASSERT(*(int*)proven_array_get(&arr, 2) == 30, "Testing condition: *(int*)proven_array_get(&arr, 2) == 30", "Review logic surrounding *(int*)proven_array_get(&arr, 2) == 30");
    PROVEN_TEST_ASSERT(*(int*)proven_array_get(&arr, 3) == 40, "Testing condition: *(int*)proven_array_get(&arr, 3) == 40", "Review logic surrounding *(int*)proven_array_get(&arr, 3) == 40");
    PROVEN_TEST_ASSERT(*(int*)proven_array_get(&arr, 4) == 50, "Testing condition: *(int*)proven_array_get(&arr, 4) == 50", "Review logic surrounding *(int*)proven_array_get(&arr, 4) == 50");

    // Binary Search
    int key = 30;
    int *found = (int*)proven_array_binary_search(&arr, &key, compare_int);
    PROVEN_TEST_ASSERT(found != NULL && *found == 30, "Testing condition: found != NULL && *found == 30", "Review logic surrounding found != NULL && *found == 30");

    key = 25; // Not in array
    found = (int*)proven_array_binary_search(&arr, &key, compare_int);
    PROVEN_TEST_ASSERT(found == NULL, "Testing condition: found == NULL", "Review logic surrounding found == NULL");

    PROVEN_ARRAY_DESTROY(&arr);

    // 2. Struct Sorting (Complex Comparator)
    PROVEN_TEST_INFO("Testing Struct Sorting (Complex Comparator)...");
    proven_result_array_t s_res = PROVEN_ARRAY_INIT(heap, score_t, 3);
    proven_array_t s_arr = s_res.value;

    score_t p1 = { .id = 1, .score = 100 };
    score_t p2 = { .id = 2, .score = 500 };
    score_t p3 = { .id = 3, .score = 100 };

    PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&s_arr, score_t, p1)), "Testing condition: PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&s_arr, score_t, p1))", "Review logic surrounding PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&s_arr, score_t, p1))");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&s_arr, score_t, p2)), "Testing condition: PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&s_arr, score_t, p2))", "Review logic surrounding PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&s_arr, score_t, p2))");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&s_arr, score_t, p3)), "Testing condition: PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&s_arr, score_t, p3))", "Review logic surrounding PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&s_arr, score_t, p3))");

    // Sort (Score DESC, then ID ASC)
    proven_array_sort(&s_arr, compare_score);

    // Expected: [p2 (500), p1 (100, id 1), p3 (100, id 3)]
    score_t *r0 = (score_t*)proven_array_get(&s_arr, 0);
    score_t *r1 = (score_t*)proven_array_get(&s_arr, 1);
    score_t *r2 = (score_t*)proven_array_get(&s_arr, 2);

    PROVEN_TEST_ASSERT(r0->score == 500, "Testing condition: r0->score == 500", "Review logic surrounding r0->score == 500");
    PROVEN_TEST_ASSERT(r1->score == 100 && r1->id == 1, "Testing condition: r1->score == 100 && r1->id == 1", "Review logic surrounding r1->score == 100 && r1->id == 1");
    PROVEN_TEST_ASSERT(r2->score == 100 && r2->id == 3, "Testing condition: r2->score == 100 && r2->id == 3", "Review logic surrounding r2->score == 100 && r2->id == 3");

    PROVEN_ARRAY_DESTROY(&s_arr);

    // 3. Stable Sort Tests (RFC-0082 P-10)
    PROVEN_TEST_INFO("Testing Stable Sort...");
    {
        proven_allocator_t invalid_alloc = {0};
        pair_t sample[4] = { {2, 0}, {1, 1}, {2, 2}, {1, 3} };
        proven_mem_mut_t bad_view = { .ptr = (proven_byte_t *)sample, .size = sizeof(sample) };

        int desc = 0;
        PROVEN_TEST_ASSERT(proven_sort_stable(bad_view, 0, test_cmp_pair_ctx, &desc, heap) == PROVEN_ERR_INVALID_ARG, "elem_size 0 refused", "");
        PROVEN_TEST_ASSERT(proven_sort_stable((proven_mem_mut_t){ .ptr = (proven_byte_t *)sample, .size = 3 }, sizeof(pair_t), test_cmp_pair_ctx, &desc, heap) == PROVEN_ERR_INVALID_ARG, "misaligned byte size refused", "");
        PROVEN_TEST_ASSERT(proven_sort_stable(bad_view, sizeof(pair_t), NULL, &desc, heap) == PROVEN_ERR_INVALID_ARG, "NULL cmp refused", "");
        PROVEN_TEST_ASSERT(proven_sort_stable(bad_view, sizeof(pair_t), test_cmp_pair_ctx, &desc, invalid_alloc) == PROVEN_ERR_INVALID_ARG, "invalid alloc refused even for small n", "");
        PROVEN_TEST_ASSERT(proven_sort_stable((proven_mem_mut_t){ .ptr = NULL, .size = sizeof(pair_t) }, sizeof(pair_t), test_cmp_pair_ctx, &desc, heap) == PROVEN_ERR_INVALID_ARG, "NULL ptr with nonzero size refused", "");
        PROVEN_TEST_ASSERT(proven_array_sort_stable(NULL, test_cmp_pair_ctx, &desc, heap) == PROVEN_ERR_INVALID_ARG, "NULL array refused", "");

        /* Stability across boundary sizes: 0, 1, 2, 16, 32, 33, 65, 1000 */
        static const proven_size_t sizes[] = { 0, 1, 2, 16, 32, 33, 65, 1000 };
        for (proven_size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); ++si) {
            proven_size_t n = sizes[si];
            if (n == 0) {
                PROVEN_TEST_ASSERT(proven_sort_stable((proven_mem_mut_t){0}, sizeof(pair_t), test_cmp_pair_ctx, &desc, heap) == PROVEN_OK, "empty view ok", "");
                continue;
            }
            proven_result_array_t pa = PROVEN_ARRAY_INIT(heap, pair_t, n);
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(pa.err), "init pair array", "");
            proven_u32 rng = 0x12345678u ^ (proven_u32)n;
            for (proven_size_t i = 0; i < n; ++i) {
                rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                pair_t p = { .key = (int)(rng % 8u), .seq = (int)i };
                PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&pa.value, pair_t, p)), "push pair", "");
            }
            desc = 0;
            PROVEN_TEST_ASSERT(proven_array_sort_stable(&pa.value, test_cmp_pair_ctx, &desc, heap) == PROVEN_OK, "stable sort asc ok", "");
            for (proven_size_t i = 1; i < n; ++i) {
                const pair_t *a = PROVEN_ARRAY_GET(&pa.value, pair_t, i - 1);
                const pair_t *b = PROVEN_ARRAY_GET(&pa.value, pair_t, i);
                PROVEN_TEST_ASSERT(a->key < b->key || (a->key == b->key && a->seq < b->seq), "strict stability asc", "");
            }
            /* Reverse with ctx flag and re-verify stability (equal keys preserve current order). */
            proven_result_array_t pb = PROVEN_ARRAY_INIT(heap, pair_t, n);
            for (proven_size_t i = 0; i < n; ++i) {
                pair_t p = { .key = (int)((n - i) % 5u), .seq = (int)i };
                PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&pb.value, pair_t, p)), "push desc pair", "");
            }
            desc = 1;
            PROVEN_TEST_ASSERT(proven_sort_stable((proven_mem_mut_t){ .ptr = pb.value.data, .size = n * sizeof(pair_t) }, sizeof(pair_t), test_cmp_pair_ctx, &desc, heap) == PROVEN_OK, "stable sort desc ok", "");
            for (proven_size_t i = 1; i < n; ++i) {
                const pair_t *a = PROVEN_ARRAY_GET(&pb.value, pair_t, i - 1);
                const pair_t *b = PROVEN_ARRAY_GET(&pb.value, pair_t, i);
                PROVEN_TEST_ASSERT(a->key > b->key || (a->key == b->key && a->seq < b->seq), "strict stability desc", "");
            }
            PROVEN_ARRAY_DESTROY(&pa.value);
            PROVEN_ARRAY_DESTROY(&pb.value);
        }

        /* Already-sorted fast path runs in O(n) with exactly n - 1 comparisons. */
        proven_result_array_t sorted = PROVEN_ARRAY_INIT(heap, pair_t, 1000);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(sorted.err), "init sorted array", "");
        for (int i = 0; i < 1000; ++i) {
            pair_t p = { .key = i / 4, .seq = i };
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&sorted.value, pair_t, p)), "push sorted pair", "");
        }
        proven_size_t cmp_count = 0;
        PROVEN_TEST_ASSERT(proven_array_sort_stable(&sorted.value, test_cmp_pair_count, &cmp_count, heap) == PROVEN_OK &&
                           cmp_count == 999,
                           "already-sorted 1000-element input uses exactly 999 comparisons", "");
        for (proven_size_t i = 1; i < 1000; ++i) {
            const pair_t *a = PROVEN_ARRAY_GET(&sorted.value, pair_t, i - 1);
            const pair_t *b = PROVEN_ARRAY_GET(&sorted.value, pair_t, i);
            PROVEN_TEST_ASSERT(a->key < b->key || (a->key == b->key && a->seq < b->seq), "already-sorted stability", "");
        }
        PROVEN_ARRAY_DESTROY(&sorted.value);

        /* OOM leaves input buffer untouched (n = 64 > 32 triggers allocation). */
        pair_t oom_in[64], oom_orig[64];
        for (int i = 0; i < 64; ++i) {
            oom_in[i] = (pair_t){ .key = 64 - i, .seq = i };
        }
        memcpy(oom_orig, oom_in, sizeof(oom_in));
        proven_allocator_t oom_alloc = {
            .ctx = NULL,
            .alloc_fn = test_oom_alloc,
            .realloc_fn = test_oom_realloc,
            .free_fn = test_oom_free
        };
        desc = 0;
        PROVEN_TEST_ASSERT(proven_sort_stable((proven_mem_mut_t){ .ptr = (proven_byte_t *)oom_in, .size = sizeof(oom_in) }, sizeof(pair_t), test_cmp_pair_ctx, &desc, oom_alloc) == PROVEN_ERR_NOMEM, "OOM returns NOMEM", "");
        PROVEN_TEST_ASSERT(memcmp(oom_in, oom_orig, sizeof(oom_in)) == 0, "OOM leaves input untouched", "");

        /* Over-aligned struct via proven_array_sort_stable (n = 40 > 32) and large struct (256 B). */
        proven_result_array_t oa = PROVEN_ARRAY_INIT(heap, overaligned_pair_t, 40);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(oa.err), "init overaligned array", "");
        for (int i = 0; i < 40; ++i) {
            overaligned_pair_t op = { .key = (i * 7) % 5, .seq = i };
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&oa.value, overaligned_pair_t, op)), "push overaligned", "");
        }
        PROVEN_TEST_ASSERT(proven_array_sort_stable(&oa.value, test_cmp_overaligned_ctx, NULL, heap) == PROVEN_OK, "overaligned stable sort ok", "");
        for (int i = 1; i < 40; ++i) {
            const overaligned_pair_t *a = PROVEN_ARRAY_GET(&oa.value, overaligned_pair_t, (proven_size_t)(i - 1));
            const overaligned_pair_t *b = PROVEN_ARRAY_GET(&oa.value, overaligned_pair_t, (proven_size_t)i);
            PROVEN_TEST_ASSERT(a->key < b->key || (a->key == b->key && a->seq < b->seq), "overaligned stability", "");
        }
        PROVEN_ARRAY_DESTROY(&oa.value);

        proven_result_array_t la = PROVEN_ARRAY_INIT(heap, large_pair_t, 40);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(la.err), "init large array", "");
        for (int i = 0; i < 40; ++i) {
            large_pair_t lp = { .key = (40 - i) % 6, .seq = i };
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(PROVEN_ARRAY_PUSH(&la.value, large_pair_t, lp)), "push large", "");
        }
        PROVEN_TEST_ASSERT(proven_array_sort_stable(&la.value, test_cmp_large_ctx, NULL, heap) == PROVEN_OK, "large stable sort ok", "");
        for (int i = 1; i < 40; ++i) {
            const large_pair_t *a = PROVEN_ARRAY_GET(&la.value, large_pair_t, (proven_size_t)(i - 1));
            const large_pair_t *b = PROVEN_ARRAY_GET(&la.value, large_pair_t, (proven_size_t)i);
            PROVEN_TEST_ASSERT(a->key < b->key || (a->key == b->key && a->seq < b->seq), "large stability", "");
        }
        PROVEN_ARRAY_DESTROY(&la.value);
    }

    PROVEN_TEST_PASS("All Phase 12 Algorithm Tests Passed Successfully!");
    return 0;
}
