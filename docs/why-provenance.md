[한국어](why-provenance.ko.md) | **English**

# Why provenance: C's memory model and proven

[Back to the README](../README.md) | [Manual, Chapter 0](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-00-start-here.html)

This essay was the first half of the README through v0.132.1; it explains the name and the rules the library is built around.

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
- **C23** - `[[nodiscard]]` (used 1,307 times in the thirteen libraries' public headers, so the compiler refuses code that drops an
  error), `<stdckdint.h>` for checked arithmetic, `constexpr`, `typeof`, `nullptr`.

Andre Weissflog's [*Modern C for C++ Peeps*](https://floooh.github.io/2019/09/27/modern-c-for-cpp-peeps.html)
and Luca Sas's ACCU 2021 talk **Modern C and What We Can Learn From It**
([video](https://www.youtube.com/watch?v=QpAhX-gsHMs) *
[slides](https://accu.org/conf-docs/PDFs_2021/luca_sass_modern_c_and_what_we_can_learn_from_it.pdf))
are the best short introductions to this style. This library was read against that talk in
`RFC-0004` - a useful exercise, because the
result was mostly a list of things already done and one genuine gap.

---

Next: the [9-program tutorial](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-t-tutorial.html), [Chapter 0](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-00-start-here.html), or [back to the README](../README.md).
