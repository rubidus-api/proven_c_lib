# Chapter 3: Strings, Formatting, and Scanning

**Part II - The vocabulary every program uses. Prerequisites:
[Chapter 1](manual-01-foundation.md) and [Chapter 2](manual-02-allocation.md).**
**After this chapter** you can hold text without a NUL terminator deciding your program's fate,
build strings that refuse to overflow, and format and parse the everyday cases.

This chapter covers `u8str.h`, `u16str.h`, `utf.h`, `fmt.h`, and `scan.h`. It is the **tutorial half** of
the text material: it introduces the formatter and the scanner with the cases you meet daily.
[Chapter 8](manual-08-fmt-scan.md) is the reference half - the complete grammar, every argument
constructor, and the scanner's error and recovery rules. Read this one first.

## Table of contents

1. [U8 strings and views](#1-u8-strings-and-views)
2. [U16 strings and views](#2-u16-strings-and-views)
3. [Formatting](#3-formatting)
4. [Scanning](#4-scanning)
5. [Examples and misuse cases](#5-examples-and-misuse-cases)

## 1. U8 strings and views

### The problem: a C string does not know how long it is

A C string is a pointer, and where it ends is decided by a zero byte somewhere in memory. That one
decision - made in 1972 to save a byte per string - is behind a remarkable amount of damage:

- **Length is a search.** `strlen` walks the string. A loop that checks `strlen(s)` on each
  iteration is quadratic, and it looks like ordinary code.
- **Text cannot contain a zero byte.** So a C string cannot hold a UTF-16 buffer, a protocol
  frame, a slice of a file, or any binary data - the string type and the byte type are different
  things and the language pretends otherwise.
- **A missing terminator is not detectable.** `strcpy` into a buffer with no room writes until it
  finds a zero somewhere in your stack frame. Nothing reports it. This is the single most
  exploited bug class in the language's history.
- **You cannot cheaply refer to part of a string.** "The third field of this line" means either
  copying those bytes out or writing a zero over the original, destroying it. `strtok` chose the
  second, which is why it mutates its input and cannot be nested.

`strncpy`, the traditional patch, does not always NUL-terminate - so the "safe" function can
produce a string that is not a string.

### What this library does instead

Two types, and the difference between them is ownership:

- **`proven_u8str_view_t` - borrowed.** A pointer and a size, together, pointing at bytes someone
  else owns. Copying it is free. It allocates nothing, destroys nothing, and stops being valid
  when its owner does. This is what you pass to functions.
- **`proven_u8str_t` - owned.** It has its own storage, a capacity, and a NUL terminator kept for
  you so `proven_u8str_as_cstr` can hand the bytes to a libc function that still wants one. You
  created it with an allocator; you destroy it with the same one.

**The owned string does not remember that allocator, and nothing checks it.** Every call that
may allocate or free - `_create`, `_reserve`, the `_grow` family, `_destroy` - takes the
allocator as an argument, and it must be the one the string was created with. Pass a different
one and there is no error to return: the other allocator is handed memory it never gave out, its
bookkeeping is corrupted, and the crash comes later and somewhere else. Keeping the allocator in
every string would make each one twice the size and would mean nothing for a borrowed string, so
the library does not; keep the pairing in your own code - one allocator per owner, passed from
the same place.

Wrong - a string made in an arena and destroyed through the heap:

```text
proven_u8str_t s = proven_u8str_create(arena, 64).value;
proven_u8str_destroy(proven_heap_allocator(), &s);   /* wrong: the heap frees arena memory */
```

Both count **bytes**, not characters. `"한"` is three bytes in UTF-8 and one character, and this
library will tell you three, because that is what it knows. Text is a sequence of bytes here;
interpreting those bytes as characters is a job for a Unicode layer this library does not have.

Because a view carries its length, everything the NUL terminator made hard becomes ordinary:
length is a field, text may contain zero bytes, a sub-range is a view into the same memory with no
copy, and a write that would not fit is refused rather than performed.

Wrong - treating a view as a C string:

```text
proven_u8str_view_t v = proven_u8str_view_slice(line, 4, 8);   /* a field inside a line */
printf("%s\n", (const char *)v.ptr);   /* wrong: no terminator, prints until it finds a zero */
```

A view is deliberately *not* NUL-terminated: it usually points into the middle of someone else's
buffer, where writing a terminator would corrupt the next field. Use `proven_println("{}",
PROVEN_ARG(v))`, which takes the size, or copy it into an owned string first.

### Structures

```text
typedef struct {
    const proven_byte_t *ptr;
    proven_size_t size;
} proven_u8str_view_t;

typedef struct {
    proven_byte_t *ptr;
    proven_size_t size;
} proven_u8str_mut_t;

typedef struct {
    proven_buf_t internal;
    bool         borrowed;
} proven_u8str_t;

typedef struct {
    proven_err_t err;
    proven_u8str_t value;
} proven_result_u8str_t;

typedef struct {
    proven_err_t err;
    const char *value;
} proven_result_cstr_t;
```

Intent:

- `proven_u8str_view_t`: borrowed read-only byte string view.
- `proven_u8str_mut_t`: borrowed mutable byte string view.
- `proven_u8str_t`: owned string with NUL termination.
- `proven_result_u8str_t`: result wrapper for owned strings.
- `proven_result_cstr_t`: result wrapper for an allocated NUL-terminated C string.

### Internal layout

The views are exactly what they look like - a pointer and a byte count:

```text
typedef struct { const proven_byte_t *ptr; proven_size_t size; } proven_u8str_view_t;
typedef struct { proven_byte_t *ptr;       proven_size_t size; } proven_u8str_mut_t;
```

The owned string wraps a `proven_buf_t` (the fixed-capacity byte buffer from
Chapter 2) plus one flag:

```text
typedef struct {
    proven_buf_t internal;   /* the bytes + length + capacity; always keeps room for a NUL */
    bool         borrowed;   /* false = allocator-owned (default); true = wraps caller memory */
} proven_u8str_t;
```

- `internal.len` is the byte length (`proven_buf_t` is `ptr` / `len` / `cap` -
  there is no `size` member). The byte at `internal.len` is always the NUL
  terminator while the string is valid, so `proven_u8str_as_cstr()` is O(1).
- `borrowed` is `false` for a zero-initialized handle, so an allocator-owned
  string is the safe default. It is set `true` only by `proven_u8str_borrow`,
  which wraps `[buf, buf+cap)` you own: growing operations then refuse to
  reallocate (`PROVEN_ERR_OUT_OF_BOUNDS`) and `proven_u8str_destroy` is a no-op.
- **Do not** read or write these fields directly to change the string; use the
  functions below. Reading `internal.len` for length is fine, but prefer
  `proven_u8str_as_view()`.

Counter-example - treating a borrowed string like an owned one:

```c
proven_byte_t stack[8];
proven_u8str_t s = proven_u8str_borrow(stack, sizeof stack);   /* borrowed */

/* This would have to reallocate caller memory, so it refuses: the call returns
   PROVEN_ERR_OUT_OF_BOUNDS and `stack` is left exactly as it was. A borrowed
   string never silently escapes to the heap. */
proven_err_t e = proven_u8str_append_grow(alloc, &s, PROVEN_LIT("far too long for eight bytes"));
(void)e;   /* == PROVEN_ERR_OUT_OF_BOUNDS */

/* destroy is a no-op here: `stack` is yours, and the library will not free it.
   Writing it anyway is correct, and it keeps teardown code uniform. */
proven_u8str_destroy(alloc, &s);
```

### Macros

| Macro | Intent | Notes |
|---|---|---|
| `PROVEN_LIT(s)` | Make a `proven_u8str_view_t` from a string literal. | Use only with string literals. |
| `PROVEN_LIT_INIT(s)` | Initializer form for literal views. | Use in aggregate initialization. |
| `PROVEN_INDEX_NOT_FOUND` | Sentinel returned by find functions. | Equal to `(proven_size_t)-1`. |

### U8 functions

| API | Intent | Return |
|---|---|---|
| `proven_u8str_create(alloc, limit)` | Create an empty owned string with capacity for `limit` bytes plus NUL. | `proven_result_u8str_t`. |
| `proven_u8str_create_from_view(alloc, view)` | Copy a view into a new owned string. | `proven_result_u8str_t`. |
| `proven_u8str_borrow(buf, cap)` | Wrap caller-owned `[buf, buf+cap)` as a fixed-capacity string (no allocation). Fixed-capacity ops and `append_fmt` work; growing ops refuse to reallocate caller memory; destroy is a no-op. `cap` includes the NUL. | `proven_u8str_t`. |
| `proven_u8str_reset(str)` | Truncate to empty, keeping the buffer/capacity for reuse (owned or borrowed). | `proven_err_t`. |
| `proven_u8str_is_valid(str)` | Validate public string invariants. | `bool`. |
| `proven_u8str_reserve(alloc, str, new_cap)` | Ensure at least `new_cap` bytes of internal capacity. (Borrowed strings cannot grow.) | `proven_err_t`. |
| `proven_u8str_append(str, data)` | Atomic fixed-capacity append. | `PROVEN_OK` or `PROVEN_ERR_OUT_OF_BOUNDS`. |
| `proven_u8str_append_partial(str, data)` | Truncating append. | `proven_result_size_t`; `value` is bytes written. |
| `proven_u8str_append_grow(alloc, str, data)` | Atomic growable append. | `proven_err_t`. |
| `proven_u8str_append_byte(alloc, str, b)` | Append one byte, growing if needed. | `proven_err_t`. |
| `proven_u8str_replace_at(str, index, old_len, data)` | Replace an exact byte range with fixed-capacity semantics. | `proven_err_t`. |
| `proven_u8str_replace_at_grow(alloc, str, index, old_len, data)` | Like `replace_at`, but grows the buffer (doubling) when the edit does not fit instead of failing. | `proven_err_t`; string unchanged on alloc failure. |
| `proven_u8str_insert(str, index, data)` | Insert bytes at `index` with fixed-capacity semantics. | `proven_err_t`. |
| `proven_u8str_insert_grow(alloc, str, index, data)` | Like `insert`, but grows the buffer when needed. No manual `reserve` required. | `proven_err_t`; string unchanged on alloc failure. |
| `proven_u8str_remove(str, index, len)` | Remove a byte range. | `proven_err_t`. |
| `proven_u8str_replace_first(str, start_offset, target, replacement)` | Replace first matching target at or after start. | `PROVEN_OK` even when not found. |
| `proven_u8str_view_find(haystack, start_offset, needle)` | Find the first occurrence of a byte substring (correctly handles any byte values; not NUL-terminated). | index or `PROVEN_INDEX_NOT_FOUND`. |
| `proven_u8str_view_starts_with(str, prefix)` | Prefix test. | int truth value. |
| `proven_u8str_view_starts_with_ascii_ci(str, prefix)` | Prefix test with ASCII letters compared without case (no locale, no Unicode folding). | int truth value. |
| `proven_u8str_view_ends_with(str, suffix)` | Suffix test. | int truth value. |
| `proven_u8str_view_slice(str, index, len)` | Return a clamped subview. | `proven_u8str_view_t`. |
| `proven_u8str_as_cstr(str)` | Return internal NUL-terminated pointer. | `const char *`; invalidated by growth/destroy. |
| `proven_mem_view_from_u8(view)` | Convert U8 view to byte view. | `proven_mem_view_t`. |
| `proven_u8str_view_to_cstr(view, alloc)` | Allocate a NUL-terminated C string from any view. | `proven_result_cstr_t`; caller frees with allocator. |
| `proven_cstr_len(s)` | Count bytes until NUL. | `proven_size_t`. |
| `proven_u8str_view_from_cstr(s)` | Make a view from a trusted NUL-terminated string. | Empty view for null pointer. |
| `proven_u8str_view_from_bytes(ptr, size)` | Make a view of `size` bytes at any object pointer, no cast needed. | `proven_u8str_view_t`; nothing copied. |
| `proven_u8str_view_eq(a, b)` | Byte equality test. | int truth value. |
| `proven_u8str_view_eq_ascii_ci(a, b)` | Equality with ASCII letters compared without case: HTTP field names, URL schemes, MIME types. | int truth value. |
| `proven_u8str_view_ends_with_ascii_ci(str, suffix)` | Suffix test with ASCII letters compared without case. Since v0.112.0. | int truth value. |
| `proven_u8str_view_cmp_ascii_ci(a, b)` | Order of the views with ASCII letters lowered: agrees with `eq_ascii_ci`. Since v0.112.0. | sign. |
| `proven_ascii_lower(c)` | One byte with 'A' to 'Z' made 'a' to 'z'; every other byte, 0x80 and up included, as it is. Inline. | `proven_byte_t`. |
| `proven_u8str_destroy(alloc, str)` | Free owned storage with matching allocator. | void. |
| `proven_u8str_as_view(str)` | Borrow current contents. | `proven_u8str_view_t`. |

### Basic U8 example

```c
proven_result_u8str_t r = proven_u8str_create_from_view(alloc, PROVEN_LIT("log"));
if (!proven_is_ok(r.err)) {
    return;
}
proven_u8str_t s = r.value;

proven_err_t e = proven_u8str_append_grow(alloc, &s, PROVEN_LIT(": ready"));
if (!proven_is_ok(e)) {
    proven_u8str_destroy(alloc, &s);
    return;
}

/* Valid until the next growing call: as_cstr points into the string's storage. */
const char *cstr = proven_u8str_as_cstr(&s);
(void)cstr;

proven_u8str_destroy(alloc, &s);
```

### Splitting, trimming, searching from the end, and ordering views

Views could be found in, sliced, and compared for equality, and that was all. Everything else a
program does with a line of text - cut it into fields, trim the fields, find the last dot, sort
the results - every caller wrote by hand, and the hand-written versions were wrong in the same
places. Splitting is the clearest case. The loop a competent person writes first is *"keep going
while a separator is found"*:

```text
proven_size_t off = 0, at;
while ((at = proven_u8str_view_find(s, off, sep)) != PROVEN_INDEX_NOT_FOUND) {
    emit(proven_u8str_view_slice(s, off, at - off));   /* wrong: the tail is never emitted */
    off = at + sep.size;
}
```

It loses the text after the last separator, and that is wrong on the *common* case: `"a,b,c"`
gives two fields, `"a"` gives none, `""` gives none. Getting it right means hoisting the last
field out of the loop, which is exactly the step that gets skipped under a deadline. The
alternative callers actually reached for - one owned string per field - measured 3.4x slower
and one allocation per field (RFC-0004 section 2.2).

So the view vocabulary now has the rest of the words, all pure functions over views with no
allocation. Two rules hold for every one of them. **An ill-formed view** - `ptr == NULL` with
`size > 0` - **is treated as empty**, by a guard in each function. And **every empty result is
`{NULL, 0}`**, the spelling `proven_u8str_view_slice` already used, so an empty result carries no
position: test a view by its size, never by its pointer.

**Splitting keeps a permanent contract: n separators yield n + 1 fields**, counting
non-overlapping occurrences from the left. `"a,"` is `"a"` and an empty field; `",a"` is an
empty field and `"a"`; `"a,,b"` keeps its empty middle field, unlike `strtok`; `""` is one empty
field, not zero. An empty separator yields the whole input once - never an endless run of empty
fields, which is what the obvious implementation does, because a search for an empty needle
matches where it starts. The iterator points into your source, never into itself, so it can be
copied, and the copy continues on its own.

**Trimming knows exactly six bytes**: space, `\t`, `\n`, `\v`, `\f`, `\r`. Not the locale, and
not Unicode - a no-break space is not whitespace here. Prefix and suffix removal leave the view
unchanged when the affix is absent; that is not an error, and if you need to know whether it
fired, ask `proven_u8str_view_starts_with` first.

**`proven_u8str_view_find_last` returns a position**, the start of the last occurrence, and
occurrences may overlap: `find_last("aaa", "aa")` is 1. For an empty needle the position is
`size` - the same answer `_find` gives - which is the one result that is not a valid byte index.
It makes the same choices the forward search makes, from the same sample of the haystack: on
ordinary text it finds the rarest needle byte from the end and verifies around it, and on a
low-entropy haystack - long runs, a small alphabet - it switches to an algorithm that is linear
whatever the input (backward Shift-Or up to 64 bytes, a reverse Two-Way beyond).

**`proven_u8str_view_cmp` orders bytes unsigned, with a prefix first**, so `"\xFF"` sorts after
`"a"` and `"app"` before `"apple"`; a NUL inside a view is data. It answers by sign - not
necessarily -1, 0 or 1. `proven_u8str_view_cmp_ptr` is the same comparison shaped for
`proven_array_sort`, which passes pointers to the elements.

| API | Intent | Return |
|---|---|---|
| `proven_u8str_view_split(src, sep)` | Start splitting; the fields are views into `src`. | `proven_u8str_view_split_t` |
| `proven_u8str_view_split_next(&it, &field)` | The next field, or `false` when there are none. | `bool` |
| `proven_u8str_view_trim(s)` | Drop the six whitespace bytes from both ends. | `proven_u8str_view_t` |
| `proven_u8str_view_trim_start(s)`, `proven_u8str_view_trim_end(s)` | One end only. | `proven_u8str_view_t` |
| `proven_u8str_view_remove_prefix(s, prefix)` | `s` without `prefix`, or `s` unchanged. | `proven_u8str_view_t` |
| `proven_u8str_view_remove_suffix(s, suffix)` | `s` without `suffix`, or `s` unchanged. | `proven_u8str_view_t` |
| `proven_u8str_view_find_last(haystack, needle)` | Start of the last occurrence, or `PROVEN_INDEX_NOT_FOUND`. | `proven_size_t` |
| `proven_u8str_view_contains(haystack, needle)` | `find` from 0 is not `NOT_FOUND`. | `bool` |
| `proven_u8str_view_cmp(a, b)` | Bytewise unsigned order, prefix first; sign only. | `int` |
| `proven_u8str_view_cmp_ptr(pa, pb)` | `cmp` for `proven_array_sort`: pointers to views. | `int` |
| `proven_u8str_view_is_well_formed(s)` | False only for `{NULL, n > 0}`. | `bool` |

```text
typedef struct {
    proven_u8str_view_t rest;  /* not yet yielded; points into the caller's source bytes */
    proven_u8str_view_t sep;
    bool                done;  /* set once the final field has been yielded */
} proven_u8str_view_split_t;   /* copyable: a copy continues independently */
```

Wrong - ending a loop on the field, or on `_is_well_formed`. An empty field is `{NULL, 0}`, and so
is a slice past the end of the text; both are well formed. `_is_well_formed` says only that a
view is safe to read. End a split on `split_next`'s return value and a search on
`PROVEN_INDEX_NOT_FOUND`:

```text
while (proven_u8str_view_split_next(&it, &f) && f.ptr != NULL) { ... }  /* wrong: stops at the first empty field */
while (proven_u8str_view_is_well_formed(rest)) { ... }                 /* wrong: never false for a slice */
```

Wrong - reading the byte at `find_last`'s answer without checking the needle. For an empty
needle the answer is `size`:

```text
proven_size_t at = proven_u8str_view_find_last(s, needle);
char c = (char)s.ptr[at];   /* wrong when needle is empty: at == s.size, one past the end */
```

The worked example splits a record with trailing and doubled separators, trims each field, finds
the last dot, strips a double suffix, and sorts the names:

<!-- example: manual/examples/en/ex_03_view_ops.c -->
```c
#include <string.h>

/*
 * The everyday text jobs, done on views: split a line into fields, trim them,
 * strip a known prefix or suffix, find the last dot, and sort what you got.
 * Nothing here allocates except the array the sort works on; every result
 * points into the text you started with.
 *
 * Two rules hold throughout. An empty result is {NULL, 0}, so test a view by
 * its size, never its pointer. And a split loop ends on the return value of
 * split_next - n separators always give n + 1 fields, empty ones included.
 */

static bool is(proven_u8str_view_t v, const char *want) {
    return v.size == strlen(want) && (v.size == 0 || memcmp(v.ptr, want, v.size) == 0);
}

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* --- split, then trim each field --------------------------------------- */

    /* A record with a trailing separator and an empty field: five separators,
     * so six fields - the last one empty. The loop a person writes first
     * ("while a separator is found") would give five and lose the tail. */
    proven_u8str_view_t record = PROVEN_LIT(" report.tar.gz , draft.txt,,notes.md ,\tREADME ,");
    proven_u8str_view_t fields[8];
    int n = 0;
    proven_u8str_view_split_t it = proven_u8str_view_split(record, PROVEN_LIT(","));
    proven_u8str_view_t f;
    while (n < 8 && proven_u8str_view_split_next(&it, &f)) {
        fields[n++] = proven_u8str_view_trim(f);   /* ' ', \t, \n, \v, \f, \r - nothing else */
    }
    EXAMPLE_REQUIRE(n == 6, "five separators give six fields");
    EXAMPLE_REQUIRE(is(fields[0], "report.tar.gz") && is(fields[3], "notes.md") && is(fields[4], "README"),
                    "each field is trimmed on both ends");
    EXAMPLE_REQUIRE(fields[2].size == 0 && fields[5].size == 0, "the empty fields are kept, and tested by size");

    /* One-sided trims, for text where one end is significant. */
    EXAMPLE_REQUIRE(is(proven_u8str_view_trim_start(PROVEN_LIT("  indented  ")), "indented  "), "trim_start");
    EXAMPLE_REQUIRE(is(proven_u8str_view_trim_end(PROVEN_LIT("  indented  ")), "  indented"), "trim_end");

    /* --- prefixes, suffixes, and the last dot ------------------------------- */

    proven_u8str_view_t name = fields[0];
    /* The extension is after the LAST dot: find_last, not find. */
    proven_size_t dot = proven_u8str_view_find_last(name, PROVEN_LIT("."));
    EXAMPLE_REQUIRE(dot == 10, "the last dot in report.tar.gz is at 10");
    EXAMPLE_REQUIRE(is(proven_u8str_view_slice(name, dot + 1, name.size), "gz"), "so the extension is gz");

    /* remove_suffix leaves the view unchanged when the suffix is absent - no
     * error, so ask starts_with/ends_with first when you need to know. */
    EXAMPLE_REQUIRE(is(proven_u8str_view_remove_suffix(name, PROVEN_LIT(".tar.gz")), "report"), "the double suffix goes");
    EXAMPLE_REQUIRE(is(proven_u8str_view_remove_suffix(name, PROVEN_LIT(".zip")), "report.tar.gz"),
                    "an absent suffix changes nothing");
    EXAMPLE_REQUIRE(is(proven_u8str_view_remove_prefix(PROVEN_LIT("# heading"), PROVEN_LIT("# ")), "heading"),
                    "a known prefix goes");
    EXAMPLE_REQUIRE(proven_u8str_view_contains(fields[1], PROVEN_LIT("draft")), "contains is find != NOT_FOUND");

    /* --- sort the non-empty fields ------------------------------------------ */

    proven_result_array_t ra = proven_array_create(alloc, 8, sizeof(proven_u8str_view_t), alignof(proven_u8str_view_t));
    EXAMPLE_REQUIRE(proven_is_ok(ra.err), "creating the array must succeed");
    if (!proven_is_ok(ra.err)) return EXAMPLE_OK();
    proven_array_t names = ra.value;
    for (int i = 0; i < n; ++i) {
        if (fields[i].size > 0) (void)proven_array_push(&names, &fields[i]);
    }
    /* cmp_ptr is cmp shaped for a sort: it receives pointers to the views. Bytes
     * compare unsigned, and a prefix sorts first; "README" sorts before
     * lowercase names because 'R' is below 'd' in ASCII. */
    proven_array_sort(&names, proven_u8str_view_cmp_ptr);
    const proven_u8str_view_t *first = proven_array_get(&names, 0);
    const proven_u8str_view_t *last = proven_array_get(&names, 3);
    EXAMPLE_REQUIRE(first && is(*first, "README") && last && is(*last, "report.tar.gz"), "sorted bytewise");
    EXAMPLE_REQUIRE(proven_u8str_view_cmp(PROVEN_LIT("app"), PROVEN_LIT("apple")) < 0,
                    "cmp answers by sign - never compare it with -1");

    /* --- well-formed is not "found" or "not empty" --------------------------- */

    /* A slice past the end is {NULL, 0}, which is well formed - so this
     * predicate cannot end a loop or tell "empty" from "past the end". It only
     * says the view is safe to read. */
    proven_u8str_view_t past = proven_u8str_view_slice(name, 100, 5);
    EXAMPLE_REQUIRE(proven_u8str_view_is_well_formed(past) && past.size == 0, "past the end: empty and well formed");
    EXAMPLE_REQUIRE(!proven_u8str_view_is_well_formed((proven_u8str_view_t){ NULL, 3 }), "only {NULL, n > 0} is not");

    /* --- case, the ASCII way ------------------------------------------------- */

    /* HTTP field names, URL schemes and MIME types ignore the case of ASCII letters
     * and nothing else: no locale, no Unicode folding. */
    EXAMPLE_REQUIRE(proven_u8str_view_eq_ascii_ci(PROVEN_LIT("Content-Type"), PROVEN_LIT("content-TYPE")), "field names ignore ASCII case");
    EXAMPLE_REQUIRE(!proven_u8str_view_eq_ascii_ci(PROVEN_LIT("@"), PROVEN_LIT("`")), "a byte next to the letters is only itself");
    EXAMPLE_REQUIRE(proven_u8str_view_starts_with_ascii_ci(PROVEN_LIT("HTTPS://example.org"), PROVEN_LIT("https:")), "and so does a prefix test");
    EXAMPLE_REQUIRE(proven_u8str_view_ends_with_ascii_ci(PROVEN_LIT("REPORT.PDF"), PROVEN_LIT(".pdf")), "a suffix test too");
    EXAMPLE_REQUIRE(proven_u8str_view_cmp_ascii_ci(PROVEN_LIT("apple"), PROVEN_LIT("Banana")) < 0, "and an order that ignores case, for sorting names");
    /* To write a name in its lower-case form - HTTP/2 wants field names so - fold it a byte at a time. */
    proven_u8str_view_t field = PROVEN_LIT("X-Request-Id");
    proven_byte_t folded[16];
    for (proven_size_t i = 0; i < field.size; ++i) folded[i] = proven_ascii_lower(field.ptr[i]);
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_view_from_bytes(folded, field.size), PROVEN_LIT("x-request-id")), "lower case");
    EXAMPLE_REQUIRE(proven_ascii_lower(0xC3) == 0xC3 && proven_ascii_lower('[') == '[', "only 'A' to 'Z' change");

    /* A view of any buffer, without a cast at the call site. */
    const unsigned char raw[] = { 'G', 'E', 'T' };
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_view_from_bytes(raw, sizeof raw), PROVEN_LIT("GET")), "a view of raw bytes");

    printf("%d fields, %zu names sorted\n", n, (size_t)names.len);
    proven_array_destroy(&names);
    return EXAMPLE_OK();
}
```

### Bytes, sets of bytes and ASCII classes (`bytes.h`)

C's `memchr`, `strspn`, `strcspn`, `strpbrk` and `<ctype.h>`, over views and without a locale.
A search never reads past the view's `size`; a position is an index, or `PROVEN_INDEX_NOT_FOUND`.

| Function | Answers | C |
|---|---|---|
| `proven_mem_find_byte(v, b)`, `_find_last_byte` | the first (last) `b` in `v` | `memchr` |
| `proven_byteset_of(bytes)`, `proven_byteset_add`, `_has` | a set of bytes, 256 bits; zero-initialised is empty | - |
| `proven_mem_span(v, &set)` | how many bytes at the front are in the set | `strspn` |
| `proven_mem_span_not(v, &set)` | how many bytes at the front are not | `strcspn` |
| `proven_mem_find_any(v, &set)`, `_find_last_any` | the first (last) byte in the set | `strpbrk` |
| `proven_ascii_is_alpha`, `_digit`, `_alnum`, `_xdigit`, `_upper`, `_lower`, `_space`, `_blank`, `_cntrl`, `_print`, `_graph`, `_punct` | the "C" locale's classes for the 128 ASCII values; false for every byte from 0x80 | `isalpha` ... |
| `proven_ascii_upper(c)`, `proven_ascii_lower(c)` | 'a'-'z' to 'A'-'Z' and back; every other byte unchanged | `toupper`, `tolower` |
| `proven_ascii_digit_value(c)` | 0-9 for '0'-'9', 10-35 for a letter in either case, 255 otherwise | - |

They classify bytes, not characters: in UTF-8 text every byte of a non-ASCII character is in no
class, which is what a tokenizer of ASCII syntax wants.

**Integers in any base.** `proven_u8str_view_parse_u64`, `_u32`, `_i64` and `_i32` read an
integer in a base from 2 to 36 (C's `strtoull`, `strtoll`). The contract is that of the u16
parser of section 2: no whitespace skipped, no base 0, a "0x" only in base 16, `used` NULL when
the whole view must be the number, `PROVEN_ERR_OVERFLOW` when it does not fit.

<!-- example: manual/examples/en/ex_03_bytes.c -->
```c
/*
 * bytes.h: C's memchr, strspn, strcspn, strpbrk and <ctype.h>, over views and without a
 * locale - and integers in any base from 2 to 36. The program reads one configuration line,
 *
 *     mode = 0o755; mask=0xFF ; name="Readme.TXT" # comment
 *
 * the way a small tokenizer would: cut the comment, split at ';', split each field at '=',
 * trim the blanks, read the numbers. Nothing is copied and nothing is allocated: every piece is
 * a view into the line, and no search reads past the view it is given.
 */

