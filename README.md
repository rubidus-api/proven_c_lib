[한국어](README.ko.md) | **English** — **Proven C library v0.156.0** — [Pages](https://rubidus-api.github.io/proven_c_lib/) — [ZIP](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.156.0/proven_c_lib-v0.156.0.zip) · [PDF(en)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.156.0/proven_c_lib-manual-v0.156.0-en.pdf) · [PDF(ko)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.156.0/proven_c_lib-manual-v0.156.0-ko.pdf) · [HTML(en)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.156.0/proven_c_lib-manual-v0.156.0-en-html.zip) · [HTML(ko)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.156.0/proven_c_lib-manual-v0.156.0-ko-html.zip)

# Proven C library

<img src="docs/assets/icon.svg" alt="Proven C library icon" width="128" height="128" align="right"> **[Read the manual online](https://rubidus-api.github.io/proven_c_lib/en/manual/)** | [Tutorial (9 programs)](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-t-tutorial.html) | [Start here (Ch. 0)](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-00-start-here.html) | [Korean](README.ko.md)

C's first standard came out in 1989, and K&R (*The C Programming Language*, 1978), the book it grew from, is older still. Hardware, machine architecture and the size and complexity of software have changed a great deal since; the core interface of the standard library has hardly changed at all.

Old is not necessarily bad. But hidden heap allocation, where the caller cannot say where or how much is allocated, and null-terminated strings that do not know their length do not fit today's world. The two have been the root of countless security bugs and memory errors, and they are a larger risk now that AI learns from such code and writes it in bulk. Variadic functions and format strings, which take arguments with no type check, are the same story: `printf("%d", 3.0)` compiles without a warning. Beyond these, choices that gave up safety to fit small memories and slow machines remain throughout, as global state and unchecked arithmetic.

The trouble is that all of this sits at the bottom of nearly all software; to avoid it, the layer above has to be built anew.

Rust is gaining ground and new languages such as Zig have arrived, but C is not dead, and it will carry much of what we rely on for a long time yet. It will be replaced some day, but that day may be further off than we think. For the time it has left, it is time to build a new library on top of C. Fortunately we now have a new tool, AI. This library was built with AI, and that made work possible on a scale one person could not have done alone. But as with work handed to people, what is handed over has to be made up for with careful review and checks. So decisions about the public API and security are made by a person, and a result is accepted because it passes the checks, not because of who wrote it: comparison with independent implementations such as OpenSSL, GnuTLS and MPFR, the Wycheproof test vectors, a conversion check over every finite binary32 value, ASan, UBSan and injected allocation failures, constant-time checks, manual examples that are compiled and run, and a Windows run before releases. The mistakes the checks catch are recorded in the [changelog](CHANGELOG.md) too. Still, these checks cannot take the place of an external audit by experts. Above all where a mistake becomes a security incident, as in cryptography and TLS, an independent expert review is needed, and help with it is badly wanted. No external audit has been done yet; it remains a task that has to be solved.

Proven C began in order to bring three ideas in from the bottom up - allocators passed explicitly, strings and views that carry their length, and wholehearted use of C23 - and value errors and checked integer arithmetic joined them. The work has grown until it can now be the base of many programs: network servers and clients, text and number processing, command-line tools. It does not throw libc away; it works beside it. It is not a big change that overcomes C's limits. It is a change toward a little more convenience and a little more safety, with the cost visible in the signature and under your control. The price is longer code, and it is still v0.x with no external audit ([Honest fit](#honest-fit-where-it-shines-and-where-it-stops)).

> A thirteen-library C23 stack rebuilding the C library from the bottom up - built on one rule: **memory should know where it came from.**

- Version: proven_c_lib-v0.156.0 | Standard: C23 | License: MIT | No dependencies beyond the C library
- Versions are semantic (`MAJOR.MINOR.PATCH` from v0.0.1, 2026-09-04); earlier `v26.MM.DDx` releases stay as published.

---

## Background

Proven C brings explicit allocators, length-carrying strings/views, value errors, checked integer arithmetic, and C23 discipline together as a practical foundation beside libc.

## At a glance: one short C23 program

Strings use the full buffer. Pass a view or a pointer and its length. Neither U8 nor U16
strings append a terminator. The float policy formatters also return counted bytes.
For C APIs, `proven_u8str_view_to_cstr` makes a separate
copy and rejects embedded zeros. Free the copy with the same allocator.

```c
#include "proven.h"

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    proven_result_u8str_t r = proven_u8str_create_from_view(alloc, PROVEN_LIT("hello"));
    if (!proven_is_ok(r.err))
        return 1;
    proven_u8str_t s = r.value;

    proven_fmt_result_t fr = proven_u8str_append_fmt_grow(alloc, &s, ", {}", PROVEN_ARG("world"));
    if (!proven_is_ok(fr.err)) {
        proven_u8str_destroy(alloc, &s);
        return 1;
    }

    proven_println("{}", PROVEN_ARG(proven_u8str_as_view(&s)));
    proven_u8str_destroy(alloc, &s);
    return 0;
}
```

What the signatures tell you before you read a single implementation file:

- **Explicit ownership:** `alloc` is passed in (swap `proven_heap_allocator()` for an arena or pool over a static buffer without rewriting callers).
- **Length-carried text & typed formatting:** `PROVEN_LIT` builds a pointer+length view at compile time; `PROVEN_ARG` picks each argument's type with `_Generic` instead of trusting a `%s` or `%d`.
- **Errors as values with `[[nodiscard]]`:** fallible calls return `proven_result_*_t` or `proven_err_t`, never `errno` or silent truncation; public headers carry 1,308 `[[nodiscard]]` annotations.
- **Refuse rather than truncate, fail atomically:** inputs that do not fit fail cleanly, and documented grow operations leave the old value intact on error.

Why the project is named after **pointer provenance** (with runnable `-O1` vs `-O2` miscompilation examples and a comparison with Pascal, C++, Rust, and Zig): **[Why provenance matters](docs/why-provenance.md)**.

---

## Why it pays off in practice

- **Security by default:** bounded views and copies (`PROVEN_ERR_OUT_OF_BOUNDS`), `_Generic` formatting (`-DPROVEN_FMT_CHECK_ARGS`), checked size arithmetic (`PROVEN_CKD_*`), SipHash maps under a per-process random key against HashDoS, introsort against quadratic sort DoS, caller-bounded decoders, `proven_mem_equal_ct`, and `proven_mem_wipe`.
- **Bugs caught at compile or test time:** 1,308 `[[nodiscard]]` checks block ignored errors; `PROVEN_ALLOC_CHECK` traps wrong-allocator frees, double-frees, and leaks at the call site with zero release cost; `PROVEN_HARDENED` traps pool and map misuse, and `PROVEN_HTTP_STREAM_CHECKS` a stream used after its `on_done`; an injected allocator can fail the N-th allocation, so tests walk every out-of-memory point.
- **Explicit error flow without `errno`:** every fallible function returns `proven_err_t` or `proven_result_*_t`, `proven_err_name()`/`_message()` return static strings without allocation, reallocations stay failure-atomic, and `PROVEN_ERR_RESERVED_END` (`0x1000`) lets your app add domain error codes without remapping.
- **Predictable resource lifetimes:** swap `heap` for an `arena` (`proven_arena_reset()` drops an entire request or parse pass at once, eliminating per-object leak classes), use `proven_u8str_borrow()` to format into a stack buffer without allocating, and shut down with no hidden globals or background threads left behind.

---

## Thirteen libraries, one contract

`proven` is not a framework or a monolith that demands your `main`. It has no hidden global state, starts no threads on its own, and allocates nothing without an allocator you pass in. Compile only `proven_base` (or individual translation units from it), and add other libraries as needed:

| Library | Directory | Public headers | Scope | Depends on |
|---|---|---|---|---|
| **proven_base** | `include/`, `src/`, `platform/` | 37 + `proven.h` | Allocators (`heap`, `arena`, `pool`, `alloc_check`), `u8str`/`u16str`, `array`/`list`/`ring`/`spsc`/`map`, introsort, FNV/SipHash/CRC-32, `random`, `url`, `unicode` (case, NFC/NFD), `time`/`thread`/`job`/`coro` | libc (PAL-isolated) |
| **proven_fs** | `fs/` | 6 + `proven_fs.h` | Freestanding path algebra (`path.h`), hosted filesystem handles (`fs.h`), scoped canonical handles and sandboxes (`fs_scope.h`), bulk directory walks (`fs_walk.h`), staged file ops and OS trash (`fs_ops.h`), directory change watching (`fs_watch.h`) | `proven_base` |
| **proven_proc** | `proc/` | 1 + `proven_proc.h` | Hosted child processes (`proc.h`): spawn with null/pipe/inherited/merged stdio, dual-pipe read, wait, kill, process-tree kill | `proven_base` |
| **proven_db** | `db/` | 2 + `proven_db.h` | Small typed tables changed only by transactions (`tdb.h`): conditions, hash indexes, unique columns, text search. In memory or in files: a write-ahead log, checkpoints, recovery after a crash, backups. Export and import as JSON Lines. One database for many threads (`tdb_server.h`) | `proven_base`, `proven_fs`, `proven_float` |
| **proven_io** | `io/` | 6 + `proven_io.h` | Byte I/O, buffers, files, mappings and standard handles | base, fmt for formatted console calls |
| **proven_fmt** | `fmt/` | 8 + `proven_fmt.h` | Integers, strings, format cursors, lists, record parsing, and Lua 5.4 patterns (`luapat.h`) | base, float for decimal fields |
| **proven_float** | `float/` | 2 + `proven_float.h` | Decimal floating-point input and output | base |
| **proven_math** | `math/` | 5 + `proven_math.h` | Bit-identical `binary64`/`binary32` ops (`float_ops.h`), correctly rounded `math.h` transcendentals (`float_math.h`, FPU and integer-only paths bit-identical), value-based `float_env.h`, C23 Annex G `complex.h` | `proven_base` |
| **proven_codec** | `codec/` | 3 + `proven_codec.h` | DEFLATE/zlib/gzip both ways, Zstandard both ways (levels 1-22, windows to 1 GiB, dictionaries, LDM), Brotli decoder (`PROVEN_NO_BROTLI` opts out) | `proven_base` |
| **proven_crypto** | `crypto/` | 16 + `proven_crypto.h` | SHA-2, SHA-3/SHAKE (`sha3.h`), ML-KEM (`mlkem.h`), OPAQUE password login (`opaque.h`), BLAKE2s/BLAKE2b, HMAC/HKDF/PBKDF2, Argon2id (`argon2.h`), SHA-1/MD5 legacy, AES-CBC/GCM, ChaCha20-Poly1305, X25519/ECDH/DH, Ed25519/ECDSA/RSA signing, strict DER, PKCS #12 (`pkcs12.h`), X.509 verification | `proven_base` |
| **proven_net** | `net/` | 18 + `proven_net.h` | Sockets, completion-model `loop` (`epoll`/`kqueue`/`poll`/IOCP/`io_uring`), TLS 1.3/1.2 (X25519MLKEM768), QUIC v1/v2 (CUBIC/ECN/0-RTT), HTTP/1.1, HTTP/2 (HPACK), HTTP/3 (QPACK), WebSocket (`permessage-deflate`), SSE, `stop`, directory watches on the loop (`loop_fs_watch.h`) | base, fs, io, crypto, codec |
| **proven_locale** | `locale/` | 5 + `proven_locale.h` | Global-state-free passed `const` locales (657 CLDR locales), 16 calendars, plurals, ICU MessageFormat, lists, relative time, UCA collation + 108 tailorings | base, fmt, float |
| **proven_regex** | `regex/` | 1 + `proven_regex.h` | Regular expressions over UTF-8 (Pike VM; bounded backtracker for `\1`..`\9`): code-point classes, inline flags, Unicode lines, one-character look-around, `\zs`/`\ze`, caller-bounded steps and memory | `proven_base` |

Within `proven_base`, engine and protocol code leans on the lower vocabulary-and-contract layer (views, the allocator interface, `proven_err_t`, `proven_mem_wipe`, `time`), application code on the layer above (`array`, `map`, `proven_u8str_t`, `arena`); the manual's chapter 0 says where each reader starts.

---

## Verified by gates, not claims

| Area | What was actually checked |
|---|---|
| **Build & sanitizer gates** | C23 (`-std=c23`, falling back to `-std=c2x`), `-Werror` (`strict-error`), ASan, UBSan, TSan, `PROVEN_FREESTANDING`; a 12-entry cross-build matrix (compile and link only); Windows MinGW-w64 x86-64 and i686 run on Windows 11 before releases that reach Windows code (last full run, v0.138.0: three `fs_scope` failures on both, fixed and the 57 affected tests run again with 0 FAIL) |
| **Tests and documentation** | 256 test executables in every full run (269 test files with the freestanding-only, benchmark and cross-only ones), each described in `TEST.md`; the manual's 270 example programs compiled and run by the maintainers' build before each release |
| **Decimal-float conversion** | All 4,278,190,080 finite `binary32` values (0 mismatches against the host `strtod`/`snprintf`) and 2,560,000,000 random `binary64` values (0 mismatches); on one x86-64 machine parsing ~1.15-1.7x and shortest formatting ~3.7x faster than glibc ([details](docs/float-correctness-and-performance.md)) |
| **Math functions** | `float_math.h`'s 35 functions, binary64 and binary32, on both the FPU path and the integer-only path, against expected results computed with GNU MPFR |
| **Out of memory & decoder bounds** | Tests fail the N-th allocation for N = 1, 2, ... until a whole exchange runs (the HTTP client, the event loop and others); decoders take the caller's bounds on output, window and header sizes |
| **TLS & crypto internal audit** | 10,514 Wycheproof vectors (0 mismatches), 11.6M OpenSSL 4.1.1 differential checks (0 mismatches), Valgrind constant-time taint (GCC/Clang `-O2`/`-O3`), dudect timing on CBC records and TLS 1.3 (GCC's largest `|t|` 2.86), 124.5M libFuzzer and replay executions (0 crashes or leaks), a 971-cell handshake state matrix, 303/303 OpenSSL/GnuTLS interop |
| **Network scale** | An idle plain HTTP connection holds under 512 B of heap (under 576 B on Windows); one Linux loop held 100,000 connections and served 155,000 requests a second with 1% of them active (one run over loopback) |

Note on records: design labels (`RFC-XXXX`, `B-XXX`) and raw measurement logs live in the maintainers' private records and are cited by label only; every published benchmark program (`tests/test_bench_*.c`) and unit/contract test sits in this repository.

---

## Honest fit: where it shines, and where it stops

**Strong fit**
- C23 compilers, language runtimes, VMs, CLI tools, and editors wanting arenas, zero-copy views, explicit error propagation, and bit-identical float/math without external dependencies.
- Embedded-adjacent and WASM builds (`PROVEN_FREESTANDING`, integer-only math path, static-buffer arenas, pluggable hardware entropy).
- Projects that value auditability and high testability (allocator injection under ASan/UBSan and OOM sweeps) over terseness.

**Explicit limits you should know upfront**
- **No MSVC support:** requires C23 `<stdckdint.h>` or GNU/Clang overflow builtins. Windows support is MinGW-w64.
- **macOS untested on hardware:** POSIX and `kqueue` branches exist, but no macOS machine runs the test suite. Cross targets beyond Linux x86_64 and Windows MinGW-w64 are compile-time coverage only.
- **No external human security audit:** despite the internal adversarial audit above, no independent third-party human cryptographer has audited `proven_crypto` or `proven_net` TLS yet. Key generation for long-lived asymmetric keys is absent; password hashing provides Argon2id (RFC 9106, `argon2.h`) and PBKDF2, not Argon2i/Argon2d or scrypt. Under Clang, dudect's X25519 rows fail its own A/A control, so that case rests on the taint checks. Of TLS 1.2 only the ECDHE and AEAD suites are on by default, with the extended master secret required; there is no revocation checking. A program whose users depend on TLS against a capable adversary should terminate it in something audited.
- **C language ceilings & verbosity:** every call passes an allocator or checks `proven_result_*_t`; borrowed views and `PROVEN_ARRAY_GET` pointers invalidate on growth and have no compile-time borrow checker; `proven_u8str_t` does not store its allocator while `array`/`map` do; `list.h` intrusive `container_of` is a deliberate exception to strict pointer provenance. Strict pointer provenance is not fully claimed: the library avoids the common undefined-behavior hazards under its documented contracts on conventional hosted C implementations.
- **Intentional PAL boundaries & v0.x evolution:** `proven_proc` (`proc.h`) covers child-process spawn/pipes/wait/kill (not raw `fork`, PTYs, job control, or shell expansion), and `proven_fs` (`path.h`, `fs_scope.h`) covers freestanding path algebra and scoped OS path defense; raw terminal control (`termios`/VT), CLI arg parsing, and logging frameworks remain outside scope. While `MAJOR == 0`, minor releases may adjust structs or APIs.

---

## What it still takes from the C library

It mixes with the C library rather than hiding it. It does not want your `main`, registers no `atexit` handler, and changes the process only when you ask (a stop watch, `stop.h`, takes Ctrl-C and SIGTERM until it is destroyed and puts back what was there). It still stands on the C library in places: the default allocator is `malloc`, `calloc`, `realloc` and `free`; `memcpy`, `memmove`, `memset`, `memcmp`, `memchr` and `strlen` are called; `getenv`, `remove`, `rename` and `errno` are used; the program starts through the C runtime; and threads are the platform's. Files, consoles, time, sockets and randomness do not go through stdio: they are system calls. [Appendix D](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-00-start-here.html#15-appendix-d-the-libc-map) maps each libc call you know to what to use instead.

## Using it in a real project

About twenty projects now take in the library, some thirteen of them built on it: language runtimes, archive and installer tools, Windows desktop programs, network servers and a typesetting engine. What it gave them, what it cost them and what they sent back upstream is recorded, as a measurement, on a page of its own, together with the original notes from the `prov` editor: **[proven in practice](docs/in-practice.md)**.

In short, the gains sat in testability through allocator passing, error and string bug classes closed by types, one base for several operating systems, and a network and crypto stack that stays inside the project. It is not a speed-up by itself, every resync of a vendored copy is work, and every project surveyed is by the library's own author: none is an independent adopter.

---

## Quick start

```sh
cc nob.c -o nob     # build the build driver once
./nob build         # build all libraries and run the full test suite
```

Common verification modes (`./nob` alone lists all commands):

```sh
./nob strict-error -cc clang
./nob asan -jobs 16
./nob ubsan -jobs 16
./nob tsan
./nob freestanding
./nob bench-float
```

To omit floating-point input from the scanner, build `fmt/src/scan_float.c` with
`-DPROVEN_SCAN_NO_FLOAT`. Double scans then return `PROVEN_ERR_UNSUPPORTED`.
The output switch `PROVEN_FMT_NO_FLOAT` is independent.

Build the first example as follows, using a fresh installation directory.

```sh
sh scripts/build-modules.sh build/sdk base io fmt
cc -std=c23 -Ibuild/sdk/include app.c -Lbuild/sdk/lib \
  -lproven_io -lproven_fmt -lproven_base -pthread -lm -o app
```

For decimal conversion, add `float` to the installation and link
`-lproven_float` after `-lproven_fmt`. Rebuild every caller from source.
Use `<proven/byte_io.h>` for raw transfers, `<proven/integer.h>` for integer
conversion and `<proven/console.h>` for the console. [Migration guide](docs/counted-io.md)

---

## Where to read next

- **Learn by typing:** [9-program tutorial](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-t-tutorial.html)
- **Full architecture & libc map (Appendix D):** [Chapter 0 - Start here](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-00-start-here.html)
- **Why provenance & modern C:** [Why provenance matters](docs/why-provenance.md)
- **What it did for real projects, and what it cost:** [proven in practice](docs/in-practice.md)
- **Online manual & function search:** [English](https://rubidus-api.github.io/proven_c_lib/en/manual/index.html) | [Korean](https://rubidus-api.github.io/proven_c_lib/ko/manual/index.html) | [Freestanding guide](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-freestanding.html)
- **Deep dives & references:** [Float correctness and performance](docs/float-correctness-and-performance.md) | [Test matrix (`TEST.md`)](TEST.md) | [Changelog (`CHANGELOG.md`)](CHANGELOG.md)
- **Migration guides (for v0.111.0 / v0.113.0 module splits):** [migrating-to-proven-net.md](docs/migrating-to-proven-net.md) | [migrating-to-proven-crypto-and-codec.md](docs/migrating-to-proven-crypto-and-codec.md)

## Copyright and license

Developed by **rubidus-api** (rubidus [at] gmail.com) under the **MIT License** ([LICENSE](LICENSE)). Repository: https://github.com/rubidus-api/proven_c_lib

Seven `*_internal`/`*_impl` functions sit in public headers strictly as `MACRO SUPPORT` for public macros - call the macro, not the helper.
