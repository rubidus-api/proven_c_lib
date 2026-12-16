[한국어](in-practice.ko.md) | **English**

# proven in practice: what it did for the projects built on it

[Back to the README](../README.md) | [Manual, Chapter 0](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-00-start-here.html)

Through v0.137.1 the README carried a short section, "Using it in a real project", drawn from one
terminal editor. Since then the library has been taken into about twenty projects: language
runtimes, archive and installer tools, Windows desktop programs, network servers and a typesetting
engine. This page replaces that section. It records what the library gave those projects, what it
cost them, and what they sent back upstream, as a measurement and not as a sales pitch.

**Read this first: who did the measuring.** Every project below is by the same author as the
library, and most were written with AI agents under the same working rules. They are not
independent adopters, and their choice of `proven` was partly the author's policy, not a
comparison won on merit. What they do show is how the library behaves in real programs: where it
held, where it was in the way, and which gaps they hit first. They are also of very different ages:
the editor started in June 2026, while RubraGet and RubraSpice were one and two days old at the
survey and the assessment server four; the "Since" column gives each project's first commit.

---

## 1. Who uses it, and how much

Surveyed on 2026-12-15. "Lines" counts the project's own tracked C sources and headers (vendored
code, the in-tree copy of `proven`, generated parsers and build output excluded). "Files" is how
many of those name a `proven` identifier. "Functions" is the number of distinct `proven_*`
functions called, and "calls" the number of call sites. All are static text counts; they show the
shape of the use, not its importance.

### Built on it (public projects)