static proven_mem_view_t mem_of(proven_u8str_view_t s) { return (proven_mem_view_t){ s.ptr, s.size }; }

/* One letter per ASCII class, the first that fits: what a lexer asks of each byte. */
static char class_of(proven_byte_t c) {
    if (proven_ascii_is_blank(c)) return 'b';             /* space and tab */
    if (proven_ascii_is_space(c)) return 's';             /* newline, vertical tab, form feed, CR */
    if (proven_ascii_is_cntrl(c)) return 'c';             /* the other controls, and DEL */
    if (proven_ascii_is_digit(c)) return 'd';
    if (proven_ascii_is_xdigit(c)) return 'x';            /* a-f, A-F */
    if (proven_ascii_is_upper(c)) return 'U';
    if (proven_ascii_is_lower(c)) return 'l';
    if (proven_ascii_is_punct(c)) return 'p';
    return '?';                                           /* from 0x80 up: in no class */
}

int main(void) {
    const proven_u8str_view_t line = PROVEN_LIT("mode = 0o755; mask=0xFF ; name=\"Readme.TXT\" # comment");

    /* memchr: the comment starts at the first '#'; strrchr: the last quote. */
    const proven_size_t hash = proven_mem_find_byte(mem_of(line), '#');
    EXAMPLE_REQUIRE(hash == 44, "the comment begins at byte 44");
    const proven_u8str_view_t body = proven_u8str_view_slice(line, 0, hash);
    EXAMPLE_REQUIRE(proven_mem_find_last_byte(mem_of(body), '"') == 42, "the closing quote");
    EXAMPLE_REQUIRE(proven_mem_find_byte(mem_of(body), '@') == PROVEN_INDEX_NOT_FOUND, "no '@' at all");

    /* Sets of bytes for strspn / strcspn / strpbrk. */
    proven_byteset_t blanks = { { 0, 0, 0, 0 } };
    proven_byteset_add(&blanks, ' ');
    proven_byteset_add(&blanks, '\t');
    const proven_byteset_t punct = proven_byteset_of(mem_of(PROVEN_LIT(";=\"")));
    EXAMPLE_REQUIRE(proven_byteset_has(&punct, '=') && !proven_byteset_has(&punct, '#'), "set membership");
    EXAMPLE_REQUIRE(proven_mem_find_any(mem_of(body), &punct) == 5, "strpbrk: the first of ; = \" is the '='");
    EXAMPLE_REQUIRE(proven_mem_find_last_any(mem_of(body), &punct) == 42, "and the last is the closing quote");

    /* Split at ';', then each field at '=', trimming blanks with the span functions. */
    const proven_byteset_t semi = proven_byteset_of(mem_of(PROVEN_LIT(";")));
    const proven_byteset_t eq = proven_byteset_of(mem_of(PROVEN_LIT("=")));
    proven_u64 values[2] = { 0, 0 };
    int fields = 0;
    proven_u8str_view_t rest = body;
    while (rest.size) {
        const proven_size_t len = proven_mem_span_not(mem_of(rest), &semi);          /* strcspn */
        proven_u8str_view_t field = proven_u8str_view_slice(rest, 0, len);
        rest = proven_u8str_view_slice(rest, len < rest.size ? len + 1 : len, rest.size);
        const proven_size_t lead = proven_mem_span(mem_of(field), &blanks);          /* strspn */
        field = proven_u8str_view_slice(field, lead, field.size);
        const proven_size_t keylen = proven_mem_span_not(mem_of(field), &eq);
        proven_u8str_view_t key = proven_u8str_view_trim_end(proven_u8str_view_slice(field, 0, keylen));
        proven_u8str_view_t val = proven_u8str_view_trim(proven_u8str_view_slice(field, keylen + 1, field.size));
        /* Numbers: "0o" means octal here, "0x" hex - the parser takes a base, it does not guess. */
        if (val.size > 2 && val.ptr[0] == '0' && proven_ascii_lower(val.ptr[1]) == 'o' && fields < 2) {
            EXAMPLE_REQUIRE(proven_u8str_view_parse_u64(proven_u8str_view_slice(val, 2, val.size), 8, NULL, &values[fields]) == PROVEN_OK, "octal");
        } else if (val.size > 0 && proven_ascii_is_digit(val.ptr[0]) && fields < 2) {
            EXAMPLE_REQUIRE(proven_u8str_view_parse_u64(val, 16, NULL, &values[fields]) == PROVEN_OK, "hex, its 0x taken by the parser");
        } else {
            /* A word: its letters folded to upper case, by bytes. */
            proven_byte_t up[32];
            proven_size_t n = 0;
            for (proven_size_t i = 0; i < val.size && n < sizeof up; i++)
                if (proven_ascii_is_alnum(val.ptr[i]) || val.ptr[i] == '.') up[n++] = proven_ascii_upper(val.ptr[i]);
            EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_view_from_bytes(up, n), PROVEN_LIT("README.TXT")), "the name, upper case");
        }
        EXAMPLE_REQUIRE(key.size > 0 && proven_ascii_is_alpha(key.ptr[0]), "every key starts with a letter");
        fields++;
    }
    EXAMPLE_REQUIRE(fields == 3 && values[0] == 0755 && values[1] == 255, "mode 0o755 and mask 0xFF");

    /* Signed numbers, and other bases: 2 to 36, digits '0'-'9' then letters in either case. */
    proven_i64 delta = 0;
    proven_u32 bits = 0;
    proven_i32 small = 0;
    proven_size_t used = 0;
    EXAMPLE_REQUIRE(proven_u8str_view_parse_i64(PROVEN_LIT("-42px"), 10, &used, &delta) == PROVEN_OK && delta == -42 && used == 3,
                    "with `used`, the number at the front and how far it went");
    EXAMPLE_REQUIRE(proven_u8str_view_parse_u32(PROVEN_LIT("1010"), 2, NULL, &bits) == PROVEN_OK && bits == 10, "binary");
    EXAMPLE_REQUIRE(proven_u8str_view_parse_i32(PROVEN_LIT("zz"), 36, NULL, &small) == PROVEN_OK && small == 1295, "base 36");
    EXAMPLE_REQUIRE(proven_u8str_view_parse_u32(PROVEN_LIT("4294967296"), 10, NULL, &bits) == PROVEN_ERR_OVERFLOW, "too big is an error");
    EXAMPLE_REQUIRE(proven_u8str_view_parse_u32(PROVEN_LIT(" 7"), 10, NULL, &bits) == PROVEN_ERR_INVALID_ARG, "no whitespace skipped");
    EXAMPLE_REQUIRE(proven_ascii_digit_value('f') == 15 && proven_ascii_digit_value('Z') == 35 && proven_ascii_digit_value('-') == 255, "digit values");

    /* The classes of each byte, as a lexer sees them. */
    const proven_u8str_view_t sample = PROVEN_LIT("a1 F\t#\x7f\xc3");
    char classes[16];
    for (proven_size_t i = 0; i < sample.size; i++) classes[i] = class_of(sample.ptr[i]);
    classes[sample.size] = 0;
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_view_from_bytes(classes, sample.size), PROVEN_LIT("xdbxbpc?")), "a1 F<tab>#<del><0xC3>: hex letter, digit, blank, hex letter, blank, punct, control, none");
    EXAMPLE_REQUIRE(proven_ascii_is_print(' ') && !proven_ascii_is_graph(' ') && proven_ascii_is_graph('~'), "print includes space, graph does not");

    printf("mode %llo, mask %llu, classes %s\n", (unsigned long long)values[0], (unsigned long long)values[1], classes);
    return EXAMPLE_OK();
}
```

## 2. U16 strings and views

### Why a second string type exists at all

UTF-8 is the right default and this library commits to it. `proven_u16str_t` exists for one
reason: **the Windows API is UTF-16.** Every "wide" entry point - `CreateFileW`, `GetEnvironmentVariableW`,
the whole `W` family - takes `wchar_t *`, which on Windows is 16 bits. A library that talks to
those APIs needs a type that holds their code units without pretending they are bytes.

So this is a boundary type. You use it where you touch a UTF-16 API, and you use `proven_u8str_t`
everywhere else. It is deliberately small - create, destroy, append, and length - because it is
not meant to be the type your program thinks in.

Two things to hold on to, because they are the source of every UTF-16 bug:

- **A code unit is not a character.** UTF-16 encodes anything outside the Basic Multilingual Plane
  as a *surrogate pair* - two `proven_u16` values that mean one character. An emoji is two code
  units. Slicing between them produces an unpaired surrogate, which is not valid UTF-16.
- **`size` here counts code units, not bytes.** `proven_u16str_view_t.size` is a count of
  `proven_u16` values; the `proven_buf_t` underneath tracks bytes, which is why
  `proven_u16str_len` divides. Mixing the two units is the most common mistake with this type.

You build a `proven_u16str_t` from a `u"..."` literal, from code units you already have, or -
the usual case - by converting the UTF-8 your program holds, with `utf.h` (next subsection).

U16 APIs are excluded when `PROVEN_NO_U16STR` is defined, which is the default in freestanding
builds - a bare-metal target has no Windows API to talk to.

Wrong - assuming one code unit is one character:

```text
proven_u16str_view_t v = ...;                 /* text containing an emoji */
proven_size_t chars = proven_u16str_len(&s);  /* wrong: that is code units */
```

### Structures

```text
typedef struct {
    const proven_u16 *ptr;
    proven_size_t size;
} proven_u16str_view_t;

