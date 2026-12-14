/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"

#include <string.h>

/* Verifies proven_u8str_borrow / proven_u8str_reset: a fixed-capacity string
 * over caller-owned memory. Fixed-capacity ops work; growing ops succeed within
 * capacity but refuse to reallocate caller memory; destroy is a no-op. */
int main(void) {
    PROVEN_TEST_SUITE("u8str borrow",
        "Verify borrowed fixed-capacity strings over caller memory.",
        "Inspect proven_u8str_borrow/_reset and the borrowed-flag guards in the grow/destroy paths.");

    proven_allocator_t alloc = proven_heap_allocator();

    {
        proven_byte_t b[5] = { 1, 2, 3, 4, 5 };
        proven_u8str_t v = proven_u8str_borrow(b, 4);
        PROVEN_TEST_ASSERT(b[0] == 1, "borrow touches no storage", "");
        PROVEN_TEST_ASSERT(proven_u8str_append(&v, PROVEN_LIT("A")) == PROVEN_OK && b[1] == 2,
                           "no write at the new end", "");
        PROVEN_TEST_ASSERT(proven_u8str_append(&v, PROVEN_LIT("\0BC")) == PROVEN_OK &&
                           proven_u8str_is_valid(&v) && v.internal.len == 4 && b[4] == 5 &&
                           memcmp(b, "A\0BC", 4) == 0, "exact fit with embedded zero", "");
        PROVEN_TEST_ASSERT(proven_u8str_view_to_cstr(proven_u8str_as_view(&v), alloc).err == PROVEN_ERR_INVALID_ARG,
                           "C conversion rejects embedded zero", "");
        PROVEN_TEST_ASSERT(proven_u8str_reset(&v) == PROVEN_OK && b[0] == 'A', "reset changes length only", "");
        PROVEN_TEST_ASSERT(proven_u8str_view_to_cstr(proven_u8str_view_from_bytes(b, PROVEN_SIZE_MAX), alloc).err ==
                           PROVEN_ERR_OVERFLOW, "check conversion size before reading", "");
        proven_result_cstr_t c = proven_u8str_view_to_cstr(proven_u8str_view_from_bytes(b + 2, 2), alloc);
        PROVEN_TEST_ASSERT(c.err == PROVEN_OK && strcmp(c.value, "BC") == 0 && b[4] == 5,
                           "C conversion terminates only the copy", "");
        alloc.free_fn(alloc.ctx, (void *)c.value);
    }

    {
        proven_result_u8str_t empty = proven_u8str_create_from_view(alloc, PROVEN_LIT(""));
        PROVEN_TEST_ASSERT(empty.err == PROVEN_OK && empty.value.internal.cap == 0 &&
                           empty.value.internal.ptr == NULL, "empty owned string needs no block", "");
        PROVEN_TEST_ASSERT(proven_u8str_insert_grow(alloc, &empty.value, 0, PROVEN_LIT("A")) == PROVEN_OK,
                           "an empty owned string can grow", "");
        proven_u8str_destroy(alloc, &empty.value);
        proven_byte_t exact[2] = { 7, 8 };
        proven_u8str_t dest = proven_u8str_borrow(exact, sizeof exact);
        proven_fmt_result_t fmt = proven_u8str_append_fmt_grow(alloc, &dest, "{}", PROVEN_ARG(42));
        PROVEN_TEST_ASSERT(fmt.err == PROVEN_OK && fmt.written == 2 && memcmp(exact, "42", 2) == 0,
                           "a grow call can fill borrowed storage", "");
        fmt = proven_u8str_append_fmt_grow(alloc, &dest, "!");
        PROVEN_TEST_ASSERT(fmt.err == PROVEN_ERR_OUT_OF_BOUNDS && dest.internal.ptr == exact &&
                           dest.internal.len == 2 && memcmp(exact, "42", 2) == 0, "never realloc a borrow", "");
    }

    proven_byte_t store[16];
    proven_u8str_t s = proven_u8str_borrow(store, sizeof store);
    PROVEN_TEST_ASSERT(s.borrowed, "borrow sets the borrowed flag", "Check proven_u8str_borrow.");
    PROVEN_TEST_ASSERT(proven_u8str_is_valid(&s), "borrowed string is valid", "Check is_valid on a fresh borrow.");
    PROVEN_TEST_ASSERT(proven_u8str_as_view(&s).size == 0, "borrow starts empty", "Check len init.");

    /* --- fixed-capacity append works --- */
    proven_err_t e = proven_u8str_append(&s, PROVEN_LIT("hello"));
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(e), "append within cap ok", "Fixed append should work on a borrow.");
    PROVEN_TEST_ASSERT(proven_u8str_view_eq(proven_u8str_as_view(&s), proven_u8str_view_from_cstr("hello")), "content == hello", "Check append bytes.");

    /* --- append that exceeds cap fails atomically (16 content bytes max) --- */
    e = proven_u8str_append(&s, PROVEN_LIT("0123456789ab"));   /* 5 + 12 = 17 > 16 */
    PROVEN_TEST_ASSERT(e == PROVEN_ERR_OUT_OF_BOUNDS, "overflow append rejected", "Cap check must fire.");
    PROVEN_TEST_ASSERT(proven_u8str_view_eq(proven_u8str_as_view(&s), proven_u8str_view_from_cstr("hello")), "unchanged after overflow", "Append must be failure-atomic.");

    /* --- append_byte works within cap, rejects when full --- */
    while (PROVEN_IS_OK(proven_u8str_append_byte(alloc, &s, 'x'))) { }
    PROVEN_TEST_ASSERT(proven_u8str_as_view(&s).size == sizeof store, "filled to cap", "append_byte should fill to capacity then stop.");
    e = proven_u8str_append_byte(alloc, &s, 'y');
    PROVEN_TEST_ASSERT(e == PROVEN_ERR_OUT_OF_BOUNDS, "append_byte at full rejected", "Borrowed grow must not reallocate.");

    /* --- a grow that would reallocate is rejected (caller memory untouched) --- */
    proven_byte_t small[4];
    proven_u8str_t t = proven_u8str_borrow(small, sizeof small);
    e = proven_u8str_append_grow(alloc, &t, PROVEN_LIT("toolong"));   /* needs > 4 */
    PROVEN_TEST_ASSERT(e == PROVEN_ERR_OUT_OF_BOUNDS, "append_grow rejects realloc of borrow", "Borrowed grow must return OUT_OF_BOUNDS, not realloc.");
    e = proven_u8str_reserve(alloc, &t, 64);
    PROVEN_TEST_ASSERT(e == PROVEN_ERR_OUT_OF_BOUNDS, "reserve rejects borrow growth", "Borrowed reserve must not reallocate.");
    e = proven_u8str_append_grow(alloc, &t, PROVEN_LIT("abc"));       /* 3 fits in cap 4 */
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(e) && proven_u8str_view_eq(proven_u8str_as_view(&t), proven_u8str_view_from_cstr("abc")), "grow within cap works on borrow", "Within-capacity grow should succeed.");

    /* --- reset reuses the buffer --- */
    e = proven_u8str_reset(&s);
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(e) && proven_u8str_as_view(&s).size == 0, "reset empties", "reset must zero len.");
    e = proven_u8str_append(&s, PROVEN_LIT("again"));
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(e) && proven_u8str_view_eq(proven_u8str_as_view(&s), proven_u8str_view_from_cstr("again")), "reuse after reset", "Append after reset should start fresh.");

    /* --- type-safe fixed-capacity fmt into a borrow --- */
    proven_byte_t fbuf[32];
    proven_u8str_t f = proven_u8str_borrow(fbuf, sizeof fbuf);
    proven_fmt_result_t fr = proven_u8str_append_fmt(&f, "L{}/{} {}",
        PROVEN_ARG(3), PROVEN_ARG(9), PROVEN_ARG(proven_u8str_view_from_cstr("ok")));
    PROVEN_TEST_ASSERT(PROVEN_FMT_IS_OK(fr), "append_fmt into borrow ok", "Fixed-capacity fmt should work on a borrow.");
    PROVEN_TEST_ASSERT(proven_u8str_view_eq(proven_u8str_as_view(&f), proven_u8str_view_from_cstr("L3/9 ok")), "fmt output correct", "Check fmt rendering into borrowed memory.");

    /* --- destroy on a borrow is a no-op (no free of stack memory) --- */
    proven_u8str_destroy(alloc, &s);
    PROVEN_TEST_ASSERT(s.internal.ptr == 0 && s.internal.cap == 0, "destroy clears the borrowed handle", "Borrowed destroy must not free; it clears the handle.");

    PROVEN_TEST_PASS("u8str borrow tests passed");
    return 0;
}
