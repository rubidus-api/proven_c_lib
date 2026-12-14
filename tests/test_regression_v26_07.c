/* SPDX-License-Identifier: MIT */
#include "proven/arena.h"
#include "proven/heap.h"
#include "proven/u8str.h"
#include "proven/fmt.h"
#include "proven/time.h"
#include "proven/pool.h"
#include "proven_test.h"
#include <stdbool.h>

/*
 * v26.07 regressions. Each check below corresponds to a defect that shipped.
 *
 * The u8str checks use an arena over deliberately poisoned backing memory.
 * Allocators do not hand back zeroed memory, and on a quiet heap a fresh block
 * often happens to be zero - which is exactly why these defects went unnoticed.
 * Poisoning the storage makes the bug deterministic rather than lucky.
 */

static proven_byte_t poisoned[8192];

static proven_allocator_t poisoned_arena(proven_arena_t *a) {
    for (proven_size_t i = 0; i < sizeof poisoned; ++i) poisoned[i] = 0xAA;
    *a = proven_arena_create((proven_mem_mut_t){ .ptr = poisoned, .size = sizeof poisoned });
    return proven_arena_as_allocator(a);
}

int main(void) {
    PROVEN_TEST_SUITE("v26.07 regressions",
        "Protect the counted string, datetime formatting, and pool init defects.",
        "Read the failing section name, then inspect only the area it names.");

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("counted strings on poisoned memory",
        "No hidden writes at the end, including empty operations.", "");
    {
        proven_arena_t arena;
        proven_allocator_t A = poisoned_arena(&arena);
        proven_u8str_t s = {0};
        PROVEN_TEST_ASSERT(proven_u8str_append_grow(A, &s, PROVEN_LIT("")) == PROVEN_OK &&
                           proven_u8str_append_fmt_grow(A, &s, "").err == PROVEN_OK &&
                           s.internal.ptr == NULL && proven_u8str_is_valid(&s), "empty growth needs no block", "");
        PROVEN_TEST_ASSERT(proven_u8str_reserve(A, &s, 32) == PROVEN_OK && s.internal.ptr[0] == 0xAA,
                           "reserve preserves unused bytes", "");
        PROVEN_TEST_ASSERT(proven_u8str_append_fmt_grow(A, &s, "ok").err == PROVEN_OK &&
                           proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("ok")) &&
                           s.internal.ptr[2] == 0xAA, "format writes only its output", "");
#ifndef PROVEN_NO_U16STR
        proven_u16str_t wide = {0};
        PROVEN_TEST_ASSERT(proven_u16str_append_grow(A, &wide, PROVEN_U16_LIT("")) == PROVEN_OK &&
                           wide.internal.ptr == NULL, "empty wide append needs no block", "");
        PROVEN_TEST_ASSERT(proven_u16str_append_grow(A, &wide, PROVEN_U16_LIT("Hi!")) == PROVEN_OK &&
                           proven_u16str_len(&wide) == 3 && proven_u16str_as_ptr(&wide)[2] == '!' &&
                           wide.internal.cap > 6 && wide.internal.ptr[6] == 0xAA,
                           "wide append stops at the last code unit", "");
#endif
    }

    PROVEN_TEST_SECTION("a negative datetime year formats as a negative number",
        "dt.year is signed. Casting it to unsigned long long turned -1 into twenty digits, which overran the twenty-byte conversion scratch.",
        "Inspect the PROVEN_ARG_DATETIME case in render_arg: the year must be rendered with its sign, and itoa_raw needs room for 20 digits.");
    // ---------------------------------------------------------------
    {
        proven_allocator_t heap = proven_heap_allocator();
        proven_u8str_t s = {0};
        proven_datetime_t dt = { .year = -1, .month = 1, .day = 1 };
        proven_fmt_result_t r = proven_u8str_append_fmt_grow(heap, &s, "{}", PROVEN_ARG(dt));
        PROVEN_TEST_ASSERT(proven_is_ok(r.err), "formatting a negative year failed", "");
        PROVEN_TEST_ASSERT(proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("-0001-01-01 00:00:00")),
            "a negative year did not render as a negative number",
            "an unsigned reinterpretation of the year renders 18446744073709551615 and overflows the scratch buffer");
        proven_u8str_destroy(heap, &s);

        /* INT32_MIN is the case a naive negation gets wrong. */
        proven_u8str_t s2 = {0};
        proven_datetime_t dt2 = { .year = -2147483647 - 1, .month = 12, .day = 31 };
        r = proven_u8str_append_fmt_grow(heap, &s2, "{}", PROVEN_ARG(dt2));
        PROVEN_TEST_ASSERT(proven_is_ok(r.err), "formatting INT32_MIN as a year failed", "");
        PROVEN_TEST_ASSERT(proven_u8str_view_eq(proven_u8str_as_view(&s2), PROVEN_LIT("-2147483648-12-31 00:00:00")),
            "INT32_MIN did not render correctly",
            "negate through a wider signed type so the magnitude stays representable");
        proven_u8str_destroy(heap, &s2);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a failed pool init leaves no capacity claim behind",
        "A pool whose bin allocation failed must not claim slots it does not have.",
        "Inspect proven_pool_init: bin_cap must be published only after the bin exists, or the free trait writes through a null bin.");
    // ---------------------------------------------------------------
    {
        /* An arena far too small for the requested bin: the bin allocation fails. */
        static proven_byte_t tiny_backing[16];
        proven_arena_t tiny = proven_arena_create((proven_mem_mut_t){ .ptr = tiny_backing, .size = sizeof tiny_backing });
        proven_allocator_t T = proven_arena_as_allocator(&tiny);

        proven_pool_t pool = {0};
        proven_err_t e = proven_pool_init(&pool, T, 64, alignof(max_align_t), 4096);
        PROVEN_TEST_ASSERT(!proven_is_ok(e), "the fixture must actually exhaust the arena", "grow the requested bin_cap if this trips");
        PROVEN_TEST_ASSERT(pool.bin == 0, "a failed init must not leave a bin pointer", "");
        PROVEN_TEST_ASSERT(pool.bin_cap == 0,
            "a failed init left bin_cap claiming slots that do not exist",
            "the free trait tests bin_len < bin_cap and then writes bin[bin_len]: with bin == NULL that is a null write");
    }

    PROVEN_TEST_PASS("v26.07 regressions held.");
    return 0;
}