typedef struct {
    proven_buf_t internal;
} proven_u16str_t;

typedef struct {
    proven_err_t err;
    proven_u16str_t value;
} proven_result_u16str_t;
```

### Macro

| Macro | Intent |
|---|---|
| `PROVEN_U16_LIT(s)` | Make a `proven_u16str_view_t` from a UTF-16 literal expression `u"..."`. |

### U16 functions

| API | Intent | Return |
|---|---|---|
| `proven_u16str_create(alloc, unit_limit)` | Create empty owned U16 string. | `proven_result_u16str_t`. |
| `proven_u16str_create_from_view(alloc, view)` | Copy U16 view into owned string. | `proven_result_u16str_t`. |
| `proven_u16str_destroy(alloc, str)` | Free owned U16 storage. | void. |
| `proven_u16str_append(str, data)` | Atomic fixed-capacity append. | `proven_err_t`. |
| `proven_u16str_append_partial(str, data)` | Truncating append. | `proven_result_size_t`. |
| `proven_u16str_append_grow(alloc, str, data)` | Atomic growable append. | `proven_err_t`. |
| `proven_u16str_as_ptr(str)` | Return internal `proven_u16` pointer. | `const proven_u16 *`. |
| `proven_u16str_len(str)` | Return length in code units. | `proven_size_t`. |

Example:

```c
#ifndef PROVEN_NO_U16STR
proven_result_u16str_t r =
    proven_u16str_create_from_view(alloc, PROVEN_U16_LIT("hello"));
if (!proven_is_ok(r.err)) {
    return;
}
proven_u16str_t s = r.value;

(void)proven_u16str_append_grow(alloc, &s, PROVEN_U16_LIT(" world"));

/* Length is in code units, not characters: "hello world" is 11 units. */
proven_size_t units = proven_u16str_len(&s);
(void)units;