| Project | What it is | Since | Copy of | Lines | Files | Functions | Calls | Leans on |
|---|---|---|---|---:|---:|---:|---:|---|
| [prov](https://github.com/rubidus-api/prov_text_editor) | terminal text editor | 2026-06 | v0.1.1 (in tree) | 25,270 | 82 / 89 | 43 | 234 | allocators, `u8str`, `fs`, `scan`, typed formatting |
| [Lowent](https://github.com/rubidus-api/lowent_lang) | language toolchain and shell | 2026-08 | v0.129.0 | 92,213 | 57 / 74 | 52 | 2,596 | `arena`, `array`, views, typed formatting |
| [Pinax](https://github.com/rubidus-api/pinax_lang) | embeddable scripting language | 2026-10 | v0.126.0 | 44,028 | 17 / 70 | 84 | 207 | bit-identical `float_ops`/`float_math`, `fs`, SipHash, `scan` |
| [FultaArc](https://github.com/rubidus-api/fultaarc_c_lib) | archive library (18 formats) | 2026-10 | v0.121.0 | 47,465 | 76 / 134 | 53 | 246 | allocators, `arena`, `alloc_check`, `fs`, `job`, CRC-32 |
| [rubrapack](https://github.com/rubidus-api/rubrapack) | Windows installer builder (MSI, MSIX) | 2026-09 | v0.125.0 | 62,743 | 130 / 154 | 140 | 2,660 | typed formatting, `u16str`, SHA-2, DER, X.509, signing |
| [Rubraview](https://github.com/rubidus-api/rubraview) | Windows media viewer and image processor | 2026-09 | v0.119.3 | 161,734 | 364 / 430 | 59 | 3,622 | `arena`, views, `job`, number parsing, introsort |
| [RubraGet](https://github.com/rubidus-api/rubraget) | Windows release downloader and MSI manager | 2026-12 | v0.136.0 | 8,174 | 32 / 39 | 82 | 815 | HTTP client, TLS, URL, SHA-2, `u8str` |
| [RubraSpice](https://github.com/rubidus-api/rubraspice) | Windows SPICE remote-display client | 2026-12 | v0.137.0 | 42,978 | 77 / 115 | 64 | 1,328 | sockets, TLS, DER, `mem_wipe`, deadlines |

### Built on it (projects not yet published, described by kind)

| Kind | Since | Copy of | Lines | Files | Functions | Calls | Leans on |
|---|---|---|---:|---:|---:|---:|---|
| secure remote file system (server and client) | 2026-10 | v0.136.0 | 5,951 | 28 / 30 | 90 | 335 | TLS 1.3, Ed25519, DER, directory-handle `fs`, NFC |
| document-processing web server, ported from Java (C port unreleased) | 2026-06 | v0.136.0 | 44,569 | 51 / 184 | 167 | 794 | HTTP server, TLS, DER, `thread`, `regex`, collation |
| Unicode text and math typesetting engine | 2026-09 | v0.118.0 | 48,101 | 93 / 121 | 41 | 624 | `array`, `list`, `pool`, UTF-8, freestanding profile |
| classroom block-world game server | 2026-10 | v0.115.0 | 89,760 | 67 / 146 | 76 | 584 | HTTP/1.1-3, WebSocket, event loop, `fs`, `arena` |
| classroom assessment server | 2026-12 | v0.135.0 | 5,537 | 7 / 19 | 22 | 34 | HTTP server, TLS, PBKDF2, HMAC |

### Narrow, indirect or not yet used

- **Narrow use.** [lowstruct](https://github.com/rubidus-api/lowstruct)'s C parser takes only the
  allocator and the decimal parser (4 call sites). [Gates](https://github.com/rubidus-api/gates_gui_lib),
  a small Windows GUI library, uses the heap allocator, the arena and the formatter (7 functions)
  and ships `proven` as a separate static library beside its own. An unpublished compiler back end
  uses only the arena (5 call sites).
- **Indirect.** Three unpublished Windows desktop programs reach `proven` only through Gates.
- **Vendored, not used yet.** A planned Windows file manager holds a v0.72.0 copy and calls nothing.

So the honest count is about thirteen projects that are built on the library, three that use a
corner of it, three that get it second-hand and one that is waiting. The copies range from v0.1.1
to v0.137.0: nobody follows every release.

---

## 2. What it bought

### Tests that reach the error paths

Passing an allocator through every module is what made the projects testable, and it is the gain
most of them name first. The editor's whole core runs under ASan, UBSan and leak detection,
including randomized edit-versus-model cross-checks. FultaArc's tests wrap its allocators in
`alloc_check`, and Pinax's command-line host, built with `PROVEN_ALLOC_CHECK`, reports any run that
did not give back all it took. RubraGet and RubraSpice are Windows GUI programs, yet their
cores build and test on Linux under `-fsanitize=address,undefined -Werror`, because nothing in the
core reaches the OS except through the platform layer; only the window code is Windows-only.

### The arena as a memory model, not just an allocator

In Lowent the arena *is* the language's specified memory model: compiler nodes are allocated in a
region and dropped with it at the end of a unit, so there is no per-node ownership and no leak class
to test for. Rubraview allocates its working memory through arenas: 221 calls to the library's
arena functions and 135 to its own thin wrappers over them. The typesetting engine builds its core on the
freestanding profile with fixed memory budgets.

### One base for Windows and Linux

The editor builds for Linux x86_64/arm64/armhf and Windows x64 from one tree, and its file browser
works on both through `fs`, `time` and `mmap` with no platform `#ifdef` in the editor. The remote
file system targets Linux, Windows and macOS with one code base, and asked upstream for
directory-handle calls (`*_at`), owner-only permissions and Unicode NFC rather than writing them per
OS itself.

### A network and crypto stack that stays in the project

Several projects chose `proven_net` and `proven_crypto` over a platform or third-party stack, and
recorded why:

- **RubraGet** took `proven_net` with the Windows system certificate store over WinHTTP, to keep the
  whole HTTP/TLS path MIT-licensed and testable on Linux, with certificate and host-name checks on
  by default. WinHTTP stays a possible later back end for enterprise proxies.
- **RubraSpice** implemented the SPICE protocol directly on `proven` and Win32 instead of wrapping the
  LGPL `spice-client-glib` with GTK, GLib and GStreamer.
- **The remote file system** uses TLS 1.3 only, through `proven_net`, rather than a custom encrypted
  channel.
- **The classroom game server** uses the library's HTTP/1.1, HTTP/2, HTTP/3 and WebSocket instead of
  the hand-written HTTP and WebSocket code it had planned.
- **The document server** is a port of a Java server to one C program; the library supplies its HTTP
  server, outbound HTTPS, threads, regular expressions and collation.

### Typed formatting replaced printf-style code at scale

rubrapack moved about 900 printf-format, `va_list` call sites (diagnostics, lint findings and the
command line's messages, all translated) to the `{}` formatter with typed arguments. Its help and
explanation texts came out byte for byte the same in all 49 languages, and the only differences in
its lint and build output over 349 sample sources were two fixed `NULL` arguments. The editor reports that the typed
formatter removed the `snprintf` format and overflow bug class from its code.

### Reviews against the library found bugs

When Rubraview was reviewed for hand-written code that the library already covered, routing it
through checked size arithmetic (`PROVEN_CKD_MUL`), the library's number parsing and introsort found
an integer overflow on a long setting value, `nan` and `inf` accepted as settings, two actions
reading past their view, and an unchecked 32-bit width multiplication in image allocation. Every
sort order became total along the way. A month later the viewer dropped its own string view type
for `proven_u8str_view_t`, after first deciding to keep it.

### Values that do not depend on the machine

Pinax needs the same bits on every target, so its numbers go through `float_ops.h` and
`float_math.h`; its decimal parser rounds once. Its lookup indexes first used FNV-1a; when chosen
keys could force every lookup into a scan, it moved to the library's keyed SipHash, with the key
supplied by the host because a freestanding build has no randomness of its own. The typesetting
engine keeps `proven_err_t` values unchanged and puts its own codes above the library's reserved
range.

---

## 3. The upstream loop

The integration rule in every project is the same: copy a released tag, never patch the copy, and
send defects and missing pieces upstream. These requests from the projects above went through that
loop (dates are request and release):

| From | Asked for | Request | Released in |
|---|---|---|---|
| FultaArc | faster CRC-32 (carry-less multiply, portable fallback) | 2026-11-26 | v0.120.0, 2026-11-27 |
| Pinax | binary64 operations with the same bits everywhere | 2026-11-24 | v0.120.0, 2026-11-27 |
| Pinax | `atan2` misrounding a subnormal near a tie on the integer-only path | 2026-11-28 | v0.123.1, 2026-11-28 |
| Pinax | table-free decimal conversion and CRC for small builds | 2026-11-29 | v0.124.0, 2026-11-29 |
| Pinax | processor time, temporary files, sub-second file times | 2026-12-01 | v0.127.0, 2026-12-01 |
| remote file system | Unicode NFC/NFD | 2026-12-06 | v0.134.0, 2026-12-09 |
| remote file system | directory-handle (`*_at`) file calls and fuller `stat` | 2026-12-08 | v0.135.0, 2026-12-10 |
| remote file system | owner-only files and directories, Windows ACLs included | 2026-12-08 | v0.136.0, 2026-12-11 |
| remote file system | the build driver missing edits within one second | 2026-12-11 | v0.136.0, 2026-12-11 |
| RubraSpice | wipe hash contexts in `*_final` | 2026-12-14 | unreleased, on main |
| document server | let an HTTP handler close instead of draining an unread body | 2026-12-14 | unreleased, on main |

Still open at the time of writing: ML-KEM with the X25519MLKEM768 TLS group and Argon2id, a TLS
exporter and a PAKE, directory change watching, more file attributes, and the file-system
primitives a reusable file browser needs (being built now as a separate `fs` library). Earlier, the
editor's first months produced three gaps of the same kind (a Windows link failure on the panic
symbol, a fixed-capacity string over caller memory, owner and group in `fs` stat). And on
2026-09-26 rubrapack's review found that the library's console output garbled Korean on a default
Windows console; that gap was registered upstream the next day and closed in v0.2.0 on 2026-09-28.

Most requests were released within three days. That speed has a reason the reader should weigh:
the same author maintains both sides.

---

## 4. What it cost

### It is not a speed-up by itself

- Replacing libc `memmove` with `proven_mem_move` in the editor was benchmark-neutral; its 5-50x
  edit speed-ups came from its own data structures (an incremental line index, piece coalescing).
- The remote file system measured `proven_crypto` on one x86-64 core with AES-NI at `-O2`:
  AES-128-GCM 4.0 GB/s, ChaCha20-Poly1305 1.4 GB/s, X25519 44 us, against OpenSSL's 4.9 GB/s,
  2.1 GB/s and 35 us on the same machine. It judged the gap acceptable; it is a gap.
- In the game server, the WebSocket stream flushes each message on its own (about 1-2.7 us a
  message); 10,000 small messages took the flush 10-12 ms. The project changed its own send pacing
  rather than wait for write coalescing upstream.

### Vendored copies drift, and resyncs are work

- Lowent's copy stopped compiling with Clang over a defect upstream had already fixed: the fix never
  reached the copy, and a GCC-only machine could not see it.
- When v0.113.0 moved the cryptography into its own library, rubrapack's build kept the old object
  files and the link failed with duplicate definitions. Its rule since: a resync gets the release's
  own checks before it is called harmless.
- Pinax took thirteen snapshots between 2026-10-12 and 2026-12-01, each recorded and re-checked.
- While the major version is 0, minor releases change APIs; v0.137.0's counted-string change was
  announced to every consuming project as a breaking change.

### Gaps are found by the programs that need them

RubraSpice needed 1024-bit RSA-OAEP with SHA-1 for SPICE tickets, which the library does not offer
(its RSA is 2048-4096-bit signing, then and now), and built it in the project from `der.h` and SHA-1. The remote
file system's post-quantum key exchange, password hashing and PAKE wait on requests. Before v0.2.0,
the library's console output garbled Korean on a default Windows console, so rubrapack kept its own
console output for that reason.

### Strict defaults have a user-visible price

The document server kept the library's TLS defaults, which refuse a TLS 1.2 server without the
extended master secret. A calendar import from such a server therefore fails; the program says so
and tells the user to download the `.ics` file instead.

### Traps the projects wrote down

- `proven_time_now` on Windows is the system wall clock, which moves in ticks of a millisecond or
  more; short benchmark rounds read wrong until the typesetting engine switched to
  `proven_time_monotonic_now`.
- A `proven_pool` block that is given back is reused for the pool's own links: Rubraview lost
  subtitle paths that were copied out after the block was returned, not before.
- `proven_fs_read` reports the end of a file as `PROVEN_ERR_EOF`, not as zero bytes and `PROVEN_OK`.
- A source file of the library being present is not the feature being built: Lowent once found a
  clock it thought missing already in its copy, just not in its build list, and once nearly
  claimed a math module from a file that held one function.

### What stayed outside, on purpose

Rubraview keeps its own single-producer, single-consumer rings for audio and decoded frames
(`proven_ring` has no synchronization of its own), and its general heap is the C runtime's
`malloc` family behind the library's allocator interface. Some lines moved over time: Rubraview
first kept its own string view and later adopted the library's, and rubrapack's own UTF-8/UTF-16
conversion now wraps the library's converters and adds only the offset of the first bad sequence.
The projects took the library where it already answered their problem, and not further.

### Coupling and verbosity

Passing the allocator and checking a result type at every call is a commitment that spreads through
a codebase. The older, multi-platform projects above report that it paid off; it is heavier than
throwaway code warrants. Every project that runs TLS in production also inherits the library's
largest open risk: no external security audit (see [Honest fit](../README.md#honest-fit-where-it-shines-and-where-it-stops)).
The remote file system records it as an accepted risk, mitigated by interoperability tests and
fuzzing of its own parsers.

---

## 5. The first data point: the prov editor

These were the README's notes through v0.137.1, from building the terminal text editor, kept as they
were.

What it bought:

- **Testability.** Threading `proven_allocator_t` through every module let the whole editor core run under ASan/UBSan and leak detection, including randomized edit-vs-model cross-checks. This was the largest practical gain.
- **Fewer unchecked-error and string bugs.** `proven_err_t` with `[[nodiscard]]` makes an ignored error a compile-time signal; bounded/owning `u8str` and the typed formatter removed the `snprintf` format/overflow bug class. The editor core stayed libc-free apart from its `main` entry point.
- **Portability.** The `fs` / `time` / `mmap` / terminal PAL let one codebase build for Linux x86_64/arm64/armhf and Windows x64; a file browser worked on both through `proven_fs_list` / `proven_fs_stat` / `proven_time_breakdown` with no platform `#ifdef`s in the editor.

What you accept, and should not expect:

- **It is not a performance win.** Replacing libc `memmove` with `proven_mem_move` was benchmark-neutral; the editor's 5-50x edit speedups came entirely from its own data structures (incremental line index, piece coalescing), not from the library.
- **Vendoring discipline.** A copy-only, do-not-patch integration means library gaps are filed upstream rather than fixed in place. Early editor work hit three such gaps (a Windows panic-symbol link failure, a missing fixed-capacity string constructor, and absent owner/group in `fs` stat); they were resolved or deferred upstream, not patched downstream.
- **Pervasive coupling.** Passing the allocator and Result types everywhere is a deliberate commitment. It pays off on a long-lived, multi-platform codebase and is heavier than warranted for throwaway code.
- **A young library has gaps.** Expect to occasionally find a missing primitive and to fill or report it. The value is concentrated in safety, testability, and portability - not in convenience or raw speed.

---

## 6. Summary

Across these projects the library's value sat where the editor first found it: testability through
allocator passing, error and string bug classes closed by types, and one base for several operating
systems. Larger programs added two more: an in-project network and crypto stack that keeps the
licensing simple and tests on Linux, and arenas that turn a lifetime rule into a design. The costs
were also consistent: no speed-up of its own, work at every resync, gaps found only by the program
that needs the missing piece, and an unaudited TLS stack. None of the projects is an independent
adopter, so treat this page as the author's own field record.

---

Next: [Why provenance matters](why-provenance.md), the [9-program tutorial](https://rubidus-api.github.io/proven_c_lib/en/manual/manual-t-tutorial.html), or [back to the README](../README.md).
