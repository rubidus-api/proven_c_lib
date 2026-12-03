# Chapter 8: Formatting and Scanning (v0.129.0)

**Part IV - Text in and out. Prerequisite: [Chapter 3](manual-03-strings-text.md) section 3-section 4.**
**After this chapter** you can format any value, teach the formatter a type of your own, parse
input with the cursor under your control, and recover from a partial parse.

This chapter is the **reference half** of the text material; [Chapter 3](manual-03-strings-text.md)
is the tutorial half. Chapter 3 introduces the formatter and the scanner beside the string types
and gives you enough to be productive. This chapter gives the exact syntax, every parameter shape,
every return value, and the places where callers usually go wrong. If you are meeting `{}` for the
first time, read Chapter 3 first - this one assumes you have.

## Table of contents

1. [Design model](#1-design-model)
2. [Formatter data model](#2-formatter-data-model)
3. [Formatter constructors and selectors](#3-formatter-constructors-and-selectors)
4. [Format string grammar](#4-format-string-grammar)
5. [Formatting APIs](#5-formatting-apis)
5.1. [Formatting a type of your own](#51-formatting-a-type-of-your-own)
6. [Console print helpers](#6-console-print-helpers)
7. [Scanner data model](#7-scanner-data-model)
8. [Scanner primitive APIs](#8-scanner-primitive-apis)
9. [Scan argument model](#9-scan-argument-model)
10. [Structural scan grammar](#10-structural-scan-grammar)
11. [Scan formatting APIs](#11-scan-formatting-apis)
11.1. [Scan error code guide and recovery](#111-scan-error-code-guide-and-recovery)
12. [Examples and misuse cases](#12-examples-and-misuse-cases)
13. [Freestanding and build-mode notes](#13-freestanding-and-build-mode-notes)

## 1. Design model

### Why the type is never written twice

Both halves of this chapter exist to eliminate one thing: a place where the programmer states a
type that the compiler cannot check against the value.

`printf("%d", x)` states it twice - once as `%d`, once by passing `x` - and varargs erases the
second, so nothing can compare them. `scanf("%d", &x)` is worse: the format decides both how to
parse *and* what to write through the pointer, so a mismatch corrupts memory rather than printing
nonsense. Both are the same defect from opposite directions, and both compile silently.

Here the placeholder carries **no type at all**. `{}` marks a position; the type comes from
`PROVEN_ARG(x)` on the formatting side and `PROVEN_SCAN_ARG(&x)` on the scanning side, both
resolved by `_Generic` at compile time against the argument's static type. The spec after `:`
controls presentation only - width, fill, alignment, precision, base - never interpretation. There
is no `%d`-versus-`double` to get wrong because you never wrote a type in the string.

The second design decision is that **neither side owns a buffer**. Formatting appends into a
destination you supply and refuses when it does not fit; scanning reads from a view you supply and
moves a cursor you can read. Nothing here allocates unless you hand it an allocator, which is what
lets the whole chapter work in a freestanding build (section 13).

The formatting side and the scanning side solve opposite problems.

- Formatting takes typed values and renders text.
- Scanning takes text and writes typed values.

The project keeps both sides intentionally small:

- formatting supports a compact placeholder language, positional reuse, simple alignment, width, and hex rendering for numeric values;
- scanning supports typed destination pointers, strict placeholder counting, `{:x}` for hexadecimal integers, scanf's float letters (`{:f}`, `{:e}`, `{:g}`), and literal matching with whitespace collapsing;
- neither side tries to become a full `printf` or `scanf` clone.

The practical result is that the APIs are easier to reason about than large general-purpose format engines, but the syntax is still expressive enough for common systems-code tasks.

## 2. Formatter data model

### `proven_fmt_result_t`

```text
typedef struct {
proven_err_t  err;
proven_size_t written;
proven_size_t required;
} proven_fmt_result_t;
```

Meaning:

- `err`: the status code for the operation.
- `written`: bytes actually written into the destination.
- `required`: total bytes needed for the full formatted output.

Use `err` first. The other fields are most useful for truncating or partially successful operations.

A successful result looks like this:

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

A truncating result can still tell you how much more space you would have needed.
Here the destination is deliberately too small, so `written` stops short of
`required` - and the string is still valid:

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

The formatter currently recognizes these value classes:

- signed 32-bit integers
- unsigned 32-bit integers
- signed 64-bit integers
- unsigned 64-bit integers
- floating-point values, unless `PROVEN_FMT_NO_FLOAT` is defined
- trusted C strings
- borrowed U8 string views
- datetimes
- object pointers
- function pointers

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

The union field must match the selected `type`.
Do not manufacture a `proven_arg_t` by writing a mismatched union field and hoping the formatter will guess.

Wrong:

```text
proven_arg_t arg = {0};
arg.type = PROVEN_ARG_I64;
arg.value.u64 = 123; /* wrong: type and union field do not match */
```

Correct:

```c
proven_arg_t arg = proven_arg_i64(123);
(void)arg;   /* pass it to a formatting macro; PROVEN_ARG(arg) accepts it as-is */
```

## 3. Formatter constructors and selectors

### Constructor summary

| API | Parameters | Returns | Intent |
|---|---|---|---|
| `proven_arg_none(void)` | none | `proven_arg_t` | Internal sentinel value. |
| `proven_arg_i32(int v)` | signed integer | `proven_arg_t` | Render as 32-bit signed integer. |
| `proven_arg_u32(unsigned int v)` | unsigned integer | `proven_arg_t` | Render as 32-bit unsigned integer. |
| `proven_arg_i64(long long v)` | wide signed integer | `proven_arg_t` | Render as 64-bit signed integer. |
| `proven_arg_u64(unsigned long long v)` | wide unsigned integer | `proven_arg_t` | Render as 64-bit unsigned integer. |
| `proven_arg_f64(double v)` | floating-point value | `proven_arg_t` | Render as floating-point text, unless float formatting is disabled. |
| `proven_arg_cstr(const char *v)` | trusted live C string | `proven_arg_t` | Render a NUL-terminated C string. |
| `proven_arg_cstr_n(const char *v, proven_size_t max_len)` | possibly bounded C string | `proven_arg_t` | Render only up to `max_len` while searching for NUL. |
| `proven_arg_str_view(proven_u8str_view_t v)` | borrowed U8 view | `proven_arg_t` | Render a borrowed view without assuming NUL termination. |
| `proven_arg_datetime(proven_datetime_t v)` | datetime value | `proven_arg_t` | Render a datetime using the formatter's datetime rules. |
| `proven_arg_ptr(const void *v)` | object pointer | `proven_arg_t` | Render the pointer value. |
| `proven_arg_fn(void (*v)(void))` | function pointer | `proven_arg_t` | Render the raw function-pointer representation. |
| `proven_arg_ucstr(const unsigned char *v)` | unsigned-char string | `proven_arg_t` | Convenience wrapper around `proven_arg_cstr`. |
| `proven_arg_identity(proven_arg_t v)` | existing argument object | `proven_arg_t` | Pass-through helper. |
| `proven_arg_bool(bool v)` | boolean | `proven_arg_t` | Render `true` / `false` as words, not as `1` / `0`. |
| `proven_arg_char(char v)` | a character | `proven_arg_t` | Render the **character**. This is why a `char` VARIABLE renders as a character while the literal `PROVEN_ARG('Z')` still renders `90`: in C, `'Z'` has type `int`, and no amount of `_Generic` can tell it apart from the number 90. |
| `proven_arg_custom(const void *v, proven_fmt_custom_fn fn)` | any type at all | `proven_arg_t` | Render a type the library has never heard of, through a function you supply. See [Formatting a user-defined type](#51-formatting-a-type-of-your-own). |

### `PROVEN_ARG(x)`

`PROVEN_ARG(x)` is the usual entry point.
It uses `_Generic` so the compiler chooses a constructor from the type of `x`.

The current mapping is:

- `_Bool`, `char`, `signed char`, `short`, `int` -> `proven_arg_i32`
- `unsigned char`, `unsigned short`, `unsigned int` -> `proven_arg_u32`
- `long`, `long long` -> `proven_arg_i64`
- `unsigned long`, `unsigned long long` -> `proven_arg_u64`
- `double`, `float` -> `proven_arg_f64`, unless `PROVEN_FMT_NO_FLOAT` is defined
- `const char *`, `char *` -> `proven_arg_cstr`
- `unsigned char *`, `const unsigned char *` -> `proven_arg_ucstr`
- `void *`, `const void *` -> `proven_arg_ptr`
- `proven_u8str_view_t` -> `proven_arg_str_view`
- `proven_datetime_t` -> `proven_arg_datetime`
- `proven_arg_t` -> `proven_arg_identity`

Important consequence:

- `PROVEN_ARG` does not select function pointers.
- Use `PROVEN_ARG_FN(f)` for function pointers.

Wrong:

```text
void helper(void) {}
proven_u8str_append_fmt_grow(alloc, &s, "{}", PROVEN_ARG(helper)); /* wrong */
```

Correct:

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

This macro exists so callers can pass function pointers without casting them through `void *`.
It is a small safety wrapper around `proven_arg_fn`.

Example:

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

This macro is the bounded-string helper.
Use it when the source may not be a fully trusted C string, but you still want C-string-like input handling.

It scans for NUL only up to `max_len` and then formats the bounded prefix as a view.

Good use case - `buf` came off the wire, so nothing promises it is NUL-terminated:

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

Bad use case:

```text
const char *buf = get_network_buffer();
proven_u8str_append_fmt_grow(alloc, &s, "{}", PROVEN_ARG(buf)); /* wrong if buf is not trusted */
```

### Float formatting note

If `PROVEN_FMT_NO_FLOAT` is defined, float support is removed from the generic selector and the float constructor is not available.
That is a compile-time configuration choice, not a runtime toggle.

The default `{}` rendering of a `double` produces a fixed six-digit fractional
form for finite values and switches to scientific notation when the magnitude is
too large or too small for the compact form. Unlike earlier versions, this output
is now computed by an **exact, integer-only** engine (no `double`/`long double`
approximation): the digits are correctly rounded (round-half-to-even), so `{}`
matches what `printf("%.6f")` / `%.6e` would print on the same value. The spec
letters reach the other forms (`{:.3}`, `{:f}`, `{:e}`, `{:g}`, `{:r}` - section
"Floats" below); the `proven_float_format_*` policy API described below gives them
without the format grammar.

### Accuracy and limits

- The default `{}` float output uses six fractional digits, correctly rounded to
  nearest with ties to even (matching glibc `%.6f`/`%.6e`). It is exact at any
  magnitude - there is no `long double` and no precision/magnitude ceiling beyond
  the configurable big-integer capacity.
- For round-trip serialization use the **shortest** policy
  (`proven_float_format_options_shortest()`), which emits the shortest decimal
  string that parses back to the exact same value.
- Decimal-to-double scanning is correctly rounded to IEEE-754 binary64 with
  round-to-nearest, ties-to-even, matching the host `strtod` bit for bit. Values
  below the half-way threshold to the smallest subnormal round to signed zero with
  the input sign preserved.
- The parser is layered `Clinger fast path -> Eisel-Lemire -> exact big-integer
  fallback`; every tier is exact and the fallback is the arbiter, so the result is
  correctly rounded for every input. The cached power tables are generated source
  (`scripts/generate_float_decimal_tables.py`).
- The exact-fallback big-integer capacity is tunable with
  `PROVEN_FLOAT_BIGINT_LIMBS` (see `include/proven/float_config.h`) for embedded
  targets; the fast paths never touch the big integer. `PROVEN_FLOAT_DECIMAL_SMALL=1` leaves the
  fast paths and their tables out, with the same results (the freestanding chapter, 8a).
- Validation: the formatter and parser are checked exhaustively over all
  4.28 billion finite `binary32` values and over 2.56 billion random `binary64`
  values against the host C library, with zero mismatches. See
  `docs/float-correctness-and-performance.md` for algorithms, methodology, and a
  benchmark against glibc.

### Inside the engine (conceptual)

You do not need any of this to use the API - it is here for readers who want to
know why the output is trustworthy. Full detail is in
`docs/float-correctness-and-performance.md`.

**Parsing (decimal -> binary64), three tiers, fastest first.** The result is always
correctly rounded; the tiers are purely a speed staircase, each one only taken when
it can guarantee the exact answer:

1. *Clinger fast path.* When the value has few significant digits and a small
   exponent, both the significand and `10^exp` are exactly representable as
   `double`, so a single rounded multiply/divide is provably correct. Covers most
   everyday numbers.
2. *Eisel-Lemire.* A 64x128-bit fixed-point multiply by a cached power of ten,
   with a check that the result is far enough from a rounding boundary to be
   certain. If the check is inconclusive (the value sits on a halfway tie), it
   falls through.
3. *Exact big-integer fallback.* Builds the value as a ratio of big integers
   (`significand` and `5^q`/`2^q`) and compares against the candidate `double` and
   its neighbor exactly - this is the arbiter that makes ties and subnormals
   correct. A seeded +/-16-ULP window keeps the search to a few comparisons. The
   big-integer capacity is bounded by `PROVEN_FLOAT_BIGINT_LIMBS`; the tier is the
   only one that allocates limbs (on the stack), and the fast paths never reach it.

**Formatting (binary64/32 -> decimal).** Two engines, no `long double` anywhere:

- *Shortest* (`proven_float_format_options_shortest()`): a **Grisu3** fast path
  produces the minimal round-trippable digits for almost all inputs in ~90 ns; the
  rare cases where Grisu3 cannot prove minimality fall back to an exact **Dragon4**
  (Burger-Dybvig, round-to-even) core. The result is the unique shortest decimal
  that parses back to the same bits.
- *Fixed `%f` / scientific `%e`* (the default `{}` and the fixed options): an exact
  integer engine scales the value by `10^precision` with big-integer
  `mul_pow5`/shift, does an integer `divmod`, and rounds half-to-even - so it
  matches glibc at any precision and magnitude, with no `2^64`/precision ceiling.
  Extreme exponents do real arbitrary-precision work and are correspondingly slower
  (rare in practice).

### Public float parsing APIs

Three entry points, sharing one correctly-rounded backend:

- `proven_scan_f64(scan)` - parse from a `proven_scan_t` cursor; restores the
  cursor on failure. The native, length-bounded path (no NUL terminator needed).
- `proven_parse_double_ascii(view)` - parse one locale-free ASCII token from a
  `proven_u8str_view_t` and report the consumed length.
- `proven_strtod(nptr, endptr)` - a `strtod`-style convenience wrapper over a C
  string: skips leading ASCII whitespace and reports `endptr`.

The last two also read a hexadecimal float as C's `strtod` does - `0x`, hex
digits with an optional point, an optional binary exponent `p` with decimal
digits (`"0x1.8p3"` is 12, `"0x10"` is 16) - rounded to nearest, ties to even,
from every digit. `"0x"` with no hex digit after it is the decimal `0`, and the
`x` is not taken. `proven_scan_f64` reads decimal only.

A number too large for binary64 (`"1e400"`, `"0x1p1024"`) is
`PROVEN_ERR_OVERFLOW` from `proven_parse_double_ascii`, with `val` the signed
infinity and `consumed` its length, so a caller can tell it from text that is
not a number (`PROVEN_ERR_INVALID_ARG`, `consumed` 0); `proven_strtod` returns
the infinity and sets `ERANGE`. Up to v0.107.3 the view parser reported an
overflow as `PROVEN_ERR_INVALID_ARG`.

#### Worked example: parsing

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

#### Worked example: formatting with the policy API

`proven_float_format_f64_policy` / `_f32_policy` write directly into a caller
buffer and report the number of bytes written. They never allocate.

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

- `PROVEN_FLOAT_FORMAT_POLICY_RYU` selects shortest output; `DEFAULT`/`SIMPLE`
  select the exact fixed-precision path (`%f`, switching to `%e` for very large or
  very small magnitudes).
- Returns `PROVEN_ERR_OUT_OF_BOUNDS` if the buffer is too small (the value is never
  truncated silently) and `PROVEN_ERR_INVALID_ARG` for an unsupported policy.
- The generic `{}` formatter (`proven_u8str_append_fmt*`) uses the `DEFAULT`
  policy internally, so everyday logging needs no direct call to this API.

### binary64 operations (`float_ops.h`)

`float_ops.h` (RFC-0054; proven_math, under `math/include`) holds the binary64 operations that have exactly one right answer -
exact, or correctly rounded - and gives that answer on every target, whatever the compiler's
floating-point flags or the FPU. They work on the bits with integers; only the square root uses
the hardware's IEEE instruction where there is one (SSE2, AArch64, WebAssembly) and an integer
root that gives the same bits elsewhere. No libm, no `errno`; freestanding.

| Function | What it gives |
|---|---|
| `proven_float_sqrt(x)` | the root, correctly rounded; -0 for -0, NaN `0x7FF8000000000000` for a negative |
| `proven_float_floor` `proven_float_ceil` `proven_float_trunc` | integral values; a zero keeps `x`'s sign (`ceil(-0.5)` is -0) |
| `proven_float_round(x)` | nearest, halves away from zero (`round(2.5)` is 3) |
| `proven_float_rint(x)` | nearest, halves to even (`rint(2.5)` is 2) |
| `proven_float_fabs` `proven_float_copysign` | the sign bit only (a signalling NaN stays one) |
| `proven_float_fmin` `proven_float_fmax` | a number wins over a NaN; -0 is below +0 |
| `proven_float_fmod(x, y)` | the exact remainder, with `x`'s sign |
| `proven_float_frexp` `proven_float_ldexp` | fraction and exponent; scaling, rounded once into the subnormals |
| `proven_float_from_i64` | nearest even (exact to 2^53) |
| `proven_float_to_i64(x, &out)` | toward zero; `PROVEN_ERR_OUT_OF_BOUNDS` for NaN and outside [-2^63, 2^63) |
| `proven_float_is_nan` `proven_float_is_inf` `proven_float_is_finite` | by the bits: `-ffast-math` cannot fold them away |
| `proven_float_to_bits` `proven_float_from_bits` | the bits of a double, and back |
| `proven_float_remainder(x, y)`, `_remquo` | IEEE 754 remainder, exact; a zero result has `x`'s sign; `remquo` also gives the sign and low 31 bits of the quotient |
| `proven_float_nextafter(x, y)` | the next value after `x` toward `y` |
| `proven_float32_nexttoward(x, y)` | binary32 `x` toward a binary64 `y`, which can lie between two floats (C's `nexttowardf`; binary64 has no wider type here, so its `nexttoward` is `nextafter`) |
| `proven_float_modf(x, &i)` | the fraction, and the integral part in `i` |
| `proven_float_ilogb`, `proven_float_logb` | the exponent, as an `int` or a double |
| `proven_float_fdim(x, y)` | `x - y` when `x > y`, else +0 |
| `proven_float_round_to_i64`, `_rint_to_i64` | `llround` and `llrint`, with `PROVEN_ERR_OUT_OF_BOUNDS` instead of an unspecified value |
| `proven_float_round_to_i32`, `_rint_to_i32` | the same into 32 bits: `lround` and `lrint` where `long` has 32 bits |

A NaN given comes back with its payload and the quiet bit set; a NaN made here is
`0x7FF8000000000000`. So four builds of one program - native, another compiler, exported C,
WebAssembly - print the same bits.

One exception, set by the target's calling convention: 32-bit x86 returns a `double` or a
`float` in the x87 register, and loading a signalling NaN there makes it quiet. On that target
a signalling NaN does not survive a function's return, this header's functions included (and
`pow(sNaN, 0)` gives 1, since the NaN arrives quiet). Quiet NaNs, with their payloads, are kept
there as everywhere.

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

The rest of `math.h`'s exact functions (RFC-0058), each with a `proven_float32_` twin:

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

`remainder` is IEEE 754's: exact, and a zero result has `x`'s sign (glibc's gives the other sign
when `y` is the smallest subnormal; this one does what the standard says).

### Arithmetic and binary32 (`float_ops.h`, RFC-0055)

For a target without an FPU, or with a single-precision one, `float_ops.h` also has the
arithmetic itself: `proven_float_add`, `_sub`, `_mul`, `_div` and `_fma` (one rounding), each
correctly rounded to nearest, ties to even, subnormals in full. Each takes the target's
instruction where it is IEEE 754 by construction - x86 SSE2, AArch64, ARM VFP, RISC-V F/D,
WebAssembly; fma only where the target says it is fused; none under `-ffast-math` - and an
integer implementation with the same bits elsewhere, which needs neither an FPU nor the compiler's soft-float runtime. The
binary32 set, `proven_float32_*`, is the same for `float`, with every function above.

| Function | What it gives |
|---|---|
| `proven_float_add` `_sub` `_mul` `_div` | rounded once; inf - inf, 0 * inf, 0 / 0, inf / inf are `0x7FF8000000000000`; x - x is +0 |
| `proven_float_fma(x, y, z)` | x * y + z rounded once; 0 * inf is a NaN even when `z` is a number |
| `proven_float_compare` | -1, 0, 1, or 2 when either is a NaN; -0 equals +0 |
| `proven_float_eq` `_lt` `_le` `_unordered` | IEEE comparisons: a NaN equals nothing, itself included |
| `proven_float_to_float32` `proven_float_from_float32` | to binary32 rounded to nearest even, and back exactly; a NaN keeps its sign and the top of its payload |
| `proven_float_from_i32` `_from_u32` `_from_u64` | exact; `_from_u64` rounds to nearest even past 2^53 |
| `proven_float_to_i32` `_to_u32` `_to_u64` | toward zero; `PROVEN_ERR_OUT_OF_BOUNDS` for NaN and outside the type (-0.5 is 0 for the unsigned ones) |
| `proven_float32_*` | all of the above and of the table before it, for `float`; `_from_i64` `_from_u64` `_to_i64` `_to_u64` too |

A NaN result is made by the same rule everywhere: the first NaN operand in argument order, its
payload kept and quieted, else `0x7FF8000000000000` (binary32 `0x7FC00000`) - not what the
instruction makes, which differs between x86, ARM and RISC-V. There are no exception flags, and
the instruction path assumes the default floating-point environment: a program that changes the
rounding mode, or turns on flush-to-zero (as `-ffast-math`'s startup code does on x86), gets
these bits only when built with `PROVEN_FLOAT_SOFT=1`, which makes every function take the
integers. On a core that cannot shift 64 bits or multiply 32 by 32 in one instruction
(armv6-M, RV32 without M), the integers call the compiler's integer helpers for that
(`__aeabi_llsr`, `__aeabi_lmul`, `__muldi3`); never a floating-point or a division helper.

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

### The floating-point environment as a value (`float_env.h`)

C's `<fenv.h>` keeps the rounding direction and the five exception flags in the processor:
`fesetround` changes how every operation of the thread rounds, for code that never asked, and a
flag raised anywhere stays raised. `float_env.h` (RFC-0058) makes them a value,
`proven_float_env_t` - a direction and the flags so far - that you pass to the operations that
should use it; nothing else is touched, and every other function keeps rounding to nearest.

| Function | Rounds in `env->round`, ORs its exceptions into `env->flags` |
|---|---|
| `proven_float_env_add`, `_sub`, `_mul`, `_div`, `_fma`, `_sqrt` | the arithmetic |
| `proven_float_env_rint`, `_to_i64` | to an integral value or an integer (C's `rint`, `llrint`) |
| `proven_float_env_nearbyint` | `rint` without raising inexact (C's `nearbyint`) |
| `proven_float_env_to_float32`, `_from_i64` | between the formats, and from integers |
| `proven_float32_env_*` | the same for binary32 |

The directions are `PROVEN_ROUND_NEAREST`, `_TOWARD_ZERO`, `_UP` and `_DOWN`; the flags
`PROVEN_FLOAT_INEXACT`, `_UNDERFLOW` (tiny after rounding and inexact, as x86 and RISC-V judge
it), `_OVERFLOW`, `_DIVBYZERO` and `_INVALID`. The work is done by the integer core of
`float_ops.h`, so the bits and the flags are the same on every target, with or without an FPU;
`tests/test_unit_float_env` compares them with the x86-64 processor in every direction.

<!-- example: manual/examples/en/ex_08_float_env.c -->
```c
/*
 * float_env.h: the floating-point environment as a value. C keeps the rounding direction and
 * the exception flags in the processor, shared by everything the thread calls; here they are a
 * proven_float_env_t you hold and pass, and nothing else is touched.
 *
 * The classic use is interval arithmetic: the same sum rounded down and rounded up brackets
 * the true value, whatever the rounding errors were. The second half shows the flags - which
 * stay set until you clear them - and the binary32 forms.
 */

int main(void) {
    /* 1/1 + 1/2 + ... + 1/1000, once rounding every operation down, once up. */
    proven_float_env_t down = { PROVEN_ROUND_DOWN, 0 }, up = { PROVEN_ROUND_UP, 0 };
    double lo = 0, hi = 0;
    for (int k = 1; k <= 1000; k++) {
        lo = proven_float_env_add(&down, lo, proven_float_env_div(&down, 1.0, proven_float_env_from_i64(&down, k)));
        hi = proven_float_env_add(&up, hi, proven_float_env_div(&up, 1.0, proven_float_env_from_i64(&up, k)));
    }
    /* H(1000) = 7.4854708605503449... - certainly inside, and the interval is a few ulps wide. */
    EXAMPLE_REQUIRE(lo < hi && lo <= 7.4854708605503449 && 7.4854708605503449 <= hi, "the true sum is between the two");
    EXAMPLE_REQUIRE(hi - lo < 1e-12, "and the bracket is tight");
    EXAMPLE_REQUIRE(down.flags == PROVEN_FLOAT_INEXACT && up.flags == PROVEN_FLOAT_INEXACT, "only inexact was raised");

    /* The other operations, and the flags that report trouble. */
    proven_float_env_t env = { PROVEN_ROUND_NEAREST, 0 };
    const double big = proven_float_env_mul(&env, 1e300, 1e10);          /* overflow: infinity */
    EXAMPLE_REQUIRE(env.flags & PROVEN_FLOAT_OVERFLOW, "overflow raised");
    env.flags = 0;                                                       /* sticky: clear them yourself */
    const double root = proven_float_env_sqrt(&env, -1.0);               /* invalid: a NaN */
    const double inf = proven_float_env_div(&env, 1.0, 0.0);             /* divide by zero */
    EXAMPLE_REQUIRE(env.flags == (PROVEN_FLOAT_INVALID | PROVEN_FLOAT_DIVBYZERO), "both reported, nothing else");
    env.flags = 0;
    const double tiny = proven_float_env_mul(&env, 1e-300, 1e-300);      /* underflow to 0 */
    EXAMPLE_REQUIRE(tiny == 0 && env.flags == (PROVEN_FLOAT_UNDERFLOW | PROVEN_FLOAT_INEXACT), "underflow and inexact");
    proven_float_env_t z = { PROVEN_ROUND_TOWARD_ZERO, 0 };
    EXAMPLE_REQUIRE(proven_float_env_sub(&z, 1.0, 1.0) == 0 && proven_float_env_fma(&z, 2.0, 3.0, 1.0) == 7.0, "exact results raise nothing");
    EXAMPLE_REQUIRE(z.flags == 0, "no flag");

    /* To integers in the direction - C's rint and llrint under fesetround - and to binary32. */
    proven_i64 n = 0;
    EXAMPLE_REQUIRE(proven_float_env_rint(&up, 2.1) == 3.0 && proven_float_env_rint(&down, -2.1) == -3.0, "rint up and down");
    EXAMPLE_REQUIRE(proven_float_env_to_i64(&z, -2.9, &n) == PROVEN_OK && n == -2, "toward zero");
    EXAMPLE_REQUIRE(proven_float_env_to_i64(&env, 1e30, &n) == PROVEN_ERR_OUT_OF_BOUNDS && (env.flags & PROVEN_FLOAT_INVALID), "too large: an error, and invalid");
    EXAMPLE_REQUIRE(proven_float_env_to_float32(&up, 0.1) > 0.1 && proven_float_env_to_float32(&down, 0.1) < 0.1, "0.1 narrowed up and down");

    /* binary32: the same functions with proven_float32_ in front. */
    proven_float_env_t f = { PROVEN_ROUND_UP, 0 };
    const float s = proven_float32_env_add(&f, 1.0f, 1e-10f);            /* rounded up past 1 */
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

### Numbers as a place writes them (`numfmt.h`)

`{}` and the parsers are locale-independent on purpose: a number reads and prints the same in
every process. When a person in a particular place is the reader, `numfmt.h` (RFC-0058) writes
and reads numbers with that place's conventions - as a value, `proven_numfmt_t`, passed to the
call, never as process state (C's `setlocale` changes every `printf` of the program).

| Function | Does |
|---|---|
| `proven_numfmt_u64`, `_i64` | an integer with group separators |
| `proven_numfmt_f64(f, v, decimals, out, &n)` | `decimals` digits after the mark, correctly rounded |
| `proven_numfmt_parse_i64`, `_parse_f64` | read them back: separators only between digits, one mark |

A `proven_numfmt_t` is the decimal mark, the group separator (any UTF-8), the group sizes from
the right (`{3}`, or India's `{3, 2}`), the minus sign, and, zero where they are ASCII's and one, the
ten digits and how many must stand before the first separator. Presets: `proven_numfmt_c`, `_en`,
`_de`, `_fr` (a narrow no-break space), `_ch` (a right single quotation mark) and `_in`. Writing
refuses rather than truncates. Dates have their own value, `proven_time_locale_t` (chapter 5).

<!-- example: manual/examples/en/ex_08_numfmt.c -->
```c
/*
 * numfmt.h: numbers the way a place writes them, as a value. C's setlocale would change how
 * every printf and strtod of the process writes a decimal point; here the conventions are a
 * proven_numfmt_t passed to the one call that needs them, and `{}` stays the same everywhere.
 *
 * One amount, written for five readers and read back; then a convention of your own.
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
    show("French", &proven_numfmt_fr, amount);  /* 1 234 567,89 with narrow no-break spaces */
    show("Swiss", &proven_numfmt_ch, amount);   /* 1'234'567.89 */
    show("Indian", &proven_numfmt_in, amount);  /* 12,34,567.89 */

    /* Integers, and a part of a line: `used` says how much of it was the number. */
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

    /* A convention of your own: groups of four, a space, and the minus sign U+2212. */
    const proven_numfmt_t wan = { .decimal = PROVEN_LIT("."), .group = PROVEN_LIT(" "), .grouping = { 4 }, .minus = PROVEN_LIT("\xe2\x88\x92") };
    EXAMPLE_REQUIRE(proven_numfmt_i64(&wan, -123456789, (proven_mem_mut_t){ buf, sizeof buf }, &n) == PROVEN_OK
                    && proven_u8str_view_eq(proven_u8str_view_from_bytes(buf, n), PROVEN_LIT("\xe2\x88\x92" "1 2345 6789")), "grouped by ten thousands");

    /* Refusal, not truncation. */
    proven_byte_t tiny[4];
    EXAMPLE_REQUIRE(proven_numfmt_u64(&proven_numfmt_en, 12345, (proven_mem_mut_t){ tiny, sizeof tiny }, &n) == PROVEN_ERR_OUT_OF_BOUNDS, "too small: refused");
    return EXAMPLE_OK();
}
```

### exp, log, pow and the trigonometric functions (`float_math.h`, RFC-0056)

`proven_float_exp`, `_log`, `_pow`, `_sin`, `_cos`, `_tan` and `_atan2`, and their binary32 forms
`proven_float32_*`, are correctly rounded: each result is the exact value rounded once to
nearest, ties to even. There is one right answer for each input, so every target and every
build give the same bits, and so does any other correctly rounded library (CORE-MATH, MPFR,
LLVM libc's correctly rounded functions). The sine, cosine and tangent reduce their argument
exactly, so `sin(1e22)` is right too.

Two paths give these bits:

- **The FPU path.** On x86-64 with FMA and AVX2 (chosen at run time), on AArch64 and on
  WebAssembly, the CORE-MATH project's code (MIT; `THIRD_PARTY_NOTICES.md`) does the work: on
  x86-64 at 6-36 ns a call, 0.65-1.9 times glibc's libm, which is not correctly rounded.
  WebAssembly has no fused multiply-add, so fma is computed exactly without one there (binary32
  about 10-35 ns a call under Node.js, binary64 30 ns to 2 us). Each function's code is its own, so a module links only the
  functions it calls: all 35 in both formats add about 615 KB to a wasm module (the first seven
  about 220 KB), which `PROVEN_FLOAT_MATH_SMALL=1` saves. On wasm proven_math also supplies, as weak
  definitions, the three 128-bit integer helpers clang calls there (`__multi3`, `__lshrti3`,
  `__ashlti3`), so a `-nostdlib` link needs nothing more; a toolchain's own win.
- **The integer path.** On every other target, and with `PROVEN_FLOAT_SOFT=1` or
  `PROVEN_FLOAT_MATH_SMALL=1`, the library's own multiple-precision integer arithmetic does it.
  It uses no FPU and no soft-float runtime, and it is slower: microseconds, not nanoseconds.

The FPU path rests on CORE-MATH's published error analyses. The integer path rests on an error
bound counted for each function, and the rounding test allows 4 units of the last place. The
error measured at every precision level is at most 1 unit. A result still undecided at 768 bits
would be rounded to nearest without the test: no input has needed that. Both paths are tested
against GNU MPFR and against each other, on about nine million hard-to-round inputs and on
binary32 inputs sampled across the whole format, natively (each of gcc 14 and 16, clang 19 and
23) and under WebAssembly.

| Function | Special values (C23 Annex F) |
|---|---|
| `proven_float_exp(x)` | `exp(+-0) = 1`, `exp(-inf) = +0`, `exp(+inf) = +inf`; over 709.78 infinity, below -745.13 zero |
| `proven_float_log(x)` | `log(1) = +0`, `log(+-0) = -inf`, `log(x < 0)` is the NaN `0x7FF8000000000000` |
| `proven_float_pow(x, y)` | `pow(x, +-0) = 1` and `pow(+1, y) = 1` even for a quiet NaN; a negative `x` with a non-integer `y` is a NaN; zeros and infinities as Annex F lists them; exact results (`pow(9, 0.5) = 3`) exact |
| `proven_float_sin` `_cos` `_tan` | an infinity gives a NaN; `sin(-0) = -0` |
| `proven_float_atan2(y, x)` | the signed zeros and infinities give +-0, +-pi/4, +-pi/2, +-3pi/4 and +-pi |

A NaN given comes back quieted with its payload (of two, the first in argument order), as in
`float_ops.h`; a signalling NaN given to `pow` with `y = 0` or `x = 1` also comes back quieted, as
IEEE 754 says.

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

### The rest of math.h's transcendental functions (`float_math.h`, RFC-0058)

`float_math.h` also has `exp2`, `exp10`, `expm1`, `log2`, `log10`, `log1p`, `cbrt`, `hypot`,
`asin`, `acos`, `atan`, `sinh`, `cosh`, `tanh`, `asinh`, `acosh` and `atanh`, for binary64
(`proven_float_*`) and binary32 (`proven_float32_*`). They are correctly rounded and use the
same two paths: CORE-MATH's code on the FPU path, and the library's own integer arithmetic
everywhere else. The integer path takes 0.5-10 us a call on x86-64; hypot is the fastest and
asinh the slowest. These functions have the same testing as the first seven: CORE-MATH's lists
of hard-to-round inputs (about four million for these functions), binary32 sampled across the
whole format, and random inputs, against MPFR on both paths.

Where a function's value is rational the result is exact, or it is a tie rounded to even.
`exp2` and `exp10` of an integer are exact. `log2` of a power of 2 and `log10` of a power of
10 are integers. So are `cbrt` of a cube and `hypot` of a Pythagorean triple. `exp10(23)` is
exactly halfway between two doubles and goes to the even one. The integer path finds these
cases with integers before anything is approximated: `hypot` is computed wholly by integers
there.

| Function | Special values (C23 Annex F) |
|---|---|
| `exp2` `exp10` | `+-0` gives 1, `-inf` gives +0, `+inf` gives +inf; out of range, infinity or zero |
| `expm1` | `expm1(+-0) = +-0`, `expm1(-inf) = -1` |
| `log2` `log10` | `log(1) = +0`, `log(+-0) = -inf`, a negative `x` gives a NaN |
| `log1p` | `log1p(+-0) = +-0`, `log1p(-1) = -inf`, below -1 a NaN |
| `cbrt` | odd: `cbrt(-8) = -2`; zeros and infinities keep their sign |
| `hypot(x, y)` | `hypot(+-inf, y) = +inf` even for a quiet NaN `y` (a signalling NaN gives a NaN); `hypot(x, +-0)` is x without its sign |
| `asin` `acos` | `asin(+-1) = +-pi/2` and `acos(-1) = pi` rounded, `acos(1) = +0`; an `x` beyond +-1 gives a NaN |
| `atan` | `atan(+-inf) = +-pi/2` rounded |
| `sinh` `cosh` `tanh` | `cosh(+-0) = 1`, `tanh(+-inf) = +-1`, `sinh(+-inf) = +-inf`, `cosh(+-inf) = +inf` |
| `asinh` `acosh` `atanh` | `acosh(1) = +0`, `acosh(x < 1)` a NaN; `atanh(+-1) = +-inf`, beyond +-1 a NaN |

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

### The error function (`erf`, `erfc`, RFC-0058)

`proven_float_erf` and `proven_float_erfc`, and the same with `proven_float32_`, are correctly
rounded on the same two paths. `erfc(x)` is `1 - erf(x)` without the cancellation, so for a
large `x` it keeps its digits down to the subnormals: `erfc(27)` is 5.2e-319, and from about
27.23 (binary32: 10.06) it rounds to +0. On the integer path `erf` is a series of positive
terms below 4, and above 4 `erfc` is a continued fraction whose convergents are sums of
positive terms, so neither cancels. A call there takes 1-25 us on x86-64, the most near 4.
The testing is the same as above: CORE-MATH's lists (about 66,000 inputs for `erf` and
119,000 for `erfc`), every 61st binary32 input, and random inputs, against MPFR on both paths.

| Function | Special values (C23 Annex F) |
|---|---|
| `erf` | odd: `erf(+-0) = +-0`, `erf(+-inf) = +-1` |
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

### The gamma function (`tgamma`, `lgamma`, RFC-0058)

`proven_float_tgamma` and `proven_float_lgamma`, and the same with `proven_float32_`, are
correctly rounded on the same two paths. `lgamma(x)` is `log|Gamma(x)|`. C's `lgamma` also
stores the sign of `Gamma(x)` in the global `signgam`; proven keeps no state:
`proven_float_lgamma_sign` (binary32: `proven_float32_lgamma_sign`) returns the value and the sign,
1 or -1, together. At `-0` the sign is -1, at the other poles 1. `tgamma` of a positive integer `n` is
`(n - 1)!` rounded once, exact while it fits. `tgamma` overflows past 171.62 (binary32: 35.04).
Below about -178 (binary32: -38) its result is a signed zero. Next to a negative integer it stays
nonzero further down, to about -183 (binary32: -41).

On the integer path the core is `log Gamma` by Stirling's series. It starts at 32 at the
first precision and higher at the higher ones, with a table of 50 coefficients. Smaller
arguments are shifted up to it, and negative ones reflected. `tgamma` is `exp` of that core.
Near the zeros of `lgamma` the difference of its parts cancels: at 1 and 2, and at two points
between each pair of negative integers. The loss is measured and the parts made again with
more bits: the floats next to every zero lose 71 bits at most. A call there takes 3-30 us on
x86-64. The testing is the same as above: CORE-MATH's lists, binary32 sampled across the
format, random inputs, every positive integer for `tgamma`, and the floats next to `lgamma`'s
117 zeros, against MPFR on both paths.

| Function | Special values (C23 Annex F) |
|---|---|
| `tgamma` | `tgamma(+-0) = +-inf`; a negative integer or `-inf` gives a NaN; `tgamma(+inf) = +inf` |
| `lgamma` | `lgamma(1) = lgamma(2) = +0`; `+inf` at the poles (`+-0` and the negative integers) and at `+-inf` |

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

### `sinpi`, `cospi`, `tanpi`, `rsqrt` and integer powers (C23, RFC-0058)

These are C23's additions to `<math.h>`, for binary64 and binary32, all correctly rounded:

- **`sinpi`, `cospi` and `tanpi`** are `sin`, `cos` and `tan` of `pi x`. The reduction is exact
  for every finite `x`, so a large argument loses nothing.
- **`rsqrt`** is `1 / sqrt(x)`, rounded once rather than twice.
- **`pown(x, n)`, `rootn(x, n)` and `compoundn(x, n)`** take an integer `n` (`proven_i64`).
  - `pown` is `x^n`.
  - `rootn` is the `n`-th root; a negative `x` has one when `n` is odd.
  - `compoundn` is `(1 + x)^n` without rounding `1 + x` first, so compound interest at a small
    rate keeps its digits.

The paths:

- **The first four** take CORE-MATH's code on the FPU path. On the integer path they reduce
  exactly and then use the series of `sin` and `cos`, or the square root.
- **`pown`** is `pow` with an exact `y` while `n` fits the format (2^53, binary32 2^24), on
  both paths. Past that it is `exp(n log|x|)`, which stays in range only very near 1.
- **`compoundn`** in binary32 uses CORE-MATH's `compoundf` while `n` fits the format (2^24). In
  binary64, and for a larger `n`, it takes the integer path.
- **`rootn`** has no FPU path: CORE-MATH has none. It takes the integer path everywhere, a few
  microseconds a call.

Exact cases are found with integers first: a perfect power under `rootn`, and an exact or
halfway power under `pown` and `compoundn`.

Testing is against MPFR on both paths. The first four used CORE-MATH's lists and binary32
sampled across the format, and all seven random inputs and the edge cases. For `compoundn` the
reference is `mpfr_pow_si` on `1 + x` computed exactly. MPFR 4.2.2's own `mpfr_compound_si` was
wrong in the last place for some negative `n`; exact rational arithmetic decided those cases.

| Function | Special values (C23 Annex F) |
|---|---|
| `sinpi` | `+-0` at the integers, with `x`'s sign; `+-1` at the half-integers; a NaN at `+-inf` |
| `cospi` | `+0` at the half-integers; `+-1` at the integers; a NaN at `+-inf` |
| `tanpi` | `+-0` at the integers (`x`'s sign, flipped at the odd ones); `+-1` at the quarter points; `+inf` at `n + 1/2` for an even `n`, `-inf` for an odd one |
| `rsqrt` | `+-inf` at `+-0`; a NaN below 0; `+0` at `+inf`; exact at the powers of 4 |
| `pown` | `pown(x, 0) = 1` for every `x` (a quiet NaN too); otherwise as `pow` with an integer `y` |
| `rootn` | a NaN for `n = 0` and for a negative `x` with an even `n`; `rootn(+-0, n)` is `+-0` for an odd `n > 0`, `+-inf` for an odd `n < 0` |
| `compoundn` | 1 for `n = 0` when `x >= -1` or a NaN; a NaN below -1; `compoundn(-1, n)` is +0 for `n > 0` and +inf for `n < 0` |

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

### Complex numbers (`complex.h`, RFC-0058)

`proven_complex_t` is a struct of two binary64 parts, `re` and `im`, and `proven_complex32_t`
is the binary32 form. They are not C's `_Complex`, so they are the same on every compiler,
MSVC included, and their parts are plain fields. `proven_complex(re, im)` builds one. The
functions are C's `<complex.h>`: `proven_complex_add`, `_sub`, `_mul`, `_div`, `_abs`, `_arg`,
`_conj`, `_proj`, `_exp`, `_log`, `_pow`, `_sqrt`, `_sin`, `_cos`, `_tan`, `_asin`, `_acos`,
`_atan`, `_sinh`, `_cosh`, `_tanh`, `_asinh`, `_acosh` and `_atanh`, and the same with
`proven_complex32_`.

Each function is a fixed formula built from correctly rounded operations: `float_ops.h`'s
arithmetic and `float_math.h`'s functions, called by name rather than written as C operators.
A compiler therefore cannot fuse them or widen them, and every target gives the same bits; a
test compares a hash of each function's output against x86-64's. A result as a whole is not
correctly rounded. The error of each part, measured against GNU MPC on 200,000 random inputs a
function, weighted to the hard places (near `|z| = 1`, near +-1 and +-i, the branch cuts, the
ends of the range):

| Function | Largest error measured, units of the last place of each part (binary64) |
|---|---|
| `abs`, `arg` | 0.5 (hypot and atan2, correctly rounded) |
| `mul` | 1.1 (each part a sum of two products with one fused correction) |
| `exp`, `log`, `sqrt`, `sin`, `cos`, `sinh`, `cosh` | 2.0 |
| `div`, `asin`, `acos`, `asinh`, `acosh` | 3.4 |
| `atan`, `atanh` | 3.8 |
| `tan`, `tanh` | 4.6 (the growing part tried up to 2^10: MPC takes minutes past it, where the result is +-1 or +-i and a tiny part) |
| `pow` | grows with the size of `w log z`: `pow` is `exp(w log z)`, as C's `cpow` usually is |

The binary32 forms compute in binary64 and round each part once. Within the inputs tried their
error was at most 0.5 units of the last place, so they were correctly rounded there. Nothing
overflows or underflows on the way to a result in range: `mul` and `div` keep the products'
mantissas and exponents apart, and `exp`, `sinh` and `cosh` put the exponent back once at the
end. Near `|z| = 1` the real part of `log` is `log1p(x^2 + y^2 - 1) / 2` with the argument
summed exactly, so `log(1 + 2^-30 i)` has a real part of 2^-61 rather than 0.

Branch cuts, zeros, infinities and NaNs are C23 Annex G's (G.6). The sign of a zero picks the
side of a cut: `sqrt(-4 + i0) = 2i`, `sqrt(-4 - i0) = -2i`. A NaN part of a result is the
default NaN `0x7FF8000000000000` (binary32 `0x7FC00000`). Where Annex G leaves a sign
unspecified this library gives the sign the function's symmetry gives, and:

- `exp(-inf + i inf) = +0 + i0`, `exp(+inf + i inf) = +inf + i NaN`;
- `sqrt(-inf + i NaN) = NaN + i inf`;
- `acos(+-inf + i NaN) = NaN - i inf`;
- `cos(NaN + i0) = NaN - i0`.

Over every pair of parts from {+-0, +-1e-300, +-0.5, +-1, +-2, +-1e300, +-inf, NaN}, each part's
kind (zero, finite, infinite, NaN) and sign agree with glibc's `<complex.h>`, which also
follows Annex G, except where Annex G leaves the sign open, and in `div`'s zero signs. Those
are the signs of `z conj(w) / |w|^2`, which Annex G does not fix: (0 + 0i) / (-1 - 0i) is
-0 + 0i here and -0 - 0i in glibc. An exact zero keeps IEEE's sign through `mul`, so
(-0 + i)(1 + 0i) stays on the imaginary axis's left side.

`pow(z, 0) = 1` for every `z`, a NaN included, as `pow` does for doubles.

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

### To and from C's `_Complex`

Code that already holds `double _Complex` values crosses over with `proven_complex_from_c(z)` and
`proven_complex_to_c(z)`, and `proven_complex32_from_c` and `_to_c` for `float _Complex`. They
move the two parts bit for bit, a NaN's payload and a zero's sign included, and need neither
`<complex.h>` nor libm. They are declared only where the compiler has `_Complex`: not under
`__STDC_NO_COMPLEX__`, not in C++, not with Microsoft's own compiler (clang-cl has them);
`PROVEN_HAVE_C_COMPLEX` is 1 where they are. Only the representation crosses: `a * b` on
`double _Complex` is still the compiler's formula, whose bits depend on the compiler and its
options (`-ffast-math`, `-fcx-limited-range`), so do the arithmetic here and convert at the
edges.

```c
#if PROVEN_HAVE_C_COMPLEX
const double _Complex c = proven_complex_to_c(proven_complex(1.0, 2.0));
const proven_complex_t m = proven_complex_mul(proven_complex_from_c(c), proven_complex(3.0, -4.0));
const double _Complex back = proven_complex_to_c(m);                        /* 11 + 2i */
const proven_complex32_t f = proven_complex32_from_c(proven_complex32_to_c(proven_complex32(1.0f, -0.0f)));
(void)back; (void)f;                                                        /* 1 - 0i: the sign kept */
#endif
```

## 4. Format string grammar

The formatter accepts a deliberately small grammar.

### Replacement fields

Supported forms:

- `{}`: next positional argument
- `{0}`: first user argument
- `{1}`: second user argument
- `{2}`: third user argument
- and so on

The numbering is user-facing and zero-based.
The implementation stores a hidden sentinel at index 0 and maps user index `0` to internal argument slot `1`.

**How many arguments a call passes** (since v0.109.0 a stated rule): `{}` names the argument after
the one the previous `{}` named, starting from 0; `{N}` names N and does not move that count. A
call passes exactly the highest number named plus one: one fewer leaves a placeholder with
nothing, one more is an argument nobody shows, and either way the call writes nothing and says
`PROVEN_ERR_INVALID_ARG`. `proven_fmt_arg_count(fmt)` applies the rule to a format, so a test or a
project's own script can check its literal formats; a library built with
`-DPROVEN_FMT_CHECK_ARGS` panics on a wrong count instead, with the format and both counts in the
message (`proven fmt: "{} and {}" names 2 argument(s), 1 given`). C23 has no way to read a string
literal in a constant expression, so the check cannot happen at compile time.

### Escaped braces

- `{{` becomes a literal `{`
- `}}` becomes a literal `}`

### The layout spec

```text
{:[[fill]align][sign][#][0][width][.precision][type]}
```

Every part is optional, and the order is the one the rest of the world uses, so a
spec copied from Python or Rust means here what it means there.

| Part | Values | What it does |
|---|---|---|
| `align` | `<` `>` `^` | left, right, centre. Default `>`. |
| `fill` | any character, before an align | the pad character. Default space. |
| `sign` | `+` or a space | force a sign on a non-negative number, or reserve a space for one. |
| `#` | | alternate form: `0x`, `0X`, `0o`, `0b` prefixes. Integers only. |
| `0` | | zero-fill. `{:08}` on 42 is `00000042`. |
| `width` | digits, up to 10000 | minimum field width. |
| `.precision` | `.N` | a float's decimals (up to 60); a string's most bytes (up to 10000), cut back to a whole UTF-8 character. Not for integers. |
| `type` | `x X o b d` (int), `f e E g G r` (float) | base and case; `f` fixed, `e`/`E` scientific (printf `%e`/`%E`), `g`/`G` printf's `%g`/`%G`, `r` the shortest round-trip. |

Two things are worth knowing because they used to be false:

- **A leading `0` is zero-fill, not the first digit of the width.** `{:08}` produced
  `"      42"` - space-padded, no error - until v26.07.12f. An explicit fill still
  wins: `{:*>08}` pads with `*`.
- **Zero-padding goes between the sign and the digits.** `{:+08}` on 42 is
  `+0000042`, never `0000+42`. Padding is part of the number, and a number's sign
  comes first.

### Floats

`{}` gives six decimals, correctly rounded. `{:.3}` gives three, `{:.0}` gives none.
The type letters are printf's, and write what printf writes, digit for digit:

| spec | printf | 0.1 + 0.2 | 1234567.0 | 1e-5 |
|---|---|---|---|---|
| `{:f}`, `{:.2f}` | `%f`, `%.2f` | `0.300000`, `0.30` | `1234567.000000` | `0.000010` |
| `{:e}`, `{:E}` | `%e`, `%E` | `3.000000e-01` | `1.234567e+06` | `1.000000E-05` (`{:E}`) |
| `{:g}`, `{:.3g}`, `{:G}` | `%g`, `%.3g`, `%G` | `0.3` | `1.23457e+06`, `1.23e+06` | `1e-05`, `1E-05` (`{:G}`) |
| `{:r}` | none | `0.30000000000000004` | `1234567` | `1e-05` |

- `{:g}` is printf's `%g`: `precision` **significant** digits (six by default, `{:.0g}` one),
  the scientific form when the exponent of the value *rounded to them* is below -4 or not
  below the precision, the fixed form otherwise, trailing zeros removed. 999999.5 is `1e+06`.
- `{:r}` is the shortest representation that reads back to the same double - the form for
  round-trip serialization. **Until v0.114.0 this was `{:g}`**; a precision or `#` on `{:r}`
  is refused.
- `#` on `f`, `e` and `g` is printf's alternative form: the point is always written, and `g`
  keeps its trailing zeros (`{:#g}` on 2.0 is `2.00000`).
- Under the letters `f`, `e`, `g`, infinity and NaN are printf's: `inf`, `-inf`, `nan`, `-nan`
  (a NaN with its sign bit set, as glibc writes it), `INF` and `NAN` under `E` and `G`, padded
  with spaces under a `0` flag or fill. `{}` and `{:r}` write `Inf`, `-Inf` and `NaN`.

Until v26.07.12i **none of these existed**: every float came out with exactly six
decimals, forever. The exact engine could always do all of it - the `{}` grammar
simply could not reach it. The visible cost was that a float column could not be
aligned, because `12.5` rendered nine characters wide and `100.0` rendered ten:

```c
proven_byte_t buf[64];
proven_u8str_t line = proven_u8str_borrow(buf, sizeof buf);
(void)proven_u8str_append_fmt(&line, "{:>9.2}", PROVEN_ARG(12.5));    /* "    12.50" */
```

### Strings: `.N`

`{:.N}` on a C string or a view shows at most N bytes, as printf's `%.Ns` - cut back, when the
N-th byte falls inside a UTF-8 character, to where that character begins, so no partial
character comes out (since v0.109.0; before it the spec was refused). Width and alignment apply to
what is kept: `{:6.2}` on `"abc"` is `"    ab"`, `{:<6.2}` is `"ab    "`. A C string is read no
further than N bytes, so it need not end within them. Bytes that are not UTF-8 are cut where N
says.

### Differences from printf

For the integer and string conversions these are the only ones (each checked against glibc):

| proven | printf | proven gives | printf gives |
|---|---|---|---|
| `{:#x}` on 0 | `%#x` | `0x0` | `0` |
| `{:#o}` on 8 | `%#o` | `0o10` | `010` |
| `{}` on a NULL C string | `%s` | nothing | `(null)` (glibc; undefined in C) |
| `{:.2}` on `"h\xc3\xa9llo"` | `%.2s` | `h` | `h\xc3` (half a character) |
| `{:^5}` | none | centred | - |
| `{:#g}` on 999999.5 | `%#g` | `1.00000e+06` (C17) | `1.e+06` (glibc 2.41: the zeros lost when rounding carries) |

Everything else in this list gives the same bytes: `{}` as `%d`, `%u`, `%lld`, `%zu`, `%c` and
`%s`; `{:5}` as `%5d` and `%5s` (strings, too, go right by default, and a width counts bytes, as
printf's does); `{:<5}` as `%-5d` and `%-5s`; `{:05}` as `%05d` (the zeros after the sign);
`{:+}` and `{: }` as `%+d` and `% d`; `{:x}`, `{:X}`, `{:o}` as `%x`, `%X`, `%o` - on a negative
`int` too (`ffffffff`); `{:08X}` as `%08X`; `{:#x}` on a non-zero value and `{:#010x}` as `%#x` and
`%#010x`; `{:.N}` as `%.Ns` on whole characters; a pointer as `%p` on glibc. Floats are in the
section above.

### A spec the argument cannot honour is an error

`{:x}` on a double, `{:.2}` on an integer, `{:f}` on an integer, `{:#}` on a string:
all `PROVEN_ERR_INVALID_FORMAT`.

They used to be *ignored* - `{:x}` on a double printed `3.500000` and reported
success. The caller asked for something, got something else, and was told it had
worked. That is the worst available outcome, and it is worse than refusing.

### `char` and `bool`

`PROVEN_ARG('Z')` renders `Z`, and a `bool` renders `true` or `false`. Both used to
go through the integer path, so a character printed as `90` and there was no way to
emit one at all - the ASCII column of a hex dump had to be built by hand in a
separate buffer and passed as a string. An uppercase hex dump is now one loop:

```c
proven_byte_t hexbuf[64];
proven_u8str_t hexline = proven_u8str_borrow(hexbuf, sizeof hexbuf);
unsigned char byte = 0xde;
(void)proven_u8str_append_fmt(&hexline, "{:02X} ", PROVEN_ARG((unsigned)byte));
(void)proven_u8str_append_fmt(&hexline, "{}", PROVEN_ARG((char)'.'));
```

## 5. Formatting APIs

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

This is the internal formatting engine.
User code should normally call the public macros instead.

Parameters:

- `alloc`: allocator used when the string must grow
- `str`: destination U8 string
- `trunc`: if true, allow best-effort truncation; if false, keep atomic behavior
- `fmt`: format text
- `scratch`: allocator used for temporary alias-patching when needed
- `args`: array of format arguments, including the hidden sentinel at index 0
- `args_count`: total length of `args`, including the sentinel

Return value:

- a `proven_fmt_result_t`

Important rules:

- `args_count` must match the number of placeholders plus the hidden sentinel
- extra unused arguments are an error
- missing arguments are an error
- if the engine detects aliasing between the destination string and a borrowed view argument, it may use the scratch allocator to preserve failure atomicity

### `proven_u8str_append_fmt(str, fmt, ...)`

Atomic formatting into a fixed-capacity string.
If the result does not fit, the function reports failure and leaves the destination unchanged.

Use this when you want all-or-nothing behavior.

### `proven_u8str_append_fmt_trunc(str, fmt, ...)`

Best-effort formatting.
It writes as much as fits and reports how much was written and how much was required.
Since v0.109.0 it cuts only between UTF-8 characters: a character that would not fit whole is
left out.

Use this when partial output is acceptable.

### `proven_u8str_append_fmt_grow(alloc, str, fmt, ...)`

Growable formatting.
It may reallocate the destination string through the supplied allocator.
On allocation failure, the old string remains valid.

Use this when you want the output to fit without manual capacity planning.

### `proven_u8str_append_fmt_with_scratch(alloc, str, fmt, scratch, ...)`

Growable formatting with a separate scratch allocator.
This is useful when the argument list contains string views that may alias the destination buffer and temporary patching is needed.

Use a real allocator for both `alloc` and `scratch`.
Do not pass a dead arena or a one-shot temporary buffer unless its lifetime is long enough for the call.

### `proven_fmt_to(buf, cap, fmt, ...)`

snprintf's shape, for a fixed buffer: `cap` counts the NUL, at most `cap - 1` bytes are written,
and when `cap > 0` the text always ends with a NUL - empty after an error. Output that does not
fit is cut between UTF-8 characters, with `PROVEN_ERR_OUT_OF_BOUNDS`, `written` the bytes kept and
`required` the whole length (without the NUL); `cap == 0` measures, and `buf` may then be NULL.
It is `proven_u8str_borrow` and `proven_u8str_append_fmt_trunc` in one call (since v0.109.0).

```c
char line[64];
proven_fmt_result_t r = proven_fmt_to(line, sizeof line, "{:<10.8}|{:>6}", PROVEN_ARG("filename.txt"), PROVEN_ARG(42));
/* line is "filename  |    42", r.written == 17 == r.required */
(void)r;
```

### `proven_fmt_arg_count(fmt)`

The number of arguments a call with `fmt` must pass (the rule under "Replacement fields"), or
`PROVEN_ERR_INVALID_FORMAT` when `fmt` is not a format. It reads the format only: whether each
argument suits its spec is checked by a call.

```c
proven_result_size_t n = proven_fmt_arg_count("{} of {1:x}, {{literal}}");   /* n.value == 2 */
(void)n;
```

### Float format policy seam

The public float policy header provides an explicit policy layer for float formatting.
It is intentionally small and keeps the exact fixed-precision formatter as the default path.

The main entry points are:

- `proven_float_format_f64_policy(...)`
- `proven_float_format_f32_policy(...)`
- `proven_float_format_options_fixed_default()`
- `proven_float_format_options_shortest()`

Policy notes:

- `PROVEN_FLOAT_FORMAT_POLICY_DEFAULT` and `PROVEN_FLOAT_FORMAT_POLICY_SIMPLE` select the exact fixed-precision output (correctly rounded, round-half-to-even).
- `PROVEN_FLOAT_FORMAT_POLICY_RYU` is the shortest-output policy branch.
- The policy API returns `PROVEN_ERR_INVALID_ARG` for unsupported enum values.
- The policy API returns `PROVEN_ERR_OUT_OF_BOUNDS` when the caller-provided buffer is too small.

Example:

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

A small helper macro for checking `proven_fmt_result_t`.
Use it when you want the intent to stay compact.

Example:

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

### Console-style helpers

The `sysio` layer provides print helpers that use the same formatter machinery:

- `proven_print(fmt, ...)`
- `proven_println(fmt, ...)`
- `proven_eprint(fmt, ...)`
- `proven_eprintln(fmt, ...)`

They are convenient when you want formatted output directly to stdout or stderr.
They still return `proven_err_t`, so check the result when the output matters.

Example:

```c
if (!proven_is_ok(proven_println("hello {}", PROVEN_ARG("world")))) {
    /* the write to stdout failed - a closed pipe, a full disk */
    proven_eprintln("stdout is not writable");
}
```

### 5.1. Formatting a type of your own

`PROVEN_ARG` is built on `_Generic`, and `_Generic` can only dispatch on types it was
told about at compile time. It cannot be told about yours. So the formatter's argument
set - integers, floats, strings, pointers, datetimes - was a **closed** one: a `ex_rect_t`,
a `uuid_t`, a `vec3_t` could not be passed to `{}` at all.

The two ways around it were both bad. Pre-format the value into a scratch string and
pass *that*: an allocation and a copy for every value, in the logging path, which is the
one path that must keep working when allocation is exactly what has failed. Or print the
fields one at a time and give up on ever aligning the column.

`PROVEN_ARG_OF(&obj, render)` is the door:

```c
proven_err_t render(proven_fmt_sink_t out, const void *obj);
```

Three things follow from the shape of that signature:

- **The renderer gets a sink, not a buffer.** It does not need to know how much room
  there is, and it cannot overflow anything. It emits with `proven_fmt_put`.
- **It composes.** The renderer may call the formatter again - into a stack buffer,
  with no allocator - and hand the result to the sink. A type whose fields are
  themselves user types nests naturally.
- **Width, fill and alignment work.** The formatter runs the renderer **twice**: once
  against a counting sink to learn how wide the output is, then once for real, with the
  padding applied around it. This is why `{:>10}` lines up a column of your type exactly
  as it lines up a column of ints - and it is why the renderer must be **deterministic**
  and must not mutate `obj`. If the two passes disagree, the formatter returns
  `PROVEN_ERR_INVALID_ARG` rather than emit a field of the wrong width into an aligned
  column and let you find out later.

What the formatter will **not** do is guess. `{:x}` on a rectangle, `{:.2}` on a UUID,
`{:+}` on a matrix - the library has no idea what those would mean for your type, and
so it refuses them with `PROVEN_ERR_INVALID_FORMAT`. Inventing a plausible answer and
reporting success is how a formatter starts lying; a type letter you did not ask for is
not better than an error.

Compiled and run by the test suite:

<!-- example: manual/examples/en/ex_08_fmt_custom.c -->
```c
/*
 * Formatting a type the library has never heard of.
 *
 * `PROVEN_ARG` is built on `_Generic`, which can only dispatch on types it was told
 * about - and it cannot be told about yours. So before `PROVEN_ARG_OF` existed, a
 * `ex_rect_t` simply could not be printed. You either pre-formatted it into a scratch
 * string and passed that (an allocation and a copy per value, in the logging path,
 * which is the one path that must not allocate), or you printed the fields one at a
 * time and gave up on ever aligning the column.
 *
 * A renderer receives a *sink*, not a buffer. That is what makes it compose: it can
 * call the formatter again, and its output is just bytes going somewhere. And because
 * the formatter measures the renderer's output before emitting it - by running it once
 * against a counting sink - width, fill and alignment work on a user type exactly as
 * they do on an int.
 */

typedef struct { int w, h; } ex_rect_t;

static proven_err_t render_rect(proven_fmt_sink_t out, const void *obj) {
    const ex_rect_t *r = (const ex_rect_t *)obj;

    /* Compose: the formatter, into a stack buffer, no allocator anywhere. */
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

    /* Just like any other argument. */
    proven_fmt_result_t r = proven_u8str_append_fmt(&line, "mode={}", PROVEN_ARG_OF(&a, render_rect));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "a user type should format");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&line), PROVEN_LIT("mode=1920x1080")),
                    "the renderer's bytes should be what came out");

    /* And it aligns, which is the whole reason the formatter measures it first: a
     * column of user-defined values lines up like a column of anything else. */
    (void)proven_u8str_reset(&line);
    r = proven_u8str_append_fmt(&line, "[{:>10}]\n[{:>10}]",
                                PROVEN_ARG_OF(&a, render_rect),
                                PROVEN_ARG_OF(&b, render_rect));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "two user types should format");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&line),
                                         PROVEN_LIT("[ 1920x1080]\n[   640x480]")),
                    "both rows should be right-aligned to the same width");

    /* A spec the library cannot interpret for your type is refused, not guessed at.
     * `{:x}` on a rectangle has no meaning, and answering it with something plausible
     * while reporting success is how a formatter starts lying to you. */
    (void)proven_u8str_reset(&line);
    r = proven_u8str_append_fmt(&line, "{:x}", PROVEN_ARG_OF(&a, render_rect));
    EXAMPLE_REQUIRE(r.err == PROVEN_ERR_INVALID_FORMAT,
                    "a type letter on a user type should be an error");

    return EXAMPLE_OK();
}
```

## 6. Console print helpers

### What `proven_println` is, and what it costs

`proven_println("{}", PROVEN_ARG(x))` is the shortest way to get text out of a program, and it is
the right tool for a diagnostic, a one-off tool, or a program whose output is a few lines.

It is the wrong tool for a loop, and the reason is worth stating because it is invisible at the
call site: **each call is its own write syscall.** Ten thousand `proven_println` calls are ten
thousand syscalls, which is roughly two orders of magnitude more expensive than the formatting
itself. `printf` hides this behind a buffer that libc flushes for you; this library does not
buffer behind your back, because a buffer you did not ask for is a buffer that surprises you at
exit, on a crash, or when two writers interleave.

**One allocation caveat.** The line is formatted into a 512-byte stack buffer, so a typical line
costs zero allocations. A line that does *not* fit falls back to the global heap for that call
rather than being refused - refusing to print something because it is long would be worse. This is
the one place in the library where a call with no allocator parameter can still allocate, and it is
bounded to the over-long case. If you need the guarantee that nothing allocates, format into your
own buffer and write that.

When output volume matters, take a buffered writer from `proven_sysio_stdout_buffered` and format
into that - same argument rules, one syscall per flush instead of one per line.
[Chapter 5](manual-05-hosted-services.md) covers the stream layer; this section is short because
that is where the I/O API is documented.

Wrong - reaching for the scanning argument constructor when printing:

```text
proven_println("{}", PROVEN_SCAN_ARG(&x));   /* wrong: that builds a scan destination */
```

The important point for formatter users is that the console helpers share the same argument rules as the string append APIs.

Common mistakes:

- using `PROVEN_SCAN_ARG` with `proven_println`
- assuming `PROVEN_LIT` is needed for every format string
- forgetting that output functions can still fail

## 7. Scanner data model

The scanner is a cursor over bytes you already have. It does not own the text, it
does not copy it, and it does not read from anywhere - `proven_scan_t` is a view
plus an offset, and that is the whole of it.

```text
typedef struct {
    proven_u8str_view_t view;    /* the bytes being read; not owned */
    proven_size_t       cursor;  /* how far in we are */
} proven_scan_t;
```

Two consequences worth stating, because they are what make this different from
`scanf`:

- **The scanner never allocates and never writes into your input.** A scanned word
  comes back as a `proven_u8str_view_t` pointing *into* the original bytes. It is
  valid exactly as long as those bytes are, and no longer. If it must outlive them,
  copy it with `proven_u8str_create_from_view()`.
- **The cursor is yours.** It is a plain field. You may save it, restore it, or step
  it by hand (section 12 does exactly that after `proven_scan_skip_until`). Nothing in the
  scanner is hidden from you, so nothing has to be undone for you.

`proven_scan_init()` normalizes a malformed view (`size > 0` with a null pointer) to
an empty one rather than trusting it, so a scanner built from garbage reads as
end-of-input instead of dereferencing.

Each primitive returns a result struct pairing the value with the error that guards
it: `proven_result_i64_t`, `proven_result_u64_t`, `proven_result_f64_t`,
`proven_result_u8str_view_t`. **The value is meaningless unless the error is
`PROVEN_OK`** - the scanner does not use a sentinel value to mean failure, because
every sentinel is also a legitimate input.

## 8. Scanner primitive APIs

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

The value-returning ones are `[[nodiscard]]`: a scan whose result you throw away is
a scan you did not need to make.

### Shared behaviour

- **Leading whitespace is skipped** by every value scanner. You do not need to call
  `proven_scan_skip_whitespace()` first; it exists for when you want to position the
  cursor yourself.
- **Scanning stops at the first byte that cannot belong to the value.** `"12abc"`
  yields `12` and leaves the cursor on the `a`. That is not an error - the scanner
  answered the question you asked and left the rest for whoever asks next.
- **On failure the cursor is restored**, so a failed scan is a non-event: you can
  turn around and parse the same position as something else. section 12 does this.

### The integer scanners

| Input | `proven_scan_i64` | Why |
|---|---|---|
| `"42"`, `"+42"`, `"-42"` | `OK` - 42, 42, -42 | a sign is part of the number |
| `"9223372036854775808"` | `PROVEN_ERR_OVERFLOW` | one past `INT64_MAX`; it does **not** wrap |
| `"abc"`, `""` | `PROVEN_ERR_INVALID_ARG` | there is no number here |
| `"0x10"` | `OK` - **0**, cursor at 1 | **decimal only**: a zero, followed by text |

That last row is the one that surprises people. `proven_scan_i64` and
`proven_scan_u64` read decimal: no octal, no base prefix. `0x10` is the integer zero,
and `x10` is still in the input.

Hexadecimal is a separate, explicit request. `proven_scan_u64_hex` reads hex digits in
either case, with an optional `0x` taken only when a digit follows it (as `strtoul` takes
it, so `"0xg"` is zero followed by `"xg"`); `proven_scan_i64_hex` adds a sign. In a format
string, `{:x}` (or `{:X}`) reads any integer argument the same way - the formatter's spec
for writing hex, read backwards. Overflow, cursor restore and the stream signal behave as
for decimal.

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

`proven_scan_u64` means unsigned: `"-1"` is `PROVEN_ERR_INVALID_ARG`, not a wrap to
`18446744073709551615`. A scanner that quietly turns a negative number into a huge
positive one is how a bounds check gets defeated.

### The float scanner

`proven_scan_f64` routes through the same correctly-rounded decimal engine as the
rest of the library: round-to-nearest, ties-to-even, no `long double` anywhere. It
accepts `nan` and `inf`.

Its two boundary behaviours are **deliberately asymmetric**, and the asymmetry is
the point:

- `"1e309"` gives `PROVEN_ERR_OVERFLOW`. There is no correct finite answer, so it
  refuses rather than handing you an infinity you did not ask for.
- `"1e-400"` gives `PROVEN_OK` and `0.0`, with the sign preserved. Underflow to zero
  *is* the correctly rounded answer. Reporting it as an error would mean reporting
  correct arithmetic as a failure.

### Words and navigation

`proven_scan_str` returns the next whitespace-delimited run as a view into the
input. Nothing left but whitespace is `PROVEN_ERR_INVALID_ARG`.

On a **complete view**, "the input ran out" and "the input is wrong" are the same fact -
there is no more input, so a number cut off at the end really is malformed. Over a
**stream** they are opposite facts, and the difference decides whether you wait or report
an error. The scanner sets `proven_scan_t::needs_more` when the parse ran off the end of
what it had, and the buffered scanner uses exactly that to refill and retry: a pipe that
delivers `-` and then, a moment later, `12` scans as `-12`. Before, it was a malformed
number. A wrong byte that is actually *present* - a letter where a digit belongs - is
still an error, and no amount of further input will change that; the scanner does not wait
for it.

`proven_scan_skip_until(scan, target)` moves the cursor **to** the target, not past
it - you decide how much of it to consume. If the target is not there the result is
`PROVEN_ERR_NOT_FOUND` **and the cursor does not move**: the scanner does not consume
input it failed to navigate.

`proven_scan_skip_until_number` stops at the first digit, or at a sign immediately
followed by a digit. If there is no number it runs the cursor to the end of the
input - so check `scan.cursor < scan.view.size` before assuming there is something
to read.

## 9. Scan argument model

A scan argument is a **typed pointer to your destination**, selected by the compiler:

```text
PROVEN_SCAN_ARG(&x)     /* _Generic on the pointer type */
```

This is where the scanner differs most sharply from `scanf`. There is no format
letter to get wrong, because there is no format letter at all. `%d` against a `long`,
or `%s` against a buffer that is too small, are not mistakes available here: the
destination's type *is* the specification, and a mismatch is a compile error rather
than a corrupted stack.

Supported destinations: `short`, `unsigned short`, `int`, `unsigned int`, `long`,
`unsigned long`, `long long`, `unsigned long long`, `double`, and
`proven_u8str_view_t`.

`PROVEN_SCAN_ARG_LONG(&x)` and `PROVEN_SCAN_ARG_ULONG(&x)` exist for callers who want
to be explicit at the call site; `PROVEN_SCAN_ARG` already handles `long*` and
`unsigned long*`.

**Narrow destinations are range-checked.** Scanning `"70000"` into a `short` is
`PROVEN_ERR_OVERFLOW`, not a truncated `4464`. The value is parsed at 64 bits and
checked against the destination's range before anything is stored.

The `proven_scan_arg_*` constructors are public if you need to build an argument
array by hand, but the macros are what callers use.

## 10. Structural scan grammar

### Why parsing with a format string is more dangerous than printing with one

Formatting with a bad format string produces wrong output. **Parsing with one corrupts memory**,
because the format decides what to write through the pointers you passed. `sscanf("%d", &c)` where
`c` is a `char` writes four bytes into a one-byte object, and nothing in the call says so.

That asymmetry shapes this section. The structural scan uses the same `{}` grammar as the
formatter, but the destination type comes from `PROVEN_SCAN_ARG(&x)` - the same `_Generic`
dispatch, so the width written is the width of the object, and a value too large for it is
`PROVEN_ERR_OVERFLOW` rather than three neighbouring bytes.

The one property to internalise before using it: **the structural scan is not transactional across
placeholders.** If the third `{}` fails, the first two destinations have already been written. That
is a deliberate trade - buffering every destination until the whole line parsed would need
allocation, and this scanner allocates nothing - but it means a failed `proven_scan_fmt` leaves
your variables in a partly-updated state. Either treat them as garbage on failure, or scan into
locals and copy out only on success. section 11.1 shows both patterns.

Literals in the pattern are the other half of the grammar and the part people underuse: anything
that is not a placeholder must match the input exactly, so `"{}:{}"` on `"12-34"` fails at the
literal rather than quietly returning one field.

The scan format string is the formatter's, read backwards:

- a placeholder consumes one argument, in order;
- anything else is a **literal that must match the input exactly**.

Two kinds of spec exist on the scanning side: `{:x}` (or `{:X}`) reads an integer argument
as hexadecimal (section 8), and scanf's float letters `{:f}`, `{:e}`, `{:E}`, `{:g}`, `{:G}`
read a double as `{}` does - any spelling the formatter writes, `inf` and `nan` included.
Each on another kind of argument is `PROVEN_ERR_INVALID_FORMAT`, as in the formatter. Width, fill and alignment are
formatting concerns; the scanner reads what is there.

Whitespace in the format is not special. The value scanners skip leading whitespace
themselves, so a format with a space between two placeholders and one without parse
`"7 8"` identically - the space in the format matches the space in the input, and had
it not been there, the second scanner would have skipped it anyway.

The number of placeholders must equal the number of arguments. Too few values in the
input is an error; **too many is not** (section 11.1).

## 11. Scan formatting APIs

```text
proven_scan_fmt(view, fmt, ...)            /* scan a view from the beginning */
proven_scan_fmt_cursor(&scan, fmt, ...)    /* continue from an existing cursor */
proven_err_t proven_scan_fmt_internal(...) /* what the macros expand to */
```

Use `proven_scan_fmt` for a self-contained line. Use `proven_scan_fmt_cursor` when
the scan is one step in a longer walk over the same input: it advances the cursor you
own, so it mixes freely with the primitives of section 8.

### 11.1. Scan error code guide and recovery

| Code | What actually happened | What to do |
|---|---|---|
| `PROVEN_OK` | Every placeholder was filled and every literal matched. | Publish the values. |
| `PROVEN_ERR_INVALID_ARG` | The input is not the shape you asked for - a placeholder had no value to read, or the input ran out. | The line does not match. Report it; do not retry the same shape. |
| `PROVEN_ERR_NEED_MORE` | **Buffered scanner only.** The token is cut in half by the read boundary: the rest of it has not arrived yet. You will not normally see this - `proven_sysio_scanner_scan` refills and retries for you - it is what the scanner says to itself. | Nothing. It is handled. |
| `PROVEN_ERR_NOT_FOUND` | A **literal** in the format did not match. | The line has a different shape than expected. Try another format, from a saved cursor. |
| `PROVEN_ERR_OVERFLOW` | A number was well-formed but does not fit the destination. | The input may be valid and your destination too narrow, or the input may be hostile. Those are very different situations - tell them apart before widening the type. |
| `PROVEN_ERR_INVALID_FORMAT` | The format string itself is malformed. | A bug in your code, not in the input. |

**The structural scanner is not transactional, and this is the one that bites.**

When a literal fails to match, the placeholders *before* the mismatch have already
been written through. The call returns `PROVEN_ERR_NOT_FOUND` and your destination
holds a value anyway - `id` below is 7, from a call that failed:

```text
int id = -1;
double ratio = -1.0;
proven_err_t err = proven_scan_fmt(line, "id={} XXX={}",
                                   PROVEN_SCAN_ARG(&id), PROVEN_SCAN_ARG(&ratio));
/* err == PROVEN_ERR_NOT_FOUND, and id == 7: it was written before the failure. */
```

So: **on failure, treat every destination as clobbered.** If you need all-or-nothing,
scan into locals and publish them only once the call has succeeded - the worked
example in section 12 shows the shape. Alternatively, save `scan.cursor` before the call and
restore it afterwards. The cursor is a plain field, and that is deliberate.

**Trailing input is not an error.** Scanning one placeholder against `"7 8"` succeeds
with the value 7 and leaves `8` unconsumed. The scanner matched what you asked for and
stopped; it does not police what you did not ask about. If the whole line must be
consumed, check the cursor yourself:

```text
if (scan.cursor != scan.view.size) { /* there is unparsed input left */ }
```

## 12. Examples and misuse cases

### Worked example: formatting a line and scanning it back

Compiled and run by the test suite. It formats into a stack-borrowed string (atomic on
overflow) and into an allocator-backed one (grows), uses a bounded argument for
untrusted bytes, and then parses the line back - with the float round-tripping exactly.

<!-- example: manual/examples/en/ex_08_fmt_scan.c -->
```c
/*
 * Formatting and scanning are the two halves of the same idea: `{}` renders typed
 * values into text, and the scanner reads text back into typed destinations. Both
 * are type-checked at the call site (_Generic picks the constructor), so there is
 * no format-string/argument mismatch to get wrong at runtime.
 *
 * The choice that matters is *where the bytes go*:
 *
 *   append_fmt       - fixed capacity, atomic. Too long? Nothing is written and
 *                      you get PROVEN_ERR_OUT_OF_BOUNDS. No allocator involved,
 *                      so it works on a stack buffer.
 *   append_fmt_grow  - allocator-backed. Grows to fit; on allocation failure the
 *                      string is left exactly as it was.
 */

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* --- fixed capacity: no allocator, no allocation ------------------------ */
    /* borrow wraps caller memory, so this string lives entirely on the stack. `cap`
     * includes the NUL, so 32 bytes hold 31 of content. Nothing to destroy. */
    proven_byte_t stack_buf[32];
    proven_u8str_t fixed = proven_u8str_borrow(stack_buf, sizeof stack_buf);

    proven_fmt_result_t r = proven_u8str_append_fmt(&fixed, "port={}", PROVEN_ARG(8080));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "a short line should fit in 32 bytes");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&fixed), PROVEN_LIT("port=8080")),
                    "the fixed-capacity append should have rendered the port");

    /* Atomic means atomic: an append that does not fit changes nothing. The string
     * is still valid and still holds what it held before - no truncated tail to
     * clean up. (Use append_fmt_trunc if a truncated tail is what you want.) */
    proven_fmt_result_t too_long = proven_u8str_append_fmt(
        &fixed, " and a great deal more text than will ever fit here {}", PROVEN_ARG(1));
    EXAMPLE_REQUIRE(too_long.err == PROVEN_ERR_OUT_OF_BOUNDS, "the overlong append must fail");
    EXAMPLE_REQUIRE(too_long.required > too_long.written, "it reports what it would have needed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&fixed), PROVEN_LIT("port=8080")),
                    "a failed atomic append must leave the string untouched");

    /* --- specs: fill, align, width, hex ------------------------------------- */
    proven_result_u8str_t created = proven_u8str_create(alloc, 8);   /* deliberately small */
    EXAMPLE_REQUIRE(proven_is_ok(created.err), "creating the output string should succeed");
    if (!proven_is_ok(created.err)) return 1;
    proven_u8str_t out = created.value;

    /* grow reallocates as needed, so the initial capacity is a hint, not a limit.
     * `{:0>4}` = fill '0', align right, width 4. `{:x}` = lowercase hex, no 0x. */
    r = proven_u8str_append_fmt_grow(alloc, &out, "id={:0>4} tag={:*^9} addr=0x{:x}",
                                     PROVEN_ARG(7),
                                     PROVEN_ARG(PROVEN_LIT("ok")),
                                     PROVEN_ARG(48879));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "the growing append should succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out),
                                         PROVEN_LIT("id=0007 tag=***ok**** addr=0xbeef")),
                    "fill/align/width/hex should render exactly this");
    printf("%s\n", proven_u8str_as_cstr(&out));

    /* --- untrusted text is bounded, never trusted to be NUL-terminated ------ */
    /* PROVEN_ARG on a char* means "walk it until a NUL turns up" - fine for a
     * literal, a buffer-overread for anything that came off a socket. This buffer
     * has no NUL at all; PROVEN_ARG_CSTR_N stops at the length instead, so it reads
     * only what actually exists. Use it for anything you did not create yourself. */
    const char untrusted[4] = {'a', 'b', 'c', 'd'};   /* no terminator, on purpose */
    EXAMPLE_REQUIRE(proven_is_ok(proven_u8str_reset(&out)), "reset should keep the buffer");
    r = proven_u8str_append_fmt_grow(alloc, &out, "payload={}",
                                     PROVEN_ARG_CSTR_N(untrusted, sizeof untrusted));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "the bounded append should succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out), PROVEN_LIT("payload=abcd")),
                    "the bounded argument should render its whole 4 bytes and stop");

    /* --- format a record, then scan it back --------------------------------- */
    proven_i64 sensor_id = 42;
    double reading = 3.14159;

    EXAMPLE_REQUIRE(proven_is_ok(proven_u8str_reset(&out)), "reset should keep the buffer");
    r = proven_u8str_append_fmt_grow(alloc, &out, "{} {} {}",
                                     PROVEN_ARG(sensor_id),
                                     PROVEN_ARG(PROVEN_LIT("boiler")),
                                     PROVEN_ARG(reading));
    EXAMPLE_REQUIRE(PROVEN_FMT_IS_OK(r), "formatting the record should succeed");
    printf("record: %s\n", proven_u8str_as_cstr(&out));

    /* One scanner over one view. Each call advances the cursor past what it
     * consumed, so the calls compose left to right - and each one can fail
     * independently, which is the difference between a parser and a guess. */
    proven_scan_t sc = proven_scan_init(proven_u8str_as_view(&out));

    proven_result_i64_t id = proven_scan_i64(&sc);
    EXAMPLE_REQUIRE(proven_is_ok(id.err), "the first field should parse as an integer");
    EXAMPLE_REQUIRE(id.val == sensor_id, "the integer should round-trip");

    /* scan_str returns a view *into the scanned string* - it copies nothing and
     * owns nothing, so it is only valid while `out` is. */
    proven_result_u8str_view_t name = proven_scan_str(&sc);
    EXAMPLE_REQUIRE(proven_is_ok(name.err), "the second field should parse as a word");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(name.val, PROVEN_LIT("boiler")), "the name should round-trip");

    proven_result_f64_t temp = proven_scan_f64(&sc);
    EXAMPLE_REQUIRE(proven_is_ok(temp.err), "the third field should parse as a float");

    /* Exactly equal, not approximately: the scanner is correctly rounded, so it
     * returns the nearest double to the text - and the text the formatter produced
     * (six fractional digits) names this value unambiguously. Bit-for-bit, this is
     * the same double we started with. For a value that needs more than six
     * fractional digits, format it with the shortest policy
     * (proven_float_format_options_shortest) and the same round-trip holds. */
    EXAMPLE_REQUIRE(temp.val == reading, "the float must round-trip exactly, not approximately");

    /* The input is fully consumed: nothing was silently left on the table. */
    proven_result_i64_t extra = proven_scan_i64(&sc);
    EXAMPLE_REQUIRE(!proven_is_ok(extra.err), "there should be nothing left to scan");

    proven_u8str_destroy(alloc, &out);
    return EXAMPLE_OK();
}
```

### Worked example: the scanner's error codes, and recovering from them

Compiled and run by the test suite. Every code in the table above is provoked on
purpose here, including the non-transactional failure - because a contract you have
only read is a contract you have not learned.

<!-- example: manual/examples/en/ex_08_scan_recovery.c -->
```c
/*
 * The scanner's error codes, and how to recover from them.
 *
 * The scanner is not scanf. It never writes through a pointer it was not given,
 * it never guesses a width, and it tells you which of several different things
 * went wrong. That last part only helps if you know what the codes mean - so
 * this program provokes each one on purpose.
 */

static proven_u8str_view_t v(const char *s) {
    return proven_u8str_view_from_cstr(s);
}

int main(void) {
    /* --- the primitives restore the cursor when they fail ----------------- */
    /* A failed scan is a non-event: the cursor is where it was, so you can try
     * to parse the same position as something else. */
    {
        proven_scan_t sc = proven_scan_init(v("abc"));
        proven_result_i64_t n = proven_scan_i64(&sc);
        EXAMPLE_REQUIRE(n.err == PROVEN_ERR_INVALID_ARG, "'abc' is not an integer");
        EXAMPLE_REQUIRE(sc.cursor == 0, "a failed integer scan leaves the cursor alone");

        /* So the same position can be read as a word instead. */
        proven_result_u8str_view_t w = proven_scan_str(&sc);
        EXAMPLE_REQUIRE(proven_is_ok(w.err) && proven_u8str_view_eq(w.val, PROVEN_LIT("abc")),
                        "the same bytes parse fine as a word");
    }

    /* --- a number that does not fit is OVERFLOW, not a wrapped value ------ */
    {
        proven_scan_t sc = proven_scan_init(v("9223372036854775808"));   /* INT64_MAX + 1 */
        proven_result_i64_t n = proven_scan_i64(&sc);
        EXAMPLE_REQUIRE(n.err == PROVEN_ERR_OVERFLOW, "one past INT64_MAX must not wrap");
        EXAMPLE_REQUIRE(sc.cursor == 0, "the cursor is restored on overflow too");
    }

    /* --- but a float that underflows is NOT an error ---------------------- */
    /* Too large is OVERFLOW; too small is zero, with the sign kept. That
     * asymmetry is deliberate - underflow to zero is the correctly rounded
     * answer, while overflow has no correct finite answer at all. */
    {
        proven_scan_t big = proven_scan_init(v("1e309"));
        proven_result_f64_t b = proven_scan_f64(&big);
        EXAMPLE_REQUIRE(b.err == PROVEN_ERR_OVERFLOW, "1e309 does not fit a double");

        proven_scan_t tiny = proven_scan_init(v("-1e-400"));
        proven_result_f64_t t = proven_scan_f64(&tiny);
        EXAMPLE_REQUIRE(proven_is_ok(t.err), "1e-400 underflows, which is not an error");
        EXAMPLE_REQUIRE(t.val == 0.0, "it rounds to zero");
    }

    /* --- the integer scanners are decimal only ---------------------------- */
    /* "0x10" is not sixteen. It is a zero, followed by text the scanner has not
     * been asked to look at. This surprises people, so it is worth knowing. */
    {
        proven_scan_t sc = proven_scan_init(v("0x10"));
        proven_result_i64_t n = proven_scan_i64(&sc);
        EXAMPLE_REQUIRE(proven_is_ok(n.err) && n.val == 0, "0x10 scans as the integer 0");
        EXAMPLE_REQUIRE(sc.cursor == 1, "and the cursor stops before the 'x'");
    }

    /* --- scanning stops at the first byte that cannot belong to the value -- */
    {
        proven_scan_t sc = proven_scan_init(v("12abc"));
        proven_result_i64_t n = proven_scan_i64(&sc);
        EXAMPLE_REQUIRE(proven_is_ok(n.err) && n.val == 12, "12abc yields 12");
        EXAMPLE_REQUIRE(sc.cursor == 2, "and leaves 'abc' for whoever asks next");
    }

    /* --- unsigned means unsigned ------------------------------------------ */
    {
        proven_scan_t sc = proven_scan_init(v("-1"));
        proven_result_u64_t n = proven_scan_u64(&sc);
        EXAMPLE_REQUIRE(n.err == PROVEN_ERR_INVALID_ARG,
                        "-1 is rejected rather than wrapping to a huge unsigned value");
    }

    /* --- navigating to a value: skip_until ------------------------------- */
    /* skip_until leaves the cursor ON the target, not past it, so you decide
     * how much of it to consume. */
    {
        proven_scan_t sc = proven_scan_init(v("port=8080"));
        proven_err_t err = proven_scan_skip_until(&sc, PROVEN_LIT("="));
        EXAMPLE_REQUIRE(proven_is_ok(err), "the '=' is there");
        EXAMPLE_REQUIRE(sc.cursor == 4, "the cursor sits on the '=' itself");

        ++sc.cursor;                                  /* step over it */
        proven_result_i64_t port = proven_scan_i64(&sc);
        EXAMPLE_REQUIRE(proven_is_ok(port.err) && port.val == 8080, "the port parses");

        /* Not finding it is NOT_FOUND, and the cursor does not move - the
         * scanner does not consume the input it failed to navigate. */
        proven_scan_t sc2 = proven_scan_init(v("port=8080"));
        proven_err_t missing = proven_scan_skip_until(&sc2, PROVEN_LIT("#"));
        EXAMPLE_REQUIRE(missing == PROVEN_ERR_NOT_FOUND, "there is no '#'");
        EXAMPLE_REQUIRE(sc2.cursor == 0, "and the cursor stayed put");
    }

    /* --- the structural scanner ------------------------------------------- */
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

    /* --- the structural scanner is NOT transactional ---------------------- */
    /*
     * This is the one that bites. When a literal fails to match, the scan
     * returns an error - but the placeholders BEFORE the mismatch have already
     * been written through. `id` is 7 even though the call failed.
     *
     * So: on failure, treat every destination as clobbered. If you need
     * all-or-nothing, scan into locals and only publish them once the call
     * succeeded, which is what the code below does.
     */
    {
        int id = -1;
        double ratio = -1.0;
        proven_err_t err = proven_scan_fmt(v("id=7 ratio=0.5"),
                                           "id={} XXX={}",       /* the literal is wrong */
                                           PROVEN_SCAN_ARG(&id),
                                           PROVEN_SCAN_ARG(&ratio));
        EXAMPLE_REQUIRE(err == PROVEN_ERR_NOT_FOUND, "the literal 'XXX=' is not in the input");
        EXAMPLE_REQUIRE(id == 7, "and yet id was already written: the scan is not atomic");

        /* The safe shape: scan into locals, publish on success. */
        int good_id = 0;
        double good_ratio = 0.0;
        int published_id = -1;
        proven_err_t ok = proven_scan_fmt(v("id=7 ratio=0.5"), "id={} ratio={}",
                                          PROVEN_SCAN_ARG(&good_id), PROVEN_SCAN_ARG(&good_ratio));
        if (proven_is_ok(ok)) published_id = good_id;
        EXAMPLE_REQUIRE(published_id == 7, "publish only what a successful scan produced");
    }

    /* --- running out of input, and having input left over ------------------ */
    {
        int a = 0, b = 0;
        proven_err_t short_input = proven_scan_fmt(v("5"), "{} {}",
                                                   PROVEN_SCAN_ARG(&a), PROVEN_SCAN_ARG(&b));
        EXAMPLE_REQUIRE(!proven_is_ok(short_input), "two placeholders, one value: that fails");

        /* Trailing input is NOT an error. The scanner matched what you asked for
         * and stopped; it does not police what you did not ask about. If the
         * whole line must be consumed, check that yourself. */
        int only = 0;
        proven_scan_t sc = proven_scan_init(v("7 8"));
        proven_err_t err = proven_scan_fmt_cursor(&sc, "{}", PROVEN_SCAN_ARG(&only));
        EXAMPLE_REQUIRE(proven_is_ok(err) && only == 7, "the first value scans");
        EXAMPLE_REQUIRE(sc.cursor < sc.view.size, "and '8' is still sitting there, unconsumed");
    }

    /* --- narrow destinations are range-checked ---------------------------- */
    {
        short small = 0;
        proven_err_t err = proven_scan_fmt(v("70000"), "{}", PROVEN_SCAN_ARG(&small));
        EXAMPLE_REQUIRE(err == PROVEN_ERR_OVERFLOW,
                        "70000 does not fit a short, and the scanner says so rather than truncating");
    }

    return EXAMPLE_OK();
}
```

### Misuse: assuming `0x10` is sixteen

It is zero. The decimal scanners are decimal only, and `x10` is still in the input. If
the input is hex, say so: `proven_scan_u64_hex`, or `{:x}` in the format.

### Misuse: treating trailing input as an error

It is not one. One placeholder against `"7 8"` succeeds. Check the cursor if you care.

### Misuse: trusting destinations after a failed scan

They are clobbered. See section 11.1.

### Misuse: keeping a scanned word after its input is gone

`proven_scan_str` returns a **view into the input**, not a copy. When the buffer goes,
so does the word. Copy it with `proven_u8str_create_from_view()` if it has to outlive
the bytes it came from.

## 13. Freestanding and build-mode notes

### Why float is the one thing that gets compiled out

Everything in this chapter is portable computation except one part, and that part is unusually
expensive.

Formatting a `double` correctly - so that the shortest decimal that round-trips is what you get, on
every input including subnormals - needs big-integer arithmetic and lookup tables. It is the
largest single piece of code in the formatter, and most firmware never prints a `double` at all. So
the freestanding profile sets `PROVEN_FMT_NO_FLOAT` and drops it, and a build for a microcontroller
does not carry kilobytes of decimal-conversion tables it will never call.

This is a build-time decision rather than a run-time one on purpose: the code is *absent*, not
merely unreachable, so the linker cannot be talked into keeping it. section 8a of the
[freestanding guide](manual-freestanding.md) covers the related knob - the big-integer capacity - for
builds that do want floats on a small target.

The scanner is core: it does no I/O, allocates nothing, and touches no platform layer,
so it is available in a freestanding build exactly as it is in a hosted one.

The one build-mode dependency is float. The freestanding build sets
`PROVEN_FMT_NO_FLOAT` (which compiles out the float *formatter*) along with
`PROVEN_NO_U16STR`. `proven_scan_f64` pulls in the decimal parsing engine
(`float_parse.c` and `float_decimal.c`), which is integer-only - no `long double`, no
libm, no soft-float helper calls - but it is not free in code size. On a target where
that matters and you do not need to read floats, simply do not call it: nothing else
in the scanner references the float path.

`proven_sysio_scanner_*` (Chapter 5) is a **different** thing: a buffered scanner over
a file, hosted-only, because it does I/O. The scanner described in this chapter reads
bytes you already have.

### Worked example: wider numbers, loose text, and floating point

The examples above scan rigid formats into `proven_i32`. Three things come up as
soon as the input is real, and this example covers them together.

**The destination type is the contract.** `proven_scan_arg_i64()`,
`proven_scan_arg_u32()` and `proven_scan_arg_u64()` name the type the value is
written into, and the scanner reports an overflow rather than wrapping. A byte
count that needs more than 32 bits, and a value that must never be negative, are
the two cases where the wrong destination type is a bug nobody notices until the
numbers get big. The generic `PROVEN_SCAN_ARG()` macro chooses these from the
pointer you hand it; the named forms are what it chooses, written out.

**Not every input is a rigid format.** `proven_scan_skip_whitespace()` advances
past spaces, tabs and newlines, and `proven_scan_skip_until_number()` runs the
cursor forward to the next digit - or to a sign immediately followed by one, so
a negative number keeps its sign. Neither can fail: "there was nothing to skip"
is not an error, and at the end of the input the cursor stops instead of running
off.

**Floating point has a locale problem, and this library does not have it.**
`strtod()` reads `"3,5"` as `3.5` under one locale and as `3` under another, so
the same program disagrees with itself across machines.
`proven_parse_double_ascii()` is locale-free by construction: a comma is never a
decimal point. It reports how many bytes the number used, so a caller can carry
on from there, and it reports unparsable text as an error rather than as a `0`
that cannot be told from a real one. `proven_parse_f64_ascii()` is the same
function under its earlier name, kept so existing call sites still read correctly.

On the way out, `proven_arg_f64()` is how a floating-point value enters the
formatter - both `float` and `double` go through it, so what a program prints
does not depend on the width of the variable it was kept in. When the exact
spelling matters, `proven_float_format_f32_policy()` and its `f64` sibling take
the policy and options explicitly. Shortest mode asks for the fewest digits that
read back as exactly this value, which is what a serialiser wants: an exact round
trip without printing seventeen digits for numbers that do not need them.

<!-- example: manual/examples/en/ex_08_numbers.c -->
```c
#include <string.h>

/*
 * Reading numbers out of text, and writing them back.
 *
 * The text here is the sort a program actually meets: a log line with mixed
 * widths and signs, and a measurements file where the interesting number is
 * buried in prose. That means three jobs the earlier chapter-8 examples do not
 * cover:
 *
 *   - Scanning into types WIDER than int, and into unsigned ones, where the
 *     destination type is the whole question - a byte count that does not fit in
 *     32 bits is the classic overflow nobody notices until the file is 5 GB.
 *   - Positioning the cursor by hand - skipping whitespace, or skipping ahead to
 *     wherever the next number starts - when the input is not a rigid format.
 *   - Converting a decimal string to a double and back, exactly, without going
 *     through the C library's locale-dependent conversions.
 *
 * The float part matters more than it sounds. strtod reads "3,5" as 3.5 in one
 * locale and as 3 in another, and the same program then disagrees with itself
 * across machines. The parser used here is locale-free by construction: a comma
 * is never a decimal point, whatever the environment says.
 */

int main(void) {
    /* --- 1. scanning into the type the value needs ------------------------ */

    /* A log line: a request id that needs 64 bits, a byte count that is never
     * negative and can exceed 4 GB, a small status code, and a negative offset. */
    proven_scan_t scan = proven_scan_init(
        PROVEN_LIT("id=9007199254740993 bytes=5368709120 status=404 delta=-17"));

    proven_i64 id = 0;
    proven_u64 bytes = 0;
    proven_u32 status = 0;
    proven_i32 delta = 0;

    /* Each argument constructor names the destination type, so the scanner
     * writes the right width and reports an overflow instead of wrapping. The
     * generic PROVEN_SCAN_ARG() macro picks these for you from the pointer's
     * type; the named forms are what it picks, and what you write when you want
     * the choice visible. */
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

    /* The destination type is a contract, not a hint. A negative number has no
     * unsigned representation, and the scanner refuses rather than wrapping it
     * to something enormous. */
    proven_scan_t neg = proven_scan_init(PROVEN_LIT("-17"));
    proven_u32 nowhere = 12345;
    err = proven_scan_fmt_cursor(&neg, "{}", proven_scan_arg_u32(&nowhere));
    EXAMPLE_REQUIRE(err != PROVEN_OK, "a negative value cannot be scanned into an unsigned destination");
    EXAMPLE_REQUIRE(nowhere == 12345, "and the destination is left as it was");

    /* --- 2. moving the cursor when the input is not rigid ----------------- */

    /* Free-form text: the numbers matter, the words between them do not. */
    proven_scan_t notes = proven_scan_init(
        PROVEN_LIT("   sample A measured 42 units; sample B measured -8 units"));

    /* skip_whitespace advances past spaces, tabs and newlines. It is what you
     * call between fields of a format you are driving by hand - it never fails,
     * because "there was no whitespace" is not an error. */
    proven_scan_skip_whitespace(&notes);
    EXAMPLE_REQUIRE(notes.cursor == 3, "the three leading spaces are consumed");

    /* skip_until_number runs the cursor forward to the first digit, or to a sign
     * immediately followed by one. It is the call that turns "find the number in
     * this line" from a hand-written loop into one statement. */
    proven_scan_skip_until_number(&notes);
    proven_i32 first = 0;
    err = proven_scan_fmt_cursor(&notes, "{}", proven_scan_arg_i32(&first));
    EXAMPLE_REQUIRE(proven_is_ok(err) && first == 42, "the first number in the line is 42");

    proven_scan_skip_until_number(&notes);
    proven_i32 second = 0;
    err = proven_scan_fmt_cursor(&notes, "{}", proven_scan_arg_i32(&second));
    EXAMPLE_REQUIRE(proven_is_ok(err) && second == -8,
                    "and the next one keeps its sign, because the sign is part of the number");

    /* At the end there is nothing left to find, and the cursor stops rather than
     * running off: the scan is over, not broken. */
    proven_scan_skip_until_number(&notes);
    EXAMPLE_REQUIRE(notes.cursor == notes.view.size, "with no number left, the cursor lands at the end");

    /* --- 3. decimal text to double, without a locale --------------------- */

    proven_parse_double_result_t d = proven_parse_double_ascii(PROVEN_LIT("3.14159 rest"));
    EXAMPLE_REQUIRE(proven_is_ok(d.err), "parsing a decimal number must succeed");
    EXAMPLE_REQUIRE(d.val > 3.14158 && d.val < 3.14160, "and produce the value the digits spell");

    /* consumed says where the number ended, so the caller can carry on from
     * there - which is how you parse a list without copying it into pieces. */
    EXAMPLE_REQUIRE(d.consumed == 7, "consumed reports exactly the bytes the number used");

    /* A comma is not a decimal point here and never will be, whatever locale the
     * program is running under. The number ends at the comma. */
    proven_parse_double_result_t comma = proven_parse_double_ascii(PROVEN_LIT("3,5"));
    EXAMPLE_REQUIRE(proven_is_ok(comma.err) && comma.consumed == 1 && comma.val == 3.0,
                    "a comma ends the number: the parser is locale-free by construction");

    /* proven_parse_f64_ascii is the same function under its earlier name, kept
     * for code written before the current one existed. New code should use
     * proven_parse_double_ascii; both are here so an old call site still reads
     * correctly. */
    proven_parse_f64_result_t same = proven_parse_f64_ascii(PROVEN_LIT("3.14159 rest"));
    EXAMPLE_REQUIRE(same.val == d.val && same.consumed == d.consumed,
                    "the compatibility name is the same parser");

    /* Text that is not a number at all is an error, not a silent zero - which is
     * what atof() would have handed back with nothing to distinguish it from a
     * genuine "0". */
    proven_parse_double_result_t junk = proven_parse_double_ascii(PROVEN_LIT("not a number"));
    EXAMPLE_REQUIRE(!proven_is_ok(junk.err), "unparsable text is reported, not turned into 0");
    EXAMPLE_REQUIRE(junk.consumed == 0, "and nothing was consumed");

    /* --- 4. writing a float back ------------------------------------------ */

    /* proven_arg_f64 is how a floating-point value enters the formatter. Both
     * float and double go through it, so the digits a program prints do not
     * depend on the width of the variable it happened to be kept in. */
    proven_allocator_t alloc = proven_heap_allocator();
    proven_result_u8str_t line = proven_u8str_create(alloc, 64);
    EXAMPLE_REQUIRE(proven_is_ok(line.err), "creating the output string must succeed");

    proven_fmt_result_t out = proven_u8str_append_fmt(&line.value, "measured {} units",
                                                      proven_arg_f64(d.val));
    EXAMPLE_REQUIRE(proven_is_ok(out.err), "formatting the parsed value must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_starts_with(proven_u8str_as_view(&line.value),
                                                  PROVEN_LIT("measured 3.14159")),
                    "and spell the number it was given");

    /* The policy form is the explicit one, for when the caller needs a
     * particular spelling rather than the default. SHORTEST asks for the fewest
     * digits that read back as exactly this value - which is the property a
     * serialiser wants, because it makes the round trip exact without printing
     * seventeen digits for numbers that do not need them. */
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

    /* And it round-trips: the text reads back as the value it came from. That is
     * the guarantee shortest mode exists to provide. */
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

Wrong - scanning a large value into a 32-bit destination:

```text
proven_i32 bytes = 0;
proven_err_t e = proven_scan_fmt_cursor(&scan, "bytes={}", proven_scan_arg_i32(&bytes));
/* input says 5368709120 */                                        /* wrong type */
```

The value does not fit. Choosing the destination type by what is convenient,
rather than by the range the field can hold, is the same mistake as declaring a
file offset `int`.

Wrong - using `atof` or `strtod` for data that crosses machines:

```text
double v = strtod(text, NULL);   /* wrong: the decimal point depends on the locale */
```

And `atof` cannot report failure at all: unparsable text becomes `0`, which is
indistinguishable from a genuine zero in the data.

Wrong - assuming `skip_until_number` reports "not found":

```text
proven_scan_skip_until_number(&scan);
proven_i32 n = 0;
proven_err_t e = proven_scan_fmt_cursor(&scan, "{}", proven_scan_arg_i32(&n));  /* may fail */
```

It moves the cursor and returns nothing. When there is no number left the cursor
lands at the end of the input, and it is the scan afterwards that tells you so --
check that error rather than assuming a number was found.

### Worked example: naming the argument type yourself

`PROVEN_ARG(x)` and `PROVEN_SCAN_ARG(&x)` choose an argument constructor from the
type of what you hand them, and most code never needs to know which one they
chose. Two situations take the choice back:

1. **The macro has no type to dispatch on that means what you mean.** A
   `proven_u8str_view_t`, a broken-down date, a raw address printed for a
   diagnostic - `proven_arg_str_view()`, `proven_arg_datetime()` and
   `proven_arg_ptr()` exist because those are deliberate choices, not defaults to
   fall into.
2. **The argument list is built at run time.** A logging helper whose parameters
   are already `proven_arg_t` values cannot re-wrap them - a macro that turns a
   value into an argument has nothing to do with something that is already one.
   `proven_arg_identity()` and `proven_scan_arg_identity()` are what let the same
   macro-driven code path accept an argument built earlier.

The example writes both sides out by name: the formatting constructors for a
character, a boolean, unsigned 32- and 64-bit values, the three ways of passing
text (`proven_arg_str_view()`, `proven_arg_cstr()`, `proven_arg_ucstr()`), a date
and a pointer; and the scanning constructors for every plain C integer width
(`short`, `int`, `long`, `long long` and their unsigned forms), a `double`, and a
string view captured without copying.

The three text constructors differ in how much they trust the caller, and the
order is worth remembering:

| Constructor | What it is given | What can go wrong |
|---|---|---|
| `proven_arg_str_view` | a pointer **and** a length | nothing is scanned for a terminator, so there is none to be missing - prefer this |
| `proven_arg_cstr` | a NUL-terminated C string | the terminator must be there and the memory must be alive, or the formatter reads past the end |
| `proven_arg_ucstr` | the same, as `unsigned char *` | exists so a byte buffer does not need a cast that silences a real warning |

<!-- example: manual/examples/en/ex_08_arguments.c -->
```c
/*
 * Every value handed to the formatter arrives as a proven_arg_t, and every value
 * the scanner writes into arrives as a proven_scan_arg_t. Most of the time you
 * never see either: PROVEN_ARG(x) and PROVEN_SCAN_ARG(&x) pick the right
 * constructor from the type of what you passed, and that is the whole point of
 * them.
 *
 * Two situations take the choice back off the macro, and both are ordinary:
 *
 *   1. The macro cannot see a type it recognises. A `proven_u8str_view_t`, a
 *      broken-down date, a raw address printed for a diagnostic - these need the
 *      constructor named, because there is no plain C type for the macro to
 *      dispatch on that means what you mean.
 *
 *   2. You are building the argument list at RUNTIME. A logging helper that
 *      takes "whatever the caller already assembled" receives proven_arg_t
 *      values, not ints and strings - and a macro that turns a value into an
 *      argument cannot be handed something that is already an argument. That is
 *      what the identity constructors are for: they let the same macro-driven
 *      code path accept an argument that was built earlier.
 *
 * So this example writes both sides out by name. The width and signedness of a
 * destination is not decoration - it is what decides whether 70000 arrives as
 * 70000 or as 4464.
 */

/* A logging helper that takes arguments the caller has already built. Because
 * its parameters are proven_arg_t, PROVEN_ARG would be the wrong tool inside it
 * - the value is already an argument, and proven_arg_identity is what says so. */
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

    /* --- naming the formatting argument yourself -------------------------- */

    /* A single character and a flag. Written by name here so it is visible that
     * a bool prints as true/false rather than as 1/0. */
    proven_fmt_result_t r = proven_u8str_append_fmt(&out, "flag={} mark={}",
                                                    proven_arg_bool(true),
                                                    proven_arg_char('!'));
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "formatting a bool and a char must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out), PROVEN_LIT("flag=true mark=!")),
                    "a bool renders as a word, not as a digit");

    EXAMPLE_REQUIRE(proven_is_ok(proven_u8str_reset(&out)), "clearing the line must succeed");

    /* Unsigned widths. The constructor is the declaration of what the value is:
     * an unsigned 32-bit count and an unsigned 64-bit byte total are different
     * facts, and writing them out says which one you have. */
    r = proven_u8str_append_fmt(&out, "files={} bytes={}",
                                proven_arg_u32(1200u),
                                proven_arg_u64(5368709120ULL));
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "formatting unsigned values must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out), PROVEN_LIT("files=1200 bytes=5368709120")),
                    "a 64-bit total is printed in full, not truncated to 32 bits");

    EXAMPLE_REQUIRE(proven_is_ok(proven_u8str_reset(&out)), "clearing the line must succeed");

    /* Three ways to give the formatter text, in order of how much they trust
     * the caller:
     *
     *   proven_arg_str_view  - a pointer AND a length. Nothing is scanned for a
     *                          terminator, so there is no terminator to be
     *                          missing. Prefer this.
     *   proven_arg_cstr      - a NUL-terminated C string. The formatter walks it
     *                          looking for the terminator, so it must be there,
     *                          and the memory must still be alive.
     *   proven_arg_ucstr     - the same, for `unsigned char *`, which is what a
     *                          byte buffer is usually typed as. It exists so the
     *                          caller does not have to write a cast that
     *                          silences a real warning.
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

    /* A date, and an address. Neither has a plain C type that means what it
     * means: a date is a struct, and an address printed for a diagnostic is a
     * deliberate act rather than something to fall into. */
    proven_datetime_t when = proven_time_breakdown(0);   /* the epoch: a fixed, checkable value */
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

    /* Arguments built here, passed on, and formatted there. */
    r = log_pair(&out, "status={} retries={}", proven_arg_cstr("ok"), proven_arg_u32(3u));
    EXAMPLE_REQUIRE(proven_is_ok(r.err), "formatting pre-built arguments must succeed");
    EXAMPLE_REQUIRE(proven_u8str_view_eq(proven_u8str_as_view(&out), PROVEN_LIT("status=ok retries=3")),
                    "an argument built by the caller formats exactly as one built in place");

    /* --- naming the scanning destination yourself ------------------------- */

    /* On the way in, the constructor names the destination, and the destination
     * decides what "too big" means. These are the plain C types - short, int,
     * long, long long and their unsigned forms - for the very common case where
     * the variable you already have is one of them rather than a fixed-width
     * type. */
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

    /* A scanned string view points INTO the text being scanned. Nothing was
     * copied and nothing was allocated, so it is valid exactly as long as that
     * text is - copy it into a proven_u8str_t if it must outlive the scan. */
    EXAMPLE_REQUIRE(proven_u8str_view_eq(word, PROVEN_LIT("alpha")), "the word is captured as a view");

    /* The destination's width is a promise the scanner keeps. 70000 does not fit
     * in a short, so it is refused rather than wrapped to 4464 - which is what a
     * cast would have produced, silently, in a file nobody looks at again. */
    proven_scan_t narrow = proven_scan_init(PROVEN_LIT("70000"));
    short too_small = 7;
    err = proven_scan_fmt_cursor(&narrow, "{}", proven_scan_arg_short(&too_small));
    EXAMPLE_REQUIRE(err != PROVEN_OK, "a value that does not fit the destination is refused");
    EXAMPLE_REQUIRE(too_small == 7, "and the destination keeps the value it had");

    /* The scanning identity constructor, for the same reason as the formatting
     * one: a helper that receives ready-made scan arguments cannot re-wrap them. */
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

Wrong - wrapping an argument that is already an argument:

```text
static proven_fmt_result_t log_one(proven_u8str_t *out, proven_arg_t a) {
    return proven_u8str_append_fmt(out, "{}", PROVEN_ARG(a));   /* wrong */
}
```

Use `proven_arg_identity(a)`. `PROVEN_ARG` is for values; `a` is already an
argument.

Wrong - keeping a scanned string view after the text is gone:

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

A scanned view points into the text being scanned. Copy it into a
`proven_u8str_t` if it has to outlive that text.