proven_u16str_destroy(alloc, &s);
#endif
```

Note: `proven_u16` is a code unit, not necessarily one full Unicode character. UTF-16 surrogate pairs use two code units.

### Working with Win32 wide strings: the view vocabulary

A program that calls Win32's wide functions holds NUL-terminated 16-bit text and, in C, reaches
for `wcslen`, `wcscmp`, `wcsstr`, `wcstok` and `wcstoul`. Since v0.112.0 `u16str.h` has the same
view vocabulary as `u8str.h`, in units: take a view once with `proven_u16str_view_from_cstr` and
the length is known from then on; compare, search, trim and split without a terminator or a
hidden `wcstok` state; read numbers with an explicit base and an overflow error; copy into a
fixed buffer with a result that says whether it was cut. On Windows `wchar_t` is the same C type
as `proven_u16`, so a `const wchar_t *` passes without a cast. Nothing here allocates, and the
rules are `u8str.h`'s: an empty result is `{NULL, 0}`, a search that misses returns
`PROVEN_INDEX_NOT_FOUND`. A unit is a number to all of them - a surrogate pair is two units, and
case-insensitive means ASCII letters only.

| API | Replaces | Returns |
|---|---|---|
| `proven_u16_cstr_len(s)`, `proven_u16str_view_from_cstr(s)` | `wcslen` | `proven_size_t`, a view |
| `proven_u16str_as_view(str)` | - | a view of an owned string |
| `proven_u16str_view_eq(a, b)`, `proven_u16str_view_cmp(a, b)` | `wcscmp` | 1/0; a sign |
| `proven_u16str_view_starts_with(s, p)`, `proven_u16str_view_ends_with(s, p)` | `wcsncmp` | 1/0 |
| `proven_u16str_view_eq_ascii_ci`, `_cmp_ascii_ci`, `_starts_with_ascii_ci`, `_ends_with_ascii_ci` | `_wcsicmp` on ASCII | 1/0; a sign |
| `proven_u16_ascii_lower(unit)` | `towlower` on ASCII | the unit |
| `proven_u16str_view_find(h, start, n)`, `proven_u16str_view_find_last(h, n)` | `wcsstr` | a position |
| `proven_u16str_view_find_unit(h, start, u)`, `proven_u16str_view_find_last_unit(h, u)` | `wcschr`, `wcsrchr` | a position |
| `proven_u16str_view_contains(h, n)` | `wcsstr != NULL` | `bool` |
| `proven_u16str_view_slice(s, i, n)`, `proven_u16str_view_trim(s)`, `_trim_start`, `_trim_end`, `_remove_prefix`, `_remove_suffix` | pointer arithmetic | a view |
| `proven_u16str_view_split(src, sep)` + `proven_u16str_view_split_next(&it, &field)` | - | n separators, n + 1 fields |
| `proven_u16str_view_tokens(src, set)` + `proven_u16str_view_tokens_next(&it, &tok)` | `wcstok` | non-empty tokens |
| `proven_u16str_view_parse_u64/_i64/_u32/_i32(s, base, used, &out)` | `wcstoul`, `wcstol` | `proven_err_t` |
| `proven_u16str_view_copy_to(buf, cap, view)` | `wcsncpy`, `wcscpy_s` | `proven_result_size_t` |

The number readers are stricter than `wcstoul` on purpose: they skip no whitespace, and an
unsigned one refuses a sign, where `wcstoul(L"-1")` returns the largest value. Pass `used` as
NULL to require the whole view to be the number, or a pointer to read a number at the front and
learn where it ended. There is no 16-bit `fmt_to`: format with `proven_fmt_to` and convert with
`proven_utf8_to_utf16` below.

```c
#ifndef PROVEN_NO_U16STR
/* A command line as Win32 hands it over, split into switches. */
static const proven_u16 cmdline[] = u"setup.exe  /Quiet /LOG=install.txt /retry:0x10";
proven_u16str_view_tokens_t it = proven_u16str_view_tokens(proven_u16str_view_from_cstr(cmdline), PROVEN_U16_LIT(" "));
proven_u16str_view_t arg;
bool quiet = false;
proven_u32 retries = 0;
proven_u16 log_name[16];
while (proven_u16str_view_tokens_next(&it, &arg)) {
    if (proven_u16str_view_eq_ascii_ci(arg, PROVEN_U16_LIT("/quiet"))) {
        quiet = true;
    } else if (proven_u16str_view_starts_with_ascii_ci(arg, PROVEN_U16_LIT("/log="))) {
        proven_u16str_view_t name = proven_u16str_view_slice(arg, 5, arg.size);
        proven_result_size_t c = proven_u16str_view_copy_to(log_name, 16, name);
        if (c.err == PROVEN_ERR_OUT_OF_BOUNDS) return;   /* cut: a name this long is refused */
    } else if (proven_u16str_view_starts_with(arg, PROVEN_U16_LIT("/retry:"))) {
        proven_u16str_view_t n = proven_u16str_view_remove_prefix(arg, PROVEN_U16_LIT("/retry:"));
        if (!proven_is_ok(proven_u16str_view_parse_u32(n, 16, NULL, &retries))) return;
    }
}
/* quiet, log_name "install.txt", retries 16. */
(void)quiet;

/* The extension of a path, from the last dot. */
proven_u16str_view_t path = PROVEN_U16_LIT("C:\\Temp\\setup.log ");
path = proven_u16str_view_trim(path);
proven_size_t dot = proven_u16str_view_find_last_unit(path, u'.');
bool is_log = dot != PROVEN_INDEX_NOT_FOUND &&
              proven_u16str_view_ends_with_ascii_ci(path, PROVEN_U16_LIT(".LOG"));
(void)is_log;

/* The rest of the vocabulary, on a registry-style value "Name=Setup;Version=2;Delta=-3". */
proven_u16str_view_split_t fields = proven_u16str_view_split(PROVEN_U16_LIT("Name=Setup;Version=2;Delta=-3"), PROVEN_U16_LIT(";"));
proven_u16str_view_t field;
proven_u64 version = 0;
proven_i64 delta = 0;
proven_i32 small = 0;
while (proven_u16str_view_split_next(&fields, &field)) {
    proven_size_t eq = proven_u16str_view_find_unit(field, 0, u'=');
    if (eq == PROVEN_INDEX_NOT_FOUND) continue;
    proven_u16str_view_t key = proven_u16str_view_slice(field, 0, eq);
    proven_u16str_view_t val = proven_u16str_view_slice(field, eq + 1, field.size);
    if (proven_u16str_view_eq(key, PROVEN_U16_LIT("Version"))) {
        (void)proven_u16str_view_parse_u64(val, 10, NULL, &version);
    } else if (proven_u16str_view_cmp_ascii_ci(key, PROVEN_U16_LIT("delta")) == 0) {
        (void)proven_u16str_view_parse_i64(val, 10, NULL, &delta);
        (void)proven_u16str_view_parse_i32(val, 10, NULL, &small);
    }
}
/* Ordering, searching from either end, and the pieces of a trim. */
int order = proven_u16str_view_cmp(PROVEN_U16_LIT("a"), PROVEN_U16_LIT("b"));   /* negative */
proven_size_t first = proven_u16str_view_find(path, 0, PROVEN_U16_LIT("\\"));
proven_size_t last = proven_u16str_view_find_last(path, PROVEN_U16_LIT("\\"));
bool has_temp = proven_u16str_view_contains(path, PROVEN_U16_LIT("Temp"));
bool ends_log = proven_u16str_view_ends_with(path, PROVEN_U16_LIT(".log"));
proven_u16str_view_t stem = proven_u16str_view_remove_suffix(path, PROVEN_U16_LIT(".log"));
proven_u16str_view_t left = proven_u16str_view_trim_start(PROVEN_U16_LIT("  x  "));   /* "x  " */
proven_u16str_view_t right = proven_u16str_view_trim_end(PROVEN_U16_LIT("  x  "));    /* "  x" */
proven_u16 lower = proven_u16_ascii_lower(u'Q');                                     /* u'q' */
proven_size_t units = proven_u16_cstr_len(cmdline);
(void)order; (void)first; (void)last; (void)has_temp; (void)ends_log; (void)stem; (void)left; (void)right; (void)lower; (void)units;

/* An owned string is searched through its view. */
proven_result_u16str_t owned = proven_u16str_create_from_view(alloc, PROVEN_U16_LIT("report.txt"));
if (proven_is_ok(owned.err)) {
    proven_size_t at = proven_u16str_view_find_unit(proven_u16str_as_view(&owned.value), 0, u'.');
    (void)at;
    proven_u16str_destroy(alloc, &owned.value);
}
#endif
```

### Converting between UTF-8 and UTF-16 (`utf.h`)

The program holds UTF-8; the Windows wide API wants UTF-16; the names and text that API hands
back are UTF-16 and the rest of the program wants them as UTF-8. Every program that crosses that
line needs a converter, and a converter has to decide what to do with text that is not valid:
a stray continuation byte, an overlong encoding, an encoded surrogate, a lone surrogate on the
UTF-16 side. The tempting answer is to repair it - swap in U+FFFD and carry on - and it is the
wrong one for a library that hands file names to the operating system: a repaired name is a
different name, and the program opens a file it was never asked to open.

**So `utf.h` is strict unless you ask by name.** Malformed input is `PROVEN_ERR_INVALID_ENCODING`,
and the forms that write into your memory write nothing when they refuse. The one exception is
the four `_lossy` functions (since v0.112.0), for text that must arrive whole even when a piece
of it is broken - a report built from what users' files contain: they put U+FFFD where a
character cannot be decoded, and say so in their name, so a file name never goes through one by
accident.

**Malformed and incomplete are different answers.** Text read in pieces - from a pipe, a
buffered writer, a console - can end in the middle of a character that the next piece
completes. The partial forms stop there with `PROVEN_ERR_NEED_MORE` and report how much input
they used, so you keep the tail and try again with more. The whole-text forms have no "more" to
wait for, so for them a text that ends mid-character is malformed.

The three shapes are the ones the rest of the library uses: measure then convert into a buffer
you own, all or nothing; grow an owned string, all or nothing; and a partial form that converts
whole characters until the input, the output or the valid text runs out. A partial conversion
never writes half a surrogate pair or half a UTF-8 sequence.

**Disjoint buffers.** All converting functions (strict, `_lossy`, `_partial`, and `_append_to_*`)
require non-overlapping input and output storage: any byte overlap between `src` and the
declared output `[out, out + out_cap * sizeof(elem))` (or `dst`'s buffer) is refused with
`PROVEN_ERR_INVALID_ARG` without writing, and a `proven_u16` count whose byte size overflows
`proven_size_t` returns `PROVEN_ERR_OVERFLOW`.

| API | Intent | Return |
|---|---|---|
| `proven_utf8_to_utf16_size(src)` | Code units `src` converts to; validates. | `proven_result_size_t` |
| `proven_utf16_to_utf8_size(src, n)` | UTF-8 bytes `n` code units convert to; validates. | `proven_result_size_t` |
| `proven_utf8_to_utf16(src, out, out_cap, &written)` | All of `src` into `out`, or nothing. No terminator. | `proven_err_t` |
| `proven_utf16_to_utf8(src, n, out, out_cap, &written)` | The same, the other way. | `proven_err_t` |
| `proven_utf8_to_utf16_partial(src, out, out_cap)` | Whole characters until something stops it. | `proven_utf_step_t` |
| `proven_utf16_to_utf8_partial(src, n, out, out_cap)` | The same, the other way; a trailing high surrogate is `NEED_MORE`. | `proven_utf_step_t` |
| `proven_utf8_append_to_u16str(alloc, dst, src)` | Append the UTF-16 of `src`, growing `dst`; all or nothing. | `proven_err_t` |
| `proven_utf16_append_to_u8str(alloc, dst, src, n)` | Append the UTF-8 of `n` code units, growing `dst`; all or nothing. | `proven_err_t` |
| `proven_utf8_decode_next(s, pos)` | The one character at byte `pos`, or why not; `len` is always the step to take. | `proven_utf8_char_t` |
| `proven_utf8_encode_one(cp, out)` | One code point as UTF-8 into `out[0..3]`. | Its length, 1 to 4; 0 for a surrogate or above U+10FFFF. |
| `proven_utf8_validate(s, bad_at)` | Whether all of `s` is well-formed UTF-8 (a character cut off at the end is not). | `PROVEN_OK`, or `PROVEN_ERR_INVALID_ENCODING` and the first bad offset in `*bad_at`. |
| `proven_utf8_to_utf16_lossy(src, out, out_cap, written)`, `proven_utf16_to_utf8_lossy(src, n, out, out_cap, written)` | All of `src`, one U+FFFD per malformed part (per maximal subpart for UTF-8, per unpaired surrogate unit for UTF-16); all or nothing on `OUT_OF_BOUNDS`. | `proven_err_t`, never `INVALID_ENCODING` |
| `proven_utf8_to_utf16_lossy_size(src)`, `proven_utf16_to_utf8_lossy_size(src, n)` | What the lossy forms will write. | `proven_result_size_t` |

```c
/* A report written from text read out of users' files: one broken name must not lose it all. */
static const proven_u16 name[] = { 'r', 'e', 'p', 0xD800, 'o', 'r', 't' };   /* a lone surrogate */
proven_result_size_t need = proven_utf16_to_utf8_lossy_size(name, 7);           /* 9: EF BF BD for it */
proven_byte_t line[16];
proven_size_t got = 0;
if (proven_is_ok(need.err) && need.value <= sizeof line &&
    proven_is_ok(proven_utf16_to_utf8_lossy(name, 7, line, sizeof line, &got))) {
    /* line is "rep\xEF\xBF\xBDort" */
}
proven_u16 wide[16];
proven_size_t units = 0;
(void)proven_utf8_to_utf16_lossy(proven_u8str_view_from_bytes("a\xC0z", 3), wide, 16, &units);   /* a U+FFFD z */
(void)proven_utf8_to_utf16_lossy_size(proven_u8str_view_from_bytes("a\xC0z", 3));
```

```text
typedef struct {
    proven_err_t  err;       /* OK, OUT_OF_BOUNDS (output full), NEED_MORE (input ends
                                mid-character), INVALID_ENCODING (malformed at `consumed`),
                                INVALID_ARG (null pointer or overlapping buffers),
                                OVERFLOW (`proven_u16` byte count overflows) */
    proven_size_t consumed;  /* input units used: bytes for UTF-8, code units for UTF-16 */
    proven_size_t written;   /* output units written */
} proven_utf_step_t;

typedef enum {
    PROVEN_TEXT_UTF8, PROVEN_TEXT_UTF16LE, PROVEN_TEXT_UTF16BE,
    PROVEN_TEXT_AUTO         /* readers only: decided by a byte order mark */
} proven_text_encoding_t;    /* for the u16 writers and readers in stream.h (chapter 5) */

typedef struct {
    proven_err_t  err;       /* OK, INVALID_ENCODING, NEED_MORE, EOF, OUT_OF_BOUNDS, INVALID_ARG */
    proven_u32    cp;        /* the scalar value when err is OK; 0 otherwise */
    proven_size_t len;       /* bytes this step covers: the character, the maximal subpart of
                                malformed input, or the bytes left when the text ends mid-character */
} proven_utf8_char_t;
```

Wrong - widening each byte into a code unit. It is right for ASCII, which is why it survives
testing, and it turns every other character into two or three meaningless units. The library's
own `proven_time_u16_fmt` did exactly this with a caller's non-ASCII day names until `utf.h`
existed:

```text
for (size_t i = 0; i < text.size; ++i) {
    proven_u16 unit = (proven_u16)text.ptr[i];        /* wrong: a byte is not a code unit */
    (void)proven_u16str_append_grow(alloc, &wide, (proven_u16str_view_t){ &unit, 1 });
}
```

Wrong - converting pieces with the whole-text form. The piece that ends inside a character is
refused as malformed, although the text is fine; use the partial form and carry the tail:

```text
proven_utf8_to_utf16(piece, out, cap, &n);   /* wrong for pieces: a split character is INVALID */
```

**One character at a time.** A segmenter, a shaper or a lexer walks text a character at a time,
and wants a malformed byte reported where it is rather than the whole text refused.
`proven_utf8_decode_next` decodes the one character at a byte offset under the same strict rules,
and its `len` is always the step to take: the character's length, or for malformed input the
*maximal subpart* - the longest prefix that was still a valid start - which is where Unicode says
to resynchronise. Nothing is substituted. A program that draws text puts one U+FFFD per malformed
step, which is Unicode's recommended practice; one that validates stops at the first.

```c
proven_u8str_view_t text = PROVEN_LIT("a\xC3\xA9\xFF" "z\xE2\x82");
proven_size_t chars = 0, malformed = 0;
for (proven_size_t pos = 0; pos < text.size;) {
    proven_utf8_char_t c = proven_utf8_decode_next(text, pos);
    if (c.err == PROVEN_OK) ++chars;                             /* c.cp: 'a', U+00E9, 'z' */
    else if (c.err == PROVEN_ERR_INVALID_ENCODING) ++malformed;  /* the FF: one step */
    /* PROVEN_ERR_NEED_MORE: E2 82 start a character this text never finished */
    pos += c.len;                                                /* at least 1 inside the text */
}
(void)chars; (void)malformed;
```

The worked example converts a Korean file name for a wide API and back, shows the refusal that
writes nothing, grows owned strings both ways, and carries a character split between two pieces:

<!-- example: manual/examples/en/ex_03_utf.c -->
```c
#include <string.h>

