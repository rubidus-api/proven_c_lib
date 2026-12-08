[한국어](README.ko.md) | **English** — **Proven C library v0.132.0** — [Pages](https://rubidus-api.github.io/proven_c_lib/) — [ZIP](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.132.0/proven_c_lib-v0.132.0.zip) · [PDF(en)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.132.0/proven_c_lib-manual-v0.132.0-en.pdf) · [PDF(ko)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.132.0/proven_c_lib-manual-v0.132.0-ko.pdf) · [HTML(en)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.132.0/proven_c_lib-manual-v0.132.0-en-html.zip) · [HTML(ko)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.132.0/proven_c_lib-manual-v0.132.0-ko-html.zip)

# Proven C library

**[Read the manual online](https://rubidus-api.github.io/proven_c_lib/en/)** | [한국어 매뉴얼](https://rubidus-api.github.io/proven_c_lib/ko/) | [PDF](https://github.com/rubidus-api/proven_c_lib/releases/latest)

> An attempt to rebuild the C library, all of it, from the bottom up in a modern style for C23
> and the standards after it - on one idea: **memory should know where it came from.**

`proven` began small: allocators you pass in, as Zig does, and strings that carry their length
instead of ending in a NUL, with string views over them - pieces meant to be mixed into an
ordinary C program beside its C library. The goal has grown since. It is now a larger project:
to redesign the C library as a whole - memory, text, formatting and parsing, containers, files
and streams, time, threads, numbers and floating point, and on top of them compression,
cryptography and networking - in a modern style for C23 and what comes after it. Using it, and
getting used to the conventions it keeps, makes sturdier C programs easier to write; and because
every important fact sits in the signature in front of you, the same conventions make it
convenient and effective to work on that code with AI tools.

You have finished a C book. You know pointers, `malloc`, `printf`, and `char *`. And then you
wrote your first real program and discovered the part the book did not cover - that `strcpy` has
no idea how big your buffer is, that `malloc` returning `NULL` is something you simply have to
remember, and that `printf("%d", 3.0)` compiles.

`proven` is what those problems look like when someone answers them one at a time, in plain C,
without a framework - not only the everyday layer C projects end up rewriting (allocators you
pass in, strings that carry their own length, containers, formatting and scanning, files,
hashing, randomness), but more and more of what the C library itself provides, with ownership
and failure visible in every signature.

**New here? Start with [Chapter 0](https://rubidus-api.github.io/proven_c_lib/en/manual-00-start-here.html)** - or read it
[on the web](https://rubidus-api.github.io/proven_c_lib/en/manual-00-start-here.html), where the
manual is published with a searchable index of every public function. It assumes nothing beyond
one introductory C book, and it is the only document in this repository written to be read rather
than looked up.

**Rather learn by typing?** The [tutorial](https://rubidus-api.github.io/proven_c_lib/en/manual-t-tutorial.html)
([on the web](https://rubidus-api.github.io/proven_c_lib/en/manual-t-tutorial.html)) is nine short
programs, each adding one idea: printing, text with a length, errors as values, allocators, arenas,
a container and a file. Chapter 0 is the place to go after it.

- Version: proven_c_lib-v0.132.0 | Standard: C23 | License: MIT
- Versions are semantic, `MAJOR.MINOR.PATCH`, from v0.0.1 (2026-09-04); the releases before it carry
  date-based numbers (`v26.MM.DDx`) and stay as they were published.
- Seven functions named `*_internal` or `*_impl` sit in public headers because macros call them;
  each is marked MACRO SUPPORT and is not a stable interface - call the macro.
- Repository: https://github.com/rubidus-api/proven_c_lib

---

## The name: provenance

**Provenance** is an art-world word. It means the documented history of an object: where it came
from, who owned it, how it got here. A painting without provenance may be genuine, but nobody can
prove it.

C's memory model uses the word in almost exactly that sense, and it is easier to *see* than to
define. Here is a complete program. Two `int` pointers; the only difference between them is where
each one came from:

```c
#include <stdio.h>
#include <string.h>
int y = 2, x = 1;                       /* the compiler is likely to place these adjacently */
int main(void) {
    int *p = &x + 1;                    /* derived from x - its address is one past x */
    int *q = &y;                        /* derived from y - a different object */
    if (memcmp(&p, &q, sizeof p) != 0)  /* go on only when the two pointers hold the */
        return 0;                       /* identical address, checked bit for bit */
    *p = 11;                            /* store 11 through p */
    printf("*p = %d, *q = %d\n", *p, *q);
}
```

```text
gcc -O1 :  *p = 11, *q = 11     # same address; both read back 11
gcc -O2 :  *p = 11, *q = 2      # same address - yet *p is 11 and *q is 2
```

Read that `-O2` line again. `p` and `q` hold the **identical address** - `memcmp` compared the raw
bytes of the two pointers and only let the program continue when they matched. You store `11`
through `p`. Then dereferencing `p` gives `11` and dereferencing `q` gives `2`. **One address, two
values.** It is not a race, not uninitialised memory, not undefined *output* - the program is
deterministic and prints this every run. The compiler knows `p` was derived from `x`, assumes a
store through it cannot reach `y`, and keeps `y` in a register; so `*p` and `*q` refer to different
things even though the addresses are equal to the last bit.

Notice what is *not* going on here. Forming `&x + 1` is perfectly legal - C specifically lets you
make a pointer one past the end of an object. Nothing is "out of bounds" in a way you would catch
by reading the code. The surprise is entirely in the last step: two pointers can be bit-for-bit
the same address and still not be the same pointer, because each carries the identity of the object
it came from. That identity is its **provenance**, and the compiler treats it as real even where
the address does not distinguish them. (GCC does warn about the `&x + 1` store here - and then
miscompiles it anyway.)

### "That example is contrived" - yes, and the reason is the interesting part

Every runnable provenance demonstration looks like this: two adjacent variables and a pointer that
steps from one to the other. That is not a failure of imagination; it is forced by how the rule
works. A compiler only exploits provenance when it can *see* where a pointer came from - and that
visibility is exactly what a tiny example has and a realistic one hides behind a `malloc` or a
function call. Shrink the scope until the compiler can prove the origin, and you get something that
looks artificial precisely *because* it is small enough to miscompile on demand.

So what about the realistic idioms - the ones that genuinely reconstruct pointers by arithmetic?
Tagged pointers that stash flags in the low bits and mask them off; XOR linked lists that store one
neighbour as `prev ^ next`; a `refcount` header reached through `data[-1]`; a pointer round-tripped
through `uintptr_t`. I compiled all of them at `-O2` and `-O3`, and **every one produced the correct
answer.** That is not luck. The model WG14 chose - PNVI-ae-udi, "provenance not via integers, with
exposed addresses" - was designed on purpose to keep those idioms working, because forbidding them
would break an enormous amount of real, load-bearing code. Casting a pointer to an integer *exposes*
its address, and a pointer rebuilt from an integer may reach any object whose address was exposed;
`data[-1]` stays inside the same whole allocation. The committee bent the rule around the practice.

Which leaves the honest and slightly uncomfortable summary: the provenance bug you can *demonstrate*
is the small contrived one, and the realistic idioms mostly do **not** break - today, on this
compiler. What is dangerous is precisely that "mostly." The rule is still there; the compiler simply
did not have enough visibility to act on it. Inline one function into another, upgrade the compiler,
turn on LTO, and the origin it could not see becomes an origin it can - and a program that passed
every test for years miscompiles on a build-system change that touched none of its logic.

Here is one that already looks like production code, not a puzzle:

```c
static int head[64];
static int body[192];

long checksum(const int *p, int n) {   /* p is derived from head[] */
    long s = 0;
    for (int i = 0; i < n; i++) s += p[i];
    return s;
}

/* "head and body sit back to back, so sum them in one pass": */
long total = checksum(head, 64 + 192);   /* walks off the end of head[] */
```

An off-by-count loop over a buffer - the most ordinary bug there is. `checksum` is handed a pointer
derived from `head` and a length that runs past it, and the intent is obvious: add up both arrays.
Compile it and see what you get:

```text
gcc -O0 :  448   # reads all 256 elements, walking off head[] into whatever memory follows (undefined)
gcc -O2 :  64    # the compiler knows p came from head[64], assumes the read stays inside it,
                 #   and silently drops 192 of your 256 iterations - no warning
```

Neither answer is the "sum of both arrays" the author pictured, and the two disagree by optimisation
level alone. Nothing here casts a pointer, launders it through an integer, or looks unusual; it is a
loop with the wrong bound, and the compiler's knowledge of *where the pointer came from* turned it
into two different programs. This is the shape a real provenance bug ships in: not a crash you can
reproduce on demand, but a correct-looking function with an expiry date set by your toolchain.

That is why this library's answer is not "write provenance-clean code by being careful," which no
one can do reliably against a rule this subtle. It keeps the raw pointer arithmetic in one small,
audited place - a view is a pointer *and* a length, a container knows its own extent - so
"process both buffers as if they were one" is a thing you cannot write by accident.

This is not a language-lawyer curiosity. It is where a great deal of optimisation comes from, and
it is a class of bug that a debugger cannot show you, because the miscompilation happens before
the debugger sees anything. The formal model is real, active work: ISO WG14's provenance Technical
Specification ([N2577](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n2577.pdf) ->
[N3005](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n3005.pdf), with the **PNVI-ae-udi** model
the committee voted for). It is a TS pending publication rather than part of C23 proper, but the
direction is settled.

### Two rules, not one: strict aliasing and provenance

It is tempting to lump provenance together with its older, more famous sibling - **strict
aliasing** - as "the compiler being clever." They do share a root cause: C's abstract machine
models memory more strictly than the hardware does. But they are *separate rules* that answer
different questions, and, as we will see, the compiler flag that switches one off leaves the other
fully in force.

| | strict aliasing | provenance |
|---|---|---|
| The question it asks | what **type** is stored at this address? | which **object** may this pointer reach? |
| Age | old - C89/C99 "effective types" | new - WG14 TS (N3005), pending publication |
| What the compiler assumes | two pointers of incompatible types never refer to the same object | a pointer derived from one object cannot access another |
| How you trip it | read memory through the wrong type (type punning) | offset or launder a pointer past its object, then use it where another object sits |
| The blessed escape hatch | access raw bytes through `unsigned char` - this is exactly `proven_byte_t` | keep pointer arithmetic inside one object; don't rebuild pointers from integers |

Both are easy to trip, both are correct at `-O0` and wrong at `-O2` - the worst possible failure
mode, because it survives every test you ran in a debug build. You have already met the provenance
one: the `*p = 11, *q = 2` program at the top of this section is exactly it - two `int *` pointers,
no type punning, wrong only under optimisation. Its strict-aliasing twin trips **without even a
warning**, and it is the shape of every hand-written parser and serialiser: a byte buffer read
through pointers of two different widths.

```c
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
int main(void) {
    void *buf = malloc(8);
    uint32_t *w = buf;      /* the same memory, seen as 32-bit */
    uint16_t *h = buf;      /* the same memory, seen as 16-bit - no cast, no warning */
    *w = 0xAAAAAAAAu;
    *h = 0x1234;            /* change the low half */
    printf("%08x\n", *w);   /* did that write show up? */
    free(buf);
}
```

```text
gcc -O0 :  aaaa1234     # the 16-bit write shows
gcc -O2 :  aaaaaaaa     # the write vanished - the compiler assumed h and w cannot overlap
```

And the detail that proves these are two rules and not one:

```text
                     -O2      -O2 -fno-strict-aliasing
strict-aliasing bug  broken   fixed
provenance bug       broken   STILL broken   <- this was never aliasing
```

`-fno-strict-aliasing` is the flag large C projects - the Linux kernel among them - reach for to
make the first class of bug go away. It does nothing for the second, because provenance is a
different rule with no such off switch. You cannot opt out of it; you can only avoid tripping it.

That is the argument for the whole library in miniature: two invisible rules, no warnings, wrong
only under optimisation, and only one of them with an escape flag. The library's answer is to make
the correct thing the default thing. Raw bytes go through `proven_byte_t`, the one type strict
aliasing exempts, so the first bug above cannot be written through the ordinary API. Lengths travel
with pointers, so arithmetic has no reason to wander off the end of an object. Nothing is laundered
through an integer.

**One honest exception, and it is the reason this library aims where it does.** The intrusive list
recovers the enclosing object from a pointer to one of its members - the classic `container_of`,
here `(type *)((proven_byte_t *)ptr - offsetof(type, member))`. That idiom is everywhere real C
lives, the Linux kernel most of all, and it is precisely the case the strictest readings of the
object model have never comfortably blessed: a pointer whose origin is the *member* is used to reach
the *whole struct*. So `proven` does **not** claim strict-provenance purity - it could not, and
offer intrusive containers at the same time. It defends the settled, universally agreed undefined
behaviour that every C programmer already respects and that sanitizers actually check, and it treats
the unsettled frontier - where a dominant, battle-tested technique sits at odds with the strict
model - honestly, as unsettled. Provenance is the direction the library leans, not a finished
guarantee it pretends to hold. Getting that boundary right, and being plain about which side a given
API is on, is itself part of what the project is trying to work out.

### Why the library is named after it

**The name is `proven` because of *provenance*, not because of *prove*.**

I came to these ideas late. I had written C for a while with the ordinary mental model - memory is
bytes, a pointer is an address - and then I read about strict aliasing, and then about pointer
provenance, and the ground moved. It was not that I had been writing subtly wrong code and got
away with it, though I probably had been. It was the realisation that **C's rules about memory are
considerably stricter than the model I had been carrying in my head**, and that the gap between
the two is exactly where the bugs nobody can reproduce come from.

The obvious response is to learn the rules properly and apply them by hand. I want to be honest
about why that was not enough for me: **I do not know these rules well, and I cannot reliably keep
them in my head while writing ordinary code.** Effective types, when a cast is laundering
provenance, which escape hatches are blessed and which merely happen to work today - this is
genuinely hard, and being told to "just be careful" is not a strategy.

So the response became the opposite one. If I cannot hold the rules reliably, then the rules
should live somewhere other than my attention: **in a library that makes the correct thing the
easy thing, and in a set of conventions that are visible in every signature.** Raw bytes go
through `proven_byte_t`, because that is the type the standard actually blesses for inspecting
representation. Lengths travel with pointers, so there is no arithmetic to get wrong. Sizes go
through checked macros, because silent wraparound is a rule I will forget. None of that requires
me to be careful in the moment; it requires me to be careful once, here.

That is what the name records. Not that the code is proven, but that it is built around
*provenance* - the idea that memory should carry the history of where it came from, and that a
library should not make you track that by hand.

`proven_c_lib` was built with AI as a collaborator, which is part of the same thought: the
explicitness that helps a person who cannot hold the whole memory model in mind is the same
explicitness that lets a language model produce code that is correct for reasons visible in the
call, rather than correct by accident.

**And then the coincidence.** *Proven* also means tested, demonstrated, shown to be true - which
is a better fit than anything I planned, given what the repository turned into: over two hundred test
files, every manual example compiled and run by the build, and documentation gated so it cannot
claim a function that does not exist. The two words are not related. *Provenance* is from Latin
*provenire*, to come forth; *proven* is from *probare*, to test. Two different roots that happen
to land on the same seven letters, and the accident describes the project better than the
intention did.

---

## C is not portable assembly

There is a way of talking about C that treats it as a thin, honest layer over the machine: bytes
are bytes, a pointer is an address, casting is free, and the standard is a formality that gets in
the way of people who know what the hardware does. That view produces clever code - integers and
pointers mixed freely, aliasing tricks, unions used as reinterpret casts - and it was defensible
in 1980, when compilers translated more or less literally.

It is wrong now, and it is worth being precise about *why*, because the reason is not that
compilers became hostile.

**C's abstract machine has always been stricter than the hardware.** Three examples, all from the
standard rather than from anyone's opinion:

- **Effective types and strict aliasing.** An object's stored value may only be accessed through
  an lvalue of compatible type - with a deliberate exception for character types. Memory in C's
  model *has a type*. Assembly has no such concept.
- **Provenance**, above. Hardware sees an address; C sees an address *and where it came from*.
- **Undefined behaviour is not "whatever the machine does".** It means the standard imposes no
  requirement at all, and optimisers are permitted to assume it never happens - which is how UB
  can delete an `if` that was clearly written to prevent it.

So the old programs did not stop being correct. They were never correct; they merely worked,
because nothing was exploiting the freedom the standard had granted all along.

The honest summary is that **C is permissive about what you can write and strict about what it
promises.** The "portable assembly" view conflates the two. And C does provide escape hatches --
inspecting bytes through `unsigned char`, type punning through `memcpy`, `uintptr_t` round trips --
but they are *narrow and specified*, not a general licence.

This library takes that seriously rather than working around it. Raw bytes are `proven_byte_t`
(an alias of `unsigned char`, the one type you may legally inspect any object through). Views
carry a pointer and a length instead of a pointer and a hope. Size arithmetic goes through checked
macros because unsigned overflow wraps silently and legally. None of this is defensive
programming; it is programming the language that is actually specified.

---

## Where systems languages are going

The last decade produced a rough consensus about strings and memory, arrived at independently by
several languages. It is worth seeing, because `proven` is C's version of the same answers.

### Strings: length beside the pointer

The NUL-terminated string was a 1970s decision to save one byte per string. The bill has been
enormous: length is an *O(n)* search, text cannot contain a zero byte, and a missing terminator is
a buffer overrun that nothing detects.

Almost every alternative rediscovers the same fix - **keep the length next to the pointer**:

| | Owning | Borrowed |
|---|---|---|
| **Pascal** (1970s) | length-prefixed string | - |
| **C++17** | `std::string` | `std::string_view` |
| **Rust** | `String` | `&str` |
| **Zig** | `std.ArrayList(u8)` | `[]const u8` (a slice: pointer + length) |
| **Go** | - | `string`, `[]byte` |
| **`proven`** | `proven_u8str_t` | `proven_u8str_view_t` |

Pascal got there first with a length prefix. C++17's `string_view` popularised the *borrowed*
half - the observation that most functions want to *read* text, not own it, and that copying a
string to pass it is the most common needless allocation in a program. Rust and Zig built the same
split into the type system from day one.

The second half of the idea matters as much as the first: **owned and borrowed are different
types**. `char *` means four different things - freshly allocated, pointer into a caller's buffer,
a string literal in read-only memory, a static buffer the next call will overwrite - and the type
cannot tell you which. Splitting them puts the answer in the signature.

### Memory: the allocator is a parameter

`malloc` is a global. Nothing in a signature says whether a function allocates, you cannot change
the strategy for one part of a program, you cannot test the failure path without intercepting it
globally, and you cannot use it at all where there is no heap.

Zig's answer - an `Allocator` interface passed explicitly to anything that allocates - is now the
clearest statement of the alternative, and it is the one `proven` follows. Once allocation is a
parameter, three strategies become interchangeable at the call site:

| | How it works | Free | Use it when |
|---|---|---|---|
| **Heap** | `malloc`/`free` behind the interface | Yes | The general case. |
| **Arena** | Bump a pointer through one block | **No** - a no-op; you reset the whole thing | Many allocations that die together: one request, one frame, one parse. |
| **Pool** | Fixed-size slots with a free list | Yes, into the list | Many objects of one size, created and destroyed continuously. |

An arena turns ten thousand `free` calls into one `reset`, and it is the reason the same code that
runs on Linux runs on a microcontroller with no heap: put an arena over a `static` array and
nothing else changes.

### Modern C already has the tools

The pieces are in the language now, and most C code has not caught up:

- **C99** - designated initializers, compound literals: option structs instead of ten-parameter
  functions.
- **C11** - `_Generic`, which is how `{}` gets a value's type from the argument instead of from a
  format string.
- **C23** - `[[nodiscard]]` (used 481 times here, so the compiler refuses code that drops an
  error), `<stdckdint.h>` for checked arithmetic, `constexpr`, `typeof`, `nullptr`.

Andre Weissflog's [*Modern C for C++ Peeps*](https://floooh.github.io/2019/09/27/modern-c-for-cpp-peeps.html)
and Luca Sas's ACCU 2021 talk **Modern C and What We Can Learn From It**
([video](https://www.youtube.com/watch?v=QpAhX-gsHMs) *
[slides](https://accu.org/conf-docs/PDFs_2021/luca_sass_modern_c_and_what_we_can_learn_from_it.pdf))
are the best short introductions to this style. This library was read against that talk in
`RFC-0004` - a useful exercise, because the
result was mostly a list of things already done and one genuine gap.

---

## What this library is for

**To redesign the C library, from the bottom up, in a modern style.** `strcpy`, `strtok`,
`sprintf`, `errno`, `qsort`, `rand`, `atoi`, `strtod`, `fopen`, `exp`: each is answered here by
something sized, checked, and explicit, and the set keeps growing toward the whole library.
[Appendix D](https://rubidus-api.github.io/proven_c_lib/en/manual-00-start-here.html#15-appendix-d-the-libc-map) maps the libc call you
know to what to use instead - and why it differs.

Earlier versions described `proven` as "not a libc replacement", and for a library of helpers
that was true. The aim is wider now, but two things have not changed. It still mixes with the C
library: it does not want your `main`, has no global state, starts no threads, registers no
`atexit` handler, and allocates nothing you did not hand it an allocator for, so one module or
all of them can sit beside whatever else you already link. (One thing changes the process, and
only when you ask it to: a stop watch, `stop.h`, takes Ctrl-C and SIGTERM until it is destroyed and puts
back what was there.) And it still stands on the C library
in places, mainly these: the default allocator is `malloc`, `calloc`, `realloc` and `free`
(`aligned_alloc` or `posix_memalign` for wider alignment); `memcpy`, `memmove`, `memset`,
`memcmp`, `memchr` and `strlen` are called (the first four by the compiler, too, in freestanding
builds); `getenv`, `remove`, `rename` and `errno` are used; the program starts through the C
runtime; and threads are the platform's (`pthread` on POSIX). Files, consoles, time, sockets and
randomness do not go through stdio: they are system calls, made on POSIX through the C library's
thin wrappers (`open`, `read`, `socket`, ...).

**To make sturdier C easier to write - for a person, and for a person working with an AI.** Explicit is more
verbose, and that is the trade. What it buys is that every important fact is *local*: whether a
call allocates is in its parameter list, whether it can fail is in its return type, and whether it
grows is in its name. That is exactly the kind of context that neither a tired human nor a
language model reliably reconstructs from surrounding code - and it is why the documentation is
gated by the build rather than kept up to date by intention.

**To test whether modern C actually holds up.** That is the honest third reason. This is a
working experiment in whether C23, used deliberately and without a framework, can carry a C
library rebuilt from the bottom up - and the experiment is run in public: every design decision is an RFC in
[`docs/`](docs/), including the ones that were wrong and got corrected.

---

## Why people reach for it

- Ownership is explicit, so it is easy to see who allocates and who frees.
- Fallible APIs return results instead of silently hiding failure, and the important ones are
  `[[nodiscard]]` so the compiler will not let you drop the error.
- Operations **refuse rather than truncate**: a path that does not fit is an error, not a shorter
  path that opens a different file.
- Reallocation-style operations stay failure-atomic where documented - a failed grow leaves your
  data intact.
- Borrowed views are a different type from owning objects.
- Decimal/float conversion is correctly rounded (bit-for-bit equal to the host `strtod`/`snprintf`),
  checked exhaustively for `binary32`, and on typical data faster than glibc.
- Hosted OS access is isolated behind the PAL in `platform/`, so freestanding builds drop it
  cleanly.
- The build system is one C file, `nob.c`. No CMake, no Meson, no npm, no external test framework.

That makes it useful for command-line tools, embedded-adjacent code, experiments that may later
need a stricter platform boundary, and C projects that want a modern C library without giving up
control.

## Quick start

```sh
cc nob.c -o nob     # build the build driver, once
./nob build         # compile everything and run the whole test suite
```

Use a different compiler if needed:

```sh
./nob strict-error -cc clang
```

Common checks:

```sh
./nob release
./nob asan
./nob ubsan
./nob tsan
./nob regression
./nob bench-float
./nob freestanding
./nob cross -build-root build-out/proven_c_lib
```

Running `./nob` without arguments prints the full command list.

## A small example

This example creates an owned UTF-8 string, appends to it with the formatter, prints it, and then destroys it with the same allocator family.

```c
#include "proven.h"

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    proven_result_u8str_t r =
        proven_u8str_create_from_view(alloc, PROVEN_LIT("hello"));
    if (!proven_is_ok(r.err)) {
        return 1;
    }

    proven_u8str_t s = r.value;

    proven_fmt_result_t fr =
        proven_u8str_append_fmt_grow(alloc, &s, ", {}", PROVEN_ARG("world"));
    if (!proven_is_ok(fr.err)) {
        proven_u8str_destroy(alloc, &s);
        return 1;
    }

    proven_println("{}", PROVEN_ARG(proven_u8str_as_view(&s)));
    proven_u8str_destroy(alloc, &s);
    return 0;
}
```

Build it against the hosted sources:

```sh
cc -std=c23 -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L \
  -Iinclude -Iplatform \
  app.c src/proven/*.c platform/proven_sys_*.c \
  -pthread -o app
```

A program that uses the cryptography library (hashes beyond CRC-32, ciphers, signatures,
certificates) or the compression library (DEFLATE/gzip, Zstandard, Brotli) adds its directory
(since v0.113.0):

```sh
cc -std=c23 -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L \
  -Iinclude -Iplatform -Icrypto/include -Icodec/include \
  app.c src/proven/*.c platform/proven_sys_*.c crypto/src/*.c crypto/platform/*.c codec/src/*.c codec/platform/*.c \
  -pthread -o app
```

A program that uses the network library (sockets, TLS, HTTP, WebSocket) adds its directory as well;
the network library stands on both of the others:

```sh
cc -std=c23 -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L \
  -Iinclude -Iplatform -Icrypto/include -Icodec/include -Inet/include \
  app.c src/proven/*.c platform/proven_sys_*.c crypto/src/*.c crypto/platform/*.c codec/src/*.c codec/platform/*.c \
  net/src/*.c net/platform/*.c \
  -pthread -o app
```

## Containers without hidden ownership

`proven_array_t` is a growable contiguous array. It stores the allocator trait used for growth and destruction, so the call site stays honest about memory ownership.

```c
#include "proven.h"

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    proven_result_array_t r = PROVEN_ARRAY_INIT(alloc, int, 4);
    if (!proven_is_ok(r.err)) {
        return 1;
    }

    proven_array_t numbers = r.value;

    if (!proven_is_ok(PROVEN_ARRAY_PUSH(&numbers, int, 10))) goto fail;
    if (!proven_is_ok(PROVEN_ARRAY_PUSH(&numbers, int, 20))) goto fail;

    const int *first = PROVEN_ARRAY_GET(&numbers, int, 0);
    if (!first) goto fail;

    proven_println("first = {}", PROVEN_ARG(*first));
    PROVEN_ARRAY_DESTROY(&numbers);
    return 0;

fail:
    PROVEN_ARRAY_DESTROY(&numbers);
    return 1;
}
```

The same pattern appears across strings, maps, buffers, arenas, pools, and filesystem helpers: create with an allocator, check the result, keep borrowed pointers short-lived, and destroy owned objects deliberately.

## Text formatting with bounded input

`PROVEN_ARG("literal")` is convenient for trusted NUL-terminated strings. For text from outside your program, prefer bounded views or bounded C-string arguments so formatting does not search past the bytes you meant to expose.

```c
const char packet_text[5] = { 'o', 'k', '!', '!', 'x' };
proven_println("rx: {}", PROVEN_ARG_CSTR_N(packet_text, 4));
```

The formatter has three useful modes for owned strings:

- `proven_u8str_append_fmt`: fixed-capacity and atomic.
- `proven_u8str_append_fmt_trunc`: fixed-capacity and truncating.
- `proven_u8str_append_fmt_grow`: allocator-backed and atomic.

## Whole files, and sorting that cannot be made quadratic

Reading a file whole is the operation most programs actually want, so it is one call:

```c
proven_result_u8str_t src = proven_fs_read_all_u8str(alloc, PROVEN_LIT("main.c"));
if (!proven_is_ok(src.err)) return src.err;
proven_u8str_view_t text = proven_u8str_as_view(&src.value);   /* NUL-terminated, no second copy */
proven_u8str_destroy(alloc, &src.value);
```

`proven_fs_read_all` / `proven_fs_read_all_u8str` read to EOF rather than to a pre-measured size. The file's reported size only seeds the capacity, so a regular file still costs one allocation and one pass - but a source whose size cannot be known up front (a pipe, a FIFO, a `/proc` entry) is read correctly rather than coming back empty, and a file that grows mid-read is not silently truncated.

Writing is symmetric. `proven_fs_write_file` creates or truncates; `proven_fs_write_file_atomic` writes a sibling temp file and renames it over the target, so a concurrent reader sees either the whole old file or the whole new one, and the target's permissions are preserved (a `0600` file is not republished as `0644`). It is atomic with respect to readers; durability across power loss is a separate, explicit ask - `proven_fs_sync` (fsync) and `proven_fs_write_file_durable`, which does the three steps in the only order that works: sync the temp file, rename, then sync the directory.

`proven_array_sort` is an introsort, and two of its properties are worth stating because they are the ones that bite:

- **O(n log n) is a guarantee, not a typical case.** A heapsort fallback past a bounded recursion depth is what makes it one. A sort whose worst case can be reached by an adversarial ordering is a denial of service in any program that sorts data it did not author.
- **Duplicate keys are the fast case.** Elements equal to the pivot are collected into a run that is final and never recursed into, so all-equal input costs a single pass. Low-cardinality keys - a status column, an enum, a bucket id - are what callers actually sort by, and they are exactly what a naive partition degrades on.

## Hashes, tokens, and text you can put in a URL

There is no single "hash" and no single "random". Which one is correct depends on what you are doing with the result, and reaching for the wrong one gives you a program that is either needlessly slow or quietly insecure. Both modules are organised so the choice is made once you name the job - and so the wrong choice is hard to make by accident.

| Your job | Use |
|---|---|
| Hash keys into **your own** table (trusted input) | `proven_hash_bytes` - FNV-1a, fast |
| Hash keys from **untrusted** input | `proven_hash_keyed` - SipHash. (`proven_map` already does this for you: string-key maps are HashDoS-resistant by default.) |
| Detect **corruption** on disk or in transit | `proven_crc32` - interoperates with gzip/zlib/PNG |
| **Fingerprint** content - dedup, "same file?" | `proven_sha256` - the only one safe against a *deliberately* forged match |
| A format you do not control says **SHA-1 or MD5** (a WebSocket handshake, an old checksum file) | `proven_sha1`, `proven_md5` in `hash_legacy.h` - both broken, neither for anything new |
| A key, a token, a nonce | `proven_random_bytes` (the OS CSPRNG), or a `proven_chacha_rng_t` seeded from it |
| A **reproducible** run - a simulation, a test | `proven_xoshiro256ss_t`. Fast, replays exactly from its seed, and **never** for a secret |

```c
/* A URL-safe session token: strong bytes, then text that needs no escaping. */
proven_byte_t raw[16];
proven_byte_t token[32];
proven_size_t n = 0;

if (proven_random_bytes(raw, sizeof raw) &&
    proven_is_ok(proven_base64url_encode(
        (proven_mem_view_t){ raw, sizeof raw }, token, sizeof token, &n))) {
    proven_println("token: {}", PROVEN_ARG_CSTR_N((const char *)token, n));
}
```

`encode.h` is the other half of this: `hex`, `base64`, and `base64url` (no padding, nothing to escape). The decoders **validate the whole input before writing a byte** - a stray character is `PROVEN_ERR_INVALID_ENCODING`, never a read past the end or a silently short result - and the output size is a function you call, not a number you remember.

The generators and hashes are pure arithmetic, so they work on a bare-metal target too. On a board with no OS, hand the library its hardware entropy once (`proven_random_set_source`) and the cryptographic generator works with no operating system at all.

## Streams: a line from stdin, and printing without a syscall per line

A writer is a byte sink; a reader is a byte source. Both are small vtables passed by value, like the allocator - so one `serialize(writer, value)` works over memory, a file, or a standard stream, and the formatter can be aimed at any of them.

```c
/* Read stdin a line at a time. One buffer, no allocation per line. */
proven_byte_t buf[4096];
proven_sysio_lines_t lines;
if (proven_is_ok(proven_sysio_stdin_lines(&lines,
        (proven_mem_mut_t){ .ptr = buf, .size = sizeof buf }))) {
    for (;;) {
        proven_result_u8str_view_t line = proven_sysio_read_line(&lines);
        if (line.err == PROVEN_ERR_EOF) break;
        if (!proven_is_ok(line.err)) break;   /* a line longer than `buf` is refused, not truncated */
        proven_println("{}", PROVEN_ARG(line.val));
    }
}
```

The view points *into* your buffer and is valid until the next call - which is what makes a million lines cost one buffer instead of a million allocations. Copy it if you need to keep it.

Buffer the output side and a thousand small prints cost one syscall instead of a thousand - but **you must flush**: there is no hidden global buffer, so there is also no destructor and no `atexit` handler to flush it behind your back. The direct calls (`proven_println`, `proven_eprintln`) stay unbuffered for exactly that reason: what they write is on its way out before they return.

## Correct, fast number conversion

Decimal-to-`double` parsing and `double`/`float`-to-decimal formatting are
correctly rounded (round-to-nearest, ties to even) and produced by an
integer-only engine - no `long double`. The parser is bit-for-bit identical to
the host `strtod`; fixed `%f`/`%e` output matches the host `snprintf`; and a
shortest mode emits the minimal round-trippable string.

```c
#include "proven/scan.h"
#include "proven/float_format.h"

/* Parse: correctly rounded, NUL terminator not required (length-bounded view). */
proven_scan_t sc = proven_scan_init(proven_u8str_view_from_cstr("3.14159e2"));
double v = proven_scan_f64(&sc).val;            /* 314.159 */

/* Format shortest: the minimal string that round-trips back to the same value. */
char buf[64];
proven_size_t n = 0;
proven_float_format_f64_policy(buf, sizeof buf, 0.1,
    PROVEN_FLOAT_FORMAT_POLICY_RYU,
    proven_float_format_options_shortest(), &n);  /* buf == "0.1" */
```

How far this is checked, stated plainly:

- Exhaustive: all 4,278,190,080 finite `binary32` values, zero mismatches against
  the host C library (shortest round-trip + minimality, parser vs `strtod`).
- Large-scale: 2,560,000,000 random `binary64` values, zero mismatches (this sweep
  found and fixed one real formatting defect - see the doc).
- Speed vs glibc on one x86-64 machine (`tests/test_bench_float_host.c`, raw rows in
  the maintainers' benchmark records): parsing faster at every length measured - ~1.7x on short numbers, ~1.3x
  at 16-17 digits, ~1.15x at 25; shortest formatting ~3.7x faster than `%.17g`, and `%f`/`%e`
  faster at every magnitude measured.

Methodology, algorithms, and the benchmark tables are in
[`docs/float-correctness-and-performance.md`](docs/float-correctness-and-performance.md).

## The platform boundary

Portable implementation files live in `src/proven/`. OS and C runtime calls are isolated under `platform/`:

- heap allocation
- filesystem operations
- time
- environment access
- console I/O
- threads
- memory mapping
- sockets
- math helpers where needed

This split keeps the core library easier to audit and gives ports a clear place to work. Hosted Linux is the primary runtime target today. When optional toolchains are installed, the build cross-compiles Linux AArch64, Linux ARM hard-float, Linux i686, MinGW Windows x86_64/i686, ARM Cortex-M freestanding, and RISC-V ELF freestanding smoke sources, and compiles and links the freestanding subset for wasm32 with Clang. MinGW lanes also link a smoke executable; no cross lane executes target code.

Cross compilation shows that headers, source visibility, ABI assumptions, and compile-time platform branches line up. It does not replace runtime tests on the target machine.

## Six libraries: proven_base, proven_crypto, proven_codec, proven_net, proven_math and proven_locale

The tree holds six libraries under one version. **proven_base** - `include/proven/`, `src/proven/`,
`platform/` - is memory, strings, containers, text, numbers, files, time, jobs, the random
generators, CRC-32 and the table hashes. **proven_crypto** - `crypto/` - is SHA-2, HMAC and the
legacy hashes, AES and the AEAD ciphers, key exchange, signing keys, DER and X.509 certificates.
**proven_codec** - `codec/` - is DEFLATE with zlib and gzip framing, Zstandard and Brotli.
**proven_net** - `net/` - is sockets, the event loop, TLS, HTTP/1.1, HTTP/2, HTTP/3 over QUIC,
WebSocket and server-sent events. **proven_math** - `math/` - is binary64 and binary32 arithmetic,
`fma`, comparisons, conversions, `sqrt`, rounding, `fmod`, `frexp`/`ldexp` (`float_ops.h`) and
math.h's transcendental functions correctly rounded (`float_math.h`: `exp`, `exp2`, `exp10`,
`expm1`, `log`, `log2`, `log10`, `log1p`, `pow`, `cbrt`, `hypot`, the trigonometric and
hyperbolic functions and their inverses), the floating-point environment as a value
(`float_env.h`) and complex numbers (`complex.h`), with the same
bits on every target and no FPU needed (decimal parsing and formatting stay in the base). **proven_locale** - `locale/` - is calendars
(`calendar.h`: sixteen of them) and places' ways of writing numbers, money, dates and times, plural forms, ICU
MessageFormat messages, lists and times from now (`locale.h`: CLDR's 657 locales) as objects that are passed, with no
current one, and text sorted in a language's order (`collation.h`: the Unicode Collation Algorithm over CLDR's root and
its 108 tailorings). Each uses nothing of the ones below it but their public headers
(tests hold those lines): crypto, codec, math and locale stand on the base alone, the network library on
the base, crypto and codec, and the base knows nothing of any of them.

A program compiles the base and whichever of the others it uses: each adds its `include/`
directory and its `src/` and `platform/` sources. Header names did not change -
`#include "proven/sign.h"`, `#include "proven/http.h"` - and `proven.h` includes each library's
headers when its directory is on the path. Moving an existing project across the splits, step by
step and checkable: [docs/migrating-to-proven-crypto-and-codec.md](docs/migrating-to-proven-crypto-and-codec.md)
(v0.113.0) and [docs/migrating-to-proven-net.md](docs/migrating-to-proven-net.md) (v0.111.0).

## The modules

- Foundation: `types`, `error`, `memory`, `align`, `version`, `config`.
- Allocation: `allocator`, `heap`, `arena`, `pool`, `alloc_check` (a checking wrapper for tests).
- Buffers and strings: `buffer`, `u8str`, `u16str`.
- Containers: `array`, `list`, `ring`, `map`.
- Algorithms: `algorithm`.
- Text: `fmt`, `scan`.
- Numbers: `float_parse`, `float_format`, `float_ops` (binary64 and binary32 arithmetic, `fma`, comparisons, `sqrt`, rounding, `fmod`, `frexp`/`ldexp`, conversions - the same bits on every target, by the instruction or by integers on a core without an FPU, no libm).
- Hashing and encoding: `hash` (FNV-1a, SipHash-2-4, CRC-32, SHA-256, SHA-384, SHA-512), `hmac` (HMAC, HKDF and PBKDF2), `deflate` (DEFLATE compression both ways, bare or as zlib or gzip, streaming, with the caller bounding what a decompression may produce), `zstd` (Zstandard both ways - twenty-two levels to write it, windows up to 1 GiB, level 6 at gzip 6's size and twice its speed, 19 within about 1 % of libzstd's size; long-distance matching; dictionaries, raw or formatted (as `zstd --train` writes them), both ways -, with the caller bounding the output and the window), `brotli` (Brotli decompression, with the caller bounding the output and the window; `PROVEN_NO_BROTLI` leaves it and its 122,784-byte dictionary out), `cert` (X.509 certificates: reading, names, trust anchors, chain verification, code-signing and time-stamping uses), `sign` (private keys - RSA, P-256, P-384 - from PEM, DER or parts; deterministic signatures over a digest, PSS, verification), `der` (a strict DER reader and a writer), `aes` (AES-CBC and PKCS #7, for encrypted key files), `aead` (AES-GCM and ChaCha20-Poly1305), `kex` (X25519, ECDH over P-256 and P-384, finite-field Diffie-Hellman over fixed groups), `hash_legacy` (SHA-1 and MD5, for formats that fix them), `encode` (hex, Base64, Base64URL), `utf` (strict UTF-8 <-> UTF-16).
- Randomness: `random` (xoshiro256** reproducible, ChaCha20 cryptographic with key erasure and a new key in a forked child, a per-thread fast source, and in proven_crypto an AES-256-CTR generator for bulk on processors with AES instructions; unbiased range/shuffle helpers, and a pluggable entropy source - the OS CSPRNG by default, a board's hardware TRNG on bare metal).
- Hosted services: `fs`, `stream`, `time`, `mmap`, `sysio`.
- The network library, proven_net (`net/`), is the networking entries that follow - `net`, `http` and the codecs beside it (`http_auth`, `http_cookie`, `sse`, `hpack`, `h2`), the HTTP servers and clients, the event modules, WebSocket and `tls`. Everything else in this list, `url` included, is proven_base.
- Networking: `net` (TCP, UDP and Unix-domain sockets with a deadline on every wait, readiness on many sockets, and a transport interface). Hosted only; `PROVEN_NO_NET` leaves it out.
- URLs and HTTP: `url` (parsing, percent-coding, and a request path resolved so it cannot leave its root), `http` (an HTTP/1.1 message codec - head parser, body framing and decoder, writers, dates - that refuses the ambiguities request smuggling is made of). Around the codec, `http_auth` (Basic and Digest), `http_cookie` (a host-only cookie jar) and `sse` (server-sent events), plus ranges, multipart bodies and reference resolution. Pure text, freestanding-available. For HTTP/2, the protocol without a socket: `hpack` (RFC 7541 header compression, with its tables generated from the RFC's text) and `h2` (frames, each type's rules, the checks a decoded header list must pass to be a request, and a connection - streams, flow control in both directions, and a bound on everything a peer can make it hold - that is given bytes and gives bytes back). The event-driven server speaks it when asked, beside HTTP/1.1 on the same port and for the same handlers - and HTTP/3 too (RFC 9114, over this library's own QUIC on a UDP socket beside each listener, found by clients through `Alt-Svc`; 0-RTT when the TLS configuration has `early_data`, for requests that are safe to repeat). Of the servers and clients below, the event-driven server and the event-driven client speak HTTP/2 and HTTP/3 when asked - the client HTTP/3 only for a request that asks, falling back to TCP when `http3_fallback` is set; the blocking server speaks HTTP/1.1, and the blocking client HTTP/1.1, or HTTP/3 for a request that asks.
- HTTP over sockets: `http_server` (a handler and a loop with every wait bounded, on one thread or a job system) and `http_client` (redirects, challenges, cookies, HTTP and SOCKS5 proxies, connection reuse). Hosted-only. Both speak HTTPS when given a TLS configuration (one field each); without one the server is plain HTTP and the client refuses an `https` URL rather than fetching it in the clear. Compressed responses (`Content-Encoding: gzip`, and `zstd` or `br` to a client that asks for them too) are off until asked for: a handler asks per response, a client by one setting, and what a client may be made to decode is bounded by the caller. The event-driven server and client below do the same.
- Events: `loop` (one thread that waits for many sockets: operations that complete - receives, sends, accepts, connects - timers, work posted back from other threads; over epoll, kqueue or poll, an I/O completion port on Windows, and on Linux an io_uring ring when asked for), `http_event` (an HTTP/1.1 server on it in which nothing waits: callbacks for the request, body pieces and room to write, responses in pieces with backpressure, optional TLS), `ws_event` (WebSocket on that server, with no thread per connection, and - by the same calls - connections a client makes on the loop) and `http_event_client` (many HTTP requests in flight on one thread, HTTP/1.1 connections kept for the next request; deliberately narrow: no redirects, no name resolution). Several loops share a port by dealing out accepted connections (`proven_http_event_server_adopt`). An idle plain connection holds under 512 bytes of heap (under 576 on Windows), an idle WebSocket under 1 KiB (under 1,088 on Windows). Hosted-only. Measured once, on one Linux machine over loopback with a handler that answers two bytes: 100,000 connections held on one loop at about 480 bytes each in the server, with 155,000 requests a second from the 1,000 of them that were active (184,000 from 100 active among 10,000 held); on Windows, where the loop is built on an I/O completion port, ten busy connections among 10,000 held on one virtual machine got about 52,000 requests a second at a median of 0.15 ms, as among 1,000. Manual chapter 15, section 14, has the tables and what they do not show.
- WebSocket: `ws` (the RFC 6455 codec - handshake values and checks, frames, and a decoder that enforces the receiver's rules; pure, freestanding-available) and `ws_conn` (connections from either side over the HTTP client and server: whole messages, pings answered and sent on silence, the close handshake; hosted-only, one thread per connection, the server's upgraded connections capped by `max_upgraded`; compressed messages (`permessage-deflate`) when asked for, each side keeping its window from one message to the next (context takeover; `compress_no_takeover` compresses each message on its own, so that an idle connection holds no compression state); `wss` through the same TLS setting).
- TLS: `tls` (TLS 1.3, and the defensible part of TLS 1.2 - ECDHE and AEAD suites only, the extended master secret required, no renegotiation; `min_version` turns 1.2 off. What is older - CBC suites, RSA and DHE key exchange, TLS 1.0 and 1.1 - exists for peers that have nothing else, each behind its own `legacy` bit and off by default; chapter 14 section 10 says what each exposes you to. Client and server: an engine with no I/O that is freestanding-available, a transport wrapper, the wrap for the HTTP client and a field for the HTTP server; session resumption, 0-RTT for HTTP/3 and over TCP for this library's HTTP servers and clients (`early_data`, off by default; a ticket carries early data once), client certificates, pins. P-256, Ed25519 and RSA (2048 to 4096 bits) keys for this side; a handshake signed with RSA costs several times one signed with the others. A new implementation with no external audit - read chapter 14's first page before relying on it).
- Execution: `coro`, `job`.
- Diagnostics: `panic`.
- Optional short aliases: `alias_xcv`.

## What it is not

`proven` is not a garbage collector or a framework, and it is not yet the whole C library it aims to replace: what it covers is listed above, and where it still uses the C library is said under "What this library is for". It does not try to own your process, your build graph, or your error policy. It is a set of C components that are meant to be easy to read, easy to test, and possible to port one boundary at a time.

It is also worth saying where the platform boundary **stops**, because otherwise you find out by running into it. The PAL covers memory, the filesystem, time, memory mapping, environment variables, console I/O, threads and sockets. It does **not** cover process control (`fork` / `exec` / pipes) or terminal control (raw mode, job control) - a program whose substance is one of those will reach for POSIX or Win32 directly, and the "no platform `#ifdef`s" property does not extend to it. The socket layer is the first step of a networking stack that is being built in stages: sockets (with an `epoll`/`kqueue`/IOCP selector), the HTTP/1.1 message codec, an HTTP client and server, WebSocket, certificates, TLS (1.3 and a cut-down 1.2) and the DEFLATE codec are here, and so, since, are HTTP content coding, `permessage-deflate`, HTTP/2 and HTTP/3.

The `hash` and `hmac` modules do provide cryptographic and non-cryptographic hashes (the SHA-2 family alongside FNV, SipHash, and CRC-32), HMAC, HKDF and PBKDF2, `cert` reads and verifies X.509 certificates, `sign` signs and verifies with RSA and ECDSA keys, `tls` is TLS 1.3 and 1.2, and `random` provides OS-strength bytes, and since v0.111.0 `aead` and `kex` are the authenticated encryption and key exchange TLS is built from; but `proven` is not a general cryptography library: there is no memory-hard password hashing, no key generation for long-lived keys, and nothing here has had an external audit - and a connection made with `net` is not encrypted. Also absent, and not planned: path manipulation, argument parsing, and a logging framework.

## Using it in a real project

These notes come from building a small terminal text editor (`prov`) on top of `proven`. They are one data point, recorded plainly rather than as a sales pitch.

What it bought:

- **Testability.** Threading `proven_allocator_t` through every module let the whole editor core run under ASan/UBSan and leak detection, including randomized edit-vs-model cross-checks. This was the largest practical gain.
- **Fewer unchecked-error and string bugs.** `proven_err_t` with `[[nodiscard]]` makes an ignored error a compile-time signal; bounded/owning `u8str` and the typed formatter removed the `snprintf` format/overflow bug class. The editor core stayed libc-free apart from its `main` entry point.
- **Portability.** The `fs` / `time` / `mmap` / terminal PAL let one codebase build for Linux x86_64/arm64/armhf and Windows x64; a file browser worked on both through `proven_fs_list` / `proven_fs_stat` / `proven_time_breakdown` with no platform `#ifdef`s in the editor.

What you accept, and should not expect:

- **It is not a performance win.** Replacing libc `memmove` with `proven_mem_move` was benchmark-neutral; the editor's 5-50x edit speedups came entirely from its own data structures (incremental line index, piece coalescing), not from the library.
- **Vendoring discipline.** A copy-only, do-not-patch integration means library gaps are filed upstream rather than fixed in place. Early editor work hit three such gaps (a Windows panic-symbol link failure, a missing fixed-capacity string constructor, and absent owner/group in `fs` stat); they were resolved or deferred upstream, not patched downstream.
- **Pervasive coupling.** Passing the allocator and Result types everywhere is a deliberate commitment. It pays off on a long-lived, multi-platform codebase and is heavier than warranted for throwaway code.
- **A young library has gaps.** Expect to occasionally find a missing primitive and to fill or report it. The value is concentrated in safety, testability, and portability - not in convenience or raw speed.

## Documentation

- User manual on the web: [English](https://rubidus-api.github.io/proven_c_lib/en/index.html), [Korean](https://rubidus-api.github.io/proven_c_lib/ko/index.html), with a
  search over every public function
- Tutorial: [nine short programs, one new idea each](https://rubidus-api.github.io/proven_c_lib/en/manual-t-tutorial.html)
- Freestanding guide: [https://rubidus-api.github.io/proven_c_lib/en/manual-freestanding.html](https://rubidus-api.github.io/proven_c_lib/en/manual-freestanding.html)
- With each [release](https://github.com/rubidus-api/proven_c_lib/releases): the manual as a PDF and as a package of its web edition with every
  example program (`proven_c_lib-manual-<version>-<lang>.pdf`, `...-<lang>-html.zip`), in English
  and Korean. Every example in the package is compiled and run by the maintainers' build before
  a release.
- Float correctness and performance: `docs/float-correctness-and-performance.md`
- Primitive throughput (hash/encode/random): `./nob bench-float` runs `tests/test_bench_primitives.c`
- Test matrix: `TEST.md`
- Changelog: `CHANGELOG.md`

Labels such as `RFC-0007` or `B-043`, and bare file names such as `b024-find-last-benchmark.c` or
`2026-09-30-x86_64-linux.txt`, refer to the maintainers' design records, backlog, benchmark records
and measurement programs, which are not part of the published repository. The programs that back
every published number - the `tests/test_bench_*.c` benchmarks - are.

## Status

The primary verified target is Linux x86_64 with GCC or Clang in C23 mode. Sanitizer, regression, freestanding, and cross compile checks are driven by `nob.c`. Optional cross targets are checked when the corresponding toolchains are present. The build driver probes `-std=c23` first and falls back to `-std=c2x` when needed.

Windows (x86-64 and i686, built with MinGW-w64) runs the whole test suite on a Windows 11 machine before releases that can reach Windows code. The rest of the cross matrix is compile-time coverage only: it checks that the headers, PAL splits, and target-specific branches compile together; it does not replace runtime validation on each target.

Borrowed views require caller-managed lifetime. Public structs expose layout for C use, but callers should not manually corrupt them; validation helpers exist for defensive checks.

Strict pointer provenance is not fully claimed here. The library is designed to avoid common C undefined-behavior hazards under documented contracts on conventional hosted-systems C implementations.

## Author and license

Developed by rubidus-api.
Email: rubidus@gmail.com
License: MIT License. See `LICENSE`.