/*
 * The program thinks in UTF-8; a Windows "wide" call wants UTF-16. utf.h is the
 * crossing, in both directions, and it is strict: text that is not valid UTF-8
 * or UTF-16 is refused, never repaired. A converter that quietly swaps a bad
 * byte for a question mark has changed a file name you were about to open.
 *
 * Three shapes, as everywhere in this library: measure-then-convert into a
 * buffer you own (all or nothing), grow an owned string (all or nothing), and a
 * partial form for text that arrives in pieces.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* A Korean file name ("report.txt": three Hangul syllables and ".txt"), as the rest
     * of the program holds it: UTF-8. */
    proven_u8str_view_t name = PROVEN_LIT("\xEB\xB3\xB4\xEA\xB3\xA0\xEC\x84\x9C.txt");

    /* --- measure, then convert into your own buffer ------------------------ */

    /* Ask first: the answer is in code units, and it also validates. Nine bytes
     * of Hangul are three code units here, not nine. */
    proven_result_size_t need = proven_utf8_to_utf16_size(name);
    EXAMPLE_REQUIRE(proven_is_ok(need.err) && need.value == 7, "3 syllables + \".txt\" are 7 code units");

    /* One more unit for the NUL a wide API expects; the converter writes none. */
    proven_u16 wide[16];
    proven_size_t units = 0;
    proven_err_t err = proven_utf8_to_utf16(name, wide, 15, &units);
    EXAMPLE_REQUIRE(proven_is_ok(err) && units == 7, "the name converts whole");
    wide[units] = 0;
    EXAMPLE_REQUIRE(wide[0] == 0xBCF4, "the first code unit is the syllable, not its first byte");
    /* On Windows: CreateFileW((LPCWSTR)wide, ...). Not called here, so this runs everywhere. */

    /* And back: a name a wide API returned, as UTF-8 for everything else. */
    proven_result_size_t back = proven_utf16_to_utf8_size(wide, units);
    EXAMPLE_REQUIRE(proven_is_ok(back.err) && back.value == name.size, "the reverse size is the original byte count");
    proven_byte_t bytes[32];
    proven_size_t nbytes = 0;
    err = proven_utf16_to_utf8(wide, units, bytes, sizeof bytes, &nbytes);
    EXAMPLE_REQUIRE(proven_is_ok(err) && nbytes == name.size && memcmp(bytes, name.ptr, nbytes) == 0,
                    "the round trip gives the same bytes");

    /* --- strict: malformed text is refused, and nothing is written ------- */

    /* A lone continuation byte, as a truncated or mis-decoded name would have. */
    proven_u8str_view_t broken = PROVEN_LIT("bad\x80.txt");
    wide[0] = 0x1234;
    err = proven_utf8_to_utf16(broken, wide, 15, &units);
    EXAMPLE_REQUIRE(err == PROVEN_ERR_INVALID_ENCODING, "a stray continuation byte is refused");
    EXAMPLE_REQUIRE(units == 0 && wide[0] == 0x1234, "and the output is untouched");

    /* --- grow an owned string ---------------------------------------------- */

    proven_result_u16str_t r = proven_u16str_create(alloc, 4);
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "creating the wide path must succeed");
    proven_u16str_t path = r.value;
    err = proven_utf8_append_to_u16str(alloc, &path, PROVEN_LIT("C:\\reports\\"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "the directory appends");
    err = proven_utf8_append_to_u16str(alloc, &path, name);
    EXAMPLE_REQUIRE(proven_is_ok(err) && proven_u16str_len(&path) == 11 + 7, "and the name, growing the string");
    EXAMPLE_REQUIRE(proven_u16str_as_ptr(&path)[18] == 0, "still NUL-terminated for the system call");

    /* A failed append changes nothing: no half-converted tail. */
    err = proven_utf8_append_to_u16str(alloc, &path, broken);
    EXAMPLE_REQUIRE(err == PROVEN_ERR_INVALID_ENCODING && proven_u16str_len(&path) == 18, "a refused append leaves the path as it was");

    proven_result_u8str_t r8 = proven_u8str_create(alloc, 8);
    EXAMPLE_REQUIRE(proven_is_ok(r8.err), "creating the UTF-8 copy must succeed");
    proven_u8str_t copy = r8.value;
    err = proven_utf16_append_to_u8str(alloc, &copy, proven_u16str_as_ptr(&path), proven_u16str_len(&path));
    EXAMPLE_REQUIRE(proven_is_ok(err) && copy.internal.len == 11 + name.size, "the whole path comes back as UTF-8");

    /* --- partial: text that arrives in pieces ------------------------------ */

    /* A reader hands over 4 bytes at a time, and the second syllable is split after its first
     * byte. The partial form converts what is whole, stops with NEED_MORE, and
     * says how much it used; the caller keeps the rest and adds the next piece. */
    proven_u16 out[8];
    proven_utf_step_t st = proven_utf8_to_utf16_partial((proven_u8str_view_t){ name.ptr, 4 }, out, 8);
    EXAMPLE_REQUIRE(st.err == PROVEN_ERR_NEED_MORE && st.consumed == 3 && st.written == 1,
                    "one whole syllable, and the start of the next kept back");
    st = proven_utf8_to_utf16_partial((proven_u8str_view_t){ name.ptr + st.consumed, 6 }, out + 1, 7);
    EXAMPLE_REQUIRE(proven_is_ok(st.err) && st.written == 2 && out[1] == 0xACE0, "with the next piece it completes");

    /* The same distinction in the other direction: a high surrogate at the end
     * may be half of a pair whose other half is in the next piece. */
    const proven_u16 emoji_half[] = { 'o', 'k', 0xD83D };
    proven_byte_t u8out[16];
    st = proven_utf16_to_utf8_partial(emoji_half, 3, u8out, sizeof u8out);
    EXAMPLE_REQUIRE(st.err == PROVEN_ERR_NEED_MORE && st.consumed == 2, "a trailing high surrogate waits");

    /* --- one character out, and a whole text checked -------------------------- */

    /* Encoding refuses what is not a character: a lone surrogate, or past U+10FFFF. */
    proven_byte_t one[4];
    EXAMPLE_REQUIRE(proven_utf8_encode_one(0xBCF4, one) == 3 && one[0] == 0xEB, "a Hangul syllable is three bytes");
    EXAMPLE_REQUIRE(proven_utf8_encode_one(0xD83D, one) == 0, "a surrogate is not a character");

    /* Validation says where the text stops being UTF-8. */
    proven_size_t bad = 0;
    EXAMPLE_REQUIRE(proven_utf8_validate(name, NULL) == PROVEN_OK, "the name is valid UTF-8");
    EXAMPLE_REQUIRE(proven_utf8_validate(PROVEN_LIT("ok\xC3"), &bad) == PROVEN_ERR_INVALID_ENCODING && bad == 2, "a cut-off character is found at its first byte");

    printf("converted a %zu-byte name to %zu code units and back\n", (size_t)name.size, (size_t)need.value);

    proven_u8str_destroy(alloc, &copy);
    proven_u16str_destroy(alloc, &path);
    return EXAMPLE_OK();
}
```

### Case and character classes (`unicode.h`)

Upper-casing text is not a matter of one letter at a time. The capital of the German sharp s is two
letters; a Greek sigma is written one way inside a word and another at its end; in Turkish `i` and
`I` are not a pair. `toupper` knows none of it, and `towupper` answers by whatever locale the process
happens to have.

`unicode.h` answers from the Unicode Character Database. Text goes through
`proven_u8str_append_upper`, `_lower` and `_fold`, which take the full mappings and append to a
string you own. `proven_case_t` says whose rules, in the call: two threads cannot disagree about it.
The functions on one code point (`proven_cp_to_upper` and the rest) are the *simple* mappings, one to
one: right for a table or a parser, wrong for text a reader will see.

Wrong - comparing names by lowering each byte:

```text
for (proven_size_t i = 0; i < a.size; i++)
    if (tolower(a.ptr[i]) != tolower(b.ptr[i])) return false;   /* wrong for every letter past ASCII */
```

Correct - `proven_u8str_view_eq_fold(a, b)`. Folding is for comparing and is not lower case: do not
show its result to anyone.

Nothing here normalizes. An accented letter written as one code point and as a letter with a
combining accent are different text, and so are composed and decomposed Hangul: text from a macOS
file name may be decomposed.

<!-- example: manual/examples/en/ex_03_unicode.c -->
```c
#include <string.h>

/*
 * Case beyond ASCII: text by the full mappings, one code point at a time, and an identifier.
 */

int main(void) {
    proven_allocator_t heap = proven_heap_allocator();
    proven_u8str_t s = { 0 };

    /* Text takes the full mappings: one code point may become up to three. */
    EXAMPLE_REQUIRE(proven_u8str_append_upper(heap, &s, PROVEN_LIT("stra\xc3\x9f" "e"), PROVEN_CASE_ROOT) == PROVEN_OK &&
                    proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("STRASSE")), "one letter became two");
    EXAMPLE_REQUIRE(proven_cp_to_upper(0xDF) == 0xDF, "the simple mapping leaves it alone");
    EXAMPLE_REQUIRE(proven_u8str_reset(&s) == PROVEN_OK, "empty again");

    /* Whose rules: a value in the call, never a locale. */
    EXAMPLE_REQUIRE(proven_u8str_append_lower(heap, &s, PROVEN_LIT("I"), PROVEN_CASE_TURKIC) == PROVEN_OK &&
                    proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("\xc4\xb1")), "a dotless i");
    EXAMPLE_REQUIRE(proven_u8str_reset(&s) == PROVEN_OK, "empty again");

    /* To compare, fold: no allocation, or a key to keep. Nothing is normalized. */
    EXAMPLE_REQUIRE(proven_u8str_view_eq_fold(PROVEN_LIT("STRASSE"), PROVEN_LIT("stra\xc3\x9f" "e")), "the same word");
    EXAMPLE_REQUIRE(proven_u8str_append_fold(heap, &s, PROVEN_LIT("\xce\xa3\xce\x91\xce\xa3")) == PROVEN_OK &&
                    proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("\xcf\x83\xce\xb1\xcf\x83")), "a key for a map");
    EXAMPLE_REQUIRE(!proven_u8str_view_eq_fold(PROVEN_LIT("\xea\xb0\x80"), PROVEN_LIT("\xe1\x84\x80\xe1\x85\xa1")), "composed and decomposed Hangul stay different");

    /* An identifier, as UAX #31 has it. */
    const proven_u8str_view_t text = PROVEN_LIT("\xeb\xb3\x80\xec\x88\x98" "1 = x");
    proven_size_t pos = 0;
    while (pos < text.size) {
        const proven_utf8_char_t c = proven_utf8_decode_next(text, pos);
        if (c.err != PROVEN_OK || !(pos == 0 ? proven_cp_is_id_start(c.cp) : proven_cp_is_id_continue(c.cp))) break;
        pos += c.len;
    }
    EXAMPLE_REQUIRE(pos == 7, "two letters and a digit");

    /* Classes of one code point. */
    EXAMPLE_REQUIRE(proven_cp_is_alphabetic(0xAC00) && !proven_cp_is_uppercase(0xAC00) && !proven_cp_is_lowercase(0xAC00), "a letter without case");
    EXAMPLE_REQUIRE(proven_cp_is_decimal(0x0967) && proven_cp_is_whitespace(0x3000), "a Devanagari digit, an ideographic space");
    EXAMPLE_REQUIRE(proven_cp_to_title(0x01C6) == 0x01C5 && proven_cp_to_lower(0x0394) == 0x03B4 && proven_cp_fold(0x03C2) == 0x03C3, "simple mappings");

    proven_u8str_destroy(heap, &s);
    return EXAMPLE_OK();
}
```

| Function | What it does | Returns, and errors |
|---|---|---|
| `proven_u8str_append_lower(alloc, &s, text, rules)`, `_upper` | Append `text` by the full mappings. All or nothing; `text` not from `s`. At most three times the length. | `INVALID_ENCODING`, `INVALID_ARG`, `NOMEM`, `OVERFLOW`, `OUT_OF_BOUNDS` (a borrowed `s`). |
| `proven_u8str_append_fold(alloc, &s, text)` | The same, folded: a key. | As above. |
| `proven_u8str_view_eq_fold(a, b)` | The same once folded. A malformed byte equals itself only. | bool. |
| `proven_cp_to_lower(cp)`, `_upper`, `_title`, `proven_cp_fold(cp)` | Simple mapping; `cp` itself where there is none. | `proven_u32`. |
| `proven_cp_is_alphabetic(cp)`, `_uppercase`, `_lowercase`, `_whitespace`, `_decimal`, `_id_start`, `_id_continue` | The property of the same name (Nd for decimal, XID for the last two). | bool. |

## 3. Formatting

### The problem: `printf` is told the types twice

`printf("%d", x)` states the type of `x` twice - once in the format string and once by passing
`x` - and nothing checks that the two agree. Varargs erases the type, so the function reads
whatever bytes the calling convention left, in whatever shape the format demanded:

```text
printf("%d\n", 3.0);      /* wrong: reads a double's bytes as an int */
printf("%s\n", 42);       /* wrong: dereferences 42 as a pointer */
printf("%d %d\n", 1);     /* wrong: reads an argument that was never passed */
```

All three compile. Modern compilers warn when the format is a literal, which helps until the
format is a variable - and then you have a function that will read arbitrary stack memory on
demand, which is a class of vulnerability with its own name.

The second problem is where the output goes. `sprintf` writes to a buffer whose size it does not
know. `snprintf` takes a size and then **truncates**, returning the length it *would* have
written - so the caller who forgets to compare gets a silently shortened path, command, or
identifier.

### What this library does instead

**The placeholder has no type in it.** `{}` says "a value goes here"; the type comes from the
argument, resolved at compile time:

```text
proven_println("{} scored {}", PROVEN_ARG(name), PROVEN_ARG(score));
```

`PROVEN_ARG` is a `_Generic` dispatch - the compiler picks the right constructor for the argument's
static type. A mismatch between the format and the argument is not possible, because the format
never states a type. What the spec after `:` controls is *presentation* - width, fill, alignment,
precision, base - never interpretation.

**The destination is a sized object**, and the fixed-capacity form refuses rather than truncates:
`proven_u8str_append_fmt` fails with `PROVEN_ERR_OUT_OF_BOUNDS` and writes nothing, while
`proven_u8str_append_fmt_grow` takes an allocator and grows. Which one you called is visible in the
call itself.

**Your own types can join in.** `PROVEN_ARG_OF(&obj, render_fn)` lets a type you defined print with
`{}` like everything else - the extension point is compile-time and typed, not a registry of
names. [Chapter 8 section 5.1](manual-08-fmt-scan.md) shows how.

The cost, stated plainly: `PROVEN_ARG` around each argument is more typing than `%d`, and the
format language is not the one in your fingers. What you buy is that the class of bug at the top of
this section cannot be written.

The formatter writes into `proven_u8str_t` or PAL-backed streams. It uses a small structural format language with `{}` placeholders, explicit indexes like `{1}`, escaped braces `{{` and `}}`, and width/alignment specs such as `{:0>5}`, `{:*^10}`, and `{:.<10}`.

Wrong - assuming the spec chooses the type:

```text
proven_println("{:d}", PROVEN_ARG(3.5));   /* wrong: the spec formats, it does not convert */
```

### Structures and enums

```text
typedef struct {
    proven_err_t err;
    proven_size_t written;
    proven_size_t required;
} proven_fmt_result_t;
```

Fields:

- `err`: result code.
- `written`: bytes actually written.
- `required`: bytes required for full output.

`proven_arg_type_t` variants:

- `PROVEN_ARG_NONE`
- `PROVEN_ARG_I32`
- `PROVEN_ARG_U32`
- `PROVEN_ARG_I64`
- `PROVEN_ARG_U64`
- `PROVEN_ARG_F64` unless `PROVEN_FMT_NO_FLOAT` is defined
- `PROVEN_ARG_CSTR`
- `PROVEN_ARG_STR_VIEW`
- `PROVEN_ARG_DATETIME`
- `PROVEN_ARG_PTR`
- `PROVEN_ARG_FN`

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

### Format argument constructors

| API | Intent |
|---|---|
| `proven_arg_none()` | Internal sentinel value. |
| `proven_arg_i32(v)`, `proven_arg_u32(v)` | Integer arguments. |
| `proven_arg_i64(v)`, `proven_arg_u64(v)` | Wide integer arguments. |
| `proven_arg_f64(v)` | Floating-point argument unless float formatting is disabled. |
| `proven_arg_cstr(v)` | Trusted live NUL-terminated C string. |
| `proven_arg_cstr_n(v, max_len)` | Bounded C-string argument; scans for NUL only up to `max_len`. |
| `proven_arg_str_view(v)` | Borrowed string view argument. |
| `proven_arg_u16(v)` | Borrowed UTF-16 view, rendered as UTF-8. Strict: an unpaired surrogate fails the format. Width counts UTF-8 bytes, as for a u8 view. `PROVEN_ARG` picks it for a `proven_u16str_view_t`. |
| `proven_arg_datetime(v)` | Datetime argument. |
| `proven_arg_ptr(v)` | Object pointer argument. |
| `proven_arg_fn(v)` | Function pointer argument. |
| `proven_arg_ucstr(v)` | Unsigned-char C string helper. |
| `proven_arg_identity(v)` | Pass-through for existing `proven_arg_t`. |

### Format macros

| Macro | Intent |
|---|---|
| `PROVEN_ARG(x)` | `_Generic` selector for supported argument types. |
| `PROVEN_ARG_FN(f)` | Function pointer formatting helper. |
| `PROVEN_ARG_CSTR_N(v, max_len)` | Bounded C-string helper. |
| `proven_u8str_append_fmt(str, fmt, ...)` | Atomic fixed-capacity formatting. |
| `proven_u8str_append_fmt_trunc(str, fmt, ...)` | Best-effort truncating formatting. |
| `proven_u8str_append_fmt_grow(alloc, str, fmt, ...)` | Atomic growable formatting. |
| `proven_u8str_append_fmt_with_scratch(alloc, str, fmt, scratch, ...)` | Growable formatting with scratch allocator for temporary patch allocations. |
| `PROVEN_FMT_IS_OK(res)` | Check `proven_fmt_result_t`. |

### Formatting engine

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

Normal user code should call the macros instead of this internal engine. The engine expects a leading `proven_arg_none()` sentinel at index 0.

Extra unused format arguments return `PROVEN_ERR_INVALID_ARG`.

Example:

```c
proven_result_u8str_t r = proven_u8str_create(alloc, 8);
if (!proven_is_ok(r.err)) {
    return;
}
proven_u8str_t s = r.value;

/* The target is only 8 bytes; the _grow form reallocates rather than truncate. */
proven_fmt_result_t fr = proven_u8str_append_fmt_grow(
    alloc,
    &s,
    "name={} score={:0>4}",
    PROVEN_ARG(PROVEN_LIT("ada")),
    PROVEN_ARG(42)
);
if (!PROVEN_FMT_IS_OK(fr)) {
    proven_u8str_destroy(alloc, &s);
    return;
}
/* s == "name=ada score=0042" */

proven_u8str_destroy(alloc, &s);
```

## 4. Scanning

### The problem: `scanf` will not tell you where it stopped

Parsing input is the mirror of formatting, and libc's answer is worse. `sscanf` returns *how many
fields it filled* and nothing else - not which one failed, not how far it got, not why:

```text
int n = sscanf(line, "%d %d %d", &a, &b, &c);
if (n != 3) { /* wrong: which field? at what offset? was it malformed or missing? */ }
```

If the third field is malformed, you know only that you got two. You cannot report the position to
the user, cannot skip the bad record and resume, and cannot tell "ran out of input" from "found
something that is not a number". And `%s` into a `char *` has the same unbounded-write problem as
`strcpy`, with the input now coming from outside your program.

Then there is `strtol`, whose contract requires you to clear `errno` first, check it after, and
compare `endptr` against the input to detect "no digits at all" - three separate things to get
right for one conversion.

### What this library does instead

**The cursor is yours.** A `proven_scan_t` holds the view being parsed and an offset into it. Each
scan reads from the cursor and moves it forward on success. Because the cursor is a field you can
read, you always know exactly where parsing stopped - which is the position you show the user.

**Each scan returns a result.** `proven_scan_i64` hands back `{err, val}`, so "not a number",
"out of range" and "end of input" are different errors rather than one missing field.

**Failure restores the cursor** for the primitive scanners: a failed `proven_scan_i64` leaves the
cursor where it was, so you can try something else at the same position. That is what makes
recovery possible instead of guesswork.

One thing to know before you rely on it: the *structural* scan (`proven_scan_fmt`, the `{}` form)
is **not** transactional across fields. If the third placeholder fails, the first two destinations
have already been written. [Chapter 8 section 11.1](manual-08-fmt-scan.md) covers the error codes and the
recovery patterns in full.

The scanner parses from a borrowed `proven_u8str_view_t`. A cursor tracks progress.

Wrong - treating a partial structural scan as if nothing happened:

```text
proven_err_t e = proven_scan_fmt(&sc, "{} {} {}", ...);
if (!proven_is_ok(e)) {
    /* wrong: destinations for the fields that DID parse have already been written */
}
```

### Result structs

```text
typedef struct { proven_err_t err; proven_i64 val; } proven_result_i64_t;
typedef struct { proven_err_t err; proven_u64 val; } proven_result_u64_t;
typedef struct { proven_err_t err; double val; } proven_result_f64_t;
typedef struct { proven_err_t err; proven_u8str_view_t val; } proven_result_u8str_view_t;
```

### `proven_scan_t`

```text
typedef struct {
    proven_u8str_view_t view;
    proven_size_t cursor;
} proven_scan_t;
```

Purpose: hold input and current parse position. `proven_scan_init()` normalizes invalid non-empty null views to empty views.

### Scanner functions

| API | Intent | Return |
|---|---|---|
| `proven_scan_init(view)` | Create scanner from view. | `proven_scan_t`. |
| `proven_scan_skip_whitespace(scan)` | Advance past whitespace. | void. |
| `proven_scan_i64(scan)` | Parse signed 64-bit integer. | `proven_result_i64_t`. |
| `proven_scan_u64(scan)` | Parse unsigned 64-bit integer. | `proven_result_u64_t`. |
| `proven_scan_f64(scan)` | Parse floating-point value. | `proven_result_f64_t`. |
| `proven_parse_double_ascii(view)` | Parse one locale-free ASCII float token without skipping whitespace. | `proven_parse_double_result_t`. |
| `proven_parse_f64_ascii(view)` | Compatibility alias for the same locale-free binary64 parser. | `proven_parse_f64_result_t`. |
| `proven_strtod(nptr, endptr)` | Parse one `strtod`-style token with whitespace skipping and `endptr` reporting. | `double`. |
| `proven_scan_str(scan)` | Parse a whitespace-delimited token as view into input. | `proven_result_u8str_view_t`. |
| `proven_scan_skip_until(scan, target)` | Move cursor to target if found. | `proven_err_t`. |
| `proven_scan_skip_until_number(scan)` | Move cursor to next number-looking position. | void. |

### Scan argument types

`proven_scan_arg_type_t` identifies the destination kind stored in a `proven_scan_arg_t`. `PROVEN_SCAN_ARG(&x)` supports pointers to:

- `short`, `unsigned short`
- `int`, `unsigned int`
- `long`, `unsigned long`
- `long long`, `unsigned long long`
- `double`
- `proven_u8str_view_t`

Native destination constructors:

- `proven_scan_arg_short`, `proven_scan_arg_ushort`
- `proven_scan_arg_int`, `proven_scan_arg_uint`
- `proven_scan_arg_long`, `proven_scan_arg_ulong`
- `proven_scan_arg_llong`, `proven_scan_arg_ullong`

Explicit fixed-width and utility helpers:

- `proven_scan_arg_i32`, `proven_scan_arg_u32`
- `proven_scan_arg_i64`, `proven_scan_arg_u64`
- `proven_scan_arg_f64`
- `proven_scan_arg_str_view`
- `proven_scan_arg_none`
- `proven_scan_arg_identity`

Long aliases:

```text
#define PROVEN_SCAN_ARG_LONG(ptr)  proven_scan_arg_long(ptr)
#define PROVEN_SCAN_ARG_ULONG(ptr) proven_scan_arg_ulong(ptr)
```

### Format scanning macros

| Macro | Intent |
|---|---|
| `PROVEN_SCAN_ARG(x)` | `_Generic` destination selector. |
| `proven_scan_fmt_cursor(scan_ptr, fmt, ...)` | Scan from an existing cursor. |
| `proven_scan_fmt(view, fmt, ...)` | Scan from a view with a temporary cursor. |

### Scan engine

```text
proven_err_t proven_scan_fmt_internal(
    proven_scan_t *scan,
    const char *fmt,
    const proven_scan_arg_t *args,
    proven_size_t args_count
);
```

| API | Intent | Return |
|---|---|---|
| `proven_scan_fmt_internal(scan, fmt, args, args_count)` | Structural scanner engine over an existing cursor. | `proven_err_t`. |
| `proven_scan_fmt_internal_view(view, fmt, args, count)` | Convenience wrapper that creates a temporary scanner over a view. | `proven_err_t`. |

Normal user code should call the macros. The engine expects a leading sentinel argument.

Important behavior: `proven_scan_fmt_internal()` may advance the cursor and write earlier destinations before returning an error if a later literal mismatch occurs. Save the cursor and destination values first if you need transaction-like parsing.

Example:

```c
proven_scan_t scan = proven_scan_init(PROVEN_LIT("ID: 402 SCORE: 99.5 ada"));
int id = 0;
double score = 0.0;
proven_u8str_view_t user = {0};

proven_err_t e = proven_scan_fmt_cursor(
    &scan,
    "ID: {} SCORE: {} {}",
    PROVEN_SCAN_ARG(&id),
    PROVEN_SCAN_ARG(&score),
    PROVEN_SCAN_ARG(&user)
);
if (!proven_is_ok(e)) {
    return;
}
/* id == 402, score == 99.5, user borrows "ada" out of the input - it is not a
 * copy, so it is only valid while the scanned bytes are. */
```

### Float parsing notes

- `proven_scan_f64()` and `proven_parse_double_ascii()` route through the shared
  decimal-to-binary64 backend.
- Finite decimal inputs are rounded to IEEE-754 binary64 with
  round-to-nearest, ties-to-even behavior.
- The current conversion stack is `Clinger fast path -> direct Eisel-Lemire ->
  staged Eisel-Lemire layer -> exact bigint fallback`, with internal counters used by
  tests to confirm which path took a representative input.
- The direct Eisel-Lemire layer multiplies the significand by a truncated 128-bit
  power of five and proves the rounding from the product's low bits; it declines
  anything it cannot prove (a possible tie, a subnormal or overflowing result). A
  significand longer than 19 digits is bounded by its first 19 digits and the same
  plus one, and taken when both bounds round alike.
- The staged Eisel-Lemire layer currently accepts generated-`5^q` positive
  exponent cases and exact negative-exponent cases where the decimal
  significand cleanly cancels the required `5^q`.
- On every target (it needs no 128-bit integer type), the same layer also accepts a conservative
  rounded negative-exponent ratio subset in normal-range cases, including
  wider left-shift normalization than the original narrow prototype allowed.
- The widened cached-power product path now also stages some subnormal cases,
  including `5e-324`, while values below the half-threshold to true-min still
  defer to the exact bigint fallback.
- The checked-in cached `5^q` constants are generated locally by
  `scripts/generate_float_decimal_tables.py`.
- `proven_parse_double_ascii()` does not skip leading whitespace. It and
  `proven_strtod()` also read hexadecimal floats (`0x1.8p3`), and it reports a
  number too large for binary64 as `PROVEN_ERR_OVERFLOW` with its length (chapter 8).
- `proven_strtod()` skips leading ASCII whitespace, updates `endptr`, returns
  signed infinity on overflow, and preserves signed zero on underflow.

## 5. Examples and misuse cases

### Views are not C strings

Wrong:

```text
proven_u8str_view_t view = get_view();
printf("%s\n", (const char *)view.ptr); /* wrong: view may not be NUL-terminated */
```

Correct:

```c
proven_u8str_view_t view = proven_u8str_view_slice(PROVEN_LIT("/etc/hosts"), 5, 5);

/* A view is a pointer and a length into somebody else's bytes. To hand it to a
 * C API that wants a NUL, allocate a real C string from it. */
proven_result_cstr_t c = proven_u8str_view_to_cstr(view, alloc);
if (!proven_is_ok(c.err)) {
    return;
}
/* c.value is "hosts", NUL-terminated. It is yours, so free it. */
alloc.free_fn(alloc.ctx, (void *)c.value);
```

### `PROVEN_LIT` is for literals

Correct:

```c
proven_u8str_view_t a = PROVEN_LIT("abc");
(void)a;
```

Wrong:

```text
const char *runtime = getenv("NAME");
proven_u8str_view_t a = PROVEN_LIT(runtime); /* wrong: macro requires literal syntax */
```

Use:

```c
const char *runtime = "NAME=value";   /* any trusted NUL-terminated string */
proven_u8str_view_t a = proven_u8str_view_from_cstr(runtime);
(void)a;
```

### Distinguish not found from replaced

`proven_u8str_replace_first()` returns `PROVEN_OK` when the target is not found. Search first if that matters.

```c
proven_result_u8str_t r = proven_u8str_create_from_view(alloc, PROVEN_LIT("the old way"));
if (!proven_is_ok(r.err)) {
    return;
}
proven_u8str_t s = r.value;

proven_size_t at = proven_u8str_view_find(proven_u8str_as_view(&s), 0, PROVEN_LIT("old"));
if (at != PROVEN_INDEX_NOT_FOUND) {
    (void)proven_u8str_replace_first(&s, 0, PROVEN_LIT("old"), PROVEN_LIT("new"));
}

proven_u8str_destroy(alloc, &s);
```

### Bounded format input

Wrong:

```text
char *untrusted = get_untrusted_pointer();
proven_println("{}", PROVEN_ARG(untrusted));
/* wrong: C-string formatting scans until NUL */
```

Correct:

```c
char untrusted[16] = { 'n', 'o', ' ', 'n', 'u', 'l', ' ', 'h', 'e', 'r', 'e', '!', '!', '!', '!', '!' };
proven_size_t max_len = sizeof untrusted;

/* The bounded form stops looking for a NUL after max_len bytes. */
proven_println("{}", PROVEN_ARG_CSTR_N(untrusted, max_len));
```

### Borrowed fixed-capacity strings

Use `proven_u8str_borrow` to format into a stack or static buffer without any
allocation - useful in allocator-free code and on hot paths. Use the
fixed-capacity operations (and `proven_u8str_append_fmt`), reuse with
`proven_u8str_reset`, and do not call growing operations or `proven_u8str_destroy`
on it (the caller owns the memory).

```c
int cur = 3;
int total = 10;

proven_byte_t line[64];
proven_u8str_t s = proven_u8str_borrow(line, sizeof line);   /* cap includes NUL */

proven_fmt_result_t fr = proven_u8str_append_fmt(&s, "L{}/{}", PROVEN_ARG(cur), PROVEN_ARG(total));
if (PROVEN_FMT_IS_OK(fr)) {
    proven_println("{}", PROVEN_ARG(proven_u8str_as_view(&s)));
}

(void)proven_u8str_reset(&s);   /* reuse next frame, no allocation */
```

Misuse: a growing call that would exceed the borrowed capacity returns
`PROVEN_ERR_OUT_OF_BOUNDS` rather than reallocating caller memory.

```c
proven_byte_t small[4];
proven_u8str_t t = proven_u8str_borrow(small, sizeof small);
proven_err_t e = proven_u8str_append_grow(alloc, &t, PROVEN_LIT("toolong"));
(void)e;   /* e == PROVEN_ERR_OUT_OF_BOUNDS; small[] is untouched */
```

### Self-referential formatting

Wrong:

```text
const char *inside = proven_u8str_as_cstr(&s);
proven_u8str_append_fmt_grow(alloc, &s, "{}", PROVEN_ARG(inside));
/* wrong: self-aliasing C-string arguments are rejected */
```

Correct:

```c
proven_result_u8str_t r = proven_u8str_create_from_view(alloc, PROVEN_LIT("ab"));
if (!proven_is_ok(r.err)) {
    return;
}
proven_u8str_t s = r.value;

/* A view carries a length, so the formatter knows exactly which bytes to snapshot. */
proven_u8str_view_t before = proven_u8str_as_view(&s);
proven_fmt_result_t fr = proven_u8str_append_fmt_grow(alloc, &s, "{}", PROVEN_ARG(before));
(void)fr;   /* s == "abab" */

proven_u8str_destroy(alloc, &s);
```

### Transactional scanning

Wrong assumption:

```text
proven_err_t e = proven_scan_fmt_cursor(&scan, "{} suffix", PROVEN_SCAN_ARG(&x));
/* if suffix mismatches, x and scan.cursor may already have changed */
```

Correct pattern:

```c
proven_scan_t scan = proven_scan_init(PROVEN_LIT("42 prefix"));
int x = -1;

proven_size_t old_cursor = scan.cursor;
int old_x = x;

proven_err_t e = proven_scan_fmt_cursor(&scan, "{} suffix", PROVEN_SCAN_ARG(&x));
if (!proven_is_ok(e)) {
    /* The literal "suffix" did not match, but 42 was already written into x and
     * the cursor already moved. Put both back yourself. */
    scan.cursor = old_cursor;
    x = old_x;
}
```

### Worked example: owned strings and borrowed strings

Compiled and run by the test suite. The distinction that matters: an owned string may reallocate and must be destroyed; a borrowed one wraps caller memory, never reallocates, and refuses to grow past the buffer you gave it rather than quietly moving it.

<!-- example: manual/examples/en/ex_03_u8str.c -->
```c
/*
 * There are two string handles here and the difference is ownership, not size:
 *
 *   proven_u8str_t      - a byte string you can edit. It either owns an
 *                         allocation (create) or borrows one of yours (borrow).
 *   proven_u8str_view_t - a pointer and a length into somebody else's bytes.
 *                         It owns nothing, it is not NUL-terminated, and it is
 *                         only valid while those bytes are.
 *
 * A view is what you pass to a function that reads. A u8str is what you keep.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* --- an OWNED string: the allocator's memory, yours to destroy ---------- */
    /* The capacity argument is content bytes; the NUL is extra, so as_cstr is
     * always O(1) and always safe. */
    proven_result_u8str_t r = proven_u8str_create(alloc, 16);
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "creating a 16-byte string must succeed");
    if (!proven_is_ok(r.err)) {
        return 1;
    }
    proven_u8str_t path = r.value;

    /* append is fixed-capacity: it fits or it fails, and on failure it has not
     * touched the string. It never reallocates, so it needs no allocator. */
    proven_err_t err = proven_u8str_append(&path, PROVEN_LIT("/etc/hosts"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "10 bytes fit in a 16-byte string");

    /* append_grow is the growable twin: give it the allocator the string was
     * created with and it reallocates when needed. Still failure-atomic - if the
     * allocation fails, the string is exactly as it was. */
    err = proven_u8str_append_grow(alloc, &path, PROVEN_LIT(".backup.original"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "append_grow must reallocate rather than fail");

    /* Edits in the middle. insert shifts the tail right; remove shifts it left. */
    err = proven_u8str_insert_grow(alloc, &path, 0, PROVEN_LIT("/srv"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "inserting a prefix must succeed");

    err = proven_u8str_remove(&path, proven_u8str_as_view(&path).size - 9, 9);  /* drop ".original" */
    EXAMPLE_REQUIRE(proven_is_ok(err), "removing the trailing suffix must succeed");

    /* replace_first returns PROVEN_OK when the target is absent - "nothing to do"
     * is not an error. Search first when the difference matters to you. */
    err = proven_u8str_replace_first(&path, 0, PROVEN_LIT("hosts"), PROVEN_LIT("fstab"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "replacing an existing substring must succeed");

    /* --- reading it: borrow a view, do not copy ----------------------------- */
    /* as_view is free. The view is only good until the next edit: any growing
     * call may reallocate and leave the view (and any cstr) dangling. */
    proven_u8str_view_t v = proven_u8str_as_view(&path);

    EXAMPLE_REQUIRE(proven_u8str_view_eq(v, PROVEN_LIT("/srv/etc/fstab.backup")),
                    "the edits above should have produced /srv/etc/fstab.backup");
    EXAMPLE_REQUIRE(proven_u8str_view_starts_with(v, PROVEN_LIT("/srv")),
                    "the inserted prefix is at the front");

    proven_size_t dot = proven_u8str_view_find(v, 0, PROVEN_LIT(".backup"));
    EXAMPLE_REQUIRE(dot != PROVEN_INDEX_NOT_FOUND, "the suffix must be found");

    /* A slice is a view into the SAME bytes - no allocation, no copy. */
    proven_u8str_view_t stem = proven_u8str_view_slice(v, 0, dot);
    EXAMPLE_REQUIRE(proven_u8str_view_eq(stem, PROVEN_LIT("/srv/etc/fstab")),
                    "slicing at the suffix leaves the stem");

    /* as_cstr is the escape hatch to C APIs, and it is only valid because the
     * owned string keeps a NUL past its length. Do NOT do this with a view:
     * `stem.ptr` is not NUL-terminated - it just points into `path`. */
    printf("owned:  %s\n", proven_u8str_as_cstr(&path));

    /* --- a BORROWED string: your memory, no allocation at all --------------- */
    /* Same type, same operations - but the bytes are this stack buffer. `cap`
     * includes the NUL, so this holds 31 content bytes. */
    proven_byte_t line[32];
    proven_u8str_t status = proven_u8str_borrow(line, sizeof line);

    err = proven_u8str_append(&status, PROVEN_LIT("mounted "));
    EXAMPLE_REQUIRE(proven_is_ok(err), "appending into a borrowed buffer needs no allocator");
    err = proven_u8str_append(&status, stem);
    EXAMPLE_REQUIRE(proven_is_ok(err), "a view can be appended just like a literal");

    /* The growing calls exist for a borrowed string, but they refuse to
     * reallocate memory they do not own: too much data is OUT_OF_BOUNDS, and
     * `line` is left untouched. A borrowed string cannot silently escape to the
     * heap behind your back. */
    err = proven_u8str_append_grow(alloc, &status,
                                   PROVEN_LIT(" ...and a great deal more text than fits"));
    EXAMPLE_REQUIRE(err == PROVEN_ERR_OUT_OF_BOUNDS,
                    "a borrowed string reports overflow instead of reallocating caller memory");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&status), PROVEN_LIT("mounted /srv/etc/fstab")),
                    "the failed append must have left the string unchanged");

    printf("borrowed: %s\n", proven_u8str_as_cstr(&status));

    /* reset truncates to empty and keeps the buffer, so the next frame reuses
     * the same 32 bytes with no allocation. */
    err = proven_u8str_reset(&status);
    EXAMPLE_REQUIRE(proven_is_ok(err), "reset must succeed on a borrowed string");
    EXAMPLE_REQUIRE(proven_u8str_as_view(&status).size == 0, "reset empties the string");

    /* --- destroy: the ownership rule, spelled out --------------------------- */
    /* destroy on the borrowed string is a no-op - `line` is not the library's to
     * free. Calling it anyway is correct and costs nothing, and it means the
     * teardown code does not have to know which kind of string it holds. */
    proven_u8str_destroy(alloc, &status);

    /* destroy on the owned string frees the allocation, and it must be given the
     * allocator the string was created with. */
    proven_u8str_destroy(alloc, &path);
    return EXAMPLE_OK();
}
```

### Worked example: when the buffer is fixed and the data is not

The example above grows the string whenever it runs out of room. A great deal of
real code cannot do that: a record has a fixed field width, a log line has a hard
limit, a string lives in an arena where every reallocation leaves the old copy
behind until the next reset. Those callers need to know which of three answers a
call gives when the data does not fit.

| Kind of call | What it does when the data does not fit | Calls |
|---|---|---|
| **Atomic, fixed capacity** | Refuses with `PROVEN_ERR_OUT_OF_BOUNDS` and changes nothing. | `proven_u8str_append`, `proven_u8str_insert`, `proven_u8str_replace_at` |
| **Best-effort (truncating)** | Writes what fits, returns `PROVEN_ERR_OUT_OF_BOUNDS` **and** the byte count it wrote. | `proven_u8str_append_partial` |
| **Atomic, growable** | Reallocates through the allocator; on allocation failure changes nothing. | `proven_u8str_append_grow`, `proven_u8str_replace_at_grow`, `proven_u8str_append_byte` |

Two supporting calls appear here as well. `proven_u8str_reserve()` raises the
capacity once, up front, so later growth does not reallocate - on the heap that
saves copying, and in an arena it saves the dead storage every reallocation
leaves behind. `proven_u8str_is_valid()` checks that a string handle's own
fields are consistent; it is worth asserting where a string arrives from other
code, not after every edit.

The program below writes a bounded log line, refuses an oversized append,
truncates deliberately with the best-effort call, and edits a path in the middle
with `proven_u8str_replace_at()` - first shrinking (which always fits), then
growing (which does not, and is refused), then the same edit again through
`proven_u8str_replace_at_grow()`. It ends by checking the file extension with
`proven_u8str_view_ends_with()`.

<!-- example: manual/examples/en/ex_03_fixed_edits.c -->
```c
/*
 * The previous example grew a string whenever it ran out of room. This one is
 * about the case where growing is not allowed - a fixed-size record, a log line
 * with a hard length limit, a buffer in an arena that must not be reallocated -
 * and about the two honest answers a call can give when the data does not fit:
 *
 *   "no, and I changed nothing"      - the atomic calls: append, insert,
 *                                      replace_at. They check the capacity
 *                                      first, so a refusal leaves the string
 *                                      exactly as it was.
 *   "some of it, and here is how much" - the best-effort call:
 *                                      append_partial. It fills what it can and
 *                                      tells you the byte count it wrote.
 *
 * Both are useful; picking the wrong one silently truncates a record or
 * silently drops one. The `_grow` variants are the third answer - "yes, I found
 * more room" - and appear at the end for contrast.
 */

#define FIELD_CAP 32u

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    proven_result_u8str_t r = proven_u8str_create(alloc, FIELD_CAP);
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "creating the field buffer must succeed");
    if (!proven_is_ok(r.err)) {
        return 1;
    }
    proven_u8str_t field = r.value;

    /* is_valid checks the handle's own structure - a pointer with a capacity and
     * a length that do not contradict each other. Worth asserting once at the
     * boundary of your code when a string arrives from somewhere else; it is not
     * a check you need after every edit, because every edit maintains it. */
    EXAMPLE_REQUIRE(proven_u8str_is_valid(&field), "a freshly created string must be structurally valid");

    /* --- reserving room up front ------------------------------------------ */

    /* reserve raises the capacity now, so later growth does not reallocate. On
     * the heap that saves copies; in an arena it saves something worse, because
     * every reallocation there leaks the old block until the next reset. Ask for
     * what you expect to need, once. */
    proven_err_t err = proven_u8str_reserve(alloc, &field, 64);
    EXAMPLE_REQUIRE(proven_is_ok(err), "reserving 64 bytes must succeed");
    EXAMPLE_REQUIRE(field.internal.cap >= 64, "the capacity must actually be at least what was asked for");

    /* --- the atomic calls: fit, or change nothing -------------------------- */

    err = proven_u8str_append(&field, PROVEN_LIT("2026-01-01 level=info "));
    EXAMPLE_REQUIRE(proven_is_ok(err), "the prefix fits in the reserved capacity");

    /* append_byte adds one byte, which is what separators, terminators and
     * escape characters are. It takes the allocator because it is a growing
     * call - one byte is exactly the case where a capacity check would fail on
     * a boundary you did not think about. */
    err = proven_u8str_append_byte(alloc, &field, (proven_u8)'[');
    EXAMPLE_REQUIRE(proven_is_ok(err), "appending a single separator byte must succeed");

    err = proven_u8str_append(&field, PROVEN_LIT("disk full"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "the message fits");

    err = proven_u8str_append_byte(alloc, &field, (proven_u8)']');
    EXAMPLE_REQUIRE(proven_is_ok(err), "closing the bracket must succeed");

    /* Now ask for more than the capacity can hold. The atomic append refuses and
     * - this is the property worth relying on - the string still holds exactly
     * what it held before the call. */
    proven_size_t before = proven_u8str_as_view(&field).size;
    err = proven_u8str_append(&field, PROVEN_LIT(" and a very long trailing explanation that certainly does not fit"));
    EXAMPLE_REQUIRE(err == PROVEN_ERR_OUT_OF_BOUNDS, "an oversized atomic append must be refused");
    EXAMPLE_REQUIRE(proven_u8str_as_view(&field).size == before, "and must leave the string untouched");

    /* --- the best-effort call: as much as fits, and the count -------------- */

    /* A fixed-width column in a report is the case for this one: write what
     * fits, and know how much was written so the caller can mark the value as
     * truncated instead of pretending it is complete. */
    proven_result_size_t part = proven_u8str_append_partial(&field, PROVEN_LIT(" ...more text than there is room for"));
    EXAMPLE_REQUIRE(part.err == PROVEN_ERR_OUT_OF_BOUNDS, "a partial append that truncates still reports the truncation");
    EXAMPLE_REQUIRE(part.value > 0, "but it wrote what it could");
    EXAMPLE_REQUIRE(proven_u8str_as_view(&field).size == before + part.value,
                    "and the string grew by exactly the number of bytes it reports");
    printf("partial append wrote %zu byte(s) before the buffer was full\n", (size_t)part.value);

    /* --- editing in the middle without growing ----------------------------- */

    proven_result_u8str_t r2 = proven_u8str_create(alloc, FIELD_CAP);
    EXAMPLE_REQUIRE(proven_is_ok(r2.err), "creating the second buffer must succeed");
    proven_u8str_t path = r2.value;
    err = proven_u8str_append(&path, PROVEN_LIT("var/log/service.log"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "the path fits");

    /* insert shifts the tail right. Fixed-capacity: it fits or it refuses. */
    err = proven_u8str_insert(&path, 0, PROVEN_LIT("/"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "inserting a leading slash must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&path), PROVEN_LIT("/var/log/service.log")),
                    "the insert lands at index 0");

    /* replace_at replaces old_len bytes at an index with data of any length, as
     * long as the result still fits. Replacing "service" (7) with "daemon" (6)
     * shrinks the string, so this cannot fail on capacity. */
    proven_size_t at = proven_u8str_view_find(proven_u8str_as_view(&path), 0, PROVEN_LIT("service"));
    EXAMPLE_REQUIRE(at != PROVEN_SIZE_MAX, "the substring must be found before it can be replaced");
    err = proven_u8str_replace_at(&path, at, 7, PROVEN_LIT("daemon"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "a shortening replacement must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&path), PROVEN_LIT("/var/log/daemon.log")),
                    "and produce the expected path");

    /* The same edit the other way round overflows a 32-byte buffer, and the
     * fixed-capacity call refuses it rather than truncating a path - which is
     * the failure that silently writes to the wrong file. */
    before = proven_u8str_as_view(&path).size;
    err = proven_u8str_replace_at(&path, at, 6, PROVEN_LIT("a-replacement-name-far-too-long-for-this-buffer"));
    EXAMPLE_REQUIRE(err == PROVEN_ERR_OUT_OF_BOUNDS, "a replacement that does not fit must be refused");
    EXAMPLE_REQUIRE(proven_u8str_as_view(&path).size == before, "and must leave the path unchanged");

    /* replace_at_grow is the same edit with permission to reallocate. Use it
     * when the buffer is heap-backed and the length is genuinely unbounded;
     * prefer the fixed-capacity call when the limit is part of the format. */
    err = proven_u8str_replace_at_grow(alloc, &path, at, 6, PROVEN_LIT("a-replacement-name-far-too-long-for-this-buffer"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "the growing variant makes room instead of refusing");
    EXAMPLE_REQUIRE(proven_u8str_view_ends_with(proven_u8str_as_view(&path), PROVEN_LIT(".log")),
                    "the extension is still at the end after the edit");

    /* ends_with answers the question an extension check actually asks. Doing it
     * with an index computed by hand is where the off-by-one lives; doing it
     * with strcmp on a pointer requires a NUL that a view does not have. */
    EXAMPLE_REQUIRE(!proven_u8str_view_ends_with(proven_u8str_as_view(&path), PROVEN_LIT(".txt")),
                    "and it is not a .txt file");

    /* An empty suffix is a suffix of everything, which is the answer that keeps
     * loops over a list of suffixes from needing a special case. */
    EXAMPLE_REQUIRE(proven_u8str_view_ends_with(proven_u8str_as_view(&path), PROVEN_LIT("")),
                    "every string ends with the empty suffix");

    printf("log line: %s\n", proven_u8str_as_cstr(&field));
    printf("path:     %s\n", proven_u8str_as_cstr(&path));

    proven_u8str_destroy(alloc, &path);
    proven_u8str_destroy(alloc, &field);
    return EXAMPLE_OK();
}
```

Wrong - treating the best-effort call as if it were atomic:

```text
(void)proven_u8str_append_partial(&line, field);   /* wrong: ignores the count */
```

The return value is the only place the truncation is reported. Discarding it
turns "the record was cut short" into "the record looked fine".

Wrong - reading the byte count as a character count:

```text
if (part.value == field.size) { /* all of it was written */ }
```

That comparison is correct, and it is correct in **bytes**. A UTF-8 character can
be up to four of them, so a partial append can stop in the middle of one. When
the tail must stay valid UTF-8, decide the cut point yourself rather than letting
the capacity decide it.

### Worked example: assembling a UTF-16 string for a system call

`proven_u16str_t` earns its place only at the boundary where an operating system
call demands UTF-16 - the Windows wide API being the usual reason. The pattern is
always the same: assemble the code units, then hand
`proven_u16str_as_ptr()` to the call.

Three points decide whether this code is right:

- **The unit is a code unit, not a byte and not a character.** A capacity of 32
  is 32 code units, which is 64 bytes; a character outside the Basic Multilingual
  Plane (BMP) - an emoji, many rarer CJK characters - occupies two of them.
- **`proven_u16str_as_ptr()` does not copy**, and the pointer it returns is good
  only until the next append that grows the string.
- **The result is NUL-terminated**, including after a deliberate truncation, so
  it is safe to pass to a system call that expects a terminator.

<!-- example: manual/examples/en/ex_03_u16str.c -->
```c
/*
 * UTF-16 exists in this library for one reason: some operating system calls
 * take it and nothing else. The Windows "wide" API is the usual case - the file
 * name you hand to CreateFileW is a NUL-terminated run of 16-bit code units,
 * not bytes.
 *
 * So the job this type does is narrow: assemble the code units, keep the count
 * right, and produce the pointer the system call wants. Everything else in your
 * program should stay UTF-8.
 *
 * The one thing to keep straight is the unit. A capacity of 32 here means 32
 * CODE UNITS, which is 64 bytes, and a character outside the Basic Multilingual
 * Plane - an emoji, most of the rarer CJK characters - costs two of them. A
 * count of code units is not a count of characters and never has been.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* The argument is a code-unit limit, not a byte limit. */
    proven_result_u16str_t r = proven_u16str_create(alloc, 32);
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "creating a 32-code-unit string must succeed");
    if (!proven_is_ok(r.err)) {
        return 1;
    }
    proven_u16str_t name = r.value;
    EXAMPLE_REQUIRE(proven_u16str_len(&name) == 0, "a new string is empty");

    /* PROVEN_U16_LIT builds a view from a u"..." literal and computes the unit
     * count from the literal itself, so the count cannot disagree with the text. */
    proven_err_t err = proven_u16str_append(&name, PROVEN_U16_LIT("C:\\logs\\"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "the directory prefix fits in 32 code units");

    err = proven_u16str_append(&name, PROVEN_U16_LIT("service.log"));
    EXAMPLE_REQUIRE(proven_is_ok(err), "the file name fits too");
    EXAMPLE_REQUIRE(proven_u16str_len(&name) == 8 + 11, "the length is a count of code units");

    /* Atomic, like its byte-string twin: too much data is refused and the string
     * is left exactly as it was, so a path is never half-written. */
    proven_size_t before = proven_u16str_len(&name);
    err = proven_u16str_append(&name, PROVEN_U16_LIT(".a-suffix-long-enough-to-overflow-the-capacity"));
    EXAMPLE_REQUIRE(err == PROVEN_ERR_OUT_OF_BOUNDS, "an oversized append must be refused");
    EXAMPLE_REQUIRE(proven_u16str_len(&name) == before, "and must not truncate the path");

    /* --- the pointer the system call wants -------------------------------- */

    /* as_ptr hands back the internal code units, NUL-terminated, without
     * copying. It is the last step before the call, and the pointer is only
     * valid until the next append: a growing append may move the storage. */
    const proven_u16 *wide = proven_u16str_as_ptr(&name);
    EXAMPLE_REQUIRE(wide != NULL, "an assembled string must yield a pointer");
    EXAMPLE_REQUIRE(wide[0] == (proven_u16)'C', "the first code unit is the drive letter");
    EXAMPLE_REQUIRE(wide[proven_u16str_len(&name)] == 0, "the sequence is NUL-terminated for the system call");
    /* On Windows this is the whole point of the type:
     *     HANDLE h = CreateFileW((LPCWSTR)wide, ...);
     * Nothing here calls it, because this example must also run everywhere else. */

    /* --- when truncation is the correct answer ---------------------------- */

    /* Some system structures have a fixed-width field - a 16-unit label, say -
     * where a name that does not fit is meant to be cut, not rejected. That is
     * what the partial append is for: it fills what it can and reports the unit
     * count it wrote, so the caller can mark the value as truncated. */
    proven_result_u16str_t r2 = proven_u16str_create(alloc, 16);
    EXAMPLE_REQUIRE(proven_is_ok(r2.err), "creating the fixed-width label must succeed");
    proven_u16str_t label = r2.value;

    proven_result_size_t wrote = proven_u16str_append_partial(&label, PROVEN_U16_LIT("a-label-that-is-longer-than-the-field"));
    EXAMPLE_REQUIRE(wrote.err == PROVEN_ERR_OUT_OF_BOUNDS, "the truncation is reported, not hidden");
    EXAMPLE_REQUIRE(wrote.value == 16, "it filled the field exactly");
    EXAMPLE_REQUIRE(proven_u16str_len(&label) == wrote.value, "and the length matches what it says it wrote");
    EXAMPLE_REQUIRE(proven_u16str_as_ptr(&label)[wrote.value] == 0,
                    "a truncated string is still NUL-terminated, so it is still safe to pass on");

    printf("assembled %zu code unit(s); label truncated to %zu\n",
           (size_t)proven_u16str_len(&name), (size_t)wrote.value);

    proven_u16str_destroy(alloc, &label);
    proven_u16str_destroy(alloc, &name);
    return EXAMPLE_OK();
}
```

Wrong - sizing a UTF-16 buffer in bytes:

```text
proven_result_u16str_t r = proven_u16str_create(alloc, sizeof(buf));   /* wrong */
```

The argument is a count of code units. Passing a byte count asks for twice the
storage you meant, or - when the byte count came from a UTF-8 string - for a
buffer that cannot hold the conversion at all.

Wrong - keeping the pointer across an append:

```text
const proven_u16 *w = proven_u16str_as_ptr(&name);
proven_err_t e = proven_u16str_append_grow(alloc, &name, more);   /* may reallocate */
use_wide(w);   /* wrong: w may dangle */
```

Take the pointer immediately before the call that consumes it.
